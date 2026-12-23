// A second Claude, asked on the side while the main one works.
//
// Claude's window (claudepanel.h) has a second tab. What is typed there goes
// to a Claude of its own, in a conversation of its own, whatever the main one
// is doing: neither waits for the other, and both can be answering at once.
// It answers when it is asked and at no other time.
//
// It may look and not touch, and that is not left to asking it nicely. Each
// question is a run of Claude Code (arguments() is all it is started with)
// that has three tools, which read and search files and can change nothing:
// Read, Grep and Glob. No Bash, no Write or Edit; none of the user's
// settings, hooks, skills or MCP servers; nobody to give it a permission; no
// `jotter` on its PATH and no word of the page's door, so it cannot put a
// cell in the document or change one. Claude Code says what a run has as it
// starts: a run that has any other tool, or an MCP server, or is seen to use
// anything else, is stopped there and what it said is not kept.
//
// It is run in the document's folder, as the main one is, and with each
// question it is handed the last of the main conversation as text (context()),
// marked as that, so that it can be asked about what is going on there. It is
// not that conversation and cannot speak into it.
#pragma once

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVector>

class QProcess;

namespace jot {

class SideClaude : public QObject
{
    Q_OBJECT
public:
    // One thing asked and answered in the main conversation: what was asked, what Claude did on the way (a
    // line for each thing), what it said. working: it is being answered now, and that is what there is so far.
    struct Turn { QString asked, did, said; bool working = false; };

    explicit SideClaude(QObject *parent = nullptr);
    ~SideClaude() override;

    static QStringList tools();             // the tools it has, all of them
    // What Claude Code is started with for a question, all of it. model: "sonnet" or "haiku" (anything else:
    // sonnet); session: the conversation it goes on with ("": a new one); doc: the document's file ("": none yet).
    static QStringList arguments(const QString &model, const QString &session, const QString &doc);
    static QString rules(const QString &doc);       // what it is told it is, after Claude Code's own instructions
    // The last of the main conversation, as it is handed over: cut to a size that does not grow with the
    // conversation (the newest turns, each one's long parts shortened), and marked as what it is. "": there is none.
    static QString context(const QVector<Turn> &turns);

    // Ask it. cwd: the document's folder. main: context() as it is now; it goes with the question if it is
    // not what went with the last one. Nothing is asked while it is answering.
    void ask(const QString &question, const QString &main, const QString &model, const QString &doc, const QString &cwd);
    void stop();                            // Stop: what it had said so far stays said
    void forget();                          // a new conversation: the next question begins one
    bool busy() const { return m_run != nullptr; }
    QString session() const { return m_session; }
    QString said() const { return m_said; }         // the answer, as far as it has come
    QString doing() const { return m_doing; }       // what it is doing now, a line ("": nothing to say of it)
    QString wrong() const { return m_wrong; }       // what went wrong, if something did

signals:
    void changed();                         // it said more, or is doing something else
    void done(bool ok);                     // it has answered, or was stopped, or could not

private:
    void heard(const QByteArray &line);
    void end(const QString &why, bool ok = false);
    bool allowed(const QString &tool);

    QProcess *m_run = nullptr;
    QByteArray m_buf;
    QString m_session, m_said, m_doing, m_wrong, m_cwd;
    QString m_handed;                       // the main conversation as it was last handed over
    bool m_checked = false;                 // Claude Code has said what this run has, and it is only what it may have
    bool m_gap = false, m_spoke = false;    // (as for a claude cell: what is said after doing something is a paragraph of its own)
    bool m_failed = false;
    QTimer m_patience;
};

}  // namespace jot
