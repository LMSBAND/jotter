// Claude in a window of its own, beside the document it works on.
//
// A claude cell is asked in the document and answers there. Here what is asked
// and said stays out of the document: the window has the conversation, and the
// document gets only what Claude puts in it (`jotter --put`, `jotter --edit`,
// through the page's door). The window that owns this saves the document as
// something is asked, so that Claude reads it as it is.
//
// The window has two tabs, and the one that shows is the one being talked to.
// "Claude" is that conversation. "On the Side" is a second Claude with a
// conversation of its own (sideclaude.h), for asking other things while the
// first one works: it reads and searches and changes nothing, it can be told
// what the main conversation has come to, and neither waits for the other.
#pragma once

#include "kernel.h"
#include "sideclaude.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;

namespace jot {

class ClaudePanel : public QWidget
{
    Q_OBJECT
public:
    explicit ClaudePanel(QWidget *parent = nullptr);

    Kernel *kernel() { return &m_kernel; }      // its own: a cell of the document can run while Claude works
    bool busy() const { return m_kernel.busy(); }
    // Ask it: in the conversation this window has had so far. doc: the document's file ("": it has none yet);
    // cwd, figdir: as for a cell of that document.
    void ask(const QString &text, const QString &doc, const QString &cwd, const QString &figdir);
    void stop();
    void forget();                              // a new conversation (another document was opened in the window)
    QString said() const;                       // all that was asked and answered, as the window shows it
    void typeIn();                              // the keys go to where a question is typed
    // The entries of a curiosity file (what the searches of the repos would like to work on):
    // each one's heading and its "Would like to:" line. And something shown here that nobody asked for.
    static QStringList ideas(const QString &text);
    void note(const QString &text);
    // Something for Claude when it is done with what it is doing (the button beside Stop, or Enter while it
    // works): it is asked then, as if it had been typed and sent. Several are asked as one. Stopped, Claude is
    // not asked: the note is back where it was typed.
    void later(const QString &text);
    QString waiting() const { return m_later; }
    // A file Claude made that is not for the document (Kernel::claudeMade): a bubble that is a window of its
    // own, pulled to any size, a picture as itself and as big as the bubble has room for, with Save (a copy,
    // where the user says: `to` given, there and nobody is asked) and Remove. Either way the bubble goes, and
    // the file with it.
    void showMade(const QString &folder);
    QStringList made() const;                   // the files that have a bubble now
    bool keep(const QString &file, const QString &to = QString());
    void remove(const QString &file);

    // On the side: asked in its own conversation, which goes on from question to question until it is begun
    // afresh. doc, cwd: as for ask(). It is handed the last of the main conversation with the question (what
    // is being answered there now included), and has no part in it; Stop and Start Afresh are its own.
    void askSide(const QString &text, const QString &doc, const QString &cwd);
    void stopSide() { m_side.stop(); }
    void forgetSide();
    bool sideBusy() const { return m_side.busy(); }
    QString sideSaid() const;                   // all that was asked and answered there, as its tab shows it
    QString sideSession() const { return m_side.session(); }
    QString sideModel() const { return m_sideModel; }       // "sonnet" or "haiku"
    void setSideModel(const QString &model);
    bool onSide() const;                        // its tab is the one that shows
    void showSide(bool side);

signals:
    void asking(const QString &text);           // Send: the owner saves the document and calls ask()
    void done();                                // it has answered (or was stopped)
    void askingSide(const QString &text);       // Send, on the side: the owner calls askSide()
    void sideModelChanged(const QString &model);    // picked in its tab: the owner remembers it

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void send();
    void sendSide();
    void show(const QVector<Kernel::Item> &items, bool live);
    void showSideTurn(bool live);
    void nameTabs();
    QVector<SideClaude::Turn> turns() const;

    Kernel m_kernel;
    QPlainTextEdit *m_log = nullptr, *m_ask = nullptr;
    QLabel *m_doing = nullptr;
    QPushButton *m_send = nullptr, *m_after = nullptr;
    QLabel *m_waiting = nullptr;                // the note that waits, a line
    QString m_before, m_asked, m_session;       // the turns that are over; what is being answered; which conversation
    QString m_later, m_cwd;                     // what is asked when this is answered; the document's folder
    bool m_stopped = false;
    QTabWidget *m_tabs = nullptr;
    QVector<SideClaude::Turn> m_turns;          // the last of what was asked and answered here, for the side to be told
    SideClaude m_side;
    QPlainTextEdit *m_sideLog = nullptr, *m_sideAsk = nullptr;
    QLabel *m_sideDoing = nullptr;
    QPushButton *m_sideSend = nullptr, *m_sideNew = nullptr;
    QComboBox *m_sideWho = nullptr;
    QString m_sideBefore, m_sideAsked;          // its turns that are over; what it is answering
    QString m_sideModel = QStringLiteral("sonnet");
    bool m_unseen[2] = {false, false};          // a tab that is not showing has an answer that was not looked at
};

}  // namespace jot
