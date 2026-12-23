#include "claudepanel.h"

#include "model.h"

#include <QComboBox>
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
#include <QTabWidget>
#include <QVBoxLayout>

namespace jot {

ClaudePanel::ClaudePanel(QWidget *parent) : QWidget(parent)
{
    auto *whole = new QVBoxLayout(this);
    whole->setContentsMargins(0, 0, 0, 0);
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName("claudeTabs");
    m_tabs->setDocumentMode(true);
    whole->addWidget(m_tabs);
    auto *main = new QWidget(m_tabs);
    auto *column = new QVBoxLayout(main);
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

    // On the side: the same again, for the other Claude.
    auto *side = new QWidget(m_tabs);
    auto *sideColumn = new QVBoxLayout(side);
    sideColumn->setContentsMargins(6, 6, 6, 6);
    sideColumn->setSpacing(4);
    m_sideLog = new QPlainTextEdit(side);
    m_sideLog->setObjectName("sideLog");
    m_sideLog->setReadOnly(true);
    m_sideLog->setFrameShape(QFrame::NoFrame);
    m_sideLog->setPlaceholderText(tr("Ask something else here while Claude works. This one reads the files and the document and changes "
                                     "nothing; it knows what Claude has said in the other tab."));
    m_sideAsk = new QPlainTextEdit(side);
    m_sideAsk->setObjectName("sideAsk");
    m_sideAsk->setPlaceholderText(tr("Enter sends, Shift+Enter is a new line"));
    m_sideAsk->setFixedHeight(fontMetrics().lineSpacing() * 4 + 12);
    m_sideAsk->setTabChangesFocus(true);
    m_sideAsk->installEventFilter(this);
    m_sideDoing = new QLabel(side);
    m_sideDoing->setObjectName("sideDoing");
    m_sideDoing->setEnabled(false);
    m_sideDoing->setTextFormat(Qt::PlainText);
    m_sideWho = new QComboBox(side);
    m_sideWho->setObjectName("sideModel");
    m_sideWho->addItem(tr("Sonnet"), "sonnet");
    m_sideWho->addItem(tr("Haiku"), "haiku");
    m_sideWho->setToolTip(tr("The model that answers on the side: Haiku is the small quick one"));
    m_sideNew = new QPushButton(tr("Start Afresh"), side);
    m_sideNew->setObjectName("sideNew");
    m_sideNew->setToolTip(tr("Forget this conversation on the side: what is asked next begins another"));
    m_sideSend = new QPushButton(tr("Send"), side);
    m_sideSend->setObjectName("sideSend");
    auto *sideRow = new QHBoxLayout;
    sideRow->addWidget(m_sideDoing, 1);
    sideRow->addWidget(m_sideWho);
    sideRow->addWidget(m_sideNew);
    sideRow->addWidget(m_sideSend);
    sideColumn->addWidget(m_sideLog, 1);
    sideColumn->addWidget(m_sideAsk);
    sideColumn->addLayout(sideRow);
    m_tabs->addTab(main, QString());
    m_tabs->addTab(side, QString());
    nameTabs();
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int now) {
        m_unseen[now == 1] = false;
        nameTabs();
        typeIn();
    });
    connect(m_sideSend, &QPushButton::clicked, this, [this] { sideBusy() ? stopSide() : sendSide(); });
    connect(m_sideNew, &QPushButton::clicked, this, &ClaudePanel::forgetSide);
    connect(m_sideWho, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        setSideModel(m_sideWho->itemData(index).toString());
        emit sideModelChanged(m_sideModel);
    });
    connect(&m_side, &SideClaude::changed, this, [this] { showSideTurn(true); });
    connect(&m_side, &SideClaude::done, this, [this] {
        showSideTurn(false);
        m_sideBefore = sideSaid();
        m_sideAsked.clear();
        m_sideSend->setText(tr("Send"));
        m_unseen[1] = !onSide();
        nameTabs();
    });
}

// ---- on the side -------------------------------------------------------------------

// Which is which, and what each is at: one that is working says so, and one that has answered where it was
// not being looked at keeps a mark until it is.
void ClaudePanel::nameTabs()
{
    const QString names[2] = {tr("Claude"), tr("On the Side")};
    const bool working[2] = {!m_asked.isEmpty(), sideBusy()};      // (what each is answering, if it is)
    for (int i = 0; i < 2; ++i)
        m_tabs->setTabText(i, names[i] + (working[i] ? QString::fromUtf8(" \xE2\x80\xA6") : m_unseen[i] ? QString::fromUtf8(" \xE2\x80\xA2") : QString()));
}

bool ClaudePanel::onSide() const
{
    return m_tabs->currentIndex() == 1;
}

void ClaudePanel::showSide(bool side)
{
    m_tabs->setCurrentIndex(side ? 1 : 0);
}

void ClaudePanel::setSideModel(const QString &model)
{
    m_sideModel = model == "haiku" ? QStringLiteral("haiku") : QStringLiteral("sonnet");
    m_sideWho->setCurrentIndex(qMax(0, m_sideWho->findData(m_sideModel)));
}

void ClaudePanel::sendSide()
{
    const QString text = m_sideAsk->toPlainText().trimmed();
    if (!text.isEmpty() && !sideBusy())         // (while it answers, what is typed stays typed)
        emit askingSide(text);
}

// The main conversation as the side is told it: the turns that are over, and the one being answered now, as
// far as it has come.
QVector<SideClaude::Turn> ClaudePanel::turns() const
{
    QVector<SideClaude::Turn> all = m_turns;
    if (!m_asked.isEmpty()) {
        SideClaude::Turn now;
        now.asked = m_asked;
        now.working = true;
        for (const Kernel::Item &item : m_kernel.output()) {
            if (item.type == Kernel::Item::Text)
                now.said += item.text;
            else if (item.type == Kernel::Item::Step)
                now.did += item.text;
        }
        all.append(now);
    }
    return all;
}

void ClaudePanel::askSide(const QString &text, const QString &doc, const QString &cwd)
{
    if (sideBusy() || text.trimmed().isEmpty())
        return;
    m_sideAsked = text.trimmed();
    if (m_sideAsk->toPlainText().trimmed() == m_sideAsked)
        m_sideAsk->clear();
    m_sideSend->setText(tr("Stop"));
    m_side.ask(m_sideAsked, SideClaude::context(turns()), m_sideModel, doc, cwd);
    if (sideBusy()) {           // (not: there is no Claude Code, which has been said)
        showSideTurn(true);
        nameTabs();
    }
}

void ClaudePanel::forgetSide()
{
    m_side.forget();
    m_sideBefore.clear();
    m_sideAsked.clear();
    m_sideLog->clear();
    m_sideDoing->clear();
    m_sideSend->setText(tr("Send"));
    m_unseen[1] = false;
    nameTabs();
}

QString ClaudePanel::sideSaid() const
{
    return m_sideLog->toPlainText();
}

// Its turn that is being answered, under those that are over (as show() does for Claude's).
void ClaudePanel::showSideTurn(bool live)
{
    static const QRegularExpression gaps(QStringLiteral("\n{3,}"));
    const QString answer = m_side.said().trimmed().replace(gaps, QStringLiteral("\n\n"));
    QString text = m_sideBefore;
    if (!text.isEmpty())
        text += "\n\n" + QString(24, QChar(0x2500)) + "\n\n";
    text += "> " + QString(m_sideAsked).replace("\n", "\n  ");
    if (!answer.isEmpty())
        text += "\n\n" + answer;
    if (!live && !m_side.wrong().trimmed().isEmpty())
        text += "\n\n" + m_side.wrong().trimmed();
    m_sideLog->setPlainText(text);
    m_sideLog->verticalScrollBar()->setValue(m_sideLog->verticalScrollBar()->maximum());
    const QString step = m_side.doing();
    m_sideDoing->setText(live ? (step.isEmpty() ? tr("Working…") : m_sideDoing->fontMetrics().elidedText(step, Qt::ElideRight, 200)) : QString());
}

bool ClaudePanel::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched == m_ask || watched == m_sideAsk) && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !(key->modifiers() & Qt::ShiftModifier)) {
            watched == m_ask ? send() : sendSide();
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
    (onSide() ? m_sideAsk : m_ask)->setFocus();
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
        // what was asked and answered, kept for the side to be told: the last few turns of it
        SideClaude::Turn turn;
        turn.asked = m_asked;
        for (const Kernel::Item &item : items) {
            if (item.type == Kernel::Item::Text)
                turn.said += item.text;
            else if (item.type == Kernel::Item::Step)
                turn.did += item.text;
            else if (item.type == Kernel::Item::Error)
                turn.said += "\n(went wrong: " + item.text.trimmed() + ")";
        }
        m_turns.append(turn);
        while (m_turns.size() > 12)     // (it is handed fewer than that: see SideClaude::context)
            m_turns.removeFirst();
        m_unseen[0] = onSide();
        m_asked.clear();
        nameTabs();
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
    nameTabs();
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
    m_turns.clear();
    m_unseen[0] = false;
    forgetSide();               // (it was about that document too)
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
