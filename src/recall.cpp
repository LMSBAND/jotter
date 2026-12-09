#include "recall.h"

#include "model.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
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

// C and C++: a name, its arguments in brackets, and a body in braces, to where
// those are closed. Looked for wherever functions are written: in the file
// itself, a namespace, a class. What is in a function's own braces is its own.
QVector<Found> cpp(const QStringList &lines)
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

// The functions of a text in a language whose functions are known.
QVector<Found> functions(const QStringList &lines, Lang which)
{
    switch (which) {
    case NoLang: return {};
    case Py: return python(lines);
    case Cpp: return cpp(lines);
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
        QString c = l.section(comment, 0, 0);
        while (!c.isEmpty() && c.back().isSpace())
            c.chop(1);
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

    // marks: how many of each which of punctuation; the last is numbers (not digits inside names)
    int count[10] = {};
    QChar before = '\n';
    for (const QString &c : code) {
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
        before = '\n';
    }
    f = u.f + kAt[Recall::Marks];
    for (int i = 0; i < 10; ++i)
        f[i] = std::log1p(float(count[i]));
    u.has |= 1 << Recall::Marks;
    return u;
}

// ---- a folder's files -------------------------------------------------------------
void walk(const QDir &root, const QString &under, QStringList *files, int *seen)
{
    static const QSet<QString> skip = {"venv", "env", "flyenv", "node_modules", "__pycache__", "site-packages", "dist", "build",
                                       "builds", "thirdparty", "third_party", "vendor", "deps", "archive"};
    static const QSet<QString> read = {"py", "gd", "lua", "jsfx", "jsfx-inc", "md", "markdown",
                                       "cpp", "cc", "cxx", "c", "h", "hpp", "hh", "hxx", "sh", "bash", "r"};
    const QDir dir(under.isEmpty() ? root.path() : root.filePath(under));
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &e : entries) {
        if (++*seen > 200000)
            return;
        const QString name = e.fileName(), rel = under.isEmpty() ? name : under + "/" + name;
        if (name.startsWith('.'))
            continue;
        if (e.isDir()) {
            if (!e.isSymLink() && !skip.contains(name))
                walk(root, rel, files, seen);
        }
        else if (read.contains(e.suffix().toLower()) && e.size() <= kLongest)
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

QVector<Recall::Unit> Recall::read(const QString &text, const QString &lang, bool whole)
{
    QString t = text;
    t.replace("\r\n", "\n");
    const QStringList lines = t.split('\n');
    Lang which = whichLang(lang);
    if (which == NoLang && lang.trimmed().isEmpty())
        which = guess(lines);
    const QVector<Found> raws = functions(lines, which);
    const QString comment = commentOf(lang, which);
    QVector<Unit> out;
    for (const Found &r : raws)
        out.append(featurise(r, comment));
    if (out.isEmpty() && whole) {
        Found r;
        r.body = lines;
        while (!r.body.isEmpty() && blank(r.body.last()))
            r.body.removeLast();
        if (!r.body.isEmpty()) {
            r.depth = indentDepth(r.body, 0);
            out.append(featurise(r, comment));
        }
    }
    return out;
}

QVector<Recall::Unit> Recall::readDocument(const QString &markdown)
{
    static const QRegularExpression fence(R"(^ {0,3}(`{3,}|~{3,})[ \t]*(.*)$)");
    QString t = markdown;
    t.replace("\r\n", "\n");
    const QStringList lines = t.split('\n');
    QVector<Unit> out;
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
        if (lang != "output") {
            const QVector<Unit> units = read(QStringList(lines.mid(i + 1, end - i - 1)).join('\n'), lang, true);
            for (Unit u : units) {
                u.line += i + 1;
                out.append(u);
            }
        }
        i = end;
    }
    return out;
}

// ---- what was learned ----------------------------------------------------------------

Recall::Recall(const QString &file)
    : m_file(file.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/seen-before.dat" : file)
{
}

namespace {
const quint32 kMagic = 0x4a524543;      // "JREC"
const quint32 kVersion = 1;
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
    if (magic != kMagic || version != kVersion)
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
            if (u.file < 0 || u.file >= folder.files.size())
                in.setStatus(QDataStream::ReadCorruptData);
            folder.units.append(u);
        }
        folders.append(folder);
    }
    if (in.status() != QDataStream::Ok)
        return false;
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
        }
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

bool Recall::learn(const QString &path, QString *said)
{
    const QDir root(path);
    Folder folder;
    folder.path = root.absolutePath();
    folder.when = QDateTime::currentDateTime();
    QStringList files;
    int seen = 0;
    if (root.exists())
        walk(root, QString(), &files, &seen);
    files.sort();
    for (const QString &rel : files) {
        QFile f(root.filePath(rel));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QString text = QString::fromUtf8(f.readAll());
        const QString suffix = QFileInfo(rel).suffix().toLower();
        QVector<Unit> units = suffix == "md" || suffix == "markdown" ? readDocument(text) : read(text, suffix, false);
        if (units.isEmpty())
            continue;
        for (Unit &u : units) {
            u.file = folder.files.size();
            folder.units.append(u);
        }
        folder.files.append(rel);
    }
    const QString name = QFileInfo(folder.path).fileName();
    if (folder.units.isEmpty()) {
        if (said)
            *said = QObject::tr("Nothing to learn in %1: no functions, and no documents with cells.").arg(name);
        return false;
    }
    load();     // another window may have learned something since
    m_folders.erase(std::remove_if(m_folders.begin(), m_folders.end(), [&](const Folder &f) { return f.path == folder.path; }),
                    m_folders.end());
    m_folders.append(folder);
    const bool kept = save();
    m_read = QFileInfo(m_file).lastModified();
    if (said)
        *said = kept ? QObject::tr("Learned %1: %L2 functions and cells in %L3 files.").arg(name).arg(folder.units.size()).arg(folder.files.size())
                     : QObject::tr("Learned %1, but could not keep it: %2 cannot be written.").arg(name, m_file);
    return true;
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

Recall::Answer Recall::where(const QString &code, const QString &lang, const QString &notFile) const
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

    // Every place is where the text might begin. A column that finds nothing
    // against a place, all the way down the text, may stand by it.
    struct Place { int folder, unit; float e[Columns]; quint8 clean; };
    QVector<Place> placed;
    float top[Columns];
    std::fill(top, top + Columns, -std::numeric_limits<float>::infinity());
    const QString not_ = notFile.isEmpty() ? QString() : QFileInfo(notFile).absoluteFilePath();
    for (int fi = 0; fi < m_folders.size(); ++fi) {
        const Folder &folder = m_folders[fi];
        int skip = -1;
        if (!not_.isEmpty() && not_.startsWith(folder.path + "/"))
            skip = folder.files.indexOf(not_.mid(folder.path.size() + 1));
        const QVector<Unit> &units = folder.units;
        for (int s = 0; s < units.size(); ++s) {
            if (units[s].file == skip)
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

int linesOf(const Recall::Unit &u) { return qRound(std::expm1(u.f[0])); }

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
        const Answer a = where(code, langName(info), notFile);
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
    const Answer a = where(code, langName(info), notFile);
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

}  // namespace jot
