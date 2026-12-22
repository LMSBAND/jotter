// Code Jotter has seen before, and where.
//
// A folder is learned when asked (Cell > Seen Before > Learn a Folder), never
// on its own: every function in its code files, and every cell of its Jotter
// documents, becomes a place: this file, this far down it. Of each place five
// columns each keep a reading of their own:
//     shape   how long it is, how many arguments, how deep, how branchy
//     vocab   the words of its name
//     body    the names it uses
//     edge    the outline its indentation draws down the left side
//     marks   its punctuation, the ink that is not letters
// The last two do not read a word, so they still know code whose every name
// was changed.
//
// Where the folder, or a folder in it, is a git checkout, the code of the
// branches that are not checked out is learned as well, from git: a file as
// it is on another branch, where that is not as any file checked out is. And
// a folder inside a learned one is not learned by itself: it would all be
// there twice.
//
// Code is recognised the way the Thousand Brains Project's Monty recognises
// an object it touches (github.com/thousandbrainsproject/tbp.monty), in little:
// every place is a hypothesis in every column. Each function read is one
// touch: a place whose reading agrees gains evidence, one that contradicts it
// (off by more than twice the column's tolerance) gains none, and the step to
// the next function moves every hypothesis one place down its file, where a
// hypothesis with nothing under it loses. A column then stands by its best
// place, and the code is taken as seen before when two or more stand by the
// same one, the marks among them.
//
// That knows whole functions. A piece of one, or what stands between them
// (the includes, a class's members, a script's own lines), is known a line at
// a time: every line of code in the folder is a place too, read by the columns
// that can read a line (vocab cannot: a line has no name), and each line of
// the text is one touch, the step to the next moving every hypothesis one
// line down. A line may be missing on either side, or not as it was. What the
// lines are in (a function, a class) is said with where they are.
//
// And beside what code looks like, what it is called: every name, where it is
// a function's or a class's, and how many lines of which files use it.
#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

namespace jot {

class Recall
{
public:
    enum Column { Shape, Vocab, Body, Edge, Marks, Columns };
    enum { Width = 35 };                // readings in all: 4 + 4 + 8 + 9 + 10
    static QString columnName(int column);

    // One function, or one cell that has none.
    struct Unit {
        QString name;                   // the function's; "" for a cell without one
        int line = 0;                   // where it starts in its file, from 1
        int file = 0;                   // which of the folder's files
        float f[Width] = {};            // the columns' readings, one after another
        quint8 has = 0;                 // bit c: column c has something to go on
        QString head, doc;              // what it says of itself: its head as one line, and the first line written about it
        quint64 same = 0;               // its text, as a number: two with the same are the same, line for line
    };
    // A class (a struct, an enum): what the functions and the lines inside it belong to.
    struct Scope {
        QString name;
        int file = 0, line = 0, lines = 0;
        QString doc;                    // the first line written about it
    };
    // One line of code, as the columns that read a line read it.
    struct Line {
        quint64 ink = 0;                // marks: how many of each kind; shape: how many words; edge: further in than the line before, or back out
        quint32 names = 0;              // body: the names it uses, a bit for each
        quint32 line = 0;               // where it is in its file, from 1
    };
    // A name, and how many lines of a file use it.
    struct Use {
        quint64 name = 0;
        qint32 file = 0;
        quint32 lines = 0;
    };
    // A file as it was when it was read: one that has changed since is read again.
    struct Read {
        QString file;                   // relative to the folder
        qint64 changed = 0, size = 0;   // when it was last written (ms), and how long it was
    };
    struct Folder {
        QString path;
        QDateTime when;                 // when it was last learned
        QStringList files;              // relative to path, those with something in them
        QVector<Unit> units;            // in the order of the files, and down each
        QVector<Scope> scopes;          // likewise
        QVector<Line> lines;            // every line of code, likewise
        QVector<int> starts;            // where each file's lines begin among them, and at the end how many there are
        QVector<Use> uses;              // by name, then file
        QVector<Read> read;             // every file that was read, by name: those with nothing in them too
    };

    // The functions in a piece of code, in the order they come. lang: as a cell
    // names it ("python"), or a file's extension without the dot ("py"); if it
    // is not one whose functions are known, or there are none, the whole text
    // is one unit when `whole` is set (a cell), and nothing otherwise (a file).
    static QVector<Unit> read(const QString &text, const QString &lang, bool whole);
    // ...and in the cells of a Jotter document (what they printed is left out).
    static QVector<Unit> readDocument(const QString &markdown);
    // The lines of code in a text (one with no word in it, a brace alone, says
    // nothing and is not one), and the classes.
    static QVector<Line> readLines(const QString &text, const QString &lang);
    static QVector<Scope> readScopes(const QString &text, const QString &lang);

    explicit Recall(const QString &file = QString());   // where what was learned is kept (none given: Jotter's own data folder)
    bool load();                        // what the file holds now, if it changed since it was last read
    bool learn(const QString &folder, QString *said = nullptr);     // read it (again); false: nothing in it to learn
    // The folders that were learned, as they are now: only the files that
    // have changed since (or are new, or gone) are read again. How many those
    // were; nothing is written if there were none. A folder that is not there
    // any more stays as it was learned.
    int refresh();
    void forget(const QString &folder);
    const QVector<Folder> &folders() const { return m_folders; }
    int places() const;

    struct Answer {
        bool sure = false;              // two columns or more stand by the same place, the marks among them
        int agree = 0, of = 0;          // how many do, of how many had something to go on
        int functions = 0;              // how many functions (or cells) the text was read as
        QString folder, file, name;     // the place: of the first of them
        int line = 0;
        int alike = 0;                  // other places that look exactly the same
        QStringList columns;            // the columns that stand by it
        // The text is not a whole function or cell, but lines that were seen:
        bool part = false;
        int to = 0;                     // ...from `line` to this one,
        bool scope = false;             // ...in the function `name`, or (scope) the class; "": in neither
    };
    // Where this code was seen: as the functions it is, or else as the lines it
    // is. notFile: a file whose own places do not count (the document the code
    // is in).
    Answer where(const QString &code, const QString &lang, const QString &notFile = QString()) const;

    // ---- names ---------------------------------------------------------------------
    struct Known {
        struct At {
            QString folder, file, name;
            int line = 0;
            bool scope = false;         // a class, not a function
            QString head, doc;          // as its Unit has them
            quint64 same = 0;
            int lines = 0;              // how long it is
        };
        QVector<At> defined;            // the functions and classes of that name
        int lines = 0, files = 0;       // how many lines use it, in how many files
        QVector<QPair<QString, int>> most;      // those files (their paths), the one that uses it most first
        bool keyword = false;           // a word of a language, not a name somebody gave
    };
    Known known(const QString &name) const;
    int used(const QString &name) const;        // on how many lines that name is

    // ---- looked up, as in a reference ------------------------------------------------
    // What is asked for in words ("write a png", "wall"): the functions and
    // classes whose name, or the line written about them, or file, has those
    // words, the likeliest first. No word has to be the whole of a name. One
    // that is in several places the same is given once, with the others in
    // `also`. under: only what is in that folder or file. names: only by what
    // they are called.
    struct Entry {
        Known::At at;
        int used = 0;                   // how many lines use its name
        QStringList also;               // the other places that have the same text
    };
    QVector<Entry> find(const QString &words, const QString &under = QString(), int most = 15, bool names = false) const;
    // The functions that have the name on a line of theirs, the one that has it
    // most first ("": the lines of a file that are in no function).
    struct Caller {
        QString folder, file, name;
        int line = 0, times = 0;
    };
    QVector<Caller> callers(const QString &name, int most = 40) const;
    // The functions of the learned folders that a function calls, as they come in it.
    QStringList calls(const Known::At &at) const;

    // ---- the same thing twice --------------------------------------------------------
    // Lines of code that are in a learned folder more than once, the same
    // line for line: `fewest` of them running or more.
    struct Copies {
        struct At {
            QString file, name;         // the file, and the function (scope: class) the lines are in ("": neither)
            int from = 0, to = 0;       // its lines there
            bool scope = false;
        };
        int lines = 0;                  // how many lines of code each is
        QVector<At> places;             // two or more
    };
    // Those where the most would be saved by having them once, first.
    QVector<Copies> copies(const QString &folder, int fewest = 6) const;

    // ---- cells that are a function from a learned folder ------------------------
    // Such a cell's fence line says where its text is from:
    //     ```python from="bloodsuckers/skate/game.gd#_end_kick" repo="https://github.com/..." at="1c9f02ab"
    // the folder's name, the file in it, the function (n="2": and the one after
    // it); where the folder can be cloned from, if it is a git checkout; and a
    // stamp of the text as it was last taken from the file, by which text that
    // was since changed in the document is known, and left alone. The text in
    // the document is what a reader without the folder sees. One who clones it
    // and learns the folder has the cell follow their copy: the function is
    // looked for by its address and, if it is not there (renamed, moved, the
    // folder under another name), by what it looks like.
    enum Fetched {
        NotLinked,      // the cell is not one of these
        Same,           // its text is the file's
        Changed,        // the file's is different now: it is given
        Followed,       // ...and was found somewhere else than the fence line said
        EditedHere,     // the cell's text was changed in the document: it is left alone
        NoFolder,       // nothing by the folder's name has been learned on this machine
        Lost,           // it has, but the function is not to be found in it
    };
    Fetched fetch(const QString &info, const QString &code, const QString &notFile, QString *newInfo, QString *newCode) const;
    // The cell made a link to where it was seen: its fence line and the file's
    // text. false: it was not seen, or not as a function with a name.
    bool link(const QString &info, const QString &code, const QString &notFile, QString *newInfo, QString *newCode) const;
    // The cell that a function of a learned folder is: a fence line that links
    // to it, as link() makes, and the file's text. like: where the file has
    // several functions of that name, text like the one meant. false: it is
    // a class, or the file is not as it was learned.
    bool cellOf(const Known::At &at, const QString &like, QString *info, QString *code) const;
    static QString unlinked(const QString &info);       // the fence line of an ordinary cell again
    QString original(const QString &info) const;        // the file a linked cell is from, on this machine ("": it is not here)
    // A file of a folder can be one of a git branch that is not checked out
    // (see recall.cpp): which branch ("": it is a file on the disk), and the
    // file's own name; and a place in either, as it is said.
    static QString branchOf(const QString &file, QString *plain = nullptr);
    static QString place(const QString &folder, const QString &file, int line = 0);
    static QString repoOf(const QString &folder);       // where a folder that is a git checkout was cloned from ("": it is none)

private:
    bool save() const;
    bool build(const QString &path, const Folder *was, Folder *now, int *anew) const;
    Answer asWhole(const QString &code, const QString &lang, const QString &notFile) const;
    Answer asLines(const QString &code, const QString &lang, const QString &notFile) const;
    QString m_file;
    QDateTime m_read;                   // the file's time when it was last read or written
    QVector<Folder> m_folders;
};

// What `jotter --seen` says, to a program that asks rather than a person who
// looks (Claude, from a claude cell). what:
//     ""              the folders that were learned
//     a file          which of its functions (a document's cells) are somewhere else too
//     file:from-to    whether those lines of it are
//     "-"             whether `text` is, read as `lang`
//     a name          where the functions and classes of that name are, and how much it is used
//     a folder        what is in it: its files, and their classes and functions
//     words           the functions and classes that the words fit
// under: (with words, or alone) only what is in that folder or file.
QString seenSaid(const Recall &recall, const QString &what, const QString &text = QString(), const QString &lang = QString(),
                 const QString &under = QString());

// What `jotter --put` is to put in the document it is run from, as a cell.
// what:
//     a name          the function of that name in a learned folder: a cell that follows its file
//     file:line       the function that is there (a name can be several functions': --seen says where each is)
//     a file          its text, as a cell in the language its name says (or `lang`): the cell does not follow it
//     "-"             `text`, as a cell in `lang`
// true: its fence line and text. false: there is no such cell, and `said` is why.
bool cellAsked(const Recall &recall, const QString &what, const QString &text, const QString &lang,
               QString *info, QString *code, QString *said);

}  // namespace jot
