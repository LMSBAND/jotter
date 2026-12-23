// Claude in a window of its own, beside the document it works on.
//
// A claude cell is asked in the document and answers there. Here what is asked
// and said stays out of the document: the window has the conversation, and the
// document gets only what Claude puts in it (`jotter --put`, `jotter --edit`,
// through the page's door). The window that owns this saves the document as
// something is asked, so that Claude reads it as it is.
#pragma once

#include "heckler.h"
#include "kernel.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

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
    // The heckler (heckler.h): a small model that remarks on the work after each answer, in a strip of its
    // own under the conversation and never in it, and can do nothing else. Off until it is turned on in that
    // strip, because each remark is a run of the user's own Claude Code; model: "haiku" or "sonnet". Turned
    // off, one that is being thought of is dropped. What is asked and answered in this window it sees by
    // itself; a claude cell of the document is told to it with heard(). Each remark is added by Jotter to the
    // document's sidelines (Heckler::sidePath), or kept for when the document has a file.
    void setHeckler(bool on, const QString &model = QString());
    bool heckling() const { return m_heckling; }
    QString hecklerModel() const { return m_hecklerModel; }
    QString heckled() const;                    // what its strip says now
    bool hecklerBusy() const { return m_heckler.busy(); }   // it is thinking of something to say
    void heard(const QString &asked, const QVector<Kernel::Item> &items, const QString &doc);

signals:
    void asking(const QString &text);           // Send: the owner saves the document and calls ask()
    void done();                                // it has answered (or was stopped)
    void hecklerChanged(bool on, const QString &model);     // in its strip: the owner remembers it
    void sidelinesWanted();                     // the strip's button: the owner opens the document's sidelines

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void send();
    void show(const QVector<Kernel::Item> &items, bool live);
    void sideline();

    Kernel m_kernel;
    QPlainTextEdit *m_log = nullptr, *m_ask = nullptr;
    QLabel *m_doing = nullptr;
    QPushButton *m_send = nullptr, *m_after = nullptr;
    QLabel *m_waiting = nullptr;                // the note that waits, a line
    QString m_before, m_asked, m_session;       // the turns that are over; what is being answered; which conversation
    QString m_later, m_cwd;                     // what is asked when this is answered; the document's folder
    bool m_stopped = false;
    Heckler m_heckler;
    QCheckBox *m_heckle = nullptr;
    QComboBox *m_hecklerWho = nullptr;
    QLabel *m_hecklerSaid = nullptr;
    bool m_heckling = false;
    QString m_hecklerModel = QStringLiteral("haiku"), m_doc;       // ...and the document the conversation is about ("": it has no file yet)
    QVector<Heckler::Turn> m_turns;             // the last of what was asked and answered, for it to remark on
    QStringList m_remarks;                      // what it has said
    struct Entry { QDateTime when; QString quip, note; };
    QVector<Entry> m_unwritten;                 // remarks that wait for the document to have a file
};

}  // namespace jot
