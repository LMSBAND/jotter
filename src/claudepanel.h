// Claude in a window of its own, beside the document it works on.
//
// A claude cell is asked in the document and answers there. Here what is asked
// and said stays out of the document: the window has the conversation, and the
// document gets only what Claude puts in it (`jotter --put`, `jotter --edit`,
// through the page's door). The window that owns this saves the document as
// something is asked, so that Claude reads it as it is.
#pragma once

#include "kernel.h"

#include <QWidget>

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

signals:
    void asking(const QString &text);           // Send: the owner saves the document and calls ask()
    void done();                                // it has answered (or was stopped)

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void send();
    void show(const QVector<Kernel::Item> &items, bool live);

    Kernel m_kernel;
    QPlainTextEdit *m_log = nullptr, *m_ask = nullptr;
    QLabel *m_doing = nullptr;
    QPushButton *m_send = nullptr;
    QString m_before, m_asked, m_session;       // the turns that are over; what is being answered; which conversation
};

}  // namespace jot
