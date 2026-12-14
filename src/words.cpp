#include "words.h"

#include <QFile>
#include <QHash>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <algorithm>
#include <mutex>

namespace Words {
namespace {

QByteArray load(const char *name)
{
    QFile f(QString(":/words/") + name);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Both are kept as their text, with sorted tables of where things are in it: a few
// megabytes, where hash tables of every word took a hundred.

// ---- the thesaurus ----------------------------------------------------------------

struct Thesaurus {
    QByteArray text;            // "pos|word|word|~related", one sense a line
    struct Entry { int word, length, line; };
    QVector<Entry> index;       // the word each line is for (the first), sorted
    QVector<int> lines;         // where each line starts, and one past the end
    QByteArray word(const Entry &e) const { return QByteArray::fromRawData(text.constData() + e.word, e.length); }
    QByteArray line(int i) const { return text.mid(lines[i], lines[i + 1] - lines[i] - 1); }
};

int compare(const QByteArray &a, const QByteArray &b)
{
    const int n = qMin(a.size(), b.size());
    const int c = qstrnicmp(a.constData(), b.constData(), n);
    return c ? c : a.size() - b.size();
}

const Thesaurus &thesaurus()
{
    static Thesaurus t;
    static std::once_flag once;
    std::call_once(once, [] {
        t.text = load("thesaurus.txt");
        const char *d = t.text.constData();
        const int size = t.text.size();
        for (int from = 0; from < size;) {
            int end = t.text.indexOf('\n', from);
            if (end < 0)
                end = size;
            const int word = t.text.indexOf('|', from) + 1;
            int stop = word;
            while (stop < end && d[stop] != '|')
                ++stop;
            if (word > 0 && word < end)
                t.index.append({word, stop - word, t.lines.size()});
            t.lines.append(from);
            from = end + 1;
        }
        t.lines.append(size + 1);
        std::sort(t.index.begin(), t.index.end(), [](const Thesaurus::Entry &a, const Thesaurus::Entry &b) {
            return compare(t.word(a), t.word(b)) < 0;
        });
        t.index.squeeze();
    });
    return t;
}

// ---- the definitions -------------------------------------------------------------

struct Glossary {
    QByteArray glosses;         // "pos|definition; \"example\"", one meaning a line
    QVector<int> lines;         // where each starts, and one past the end
    QByteArray defined;         // "word|n n n": the word's meanings, by line
    struct Entry { int word, length, list; };
    QVector<Entry> index;       // the words, sorted
    QByteArray word(const Entry &e) const { return QByteArray::fromRawData(defined.constData() + e.word, e.length); }
};

const Glossary &glossary()
{
    static Glossary g;
    static std::once_flag once;
    std::call_once(once, [] {
        g.glosses = load("glosses.txt");
        for (int from = 0; from < g.glosses.size();) {
            g.lines.append(from);
            const int end = g.glosses.indexOf('\n', from);
            from = end < 0 ? g.glosses.size() : end + 1;
        }
        g.lines.append(g.glosses.size() + 1);
        g.defined = load("defined.txt");
        for (int from = 0; from < g.defined.size();) {
            int end = g.defined.indexOf('\n', from);
            if (end < 0)
                end = g.defined.size();
            const int bar = g.defined.indexOf('|', from);
            if (bar > from && bar < end)
                g.index.append({from, bar - from, bar + 1});
            from = end + 1;
        }
        std::sort(g.index.begin(), g.index.end(), [](const Glossary::Entry &a, const Glossary::Entry &b) {
            return compare(g.word(a), g.word(b)) < 0;
        });
    });
    return g;
}

// ---- the rhymes -------------------------------------------------------------------

bool vowel(const QByteArray &phone) { return !phone.isEmpty() && QByteArray("AEIOU").contains(phone[0]); }

// What a consonant is slant enough to, for a slant rhyme: "time" and "line" both end in a nasal,
// "love" and "stuff" in a buzz or a hiss.
char kind(const QByteArray &p)
{
    static const QHash<QByteArray, char> kinds = {
        {"M", 'n'}, {"N", 'n'}, {"NG", 'n'}, {"B", 'p'}, {"D", 'p'}, {"G", 'p'}, {"P", 'p'}, {"T", 'p'}, {"K", 'p'},
        {"F", 'f'}, {"TH", 'f'}, {"S", 'f'}, {"SH", 'f'}, {"HH", 'f'}, {"V", 'f'}, {"DH", 'f'}, {"Z", 'f'}, {"ZH", 'f'},
        {"CH", 'c'}, {"JH", 'c'}, {"L", 'l'}, {"R", 'r'}, {"W", 'w'}, {"Y", 'w'}};
    return kinds.value(p, '?');
}

// "love" (L AH1 V) rhymes from its stressed vowel on: "AH V"; slant it, "AH f" (a buzz or hiss).
void keys(const QByteArray &phones, QByteArray *perfect, QByteArray *slant, int *count)
{
    const QList<QByteArray> p = phones.split(' ');
    int from = -1, secondary = -1, last = -1;
    *count = 0;
    for (int i = 0; i < p.size(); ++i) {
        if (!vowel(p[i]))
            continue;
        ++*count;
        last = i;
        if (p[i].endsWith('1'))
            from = i;
        else if (p[i].endsWith('2'))
            secondary = i;
    }
    if (from < 0)
        from = secondary >= 0 ? secondary : last;
    perfect->clear();
    slant->clear();
    if (from < 0)
        return;
    for (int i = from; i < p.size(); ++i) {
        QByteArray plain = p[i];
        if (vowel(plain))
            plain.chop(1);
        *perfect += plain + ' ';
        if (vowel(plain))
            *slant += plain + ' ';
        else if (slant->isEmpty() || slant->back() != kind(plain))   // "st" and "s" end alike
            *slant += kind(plain);
    }
}

struct Rhymer {
    QByteArray text;            // "word PHONES", a line each way a word is said
    struct Entry { int line, syllables; uint perfect, slant; };
    QVector<Entry> byWord, byPerfect, bySlant;     // the same lines, sorted three ways
    QByteArray word(const Entry &e) const
    {
        return QByteArray::fromRawData(text.constData() + e.line, text.indexOf(' ', e.line) - e.line);
    }
    QByteArray phones(const Entry &e) const
    {
        const int space = text.indexOf(' ', e.line), end = text.indexOf('\n', e.line);
        return text.mid(space + 1, (end < 0 ? text.size() : end) - space - 1);
    }
};

const Rhymer &rhymer()
{
    static Rhymer r;
    static std::once_flag once;
    std::call_once(once, [] {
        r.text = load("rhymes.txt");
        QByteArray perfect, slant;
        int count = 0;
        for (int from = 0; from < r.text.size();) {
            int end = r.text.indexOf('\n', from);
            if (end < 0)
                end = r.text.size();
            const int space = r.text.indexOf(' ', from);
            if (space > from && space < end) {
                keys(r.text.mid(space + 1, end - space - 1), &perfect, &slant, &count);
                if (!perfect.isEmpty())
                    r.byWord.append({from, count, qHash(perfect), qHash(slant)});
            }
            from = end + 1;
        }
        r.byWord.squeeze();
        r.byPerfect = r.bySlant = r.byWord;
        std::stable_sort(r.byWord.begin(), r.byWord.end(), [](const Rhymer::Entry &a, const Rhymer::Entry &b) {
            return r.word(a) < r.word(b);
        });
        std::sort(r.byPerfect.begin(), r.byPerfect.end(), [](const Rhymer::Entry &a, const Rhymer::Entry &b) { return a.perfect < b.perfect; });
        std::sort(r.bySlant.begin(), r.bySlant.end(), [](const Rhymer::Entry &a, const Rhymer::Entry &b) { return a.slant < b.slant; });
    });
    return r;
}

// The ways a word is said.
QVector<Rhymer::Entry> sayings(const QByteArray &word)
{
    const Rhymer &r = rhymer();
    auto it = std::lower_bound(r.byWord.begin(), r.byWord.end(), word,
                               [&r](const Rhymer::Entry &e, const QByteArray &w) { return r.word(e) < w; });
    QVector<Rhymer::Entry> out;
    for (; it != r.byWord.end() && r.word(*it) == word; ++it)
        out << *it;
    return out;
}

// The lines whose key (perfect or slant) is this one.
template <typename Key>
QVector<Rhymer::Entry> sharing(const QVector<Rhymer::Entry> &sorted, uint hash, Key key)
{
    auto it = std::lower_bound(sorted.begin(), sorted.end(), hash, [key](const Rhymer::Entry &e, uint h) { return key(e) < h; });
    QVector<Rhymer::Entry> out;
    for (; it != sorted.end() && key(*it) == hash; ++it)
        out << *it;
    return out;
}

}  // namespace

QVector<Sense> senses(const QString &word)
{
    static const QHash<QByteArray, QString> names = {{"n", "noun"}, {"noun", "noun"}, {"verb", "verb"},
                                                     {"adj", "adj"}, {"adv", "adv"}};
    const Thesaurus &t = thesaurus();
    QVector<Sense> out;
    const QString lower = word.toLower();
    const QByteArray key = lower.toUtf8();
    auto it = std::lower_bound(t.index.begin(), t.index.end(), key,
                               [&t](const Thesaurus::Entry &e, const QByteArray &k) { return compare(t.word(e), k) < 0; });
    QVector<int> lines;         // (commonest sense first)
    for (; it != t.index.end() && compare(t.word(*it), key) == 0; ++it)
        lines << it->line;
    std::sort(lines.begin(), lines.end());
    for (int i : lines) {
        const QList<QByteArray> parts = t.line(i).split('|');
        Sense s;
        s.pos = names.value(parts[0], QString::fromUtf8(parts[0]));
        for (int j = 1; j < parts.size(); ++j) {
            const bool related = parts[j].startsWith('~');
            const QString w = QString::fromUtf8(related ? parts[j].mid(1) : parts[j]);
            if (w.toLower() != lower)
                (related ? s.related : s.same) << w;
        }
        if (!s.same.isEmpty() || !s.related.isEmpty())
            out << s;
    }
    return out;
}

QVector<Meaning> meanings(const QString &word)
{
    const Glossary &g = glossary();
    const QByteArray key = word.toUtf8().replace("\xE2\x80\x99", "'");
    auto it = std::lower_bound(g.index.begin(), g.index.end(), key,
                               [&g](const Glossary::Entry &e, const QByteArray &k) { return compare(g.word(e), k) < 0; });
    QVector<Meaning> out;
    for (; it != g.index.end() && compare(g.word(*it), key) == 0; ++it) {
        int end = g.defined.indexOf('\n', it->list);
        if (end < 0)
            end = g.defined.size();
        for (const QByteArray &n : g.defined.mid(it->list, end - it->list).split(' ')) {
            const int i = n.toInt();
            if (i < 0 || i + 1 >= g.lines.size())
                continue;
            const QString line = QString::fromUtf8(g.glosses.mid(g.lines[i], g.lines[i + 1] - g.lines[i] - 1));
            Meaning m;
            m.pos = line.section('|', 0, 0);
            const QString gloss = line.section('|', 1);
            const int quote = gloss.indexOf(QLatin1String("; \""));
            m.definition = (quote < 0 ? gloss : gloss.left(quote)).trimmed();
            static const QRegularExpression example(QStringLiteral("\"([^\"]+)\""));
            auto found = example.globalMatch(quote < 0 ? QString() : gloss.mid(quote));
            while (found.hasNext())
                m.examples << found.next().captured(1);
            bool again = false;
            for (const Meaning &had : out)
                again = again || (had.pos == m.pos && had.definition == m.definition);
            if (!again)
                out << m;
        }
    }
    return out;
}

Rhymes rhymes(const QString &word, const std::function<bool(const QString &)> &keep)
{
    const Rhymer &r = rhymer();
    const QByteArray w = word.toLower().replace(QChar(0x2019), '\'').toUtf8();
    QMap<int, QStringList> perfect;
    QSet<QByteArray> seen = {w};
    QVector<QPair<QByteArray, int>> nearby;
    for (const Rhymer::Entry &said : sayings(w)) {
        QByteArray pk, nk, hk, hn;
        int count = 0;
        keys(r.phones(said), &pk, &nk, &count);
        for (const Rhymer::Entry &e : sharing(r.byPerfect, said.perfect, [](const Rhymer::Entry &x) { return x.perfect; })) {
            const QByteArray hit = r.word(e);
            keys(r.phones(e), &hk, &hn, &count);
            if (hk != pk || seen.contains(hit))
                continue;
            seen.insert(hit);
            const QString s = QString::fromUtf8(hit);
            if (!keep || keep(s))
                perfect[e.syllables] << s;
        }
        for (const Rhymer::Entry &e : sharing(r.bySlant, said.slant, [](const Rhymer::Entry &x) { return x.slant; })) {
            keys(r.phones(e), &hk, &hn, &count);
            if (hn == nk)
                nearby << qMakePair(QByteArray(r.word(e)), e.syllables);
        }
    }
    Rhymes out;
    for (auto it = perfect.begin(); it != perfect.end(); ++it) {
        it->sort();
        out.perfect << qMakePair(it.key(), *it);
    }
    for (const auto &hit : nearby) {
        if (seen.contains(hit.first))
            continue;
        seen.insert(hit.first);
        const QString s = QString::fromUtf8(hit.first);
        if (!keep || keep(s))
            out.slant << s;
    }
    std::sort(out.slant.begin(), out.slant.end(), [](const QString &a, const QString &b) {
        return a.size() != b.size() ? a.size() < b.size() : a < b;     // short and plain first
    });
    return out;
}

int syllables(const QString &word)
{
    const QVector<Rhymer::Entry> said = sayings(word.toLower().toUtf8());
    return said.isEmpty() ? 0 : said.first().syllables;
}

QString matchCase(const QString &word, const QString &like)
{
    if (like.size() > 1 && like == like.toUpper())
        return word.toUpper();
    if (!like.isEmpty() && like[0].isUpper() && !word.isEmpty())
        return word[0].toUpper() + word.mid(1);
    return word;
}

void warm()
{
    QThread *t = QThread::create([] {
        thesaurus();
        glossary();
        rhymer();
    });
    QObject::connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start(QThread::LowPriority);
}

}  // namespace Words
