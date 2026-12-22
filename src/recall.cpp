#include "recall.h"

#include "model.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <limits>

namespace jot {

namespace {

// ---- the columns --------------------------------------------------------------
const int kDims[Recall::Columns] = {4, 4, 8, 9, 10};
const int kAt[Recall::Columns] = {0, 4, 8, 16, 25};
// How far off a reading may be and still count for something; twice this is a
// contradiction.
const float kTol[Recall::Width] = {
    0.3f, 0.6f, 0.6f, 0.4f,                                         // shape: lines, arguments, depth, branches
    0.3f, 0.3f, 0.3f, 0.3f,                                         // vocab
    0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f,         // body
    0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.2f,           // edge: eight heights down it, and how tall
    0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f,     // marks
};
const float kLeak = 0.97f;      // how much of its evidence a hypothesis keeps from one function to the next
const float kClose = 0.8f;      // a column stands by a place only if its readings there are this near, on average
const int kMost = 24;           // functions of a text that are read: more say nothing new
const qint64 kLongest = 2 * 1024 * 1024;    // a file longer than this is not code somebody wrote
// A text read as lines:
const int kMostLines = 48;      // lines of it that are read: more say nothing new
const int kFewest = 3;          // fewer lines than this are everywhere
const float kSubstance = 14;    // how much the lines that were found must have in them (marks and names) to count as seen,
const float kSubstanceBlind = 20;   // ...and of marks alone, when their names are not the ones that were learned
const int kAlikeBlind = 2;      // ...which may then be in no more other places than this
const float kNames = 0.6f;      // two lines use the same names if this much of them are shared

// ---- languages ----------------------------------------------------------------
enum Lang { NoLang, Py, Gd, Lua, Jsfx, Cpp, Sh, R };

Lang whichLang(const QString &lang)
{
    const QString l = lang.trimmed().toLower();
    if (l == "python" || l == "py" || l == "python3" || l == "ipython")
        return Py;
    if (l == "gdscript" || l == "gd")
        return Gd;
    if (l == "lua")
        return Lua;
    if (l == "jsfx" || l == "jsfx-inc" || l == "eel" || l == "eel2")
        return Jsfx;
    static const QSet<QString> cpp = {"cpp", "c++", "cxx", "cc", "c", "h", "hpp", "hh", "hxx"};
    if (cpp.contains(l))
        return Cpp;
    if (l == "bash" || l == "sh" || l == "zsh" || l == "shell")
        return Sh;
    if (l == "r")
        return R;
    return NoLang;
}

// What starts a comment (to the end of its line).
QString commentOf(const QString &lang, Lang which)
{
    if (which == Lua)
        return "--";
    if (which == Jsfx || which == Cpp)
        return "//";
    if (which != NoLang)
        return "#";
    static const QSet<QString> slashes = {"javascript", "js", "typescript", "ts", "c", "cpp", "c++", "java", "go", "rust", "glsl"};
    const QString l = lang.trimmed().toLower();
    return l == "sql" || l == "sqlite" || l == "haskell" ? "--" : slashes.contains(l) ? "//" : "#";
}

const QRegularExpression &headOf(Lang which)
{
    static const QRegularExpression py(R"(^([ \t]*)(?:async[ \t]+)?def[ \t]+([A-Za-z_]\w*)[ \t]*\()");
    static const QRegularExpression gd(R"(^\s*(?:static\s+)?func\s+([A-Za-z_]\w*)\s*\(([^)]*)\))");
    static const QRegularExpression lua(R"(^\s*(?:local\s+)?function\s+([A-Za-z_][\w.:]*)\s*\(([^)]*)\))");
    static const QRegularExpression jsfx(R"(^\s*function\s+([A-Za-z_][\w.]*)\s*\(([^)]*)\))");
    return which == Py ? py : which == Gd ? gd : which == Lua ? lua : jsfx;
}

// ---- reading functions out of a text --------------------------------------------
struct Found {
    QString name;
    int line = 1;
    QStringList body;       // its lines, the first being its head
    int arity = 0, depth = 0;
    bool dots = false;      // a dot in its name is part of the name (R), not what parts it from its owner
};

bool blank(const QString &line) { return line.trimmed().isEmpty(); }
bool wordChar(QChar ch) { return ch.isLetterOrNumber() || ch == '_'; }

int leading(const QString &line)
{
    int n = 0;
    while (n < line.size() && line[n].isSpace())
        ++n;
    return n;
}

int indentWidth(const QString &line, int tab)
{
    int w = 0;
    for (const QChar ch : line) {
        if (ch == ' ')
            ++w;
        else if (ch == '\t')
            w += tab - w % tab;
        else
            break;
    }
    return w;
}

// How many levels of indentation these lines have, beyond the first.
int indentDepth(const QStringList &lines, int from)
{
    QSet<int> levels;
    for (int i = from; i < lines.size(); ++i) {
        if (!blank(lines[i]))
            levels.insert(leading(lines[i]));
    }
    return qMax(0, levels.size() - 1);
}

// Which lines of Python begin inside a string that runs over lines.
QVector<bool> insideString(const QStringList &lines)
{
    QVector<bool> in(lines.size(), false);
    QString open;       // the three quotes it began with
    for (int i = 0; i < lines.size(); ++i) {
        in[i] = !open.isEmpty();
        const QString &l = lines[i];
        int p = 0;
        while (p < l.size()) {
            if (!open.isEmpty()) {
                const int end = l.indexOf(open, p);
                if (end < 0)
                    break;
                p = end + 3;
                open.clear();
                continue;
            }
            const QChar ch = l[p];
            if (ch == '#')
                break;
            if (ch == '"' || ch == '\'') {
                if (l.mid(p, 3) == QString(3, ch)) {
                    open = QString(3, ch);
                    p += 3;
                    continue;
                }
                for (++p; p < l.size() && l[p] != ch; ++p) {       // a string on one line
                    if (l[p] == '\\')
                        ++p;
                }
            }
            ++p;
        }
    }
    return in;
}

// Python: a def and everything indented under it. A def inside another is a
// function of its own as well.
QVector<Found> python(QStringList lines)
{
    int pad = std::numeric_limits<int>::max();      // a pasted method is indented all the way down
    for (const QString &l : lines) {
        if (!blank(l))
            pad = qMin(pad, leading(l));
    }
    if (pad > 0 && pad != std::numeric_limits<int>::max()) {
        for (QString &l : lines)
            l = l.mid(pad);
    }
    const QVector<bool> in = insideString(lines);
    const int n = lines.size();
    QVector<Found> out;
    for (int i = 0; i < n; ++i) {
        if (in[i])
            continue;
        const QRegularExpressionMatch m = headOf(Py).match(lines[i]);
        if (!m.hasMatch())
            continue;
        Found r;
        r.name = m.captured(2);
        r.line = i + 1;
        const int indent = indentWidth(lines[i], 8);

        // its head: to where the bracket it opens is closed, which may be lines on
        int depth = 0, j = i, p = m.capturedEnd(0) - 1;
        bool closed = false;
        QString entry;
        auto push = [&] {
            const QString t = entry.trimmed();
            if (!t.isEmpty() && t != "*" && t != "/")
                ++r.arity;
            entry.clear();
        };
        for (; j < n && j < i + 200; ++j, p = 0) {
            const QString &l = lines[j];
            for (; p < l.size(); ++p) {
                const QChar ch = l[p];
                if (ch == '#')
                    break;
                if (ch == '"' || ch == '\'') {
                    entry += ch;
                    for (++p; p < l.size() && l[p] != ch; ++p) {
                        if (l[p] == '\\')
                            ++p;
                    }
                }
                else if (ch == '(' || ch == '[' || ch == '{') {
                    if (depth >= 1)
                        entry += ch;
                    ++depth;
                }
                else if (ch == ')' || ch == ']' || ch == '}') {
                    if (--depth == 0) {
                        push();
                        closed = true;
                        break;
                    }
                    entry += ch;
                }
                else if (ch == ',' && depth == 1)
                    push();
                else
                    entry += ch;
            }
            if (closed)
                break;
        }
        const int head = closed ? j : i;

        // what is under it: lines indented further (a comment or an empty line between them ends nothing)
        int end = head;
        QSet<int> levels;
        for (j = head + 1; j < n; ++j) {
            if (in[j]) {
                end = j;
                continue;
            }
            const QString t = lines[j].trimmed();
            if (t.isEmpty() || t.startsWith('#'))
                continue;
            const int w = indentWidth(lines[j], 8);
            if (w <= indent)
                break;
            levels.insert(w);
            end = j;
        }
        r.depth = qMax(0, levels.size() - 1);
        r.body = lines.mid(i, end - i + 1);
        out.append(r);
    }
    return out;
}

// The others: from one function's head to the next one's.
QVector<Found> byHead(const QStringList &lines, Lang which)
{
    QVector<QPair<int, QRegularExpressionMatch>> heads;
    for (int i = 0; i < lines.size(); ++i) {
        const QRegularExpressionMatch m = headOf(which).match(lines[i]);
        if (m.hasMatch())
            heads.append({i, m});
    }
    QVector<Found> out;
    for (int k = 0; k < heads.size(); ++k) {
        const int i = heads[k].first;
        const int end = k + 1 < heads.size() ? heads[k + 1].first : lines.size();
        Found r;
        r.name = heads[k].second.captured(1);
        r.line = i + 1;
        r.body = lines.mid(i, end - i);
        while (r.body.size() > 1 && blank(r.body.last()))
            r.body.removeLast();
        for (const QString &a : heads[k].second.captured(2).split(','))
            r.arity += !a.trimmed().isEmpty();
        r.depth = indentDepth(r.body, 1);
        out.append(r);
    }
    return out;
}

// ---- C and C++ ---------------------------------------------------------------------
// Past what is not code at t[i]: a comment, a string, a line for the
// preprocessor. i itself, if what is there is code.
int pastNonCode(const QString &t, int i)
{
    const int n = t.size();
    const QChar ch = t[i];
    if (ch == '/' && i + 1 < n && t[i + 1] == '/') {
        const int e = t.indexOf('\n', i);
        return e < 0 ? n : e;
    }
    if (ch == '/' && i + 1 < n && t[i + 1] == '*') {
        const int e = t.indexOf("*/", i + 2);
        return e < 0 ? n : e + 2;
    }
    if (ch == '"') {
        int w = i;      // R"x(...)x": to its own end, whatever is in it
        while (w > 0 && wordChar(t[w - 1]))
            --w;
        static const QSet<QString> raw = {"R", "LR", "uR", "UR", "u8R"};
        if (raw.contains(t.mid(w, i - w))) {
            const int open = t.indexOf('(', i);
            if (open > 0 && open - i <= 17) {
                const QString close = ")" + t.mid(i + 1, open - i - 1) + "\"";
                const int e = t.indexOf(close, open);
                return e < 0 ? n : e + close.size();
            }
        }
        int p = i + 1;
        for (; p < n && t[p] != '"' && t[p] != '\n'; ++p) {
            if (t[p] == '\\')
                ++p;
        }
        return p < n && t[p] == '"' ? p + 1 : qMin(p, n);
    }
    if (ch == '\'' && !(i > 0 && wordChar(t[i - 1]))) {     // (1'000'000 is a number)
        int p = i + 1;
        for (; p < n && t[p] != '\'' && t[p] != '\n'; ++p) {
            if (t[p] == '\\')
                ++p;
        }
        return p < n && t[p] == '\'' ? p + 1 : i;
    }
    if (ch == '#') {
        int b = i - 1;
        while (b >= 0 && (t[b] == ' ' || t[b] == '\t'))
            --b;
        if (b < 0 || t[b] == '\n') {
            for (int e = i;;) {
                e = t.indexOf('\n', e);
                if (e < 0)
                    return n;
                if (t[e - 1] != '\\')
                    return e;
                ++e;        // the line goes on
            }
        }
    }
    return i;
}

// Where the brace opened at t[i] is closed (t.size(): nowhere). A brace that
// begins a line no further in than `indent` closes it whatever was counted:
// an #if and its #else may each open one that is closed once.
int closingBrace(const QString &t, int i, int indent = -1)
{
    int depth = 0;
    bool first = false;     // nothing but space on this line so far
    int width = 0;
    for (int p = i; p < t.size();) {
        const QChar ch = t[p];
        if (ch == '\n') {
            first = true;
            width = 0;
            ++p;
            continue;
        }
        if (first && (ch == ' ' || ch == '\t')) {
            width += ch == '\t' ? 4 - width % 4 : 1;
            ++p;
            continue;
        }
        const int after = pastNonCode(t, p);
        if (after > p) {
            first = false;
            p = after;
            continue;
        }
        if (ch == '{')
            ++depth;
        else if (ch == '}' && (--depth == 0 || (first && width <= indent)))
            return p;
        first = false;
        ++p;
    }
    return t.size();
}

// What a brace opens, going by what stands before it.
enum Braced { Function, Scope, Values };

Braced bracedBy(const QString &stmt, QString *name, int *arity)
{
    // the statement with what its brackets hold taken out
    QString s;
    QVector<QPair<int, int>> groups;        // where in stmt each of them was
    int depth = 0, open = 0;
    for (int i = 0; i < stmt.size(); ++i) {
        const QChar ch = stmt[i];
        if (ch == '(') {
            if (depth++ == 0) {
                open = i + 1;
                s += '(';
            }
        }
        else if (ch == ')') {
            if (depth > 0 && --depth == 0) {
                groups.append({open, i});
                s += ')';
            }
        }
        else if (depth == 0)
            s += ch;
    }
    s = s.trimmed();
    if (depth > 0 || s.endsWith('='))
        return Values;
    // A name, its arguments, and nothing after them that a function's head
    // does not have: const and the like, `-> type`, a constructor's `: a(1), b{2}`.
    static const QRegularExpression head(
        R"(^.*?(?<![\w:~])(?!(?:if|for|while|switch|catch|return|sizeof|decltype|alignas|alignof|defined|else|do|new|delete|throw|requires|static_assert|__attribute__|__declspec)\b))"
        R"((?<name>(?:[A-Za-z_]\w*(?:<[^<>()]*>)?\s*::\s*)*~?\s*(?:operator\s*(?:\(\)|\[\]|[^\w\s()\x22\x27]+|\s+[\w:<>*&\s]+?)|[A-Za-z_]\w*))\s*\(\)\s*)"
        R"((?:(?:noexcept\s*\(\)|throw\s*\(\)|(?:const|volatile|noexcept|override|final|mutable|try)\b|&&?)\s*)*)"
        R"((?:->\s*(?:[^:{};]|::)*?)?)"
        R"((?<init>:\s*(?:[\w:<>.]+\s*(?:\(\)|\{\})\s*,\s*)*[\w:<>.]+\s*(?:\(\)|\{\})?)?\s*$)",
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch m = head.match(s);
    if (m.hasMatch()) {
        if (!m.captured("init").isEmpty() && (wordChar(s.back()) || s.back() == '>'))
            return Values;      // `: m_size{`: what one of its members starts as
        *name = m.captured("name").remove(QRegularExpression(R"(\s+)"));
        const QPair<int, int> args = groups.value(s.left(m.capturedEnd("name")).count('('));
        *arity = 0;
        QString entry;
        int in = 0;
        auto push = [&] {
            const QString t = entry.trimmed();
            *arity += !t.isEmpty() && !(t == "void" && *arity == 0);
            entry.clear();
        };
        for (int i = args.first; i < args.second; ++i) {
            const QChar ch = stmt[i];
            if (ch == '(' || ch == '[' || ch == '{' || ch == '<')
                ++in;
            else if (ch == ')' || ch == ']' || ch == '}' || ch == '>')
                --in;
            if (ch == ',' && in == 0)
                push();
            else
                entry += ch;
        }
        push();
        return Function;
    }
    static const QRegularExpression scope(R"(\b(?:namespace|class|struct|union|enum)\b|^extern\b)");
    return scope.match(s).hasMatch() ? Scope : Values;
}

// The name of the class, struct, union or enum a statement opens ("": it has
// none, or it is something else: a namespace, extern "C").
QString scopeName(const QString &stmt)
{
    int end = stmt.size();      // what it is made from comes after a colon that stands alone
    for (int i = 0; i < stmt.size(); ++i) {
        if (stmt[i] == ':' && !(i + 1 < stmt.size() && stmt[i + 1] == ':') && !(i > 0 && stmt[i - 1] == ':')) {
            end = i;
            break;
        }
    }
    static const QRegularExpression word(R"([A-Za-z_]\w*)");
    static const QSet<QString> kinds = {"class", "struct", "union", "enum"};
    QString name;
    bool kind = false;
    int depth = 0, from = 0;        // not what stands in <>: a template's arguments
    const QString head = stmt.left(end);
    for (auto it = word.globalMatch(head); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        for (; from < m.capturedStart(0); ++from)
            depth += head[from] == '<' ? 1 : head[from] == '>' ? -1 : 0;
        if (depth > 0)
            continue;
        const QString w = m.captured(0);
        if (kinds.contains(w)) {
            kind = true;
            name.clear();
        }
        else if (w != "final" && kind)
            name = w;
    }
    return name;
}

// C and C++: a name, its arguments in brackets, and a body in braces, to where
// those are closed. Looked for wherever functions are written: in the file
// itself, a namespace, a class. What is in a function's own braces is its own.
// scopes: the classes (structs, enums) that have a name, as they are met.
QVector<Found> cpp(const QStringList &lines, QVector<Found> *scopes = nullptr)
{
    const QString t = lines.join('\n');
    QVector<int> starts = {0};
    for (int i = 0; i < t.size(); ++i) {
        if (t[i] == '\n')
            starts.append(i + 1);
    }
    auto lineOf = [&](int at) { return int(std::upper_bound(starts.begin(), starts.end(), at) - starts.begin()) - 1; };
    static const QRegularExpression access(R"((?:^|\s)(?:public|private|protected|signals|Q_SIGNALS)(?:\s+(?:slots|Q_SLOTS))?\s*$)");

    QVector<Found> out;
    QString stmt;           // the statement so far: no comments, strings emptied, braces that hold values as {}
    int began = -1, paren = 0;
    auto fresh = [&] {
        stmt.clear();
        began = -1;
        paren = 0;
    };
    for (int i = 0; i < t.size();) {
        const int after = pastNonCode(t, i);
        if (after > i) {
            stmt += t[i] == '"' ? QStringLiteral("\"\"") : t[i] == '\'' ? QStringLiteral("''") : QStringLiteral(" ");
            i = after;
            continue;
        }
        const QChar ch = t[i];
        if (ch == '{') {
            QString name;
            int arity = 0;
            const Braced what = paren > 0 ? Values : bracedBy(stmt, &name, &arity);
            if (what == Scope) {
                const QString named = scopes && began >= 0 ? scopeName(stmt) : QString();
                if (!named.isEmpty()) {
                    const int first = lineOf(began);
                    const int close = closingBrace(t, i, indentWidth(lines[first], 4));
                    Found r;
                    r.name = named;
                    r.line = first + 1;
                    r.body = lines.mid(first, lineOf(qMin(close, t.size() - 1)) - first + 1);
                    scopes->append(r);
                }
                fresh();
                ++i;
                continue;
            }
            if (what == Function) {
                const int first = lineOf(began);
                const int close = closingBrace(t, i, indentWidth(lines[first], 4));
                Found r;
                r.name = name;
                r.arity = arity;
                r.line = first + 1;
                r.body = lines.mid(first, lineOf(qMin(close, t.size() - 1)) - first + 1);
                r.depth = indentDepth(r.body, 1);
                out.append(r);
                fresh();
                i = close + 1;
                continue;
            }
            i = closingBrace(t, i) + 1;
            stmt += "{}";
            int next = i;       // does the statement go on after them?
            for (; next < t.size(); ++next) {
                const int past = pastNonCode(t, next);
                if (past > next)
                    next = past - 1;
                else if (!t[next].isSpace())
                    break;
            }
            if (paren == 0 && !(next < t.size() && QStringLiteral(";,=.([{").contains(t[next])))
                fresh();
            continue;
        }
        if (ch == '}' || (ch == ';' && paren == 0)
            || (ch == ':' && paren == 0 && !(i + 1 < t.size() && t[i + 1] == ':') && access.match(stmt).hasMatch())) {
            fresh();
            ++i;
            continue;
        }
        if (ch == '(')
            ++paren;
        else if (ch == ')')
            paren = qMax(0, paren - 1);
        if (began < 0 && !ch.isSpace())
            began = i;
        stmt += ch;
        ++i;
    }
    return out;
}

// ---- bash ----------------------------------------------------------------------------
// `name() {` or `function name {`, to the } that stands where its head does.
// It names no arguments: the furthest of $1 to $9 it reads is how many it has.
QVector<Found> shell(const QStringList &lines)
{
    static const QRegularExpression head(
        R"(^[ \t]*(?:function[ \t]+([A-Za-z_][\w:.-]*)[ \t]*(?:\([ \t]*\))?|([A-Za-z_][\w:.-]*)[ \t]*\([ \t]*\))[ \t]*(\{.*)?$)");
    static const QRegularExpression argument(R"(\$\{?([1-9]))");
    QVector<Found> out;
    const int n = lines.size();
    for (int i = 0; i < n; ++i) {
        const QRegularExpressionMatch m = head.match(lines[i]);
        if (!m.hasMatch())
            continue;
        int open = i;       // the line its brace is on
        if (m.captured(3).isEmpty()) {
            for (open = i + 1; open < n && blank(lines[open]); ++open) { }
            if (open >= n || !lines[open].trimmed().startsWith('{'))
                continue;
        }
        const int indent = indentWidth(lines[i], 8);
        const QString first = lines[open].trimmed();
        int end = -1;
        if (first.endsWith('}') && first.count('{') == first.count('}'))
            end = open;         // all of it on one line
        for (int j = open + 1; end < 0 && j < n; ++j) {
            if (lines[j].trimmed().startsWith('}') && indentWidth(lines[j], 8) <= indent)
                end = j;
        }
        if (end < 0)
            continue;
        Found r;
        r.name = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
        r.line = i + 1;
        r.body = lines.mid(i, end - i + 1);
        for (auto it = argument.globalMatch(r.body.join('\n')); it.hasNext();)
            r.arity = qMax(r.arity, it.next().captured(1).toInt());
        r.depth = indentDepth(r.body, 1);
        out.append(r);
        i = end;
    }
    return out;
}

// ---- R ---------------------------------------------------------------------------------
// `name <- function(...)`, to where the braces it opens are closed; one
// without braces is the line of what it comes to. As in Python, a function
// made inside another is one of its own as well.
QVector<Found> rlang(const QStringList &lines)
{
    static const QRegularExpression head(R"(^[ \t]*([A-Za-z.][\w.]*|`[^`]+`)[ \t]*(?:<<?-|=)[ \t]*function[ \t]*\()");
    QVector<Found> out;
    const int n = lines.size();
    for (int i = 0; i < n; ++i) {
        const QRegularExpressionMatch m = head.match(lines[i]);
        if (!m.hasMatch())
            continue;
        Found r;
        r.name = m.captured(1);
        if (r.name.startsWith('`'))
            r.name = r.name.mid(1, r.name.size() - 2);
        r.line = i + 1;
        r.dots = true;
        enum { Arguments, After, Body } stage = Arguments;
        int depth = 0, braces = 0, end = -1;
        QChar quote;        // the string it is in, which may run over lines
        QString entry;
        auto push = [&] {
            r.arity += !entry.trimmed().isEmpty();
            entry.clear();
        };
        for (int j = i; j < n && end < 0; ++j) {
            const QString &l = lines[j];
            for (int p = j == i ? m.capturedEnd(0) - 1 : 0; p < l.size() && end < 0; ++p) {
                const QChar ch = l[p];
                if (!quote.isNull()) {
                    if (ch == '\\')
                        ++p;
                    else if (ch == quote)
                        quote = QChar();
                    continue;
                }
                if (ch == '#')
                    break;
                if (stage == After) {       // the first thing after its arguments: a brace, or what it comes to
                    if (ch.isSpace())
                        continue;
                    if (ch != '{') {
                        end = j;
                        break;
                    }
                    stage = Body;
                    braces = 1;
                    continue;
                }
                if (ch == '"' || ch == '\'' || ch == '`') {
                    quote = ch;
                    entry += ch;
                }
                else if (stage == Body) {
                    if (ch == '{')
                        ++braces;
                    else if (ch == '}' && --braces == 0)
                        end = j;
                }
                else if (ch == '(' || ch == '[' || ch == '{') {
                    if (depth++ >= 1)
                        entry += ch;
                }
                else if (ch == ')' || ch == ']' || ch == '}') {
                    if (--depth == 0) {
                        push();
                        stage = After;
                    }
                    else
                        entry += ch;
                }
                else if (ch == ',' && depth == 1)
                    push();
                else
                    entry += ch;
            }
        }
        if (end < 0)
            continue;
        r.body = lines.mid(i, end - i + 1);
        r.depth = indentDepth(r.body, 1);
        out.append(r);
    }
    return out;
}

// Python and GDScript: `class Name`, and what is indented under it. A script
// of GDScript that says its class_name is that class, all of it.
QVector<Found> classes(const QStringList &lines, Lang which)
{
    static const QRegularExpression head(R"(^[ \t]*class[ \t]+([A-Za-z_]\w*))");
    static const QRegularExpression whole(R"(^class_name[ \t]+([A-Za-z_]\w*))");
    const QVector<bool> in = which == Py ? insideString(lines) : QVector<bool>(lines.size(), false);
    QVector<Found> out;
    const int n = lines.size();
    for (int i = 0; i < n; ++i) {
        if (in[i])
            continue;
        Found r;
        r.line = i + 1;
        int end = i;
        QRegularExpressionMatch m = which == Gd ? whole.match(lines[i]) : QRegularExpressionMatch();
        if (m.hasMatch()) {
            for (int j = i + 1; j < n; ++j) {
                if (!blank(lines[j]))
                    end = j;
            }
        }
        else {
            m = head.match(lines[i]);
            if (!m.hasMatch())
                continue;
            const int indent = indentWidth(lines[i], 8);
            for (int j = i + 1; j < n; ++j) {
                const QString t = lines[j].trimmed();
                if (in[j])
                    end = j;
                if (in[j] || t.isEmpty() || t.startsWith('#'))
                    continue;
                if (indentWidth(lines[j], 8) <= indent)
                    break;
                end = j;
            }
        }
        r.name = m.captured(1);
        r.body = lines.mid(i, end - i + 1);
        out.append(r);
    }
    return out;
}

// The functions of a text in a language whose functions are known; and, where
// the language has them, its classes.
QVector<Found> functions(const QStringList &lines, Lang which, QVector<Found> *scopes = nullptr)
{
    if (scopes && (which == Py || which == Gd))
        *scopes = classes(lines, which);
    switch (which) {
    case NoLang: return {};
    case Py: return python(lines);
    case Cpp: return cpp(lines, scopes);
    case Sh: return shell(lines);
    case R: return rlang(lines);
    default: return byHead(lines, which);
    }
}

// A text whose language nobody named: whichever has the most functions in it
// (of two that have as many, the one named first here).
Lang guess(const QStringList &lines)
{
    Lang best = NoLang;
    int most = 0;
    for (Lang which : {Py, Gd, Lua, Jsfx, Cpp, Sh, R}) {
        int n = 0;
        if (which == Cpp || which == Sh || which == R)
            n = functions(lines, which).size();
        else {
            for (const QString &l : lines)
                n += headOf(which).match(l).hasMatch();
        }
        if (n > most) {
            most = n;
            best = which;
        }
    }
    return best;
}

// ---- what the columns read of one -----------------------------------------------
// A word as a push on one of `dim` directions, one way or the other.
void hashInto(float *v, int dim, const QString &word)
{
    const QByteArray h = QCryptographicHash::hash(word.toUtf8(), QCryptographicHash::Md5);
    v[uchar(h[15]) % dim] += (uchar(h[14]) & 1) ? 1.0f : -1.0f;
}

bool unitLength(float *v, int dim)
{
    float n = 0;
    for (int i = 0; i < dim; ++i)
        n += v[i] * v[i];
    if (n <= 0)
        return false;
    n = std::sqrt(n);
    for (int i = 0; i < dim; ++i)
        v[i] /= n;
    return true;
}

// Marks: how many of each kind of punctuation a line of code has; the last is
// numbers (not digits inside names).
void countMarks(const QString &c, int count[10])
{
    QChar before = '\n';
    for (const QChar ch : c) {
        switch (ch.unicode()) {
        case '(': ++count[0]; break;
        case '.': ++count[1]; break;
        case ',': ++count[2]; break;
        case '=': ++count[3]; break;
        case ':': ++count[4]; break;
        case '-': case '+': case '*': case '/': case '%': ++count[5]; break;
        case '<': case '>': case '!': case '&': case '|': ++count[6]; break;
        case '[': case '{': ++count[7]; break;
        case '"': case '\'': ++count[8]; break;
        default:
            if (ch.unicode() < 128 && ch.isDigit() && !wordChar(before) && before != '.')
                ++count[9];
        }
        before = ch;
    }
}

// A line of code without its comment, and the space it ends in.
QString codeOf(const QString &line, const QString &comment)
{
    QString c = line.section(comment, 0, 0);
    while (!c.isEmpty() && c.back().isSpace())
        c.chop(1);
    return c;
}

Recall::Unit featurise(const Found &r, const QString &comment)
{
    Recall::Unit u;
    u.name = r.name;
    u.line = r.line;
    const bool named = !r.name.isEmpty();

    // shape
    static const QRegularExpression branch(R"(\b(if|elif|else if|for|while|try|except|case|match)\b|\?)");
    int branches = 0;
    for (auto it = branch.globalMatch(r.body.join('\n')); it.hasNext(); it.next())
        ++branches;
    float *f = u.f + kAt[Recall::Shape];
    f[0] = std::log1p(float(r.body.size()));
    f[1] = r.arity;
    f[2] = r.depth;
    f[3] = std::log1p(float(branches));
    u.has |= 1 << Recall::Shape;

    // vocab: the words of its name (the part after the last dot or ::, which is its owner's)
    if (named) {
        static const QRegularExpression word(R"([A-Z]?[a-z]+|[A-Z]+(?![a-z])|\d+)");
        QString name = r.name.section("::", -1);
        if (!r.dots)
            name = name.section('.', -1);
        name.replace('_', ' ');
        f = u.f + kAt[Recall::Vocab];
        for (auto it = word.globalMatch(name); it.hasNext();) {
            const QString w = it.next().captured(0).toLower();
            if (w.size() > 1)
                hashInto(f, kDims[Recall::Vocab], w);
        }
        if (unitLength(f, kDims[Recall::Vocab]))
            u.has |= 1 << Recall::Vocab;
    }

    // body: the names it uses (not its own, on its first line)
    QSet<QString> names;
    for (int i = named ? 1 : 0; i < r.body.size(); ++i) {
        const QString &l = r.body[i];
        for (int p = 0; p < l.size(); ++p) {
            const QChar ch = l[p];
            if (!(ch == '_' || (ch.unicode() < 128 && ch.isLetter())))
                continue;
            int e = p + 1;
            while (e < l.size() && wordChar(l[e]))
                ++e;
            if (e - p >= 3) {
                names.insert(l.mid(p, e - p));
                p = e - 1;
            }
        }
    }
    f = u.f + kAt[Recall::Body];
    for (const QString &name : names)
        hashInto(f, kDims[Recall::Body], name);
    if (unitLength(f, kDims[Recall::Body]))
        u.has |= 1 << Recall::Body;

    // What an eye sees of it without reading: the code, with comments and empty lines gone.
    QStringList code;
    for (const QString &l : r.body) {
        const QString c = codeOf(l, comment);
        if (!c.isEmpty())
            code.append(c);
    }
    if (code.isEmpty())
        return u;

    // edge: how far in each line starts, counted in the function's own levels (so
    // tabs or spaces, flush or indented, look the same), at eight heights down it
    QVector<int> indents;
    for (const QString &c : code)
        indents.append(indentWidth(c, 4));
    QVector<int> levels = indents;
    std::sort(levels.begin(), levels.end());
    levels.erase(std::unique(levels.begin(), levels.end()), levels.end());
    QVector<float> lv;
    for (int w : indents)
        lv.append(float(levels.indexOf(w)));
    const int bands = kDims[Recall::Edge] - 1, n = lv.size();
    f = u.f + kAt[Recall::Edge];
    if (n >= bands) {
        int at = 0;
        for (int b = 0; b < bands; ++b) {
            const int size = n / bands + (b < n % bands);
            float sum = 0;
            for (int i = 0; i < size; ++i)
                sum += lv[at + i];
            f[b] = sum / size;
            at += size;
        }
    }
    else {      // shorter than that: stretched
        for (int b = 0; b < bands; ++b) {
            const float x = (b + 0.5f) / bands * n - 0.5f;      // where this height falls among its lines
            const int lo = qBound(0, int(std::floor(x)), n - 1), hi = qMin(lo + 1, n - 1);
            const float t = qBound(0.0f, x - lo, 1.0f);
            f[b] = x <= 0 ? lv[0] : lv[lo] + (lv[hi] - lv[lo]) * t;
        }
    }
    f[bands] = std::log1p(float(n));
    u.has |= 1 << Recall::Edge;

    // marks: how many of each kind of punctuation
    int count[10] = {};
    for (const QString &c : code)
        countMarks(c, count);
    f = u.f + kAt[Recall::Marks];
    for (int i = 0; i < 10; ++i)
        f[i] = std::log1p(float(count[i]));
    u.has |= 1 << Recall::Marks;
    return u;
}

int linesOf(const Recall::Unit &u) { return qRound(std::expm1(u.f[0])); }

// ---- what a function says of itself ------------------------------------------------
QString tidy(QString s, int most)
{
    s = s.simplified();
    return s.size() > most ? s.left(most - 1) + QChar(0x2026) : s;
}

// A line of comment, without what marks it as one ("": it says nothing, a rule or a banner's edge).
QString commentText(QString l)
{
    static const QRegularExpression edges(R"(^[\s#/*;!<\-=~]+|[\s#/*\-=~]+$)");
    l.remove(edges);
    static const QRegularExpression letter(R"([A-Za-z])");
    return l.contains(letter) ? l : QString();
}

// Its head as one line, to where its brackets close; the first line of what is
// written about it (the string it begins with, or else the comment over it, or
// else the comment it begins with); and its text as a number.
// lines: the text it is in, where it is at r.line.
void describe(const QStringList &lines, const Found &r, Lang which, const QString &comment, QString *head, QString *doc, quint64 *same)
{
    int after = qMin(1, r.body.size());
    if (!r.name.isEmpty()) {
        QString h;
        int open = 0;
        bool any = false;
        for (after = 0; after < r.body.size() && after < 12;) {
            const QString l = codeOf(r.body[after++], comment);
            h += (h.isEmpty() ? "" : " ") + l.trimmed();
            for (const QChar ch : l) {
                open += ch == '(' ? 1 : ch == ')' ? -1 : 0;
                any = any || ch == '(';
            }
            if (!any || open <= 0)
                break;
        }
        while (h.endsWith('{') || h.endsWith(':') || h.endsWith(' '))
            h.chop(1);
        if (head)
            *head = tidy(h, 160);
    }
    if (doc) {
        QString d;
        auto isComment = [&](const QString &l) {
            const QString t = l.trimmed();
            return t.startsWith(comment) || (which == Cpp && (t.startsWith("/*") || t.startsWith('*')));
        };
        // the string it begins with
        int first = after;
        while (first < r.body.size() && blank(r.body[first]))
            ++first;
        static const QRegularExpression quotes(R"(^[rRbBuU]?("""|'''))");
        if ((which == Py || which == Gd) && first < r.body.size() && !r.name.isEmpty()) {
            QString t = r.body[first].trimmed();
            const QRegularExpressionMatch m = quotes.match(t);
            if (m.hasMatch()) {
                t = t.mid(m.capturedLength());
                for (int i = first + 1; t.trimmed().isEmpty() && i < r.body.size() && i < first + 3; ++i)
                    t = r.body[i].trimmed();
                const int end = t.indexOf(m.captured(1));
                d = (end >= 0 ? t.left(end) : t).trimmed();
            }
        }
        // the comment over it
        if (d.isEmpty() && !r.name.isEmpty()) {
            int top = r.line - 1;       // (from 0: the line over its head)
            while (top > 0 && top - 1 < lines.size() && (lines[top - 1].trimmed().startsWith('@') || lines[top - 1].trimmed().startsWith("template")))
                --top;
            const int bottom = top;
            while (top > 0 && top - 1 < lines.size() && isComment(lines[top - 1]))
                --top;
            for (int i = top; i < bottom && d.isEmpty(); ++i)
                d = commentText(lines[i]);
        }
        // the comment it begins with
        for (int i = first; d.isEmpty() && i < r.body.size() && i < first + 3 && isComment(r.body[i]); ++i)
            d = commentText(r.body[i]);
        *doc = tidy(d, 200);
    }
    if (same) {
        QStringList body = r.body;
        while (body.size() > 1 && (blank(body.last()) || (which != Py && !r.name.isEmpty() && body.last().trimmed().startsWith(comment))))
            body.removeLast();
        quint64 h = 1469598103934665603ULL;
        int said = 0;
        for (const QString &l : body) {
            const QString t = l.trimmed();
            if (t.isEmpty())
                continue;
            ++said;
            for (const QChar ch : t) {
                h ^= ch.unicode();
                h *= 1099511628211ULL;
            }
            h ^= 10;
            h *= 1099511628211ULL;
        }
        *same = said ? (h ? h : 1) : 0;
    }
}

// ---- what the columns read of one line -----------------------------------------
// A name as a number that is the same wherever and whenever it is worked out.
quint64 nameHash(const QString &name)
{
    quint64 h = 1469598103934665603ULL;
    for (const QChar ch : name) {
        h ^= ch.unicode();
        h *= 1099511628211ULL;
    }
    return h;
}

// A line's ink: ten marks of four bits each, then six bits of how many words,
// then two of its step (0: as far in as the line before, 1: further, 2: back out).
const quint64 kMarksOf = (quint64(1) << 40) - 1;
int wordsOf(quint64 ink) { return int(ink >> 40) & 63; }
int stepOf(quint64 ink) { return int(ink >> 46) & 3; }
int bitsOf(quint32 v)
{
    int n = 0;
    for (; v; v &= v - 1)
        ++n;
    return n;
}

// The lines of code among these, the first of which is line `first` of its
// file. uses: the names in them, and on how many lines each.
void lineReadings(const QStringList &lines, const QString &comment, int first, QVector<Recall::Line> *out, QHash<quint64, int> *uses)
{
    int before = -1;        // how far in the line of code before this one starts
    QVector<quint64> named;
    for (int i = 0; i < lines.size(); ++i) {
        const QString c = codeOf(lines[i], comment);
        int words = 0;
        quint32 names = 0;
        named.clear();
        for (int p = 0; p < c.size(); ++p) {
            if (!wordChar(c[p]))
                continue;
            int e = p + 1;
            while (e < c.size() && wordChar(c[e]))
                ++e;
            ++words;
            if (e - p >= 3 && (c[p] == '_' || (c[p].unicode() < 128 && c[p].isLetter()))) {
                const quint64 h = nameHash(c.mid(p, e - p));
                names |= quint32(1) << ((h ^ (h >> 29)) & 31);
                if (uses && !named.contains(h))
                    named.append(h);
            }
            p = e - 1;
        }
        if (!words)
            continue;       // nothing, or a brace alone
        int count[10] = {};
        countMarks(c, count);
        Recall::Line l;
        for (int d = 0; d < 10; ++d)
            l.ink |= quint64(qMin(count[d], 15)) << (4 * d);
        l.ink |= quint64(qMin(words, 63)) << 40;
        const int in = indentWidth(lines[i], 4);
        l.ink |= quint64(before < 0 || in == before ? 0 : in > before ? 1 : 2) << 46;
        before = in;
        l.names = names;
        l.line = quint32(first + i);
        out->append(l);
        for (quint64 h : named)
            ++(*uses)[h];
    }
}

// How near two lines' marks are: 1 the same, less than 0 they contradict
// (as a function's do: counts taken as their logarithms).
float marksNear(quint64 a, quint64 b)
{
    a &= kMarksOf;
    b &= kMarksOf;
    if (a == b)
        return 1;
    static float near[16][16];
    static bool made = false;
    if (!made) {
        const float tol = kTol[kAt[Recall::Marks]];
        for (int x = 0; x < 16; ++x) {
            for (int y = 0; y < 16; ++y) {
                const float off = std::fabs(std::log1p(float(x)) - std::log1p(float(y)));
                near[x][y] = off > 2 * tol ? -1 : qMax(0.0f, 1 - off / tol);
            }
        }
        made = true;
    }
    float sum = 0;
    for (int d = 0; d < 10; ++d, a >>= 4, b >>= 4) {
        const float n = near[a & 15][b & 15];
        if (n < 0)
            return -1;
        sum += n;
    }
    return sum / 10;
}

// How much a line has in it to be told by: its marks and its names.
float substanceOf(const Recall::Line &l)
{
    int n = bitsOf(l.names);
    for (quint64 m = l.ink & kMarksOf; m; m >>= 4)
        n += int(m & 15);
    return float(n);
}

// Words of the languages themselves: nobody gave them, and they are everywhere.
bool languageWord(const QString &word)
{
    static const QStringList words = QString(
        "False None True and assert async await break case catch class const continue def del delete elif else enum except "
        "export extends extern false final finally for from func function global goto import include inline lambda local "
        "match namespace new nil not null nullptr operator override pass private protected public raise repeat return self "
        "signal sizeof static struct super switch template then this throw true try typedef typename union until using var "
        "virtual void while with yield done esac elseif endif auto bool char double float int long short unsigned signed "
        "print echo exit define ifdef ifndef pragma onready preload tool library require TRUE FALSE NULL").split(' ');
    static const QSet<QString> set(words.begin(), words.end());
    return set.contains(word);
}

// ---- a folder's files -------------------------------------------------------------
bool otherPeoples(const QString &dir)      // a folder that is not looked into
{
    static const QSet<QString> skip = {"venv", "env", "flyenv", "node_modules", "__pycache__", "site-packages", "dist", "build",
                                       "builds", "thirdparty", "third_party", "vendor", "deps", "archive"};
    return skip.contains(dir);
}

bool isRead(const QString &suffix)          // a file that is read, by its suffix (in small letters)
{
    static const QSet<QString> read = {"py", "gd", "lua", "jsfx", "jsfx-inc", "md", "markdown",
                                       "cpp", "cc", "cxx", "c", "h", "hpp", "hh", "hxx", "sh", "bash", "r"};
    return read.contains(suffix);
}

// repos: the folders among them that are git checkouts ("": the root itself).
void walk(const QDir &root, const QString &under, QStringList *files, int *seen, QStringList *repos)
{
    const QDir dir(under.isEmpty() ? root.path() : root.filePath(under));
    if (QFileInfo::exists(dir.filePath(".git")))
        repos->append(under);
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &e : entries) {
        if (++*seen > 200000)
            return;
        const QString name = e.fileName(), rel = under.isEmpty() ? name : under + "/" + name;
        if (name.startsWith('.'))
            continue;
        if (e.isDir()) {
            if (!e.isSymLink() && !otherPeoples(name))
                walk(root, rel, files, seen, repos);
        }
        else if (isRead(e.suffix().toLower()) && e.size() <= kLongest)
            files->append(rel);
    }
}

}  // namespace

// ---- reading -----------------------------------------------------------------------

QString Recall::columnName(int column)
{
    static const char *names[Columns] = {"shape", "vocab", "body", "edge", "marks"};
    return column >= 0 && column < Columns ? QString::fromLatin1(names[column]) : QString();
}

namespace {

QStringList linesOfText(const QString &text)
{
    QString t = text;
    t.replace("\r\n", "\n");
    return t.split('\n');
}

// All that is read of a text, or of a file.
struct Reading {
    QVector<Recall::Unit> units;
    QVector<Recall::Scope> scopes;
    QVector<Recall::Line> lines;
    QHash<quint64, int> uses;
};

// Code: its functions (see Recall::read), and with `all` its classes, lines and names as well.
// first: the line of its file that lines[0] is.
void readCode(const QStringList &lines, const QString &lang, bool whole, bool all, int first, Reading *into)
{
    Lang which = whichLang(lang);
    if (which == NoLang && lang.trimmed().isEmpty())
        which = guess(lines);
    QVector<Found> scopes;
    const QVector<Found> raws = functions(lines, which, all ? &scopes : nullptr);
    const QString comment = commentOf(lang, which);
    const int had = into->units.size();
    for (const Found &r : raws) {
        into->units.append(featurise(r, comment));
        Recall::Unit &u = into->units.last();
        describe(lines, r, which, comment, &u.head, &u.doc, &u.same);
    }
    if (into->units.size() == had && whole) {
        Found r;
        r.body = lines;
        while (!r.body.isEmpty() && blank(r.body.last()))
            r.body.removeLast();
        if (!r.body.isEmpty()) {
            r.depth = indentDepth(r.body, 0);
            into->units.append(featurise(r, comment));
            Recall::Unit &u = into->units.last();
            describe(lines, r, which, comment, nullptr, &u.doc, &u.same);
        }
    }
    for (int i = had; i < into->units.size(); ++i)
        into->units[i].line += first - 1;
    if (!all)
        return;
    for (const Found &r : scopes) {
        Recall::Scope scope;
        scope.name = r.name;
        scope.line = r.line + first - 1;
        scope.lines = r.body.size();
        describe(lines, r, which, comment, nullptr, &scope.doc, nullptr);
        into->scopes.append(scope);
    }
    lineReadings(lines, comment, first, &into->lines, &into->uses);
}

// A Jotter document: the code in its cells (what they printed is left out).
void readCells(const QStringList &lines, bool all, Reading *into)
{
    static const QRegularExpression fence(R"(^ {0,3}(`{3,}|~{3,})[ \t]*(.*)$)");
    for (int i = 0; i < lines.size(); ++i) {
        const QRegularExpressionMatch m = fence.match(lines[i]);
        if (!m.hasMatch())
            continue;
        const QString mark = m.captured(1);
        int end = i + 1;
        for (; end < lines.size(); ++end) {
            const QString l = lines[end].trimmed();
            if (l.size() >= mark.size() && l.count(mark[0]) == l.size())
                break;
        }
        const QString lang = langName(m.captured(2));
        if (lang != "output" && lang != "response" && lang != "thinking")
            readCode(lines.mid(i + 1, end - i - 1), lang, true, all, i + 2, into);
        i = end;
    }
}

// A file of a folder, going by its suffix.
Reading readFile(const QString &text, const QString &suffix)
{
    Reading r;
    if (suffix == "md" || suffix == "markdown")
        readCells(linesOfText(text), true, &r);
    else
        readCode(linesOfText(text), suffix, false, true, 1, &r);
    return r;
}

}  // namespace

QVector<Recall::Unit> Recall::read(const QString &text, const QString &lang, bool whole)
{
    Reading r;
    readCode(linesOfText(text), lang, whole, false, 1, &r);
    return r.units;
}

QVector<Recall::Unit> Recall::readDocument(const QString &markdown)
{
    Reading r;
    readCells(linesOfText(markdown), false, &r);
    return r.units;
}

QVector<Recall::Line> Recall::readLines(const QString &text, const QString &lang)
{
    Reading r;
    readCode(linesOfText(text), lang, false, true, 1, &r);
    return r.lines;
}

QVector<Recall::Scope> Recall::readScopes(const QString &text, const QString &lang)
{
    Reading r;
    readCode(linesOfText(text), lang, false, true, 1, &r);
    return r.scopes;
}

// ---- what was learned ----------------------------------------------------------------

Recall::Recall(const QString &file)
    : m_file(file.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/seen-before.dat" : file)
{
}

namespace {
bool inside(const QString &path, const QString &of)
{
    return path != of && path.startsWith(of.endsWith('/') ? of : of + "/");
}

const quint32 kMagic = 0x4a524543;      // "JREC"
const quint32 kVersion = 4;         // 1 had functions and cells only, 2 not what the files were like: they are still read;
                                    // 3 not what a function says of itself: its folders are read again, all of them
}

bool Recall::load()
{
    const QFileInfo info(m_file);
    if (!info.exists()) {
        const bool had = !m_folders.isEmpty();
        m_folders.clear();
        m_read = QDateTime();
        return had;
    }
    if (m_read.isValid() && info.lastModified() == m_read)
        return false;
    QFile f(m_file);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QDataStream in(&f);
    in.setVersion(QDataStream::Qt_5_12);
    in.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint32 magic = 0, version = 0, count = 0;
    in >> magic >> version >> count;
    if (magic != kMagic || version < 1 || version > kVersion)
        return false;
    QVector<Folder> folders;
    for (quint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        Folder folder;
        quint32 units = 0;
        in >> folder.path >> folder.when >> folder.files >> units;
        folder.units.reserve(int(qMin(units, quint32(1000000))));
        for (quint32 k = 0; k < units && in.status() == QDataStream::Ok; ++k) {
            Unit u;
            qint32 line = 0, file = 0;
            in >> u.name >> line >> file >> u.has;
            u.line = line;
            u.file = file;
            for (float &v : u.f)
                in >> v;
            if (version >= 4)
                in >> u.head >> u.doc >> u.same;
            if (u.file < 0 || u.file >= folder.files.size())
                in.setStatus(QDataStream::ReadCorruptData);
            folder.units.append(u);
        }
        const int files = folder.files.size();
        if (version >= 2) {
            quint32 scopes = 0, lines = 0, uses = 0;
            in >> scopes;
            for (quint32 k = 0; k < scopes && in.status() == QDataStream::Ok; ++k) {
                Scope sc;
                qint32 file = 0, line = 0, count = 0;
                in >> sc.name >> file >> line >> count;
                sc.file = file;
                sc.line = line;
                sc.lines = count;
                if (version >= 4)
                    in >> sc.doc;
                if (file < 0 || file >= files)
                    in.setStatus(QDataStream::ReadCorruptData);
                folder.scopes.append(sc);
            }
            in >> lines;
            folder.lines.reserve(int(qMin(lines, quint32(50000000))));
            for (quint32 k = 0; k < lines && in.status() == QDataStream::Ok; ++k) {
                Line l;
                in >> l.ink >> l.names >> l.line;
                folder.lines.append(l);
            }
            for (int k = 0; k <= files && in.status() == QDataStream::Ok; ++k) {
                qint32 at = 0;
                in >> at;
                if (at < (k ? folder.starts.last() : 0) || at > folder.lines.size())
                    in.setStatus(QDataStream::ReadCorruptData);
                folder.starts.append(at);
            }
            if (in.status() == QDataStream::Ok && folder.starts.last() != folder.lines.size())
                in.setStatus(QDataStream::ReadCorruptData);
            in >> uses;
            folder.uses.reserve(int(qMin(uses, quint32(50000000))));
            for (quint32 k = 0; k < uses && in.status() == QDataStream::Ok; ++k) {
                Use u;
                in >> u.name >> u.file >> u.lines;
                if (u.file < 0 || u.file >= files)
                    in.setStatus(QDataStream::ReadCorruptData);
                folder.uses.append(u);
            }
        }
        else
            folder.starts = QVector<int>(files + 1, 0);     // learned before lines were: it has none until it is learned again
        if (version >= 3) {
            quint32 read = 0;
            in >> read;
            folder.read.reserve(int(qMin(read, quint32(1000000))));
            for (quint32 k = 0; k < read && in.status() == QDataStream::Ok; ++k) {
                Read r;
                in >> r.file >> r.changed >> r.size;
                folder.read.append(r);
            }
        }
        if (version < 4)
            folder.read.clear();        // (no file is as it was read: refresh() reads them all)
        folders.append(folder);
    }
    if (in.status() != QDataStream::Ok)
        return false;
    // (learned before a folder inside a learned one was known to be: the one it is in has all of it)
    const QVector<Folder> all = folders;
    folders.erase(std::remove_if(folders.begin(), folders.end(), [&](const Folder &f) {
                      return std::any_of(all.begin(), all.end(), [&](const Folder &o) { return inside(f.path, o.path); });
                  }), folders.end());
    m_folders = folders;
    m_read = info.lastModified();
    return true;
}

bool Recall::save() const
{
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile f(m_file);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&f);
    out.setVersion(QDataStream::Qt_5_12);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    out << kMagic << kVersion << quint32(m_folders.size());
    for (const Folder &folder : m_folders) {
        out << folder.path << folder.when << folder.files << quint32(folder.units.size());
        for (const Unit &u : folder.units) {
            out << u.name << qint32(u.line) << qint32(u.file) << u.has;
            for (float v : u.f)
                out << v;
            out << u.head << u.doc << u.same;
        }
        out << quint32(folder.scopes.size());
        for (const Scope &sc : folder.scopes)
            out << sc.name << qint32(sc.file) << qint32(sc.line) << qint32(sc.lines) << sc.doc;
        out << quint32(folder.lines.size());
        for (const Line &l : folder.lines)
            out << l.ink << l.names << l.line;
        for (int at : folder.starts)
            out << qint32(at);
        out << quint32(folder.uses.size());
        for (const Use &u : folder.uses)
            out << u.name << u.file << u.lines;
        out << quint32(folder.read.size());
        for (const Read &r : folder.read)
            out << r.file << r.changed << r.size;
    }
    return f.commit();
}

int Recall::places() const
{
    int n = 0;
    for (const Folder &folder : m_folders)
        n += folder.units.size();
    return n;
}

// ---- the branches of a git checkout that are not the one checked out ----------------
// What is in a folder is what is checked out. What is only on another branch
// (somebody else's work, one's own of last month) is code that was written
// too, and is asked for from git: every file of every other branch that is
// not, as it is there, in what is checked out. It is a file of the folder
// under the name `its/path.py@@the/branch`, and is recognised as any other;
// it cannot be opened, having no place on the disk.
namespace {

const QString kOn = QStringLiteral("@@");

QByteArray git(const QString &repo, const QStringList &args, const QByteArray &in = QByteArray(), bool *ok = nullptr)
{
    if (ok)
        *ok = false;
    QProcess p;
    p.setProgram(QStringLiteral("git"));
    p.setArguments(QStringList{QStringLiteral("-C"), repo} + args);
    p.setStandardErrorFile(QProcess::nullDevice());
    p.start();
    if (!p.waitForStarted(3000))
        return QByteArray();
    if (!in.isEmpty())
        p.write(in);
    p.closeWriteChannel();
    if (!p.waitForFinished(120000)) {
        p.kill();
        p.waitForFinished(1000);
        return QByteArray();
    }
    if (ok)
        *ok = p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    return p.readAllStandardOutput();
}

// A number that is another one when the branches of a checkout may be: from
// when the files git keeps them in were last written. (Asking git itself is
// a program run for every checkout, every time the folders are looked through.)
qint64 refsStamp(const QString &repo)
{
    QString dir = repo + "/.git";
    if (QFileInfo(dir).isFile()) {          // a worktree, a submodule: the file says where it is
        QFile f(dir);
        if (!f.open(QIODevice::ReadOnly))
            return 0;
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (!line.startsWith("gitdir:"))
            return 0;
        dir = QDir(repo).absoluteFilePath(line.mid(7).trimmed());
    }
    quint64 h = 1469598103934665603ULL;
    QStringList of = {"HEAD", "FETCH_HEAD", "ORIG_HEAD", "packed-refs", "logs/HEAD", "refs/heads", "refs/remotes"};
    for (const QFileInfo &remote : QDir(dir + "/refs/remotes").entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        of << "refs/remotes/" + remote.fileName();
    for (const QString &name : of) {
        const QFileInfo fi(dir + "/" + name);
        h = (h ^ quint64(fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0)) * 1099511628211ULL;
    }
    return qint64(h >> 1) | 1;
}

struct Blob {
    QString name;           // in the learned folder: path@@branch
    QByteArray oid;
    qint64 size = 0;
};

// The files of the other branches of the checkout at `repo` (`under`: where
// it is in the learned folder) that are read, and are not in what is checked out.
QVector<Blob> branchFiles(const QString &repo, const QString &under)
{
    QVector<Blob> out;
    bool ok = false;
    const QByteArray head = git(repo, {"rev-parse", "--verify", "-q", "HEAD"}, QByteArray(), &ok).trimmed();
    if (!ok || head.isEmpty())
        return out;
    const QByteArray refs = git(repo, {"for-each-ref", "--sort=-committerdate", "--format=%(objectname) %(refname:short)",
                                       "refs/heads", "refs/remotes"}, QByteArray(), &ok);
    if (!ok)
        return out;
    QVector<QPair<QByteArray, QString>> branches;       // the newest first; one name for each commit
    QSet<QByteArray> commits = {head};
    for (const QByteArray &line : refs.split('\n')) {
        const int space = line.indexOf(' ');
        if (space <= 0)
            continue;
        const QByteArray commit = line.left(space);
        const QString name = QString::fromUtf8(line.mid(space + 1)).trimmed();
        if (name.isEmpty() || name == "HEAD" || name.endsWith("/HEAD") || name.contains(kOn) || commits.contains(commit))
            continue;
        commits.insert(commit);
        branches.append({commit, name});
        if (branches.size() >= 24)
            break;
    }
    if (branches.isEmpty())
        return out;
    QSet<QByteArray> have;          // what is checked out, and then what an earlier branch had
    for (const QByteArray &entry : git(repo, {"ls-tree", "-r", "-z", "HEAD"}).split('\0')) {
        const int tab = entry.indexOf('\t');
        const QList<QByteArray> word = entry.left(qMax(tab, 0)).split(' ');
        if (word.size() >= 3)
            have.insert(word[2]);
    }
    for (const auto &branch : branches) {
        for (const QByteArray &entry : git(repo, {"ls-tree", "-r", "-z", "-l", QString::fromLatin1(branch.first)}).split('\0')) {
            const int tab = entry.indexOf('\t');
            if (tab < 0)
                continue;
            const QList<QByteArray> word = entry.left(tab).simplified().split(' ');
            if (word.size() < 4 || word[1] != "blob" || have.contains(word[2]))
                continue;
            const qint64 size = word[3].toLongLong();
            const QString path = QString::fromUtf8(entry.mid(tab + 1));
            if (size > kLongest || !isRead(QFileInfo(path).suffix().toLower()) || path.contains(kOn))
                continue;
            bool read = true;
            const QStringList parts = path.split('/');
            for (int i = 0; i < parts.size() && read; ++i)
                read = !parts[i].startsWith('.') && (i == parts.size() - 1 || !otherPeoples(parts[i]));
            if (!read)
                continue;
            have.insert(word[2]);
            Blob b;
            b.name = (under.isEmpty() ? path : under + "/" + path) + kOn + branch.second;
            b.oid = word[2];
            b.size = size;
            out.append(b);
        }
    }
    return out;
}

// What those files hold, by what git calls each.
QHash<QByteArray, QByteArray> blobs(const QString &repo, const QVector<QByteArray> &oids)
{
    QHash<QByteArray, QByteArray> out;
    for (int from = 0; from < oids.size(); from += 400) {
        QByteArray ask;
        for (const QByteArray &oid : oids.mid(from, 400))
            ask += oid + '\n';
        const QByteArray all = git(repo, {"cat-file", "--batch"}, ask);
        for (int at = 0; at < all.size();) {
            const int end = all.indexOf('\n', at);
            if (end < 0)
                break;
            const QList<QByteArray> word = all.mid(at, end - at).split(' ');
            at = end + 1;
            if (word.size() < 3)
                continue;       // (missing)
            const int size = word[2].toInt();
            if (word[1] == "blob")
                out.insert(word[0], all.mid(at, size));
            at += size + 1;
        }
    }
    return out;
}

qint64 oidStamp(const QByteArray &oid) { return oid.left(15).toLongLong(nullptr, 16); }

}  // namespace

QString Recall::branchOf(const QString &file, QString *plain)
{
    const int at = file.lastIndexOf(kOn);
    if (plain)
        *plain = at < 0 ? file : file.left(at);
    return at < 0 ? QString() : file.mid(at + kOn.size());
}

QString Recall::place(const QString &folder, const QString &file, int line)
{
    QString plain;
    const QString branch = branchOf(file, &plain);
    QString said = QDir::toNativeSeparators(folder + "/" + plain);
    if (line > 0)
        said += ":" + QString::number(line);
    if (!branch.isEmpty())
        said += QStringLiteral(" [on the branch %1, not checked out]").arg(branch);
    return said;
}

// A folder read: all of it, or (was: how it was learned before) only the files
// that are not as they were then, the rest taken from what was learned of
// them. anew: how many files that was, those that are gone counted too.
// false: there is nothing in it.
bool Recall::build(const QString &path, const Folder *was, Folder *now, int *anew) const
{
    const QDir root(path);
    Folder folder;
    folder.path = root.absolutePath();
    folder.when = QDateTime::currentDateTime();
    QStringList files, repos;
    int seen = 0;
    if (root.exists())
        walk(root, QString(), &files, &seen, &repos);
    files.sort();

    // What was learned of each file before: where its part of everything begins.
    QHash<QString, int> wasRead, wasFile;
    QVector<int> unitsFrom, scopesFrom;
    QVector<QVector<Use>> usesOf;
    if (was) {
        for (int i = 0; i < was->read.size(); ++i)
            wasRead.insert(was->read[i].file, i);
        const int n = was->files.size();
        for (int i = 0; i < n; ++i)
            wasFile.insert(was->files[i], i);
        unitsFrom.fill(was->units.size(), n + 1);
        for (int i = was->units.size() - 1; i >= 0; --i)
            unitsFrom[was->units[i].file] = i;
        scopesFrom.fill(was->scopes.size(), n + 1);
        for (int i = was->scopes.size() - 1; i >= 0; --i)
            scopesFrom[was->scopes[i].file] = i;
        usesOf.resize(n);
        for (const Use &u : was->uses)
            usesOf[u.file].append(u);
    }
    int changed = 0;

    // The files of the branches that are not checked out, after the folder's
    // own. A checkout whose branches are as they were is not asked again.
    struct Other { Read read; int repo; QByteArray oid; };
    QVector<Other> others;
    QVector<Read> stamps;
    QHash<QString, QVector<int>> wasOf;         // what was learned of each checkout's branches: where in was->read
    if (was && !repos.isEmpty()) {
        for (int i = 0; i < was->read.size(); ++i) {
            const QString &name = was->read[i].file;
            if (!name.contains(kOn) || name.endsWith(kOn))
                continue;
            QString owner;
            bool owned = false;
            for (const QString &repo : repos) {
                if ((repo.isEmpty() || name.startsWith(repo + "/")) && (!owned || repo.size() > owner.size())) {
                    owner = repo;
                    owned = true;
                }
            }
            if (owned)
                wasOf[owner].append(i);
        }
    }
    QHash<QByteArray, QByteArray> texts;
    for (int r = 0; r < repos.size(); ++r) {
        const QString at = repos[r].isEmpty() ? root.absolutePath() : root.absoluteFilePath(repos[r]);
        Read stamp;
        stamp.file = repos[r] + kOn;
        stamp.changed = refsStamp(at);
        const int before = wasRead.value(stamp.file, -1);
        if (before >= 0 && stamp.changed && was->read[before].changed == stamp.changed) {
            for (int i : wasOf.value(repos[r]))
                others.append({was->read[i], r, QByteArray()});
            stamps.append(stamp);
            continue;
        }
        const QVector<Blob> found = branchFiles(at, repos[r]);
        changed += was != nullptr;
        stamps.append(stamp);
        QVector<QByteArray> ask;
        for (const Blob &b : found) {
            Read read;
            read.file = b.name;
            read.changed = oidStamp(b.oid);
            read.size = b.size;
            others.append({read, r, b.oid});
            const int had = wasRead.value(b.name, -1);
            if (had < 0 || was->read[had].changed != read.changed || was->read[had].size != read.size)
                ask.append(b.oid);
        }
        if (!ask.isEmpty()) {
            const QHash<QByteArray, QByteArray> got = blobs(at, ask);
            for (auto it = got.constBegin(); it != got.constEnd(); ++it)
                texts.insert(it.key(), it.value());
        }
    }

    for (int n = 0; n < files.size() + others.size(); ++n) {
        const Other *other = n < files.size() ? nullptr : &others[n - files.size()];
        const QString rel = other ? other->read.file : files[n];
        Read read;
        if (other)
            read = other->read;
        else {
            const QFileInfo fi(root.filePath(rel));
            read.file = rel;
            read.changed = fi.lastModified().toMSecsSinceEpoch();
            read.size = fi.size();
        }
        folder.read.append(read);
        const int before = wasRead.value(rel, -1);
        const int file = folder.files.size();
        if (before >= 0 && was->read[before].changed == read.changed && was->read[before].size == read.size) {
            const int old = wasFile.value(rel, -1);     // as it was: what was learned of it then is what there is to learn
            if (old < 0)
                continue;
            for (int i = unitsFrom[old]; i < was->units.size() && was->units[i].file == old; ++i) {
                folder.units.append(was->units[i]);
                folder.units.last().file = file;
            }
            for (int i = scopesFrom[old]; i < was->scopes.size() && was->scopes[i].file == old; ++i) {
                folder.scopes.append(was->scopes[i]);
                folder.scopes.last().file = file;
            }
            folder.starts.append(folder.lines.size());
            folder.lines += was->lines.mid(was->starts[old], was->starts[old + 1] - was->starts[old]);
            for (Use u : usesOf[old]) {
                u.file = file;
                folder.uses.append(u);
            }
            folder.files.append(rel);
            continue;
        }
        ++changed;
        QString text, plain = rel;
        if (other) {
            if (!texts.contains(other->oid))
                continue;
            text = QString::fromUtf8(texts.value(other->oid));
            branchOf(rel, &plain);
        } else {
            QFile f(root.filePath(rel));
            if (!f.open(QIODevice::ReadOnly))
                continue;
            text = QString::fromUtf8(f.readAll());
        }
        Reading r = readFile(text, QFileInfo(plain).suffix().toLower());
        if (r.units.isEmpty() && r.lines.isEmpty())
            continue;
        if (other)
            r.uses.clear();     // how much a name is used is counted in what is checked out: another branch has the same lines again
        for (Unit &u : r.units) {
            u.file = file;
            folder.units.append(u);
        }
        for (Scope &sc : r.scopes) {
            sc.file = file;
            folder.scopes.append(sc);
        }
        folder.starts.append(folder.lines.size());
        folder.lines += r.lines;
        for (auto it = r.uses.constBegin(); it != r.uses.constEnd(); ++it) {
            Use u;
            u.name = it.key();
            u.file = file;
            u.lines = quint32(it.value());
            folder.uses.append(u);
        }
        folder.files.append(rel);
    }
    folder.starts.append(folder.lines.size());
    folder.read += stamps;
    std::sort(folder.uses.begin(), folder.uses.end(), [](const Use &a, const Use &b) { return a.name != b.name ? a.name < b.name : a.file < b.file; });
    if (was) {
        QSet<QString> there(files.begin(), files.end());
        for (const Other &o : others)
            there.insert(o.read.file);
        for (const Read &r : was->read)
            changed += !r.file.endsWith(kOn) && !there.contains(r.file);
    }
    if (anew)
        *anew = changed;
    *now = folder;
    return !folder.units.isEmpty() || !folder.lines.isEmpty();
}

bool Recall::learn(const QString &path, QString *said)
{
    Folder folder;
    const bool any = build(path, nullptr, &folder, nullptr);
    const QString name = QFileInfo(folder.path).fileName();
    if (!any) {
        if (said)
            *said = QObject::tr("Nothing to learn in %1: no code, and no documents with cells.").arg(name);
        return false;
    }
    load();     // another window may have learned something since
    // A folder inside a learned one is learned already, and one that has learned
    // ones inside it is learned in their place: nothing is there twice.
    for (const Folder &f : m_folders) {
        if (!inside(folder.path, f.path))
            continue;
        if (said)
            *said = QObject::tr("%1 is in %2, which is learned: that was learned again.").arg(name, QDir::toNativeSeparators(f.path));
        return learn(f.path);
    }
    m_folders.erase(std::remove_if(m_folders.begin(), m_folders.end(),
                                   [&](const Folder &f) { return f.path == folder.path || inside(f.path, folder.path); }),
                    m_folders.end());
    m_folders.append(folder);
    const bool kept = save();
    m_read = QFileInfo(m_file).lastModified();
    if (said)
        *said = kept ? QObject::tr("Learned %1: %L2 functions and cells in %L3 files, %L4 lines of code.")
                           .arg(name).arg(folder.units.size()).arg(folder.files.size()).arg(folder.lines.size())
                     : QObject::tr("Learned %1, but could not keep it: %2 cannot be written.").arg(name, m_file);
    return true;
}

int Recall::refresh()
{
    load();
    int all = 0;
    for (Folder &folder : m_folders) {
        if (!QDir(folder.path).exists())
            continue;
        Folder now;
        int anew = 0;
        if (!build(folder.path, &folder, &now, &anew) || !anew)
            continue;       // (one that is empty now stays as it was learned, as when it is learned again by hand)
        folder = now;
        all += anew;
    }
    if (all) {
        save();
        m_read = QFileInfo(m_file).lastModified();
    }
    return all;
}

void Recall::forget(const QString &path)
{
    load();
    const QString abs = QDir(path).absolutePath();
    m_folders.erase(std::remove_if(m_folders.begin(), m_folders.end(), [&](const Folder &f) { return f.path == abs; }), m_folders.end());
    save();
    m_read = QFileInfo(m_file).lastModified();
}

// ---- recognising ---------------------------------------------------------------------

namespace {
// The files of a folder that are the file `path`: itself, and what it is on the branches not checked out.
QSet<int> ownFiles(const Recall::Folder &folder, const QString &path)
{
    QSet<int> own;
    if (path.isEmpty() || !path.startsWith(folder.path + "/"))
        return own;
    const QString rel = path.mid(folder.path.size() + 1);
    for (int i = 0; i < folder.files.size(); ++i) {
        const QString &file = folder.files[i];
        if (file.startsWith(rel) && (file.size() == rel.size() || file.midRef(rel.size()).startsWith(kOn)))
            own.insert(i);
    }
    return own;
}
}  // namespace

Recall::Answer Recall::where(const QString &code, const QString &lang, const QString &notFile) const
{
    // A function that nearly every column knows is that function. Short of
    // that (its names were changed; or the text is not a function at all, and
    // only has the outline of one), its lines are asked as well, and believed
    // where they say something else.
    Answer whole = asWhole(code, lang, notFile);
    if (whole.sure && whole.agree >= 4)
        return whole;
    Answer lines = asLines(code, lang, notFile);
    if (!lines.sure)
        return whole;
    if (whole.sure && whole.folder == lines.folder && whole.file == lines.file && whole.line >= lines.line - 1 && whole.line <= lines.to)
        return whole;
    lines.functions = whole.functions;
    return lines;
}

// The functions the text is (or the one thing, if it has none), each a touch.
Recall::Answer Recall::asWhole(const QString &code, const QString &lang, const QString &notFile) const
{
    Answer answer;
    QVector<Unit> q = read(code, lang, true);
    if (q.size() > kMost)
        q.resize(kMost);
    answer.functions = q.size();
    if (q.isEmpty() || m_folders.isEmpty())
        return answer;
    bool active[Columns] = {};
    for (const Unit &u : q) {
        for (int c = 0; c < Columns; ++c)
            active[c] |= bool(u.has & (1 << c));
    }
    for (int c = 0; c < Columns; ++c)
        answer.of += active[c];
    // A text with no function in it is not a function: it can be a cell that
    // has none either, and that is all (what it is a piece of, its lines say).
    const bool bare = q.size() == 1 && q[0].name.isEmpty();

    // Every place is where the text might begin. A column that finds nothing
    // against a place, all the way down the text, may stand by it.
    struct Place { int folder, unit; float e[Columns]; quint8 clean; };
    QVector<Place> placed;
    float top[Columns];
    std::fill(top, top + Columns, -std::numeric_limits<float>::infinity());
    const QString not_ = notFile.isEmpty() ? QString() : QFileInfo(notFile).absoluteFilePath();
    for (int fi = 0; fi < m_folders.size(); ++fi) {
        const Folder &folder = m_folders[fi];
        const QSet<int> skip = ownFiles(folder, not_);
        const QVector<Unit> &units = folder.units;
        for (int s = 0; s < units.size(); ++s) {
            if (skip.contains(units[s].file) || (bare && !units[s].name.isEmpty()))
                continue;
            Place place{fi, s, {}, 0};
            for (int c = 0; c < Columns; ++c) {
                if (!active[c])
                    continue;
                const int at = kAt[c], dims = kDims[c];
                float e = 0, close = 0;
                int steps = 0;
                bool clean = true;
                for (int k = 0; k < q.size(); ++k) {
                    if (!(q[k].has & (1 << c)))
                        continue;       // nothing to go on here: the column keeps what it thought
                    const int j = s + k;
                    if (j >= units.size() || units[j].file != units[s].file) {
                        e = kLeak * e - 1;      // moved off the end of the file
                        clean = false;
                        continue;
                    }
                    const float *a = units[j].f + at, *b = q[k].f + at;
                    float sum = 0;
                    bool no = false;
                    for (int d = 0; d < dims; ++d) {
                        const float off = std::fabs(a[d] - b[d]), tol = kTol[at + d];
                        if (off > 2 * tol) {
                            no = true;
                            break;
                        }
                        sum += qMax(0.0f, 1 - off / tol);
                    }
                    if (no) {
                        e = kLeak * e;
                        clean = false;
                    }
                    else {
                        e = kLeak * e + 1 + sum / dims;
                        close += sum / dims;
                        ++steps;
                    }
                }
                place.e[c] = e;
                if (clean && close >= kClose * steps) {
                    place.clean |= 1 << c;
                    top[c] = qMax(top[c], e);
                }
            }
            if (place.clean)
                placed.append(place);
        }
    }

    // The place the most columns stand by; between equals, the one with the most
    // evidence. The marks come first, and nothing is taken as seen without them:
    // small functions of the same name and outline are everywhere (every _ready,
    // every __init__), and it is their punctuation that tells them apart.
    const float eps = 1e-4f;
    auto stands = [&](const Place &p) {
        quint8 by = 0;
        for (int c = 0; c < Columns; ++c) {
            if ((p.clean & (1 << c)) && p.e[c] >= top[c] - eps)
                by |= 1 << c;
        }
        return by;
    };
    auto bits = [](quint8 v) { int n = 0; for (; v; v &= v - 1) ++n; return n; };
    auto total = [&](const Place &p) {
        float sum = 0;
        for (int c = 0; c < Columns; ++c)
            sum += active[c] ? p.e[c] : 0;
        return sum;
    };
    int best = -1, bestCount = 0;
    quint8 bestBy = 0;
    float bestTotal = 0;
    for (int i = 0; i < placed.size(); ++i) {
        const quint8 by = stands(placed[i]);
        const int count = bits(by);
        if (!count)
            continue;
        const float sum = total(placed[i]);
        const bool marked = by & (1 << Marks), bestMarked = bestBy & (1 << Marks);
        if (best < 0 || (marked && !bestMarked)
            || (marked == bestMarked && (count > bestCount || (count == bestCount && sum > bestTotal + eps)))) {
            best = i;
            bestCount = count;
            bestBy = by;
            bestTotal = sum;
        }
    }
    if (best < 0)
        return answer;
    for (int i = 0; i < placed.size(); ++i)
        answer.alike += i != best && stands(placed[i]) == bestBy && std::fabs(total(placed[i]) - bestTotal) <= eps;
    const Folder &folder = m_folders[placed[best].folder];
    const Unit &unit = folder.units[placed[best].unit];
    answer.agree = bestCount;
    answer.sure = bestCount >= 2 && (bestBy & (1 << Marks));
    answer.folder = folder.path;
    answer.file = folder.files.value(unit.file);
    answer.name = unit.name;
    answer.line = unit.line;
    for (int c = 0; c < Columns; ++c) {
        if (bestBy & (1 << c))
            answer.columns.append(columnName(c));
    }
    return answer;
}

// The lines of code the text is, each a touch: every line of a learned file is
// where the text might begin, and each next line of it is looked for one line
// further down. A line that is not there is passed over (the text was
// changed), as is one of the file's that the text has not, or one of the
// text's that the file has not; but only so many.
Recall::Answer Recall::asLines(const QString &code, const QString &lang, const QString &notFile) const
{
    Answer answer;
    const QStringList text = linesOfText(code);
    Lang which = whichLang(lang);
    if (which == NoLang && lang.trimmed().isEmpty())
        which = guess(text);
    QVector<Line> q;
    lineReadings(text, commentOf(lang, which), 1, &q, nullptr);
    if (q.size() > kMostLines)
        q.resize(kMostLines);
    const int n = q.size();
    if (n < kFewest || m_folders.isEmpty())
        return answer;
    const int slack = n / 5;
    // What each line has to be told by; and without its names, where a line
    // that looks like one before it (an #include under an #include) adds nothing.
    QVector<float> substance(n), blind(n);
    bool active[Columns] = {};
    active[Shape] = active[Edge] = active[Marks] = true;
    for (int k = 0; k < n; ++k) {
        substance[k] = substanceOf(q[k]);
        active[Body] |= q[k].names != 0;
        bool again = false;
        for (int b = 0; b < k && !again; ++b)
            again = ((q[b].ink ^ q[k].ink) & ((quint64(1) << 46) - 1)) == 0;
        Line bare = q[k];
        bare.names = 0;
        blind[k] = again ? 0 : substanceOf(bare);
    }
    for (int c = 0; c < Columns; ++c)
        answer.of += active[c];

    struct Place { int folder, first, last; float e[Columns]; quint8 clean; float substance, blind; };
    QVector<Place> placed;
    float top[Columns];
    std::fill(top, top + Columns, -std::numeric_limits<float>::infinity());
    const QString not_ = notFile.isEmpty() ? QString() : QFileInfo(notFile).absoluteFilePath();
    for (int fi = 0; fi < m_folders.size(); ++fi) {
        const Folder &folder = m_folders[fi];
        const QSet<int> skip = ownFiles(folder, not_);
        const Line *L = folder.lines.constData();
        for (int file = 0; file + 1 < folder.starts.size(); ++file) {
            if (skip.contains(file))
                continue;
            const int end = folder.starts[file + 1];
            for (int s = folder.starts[file]; s + n - slack <= end; ++s) {
                int at = s, miss = 0, first = -1, last = -1;
                bool missed = false;
                float e[Columns] = {}, found = 0, foundBlind = 0;
                int hit[Columns] = {}, had[Columns] = {};
                for (int k = 0; k < n; ++k) {
                    const Line &t = q[k];
                    int j = -1;
                    float marks = at < end ? marksNear(t.ink, L[at].ink) : -1;
                    if (marks >= kClose)
                        j = at;
                    else if (first >= 0 && miss < slack && at + 1 < end && (marks = marksNear(t.ink, L[at + 1].ink)) >= kClose) {
                        j = at + 1;         // the file has a line here that the text has not
                        ++miss;
                    }
                    else if (first >= 0 && missed && at - 1 > last && (marks = marksNear(t.ink, L[at - 1].ink)) >= kClose)
                        j = at - 1;         // the text had one that the file has not
                    ++had[Shape];
                    had[Body] += t.names != 0;
                    if (j < 0) {
                        if (++miss > slack)
                            break;
                        missed = true;
                        ++at;
                        continue;
                    }
                    const Line &l = L[j];
                    e[Marks] += marks;
                    const int words = wordsOf(t.ink), off = qAbs(words - wordsOf(l.ink));
                    if (off == 0 || (off == 1 && words >= 6)) {
                        ++hit[Shape];
                        e[Shape] += off ? 0.5f : 1.0f;
                    }
                    if (t.names) {
                        const float shared = float(bitsOf(t.names & l.names)) / float(bitsOf(t.names | l.names));
                        if (shared >= kNames) {
                            ++hit[Body];
                            e[Body] += shared;
                        }
                    }
                    if (first >= 0 && j == last + 1 && !missed) {      // the line before it is the one before it in the text too
                        ++had[Edge];
                        if (stepOf(t.ink) == stepOf(l.ink)) {
                            ++hit[Edge];
                            e[Edge] += 1;
                        }
                    }
                    found += substance[k];
                    foundBlind += blind[k];
                    if (first < 0)
                        first = j;
                    last = j;
                    missed = false;
                    at = j + 1;
                }
                if (miss > slack || first < 0)
                    continue;
                Place place{fi, first, last, {}, quint8(1 << Marks), found, foundBlind};
                for (int c = 0; c < Columns; ++c) {
                    place.e[c] = e[c];
                    if (c != Marks && c != Vocab && active[c] && had[c] > 0 && hit[c] >= kClose * had[c])
                        place.clean |= 1 << c;
                    if (place.clean & (1 << c))
                        top[c] = qMax(top[c], e[c]);
                }
                placed.append(place);
            }
        }
    }

    // As with functions: the place the most columns stand by, the marks among them.
    const float eps = 1e-4f;
    auto stands = [&](const Place &p) {
        quint8 by = 0;
        for (int c = 0; c < Columns; ++c) {
            if ((p.clean & (1 << c)) && p.e[c] >= top[c] - eps)
                by |= 1 << c;
        }
        return by;
    };
    auto total = [&](const Place &p) {
        float sum = 0;
        for (int c = 0; c < Columns; ++c)
            sum += p.e[c];
        return sum;
    };
    int best = -1, bestCount = 0;
    quint8 bestBy = 0;
    float bestTotal = 0;
    for (int i = 0; i < placed.size(); ++i) {
        const quint8 by = stands(placed[i]);
        if (!(by & (1 << Marks)))
            continue;
        const int count = bitsOf(by);
        const float sum = total(placed[i]);
        if (best < 0 || count > bestCount || (count == bestCount && sum > bestTotal + eps)) {
            best = i;
            bestCount = count;
            bestBy = by;
            bestTotal = sum;
        }
    }
    if (best < 0)
        return answer;
    for (int i = 0; i < placed.size(); ++i)
        answer.alike += i != best && stands(placed[i]) == bestBy && std::fabs(total(placed[i]) - bestTotal) <= eps;
    const Place &place = placed[best];
    const Folder &folder = m_folders[place.folder];
    const int file = int(std::upper_bound(folder.starts.begin(), folder.starts.end(), place.first) - folder.starts.begin()) - 1;
    // Lines whose names are the ones that were learned are known by a few of
    // them. With other names (or none) it is only their punctuation that is
    // known, which a great many lines share: there must be more to them, and
    // hardly anywhere else they could be.
    const bool named = bestBy & (1 << Body);
    answer.agree = bestCount;
    answer.sure = bestCount >= 2 && (named ? place.substance >= kSubstance : place.blind >= kSubstanceBlind && answer.alike <= kAlikeBlind);
    answer.part = true;
    answer.folder = folder.path;
    answer.file = folder.files.value(file);
    answer.line = int(folder.lines[place.first].line);
    answer.to = int(folder.lines[place.last].line);
    for (int c = 0; c < Columns; ++c) {
        if (bestBy & (1 << c))
            answer.columns.append(columnName(c));
    }
    // What they are in: the innermost function around them, or else the class.
    int span = std::numeric_limits<int>::max();
    for (const Unit &u : folder.units) {
        const int count = qRound(std::expm1(u.f[0]));
        if (u.file == file && !u.name.isEmpty() && u.line <= answer.line && answer.line < u.line + count && count < span) {
            span = count;
            answer.name = u.name;
        }
    }
    if (answer.name.isEmpty()) {
        for (const Scope &sc : folder.scopes) {
            if (sc.file == file && sc.line <= answer.line && answer.line < sc.line + sc.lines && sc.lines < span) {
                span = sc.lines;
                answer.name = sc.name;
                answer.scope = true;
            }
        }
    }
    return answer;
}

// ---- the same thing twice ---------------------------------------------------------------

QVector<Recall::Copies> Recall::copies(const QString &path, int fewest) const
{
    QVector<Copies> out;
    const QString abs = QDir(path).absolutePath();
    const Folder *folder = nullptr;
    for (const Folder &f : m_folders) {
        if (f.path == abs)
            folder = &f;
    }
    const int W = qMax(2, fewest);
    if (!folder || folder->lines.size() < 2 * W)
        return out;
    const QVector<Line> &L = folder->lines;
    const int n = L.size();

    // Every run of W lines, as one number: those that are the same have the
    // same one. Not the runs that say next to nothing (a list of #includes,
    // a table of numbers: lines that are all alike, or have little in them).
    struct Run { quint64 key; int at; };
    QVector<Run> runs;
    for (int file = 0; file + 1 < folder->starts.size(); ++file) {
        if (folder->files.value(file).contains(kOn))
            continue;       // (another branch has most of the checked-out one again: that is not the same thing twice)
        const int end = folder->starts[file + 1];
        for (int i = folder->starts[file]; i + W <= end; ++i) {
            quint64 h = 1469598103934665603ULL;
            float substance = 0;
            int different = 0;
            for (int k = 0; k < W; ++k) {
                const Line &l = L[i + k];
                for (quint64 v : {l.ink, quint64(l.names)}) {
                    h ^= v;
                    h *= 1099511628211ULL;
                    h ^= h >> 29;
                }
                substance += substanceOf(l);
                bool again = false;
                for (int b = 0; b < k && !again; ++b)
                    again = L[i + b].ink == l.ink && L[i + b].names == l.names;
                different += !again;
            }
            if (substance >= 5 * W && 2 * different > W)
                runs.append({h, i});
        }
    }
    std::sort(runs.begin(), runs.end(), [](const Run &a, const Run &b) { return a.key != b.key ? a.key < b.key : a.at < b.at; });
    auto same = [&](int a, int b) {
        for (int k = 0; k < W; ++k) {
            if (L[a + k].ink != L[b + k].ink || L[a + k].names != L[b + k].names)
                return false;
        }
        return true;
    };
    // Which runs each is the same as: its group (-1: it is the only one).
    QVector<int> group(n, -1);
    QVector<QVector<int>> members;
    for (int a = 0; a < runs.size();) {
        int b = a + 1;
        while (b < runs.size() && runs[b].key == runs[a].key && same(runs[a].at, runs[b].at))
            ++b;
        QVector<int> at;        // (one that runs into the one before it is that one again, a line on: not another place)
        for (int k = a; k < b; ++k) {
            if (at.isEmpty() || runs[k].at - at.last() >= W)
                at.append(runs[k].at);
        }
        if (at.size() >= 2) {
            for (int i : at)
                group[i] = members.size();
            members.append(at);
        }
        a = b;
    }

    // What is the same goes on for as long as the next run of each of them is
    // the same as well. Lines that were given as part of one are not the start
    // of another: three places with ten lines alike, two of which have thirty,
    // are the thirty in two and the ten in the third.
    QVector<bool> given(n, false);
    auto fileOf = [&](int i) { return int(std::upper_bound(folder->starts.begin(), folder->starts.end(), i) - folder->starts.begin()) - 1; };
    for (int i = 0; i < n; ++i) {
        if (group[i] < 0 || given[i])
            continue;
        const QVector<int> at = members[group[i]];
        int more = 1;
        for (;; ++more) {
            const int next = i + more;
            if (next >= n || group[next] < 0)
                break;
            bool all = true;
            for (int k = 0; k < at.size() && all; ++k) {
                const int m = at[k] + more;
                all = m < n && group[m] == group[next] && (k + 1 == at.size() || m + W - 1 < at[k + 1]);
            }
            if (!all)
                break;
        }
        Copies c;
        c.lines = W + more - 1;
        for (int m : at) {
            for (int k = 0; k < more; ++k)
                given[m + k] = true;
            Copies::At place;
            const int file = fileOf(m);
            place.file = folder->files.value(file);
            place.from = int(L[m].line);
            place.to = int(L[m + c.lines - 1].line);
            int span = std::numeric_limits<int>::max();     // what it is in: the innermost function around it, or else the class
            for (const Unit &u : folder->units) {
                const int count = qRound(std::expm1(u.f[0]));
                if (u.file == file && !u.name.isEmpty() && u.line <= place.from && place.from < u.line + count && count < span) {
                    span = count;
                    place.name = u.name;
                }
            }
            if (place.name.isEmpty()) {
                for (const Scope &sc : folder->scopes) {
                    if (sc.file == file && sc.line <= place.from && place.from < sc.line + sc.lines && sc.lines < span) {
                        span = sc.lines;
                        place.name = sc.name;
                        place.scope = true;
                    }
                }
            }
            c.places.append(place);
        }
        out.append(c);
    }
    std::stable_sort(out.begin(), out.end(), [](const Copies &a, const Copies &b) {
        return a.lines * (a.places.size() - 1) > b.lines * (b.places.size() - 1);
    });
    return out;
}

// ---- names -----------------------------------------------------------------------------

Recall::Known Recall::known(const QString &name) const
{
    Known k;
    if (name.size() < 3)
        return k;
    k.keyword = languageWord(name);
    // a function's name may come with its owner's before it: Kernel::evaluate, board.flip
    auto named = [&](const QString &full) {
        if (!full.endsWith(name))
            return false;
        const int before = full.size() - name.size() - 1;
        return before < 0 || full[before] == ':' || full[before] == '.';
    };
    const quint64 h = nameHash(name);
    for (const Folder &folder : m_folders) {
        for (const Unit &u : folder.units) {
            if (!u.name.isEmpty() && named(u.name))
                k.defined.append({folder.path, folder.files.value(u.file), u.name, u.line, false, u.head, u.doc, u.same, linesOf(u)});
        }
        for (const Scope &sc : folder.scopes) {
            if (sc.name == name)
                k.defined.append({folder.path, folder.files.value(sc.file), sc.name, sc.line, true, QString(), sc.doc, 0, sc.lines});
        }
        auto it = std::lower_bound(folder.uses.begin(), folder.uses.end(), h, [](const Use &u, quint64 v) { return u.name < v; });
        for (; it != folder.uses.end() && it->name == h; ++it) {
            k.lines += int(it->lines);
            ++k.files;
            k.most.append({folder.path + "/" + folder.files.value(it->file), int(it->lines)});
        }
    }
    std::stable_sort(k.most.begin(), k.most.end(), [](const QPair<QString, int> &a, const QPair<QString, int> &b) { return a.second > b.second; });
    return k;
}

int Recall::used(const QString &name) const
{
    const QString last = name.section(QRegularExpression("::|\\."), -1);
    const quint64 h = nameHash(last);
    int lines = 0;
    for (const Folder &folder : m_folders) {
        auto it = std::lower_bound(folder.uses.begin(), folder.uses.end(), h, [](const Use &u, quint64 v) { return u.name < v; });
        for (; it != folder.uses.end() && it->name == h; ++it)
            lines += int(it->lines);
    }
    return lines;
}

// ---- looked up, as in a reference ----------------------------------------------------

namespace {

// The words in a name or a sentence, small, each cut back to its stem (walls: wall, writing: writ).
QStringList wordsIn(const QString &text)
{
    static const QRegularExpression hump("([a-z0-9])([A-Z])");
    static const QRegularExpression apart("[^A-Za-z0-9]+");
    static const QStringList ends = {"ing", "ers", "er", "ed", "es", "s"};
    QStringList out;
    for (QString w : QString(text).replace(hump, "\\1 \\2").split(apart, Qt::SkipEmptyParts)) {
        w = w.toLower();
        for (const QString &end : ends) {
            if (w.endsWith(end) && w.size() - end.size() >= 3) {
                w.chop(end.size());
                break;
            }
        }
        if (w.size() > 3 && w.endsWith('e'))
            w.chop(1);
        if (w.size() > 1 && !out.contains(w))
            out.append(w);
    }
    return out;
}

bool fits(const QStringList &have, const QString &word)
{
    for (const QString &h : have) {
        if (h == word || (h.size() >= 4 && word.size() >= 4 && (h.startsWith(word) || word.startsWith(h))))
            return true;
    }
    return false;
}

// Where a folder's units of one file begin.
int unitsFrom(const Recall::Folder &folder, int file)
{
    return int(std::lower_bound(folder.units.begin(), folder.units.end(), file,
                                [](const Recall::Unit &u, int f) { return u.file < f; }) - folder.units.begin());
}

}  // namespace

QVector<Recall::Entry> Recall::find(const QString &words, const QString &under, int most, bool names) const
{
    static const QSet<QString> little = {"the", "to", "of", "that", "for", "in", "and", "with", "do", "have", "what", "any", "anyth",
                                         "an", "is", "it", "on", "from", "into", "which", "some", "someth", "function", "code", "my", "without",
                                         "us", "use", "one", "how", "where", "there"};
    QStringList asked;
    for (const QString &w : wordsIn(words)) {
        if (!little.contains(w))
            asked.append(w);
    }
    QVector<Entry> out;
    if (asked.isEmpty())
        return out;
    const QString whole = words.trimmed().toLower();
    const QString in = under.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(under).absoluteFilePath());
    struct Scored { Entry e; float score; int fit; bool branch; };
    QVector<Scored> all;
    QHash<quint64, int> sameAs;
    // A word that few things have says more than one that many have: how many have each is counted first.
    QVector<int> have(asked.size(), 0);
    int things = 0;
    QVector<float> worth(asked.size(), 1);
    bool counting = true;
    auto consider = [&](const Folder &folder, int file, const Known::At &at) {
        QString plain;
        const bool branch = !branchOf(folder.files.value(file), &plain).isEmpty();
        const QString path = folder.path + "/" + plain;
        if (!in.isEmpty() && path != in && !path.startsWith(in + "/"))
            return;
        const QString small = at.name.toLower();
        // by its name only: the name has what was asked in it, as it was typed (wallvotes: wall_votes)
        if (names && !asked.isEmpty() && !QString(small).remove('_').contains(QString(whole).remove('_').remove(' ')))
            return;
        const QStringList name = wordsIn(at.name), doc = names ? QStringList() : wordsIn(at.doc),
                          place = names ? QStringList() : wordsIn(plain), head = names ? QStringList() : wordsIn(at.head);
        float score = small == whole || small.endsWith("." + whole) || small.endsWith("::" + whole) ? 6 : 0;
        int fit = 0;
        for (int i = 0; i < asked.size(); ++i) {
            const QString &w = asked[i];
            const float s = fits(name, w) ? 4 : w.size() >= 3 && small.contains(w) ? 2.5f : fits(doc, w) ? 2 : fits(place, w) ? 1.5f
                            : fits(head, w) ? 1 : 0;
            score += s * worth[i];
            fit += s > 0;
            have[i] += counting && s > 0;
        }
        things += counting;
        if (counting || (!names && fit < 1))
            return;
        score -= 0.02f * qMax(0, name.size() - asked.size());      // (of two that fit, the one with less else in its name)
        const QString where = Recall::place(folder.path, folder.files.value(file), at.line);
        if (at.same) {
            const auto it = sameAs.constFind(at.same);
            if (it != sameAs.constEnd()) {
                Scored &first = all[it.value()];
                first.e.also.append(where);
                first.score = qMax(first.score, score);
                first.fit = qMax(first.fit, fit);
                return;
            }
            sameAs.insert(at.same, all.size());
        }
        Entry e;
        e.at = at;
        all.append({e, score, fit, branch});
    };
    for (int pass = 0; pass < 2; ++pass) {
        counting = pass == 0;
        if (!counting) {
            for (int i = 0; i < asked.size(); ++i)
                worth[i] = have[i] ? std::log(1 + float(things) / have[i]) : 0;
        }
        for (const Folder &folder : m_folders) {
            for (const Unit &u : folder.units) {
                if (!u.name.isEmpty())
                    consider(folder, u.file, {folder.path, folder.files.value(u.file), u.name, u.line, false, u.head, u.doc, u.same, linesOf(u)});
            }
            for (const Scope &sc : folder.scopes)
                consider(folder, sc.file, {folder.path, folder.files.value(sc.file), sc.name, sc.line, true, QString(), sc.doc, 0, sc.lines});
        }
    }
    // the one that fits best first; of those that fit as well, what is checked out, then what is used more
    std::stable_sort(all.begin(), all.end(), [](const Scored &a, const Scored &b) { return a.score > b.score; });
    all.resize(qMin(all.size(), most * 6));
    for (Scored &sc : all)
        sc.e.used = used(sc.e.at.name);
    std::stable_sort(all.begin(), all.end(), [](const Scored &a, const Scored &b) {
        const int sa = qRound(a.score), sb = qRound(b.score);
        return sa != sb ? sa > sb : a.branch != b.branch ? a.branch < b.branch : a.e.used > b.e.used;
    });
    for (const Scored &sc : all.mid(0, most))
        out.append(sc.e);
    return out;
}

QVector<Recall::Caller> Recall::callers(const QString &name, int most) const
{
    QVector<Caller> out;
    if (name.size() < 3)
        return out;
    const QRegularExpression word("\\b" + QRegularExpression::escape(name) + "\\b");
    const quint64 h = nameHash(name);
    for (const Folder &folder : m_folders) {
        auto it = std::lower_bound(folder.uses.begin(), folder.uses.end(), h, [](const Use &u, quint64 v) { return u.name < v; });
        int files = 0;
        for (; it != folder.uses.end() && it->name == h && files < 200; ++it, ++files) {
            const QString rel = folder.files.value(it->file);
            QFile f(folder.path + "/" + rel);
            if (rel.contains(kOn) || QFileInfo(f).size() > kLongest || !f.open(QIODevice::ReadOnly))
                continue;
            const QStringList lines = linesOfText(QString::fromUtf8(f.readAll()));
            const int from = unitsFrom(folder, it->file);
            QHash<int, int> at;         // which unit (-1: none): where it is in out
            for (int l = 0; l < lines.size(); ++l) {
                if (!lines[l].contains(name) || !lines[l].contains(word))
                    continue;
                int unit = -1;
                for (int i = from; i < folder.units.size() && folder.units[i].file == it->file && folder.units[i].line <= l + 1; ++i) {
                    if (!folder.units[i].name.isEmpty() && l + 1 < folder.units[i].line + qMax(1, linesOf(folder.units[i])))
                        unit = i;
                }
                if (unit >= 0 && folder.units[unit].line == l + 1 && folder.units[unit].name.section(QRegularExpression("::|\\."), -1) == name)
                    continue;           // where it is made, not where it is called
                if (!at.contains(unit)) {
                    at.insert(unit, out.size());
                    out.append({folder.path, rel, unit < 0 ? QString() : folder.units[unit].name, unit < 0 ? l + 1 : folder.units[unit].line, 0});
                }
                ++out[at.value(unit)].times;
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Caller &a, const Caller &b) {
        return a.name.isEmpty() != b.name.isEmpty() ? b.name.isEmpty() : a.times > b.times;
    });
    return out.mid(0, most);
}

QStringList Recall::calls(const Known::At &at) const
{
    QStringList out;
    QFile f(at.folder + "/" + at.file);
    if (at.scope || at.file.contains(kOn) || QFileInfo(f).size() > kLongest || !f.open(QIODevice::ReadOnly))
        return out;
    const QStringList lines = linesOfText(QString::fromUtf8(f.readAll())).mid(at.line - 1, qMax(1, at.lines));
    const QString own = at.name.section(QRegularExpression("::|\\."), -1);
    QSet<QString> made, here;       // (x.append(): somebody's `append` only if this file has one)
    for (const Folder &folder : m_folders) {
        for (const Unit &u : folder.units) {
            if (u.name.isEmpty())
                continue;
            const QString last = u.name.section(QRegularExpression("::|\\."), -1);
            made.insert(last);
            if (folder.path == at.folder && folder.files.value(u.file) == at.file)
                here.insert(last);
        }
    }
    static const QRegularExpression call("(\\.|->)?\\b([A-Za-z_]\\w*)\\s*\\(");
    for (int i = 0; i < lines.size(); ++i) {
        for (auto it = call.globalMatch(lines[i]); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString name = m.captured(2);
            if (name != own && name.size() >= 3 && (m.captured(1).isEmpty() ? made : here).contains(name) && !languageWord(name)
                && !out.contains(name))
                out.append(name);
        }
    }
    return out.mid(0, 16);
}

// ---- cells that are a function from a learned folder --------------------------------

namespace {

struct Link {
    QString folder, file, name, repo, at;
    int count = 1;
};

Link linkOf(const QString &info)
{
    Link l;
    const QString from = infoValue(info, "from");
    const int hash = from.lastIndexOf('#'), slash = from.indexOf('/');
    if (slash <= 0 || hash <= slash + 1 || hash == from.size() - 1)
        return l;
    l.folder = from.left(slash);
    l.file = from.mid(slash + 1, hash - slash - 1);
    l.name = from.mid(hash + 1);
    l.count = qMax(1, infoValue(info, "n").toInt());
    l.repo = infoValue(info, "repo");
    l.at = infoValue(info, "at");
    return l;
}

QString infoOf(const QString &info, const Link &l)
{
    QString out = withInfoValue(info, "from", l.folder + "/" + l.file + "#" + l.name);
    out = withInfoValue(out, "n", l.count > 1 ? QString::number(l.count) : QString());
    out = withInfoValue(out, "repo", l.repo);
    return withInfoValue(out, "at", l.at);
}

// A text's stamp: the same for the same code, whatever the space its lines end
// in, and whether they are indented with tabs or with four spaces each (a
// document read from its file has spaces where its cells had tabs).
QString stampOf(const QString &code)
{
    QStringList lines = code.split('\n');
    for (QString &l : lines) {
        while (!l.isEmpty() && l.back().isSpace())
            l.chop(1);
        int lead = 0;
        while (lead < l.size() && (l[lead] == ' ' || l[lead] == '\t'))
            ++lead;
        l = l.left(lead).replace('\t', "    ") + l.mid(lead);
    }
    while (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    return QString::fromLatin1(QCryptographicHash::hash(lines.join('\n').toUtf8(), QCryptographicHash::Md5).toHex().left(8));
}


// The text of a function (and the count - 1 after it) as its file has it now,
// flush left. Where the file has several of that name (C++ has), the one that
// is `like`, or the most like it.
bool textOf(const QString &path, const QString &name, int count, const QString &like, QString *text)
{
    QFile f(path);
    if (QFileInfo(path).size() > kLongest || !f.open(QIODevice::ReadOnly))
        return false;
    QString all = QString::fromUtf8(f.readAll());
    all.replace("\r\n", "\n");
    const QStringList lines = all.split('\n');
    const QString suffix = QFileInfo(path).suffix().toLower();
    const bool document = suffix == "md" || suffix == "markdown";
    const QVector<Recall::Unit> units = document ? Recall::readDocument(all) : Recall::read(all, suffix, false);
    const Recall::Unit liked = Recall::read(like, document ? QString() : suffix, true).value(0);
    const QString stamp = stampOf(like);
    float nearest = std::numeric_limits<float>::infinity();
    bool found = false;
    for (int i = 0; i + count <= units.size(); ++i) {
        if (units[i].name != name)
            continue;
        int last = units[i].line;
        bool named = true;
        for (int k = 0; k < count; ++k) {
            named = named && !units[i + k].name.isEmpty();
            last = qMax(last, units[i + k].line + linesOf(units[i + k]) - 1);
        }
        if (!named)
            continue;
        QStringList body = lines.mid(units[i].line - 1, last - units[i].line + 1);
        // Where a function runs to the next one's head, the comment above that one is not its own.
        const Lang which = whichLang(suffix);
        const QString comment = commentOf(suffix, which);
        while (body.size() > 1 && (blank(body.last()) || (which != Py && !document && body.last().trimmed().startsWith(comment))))
            body.removeLast();
        int pad = std::numeric_limits<int>::max();
        for (const QString &l : body) {
            if (!blank(l))
                pad = qMin(pad, leading(l));
        }
        if (pad > 0 && pad != std::numeric_limits<int>::max()) {
            for (QString &l : body)
                l = l.mid(pad);
        }
        const QString one = body.join('\n');
        float off = 0;
        for (int d = 0; d < Recall::Width; ++d)
            off += std::fabs(units[i].f[d] - liked.f[d]) / kTol[d];
        if (stampOf(one) == stamp)
            off = -1;
        if (off < nearest) {
            nearest = off;
            *text = one;
        }
        found = true;
    }
    return found;
}

}  // namespace

QString Recall::unlinked(const QString &info)
{
    QString out = info;
    for (const char *name : {"from", "n", "repo", "at"})
        out = withInfoValue(out, QString::fromLatin1(name), QString());
    return out;
}

QString Recall::repoOf(const QString &folder)
{
    QDir dir(folder);
    for (int up = 0; up < 12 && !QFileInfo(dir.filePath(".git/config")).isFile(); ++up) {
        if (!dir.cdUp())
            return QString();
    }
    QFile f(dir.filePath(".git/config"));
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    QString url, first, section;
    for (const QString &raw : QString::fromUtf8(f.readAll()).split('\n')) {
        const QString line = raw.trimmed();
        if (line.startsWith('[')) {
            section = line;
            continue;
        }
        if (!section.startsWith("[remote ") || !line.startsWith("url"))
            continue;
        const QString value = line.section('=', 1).trimmed();
        if (first.isEmpty())
            first = value;
        if (section == "[remote \"origin\"]")
            url = value;
    }
    if (url.isEmpty())
        url = first;
    // as anyone can clone it: no name or password in it, and https where it was ssh
    static const QRegularExpression ssh(R"(^(?:ssh://)?(?:[^@/]+@)([^:/]+)[:/](.+)$)");
    static const QRegularExpression user(R"(^(https?://)[^@/]+@)");
    const auto m = ssh.match(url);
    if (m.hasMatch() && !url.startsWith("http"))
        url = "https://" + m.captured(1) + "/" + m.captured(2);
    url.replace(user, "\\1");
    return url;
}

QString Recall::original(const QString &info) const
{
    const Link l = linkOf(info);
    if (l.name.isEmpty())
        return QString();
    for (const Folder &folder : m_folders) {
        const QString path = folder.path + "/" + l.file;
        if (QFileInfo(folder.path).fileName() == l.folder && QFileInfo(path).isFile())
            return path;
    }
    for (const Folder &folder : m_folders) {
        const QString path = folder.path + "/" + l.file;
        if (folder.files.contains(l.file) && QFileInfo(path).isFile())
            return path;
    }
    return QString();
}

Recall::Fetched Recall::fetch(const QString &info, const QString &code, const QString &notFile, QString *newInfo, QString *newCode) const
{
    Link l = linkOf(info);
    if (l.name.isEmpty())
        return NotLinked;
    const QString stamp = stampOf(code);
    const bool edited = !l.at.isEmpty() && l.at != stamp;       // not the text that was last taken from the file

    // by its address: the folder of that name, or any that has the file
    bool known = false;
    QString text, in;
    for (int pass = 0; pass < 2 && in.isEmpty(); ++pass) {
        for (const Folder &folder : m_folders) {
            const bool named = QFileInfo(folder.path).fileName() == l.folder;
            known = known || named;
            if ((pass == 0 ? named : folder.files.contains(l.file)) && textOf(folder.path + "/" + l.file, l.name, l.count, code, &text)) {
                in = folder.path;
                break;
            }
        }
    }
    Fetched how = Changed;
    if (in.isEmpty()) {
        // by what it looks like: renamed, moved, or the folder is under another name here
        const Answer a = asWhole(code, langName(info), notFile);
        if (!a.sure || a.name.isEmpty() || !textOf(a.folder + "/" + a.file, a.name, l.count, code, &text))
            return edited ? EditedHere : known ? Lost : NoFolder;
        in = a.folder;
        l.file = a.file;
        l.name = a.name;
        how = Followed;
    }
    const QString now = stampOf(text);
    if (now != stamp && edited)
        return EditedHere;
    l.folder = QFileInfo(in).fileName();
    l.at = now;
    *newInfo = infoOf(info, l);
    *newCode = now == stamp ? code : text;
    return now == stamp && how == Changed ? Same : how;
}

bool Recall::link(const QString &info, const QString &code, const QString &notFile, QString *newInfo, QString *newCode) const
{
    const Answer a = asWhole(code, langName(info), notFile);
    if (!a.sure || a.name.isEmpty())
        return false;
    Link l;
    l.folder = QFileInfo(a.folder).fileName();
    l.file = a.file;
    l.name = a.name;
    l.count = qMax(1, a.functions);
    QString text;
    if (!textOf(a.folder + "/" + a.file, a.name, l.count, code, &text)) {
        l.count = 1;
        if (!textOf(a.folder + "/" + a.file, a.name, 1, code, &text))
            return false;       // the file is not as it was learned
    }
    l.repo = repoOf(a.folder);
    l.at = stampOf(text);
    *newInfo = infoOf(unlinked(info), l);
    *newCode = text;
    return true;
}

bool Recall::cellOf(const Known::At &at, const QString &like, QString *info, QString *code) const
{
    Link l;
    l.folder = QFileInfo(at.folder).fileName();
    l.file = at.file;
    l.name = at.name;
    QString text;
    if (at.scope || !textOf(at.folder + "/" + at.file, at.name, 1, like, &text))
        return false;
    l.repo = repoOf(at.folder);
    l.at = stampOf(text);
    *info = infoOf(fileLanguage(at.file), l);
    *code = text;
    return true;
}

// ---- asked from a command line ---------------------------------------------------

namespace {

QString placeSaid(const Recall::Answer &a)
{
    QString plain;
    const QString branch = Recall::branchOf(a.file, &plain);
    QString said = QDir::toNativeSeparators(a.folder + "/" + plain) + ":" + QString::number(a.line);
    if (!branch.isEmpty())
        said += QStringLiteral(" [on the branch %1, not checked out]").arg(branch);
    if (a.part) {
        if (a.to > a.line)
            said += QStringLiteral(" to line %1").arg(a.to);
        if (!a.name.isEmpty())
            said += (a.scope ? QStringLiteral(", in the class ") : QStringLiteral(", in ")) + a.name;
    } else if (!a.name.isEmpty()) {
        said += " (" + a.name + ")";
    }
    if (a.alike)
        said += QStringLiteral(" and %1 more like it").arg(a.alike);
    return said;
}

// A function or a class as a reference gives it: what it is and where, then what it says of itself.
QStringList entrySaid(const Recall::Known::At &at, const QStringList &also, int used, const QString &indent)
{
    QStringList out;
    out << indent + QStringLiteral("%1 %2: %3").arg(at.scope ? QStringLiteral("class") : QStringLiteral("function"), at.name,
                                                    Recall::place(at.folder, at.file, at.line));
    if (!at.head.isEmpty())
        out << indent + "    " + at.head;
    if (!at.doc.isEmpty())
        out << indent + "    " + at.doc;
    QStringList more;
    if (at.lines > 0)
        more << QStringLiteral("%1 %2").arg(at.lines).arg(at.lines == 1 ? "line" : "lines");
    if (used > 0)
        more << QStringLiteral("its name is on %1 %2").arg(used).arg(used == 1 ? "line" : "lines");
    if (!more.isEmpty() && used >= 0)
        out << indent + "    (" + more.join(", ") + ")";
    if (!also.isEmpty())
        out << indent + QStringLiteral("    the same text at: ") + also.mid(0, 4).join(", ")
                   + (also.size() > 4 ? QStringLiteral(" and %1 more").arg(also.size() - 4) : QString());
    return out;
}

// What is in a folder, or a file, of a learned folder.
QString contentsSaid(const Recall &recall, const QString &asked)
{
    const QString path = QDir::cleanPath(QFileInfo(asked).absoluteFilePath());
    for (const Recall::Folder &folder : recall.folders()) {
        if (path != folder.path && !path.startsWith(folder.path + "/") && !folder.path.startsWith(path + "/"))
            continue;
        struct File { int file, units = 0, scopes = 0, lines = 0; };
        QVector<File> files;
        QHash<int, int> at;
        int onBranches = 0, units = 0, scopes = 0, lines = 0;
        for (int i = 0; i < folder.files.size(); ++i) {
            const QString full = folder.path + "/" + folder.files[i];
            if (full != path && !full.startsWith(path + "/") && !(full.startsWith(path + kOn)))
                continue;
            if (folder.files[i].contains(kOn)) {
                ++onBranches;
                continue;
            }
            File f;
            f.file = i;
            f.lines = folder.starts.value(i + 1) - folder.starts.value(i);
            lines += f.lines;
            at.insert(i, files.size());
            files.append(f);
        }
        for (const Recall::Unit &u : folder.units) {
            if (at.contains(u.file) && !u.name.isEmpty()) {
                ++files[at.value(u.file)].units;
                ++units;
            }
        }
        for (const Recall::Scope &sc : folder.scopes) {
            if (at.contains(sc.file)) {
                ++files[at.value(sc.file)].scopes;
                ++scopes;
            }
        }
        if (files.isEmpty())
            continue;
        QStringList out;
        out << QStringLiteral("%1: %2 %3, %4 functions, %5 classes, %6 lines of code").arg(QDir::toNativeSeparators(path))
                       .arg(files.size()).arg(files.size() == 1 ? "file" : "files").arg(units).arg(scopes).arg(lines)
                   + (onBranches ? QStringLiteral(" (and %1 files as they are on git branches that are not checked out)").arg(onBranches) : QString());
        const QString base = QFileInfo(path).isDir() ? path + "/" : QFileInfo(path).absolutePath() + "/";
        auto shown = [&](int file) { return QDir::toNativeSeparators((folder.path + "/" + folder.files[file]).mid(base.size())); };
        // the names of a file, the most used first
        auto namesOf = [&](int file, int most) {
            QVector<QPair<int, QString>> names;
            for (const Recall::Scope &sc : folder.scopes) {
                if (sc.file == file)
                    names.append({std::numeric_limits<int>::max(), sc.name});
            }
            for (int i = unitsFrom(folder, file); i < folder.units.size() && folder.units[i].file == file; ++i) {
                if (!folder.units[i].name.isEmpty())
                    names.append({recall.used(folder.units[i].name), folder.units[i].name});
            }
            std::stable_sort(names.begin(), names.end(), [](const QPair<int, QString> &a, const QPair<int, QString> &b) { return a.first > b.first; });
            QStringList said;
            for (const QPair<int, QString> &n : names.mid(0, most))
                said << n.second;
            if (names.size() > most)
                said << QStringLiteral("and %1 more").arg(names.size() - most);
            return said.join(", ");
        };
        if (units + scopes <= 60) {
            // all of it: each file, its classes and functions as they come
            for (const File &f : files) {
                out << QString() << QStringLiteral("%1 (%2 lines of code)").arg(shown(f.file)).arg(f.lines);
                QVector<QPair<int, QStringList>> things;
                for (const Recall::Scope &sc : folder.scopes) {
                    if (sc.file == f.file)
                        things.append({sc.line, {QStringLiteral("  %1: class %2").arg(sc.line).arg(sc.name)
                                                 + (sc.doc.isEmpty() ? QString() : QStringLiteral(" — ") + sc.doc)}});
                }
                for (int i = unitsFrom(folder, f.file); i < folder.units.size() && folder.units[i].file == f.file; ++i) {
                    const Recall::Unit &u = folder.units[i];
                    if (u.name.isEmpty())
                        continue;
                    QStringList said;
                    said << QStringLiteral("  %1: %2").arg(u.line).arg(u.head.isEmpty() ? u.name : u.head);
                    if (!u.doc.isEmpty())
                        said << QStringLiteral("        ") + u.doc;
                    things.append({u.line, said});
                }
                std::stable_sort(things.begin(), things.end(), [](const QPair<int, QStringList> &a, const QPair<int, QStringList> &b) { return a.first < b.first; });
                for (const QPair<int, QStringList> &t : things)
                    out += t.second;
            }
        } else if (files.size() <= 60) {
            // a line for each file: what is in it, the most used first
            for (const File &f : files)
                out << QStringLiteral("%1 (%2 lines): %3").arg(shown(f.file)).arg(f.lines).arg(namesOf(f.file, 8));
            out << QString() << QStringLiteral("(A file of these, for each function's head and what is written about it: jotter --seen --in FILE)");
        } else {
            // a line for each folder in it, then for each file that is in it directly
            struct Part { int files = 0, units = 0, lines = 0; QVector<QPair<int, int>> biggest; };
            QMap<QString, Part> parts;
            QVector<File> direct;
            for (const File &f : files) {
                const QString rel = shown(f.file);
                const int slash = rel.indexOf(QDir::separator());
                if (slash < 0) {
                    direct.append(f);
                    continue;
                }
                Part &part = parts[rel.left(slash)];
                ++part.files;
                part.units += f.units + f.scopes;
                part.lines += f.lines;
                part.biggest.append({f.lines, f.file});
            }
            for (auto it = parts.begin(); it != parts.end(); ++it) {
                std::stable_sort(it->biggest.begin(), it->biggest.end(), [](const QPair<int, int> &a, const QPair<int, int> &b) { return a.first > b.first; });
                QStringList big;
                for (const QPair<int, int> &b : it->biggest.mid(0, 5))
                    big << QFileInfo(folder.files[b.second]).fileName();
                out << QStringLiteral("%1/ (%2 %3, %4 functions and classes, %5 lines): %6%7").arg(it.key()).arg(it->files)
                               .arg(it->files == 1 ? "file" : "files").arg(it->units).arg(it->lines).arg(big.join(", "))
                               .arg(it->biggest.size() > 5 ? QStringLiteral(", and %1 more").arg(it->biggest.size() - 5) : QString());
            }
            for (const File &f : direct)
                out << QStringLiteral("%1 (%2 lines): %3").arg(shown(f.file)).arg(f.lines).arg(namesOf(f.file, 8));
            out << QString() << QStringLiteral("(A folder of these, for its files: jotter --seen FOLDER)");
        }
        return out.join('\n') + "\n";
    }
    return QStringLiteral("%1 is not in a folder Jotter has learned, or has no code in it.\n").arg(asked);
}

// What fits some words.
QString foundSaid(const Recall &recall, const QString &words, const QString &under)
{
    const QVector<Recall::Entry> found = recall.find(words, under, 12);
    if (found.isEmpty())
        return QStringLiteral("Nothing in the learned folders fits \"%1\"%2.\n").arg(words, under.isEmpty() ? QString() : " in " + under);
    QStringList out;
    out << QStringLiteral("What fits \"%1\"%2, the likeliest first:").arg(words, under.isEmpty() ? QString() : " in " + under);
    for (const Recall::Entry &e : found)
        out += entrySaid(e.at, e.also, e.used, QStringLiteral("  "));
    return out.join('\n') + "\n";
}

const char *const kSeenMeans = "(Seen before: the same code by its shape and punctuation. Its names may have been changed.)";

}  // namespace

QString seenSaid(const Recall &recall, const QString &what, const QString &text, const QString &lang, const QString &under)
{
    QStringList out;
    if (recall.folders().isEmpty())
        return QStringLiteral("Jotter has not learned any folder yet (Cell > Seen Before > Learn a Folder).\n");
    if (what.isEmpty() && !under.isEmpty())
        return contentsSaid(recall, under);
    if (what != "-" && QFileInfo(what).isDir())
        return contentsSaid(recall, what);
    if (what.isEmpty()) {
        out << QStringLiteral("The folders Jotter has learned:");
        for (const Recall::Folder &f : recall.folders()) {
            int others = 0;
            for (const QString &file : f.files)
                others += file.contains(kOn);
            out << QStringLiteral("  %1: %2 files, %3 functions and cells, %4 lines of code")
                           .arg(QDir::toNativeSeparators(f.path)).arg(f.files.size() - others).arg(f.units.size()).arg(f.lines.size())
                       + (others ? QStringLiteral(" (%1 of the files on git branches that are not checked out)").arg(others) : QString());
        }
        return out.join('\n') + "\n";
    }
    if (what == "-") {
        if (text.trimmed().isEmpty())
            return QStringLiteral("Nothing was given to look at.\n");
        const Recall::Answer a = recall.where(text, lang);
        return (a.sure ? QStringLiteral("Seen before at %1\n%2\n").arg(placeSaid(a), kSeenMeans)
                       : QStringLiteral("Not seen before in the learned folders.\n"));
    }

    QString path = what;
    int from = 0, to = 0;
    if (!QFileInfo(path).isFile()) {
        static const QRegularExpression range(QStringLiteral(R"(^(.+?):(\d+)(?:-(\d+))?$)"));
        const QRegularExpressionMatch m = range.match(what);
        if (m.hasMatch() && QFileInfo(m.captured(1)).isFile()) {
            path = m.captured(1);
            from = m.captured(2).toInt();
            to = m.captured(3).isEmpty() ? from : m.captured(3).toInt();
        }
    }
    if (!QFileInfo(path).isFile()) {
        static const QRegularExpression name(QStringLiteral(R"(^[A-Za-z_]\w*$)"));
        static const QRegularExpression words(QStringLiteral(R"(^[\w .,'?-]*\s[\w .,'?-]*$)"));
        if (words.match(what.trimmed()).hasMatch())
            return foundSaid(recall, what.trimmed(), under);        // several words: what they fit
        if (!name.match(what).hasMatch())
            return QStringLiteral("There is no file %1.\n").arg(what);
        const Recall::Known k = recall.known(what);
        // nothing of just that name: what has it in its name
        QVector<Recall::Entry> like;
        if (!k.keyword) {
            for (const Recall::Entry &e : recall.find(what, under, k.defined.isEmpty() ? 12 : 20, true)) {
                if (e.at.name.section(QRegularExpression("::|\\."), -1) != what && like.size() < (k.defined.isEmpty() ? 12 : 6))
                    like.append(e);
            }
        }
        if (k.defined.isEmpty() && (!k.lines || k.keyword) && like.isEmpty())
            return (k.keyword ? QStringLiteral("%1 is a word of a language, not a name somebody gave.\n")
                              : QStringLiteral("Nothing in the learned folders is called %1 or uses that name.\n")).arg(what);
        // one that is in several places the same is said once
        QVector<Recall::Entry> defined;
        QHash<quint64, int> sameAs;
        for (const Recall::Known::At &at : k.defined) {
            if (at.same && sameAs.contains(at.same)) {
                defined[sameAs.value(at.same)].also.append(Recall::place(at.folder, at.file, at.line));
                continue;
            }
            if (at.same)
                sameAs.insert(at.same, defined.size());
            Recall::Entry e;
            e.at = at;
            defined.append(e);
        }
        for (const Recall::Entry &e : defined.mid(0, 20)) {
            out += entrySaid(e.at, e.also, -1, QString());
            const QStringList calls = defined.size() <= 4 ? recall.calls(e.at) : QStringList();
            if (!calls.isEmpty())
                out << QStringLiteral("    calls: ") + calls.join(", ");
        }
        if (defined.size() > 20)
            out << QStringLiteral("and %1 more of that name").arg(defined.size() - 20);
        if (k.defined.isEmpty())
            out << QStringLiteral("No function or class in the learned folders is called %1.").arg(what);
        if (k.lines) {
            out << QStringLiteral("Used on %1 %2 of %3 %4:").arg(k.lines).arg(k.lines == 1 ? "line" : "lines")
                       .arg(k.files).arg(k.files == 1 ? "file" : "files");
            for (const QPair<QString, int> &f : k.most.mid(0, 12))
                out << QStringLiteral("  %1 (%2)").arg(QDir::toNativeSeparators(f.first)).arg(f.second);
            if (k.most.size() > 12)
                out << QStringLiteral("  and %1 more").arg(k.most.size() - 12);
            // ...and in which functions
            const QVector<Recall::Caller> callers = recall.callers(what, 13);
            QStringList in;
            for (const Recall::Caller &c : callers.mid(0, 12)) {
                if (!c.name.isEmpty())
                    in << QStringLiteral("  %1 (%2)%3").arg(c.name, Recall::place(c.folder, c.file, c.line))
                              .arg(c.times > 1 ? QStringLiteral(" %1 times").arg(c.times) : QString());
            }
            if (!in.isEmpty()) {
                out << QStringLiteral("In the functions:");
                out += in;
                if (callers.size() > 12)
                    out << QStringLiteral("  and more");
            }
        }
        if (!like.isEmpty()) {
            out << QStringLiteral("With %1 in the name:").arg(what);
            for (const Recall::Entry &e : like)
                out += entrySaid(e.at, e.also, e.used, QStringLiteral("  "));
        }
        return out.join('\n') + "\n";
    }

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("%1 cannot be read.\n").arg(path);
    const QString all = QString::fromUtf8(f.readAll());
    const QStringList lines = all.split('\n');
    const QString suffix = QFileInfo(path).suffix().toLower();
    // (the file's own places do not count: what is asked is where else)
    if (from > 0) {
        from = qMin(from, lines.size());
        to = qBound(from, to, lines.size());
        const Recall::Answer a = recall.where(lines.mid(from - 1, to - from + 1).join('\n'), suffix, path);
        const QString which = to > from ? QStringLiteral("%1, lines %2 to %3").arg(path).arg(from).arg(to)
                                        : QStringLiteral("%1, line %2").arg(path).arg(from);
        return a.sure ? QStringLiteral("%1: seen before at %2\n%3\n").arg(which, placeSaid(a), kSeenMeans)
                      : QStringLiteral("%1: not seen anywhere else in the learned folders.\n").arg(which);
    }
    struct Piece { int line; QString name, code, lang; };
    QVector<Piece> pieces;
    const bool document = suffix == "md" || suffix == "markdown";
    if (document) {
        // its cells (not what they printed, nor what was asked of Claude)
        static const QRegularExpression fence(QStringLiteral(R"(^(`{3,})\s*(\S.*)?$)"));
        for (int i = 0; i < lines.size(); ++i) {
            const QRegularExpressionMatch m = fence.match(lines[i]);
            if (!m.hasMatch())
                continue;
            int end = i + 1;
            while (end < lines.size() && lines[end].trimmed() != m.captured(1))
                ++end;
            const QString name = langName(m.captured(2));
            if (!name.isEmpty() && name != "output" && name != "error" && name != "claude" && name != "response" && name != "thinking")
                pieces.append({i + 2, QStringLiteral("%1 cell").arg(name), lines.mid(i + 1, end - i - 1).join('\n'), name});
            i = end;
        }
    } else {
        const QVector<Recall::Unit> units = Recall::read(all, suffix, false);
        for (int i = 0; i < units.size(); ++i) {
            const int next = i + 1 < units.size() ? units[i + 1].line : lines.size() + 1;
            pieces.append({units[i].line, units[i].name, lines.mid(units[i].line - 1, next - units[i].line).join('\n'), suffix});
        }
        if (units.isEmpty() && !all.trimmed().isEmpty())
            pieces.append({1, QString(), all, suffix});     // no functions in it: as the one thing it is
    }
    int seen = 0;
    for (const Piece &piece : pieces) {
        if (piece.code.trimmed().isEmpty())
            continue;
        const Recall::Answer a = recall.where(piece.code, piece.lang, path);
        if (!a.sure)
            continue;
        ++seen;
        out << QStringLiteral("%1:%2%3: seen before at %4").arg(path).arg(piece.line)
                   .arg(piece.name.isEmpty() ? QString() : " (" + piece.name + ")", placeSaid(a));
    }
    const QString things = document ? QStringLiteral("cells") : QStringLiteral("functions");
    if (!seen)
        out << QStringLiteral("%1: nothing in it was seen anywhere else in the learned folders (%2 %3 looked at).").arg(path).arg(pieces.size()).arg(things);
    else
        out << QStringLiteral("%1 of the %2 %3 in %4.").arg(seen).arg(pieces.size()).arg(things, path) << kSeenMeans;
    return out.join('\n') + "\n";
}

bool cellAsked(const Recall &recall, const QString &what, const QString &text, const QString &lang,
               QString *info, QString *code, QString *said)
{
    if (what.isEmpty() || what == "-") {
        QString given = text;
        given.replace("\r\n", "\n");
        while (given.endsWith('\n'))
            given.chop(1);
        static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_+#.-]+$"));
        if (given.trimmed().isEmpty())
            *said = QStringLiteral("Nothing was given to put in the document: the cell's text goes to standard input.\n");
        else if (!plain.match(lang).hasMatch() || lang == "output" || lang == "error")
            *said = QStringLiteral("Say what language the cell is in: jotter --put - --lang python\n");
        else {
            *info = lang;
            *code = given;
            return true;
        }
        return false;
    }
    // a file: its text
    if (QFileInfo(what).isFile()) {
        QFile f(what);
        if (QFileInfo(what).size() > kLongest || !f.open(QIODevice::ReadOnly)) {
            *said = QStringLiteral("%1 cannot be read, or is too long to be a cell.\n").arg(what);
            return false;
        }
        const QByteArray bytes = f.readAll();
        if (bytes.contains('\0')) {
            *said = QStringLiteral("%1 is not a file of text.\n").arg(what);
            return false;
        }
        return cellAsked(recall, QStringLiteral("-"), QString::fromUtf8(bytes), lang.isEmpty() ? fileLanguage(what) : lang, info, code, said);
    }
    if (recall.folders().isEmpty()) {
        *said = QStringLiteral("Jotter has not learned any folder yet (Cell > Seen Before > Learn a Folder).\n");
        return false;
    }

    // a place: the function that is at that line of a file in a learned folder
    static const QRegularExpression place(QStringLiteral(R"(^(.+?):(\d+)$)"));
    const QRegularExpressionMatch m = place.match(what);
    if (m.hasMatch() && QFileInfo(m.captured(1)).isFile()) {
        const QString path = QDir::cleanPath(QFileInfo(m.captured(1)).absoluteFilePath());
        const int line = m.captured(2).toInt();
        QFile f(path);
        for (const Recall::Folder &folder : recall.folders()) {
            if (!path.startsWith(folder.path + "/") || !f.open(QIODevice::ReadOnly))
                continue;
            QString all = QString::fromUtf8(f.readAll());
            f.close();
            all.replace("\r\n", "\n");
            const QStringList lines = all.split('\n');
            const QString suffix = QFileInfo(path).suffix().toLower();
            const QVector<Recall::Unit> units = suffix == "md" || suffix == "markdown" ? Recall::readDocument(all)
                                                                                    : Recall::read(all, suffix, false);
            for (int i = 0; i < units.size(); ++i) {
                const int next = i + 1 < units.size() ? units[i + 1].line : lines.size() + 1;
                if (line < units[i].line || line >= next || units[i].name.isEmpty())
                    continue;
                Recall::Known::At at;
                at.folder = folder.path;
                at.file = path.mid(folder.path.size() + 1);
                at.name = units[i].name;
                at.line = units[i].line;
                if (recall.cellOf(at, lines.mid(units[i].line - 1, next - units[i].line).join('\n'), info, code))
                    return true;
            }
        }
        *said = QStringLiteral("There is no function at %1 in a learned folder (`jotter --seen NAME` says where one is).\n").arg(what);
        return false;
    }

    // a name: as it is alone (gain), or with whose it is, as --seen says it (Pedal::gain)
    static const QRegularExpression name(QStringLiteral(R"(^(?:[A-Za-z_]\w*(?:::|\.))*([A-Za-z_]\w*)$)"));
    const QRegularExpressionMatch named = name.match(what);
    if (!named.hasMatch()) {
        *said = QStringLiteral("%1 is not a function's name, nor a file, nor a line of one (FILE:LINE).\n").arg(what);
        return false;
    }
    QVector<Recall::Known::At> functions;
    QSet<QString> places;       // (a folder learned inside another that was learned has each of its functions twice)
    bool isClass = false;
    for (const Recall::Known::At &at : recall.known(named.captured(1)).defined) {
        const QString where = at.folder + "/" + at.file + ":" + QString::number(at.line);
        if (at.scope)
            isClass = isClass || at.name == what;
        else if ((what == named.captured(1) || at.name == what) && !places.contains(where)) {
            places.insert(where);
            functions.append(at);
        }
    }
    if (functions.size() == 1 && recall.cellOf(functions[0], QString(), info, code))
        return true;
    if (functions.size() > 1) {
        QStringList out;
        out << QStringLiteral("%1 is %2 functions. Say which, by its place (jotter --put FILE:LINE):").arg(what).arg(functions.size());
        for (const Recall::Known::At &at : functions.mid(0, 20))
            out << QStringLiteral("  %1:%2").arg(QDir::toNativeSeparators(at.folder + "/" + at.file)).arg(at.line);
        if (functions.size() > 20)
            out << QStringLiteral("  and %1 more").arg(functions.size() - 20);
        *said = out.join('\n') + "\n";
    } else if (functions.size() == 1) {
        *said = QStringLiteral("%1 is not where it was when its folder was learned.\n").arg(what);
    } else {
        *said = isClass ? QStringLiteral("%1 is a class. A cell that follows a file is one function: a class's text goes in as "
                                         "text (jotter --put - --lang ...).\n").arg(what)
                        : QStringLiteral("No function in the learned folders is called %1.\n").arg(what);
    }
    return false;
}

}  // namespace jot
