#include "claudepanel.h"

#include "model.h"

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLocale>
#include <QTimer>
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
    m_after = new QPushButton(tr("After This"), this);      // beside Stop, while Claude works
    m_after->setObjectName("claudeAfter");
    m_after->setToolTip(tr("Leave what is typed as a note for Claude: it is asked when Claude is done with this"));
    m_after->hide();
    m_waiting = new QLabel(this);
    m_waiting->setObjectName("claudeWaiting");
    m_waiting->setTextFormat(Qt::PlainText);
    m_waiting->setEnabled(false);
    m_waiting->hide();
    auto *row = new QHBoxLayout;
    row->addWidget(m_doing, 1);
    row->addWidget(m_after);
    row->addWidget(m_send);
    column->addWidget(m_log, 1);
    column->addWidget(m_waiting);
    column->addWidget(m_ask);
    column->addLayout(row);
    connect(m_send, &QPushButton::clicked, this, [this] { busy() ? stop() : send(); });
    connect(m_after, &QPushButton::clicked, this, [this] { later(m_ask->toPlainText()); });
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
    if (event->type() == QEvent::Resize && watched->objectName() == "claudeBubblePicture") {
        // a bubble was pulled to another size: its picture is as big as there is room for
        auto *picture = static_cast<QLabel *>(watched);
        const QImage full = picture->property("full").value<QImage>();
        const QSize room = full.size().scaled(picture->size(), Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
        if (!full.isNull() && picture->pixmap(Qt::ReturnByValue).size() != room)
            picture->setPixmap(QPixmap::fromImage(full.scaled(room, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)));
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
    if (text.isEmpty())
        return;
    if (busy())
        later(text);            // (Enter while it works: for when it is done)
    else
        emit asking(text);
}

void ClaudePanel::ask(const QString &text, const QString &doc, const QString &cwd, const QString &figdir)
{
    if (busy() || text.trimmed().isEmpty())
        return;
    m_asked = text.trimmed();
    if (m_ask->toPlainText().trimmed() == m_asked)
        m_ask->clear();         // (a note that waited is asked while something else may be being typed)
    m_cwd = cwd;
    m_stopped = false;
    m_send->setText(tr("Stop"));
    m_after->show();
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
        m_after->hide();
        m_doing->clear();
        showMade(m_kernel.claudeMade());
        const QString next = m_later;
        m_later.clear();
        m_waiting->hide();
        emit done();
        if (next.isEmpty())
            return;
        if (m_stopped) {        // stopped: it is not asked more, and the note is not lost
            const QString typed = m_ask->toPlainText().trimmed();
            m_ask->setPlainText(typed.isEmpty() ? next : next + "\n\n" + typed);
        } else {
            QTimer::singleShot(0, this, [this, next] { emit asking(next); });
        }
    });
}

void ClaudePanel::stop()
{
    m_stopped = true;
    m_kernel.interrupt();
}

void ClaudePanel::later(const QString &text)
{
    const QString note = text.trimmed();
    if (note.isEmpty() || !busy())
        return;
    m_later += (m_later.isEmpty() ? "" : "\n\n") + note;
    if (m_ask->toPlainText().trimmed() == note)
        m_ask->clear();
    m_waiting->setText(m_waiting->fontMetrics().elidedText(tr("After this: %1").arg(QString(m_later).replace('\n', ' ')), Qt::ElideRight,
                                                           qMax(200, width() - 24)));
    m_waiting->setToolTip(m_later);
    m_waiting->show();
}

// ---- what Claude made --------------------------------------------------------------

static QString sizeSaid(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

QStringList ClaudePanel::made() const
{
    QStringList files;
    for (const QFrame *bubble : findChildren<QFrame *>("claudeBubble", Qt::FindDirectChildrenOnly))
        files << bubble->property("file").toString();
    return files;
}

void ClaudePanel::showMade(const QString &folder)
{
    if (folder.isEmpty())
        return;
    const QStringList have = made();
    const QFileInfoList files = QDir(folder).entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Time | QDir::Reversed);
    for (const QFileInfo &file : files) {
        const QString path = file.absoluteFilePath();
        if (have.contains(path))
            continue;
        // a window of its own, of any size: it goes by Save or Remove, so it has no button that closes it
        auto *bubble = new QFrame(this, Qt::Tool | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
        bubble->setObjectName("claudeBubble");
        bubble->setProperty("file", path);
        bubble->setWindowTitle(file.fileName());
        auto *column = new QVBoxLayout(bubble);
        column->setContentsMargins(10, 10, 10, 8);
        column->setSpacing(8);
        // a picture as itself, as big as the bubble has room for
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const QSize full = reader.size();
        QSize first;
        if (reader.canRead() && full.isValid()) {
            if (full.width() > 2400 || full.height() > 2400)        // (what is kept to draw it from)
                reader.setScaledSize(full.scaled(QSize(2400, 2400), Qt::KeepAspectRatio));
            const QImage image = reader.read();
            if (!image.isNull()) {
                first = image.size().width() > 560 || image.size().height() > 420
                            ? image.size().scaled(QSize(560, 420), Qt::KeepAspectRatio) : image.size();
                auto *picture = new QLabel(bubble);
                picture->setObjectName("claudeBubblePicture");
                picture->setProperty("full", image);
                picture->setAlignment(Qt::AlignCenter);
                picture->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
                picture->setMinimumSize(60, 40);
                picture->setPixmap(QPixmap::fromImage(image.scaled(first, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)));
                picture->installEventFilter(this);
                column->addWidget(picture, 1);
            }
        }
        auto *across = new QHBoxLayout;
        across->setSpacing(10);
        auto *name = new QLabel(bubble);
        name->setObjectName("claudeBubbleName");
        name->setTextFormat(Qt::PlainText);
        name->setWordWrap(true);
        name->setText(file.fileName() + "\n" + (full.isValid() ? tr("%1 \u00d7 %2, %3").arg(full.width()).arg(full.height()).arg(sizeSaid(file.size()))
                                                               : sizeSaid(file.size())));
        across->addWidget(name, 1);
        auto *save = new QPushButton(tr("Save\u2026"), bubble);
        save->setObjectName("claudeBubbleSave");
        auto *gone = new QPushButton(tr("Remove"), bubble);
        gone->setObjectName("claudeBubbleRemove");
        across->addWidget(save);
        across->addWidget(gone);
        column->addLayout(across);
        connect(save, &QPushButton::clicked, this, [this, path] { keep(path); });
        connect(gone, &QPushButton::clicked, this, [this, path] { remove(path); });
        // (the name wraps to the room left beside the buttons, so it is measured at that width)
        const int wide = first.isValid() ? qMax(first.width(), 320) + 20 : 360;
        const int nameRoom = qMax(60, wide - 20 - save->sizeHint().width() - gone->sizeHint().width() - 2 * across->spacing());
        const int row = qMax(name->heightForWidth(nameRoom), save->sizeHint().height());
        if (first.isValid())
            bubble->resize(wide, first.height() + row + 26);
        else
            bubble->resize(360, row + 18);
        bubble->show();
    }
}

bool ClaudePanel::keep(const QString &file, const QString &to)
{
    if (!made().contains(file))
        return false;
    QString where = to;
    if (where.isEmpty()) {
        const QString dir = m_cwd.isEmpty() ? QDir::homePath() : m_cwd;
        where = QFileDialog::getSaveFileName(this, tr("Save What Claude Made"), dir + "/" + QFileInfo(file).fileName());
    }
    if (where.isEmpty())
        return false;           // (changed their mind: the bubble stays)
    if (QFileInfo(where).absoluteFilePath() != QFileInfo(file).absoluteFilePath()) {
        QFile::remove(where);   // (the dialog asked before writing over one that is there)
        if (!QFile::copy(file, where)) {
            note(tr("%1 could not be saved to %2.").arg(QFileInfo(file).fileName(), QDir::toNativeSeparators(where)));
            return false;
        }
    }
    const bool was = busy();
    remove(file);
    if (!was)
        note(tr("Saved %1").arg(QDir::toNativeSeparators(where)));
    return true;
}

void ClaudePanel::remove(const QString &file)
{
    for (QFrame *bubble : findChildren<QFrame *>("claudeBubble", Qt::FindDirectChildrenOnly)) {
        if (bubble->property("file").toString() != file)
            continue;
        QFile::remove(file);
        bubble->setObjectName(QString());       // (it is gone now, not when the events come round)
        bubble->hide();
        bubble->deleteLater();
    }
}

void ClaudePanel::forget()
{
    if (busy())
        stop();
    m_session.clear();
    m_before.clear();
    m_asked.clear();
    m_later.clear();
    m_waiting->hide();
    m_log->clear();
    m_doing->clear();
    for (const QString &file : made())
        remove(file);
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
