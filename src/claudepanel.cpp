#include "claudepanel.h"

#include "model.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QVBoxLayout>

namespace jot {

ClaudePanel::ClaudePanel(QWidget *parent) : QWidget(parent)
{
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(6, 6, 6, 6);
    column->setSpacing(4);
    m_log = new QPlainTextEdit(this);
    m_log->setObjectName("claudeLog");
    m_log->setReadOnly(true);
    m_log->setFrameShape(QFrame::NoFrame);
    m_log->setPlaceholderText(tr("Ask Claude to work on this document. What it writes goes into the document; what it says stays here."));
    m_doing = new QLabel(this);                 // what it is doing now, a line
    m_doing->setObjectName("claudeDoing");
    m_doing->setEnabled(false);
    m_doing->setTextFormat(Qt::PlainText);
    m_ask = new QPlainTextEdit(this);
    m_ask->setObjectName("claudeAsk");
    m_ask->setPlaceholderText(tr("Enter sends, Shift+Enter is a new line"));
    m_ask->setFixedHeight(fontMetrics().lineSpacing() * 4 + 12);
    m_ask->setTabChangesFocus(true);
    m_ask->installEventFilter(this);
    m_send = new QPushButton(tr("Send"), this);
    m_send->setObjectName("claudeSend");
    auto *row = new QHBoxLayout;
    row->addWidget(m_doing, 1);
    row->addWidget(m_send);
    column->addWidget(m_log, 1);
    column->addWidget(m_ask);
    column->addLayout(row);
    connect(m_send, &QPushButton::clicked, this, [this] { busy() ? stop() : send(); });
    connect(&m_kernel, &Kernel::printed, this, [this] { show(m_kernel.output(), true); });
}

bool ClaudePanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_ask && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !(key->modifiers() & Qt::ShiftModifier)) {
            send();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ClaudePanel::typeIn()
{
    m_ask->setFocus();
}

void ClaudePanel::send()
{
    const QString text = m_ask->toPlainText().trimmed();
    if (text.isEmpty() || busy())
        return;
    emit asking(text);
}

void ClaudePanel::ask(const QString &text, const QString &doc, const QString &cwd, const QString &figdir)
{
    if (busy() || text.trimmed().isEmpty())
        return;
    m_asked = text.trimmed();
    m_ask->clear();
    m_send->setText(tr("Stop"));
    show({}, true);
    QString info = QStringLiteral("claude panel=\"1\"");
    info = withInfoValue(withInfoValue(info, "resume", m_session), "doc", doc);
    m_kernel.run(info, m_asked, cwd, figdir, [this](const QVector<Kernel::Item> &items, bool) {
        if (!m_kernel.claudeSession().isEmpty())
            m_session = m_kernel.claudeSession();
        show(items, false);
        m_before = said();
        m_asked.clear();
        m_send->setText(tr("Send"));
        m_doing->clear();
        emit done();
    });
}

void ClaudePanel::stop()
{
    m_kernel.interrupt();
}

void ClaudePanel::forget()
{
    if (busy())
        stop();
    m_session.clear();
    m_before.clear();
    m_asked.clear();
    m_log->clear();
    m_doing->clear();
}

QStringList ClaudePanel::ideas(const QString &text)
{
    QStringList all;
    QString title, wish;
    auto keep = [&] {
        if (!title.isEmpty())
            all << (wish.isEmpty() ? title : title + "\n  " + wish);
        title.clear();
        wish.clear();
    };
    const QStringList lines = text.split('\n');
    for (const QString &line : lines) {
        if (line.startsWith("## ")) {
            keep();
            title = line.mid(3).trimmed();
        } else if (!title.isEmpty() && wish.isEmpty() && line.startsWith("Would like to:")) {
            wish = line.trimmed();
        }
    }
    keep();
    return all;
}

// It goes with the turns that are over, so that what is asked next comes under it.
void ClaudePanel::note(const QString &text)
{
    if (busy() || text.trimmed().isEmpty())
        return;
    if (!m_before.isEmpty())
        m_before += "\n\n" + QString(24, QChar(0x2500)) + "\n\n";
    m_before += text.trimmed();
    m_log->setPlainText(m_before);
    m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
}

QString ClaudePanel::said() const
{
    return m_log->toPlainText();
}

// The turn that is being answered, under those that are over: what was asked, what
// has been said so far, and what went wrong. What Claude is doing is one line by the button.
void ClaudePanel::show(const QVector<Kernel::Item> &items, bool live)
{
    QString answer, wrong, step;
    for (const Kernel::Item &item : items) {
        if (item.type == Kernel::Item::Text)
            answer += item.text;
        else if (item.type == Kernel::Item::Error)
            wrong += item.text;
        else if (item.type == Kernel::Item::Step)
            step = item.text.trimmed().section('\n', -1);
    }
    static const QRegularExpression gaps(QStringLiteral("\n{3,}"));
    answer = answer.trimmed().replace(gaps, QStringLiteral("\n\n"));
    QString text = m_before;
    if (!text.isEmpty())
        text += "\n\n" + QString(24, QChar(0x2500)) + "\n\n";
    text += "> " + QString(m_asked).replace("\n", "\n  ");
    if (!answer.isEmpty())
        text += "\n\n" + answer;
    if (!wrong.trimmed().isEmpty())
        text += "\n\n" + wrong.trimmed();
    m_log->setPlainText(text);
    m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
    m_doing->setText(live ? (step.isEmpty() ? tr("Working…") : m_doing->fontMetrics().elidedText(step, Qt::ElideRight, 360)) : QString());
}

}  // namespace jot
