// The heckler: a small model in the corner of Claude's window, which watches
// what is asked and answered there and says something short about the work.
//
// It can do nothing else, and that is not left to asking it nicely. It is a
// run of Claude Code of its own for each remark (arguments() is all it is
// started with): no tools at all, none of the user's settings, hooks, skills
// or MCP servers, nobody to give it a permission, in an empty folder of its
// own, with no `jotter` on its PATH and no word of the page's door. It is not
// the conversation it watches and never writes into it: it is handed the last
// of that conversation as text, and what it says back is text. Claude Code
// says what tools a run has as it starts; a run that has any, or that uses
// one, is stopped there and nothing it said is kept.
//
// The one thing its words are added to is a document on the side, which
// Jotter writes and the model never sees: `notes - sidelines.md` beside
// `notes.md`, a dated entry for each remark. One for each document, because
// the conversation in Claude's window is about one document (it is forgotten
// when another is opened), and beside it, because that is where a document's
// things are looked for. What goes in is plain words (see plain()): nothing
// the model writes can be a cell, a live value, a picture or a link.
#pragma once

#include <QDateTime>
#include <QObject>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QVector>
#include <memory>

class QProcess;

namespace jot {

class Heckler : public QObject
{
    Q_OBJECT
public:
    // One thing asked and answered: what was asked, what Claude did on the way (a line for each thing), what it said.
    struct Turn { QString asked, did, said; };

    explicit Heckler(QObject *parent = nullptr);
    ~Heckler() override;

    // What Claude Code is started with for a remark, all of it. model: "haiku" or "sonnet" (anything else: haiku).
    static QStringList arguments(const QString &model);
    static QString rules();                 // what it is told it is (in place of Claude Code's own instructions)
    // What it is handed: the last of the conversation, cut to a size that does not grow with it (the newest
    // turns, each one's long parts shortened), the document's name, and its own last remarks, not to say twice.
    static QString brief(const QVector<Turn> &turns, const QString &document, const QStringList &remarks);
    // Its reply's two parts: the quip for the window ("QUIP: ..."), and, if it had one, a note worth
    // keeping ("NOTE: ..."). A reply that is not in that form is all quip. Both cut to a size.
    static void parse(const QString &reply, QString *quip, QString *note);

    // The document on the side: where it is for a document ("": that one has no file yet), text as plain
    // words in Markdown, and an entry added to the end (the file is begun if it is not there).
    static QString sidePath(const QString &document);
    static QString plain(const QString &text);
    static bool begin(const QString &path, const QString &document);    // (its heading and what it is, if it is not there yet)
    static bool addEntry(const QString &path, const QString &document, const QDateTime &when, const QString &quip, const QString &note);

    // Remark on this. One that is still being thought of is dropped for it: the newest answer is the one
    // that is remarked on. Nothing waits for it, and it ends by itself after a minute.
    void watch(const QVector<Turn> &turns, const QString &document, const QStringList &remarks, const QString &model);
    void stop();
    bool busy() const { return m_run != nullptr; }

signals:
    void remarked(const QString &quip, const QString &note);
    void failed(const QString &why);        // it had nothing to say for itself: why, in a line

private:
    void heard(const QByteArray &line);
    void end(const QString &why);

    QProcess *m_run = nullptr;
    QByteArray m_buf;
    QString m_reply;
    bool m_bare = false;                    // Claude Code has said this run has no tools
    QString m_wrong;
    QTimer m_patience;
    std::unique_ptr<QTemporaryDir> m_nowhere;       // the empty folder it is run in
};

}  // namespace jot
