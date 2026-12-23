// Running code for the editor.
//
// Python cells go to one persistent kernel process per document
// (data/kernel_worker.py), so variables carry over between cells like in a
// notebook. SQL cells run in that process too, which is how the two hand
// things to each other. Other languages are one-shot: write the cell to a temp file, run the
// tool, collect what it prints (and the picture, for diagram languages).
//
// Either way the result is a list of output items, in order.
#pragma once

#include <QJsonArray>
#include <QMap>
#include <QJsonObject>
#include <QObject>
#include <memory>
#include <QProcess>
#include <QQueue>
#include <QTemporaryDir>
#include <QTimer>
#include <QVector>
#include <functional>

class QTextDecoder;

namespace jot {

// The Python that runs cells (and typesets formulas where there is no LaTeX):
// the machine's own if it can plot, otherwise the one shipped beside Jotter.
QString defaultPython();
QString bundledPython();            // "" unless Jotter was packaged with one
QString rProgram();                 // the Rscript that R cells run with: Jotter's own if it was packaged with one, else the machine's ("": none)
QString claudeProgram();            // Claude Code, which claude cells are put to ("": it is not installed on this machine)
void claudeEnvironment(QProcessEnvironment &env, const QString &program);   // ...and where the node it is a program for is found
void rEnvironment(QProcessEnvironment &env);    // what R needs to be told
QProcessEnvironment pythonEnvironment(const QString &python);
// Where `pip install` in a cell puts a library, for this Python: a folder of
// Jotter's own that every cell's Python looks in ("" on Windows, where the
// Python Jotter comes with can be added to as it is).
QString librariesDir(const QString &python);
// pip, putting a newer version into such a folder, leaves the record of the
// older one beside the new one's: only the newest of each library's is kept.
void tidyLibraries(const QString &dir);
// A process that can be stopped together with everything it started (GroupProcess, in kernel.cpp): made,
// then adopted right after it is started, and stopped as a whole.
QProcess *groupProcess(QObject *parent);
void adoptGroup(QProcess *process);
void stopGroup(QProcess *process);
// Helper scripts ship inside the binary; this gives one a file name.
QString scriptPath(const QString &name);

class Kernel : public QObject
{
    Q_OBJECT
public:
    struct Item {
        enum Type { Text, Error, Image, Step } type;
        QString text;           // what was printed, or (Image) the file name written into figdir; (Step, of a
                                // claude cell) what Claude did on the way to what it said, a line for each thing
    };
    using Done = std::function<void(const QVector<Item> &items, bool ok)>;

    explicit Kernel(QObject *parent = nullptr);
    ~Kernel() override;

    QString python;                                 // interpreter for Python cells; empty = defaultPython()

    // A claude cell is something asked of Claude Code, which answers under
    // it: started in the document's folder, as the user of this machine has
    // it set up and signed in. Nobody is there to be asked for permission, so
    // what would need asking is refused, unless claudeMode (the user's own
    // setting, never a document's) is one of Claude Code's permission modes
    // that allow more: "acceptEdits", "auto". The cell's fence line may say
    // which conversation it goes on with (resume="..."), the document it is
    // in (doc="..."), and a model (model="...").
    QString claudeMode;
    QString claudeSession() const { return m_claudeSession; }
    // Where Claude, asked from its own window, makes a file that was asked for and is not for the document
    // (a picture, a table): the window shows what is there, to be kept or removed. "": there is no such folder yet.
    QString claudeMade() const;   // the conversation the last claude cell was part of ("": it had none)
    // Where a program that a cell runs reaches the page the cell is on: the
    // editor's own door (Editor::putCell), which every cell finds the name of
    // in JOTTER_PAGE. `jotter --put` gives it a cell to put in the document.
    // "": there is none.
    QString page;

    // Variables every cell finds in its environment, whatever its language.
    // They are the user's own (passwords, the database to use): kept in
    // Jotter's settings, never in a document.
    void setEnvironment(const QMap<QString, QString> &vars);
    QStringList environmentNames() const { return m_env.keys(); }     // (for completing them in cells)
    static QMap<QString, QString> parseEnvironment(const QString &text);    // "NAME=value" lines

    // A cell has nobody at its keyboard, so a tool that stops for a password
    // (sudo, ssh, steamcmd) gets none and fails. With this on, a one-shot cell
    // keeps a way to be answered. On Linux and the Mac it reads from a
    // terminal Jotter holds the other end of, and a tool turning that
    // terminal's echo off is taken for a password being asked for; on Windows
    // its input stays open. Either way a last line that asks (for a password,
    // a passphrase, yes or no) and is then left waiting is taken for a
    // question too. passwordWanted() says so; answerPassword() types the answer in.
    void setPasswordPrompt(bool on) { m_passwordPrompt = on; }
    void answerPassword(const QString &password);

    // The program that answers ssh, git and sudo -A when they want a password
    // (SSH_ASKPASS, GIT_ASKPASS, SUDO_ASKPASS): Jotter itself, started again by
    // the tool, which then shows a small window that asks (see askpass.h). ""
    // (as in the tests) leaves those variables alone.
    static QString askpassProgram;

    // A running cell is a terminal of a kind: what it has printed so far is
    // there to show as it comes (printed() says there is more), and a line
    // typed is its input, as if typed into a terminal. A one-shot cell reads
    // it from a terminal of its own (Linux, the Mac), which also echoes it,
    // or from its standard input (Windows), where Jotter echoes it; a Python
    // cell gets it from input() or getpass().
    QVector<Item> output() const;                   // what the running cell has printed so far
    bool canType() const;                           // it can be typed into
    bool typingSecret() const;                      // what is typed now is a password: not to be shown
    void type(const QString &line);                 // a line for it (without the newline)
    void endInput();                                // Ctrl+D: nothing more is coming

    // What each expression comes to in the Python session, or the R one
    // (session: "python" or "r"), for the live values in the text: done() gets
    // {"ok": bool, "text": "..."} for each, in order. Queued like a cell. False
    // (and nothing done) if that session is not running: nothing has been
    // worked out there, so there is nothing new. The expressions may use what
    // the other session has, too (numbers, text, lists, tables), where this one
    // has nothing by that name: `total_r - total_py` works in either.
    bool evaluate(const QString &session, const QStringList &exprs, const QString &cwd, const QString &figdir,
                  std::function<void(const QJsonArray &)> done);
    static QString sessionOf(const QString &info);  // the session a cell runs in: "python" (SQL cells too), "r", or "" (it has none)

    static bool canRun(const QString &info);
    // Queue a cell. done(items, ok) is called when it finishes.
    void run(const QString &info, const QString &code, const QString &cwd, const QString &figdir, Done done);
    bool busy() const { return m_job != nullptr; }
    QString state() const { return m_state; }       // "off" | "idle" | "busy"

    void interrupt();       // stop the running cell and forget anything queued behind it
    void restart();         // throw away the Python session; the next cell starts a fresh one
    void shutdown();

signals:
    void stateChanged(const QString &state);
    void aboutToRun();                              // a cell was handed over: the last moment to set what it runs with
    // The line the tool asked with, and whether what it wants is a secret
    // (a password) rather than, say, yes or no. answerPassword() or interrupt().
    void passwordWanted(const QString &prompt, bool secret);
    void printed();                                 // the running cell printed more (see output())
    void waiting();                                 // it stopped on a line it did not end: it may be waiting for an answer

private:
    struct Job {
        QString info, code, cwd, figdir;
        Done done;
        QVector<Item> items;
        QString tmp;
        void add(const QString &s, Item::Type type = Item::Text);
        QStringList exprs = {};                             // (evaluate) the expressions, in place of a cell
        std::function<void(const QJsonArray &)> values = {};
        QJsonArray got = {};
        // (evaluate) What the other session has, for the expressions to use
        // where this one has nothing by that name: asked of the other one by a
        // job of its own (lend) just before this one, and shared between the two.
        bool lend = false;
        std::shared_ptr<QJsonObject> given = {};
    };
    void setState(const QString &state);
    void pump();
    void finish(bool ok);
    struct Session {
        QProcess *proc = nullptr;   // the kernel process
        QString cwd;
        QByteArray buf;             // what it has sent that is not dealt with yet
        QTextDecoder *decoder = nullptr;
    };
    void runSession(Job *job, Session *s);
    void runOnce(Job *job);
    void runClaude(Job *job);
    void claudeSaid(const QByteArray &line);
    void send(Session *s, const QJsonObject &msg);
    void stopSession(Session *s);
    void readSession(Session *s);
    void watchTerminal();
    void ask(const QString &prompt, bool secret);
    void drainTerminal();
    QProcessEnvironment cellEnvironment(QProcessEnvironment env) const;

    QString m_state = QStringLiteral("off");
    QQueue<Job *> m_queue;
    Job *m_job = nullptr;
    QMap<QString, QString> m_env;
    Session m_python, m_r;          // one for Python (and SQL) cells, one for R cells
    Session *m_in = nullptr;        // the one the running cell is in (none: it is a one-shot process)
    QProcess *m_once = nullptr;     // a one-shot process
    QByteArray m_onceOut;           // what it has printed so far
    QByteArray m_claudeBuf;         // (a claude cell) what Claude Code has sent that is not dealt with yet
    std::unique_ptr<QTemporaryDir> m_cells;     // ...where it writes the text of a cell it gives the page (see runClaude)
    QString m_claudeSession;
    bool m_claudeSpoke = false;     // it has said something in this run...
    bool m_claudeGap = false;       // ...and what it says next is a paragraph of its own
    bool m_claudeFailed = false;
    QByteArray m_said;              // the last of that, and of what it wrote to its terminal (a question, mostly)
    bool m_passwordPrompt = false;
    int m_tty = -1;                 // our end of its terminal, while it has one
    int m_hidden = 0;               // how many looks in a row found that terminal's echo off
    bool m_inputOpen = false;       // (Windows) the cell's input is kept open, so that a question can be answered
    int m_quiet = 0;                // how many looks in a row found nothing new printed...
    qint64 m_printed = 0;           // ...going by how much has been printed in all,
    qint64 m_looked = -1;           // ...and how much that was at the last look
    bool m_asking = false;          // a question is with the user; the answer is awaited
    qint64 m_askedAt = -1;          // m_printed when the last answer went in: the same question is not asked twice
    bool m_stopping = false;        // Stop was asked for the one-shot process
    bool m_askSecret = false;       // what is being asked is a password
    qint64 m_waitedAt = -1;         // m_printed when waiting() was last said: not again for the same line
    bool m_pyWaiting = false;       // the Python cell is in input() (or getpass(), m_pySecret)
    bool m_pySecret = false;
    QByteArray m_token;             // what follows \x1e in the kernel's control records, so that a cell printing \x1e is not taken for one
    QTimer m_watch;
    int m_seq = 0;
};

}  // namespace jot
