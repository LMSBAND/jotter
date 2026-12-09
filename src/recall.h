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
// Code is recognised the way the Thousand Brains Project's Monty recognises
// an object it touches (github.com/thousandbrainsproject/tbp.monty), in little:
// every place is a hypothesis in every column. Each function read is one
// touch: a place whose reading agrees gains evidence, one that contradicts it
// (off by more than twice the column's tolerance) gains none, and the step to
// the next function moves every hypothesis one place down its file, where a
// hypothesis with nothing under it loses. A column then stands by its best
// place, and the code is taken as seen before when two or more stand by the
// same one, the marks among them.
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
    };
    struct Folder {
        QString path;
        QDateTime when;                 // when it was last learned
        QStringList files;              // relative to path, those with something in them
        QVector<Unit> units;            // in the order of the files, and down each
    };

    // The functions in a piece of code, in the order they come. lang: as a cell
    // names it ("python"), or a file's extension without the dot ("py"); if it
    // is not one whose functions are known, or there are none, the whole text
    // is one unit when `whole` is set (a cell), and nothing otherwise (a file).
    static QVector<Unit> read(const QString &text, const QString &lang, bool whole);
    // ...and in the cells of a Jotter document (what they printed is left out).
    static QVector<Unit> readDocument(const QString &markdown);

    explicit Recall(const QString &file = QString());   // where what was learned is kept (none given: Jotter's own data folder)
    bool load();                        // what the file holds now, if it changed since it was last read
    bool learn(const QString &folder, QString *said = nullptr);     // read it (again); false: nothing in it to learn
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
    };
    // Where this code was seen. notFile: a file whose own places do not count
    // (the document the code is in).
    Answer where(const QString &code, const QString &lang, const QString &notFile = QString()) const;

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
    static QString unlinked(const QString &info);       // the fence line of an ordinary cell again
    QString original(const QString &info) const;        // the file a linked cell is from, on this machine ("": it is not here)
    static QString repoOf(const QString &folder);       // where a folder that is a git checkout was cloned from ("": it is none)

private:
    bool save() const;
    QString m_file;
    QDateTime m_read;                   // the file's time when it was last read or written
    QVector<Folder> m_folders;
};

}  // namespace jot
