#include "editor.h"

#include "exporter.h"
#include "markdown.h"
#include "mathtex.h"
#include "photo.h"
#include "render.h"
#include "storyboard.h"
#include "words.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QAbstractItemView>
#include <QClipboard>
#include <QCompleter>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <QFileInfo>
#include <QHelpEvent>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QStringListModel>
#include <QStyle>
#include <QTextDocumentFragment>
#include <QTextList>
#include <QToolTip>
#include <QUrl>
#include <QtMath>
#include <memory>

namespace jot {

using RE = QRegularExpression;

namespace {

const char *kMime = "application/x-jotter-markdown";

// Joining two blocks gives the result the first one's format. That is fine
// between kinds of prose, or within one run; anything else would silently turn
// prose into code (or the reverse).
bool isDocument(const QString &path)    // something Jotter can read as a document
{
    static const QStringList suffixes = {"md", "markdown", "mdown", "mkd", "txt", "text"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

bool mergeable(const QTextBlock &a, const QTextBlock &b)
{
    if (sameRun(a, b))
        return true;
    auto prose = [](Kind k) { return k == Para || k == Heading || k == Quote || scriptKind(k); };
    return prose(kindOf(a)) && prose(kindOf(b));
}

}  // namespace

Editor::Editor(QWidget *parent) : QTextEdit(parent), theme(Theme::systemIsDark()), m_images(&m_store)
{
    setFrameShape(QFrame::NoFrame);
    setAcceptRichText(true);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);

    QTextDocument *doc = document();
    doc->setDocumentMargin(PageMargin);
    auto *layout = doc->documentLayout();
    layout->registerHandler(ObjFigure, new FigureHandler(this));
    layout->registerHandler(ObjMath, new MathHandler(this));
    layout->registerHandler(ObjValue, new ValueHandler(this));
    layout->registerHandler(ObjFold, new FoldHandler(this));
    m_renderer = new Renderer(doc, theme);
    m_kernel = new Kernel(this);

    // The page's door: a program that a cell runs gives it a cell (one line of
    // JSON, its fence line and its text) and is told what became of it.
    m_door = new QLocalServer(this);
    m_door->setSocketOptions(QLocalServer::UserAccessOption);
    static int doors = 0;
    const QString door = QStringLiteral("jotter-page-%1-%2").arg(QCoreApplication::applicationPid()).arg(++doors);
    if (!m_door->listen(door)) {
        QLocalServer::removeServer(door);       // left behind by a Jotter that went down
        m_door->listen(door);
    }
    if (m_door->isListening())
        m_kernel->page = m_door->fullServerName();
    connect(m_door, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *asker = m_door->nextPendingConnection()) {
            connect(asker, &QLocalSocket::disconnected, asker, &QObject::deleteLater);
            auto given = std::make_shared<QByteArray>();
            connect(asker, &QLocalSocket::readyRead, this, [this, asker, given] {
                given->append(asker->readAll());
                const int end = given->indexOf('\n');
                if (end < 0)
                    return;         // not all of it yet
                const QJsonObject cell = QJsonDocument::fromJson(given->left(end)).object();
                given->clear();
                bool in = false;
                const QString said = cell.contains("was")
                    ? editCell(cell.value("lang").toString(), cell.value("was").toString(), cell.value("nth").toInt(),
                               cell.value("code").toString(), &in)
                    : putCell(cell.value("info").toString(), cell.value("code").toString(), &in);
                asker->write((in ? "+" : "-") + said.toUtf8());
                asker->flush();
                asker->disconnectFromServer();
            });
            if (asker->bytesAvailable())
                emit asker->readyRead();
        }
    });

    connect(doc, &QTextDocument::contentsChange, this, &Editor::onContentsChange);
    connect(doc, &QTextDocument::contentsChanged, this, &Editor::onContentsChanged);
    connect(m_kernel, &Kernel::stateChanged, this, [this] {
        viewport()->update();
        emit cellsChanged();
    });
    // A running cell's output shows as it comes, and can be typed into (terminalKey).
    m_live = new QTimer(this);
    m_live->setSingleShot(true);
    m_live->setInterval(40);
    connect(m_live, &QTimer::timeout, this, &Editor::showLive);
    connect(m_kernel, &Kernel::printed, this, [this] {
        if (!m_live->isActive())
            m_live->start();
    });
    // While a cell runs, its reel turns: only where it is drawn is painted again.
    m_reel = new QTimer(this);
    m_reel->setInterval(50);
    connect(m_reel, &QTimer::timeout, this, &Editor::turnReel);
    connect(this, &Editor::cellsChanged, this, [this] {
        if (!m_isRunning)
            m_reel->stop();
        else if (!m_reel->isActive()) {
            m_reelClock.start();
            m_reel->start();
        }
    });
    connect(m_kernel, &Kernel::waiting, this, [this] {
        showLive();
        const QTextBlock head = m_isRunning ? headOf(m_running) : QTextBlock();
        if (!head.isValid() || !m_kernel->canType())
            return;
        // Waiting on an answer: where it is typed, if the cursor is still in the cell that was run.
        const QTextCursor c = textCursor();
        if (!m_touched && !c.hasSelection() && cellHead(c.block()) == head)
            toOutputEnd(head);
        emit status(inRunningOutput(textCursor())
                        ? tr("The cell is waiting for input: type here and press Enter (Ctrl+D: no more input, Ctrl+.: stop).")
                        : tr("A cell is waiting for input: click its output to type the answer."));
    });
    connect(MathRenderer::instance(), &MathRenderer::changed, this, [this] {
        m_mathImages.clear();       // a formula finished typesetting: its size is now known
        document()->markContentsDirty(0, document()->characterCount());
        viewport()->update();
    });
    // Text typed right after a picture or formula must not inherit its format.
    connect(this, &QTextEdit::cursorPositionChanged, this, [this] {
        const QTextCursor c = textCursor();
        if (!c.hasSelection() && c.position() > 0
            && document()->characterAt(c.position() - 1) == QChar::ObjectReplacementCharacter
            && currentCharFormat().objectType() != QTextFormat::NoObject)
            setCurrentCharFormat(QTextCharFormat());
    });
    applyTheme();
    loadMarkdown(QString());        // an empty document, spaced like any other
}

Editor::~Editor()
{
    m_kernel->shutdown();
}

// ---- looks ------------------------------------------------------------------

void Editor::applyTheme()
{
    const Face &face = faceNamed(textFace(document()));
    theme.setFace(face);
    m_face = face.name;
    m_script = jot::isScript(document());
    // A script's paper is as wide as sixty of its letters and the margins (measured unzoomed, as its spacing is).
    QFont letters = theme.bodyFont();
    letters.setPointSizeF(theme.bodyPt() / theme.zoom);
    m_pageWidth = m_script ? qCeil(ScriptColumns * QFontMetricsF(letters).horizontalAdvance('M')) + 2 + 2 * PageMargin : PageWidth;
    QPalette pal = palette();
    pal.setColor(QPalette::Window, theme.canvas);
    pal.setColor(QPalette::Base, theme.paper);
    pal.setColor(QPalette::Text, theme.text);
    setPalette(pal);
    setAutoFillBackground(true);
    setFont(theme.bodyFont());
    document()->setDefaultFont(theme.bodyFont());
    document()->setIndentWidth(theme.layoutEm() * 1.7);
    setTabStopDistance(QFontMetricsF(theme.monoFont()).horizontalAdvance(' ') * 4);
    setCursorWidth(qMax(1, qRound(theme.em() / 10)));
    m_renderer->setTheme(theme);
    m_mathImages.clear();
    layoutPage();
    viewport()->update();
    emit themeChanged();
}

// The document says which face it is set in and whether it is a script; the
// theme has to agree. True if it did not (a document was loaded, or a change of
// either was undone).
bool Editor::followFace()
{
    const Face &face = faceNamed(textFace(document()));
    const bool script = jot::isScript(document());
    if (face.name == m_face && script == m_script)
        return false;
    theme.setFace(face);
    m_face = face.name;
    m_script = script;
    return true;
}

void Editor::setFace(const QString &name)
{
    QTextDocument *doc = document();
    const Face &face = faceNamed(name);
    const QString record = face.builtIn() ? face.name : QString();
    if (faceOf(doc) == record)
        return;
    // One step for Undo: the face, and the line heights that go with it.
    m_normalizing = true;
    QTextCursor cur(doc);
    cur.beginEditBlock();
    jot::setFace(doc, record);
    followFace();
    normalize(doc, doc->firstBlock(), doc->lastBlock(), theme.layoutEm(), theme.leading);
    cur.endEditBlock();
    m_normalizing = false;
    m_dirtyFrom = m_dirtyTo = -1;
    applyTheme();
    ensureCursorVisible();
    emit faceChanged();
}

// Making the document a script, or an ordinary one again. One step for Undo:
// what it is, what its paragraphs are, and the spacing that follows.
void Editor::setScript(bool on)
{
    QTextDocument *doc = document();
    if (jot::isScript(doc) == on)
        return;
    m_normalizing = true;
    QTextCursor cur(doc);
    cur.beginEditBlock();
    jot::setScript(doc, on);
    for (QTextBlock b = doc->firstBlock(); b.isValid(); b = b.next()) {
        const Kind k = kindOf(b);
        Kind to = k;
        if (!on && scriptKind(k)) {
            to = Para;
        } else if (on && k == Quote) {
            to = Transition;        // which is what the file would say it is
        } else if (on && k == Para && !b.textList() && !tableOf(b) && !QStringLiteral(".!@").contains(b.text().left(1))) {
            const QVector<ScriptPart> parts = scriptParts(MarkdownWriter(doc).runsOf(b));
            if (parts.size() == 1 && parts[0].kind != Character)
                to = parts[0].kind;     // INT. KITCHEN - NIGHT was a scene heading all along
        }
        if (to != k) {
            cur.setPosition(b.position());
            cur.setBlockFormat(blockFmt(to));
        }
    }
    followFace();
    normalize(doc, doc->firstBlock(), doc->lastBlock(), theme.layoutEm(), theme.leading);
    cur.endEditBlock();
    m_normalizing = false;
    m_dirtyFrom = m_dirtyTo = -1;
    applyTheme();
    ensureCursorVisible();
    emit faceChanged();
}

// The viewport is the sheet of paper; the margins around it show the canvas.
void Editor::layoutPage()
{
    const int bar = style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this);
    const int side = qMax(0, (width() - bar - m_pageWidth) / 2);
    setViewportMargins(side, side ? 14 : 0, side, 0);
}

bool Editor::event(QEvent *e)
{
    if (e->type() == QEvent::Resize) {
        layoutPage();
    } else if (e->type() == QEvent::ShortcutOverride) {
        // Qt's text widget claims Ctrl+K ("delete to end of line"); here it is Insert > Link.
        auto *key = static_cast<QKeyEvent *>(e);
        if (key->modifiers() == Qt::ControlModifier && key->key() == Qt::Key_K) {
            e->ignore();
            return false;
        }
    }
    return QTextEdit::event(e);
}

bool Editor::viewportEvent(QEvent *e)
{
    if (e->type() == QEvent::ToolTip) {     // hovering a link shows where it goes
        auto *help = static_cast<QHelpEvent *>(e);
        int pos = 0, type = 0;
        QRectF rect;
        if (objectAt(docPoint(help->pos()), &pos, &rect, &type) && type == ObjValue) {
            const QTextCharFormat f = formatAt(pos);
            QString tip = "= " + f.stringProperty(PExpr);
            if (!f.stringProperty(PFail).isEmpty())
                tip += tr("\nCould not be worked out: %1\n(the value shown is from before)").arg(f.stringProperty(PFail));
            else if (f.stringProperty(PValue).isEmpty())
                tip += tr("\nNot worked out yet: run the cells it needs");
            QToolTip::showText(help->globalPos(), tip + tr("\nDouble-click to change it"), viewport());
            return true;
        }
        const QString href = anchorAt(help->pos());
        if (href.isEmpty())
            QToolTip::hideText();
        else
            QToolTip::showText(help->globalPos(), href + tr("\nCtrl+click to open"), viewport());
        return true;
    }
    return QTextEdit::viewportEvent(e);
}

void Editor::wheelEvent(QWheelEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        if (e->angleDelta().y())
            emit zoomRequested(e->angleDelta().y() > 0 ? 1 : -1);
        return;
    }
    QTextEdit::wheelEvent(e);
}

qreal Editor::availWidth(int pos) const
{
    const QTextDocument *doc = document();
    qreal w = (doc->textWidth() > 0 ? doc->textWidth() : PageWidth) - 2 * doc->documentMargin();
    const QTextBlock b = doc->findBlock(pos);
    const QTextBlockFormat f = b.blockFormat();
    if (QTextTable *t = tableOf(b))
        w = w / qMax(1, t->columns()) - 2 * t->format().cellPadding() - 6;
    const int indent = b.textList() ? b.textList()->format().indent() : f.indent();
    return qMax(40.0, w - f.leftMargin() - f.rightMargin() - indent * doc->indentWidth());
}

qreal Editor::reelAngle() const
{
    return m_reelClock.isValid() ? (m_reelClock.elapsed() % 1600) * 360.0 / 1600 : 0;
}

void Editor::turnReel()
{
    const QTextBlock head = m_isRunning ? headOf(m_running) : QTextBlock();
    if (!head.isValid()) {
        m_reel->stop();
        return;
    }
    const QPointF scrolled(horizontalScrollBar()->value(), verticalScrollBar()->value());
    if (kindOf(head) == Code) {
        QRectF play, label, close;
        tagRects(head, &play, &label, &close);
        viewport()->update(play.translated(-scrolled).toAlignedRect());
    }
    for (auto it = m_objects.constBegin(); it != m_objects.constEnd(); ++it)        // the cell hidden: its pill
        if (it.value().second == ObjFold && cellState(document()->findBlock(it.key())) == "running")
            viewport()->update(FoldHandler::playRect(it.value().first).translated(-scrolled).toAlignedRect());
}

void Editor::noteObject(int pos, const QRectF &rect, int type)
{
    if (m_objects.size() > 600)
        m_objects.clear();          // stale entries from edits; the next paint refills it
    m_objects.insert(pos, qMakePair(rect, type));
}

QImage Editor::mathImage(const QString &tex, bool display, const QColor &color, int width, int height)
{
    const QString key = QString("%1|%2|%3x%4|%5").arg(display).arg(color.rgba()).arg(width).arg(height).arg(tex);
    auto it = m_mathImages.constFind(key);
    if (it != m_mathImages.constEnd())
        return *it;
    if (m_mathImages.size() > 300)
        m_mathImages.clear();
    const QImage img = MathRenderer::tinted(MathRenderer::instance()->get(tex, display), color, width, height);
    m_mathImages.insert(key, img);
    return img;
}

QString Editor::cellState(const QTextBlock &block) const
{
    const QTextBlock head = cellHead(block);
    if (!head.isValid())
        return QString();
    auto same = [&](const RunRef &ref) {
        const QTextBlock other = headOf(ref);
        return other.isValid() && other.blockNumber() == head.blockNumber();
    };
    if (m_isRunning && same(m_running))
        return QStringLiteral("running");
    for (const RunRef &ref : m_queue)
        if (same(ref))
            return QStringLiteral("queued");
    return QString();
}

Editor::RunRef Editor::runRef(const QTextBlock &head) const
{
    RunRef ref;
    ref.start = QTextCursor(document());
    ref.start.setPosition(head.position());
    ref.start.setKeepPositionOnInsert(true);    // what is typed at the start of the line goes into the cell
    ref.end = QTextCursor(document());
    ref.end.setPosition(head.position() + head.length() - 1);
    ref.empty = head.length() <= 1;
    return ref;
}

QTextBlock Editor::headOf(const RunRef &ref) const
{
    if (ref.start.isNull() || ref.end.isNull() || !ref.start.atBlockStart())
        return QTextBlock();
    const QTextBlock head = cellHead(ref.start.block());
    if (!head.isValid() || head != ref.start.block() || cellHead(ref.end.block()) != head)
        return QTextBlock();
    if (!ref.empty && ref.end.position() <= ref.start.position())
        return QTextBlock();        // its first line went, with whatever was after it: another cell has taken its place
    return head;
}

QTextCharFormat Editor::formatAt(int pos) const
{
    QTextCursor c(document());
    c.setPosition(qMin(pos + 1, document()->characterCount() - 1));
    return c.charFormat();
}

// ---- the document -----------------------------------------------------------

void Editor::loadMarkdown(const QString &text, const QString &path, bool importImages)
{
    m_queue.clear();
    if (m_isRunning) {      // a cell of the document that is going away: what it prints has nowhere to go
        m_running = RunRef();
        m_stopped = true;
        m_kernel->interrupt();
    }
    QTextDocument *doc = document();
    m_store.docPath = path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath();
    m_normalizing = true;
    doc->setUndoRedoEnabled(false);
    frontMatter = jot::loadMarkdown(doc, text, &m_store, importImages);
    const bool refaced = followFace();
    normalize(doc, doc->firstBlock(), doc->lastBlock(), theme.layoutEm(), theme.leading);
    doc->setUndoRedoEnabled(true);
    doc->setModified(false);
    m_normalizing = false;
    m_dirtyFrom = m_dirtyTo = -1;
    m_objects.clear();
    m_boardJoins.clear();
    m_runEdits.clear();
    m_boards.clear();       // (they pointed into the document that was here before)
    syncBoards();
    emit boardsChanged();
    if (refaced) {
        applyTheme();
        emit faceChanged();
    }
    QSet<QString> refs;
    toMarkdown(false, &refs);
    m_store.savedRefs = refs;
    setTextCursor(QTextCursor(doc));
    verticalScrollBar()->setValue(0);
}

QString Editor::toMarkdown(bool absolute, QSet<QString> *assets) const
{
    MarkdownWriter writer(document(), &m_store, absolute, frontMatter);
    const QString text = writer.text();
    if (assets) {
        *assets = writer.assets;
        // (a drawn-on picture's layer and the photo under it are the document's too: saved, moved and kept with it)
        for (const QString &name : qAsConst(writer.assets))
            for (const QString &with : photoCompanions(m_store, name))
                assets->insert(with);
    }
    return text;
}

bool Editor::save(const QString &path, QString *error)
{
    QSet<QString> assets;
    toMarkdown(false, &assets);
    m_store.saveTo(path, assets);       // pictures first: the text refers to where they end up
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(toMarkdown().toUtf8()) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    document()->setModified(false);
    return true;
}

// The page set to what this same document was at another of its saves. It is
// still the document of the file on disk, which has not changed: what that
// file refers to stays as it was, and so does the place on the page.
void Editor::showVersion(const QString &text, bool modified)
{
    const QSet<QString> onDisk = m_store.savedRefs;
    const int scroll = verticalScrollBar()->value(), position = textCursor().position();
    loadMarkdown(text, m_store.docPath);
    m_store.savedRefs = onDisk;
    document()->setModified(modified);
    QTextCursor c(document());
    c.setPosition(qMin(position, document()->characterCount() - 1));
    setTextCursor(c);
    document()->documentLayout()->documentSize();       // (laid out to the end, so that the bar can go where it was)
    verticalScrollBar()->setValue(scroll);
}

// The selection as Markdown, with pictures as absolute paths so it can be
// pasted into another document.
QString Editor::selectionMarkdown(const QTextCursor &cursor, bool wholeBlocks) const
{
    QTextDocument tmp;
    jot::setScript(&tmp, m_script);     // so that it is written as a script's text, and says that it is
    QTextCursor tc(&tmp);
    tc.insertFragment(cursor.selection());
    const QTextBlock first = document()->findBlock(cursor.selectionStart());
    const QTextBlock last = document()->findBlock(cursor.selectionEnd());
    if ((wholeBlocks || first.blockNumber() != last.blockNumber()) && !tableOf(first)) {
        // A fragment forgets what its first block was; a selection that spans
        // blocks should keep it (the first line of a code block is still code).
        QTextBlockFormat fmt = first.blockFormat();
        fmt.setObjectIndex(-1);
        QTextCursor fc(tmp.firstBlock());
        fc.setBlockFormat(fmt);
        if (QTextList *list = first.textList()) {
            const QTextBlock second = tmp.firstBlock().next();
            if (second.isValid() && second.textList() && first.next().textList() == list)
                second.textList()->add(tmp.firstBlock());
            else
                fc.createList(list->format());
        }
    }
    return MarkdownWriter(&tmp, &m_store, true).text();
}

// ---- keeping spacing in step with structure -----------------------------------
// Margins are derived from structure (see model.cpp). After every edit the
// blocks around it are checked and corrected, as part of the same undo step.

void Editor::onContentsChange(int pos, int, int added)
{
    if (!m_replaying) {         // a new edit: the steps that could have been redone are gone
        for (auto it = m_boardJoins.begin(); it != m_boardJoins.end();) {
            if (*it >= m_undoDepth)
                it = m_boardJoins.erase(it);
            else
                ++it;
        }
        for (auto it = m_runEdits.begin(); it != m_runEdits.end();) {
            if (it.key() > m_undoDepth)
                it = m_runEdits.erase(it);
            else
                ++it;
        }
    }
    if (m_normalizing)
        return;
    m_dirtyFrom = m_dirtyFrom < 0 ? pos : qMin(m_dirtyFrom, pos);
    m_dirtyTo = qMax(m_dirtyTo, pos + added);
}

void Editor::dirtyBlocks(QTextBlock *first, QTextBlock *last) const
{
    const QTextDocument *doc = document();
    *first = doc->findBlock(qMax(0, m_dirtyFrom));
    *last = doc->findBlock(qMin(m_dirtyTo, doc->characterCount() - 1));
    if (!first->isValid())
        *first = doc->firstBlock();
    if (!last->isValid())
        *last = doc->lastBlock();
    if (first->previous().isValid())
        *first = first->previous();
    if (last->next().isValid())
        *last = last->next();
}

void Editor::onContentsChanged()
{
    m_undoDepth = document()->availableUndoSteps();
    if (m_normalizing || m_replaying || m_dirtyFrom < 0)
        return;
    QTextBlock first, last;
    dirtyBlocks(&first, &last);
    m_dirtyFrom = m_dirtyTo = -1;
    tendBoards(first, last);
    normalizeRange(first, last, true);
}

void Editor::normalizeRange(const QTextBlock &first, const QTextBlock &last, bool join)
{
    QTextDocument *doc = document();
    if (!needsNormalize(doc, first, last, theme.layoutEm(), theme.leading))
        return;
    const QTextCursor user = textCursor();
    const int pos = user.position(), anchor = user.anchor();
    m_normalizing = true;
    QTextCursor cur(doc);
    if (join)
        cur.joinPreviousEditBlock();
    else
        cur.beginEditBlock();
    normalize(doc, first, last, theme.layoutEm(), theme.leading);
    cur.endEditBlock();
    m_normalizing = false;
    QTextCursor now = textCursor();     // appending the trailing paragraph must not drag the cursor along
    if (now.position() != pos || now.anchor() != anchor) {
        const int max = doc->characterCount() - 1;
        now.setPosition(qMin(anchor, max));
        now.setPosition(qMin(pos, max), QTextCursor::KeepAnchor);
        setTextCursor(now);
    }
}

// Qt may keep our spacing fix-up as a separate undo step from the edit that
// caused it. One press of Undo should never stop half-way, so keep stepping
// until the document is consistent again.
void Editor::noteRunEdit(int before)
{
    const int after = document()->availableUndoSteps();
    if (after == before)
        return;         // joined to a step already noted (or nothing to undo)
    m_runEdits.insert(after, m_runEdits.contains(before) ? m_runEdits.take(before) : before);
}

bool Editor::runEditNext(bool undo) const
{
    const int depth = document()->availableUndoSteps();
    if (undo)
        return m_runEdits.contains(depth);
    for (auto it = m_runEdits.begin(); it != m_runEdits.end(); ++it)
        if (it.value() == depth)
            return true;
    return false;
}

void Editor::replay(bool undo, bool held)
{
    QTextDocument *doc = document();
    auto available = [&] { return undo ? doc->isUndoAvailable() : doc->isRedoAvailable(); };
    // A run's own steps, gone through quietly: the document's undo, not the
    // editor's, leaves the cursor (and so the page) where it is.
    auto quietly = [&] {
        bool any = false;
        while (available() && runEditNext(undo)) {
            m_dirtyFrom = m_dirtyTo = -1;
            if (undo)
                doc->undo();
            else
                doc->redo();
            any = true;
        }
        m_dirtyFrom = m_dirtyTo = -1;
        return any;
    };
    m_replaying = true;
    const bool skipped = undo && quietly();     // Undo: what the last run put in goes first
    m_replaying = false;
    if (!available()) {
        // Further back (or on) than this there are only the document's saves. A key
        // that is being held down stops here: going on takes pressing it again.
        if (skipped) {
            syncBoards();
            viewport()->update();
        } else if (!held) {
            emit pastEdits(undo);
        }
        return;
    }
    const QTextCursor before = textCursor();
    bool refaced = false;
    m_replaying = true;
    for (int i = 0; i < 8 && available(); ++i) {
        if (i > 0 && runEditNext(undo))
            break;              // what is next was a run's, not part of this edit
        m_dirtyFrom = m_dirtyTo = -1;
        if (undo)
            QTextEdit::undo();
        else
            QTextEdit::redo();
        refaced = followFace() || refaced;      // a change of face went, or came back: spacing is judged by the one now in force
        if (m_boardJoins.contains(doc->availableUndoSteps()))
            continue;           // between an edit and what it meant for the storyboard's frames
        if (m_dirtyFrom < 0)
            break;
        QTextBlock first, last;
        dirtyBlocks(&first, &last);
        if (!needsNormalize(doc, first, last, theme.layoutEm(), theme.leading))
            break;
    }
    if (!undo)
        quietly();          // Redo: and what running it put in after
    m_dirtyFrom = m_dirtyTo = -1;
    m_replaying = false;
    syncBoards();           // the frames are the ones the document has now
    if (refaced) {
        applyTheme();
        setTextCursor(before);      // (Qt leaves the cursor where the last change was, and this one was everywhere)
        ensureCursorVisible();
        emit faceChanged();
    }
    viewport()->update();
}

// End a compound edit and leave the cursor where the edit put it. Closing the
// edit block is when spacing is corrected, and if that appends the paragraph
// kept after a final cell, a cursor sitting at the end of the document would be
// carried into it - so note the position first.
void Editor::commit(QTextCursor &c)
{
    const int pos = c.position(), anchor = c.anchor();
    c.endEditBlock();
    QTextCursor placed(document());
    placed.setPosition(anchor);
    placed.setPosition(pos, QTextCursor::KeepAnchor);
    setTextCursor(placed);
}

void Editor::undoStep() { replay(true); }
void Editor::redoStep() { replay(false); }

// ---- the storyboard -----------------------------------------------------------
// A frame lives in its line's block format (see model.h), and much of what
// happens to a line gives it a new format: making it a heading or a list item
// drops the frame, Enter hands a copy of it to the new line. So the frames are
// also followed from outside, each as a selection of its line's text, which Qt
// keeps in place through every edit. After an edit the two are compared and
// the document is put right, as part of the same undo step: a frame stays with
// the text of its line, goes when that line is deleted, and is there only once.

void Editor::syncBoards()
{
    QTextDocument *doc = document();
    QVector<Tracked> now;
    for (QTextBlock b = doc->firstBlock(); b.isValid(); b = b.next()) {
        if (!hasBoard(b))
            continue;
        QTextCursor at(doc);
        at.setPosition(b.position());
        at.setPosition(b.position() + b.length() - 1, QTextCursor::KeepAnchor);
        now.append({at, boardOf(b), b.blockNumber(), b.length() > 1});
    }
    bool same = now.size() == m_boards.size();
    for (int i = 0; same && i < now.size(); ++i)
        same = now[i].drawing == m_boards[i].drawing && now[i].at.anchor() == m_boards[i].at.anchor();
    m_boards = now;
    if (!same) {
        viewport()->update();
        emit boardsChanged();
    }
}

void Editor::tendBoards(const QTextBlock &first, const QTextBlock &last)
{
    QTextDocument *doc = document();
    QVector<QTextBlock> framed;         // the blocks that say they have a frame
    const bool none = m_boards.isEmpty();       // so far: the edit can only have brought some (a paste), and only where it was
    for (QTextBlock b = none ? first : doc->firstBlock(); b.isValid() && (!none || b.blockNumber() <= last.blockNumber()); b = b.next())
        if (hasBoard(b))
            framed.append(b);
    if (none && framed.isEmpty())
        return;

    QHash<int, QString> want;           // block number -> the frame that belongs there
    QSet<int> left;                     // blocks whose frame went with its line: what they still say is a leftover
    auto claim = [&](const QTextBlock &b, const QString &drawing) {
        const QTextBlock host = boardHost(b);
        if (host.isValid() && !want.contains(host.blockNumber()))
            want.insert(host.blockNumber(), drawing);
    };
    // A frame whose line still has (some of) its text is wherever that text is now.
    for (const Tracked &t : qAsConst(m_boards))
        if (t.hadText && t.at.anchor() != t.at.position())
            claim(doc->findBlock(t.at.anchor()), t.drawing);
    // One whose line has none (it had none, or it was all taken out) stays if
    // the line is still that line: its format is as it was and it is empty or was
    // typed into, or it is the same line of the document, emptied and restyled
    // ("# " and a space on a line with a frame). Otherwise the line was deleted.
    for (const Tracked &t : qAsConst(m_boards)) {
        if (t.hadText && t.at.anchor() != t.at.position())
            continue;
        const int p = t.at.anchor();
        const QTextBlock b = doc->findBlock(p);
        const bool empty = b.length() <= 1;
        const bool intact = hasBoard(b) && boardOf(b) == t.drawing;
        if ((intact && (empty || p != b.position())) || (empty && b.blockNumber() == t.number))
            claim(b, t.drawing);
        else if (intact)
            left.insert(b.blockNumber());
    }
    // Frames nobody knew: pasted ones are new, and stay. A copy next to its
    // original is what Enter left on the new line; one inside a cell belongs on
    // the cell's first line.
    QVector<QTextBlock> clear;
    for (const QTextBlock &b : qAsConst(framed)) {
        const int n = b.blockNumber();
        if (want.contains(n))
            continue;
        const QString drawing = boardOf(b);
        const QTextBlock host = boardHost(b);
        const bool copy = (want.contains(n - 1) && want.value(n - 1) == drawing) || (want.contains(n + 1) && want.value(n + 1) == drawing);
        if (host != b || left.contains(n) || copy) {
            clear.append(b);
            if (host != b && !left.contains(n))
                claim(b, drawing);
        }
    }

    bool edit = !clear.isEmpty();
    for (auto it = want.constBegin(); !edit && it != want.constEnd(); ++it) {
        const QTextBlock b = doc->findBlockByNumber(it.key());
        edit = !hasBoard(b) || boardOf(b) != it.value();
    }
    if (edit) {
        // Part of the edit that made it necessary. Qt may keep it as an undo step
        // of its own all the same (see replay), so note where it starts.
        const int before = doc->availableUndoSteps();
        m_normalizing = true;
        QTextCursor cur(doc);
        cur.joinPreviousEditBlock();
        for (const QTextBlock &b : qAsConst(clear))
            if (!want.contains(b.blockNumber()))
                clearBoard(b);
        for (auto it = want.constBegin(); it != want.constEnd(); ++it) {
            const QTextBlock b = doc->findBlockByNumber(it.key());
            if (!hasBoard(b) || boardOf(b) != it.value())
                setBoard(b, it.value());
        }
        cur.endEditBlock();
        m_normalizing = false;
        if (doc->availableUndoSteps() > before)
            m_boardJoins.insert(before);
    }
    syncBoards();
}

void Editor::changeBoard(const QTextBlock &block, const QString &drawing, bool keep)
{
    if (!block.isValid())
        return;
    m_normalizing = true;       // (nothing about the line's spacing changes)
    if (keep)
        setBoard(block, drawing);
    else
        clearBoard(block);
    m_normalizing = false;
    syncBoards();
}

QVector<Editor::Board> Editor::boards() const
{
    QVector<Board> out;
    for (const Tracked &t : m_boards)
        out.append({document()->findBlock(t.at.anchor()), t.drawing});
    return out;
}

int Editor::boardAtCursor() const
{
    const QTextBlock host = boardHost(textCursor().block());
    if (!hasBoard(host))
        return -1;
    for (int i = 0; i < m_boards.size(); ++i)
        if (document()->findBlock(m_boards[i].at.anchor()) == host)
            return i;
    return -1;
}

int Editor::addBoard()
{
    const QTextBlock host = boardHost(textCursor().block());
    if (!host.isValid())
        return -1;
    if (!hasBoard(host))
        changeBoard(host, QString(), true);
    return boardAtCursor();
}

void Editor::drawBoard(int index, const QString &drawing)
{
    if (index >= 0 && index < m_boards.size() && m_boards[index].drawing != drawing)
        changeBoard(document()->findBlock(m_boards[index].at.anchor()), drawing, true);
}

void Editor::removeBoard(int index)
{
    if (index >= 0 && index < m_boards.size())
        changeBoard(document()->findBlock(m_boards[index].at.anchor()), QString(), false);
}

void Editor::showBoardLine(int index)
{
    if (index < 0 || index >= m_boards.size())
        return;
    QTextCursor c(document());
    c.setPosition(m_boards[index].at.anchor());
    setTextCursor(c);
    ensureCursorVisible();
    setFocus();
}

// Each frame is also shown small in the page's right margin, beside its line.
QRectF Editor::boardMark(const QTextBlock &block) const
{
    const QTextDocument *doc = document();
    auto *layout = doc->documentLayout();
    const qreal margin = doc->documentMargin(), width = 40, height = width * BoardH / BoardW;
    return QRectF(layout->documentSize().width() - margin + (margin - width) / 2, layout->blockBoundingRect(block).top() + 2,
                  width, height);
}

int Editor::boardMarkAt(const QPoint &viewportPos) const
{
    if (m_boards.isEmpty())
        return -1;
    const QPointF point = docPoint(viewportPos);
    const QTextBlock near = cursorForPosition(viewportPos).block();
    for (const QTextBlock &b : {near, near.previous()}) {       // (the picture may reach below a short line)
        if (!hasBoard(b) || !boardMark(b).adjusted(-3, -3, 3, 3).contains(point))
            continue;
        for (int i = 0; i < m_boards.size(); ++i)
            if (document()->findBlock(m_boards[i].at.anchor()) == b)
                return i;
    }
    return -1;
}

void Editor::paintBoardMarks(QPainter &p, const QRectF &clip, int firstVisibleY)
{
    if (m_boards.isEmpty())
        return;
    auto *layout = document()->documentLayout();
    QTextBlock b = cursorForPosition(QPoint(0, firstVisibleY)).block();
    if (b.previous().isValid())
        b = b.previous();
    for (; b.isValid() && layout->blockBoundingRect(b).top() <= clip.bottom(); b = b.next()) {
        if (!hasBoard(b))
            continue;
        const QRectF mark = boardMark(b);
        p.setPen(QPen(theme.muted, 1));
        p.setBrush(theme.paper);
        p.drawRoundedRect(mark.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
        p.setBrush(Qt::NoBrush);
        paintDrawing(&p, mark, parseDrawing(boardOf(b)), theme);
    }
}

// ---- typing -----------------------------------------------------------------

void Editor::keyPressEvent(QKeyEvent *e)
{
    if (completionKey(e))
        return;
    typeKey(e);
    suggest(e);
}

void Editor::typeKey(QKeyEvent *e)
{
    if (e->matches(QKeySequence::Undo)) {
        replay(true, e->isAutoRepeat());
        return;
    }
    if (e->matches(QKeySequence::Redo)) {
        replay(false, e->isAutoRepeat());
        return;
    }
    if (terminalKey(e))
        return;
    if (m_isRunning)
        m_touched = true;
    const int key = e->key();
    const Qt::KeyboardModifiers mods = e->modifiers() & ~Qt::KeypadModifier;
    QTextCursor c = textCursor();
    if (guardOutput(e, c))
        return;
    if (c.hasSelection()) {
        if (e->matches(QKeySequence::Cut)) {
            cut();
            return;
        }
        // a key that replaces what is selected: not the cells in it
        const bool typing = !e->text().isEmpty() && e->text().at(0).isPrint() && !(mods & (Qt::ControlModifier | Qt::AltModifier));
        const bool deletes = key == Qt::Key_Backspace || key == Qt::Key_Delete;
        if (typing || deletes || ((key == Qt::Key_Return || key == Qt::Key_Enter) && mods == Qt::NoModifier)) {
            const Spared spared = spareCells();
            if (spared == Stripped && deletes)
                return;
            c = textCursor();
        }
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        if (mods == Qt::AltModifier) {
            paragraphBelow();
            return;
        }
        if (mods == (Qt::ControlModifier | Qt::ShiftModifier)) {
            runAll();
            return;
        }
        if ((mods == Qt::ControlModifier || mods == Qt::ShiftModifier) && cellHead(c.block()).isValid()) {
            runCell(mods == Qt::ShiftModifier);     // as in a notebook: Shift+Enter moves on, Ctrl+Enter stays
            return;
        }
        if (mods == Qt::ControlModifier)
            return;
        if (mods == Qt::NoModifier && handleEnter(c))
            return;
    } else if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        if (!(mods & (Qt::ControlModifier | Qt::AltModifier))) {
            handleTab(c, key == Qt::Key_Backtab || (mods & Qt::ShiftModifier));
            return;
        }
    } else if (key == Qt::Key_Backspace && mods == Qt::NoModifier && !c.hasSelection()) {
        if (handleBackspace(c))
            return;
    } else if (key == Qt::Key_Delete && mods == Qt::NoModifier && !c.hasSelection()) {
        if (handleDelete(c))
            return;
    } else if (key == Qt::Key_Space && mods == Qt::NoModifier) {
        if (handleSpace(c))
            return;
    }
    const QString typed = e->text();
    const Kind kind = kindOf(c.block());
    if ((kind == Scene || kind == Character || kind == Transition) && typed != typed.toUpper()
        && !(mods & (Qt::ControlModifier | Qt::AltModifier))) {
        QKeyEvent capital(QEvent::KeyPress, key, e->modifiers(), typed.toUpper());      // these are written in capitals
        QTextEdit::keyPressEvent(&capital);
        return;
    }
    QTextEdit::keyPressEvent(e);
    if (typed.size() == 1 && QStringLiteral("`*$~").contains(typed))
        inlineAutoformat();
    if (typed == "." && m_script && kind == Para) {     // int. or ext. starts a scene heading
        static const RE place(QStringLiteral(R"(^(?:int|ext|est|int\./ext|int/ext|i/e)\.$)"), RE::CaseInsensitiveOption);
        QTextCursor now = textCursor();
        if (!now.block().textList() && !tableOf(now.block()) && place.match(now.block().text()).hasMatch())
            now.setBlockFormat(blockFmt(Scene));
    }
}

// ---- completion ---------------------------------------------------------------
// A code cell offers to finish what is being typed with what the document
// already holds: lines of its other cells, `code` in its text, what its tables
// say, and the names its code uses. Nothing from outside the document.

namespace {
bool nameChar(QChar ch) { return ch.isLetterOrNumber() || ch == '_'; }
}

// A table of commands: one whose second column is headed "Command". What is
// in the first column is what the user calls the command beside it. Typed in a
// cell, that name is offered; taken, it is the command that is put there.
static bool commandTable(QTextTable *table)
{
    if (!table || table->columns() < 2 || table->rows() < 2)
        return false;
    const QTextTableCell head = table->cellAt(0, 1);
    QTextCursor c = head.firstCursorPosition();
    c.setPosition(head.lastCursorPosition().position(), QTextCursor::KeepAnchor);
    return c.selectedText().trimmed().compare(QLatin1String("command"), Qt::CaseInsensitive) == 0;
}

QStringList Editor::commandHeaders()
{
    return {tr("Name"), QStringLiteral("Command"), tr("What it does")};
}

void Editor::catalog()
{
    if (m_catalogRevision == document()->revision())
        return;
    m_catalogRevision = document()->revision();
    m_phrases.clear();
    m_words.clear();
    m_commands.clear();
    QSet<QTextTable *> tables;
    QSet<int> notPhrases;       // blocks of a table of commands that are not a command: names, and what is said of them
    for (QTextBlock b = document()->firstBlock(); b.isValid(); b = b.next()) {
        QTextTable *table = tableOf(b);
        if (!table || tables.contains(table))
            continue;
        tables.insert(table);
        if (!commandTable(table))
            continue;
        auto textOf = [](const QTextTableCell &cell) {
            QTextCursor c = cell.firstCursorPosition();
            c.setPosition(cell.lastCursorPosition().position(), QTextCursor::KeepAnchor);
            return c.selectedText().replace(QChar::ParagraphSeparator, '\n').replace(QChar::LineSeparator, '\n').trimmed();
        };
        for (int row = 0; row < table->rows(); ++row) {
            for (int col = 0; col < table->columns(); ++col) {
                if (row > 0 && col == 1)
                    continue;
                const QTextTableCell cell = table->cellAt(row, col);
                for (QTextBlock in = cell.firstCursorPosition().block(); in.isValid(); in = in.next()) {
                    notPhrases.insert(in.blockNumber());
                    if (in == cell.lastCursorPosition().block())
                        break;
                }
            }
            const QString name = textOf(table->cellAt(row, 0)), command = textOf(table->cellAt(row, 1));
            if (row > 0 && !name.isEmpty() && !command.isEmpty() && !command.contains(QChar::ObjectReplacementCharacter))
                m_commands.append({name, command});
        }
    }
    QSet<QString> seenPhrase, seenWord;
    static const QRegularExpression name(QStringLiteral(R"([^\W\d]\w{2,})"), QRegularExpression::UseUnicodePropertiesOption);
    auto code = [&](const QString &text) {          // a line of code: offered whole, and name by name
        const QString line = text.trimmed();
        if (line.size() >= 3 && line.size() <= 200 && !seenPhrase.contains(line)) {
            seenPhrase.insert(line);
            m_phrases.append(line);
        }
        auto it = name.globalMatch(line);
        while (it.hasNext()) {
            const QString word = it.next().captured();
            if (!seenWord.contains(word)) {
                seenWord.insert(word);
                m_words.append(word);
            }
        }
    };
    for (QTextBlock b = document()->firstBlock(); b.isValid(); b = b.next()) {
        const Kind k = kindOf(b);
        if (k == Output) {
            continue;
        } else if (k == Code || k == Raw) {
            code(b.text());
        } else if (k == Fold) {
            QTextCharFormat f;
            if (objectFormat(b, ObjFold, &f))
                for (const QString &line : f.stringProperty(PCode).split('\n'))
                    code(line);
        } else {
            for (const QTextFragment &f : fragments(b))
                if (stylesOf(f.charFormat()) & CodeSpan)
                    code(f.text());
            if (tableOf(b) && !notPhrases.contains(b.blockNumber()) && !b.text().contains(QChar::ObjectReplacementCharacter)) {     // a table of commands, say
                const QString cell = b.text().trimmed();
                if (cell.size() >= 3 && cell.size() <= 200 && !seenPhrase.contains(cell)) {
                    seenPhrase.insert(cell);
                    m_phrases.append(cell);
                }
            }
        }
    }
}

QVector<Editor::Completion> Editor::completionsAt(const QTextCursor &c)
{
    QVector<Completion> out;
    const QTextBlock block = c.block();
    const Kind kind = kindOf(block);
    const QString text = block.text();
    const int col = c.positionInBlock();
    if (!c.hasSelection() && (kind == Character || kind == Scene) && col == text.size() && col > 0) {
        // In a script: who has spoken, or where it has been. The latest first.
        static const QRegularExpression extension(QStringLiteral(R"(\s*\(.*$)"));
        QSet<QString> seen;
        for (QTextBlock b = document()->lastBlock(); b.isValid() && out.size() < 8; b = b.previous()) {
            QString known = b.text().trimmed();
            if (kind == Character)
                known.remove(extension);
            if (kindOf(b) != kind || b == block || known.size() <= text.size() || !known.startsWith(text) || seen.contains(known))
                continue;
            seen.insert(known);
            out.append({known, col, QString()});
        }
        return out;
    }
    if (c.hasSelection() || kind != Code || tableOf(block))
        return out;
    if (col < text.size() && nameChar(text[col]))
        return out;             // in the middle of a name
    catalog();
    QSet<QString> seen;
    // What a table of commands calls a command: its name is what is typed (as
    // the line so far, or the word), the command is what is put.
    {
        int lead = 0;
        while (lead < col && text[lead].isSpace())
            ++lead;
        const QString line = text.mid(lead, col - lead);
        int start = col;
        while (start > 0 && nameChar(text[start - 1]))
            --start;
        const QString word = text.mid(start, col - start);
        for (const Command &known : m_commands) {
            int replaces = 0;
            if (col == text.size() && line.size() >= 2 && known.name.startsWith(line, Qt::CaseInsensitive))
                replaces = line.size();
            else if (word.size() >= 2 && known.name.startsWith(word, Qt::CaseInsensitive))
                replaces = word.size();
            else
                continue;
            if (seen.contains(known.command))
                continue;
            seen.insert(known.command);
            QString shown = known.command.section('\n', 0, 0);
            if (shown.size() > 70 || shown.size() < known.command.size())
                shown = shown.left(70) + QChar(0x2026);
            out.append({known.command, replaces, known.name + QStringLiteral("  \u2192  ") + shown});
            if (out.size() == 8)
                break;
        }
    }
    // The variables of Cell > Environment Variables, as the cell's language
    // reads them: after what already says it is one ($, ${, $env:, %, or a
    // quote in Python), the name; otherwise the whole of it ($NAME,
    // os.environ["NAME"], ...).
    const QStringList vars = m_kernel ? m_kernel->environmentNames() : QStringList();
    if (!vars.isEmpty()) {
        int from = col;
        while (from > 0 && nameChar(text[from - 1]))
            --from;
        const QString typed = text.mid(from, col - from);
        const QString before = text.left(from);
        const QString lang = langName(langOf(cellHead(block)));
        const bool python = lang == "python" || lang == "python3" || lang == "py" || lang == "ipython";
        const bool shell = lang == "bash" || lang == "sh" || lang == "zsh" || lang == "shell" || lang == "console";
        const bool power = lang == "powershell" || lang == "pwsh" || lang == "ps1";
        const bool cmd = lang == "cmd" || lang == "bat" || lang == "batch";
        QString prefix, suffix;
        bool marked = false;
        if (shell) {
            marked = before.endsWith('$') || before.endsWith("${");
            prefix = "$";
        } else if (power) {
            marked = before.endsWith("$env:", Qt::CaseInsensitive);
            if (!marked && before.endsWith('$'))
                prefix = "env:";       // $AP... : $env:API_KEY
            else
                prefix = "$env:";
            marked = marked || before.endsWith('$');
        } else if (cmd) {
            marked = before.endsWith('%');
            prefix = "%";
            suffix = "%";
        } else if (python) {
            marked = before.endsWith('"') || before.endsWith('\'');
            prefix = "os.environ[\"";
            suffix = "\"]";
        }
        if (typed.size() >= (marked ? 1 : 2)) {
            for (const QString &name : vars) {
                if (name.size() <= typed.size() && !(power && marked && !before.endsWith("$env:", Qt::CaseInsensitive)))
                    continue;
                if (!name.startsWith(typed, Qt::CaseInsensitive))
                    continue;
                QString offer = name;
                if (power && marked && !before.endsWith("$env:", Qt::CaseInsensitive))
                    offer = prefix + name;
                else if (!marked)
                    offer = prefix + name + suffix;
                else if (cmd)
                    offer = name + suffix;
                if (!seen.contains(offer)) {
                    seen.insert(offer);
                    out.append({offer, int(typed.size()), QString()});
                }
            }
        }
    }
    // the whole line so far, as the start of a line or command the document has
    int lead = 0;
    while (lead < col && text[lead].isSpace())
        ++lead;
    const QString line = text.mid(lead, col - lead);
    if (col == text.size() && line.size() >= 2) {
        for (const QString &phrase : m_phrases) {
            if (phrase.size() > line.size() && phrase.startsWith(line, Qt::CaseInsensitive) && !seen.contains(phrase)) {
                seen.insert(phrase);
                out.append({phrase, int(line.size()), QString()});
                if (out.size() == 5)
                    break;
            }
        }
    }
    // the name being typed, as the start of a name the document's code uses
    int start = col;
    while (start > 0 && nameChar(text[start - 1]))
        --start;
    const QString word = text.mid(start, col - start);
    if (word.size() >= 2) {
        for (const QString &known : m_words) {
            if (known.size() > word.size() && known.startsWith(word, Qt::CaseInsensitive) && !seen.contains(known)) {
                seen.insert(known);
                out.append({known, int(word.size()), QString()});
                if (out.size() == 8)
                    break;
            }
        }
    }
    return out;
}

QStringList Editor::completions()
{
    QStringList out;
    for (const Completion &c : completionsAt(textCursor()))
        out << c.text;
    return out;
}

// Keys while the list is up. Tab takes the first offer (or the one picked
// with the arrows); Enter takes one only if it was picked, and is otherwise the
// new line it always is.
bool Editor::completionKey(QKeyEvent *e)
{
    if (!m_completer || !m_completer->popup()->isVisible())
        return false;
    const QModelIndex picked = m_completer->popup()->currentIndex();
    switch (e->key()) {
    case Qt::Key_Tab:
        m_completer->popup()->hide();
        complete(picked.isValid() ? picked.row() : 0);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (picked.isValid() && e->modifiers() == Qt::NoModifier) {
            e->ignore();        // the list takes it, and hands back the one picked
            return true;
        }
        m_completer->popup()->hide();
        return false;
    case Qt::Key_Escape:
        e->ignore();
        return true;
    default:
        return false;
    }
}

// After a key: show what could finish the line, or put the list away.
void Editor::suggest(QKeyEvent *e)
{
    const QString typed = e->text();
    const bool writing = e->key() == Qt::Key_Backspace
                         || (typed.size() == 1 && typed[0].isPrint() && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)));
    m_completions = writing ? completionsAt(textCursor()) : QVector<Completion>();
    if (m_completions.isEmpty()) {
        if (m_completer)
            m_completer->popup()->hide();
        return;
    }
    if (!m_completer) {
        m_offered = new QStringListModel(this);
        m_completer = new QCompleter(m_offered, this);
        m_completer->setWidget(this);
        m_completer->setCompletionMode(QCompleter::PopupCompletion);
        connect(m_completer, QOverload<const QModelIndex &>::of(&QCompleter::activated), this,
                [this](const QModelIndex &index) { complete(index.row()); });
    }
    QStringList texts;
    for (const Completion &c : m_completions)
        texts << (c.label.isEmpty() ? c.text : c.label);
    m_offered->setStringList(texts);
    m_completer->setCompletionPrefix(QString());
    QAbstractItemView *list = m_completer->popup();
    list->setFont(theme.monoFont(0.9));
    list->setCurrentIndex(QModelIndex());
    // Under the line that is being typed, from the cursor on: never over it.
    // (The cursor is placed on the sheet of paper, the list in the editor
    // around it: see layoutPage.) A long offer is cut short rather than let
    // the list grow across the page.
    QRect at = cursorRect().translated(viewport()->pos());
    at.setWidth(qMin(list->sizeHintForColumn(0) + list->verticalScrollBar()->sizeHint().width() + 16, 640));
    list->setTextElideMode(Qt::ElideRight);
    m_completer->complete(at);
}

void Editor::complete(int row)
{
    if (row < 0 || row >= m_completions.size())
        return;
    const Completion choice = m_completions[row];
    m_completions.clear();
    QTextCursor c = textCursor();
    c.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, choice.replaces);
    c.insertText(choice.text);
    setTextCursor(c);
}

bool Editor::handleEnter(QTextCursor &c)
{
    if (c.hasSelection())
        return false;
    const QTextBlock block = c.block();
    if (tableOf(block))
        return false;
    const QString text = block.text();
    auto plainBelow = [&] {
        c.insertBlock(QTextBlockFormat(), QTextCharFormat());
        setTextCursor(c);
        return true;
    };
    switch (kindOf(block)) {
    case Code: {    // keep the indentation; one level deeper after an opener
        const int col = c.positionInBlock();
        int n = 0;
        while (n < text.size() && (text[n] == ' ' || text[n] == '\t'))
            ++n;
        QString indent = text.left(qMin(n, col));
        const QString before = text.left(col).trimmed();
        if (!before.isEmpty() && QStringLiteral(":{[(").contains(before.right(1)))
            indent += QStringLiteral("    ");
        c.beginEditBlock();
        c.insertBlock();
        c.insertText(indent);
        c.endEditBlock();
        setTextCursor(c);
        return true;
    }
    case Output:
        if (c.atBlockEnd() && !(block.next().isValid() && sameRun(block, block.next())))
            return plainBelow();
        return false;
    case Fold:
    case Rule:
        c.movePosition(QTextCursor::EndOfBlock);
        return plainBelow();
    case Heading:
        if (c.atBlockEnd())
            return plainBelow();
        if (c.atBlockStart()) {         // open a plain line above the heading
            c.beginEditBlock();
            c.insertBlock();
            QTextCursor above(c.block().previous());
            above.setBlockFormat(QTextBlockFormat());
            c.endEditBlock();
            setTextCursor(c);
            return true;
        }
        return false;
    case Quote:
        if (text.isEmpty()) {           // Enter on an empty line leaves the quote
            c.setBlockFormat(QTextBlockFormat());
            return true;
        }
        return false;
    case Raw:
        return false;
    case Scene:
    case Character:
    case Paren:
    case Dialogue:
    case Transition:
        return scriptEnter(c);
    case Para:
        break;
    }
    if (QTextList *list = block.textList()) {
        if (text.trimmed().isEmpty()) {     // Enter on an empty item steps out one level
            if (list->format().indent() > 1)
                indentList(-1);
            else
                c.setBlockFormat(QTextBlockFormat());
            return true;
        }
        c.beginEditBlock();
        c.insertBlock();
        QTextBlockFormat f = c.blockFormat();
        if (f.marker() == QTextBlockFormat::MarkerType::Checked) {
            f.setMarker(QTextBlockFormat::MarkerType::Unchecked);   // a new to-do starts unticked
            c.setBlockFormat(f);
        }
        c.endEditBlock();
        setTextCursor(c);
        return true;
    }
    if (block.blockFormat().indent() > 0 && text.isEmpty()) {
        c.setBlockFormat(QTextBlockFormat());
        return true;
    }
    if (!c.atBlockEnd())
        return false;
    // Markdown habits: ``` or ```lang opens a code cell, --- draws a rule.
    static const RE fence(QStringLiteral(R"(^```+\s*([^`]*)$)"));
    const auto m = fence.match(text);
    const QString trimmed = text.trimmed();
    if (m.hasMatch()) {
        if (!m.captured(1).trimmed().isEmpty())
            m_lastLang = m.captured(1).trimmed();
        c.beginEditBlock();
        c.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setBlockFormat(blockFmt(Code, 0, m_lastLang));
        c.setBlockCharFormat(QTextCharFormat());
        commit(c);
        return true;
    }
    if (trimmed == "---" || trimmed == "***" || trimmed == "___") {
        c.beginEditBlock();
        c.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setBlockFormat(blockFmt(Rule));
        c.insertBlock(QTextBlockFormat(), QTextCharFormat());
        c.endEditBlock();
        setTextCursor(c);
        return true;
    }
    return false;
}

// In a script Enter goes on to what usually comes next: what is said after who
// says it, action after a scene heading or a speech, a new scene after a
// transition. On a line with nothing on it, it is action again.
bool Editor::scriptEnter(QTextCursor &c)
{
    const QTextBlock block = c.block();
    const Kind kind = kindOf(block);
    const QString text = block.text();
    if (text.isEmpty() || (kind == Paren && text == "()")) {
        c.beginEditBlock();
        c.select(QTextCursor::LineUnderCursor);
        c.removeSelectedText();
        c.setBlockFormat(QTextBlockFormat());
        c.endEditBlock();
        return true;
    }
    if (kind == Paren)
        c.movePosition(QTextCursor::EndOfBlock);    // from inside its brackets too
    if (!c.atBlockEnd())
        return false;
    const Kind next = kind == Character || kind == Paren ? Dialogue : kind == Transition ? Scene : Para;
    c.insertBlock(blockFmt(next), QTextCharFormat());
    setTextCursor(c);
    return true;
}

// ...and Tab changes what an empty line is: action, who speaks, a transition, a
// scene heading, and round again; inside a speech, what is said or how. At the
// end of a line that has something on it, Tab starts the line that Enter would
// not: who speaks after action, how they say it after their name or their words.
bool Editor::scriptTab(QTextCursor &c, bool back)
{
    const QTextBlock block = c.block();
    const Kind kind = kindOf(block);
    if (c.hasSelection() || block.textList() || !(kind == Para || scriptKind(kind)))
        return false;
    const QString text = block.text();
    if (text.isEmpty() || (kind == Paren && text == "()")) {
        static const Kind round[] = {Para, Character, Transition, Scene};
        Kind to = kind == Paren ? Dialogue : Paren;
        for (int i = 0; i < 4; ++i)
            if (round[i] == kind)
                to = round[(i + (back ? 3 : 1)) % 4];
        setBlockKind(to);
    } else if (c.atBlockEnd() || kind == Paren) {
        const Kind to = kind == Para ? Character : kind == Transition ? Scene : kind == Scene ? Para
            : kind == Paren ? Dialogue : Paren;
        if (back)
            return true;
        c.beginEditBlock();
        c.movePosition(QTextCursor::EndOfBlock);
        c.insertBlock(blockFmt(to), QTextCharFormat());
        if (to == Paren) {
            c.insertText(QStringLiteral("()"));
            c.movePosition(QTextCursor::Left);
        }
        c.endEditBlock();
        setTextCursor(c);
    }
    return true;
}

// While a cell runs, its output is a terminal of a kind: what is typed there
// is shown at the end of it and goes to the cell when Enter is pressed (see
// Kernel::type). Backspace takes back what has not been sent; Ctrl+D says no
// more is coming. A password being asked for shows as dots.
bool Editor::inRunningOutput(const QTextCursor &c) const
{
    if (!m_isRunning || c.hasSelection())
        return false;
    const QTextBlock head = headOf(m_running);
    QTextBlock first, last;
    if (!head.isValid() || !cellOutputs(head, &first, &last))
        return false;
    const int n = c.block().blockNumber();
    return n >= first.blockNumber() && n <= last.blockNumber();
}

bool Editor::terminalKey(QKeyEvent *e)
{
    if (!m_kernel->canType() || !inRunningOutput(textCursor()))
        return false;
    const int key = e->key();
    const Qt::KeyboardModifiers mods = e->modifiers() & ~Qt::KeypadModifier;
    const QString text = e->text();
    if (key == Qt::Key_D && mods == Qt::ControlModifier) {
        m_typed.clear();
        m_kernel->endInput();
    } else if ((key == Qt::Key_Return || key == Qt::Key_Enter) && mods == Qt::NoModifier) {
        const QString line = m_typed;
        m_typed.clear();
        m_kernel->type(line);
    } else if (key == Qt::Key_Backspace && (mods == Qt::NoModifier || mods == Qt::ShiftModifier)) {
        m_typed.chop(1);
    } else if (!text.isEmpty() && text.at(0).isPrint() && !(mods & (Qt::ControlModifier | Qt::AltModifier))) {
        m_typed += text;
    } else {
        return false;
    }
    showLive();
    return true;
}

void Editor::showLive()
{
    if (!m_isRunning)
        return;
    const QTextBlock head = headOf(m_running);
    if (!head.isValid())
        return;
    QVector<Kernel::Item> items = m_kernel->output();
    if (!m_typed.isEmpty() && m_kernel->canType()) {
        const QString shown = m_kernel->typingSecret() ? QString(m_typed.size(), QChar(0x2022)) : m_typed;
        if (!items.isEmpty() && items.last().type != Kernel::Item::Image)
            items.last().text += shown;
        else
            items.append(Kernel::Item{Kernel::Item::Text, shown});
    }
    if (items.isEmpty())
        return;         // nothing yet: what it printed last time stays until there is
    const bool typing = inRunningOutput(textCursor());
    const int pos = head.position();
    if (m_asking)
        showClaude(head, items, true);
    else
        setOutputs(head, items, true);
    if (typing)
        toOutputEnd(document()->findBlock(pos));
}

void Editor::toOutputEnd(const QTextBlock &head)
{
    QTextBlock last;
    if (!cellOutputs(head, nullptr, &last))
        return;
    QTextCursor c(document());
    c.setPosition(last.position() + last.length() - 1);
    setTextCursor(c);
    ensureCursorVisible();
}

Editor::Spared Editor::spareCells(bool strip)
{
    QTextCursor c = textCursor();
    if (!c.hasSelection() || c.currentTable() || tableOf(document()->findBlock(c.anchor())))
        return Fine;
    QTextDocument *doc = document();
    const int a = c.selectionStart(), b = c.selectionEnd();
    // an end of it in a cell's code: the part of it that is in that cell
    for (int end : {c.position(), c.anchor()}) {
        const QTextBlock block = doc->findBlock(end);
        if (kindOf(block) != Code)
            continue;
        const QTextBlock tail = runLast(block);
        const int from = runFirst(block).position(), to = tail.position() + tail.length() - 1;
        if (a >= from && b <= to)
            return Fine;            // all of it is
        const bool forward = c.position() >= c.anchor();
        const int lo = qMax(a, from), hi = qMin(b, to);
        c.setPosition(forward ? lo : hi);
        c.setPosition(forward ? hi : lo, QTextCursor::KeepAnchor);
        setTextCursor(c);
        emit status(tr("Only what was selected inside the cell is replaced: a cell is taken out by its own \xC3\x97."));
        return Clipped;
    }
    // cells inside it (each with what it printed): what is selected around them
    QVector<QPair<int, int>> around;
    int at = a;
    bool cells = false;
    for (QTextBlock block = doc->findBlock(a); block.isValid() && block.position() <= b; block = block.next()) {
        const QTextBlock head = cellHead(block);
        if (!head.isValid() || tableOf(block))
            continue;
        const QTextBlock last = cellEnd(head);
        const int from = head.position(), to = last.position() + last.length() - 1;
        cells = true;
        if (from - 1 > at)
            around.append({at, from - 1});          // (as far as the end of the line above the cell)
        at = qMax(at, to + 1);
        block = last;
    }
    if (!cells)
        return Fine;
    if (b > at)
        around.append({at, b});
    if (!strip)
        return Stripped;
    c.beginEditBlock();
    for (int i = around.size() - 1; i >= 0; --i) {
        c.setPosition(around[i].first);
        c.setPosition(around[i].second, QTextCursor::KeepAnchor);
        c.removeSelectedText();
    }
    c.setPosition(around.isEmpty() ? a : around.first().first);
    c.endEditBlock();
    setTextCursor(c);
    emit status(tr("The cells that were selected stay: a cell is taken out by its own \xC3\x97."));
    return Stripped;
}

void Editor::cut()
{
    switch (spareCells(false)) {
    case Stripped:
        QTextEdit::copy();          // (all of it, the cells too: pasted, they are copies)
        spareCells();
        break;
    default:
        QTextEdit::cut();
    }
}

// What a cell printed is changed by running the cell again (or clearing it),
// not by typing: keys that would edit it do nothing there, and say so.
// Backspace held down in the text below a cell stops at what it printed.
// A selection that reaches beyond the output is the user's to delete.
bool Editor::guardOutput(QKeyEvent *e, QTextCursor &c)
{
    auto isOut = [](const QTextBlock &b) { return b.isValid() && kindOf(b) == Output && !tableOf(b); };
    const int key = e->key();
    const Qt::KeyboardModifiers mods = e->modifiers() & ~Qt::KeypadModifier;
    const bool enter = key == Qt::Key_Return || key == Qt::Key_Enter;
    const bool typing = !e->text().isEmpty() && e->text().at(0).isPrint() && !(mods & (Qt::ControlModifier | Qt::AltModifier));
    bool eat = false;
    if (c.hasSelection()) {
        const QTextBlock first = document()->findBlock(c.selectionStart()), last = document()->findBlock(c.selectionEnd());
        for (QTextBlock b = first; b.isValid(); b = b.next()) {
            if (!isOut(b))
                return false;
            if (b == last)
                break;
        }
        eat = key == Qt::Key_Backspace || key == Qt::Key_Delete || key == Qt::Key_Tab || typing
              || (enter && mods == Qt::NoModifier) || e->matches(QKeySequence::Cut);
    } else {
        const QTextBlock b = c.block();
        if (key == Qt::Key_Backspace)
            eat = isOut(b) || (c.atBlockStart() && isOut(b.previous()));
        else if (key == Qt::Key_Delete)
            eat = isOut(b) || (c.atBlockEnd() && isOut(b.next()));
        else if (isOut(b) && enter && mods == Qt::NoModifier)
            eat = !(c.atBlockEnd() && !(b.next().isValid() && sameRun(b, b.next())));    // (at its very end: a line below, as always)
        else if (isOut(b))
            eat = typing || (key == Qt::Key_Tab && !(mods & (Qt::ControlModifier | Qt::AltModifier)));
    }
    if (eat)
        emit status(tr("What a cell printed changes when the cell runs again (or with Clear Output on the cell's right-click menu)."));
    return eat;
}

bool Editor::handleBackspace(QTextCursor &c)
{
    const QTextBlock block = c.block();
    const Kind kind = kindOf(block);
    if (kind == Paren && block.text() == "()" && c.positionInBlock() == 1) {    // empty brackets: it is what is said, then
        c.beginEditBlock();
        c.select(QTextCursor::LineUnderCursor);
        c.removeSelectedText();
        c.setBlockFormat(blockFmt(Dialogue));
        c.endEditBlock();
        return true;
    }
    if (!c.atBlockStart()) {
        if (kind == Code) {     // through indentation, back to the previous tab stop
            const int col = c.positionInBlock();
            const QString before = block.text().left(col);
            if (before.trimmed().isEmpty() && !before.contains('\t')) {
                c.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, (col - 1) % 4 + 1);
                c.removeSelectedText();
                return true;
            }
        }
        return false;
    }
    if (tableOf(block))
        return false;
    // At the start of a styled block, Backspace first takes the style away.
    if (kind == Heading || kind == Quote || kind == Rule || scriptKind(kind)) {
        c.setBlockFormat(QTextBlockFormat());
        c.setBlockCharFormat(QTextCharFormat());
        return true;
    }
    if (kind == Para && (block.textList() || block.blockFormat().indent() > 0)) {
        c.setBlockFormat(QTextBlockFormat());
        return true;
    }
    const QTextBlock prev = block.previous();
    // The start of a cell is where Backspace stops, held down or not: the
    // cell stays, empty or full, until its own × takes it away.
    if (kind == Code && !(prev.isValid() && sameRun(prev, block)))
        return true;
    if (!prev.isValid() || mergeable(prev, block))
        return false;
    if (emptyParagraph(prev)) {
        removeBlock(prev);              // take out the blank line above rather than restyle this block
        return true;
    }
    if (emptyParagraph(block))
        return false;                   // an empty paragraph simply goes away
    c.movePosition(QTextCursor::PreviousCharacter);
    setTextCursor(c);                   // step back without merging
    return true;
}

bool Editor::handleDelete(QTextCursor &c)
{
    if (!c.atBlockEnd())
        return false;
    const QTextBlock block = c.block(), next = block.next();
    if (!next.isValid() || tableOf(block) || tableOf(next) || mergeable(block, next))
        return false;
    if (emptyParagraph(block))
        removeBlock(block);
    else if (emptyParagraph(next))
        removeBlock(next);
    return true;                        // otherwise refuse: joining would restyle one as the other
}

void Editor::handleTab(QTextCursor &c, bool back)
{
    if (QTextTable *table = c.currentTable()) {     // Tab walks the cells, adding a row at the end
        const QTextTableCell cell = table->cellAt(c);
        int row = cell.row(), col = cell.column();
        if (!back) {
            if (++col >= table->columns()) {
                col = 0;
                if (++row >= table->rows())
                    table->appendRows(1);
            }
        } else if (--col < 0) {
            col = table->columns() - 1;
            if (--row < 0)
                return;
        }
        const QTextTableCell target = table->cellAt(row, col);
        QTextCursor n = target.firstCursorPosition();
        n.setPosition(target.lastCursorPosition().position(), QTextCursor::KeepAnchor);
        setTextCursor(n);
        return;
    }
    const QTextBlock block = c.block();
    if (kindOf(block) == Code)
        indentCode(c, back);
    else if (kindOf(block) == Para && block.textList())
        indentList(back ? -1 : 1);
    else if (m_script)
        scriptTab(c, back);
    // elsewhere Tab does nothing: leading tabs have no meaning in the saved file
}

void Editor::indentCode(QTextCursor &c, bool back)
{
    QTextDocument *doc = document();
    c.beginEditBlock();
    if (!c.hasSelection() && !back) {
        c.insertText(QString(4 - c.positionInBlock() % 4, ' '));
    } else {
        const int first = doc->findBlock(c.selectionStart()).blockNumber();
        const QTextBlock endBlock = doc->findBlock(c.selectionEnd());
        int last = endBlock.blockNumber();
        if (c.hasSelection() && endBlock.position() == c.selectionEnd() && last > first)
            --last;
        for (int n = first; n <= last; ++n) {
            const QTextBlock b = doc->findBlockByNumber(n);
            if (kindOf(b) != Code)
                continue;
            QTextCursor bc(b);
            if (!back) {
                bc.insertText(QStringLiteral("    "));
                continue;
            }
            const QString t = b.text();
            int k = 0;
            while (k < 4 && k < t.size() && t[k] == ' ')
                ++k;
            if (!k && t.startsWith('\t'))
                k = 1;
            bc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, k);
            bc.removeSelectedText();
        }
    }
    c.endEditBlock();
    if (!c.hasSelection())
        setTextCursor(c);
}

// "# ", "- ", "1. ", "> ", "[] " at the start of a line format the line.
bool Editor::handleSpace(QTextCursor &c)
{
    if (c.hasSelection())
        return false;
    const QTextBlock block = c.block();
    if (kindOf(block) != Para || tableOf(block))
        return false;
    const QString before = block.text().left(c.positionInBlock());
    if (before.isEmpty() || before.size() > 6 || before.contains(QChar::ObjectReplacementCharacter))
        return false;
    static const RE box(QStringLiteral(R"(^\[( |x|X)?\]$)")), heading(QStringLiteral("^#{1,6}$")),
        number(QStringLiteral(R"(^\d+[.)]$)"));
    enum { Box, Head, Bullet, Number, QuoteMark } what;
    const auto boxMatch = box.match(before);
    if (boxMatch.hasMatch())
        what = Box;
    else if (block.textList())
        return false;
    else if (heading.match(before).hasMatch())
        what = Head;
    else if (before == "-" || before == "*" || before == "+")
        what = Bullet;
    else if (number.match(before).hasMatch())
        what = Number;
    else if (before == ">")
        what = QuoteMark;
    else
        return false;

    c.beginEditBlock();
    c.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
    c.removeSelectedText();
    setTextCursor(c);
    switch (what) {
    case Box: {
        if (!block.textList())
            toggleList(false, true);
        QTextCursor bc(document()->findBlock(c.position()));
        QTextBlockFormat f = bc.blockFormat();
        f.setMarker(boxMatch.captured(1).toLower() == "x" ? QTextBlockFormat::MarkerType::Checked
                                                           : QTextBlockFormat::MarkerType::Unchecked);
        bc.setBlockFormat(f);
        break;
    }
    case Head: c.setBlockFormat(blockFmt(Heading, before.size())); break;
    case Bullet: toggleList(false); break;
    case Number: toggleList(true); break;
    case QuoteMark: c.setBlockFormat(blockFmt(m_script ? Transition : Quote)); break;
    }
    c.endEditBlock();
    return true;
}

// Closing `code`, **bold**, *italic*, ~~struck~~ or $math$ formats it.
void Editor::inlineAutoformat()
{
    QTextCursor c = textCursor();
    const QTextBlock block = c.block();
    const Kind kind = kindOf(block);
    if (c.hasSelection() || !(kind == Para || kind == Heading || kind == Quote || scriptKind(kind)))
        return;
    struct Rule { RE rx; int delim; int style; };   // style -1: math
    static const QVector<Rule> rules = {
        {RE(QStringLiteral(R"((?<![`\\])`([^`]+)`$)")), 1, CodeSpan},
        {RE(QStringLiteral(R"((?<![*\\])\*\*([^*\s](?:[^*]*[^*\s])?)\*\*$)")), 2, Bold},
        {RE(QStringLiteral(R"((?<![*\\\w])\*([^*\s](?:[^*]*[^*\s])?)\*$)")), 1, Italic},
        {RE(QStringLiteral(R"((?<![~\\])~~([^~\s](?:[^~]*[^~\s])?)~~$)")), 2, Strike},
        {RE(QStringLiteral(R"((?<![$\\\w])\$([^$\s](?:[^$]*[^$\s])?)\$$)")), 1, -1},
    };
    const int col = c.positionInBlock();
    const QString before = block.text().left(col);
    for (const Rule &rule : rules) {
        const auto m = rule.rx.match(before);
        if (!m.hasMatch())
            continue;
        if (m.captured(0).contains(QChar::ObjectReplacementCharacter))
            return;
        const QString inner = m.captured(1);
        const int start = block.position() + m.capturedStart(0), end = block.position() + col;
        for (int p = start; p < end; ++p)
            if (formatAt(p).fontFixedPitch())
                return;             // already code: asterisks in there are just asterisks
        QTextCharFormat after = formatAt(start);
        const bool value = rule.style == CodeSpan && inner.startsWith('=') && !inner.mid(1).trimmed().isEmpty();
        c.beginEditBlock();
        if (value) {            // `=total`: a live value
            c.setPosition(start);
            c.setPosition(end, QTextCursor::KeepAnchor);
            c.insertText(QString(QChar::ObjectReplacementCharacter), valueFmt(inner.mid(1).trimmed(), QString()));
        } else if (rule.style < 0) {
            c.setPosition(start);
            c.setPosition(end, QTextCursor::KeepAnchor);
            c.insertText(QString(QChar::ObjectReplacementCharacter), mathFmt(inner, false));
        } else {
            c.setPosition(end - rule.delim);
            c.setPosition(end, QTextCursor::KeepAnchor);
            c.removeSelectedText();
            c.setPosition(start);
            c.setPosition(start + rule.delim, QTextCursor::KeepAnchor);
            c.removeSelectedText();
            c.setPosition(start);
            c.setPosition(start + inner.size(), QTextCursor::KeepAnchor);
            c.mergeCharFormat(charFmt(Style(rule.style)));
            c.setPosition(start + inner.size());
        }
        c.endEditBlock();
        setTextCursor(c);
        setCurrentCharFormat(after);    // typing carries on as it was before the opening mark
        if (value)
            refreshValues();
        return;
    }
}

// ---- mouse ------------------------------------------------------------------

QPointF Editor::docPoint(const QPoint &viewportPos) const
{
    return QPointF(viewportPos) + QPointF(horizontalScrollBar()->value(), verticalScrollBar()->value());
}

bool Editor::objectAt(const QPointF &point, int *pos, QRectF *rect, int *type) const
{
    for (auto it = m_objects.constBegin(); it != m_objects.constEnd(); ++it) {
        if (!it.value().first.contains(point))
            continue;
        if (document()->characterAt(it.key()) != QChar::ObjectReplacementCharacter
            || formatAt(it.key()).objectType() != it.value().second)
            continue;               // left over from before an edit
        *pos = it.key();
        *rect = it.value().first;
        *type = it.value().second;
        return true;
    }
    return false;
}

void Editor::selectObject(int pos)
{
    QTextCursor c(document());
    c.setPosition(pos);
    c.setPosition(pos + 1, QTextCursor::KeepAnchor);
    setTextCursor(c);
}

void Editor::setFigureWidth(int pos, qreal width)
{
    QTextCharFormat f = formatAt(pos);
    if (f.objectType() != ObjFigure)
        return;
    if (width > 0)
        f.setProperty(PWidth, width);
    else
        f.clearProperty(PWidth);
    QTextCursor c(document());
    c.setPosition(pos);
    c.setPosition(pos + 1, QTextCursor::KeepAnchor);
    c.setCharFormat(f);
}

// Qt 5 draws task-list checkboxes but does not make them clickable.
bool Editor::toggleMarkerAt(const QPoint &viewportPos)
{
    const QTextBlock block = cursorForPosition(viewportPos).block();
    const auto marker = block.blockFormat().marker();
    const QTextLayout *layout = block.layout();
    if (marker == QTextBlockFormat::MarkerType::NoMarker || !block.textList() || !layout || !layout->lineCount())
        return false;
    const QTextLine line = layout->lineAt(0);
    const qreal textX = layout->position().x() + line.naturalTextRect().left();
    const QRectF box(textX - theme.em() * 1.8, layout->position().y() + line.y(), theme.em() * 1.7, line.height());
    if (!box.contains(docPoint(viewportPos)))
        return false;
    QTextBlockFormat f = block.blockFormat();
    f.setMarker(marker == QTextBlockFormat::MarkerType::Checked ? QTextBlockFormat::MarkerType::Unchecked
                                                                : QTextBlockFormat::MarkerType::Checked);
    QTextCursor(block).setBlockFormat(f);
    return true;
}

void Editor::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        const QPointF point = docPoint(e->pos());
        const int mark = boardMarkAt(e->pos());
        if (mark >= 0) {
            emit boardPicked(mark);
            return;
        }
        QTextBlock head;
        int part = 0;
        if (tagAt(e->pos(), &head, &part)) {
            if (part == TagClose) {
                deleteCell(head);
            } else if (part == TagLabel) {      // a click picks the language; a drag moves the cell
                m_cellDrag = QTextCursor(head);
                m_cellDragFrom = e->pos();
                m_cellDragging = false;
            }
            else if (cellState(head) == "running")
                interrupt();
            else
                enqueue(head);
            return;
        }
        int pos = 0, type = 0;
        QRectF rect;
        if (objectAt(point, &pos, &rect, &type)) {
            if (type == ObjFold && FoldHandler::closeRect(rect).contains(point)) {
                deleteCell(document()->findBlock(pos));
                return;
            }
            if (type == ObjFold && FoldHandler::playRect(rect).contains(point)) {
                const QTextBlock block = document()->findBlock(pos);
                if (cellState(block) == "running")
                    interrupt();
                else
                    enqueue(block);
                return;
            }
            selectObject(pos);
            if (type == ObjFigure && FigureHandler::handleRect(rect).adjusted(-4, -4, 0, 0).contains(point)) {
                m_dragPos = pos;
                m_dragStartX = point.x();
                m_dragStartWidth = rect.width();
                m_dragCentered = document()->findBlock(pos).blockFormat().alignment() & Qt::AlignHCenter;
            }
            return;
        }
        if (toggleMarkerAt(e->pos()))
            return;
        if (e->modifiers() & Qt::ControlModifier) {
            const QString href = anchorAt(e->pos());
            if (!href.isEmpty()) {
                followLink(href);
                return;
            }
            // a file a cell names, or what it printed (an error's plot.py:12:): that file, at that line
            int line = 0;
            const QString file = fileAt(cursorForPosition(e->pos()), &line);
            if (!file.isEmpty() && isTextFile(file)) {
                emit editRequested(file, line);
                return;
            }
        }
    }
    QTextEdit::mousePressEvent(e);
}

void Editor::mouseMoveEvent(QMouseEvent *e)
{
    const QPointF point = docPoint(e->pos());
    if (!m_cellDrag.isNull()) {
        if (!m_cellDragging && (e->pos() - m_cellDragFrom).manhattanLength() >= QApplication::startDragDistance())
            m_cellDragging = true;
        if (m_cellDragging) {
            const int margin = 24;      // near the top or bottom: scroll along
            if (e->pos().y() < margin)
                verticalScrollBar()->setValue(verticalScrollBar()->value() - 12);
            else if (e->pos().y() > viewport()->height() - margin)
                verticalScrollBar()->setValue(verticalScrollBar()->value() + 12);
            m_dropBefore = dropTarget(e->pos(), &m_dropY);
            viewport()->setCursor(Qt::ClosedHandCursor);
            viewport()->update();
        }
        return;
    }
    if (m_dragPos >= 0) {       // dragging a figure's corner
        const qreal delta = (point.x() - m_dragStartX) * (m_dragCentered ? 2 : 1);
        resizePreview[m_dragPos] = qBound(24.0, m_dragStartWidth + delta, availWidth(m_dragPos));
        document()->markContentsDirty(m_dragPos, 1);
        return;
    }
    Qt::CursorShape shape = Qt::IBeamCursor;
    QTextBlock head;
    int part = 0;
    int pos = 0, type = 0;
    QRectF rect;
    if (tagAt(e->pos(), &head, &part) || boardMarkAt(e->pos()) >= 0) {
        shape = Qt::PointingHandCursor;
    } else if (objectAt(point, &pos, &rect, &type)) {
        shape = Qt::ArrowCursor;
        if (type == ObjFigure && FigureHandler::handleRect(rect).adjusted(-4, -4, 0, 0).contains(point))
            shape = Qt::SizeFDiagCursor;
        else if (type == ObjFold)
            shape = Qt::PointingHandCursor;
    } else if ((e->modifiers() & Qt::ControlModifier)
               && (!anchorAt(e->pos()).isEmpty() || !fileAt(cursorForPosition(e->pos())).isEmpty())) {
        shape = Qt::PointingHandCursor;
    }
    if (viewport()->cursor().shape() != shape)
        viewport()->setCursor(shape);
    QTextEdit::mouseMoveEvent(e);
}

void Editor::mouseReleaseEvent(QMouseEvent *e)
{
    if (!m_cellDrag.isNull()) {
        const QTextBlock head = m_cellDrag.block();
        const bool dragged = m_cellDragging;
        const int before = m_dropBefore;
        m_cellDrag = QTextCursor();
        m_cellDragging = false;
        m_dropBefore = -2;
        viewport()->setCursor(Qt::IBeamCursor);
        viewport()->update();
        if (!dragged)
            languageMenu(head, e->globalPos());
        else if (before != -2)
            placeCell(head, before, false);
        return;
    }
    if (m_dragPos >= 0) {
        const int pos = m_dragPos;
        const qreal width = resizePreview.value(pos, 0);
        m_dragPos = -1;
        resizePreview.remove(pos);
        if (width > 0)
            setFigureWidth(pos, width);
        return;
    }
    QTextEdit::mouseReleaseEvent(e);
}

void Editor::mouseDoubleClickEvent(QMouseEvent *e)
{
    int pos = 0, type = 0;
    QRectF rect;
    if (objectAt(docPoint(e->pos()), &pos, &rect, &type)) {
        selectObject(pos);
        if (type == ObjMath)
            editMath();
        else if (type == ObjValue)
            editValue();
        else if (type == ObjFold)
            toggleFold();
        else if (type == ObjFigure)
            drawOnPicture(pos);
        return;
    }
    QTextEdit::mouseDoubleClickEvent(e);
}

// A picture of the document's, saved on its own: a JPG (on white, as JPGs
// have nothing to see through) or a PNG, as the name chosen ends.
static void savePicture(QWidget *parent, const QImage &picture, const QString &alt)
{
    QSettings settings;
    QString name = alt.left(60);
    name.replace(QRegularExpression("[^\\w\\- ]+"), " ");
    name = name.simplified();
    const QString dir = settings.value("pictureDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    QString filter = QObject::tr("JPEG picture (*.jpg *.jpeg)");
    const QString png = QObject::tr("PNG picture (*.png)");
    QString path = QFileDialog::getSaveFileName(parent, QObject::tr("Save Picture"),
                                                dir + "/" + (name.isEmpty() ? QObject::tr("picture") : name) + ".jpg",
                                                filter + ";;" + png, &filter);
    if (path.isEmpty())
        return;
    const QString suffix = QFileInfo(path).suffix().toLower();
    const bool asPng = suffix == "png" || (suffix != "jpg" && suffix != "jpeg" && filter == png);
    if (suffix != "png" && suffix != "jpg" && suffix != "jpeg")
        path += asPng ? ".png" : ".jpg";
    settings.setValue("pictureDir", QFileInfo(path).absolutePath());
    QImage out = picture;
    if (!asPng && out.hasAlphaChannel()) {
        QImage flat(out.size(), QImage::Format_RGB32);
        flat.setDevicePixelRatio(out.devicePixelRatio());
        flat.fill(Qt::white);
        QPainter(&flat).drawImage(0, 0, out);
        out = flat;
    }
    if (!out.save(path, asPng ? "PNG" : "JPG", asPng ? -1 : 92))
        QMessageBox::warning(parent, QObject::tr("Save Picture"), QObject::tr("Could not save %1.").arg(QDir::toNativeSeparators(path)));
}

// The word the thesaurus is for: the one selected (a single word, give or take spaces
// around it), or else the one under the pointer.
bool Editor::pickedWord(const QTextCursor &cur, const QTextCursor &at, int *start, int *end, QString *word)
{
    if (!cur.hasSelection())
        return m_renderer->wordAt(at.block(), at.positionInBlock(), start, end, word, false);
    const QTextBlock block = document()->findBlock(cur.selectionStart());
    if (block != document()->findBlock(cur.selectionEnd()))
        return false;
    const int from = cur.selectionStart() - block.position(), to = cur.selectionEnd() - block.position();
    const QString text = block.text().mid(from, to - from);
    const int lead = text.size() - QString(text).remove(QRegularExpression("^\\s+")).size();
    if (!m_renderer->wordAt(block, from + lead, start, end, word, false))
        return false;
    return *start >= from && *end <= to && text.trimmed() == *word;
}

void Editor::contextMenuEvent(QContextMenuEvent *e)
{
    QMenu menu(this);
    const QTextCursor at = cursorForPosition(e->pos());
    QTextCursor cur = textCursor();
    if (!cur.hasSelection() || at.position() < cur.selectionStart() || at.position() > cur.selectionEnd()) {
        int pos = 0, type = 0;
        QRectF rect;
        if (objectAt(docPoint(e->pos()), &pos, &rect, &type))
            selectObject(pos);
        else
            setTextCursor(at);
        cur = textCursor();
    }

    int start = 0, end = 0;
    QString word;
    if (!cur.hasSelection() && m_renderer->wordAt(at.block(), at.positionInBlock(), &start, &end, &word)) {
        const int base = at.block().position();
        for (const QString &fix : m_renderer->suggestions(word)) {
            menu.addAction(fix, this, [this, base, start, end, fix] {
                QTextCursor c(document());
                c.setPosition(base + start);
                c.setPosition(base + end, QTextCursor::KeepAnchor);
                c.insertText(fix);
            });
        }
        menu.addAction(tr("Add \"%1\" to Dictionary").arg(word), this, [this, word] { m_renderer->learn(word); });
        menu.addSeparator();
    } else if (pickedWord(cur, at, &start, &end, &word)) {
        // a word spelt right, under the pointer or selected: what it means, its synonyms and
        // its rhymes, each of those put in its place when picked
        const int base = cur.hasSelection() ? document()->findBlock(cur.selectionStart()).position() : at.block().position();
        auto put = [this, base, start, end, word](QMenu *into, const QString &with) {
            const QString text = Words::matchCase(with, word);
            into->addAction(text, this, [this, base, start, end, text] {
                QTextCursor c(document());
                c.setPosition(base + start);
                c.setPosition(base + end, QTextCursor::KeepAnchor);
                c.insertText(text);
            });
        };
        QMenu *defs = menu.addMenu(tr("Definitions"));
        const QVector<Words::Meaning> meanings = Words::meanings(word);
        for (const Words::Meaning &m : meanings.mid(0, 10)) {
            QString text = m.pos + ". " + m.definition;
            if (text.size() > 90)
                text = text.left(88).trimmed() + QString::fromUtf8("\xE2\x80\xA6");
            QAction *a = defs->addAction(text, this, [this, word] { emit lookUpRequested(word); });
            a->setToolTip(m.definition);
        }
        defs->setToolTipsVisible(true);
        defs->setEnabled(!defs->isEmpty());
        QMenu *syn = menu.addMenu(tr("Synonyms"));
        int left = 30;
        for (const Words::Sense &s : Words::senses(word)) {
            if (left <= 0)
                break;
            syn->addSection(s.pos);
            int n = 0;
            for (const QString &w : s.same + s.related)
                if (n < 6 && left > 0) {
                    put(syn, w);
                    ++n, --left;
                }
        }
        syn->setEnabled(!syn->isEmpty());
        QMenu *rhy = menu.addMenu(tr("Rhymes"));
        const Words::Rhymes r = Words::rhymes(word, [this](const QString &w) { return !m_renderer->misspelled(w); });
        for (const auto &group : r.perfect) {
            rhy->addSection(group.first == 1 ? tr("1 syllable") : tr("%1 syllables").arg(group.first));
            for (const QString &w : group.second.mid(0, 10))
                put(rhy, w);
        }
        if (!r.slant.isEmpty()) {
            rhy->addSection(tr("Near"));
            for (const QString &w : r.slant.mid(0, 10))
                put(rhy, w);
        }
        rhy->setEnabled(!rhy->isEmpty());
        menu.addAction(tr("Look Up \"%1\"").arg(word), this, [this, word] { emit lookUpRequested(word); });
        menu.addSeparator();
    }

    QAction *cutAct = menu.addAction(icon("edit-cut"), tr("Cu&t"), this, &QTextEdit::cut);
    QAction *copyAct = menu.addAction(icon("edit-copy"), tr("&Copy"), this, &QTextEdit::copy);
    cutAct->setEnabled(cur.hasSelection());
    copyAct->setEnabled(cur.hasSelection());
    menu.addAction(icon("edit-paste"), tr("&Paste"), this, &QTextEdit::paste);
    menu.addAction(tr("Paste as Plain Text"), this, &Editor::pastePlain);

    const QString href = anchorAt(e->pos());
    if (!href.isEmpty()) {
        menu.addSeparator();
        menu.addAction(tr("Open Link"), this, [this, href] { followLink(href); });
        menu.addAction(tr("Edit Link…"), this, &Editor::editLink);
    }
    const QTextCharFormat sel = cur.hasSelection() && cur.selectionEnd() - cur.selectionStart() == 1
        ? formatAt(cur.selectionStart()) : QTextCharFormat();
    if (sel.objectType() == ObjFigure) {
        menu.addSeparator();
        const int pos = cur.selectionStart();
        QMenu *size = menu.addMenu(tr("Picture Size"));
        const qreal page = availWidth(pos);
        const struct { const char *name; qreal share; } sizes[] = {
            {QT_TR_NOOP("Small"), 0.25}, {QT_TR_NOOP("Medium"), 0.5}, {QT_TR_NOOP("Large"), 0.75}, {QT_TR_NOOP("Full Width"), 1.0}};
        for (const auto &s : sizes) {
            const qreal width = qRound(page * s.share);
            size->addAction(tr(s.name), this, [this, pos, width] { setFigureWidth(pos, width); });
        }
        size->addSeparator();
        size->addAction(tr("Original Size"), this, [this, pos] { setFigureWidth(pos, 0); })->setEnabled(sel.doubleProperty(PWidth) > 0);
        QImage picture;
        m_images.info(sel.stringProperty(PSrc), &picture, nullptr);
        const QString alt = sel.stringProperty(PAlt);
        menu.addAction(tr("Copy Picture"), this, [picture] { QApplication::clipboard()->setImage(picture); })->setEnabled(!picture.isNull());
        menu.addAction(tr("Save Picture As…"), this, [this, picture, alt] { savePicture(this, picture, alt); })->setEnabled(!picture.isNull());
        // Drawn and written on, in a layer of its own over the picture (photo.h): to do, to change, to take off.
        menu.addAction(tr("Draw and Write on Picture…"), this, [this, pos] { drawOnPicture(pos); })->setEnabled(!picture.isNull());
        const QString src = sel.stringProperty(PSrc);
        menu.addAction(tr("Take Off Drawing and Text"), this, [this, pos] { setPictureMarks(pos, PhotoMarks()); })
            ->setEnabled(src.startsWith("asset:") && isDrawnName(src.mid(6)));
    } else if (sel.objectType() == ObjMath) {
        menu.addSeparator();
        menu.addAction(tr("Edit Formula…"), this, [this] { editMath(); });
    } else if (sel.objectType() == ObjValue) {
        menu.addSeparator();
        menu.addAction(tr("Edit Live Value…"), this, [this] { editValue(); });
        menu.addAction(tr("Update Live Values"), this, [this] { refreshValues(); });
    }
    const QTextBlock head = cellHead(cur.block());
    if (head.isValid()) {
        menu.addSeparator();
        menu.addAction(icon("media-playback-start"), tr("Run Cell"), this, [this] { runCell(false); });
        menu.addAction(kindOf(head) == Fold ? tr("Show Code") : tr("Hide Code"), this, &Editor::toggleFold);
        menu.addAction(tr("Clear Output"), this, [this] { clearOutputs(false); });
        menu.addAction(tr("Duplicate Cell"), this, &Editor::duplicateCell);
        menu.addAction(tr("Move Cell Up"), this, [this] { moveCell(-1); });
        menu.addAction(tr("Move Cell Down"), this, [this] { moveCell(1); });
        QString info, code;
        cellSource(head, &info, &code);
        if (!frozenSuffix(langName(info)).isEmpty())
            menu.addAction(tr("Freeze as a File…"), this, &Editor::freeze);
        if (kindOf(cur.block()) == Code && cur.hasSelection() && !variableRead(langName(info), "X").isEmpty())
            menu.addAction(tr("Make It an Environment Variable…"), this, [this] { emit variableRequested(); });
        if (kindOf(cur.block()) == Output)
            menu.addAction(tr("Reverse Log"), this, &Editor::reverseOutput);
    }
    if (cur.currentTable()) {
        menu.addSeparator();
        QMenu *table = menu.addMenu(tr("Table"));
        const QVector<QPair<QString, QString>> ops = {
            {tr("Insert Row Above"), "row-above"}, {tr("Insert Row Below"), "row-below"},
            {tr("Insert Column Left"), "col-left"}, {tr("Insert Column Right"), "col-right"}, {QString(), QString()},
            {tr("Delete Row"), "del-row"}, {tr("Delete Column"), "del-col"}, {tr("Delete Table"), "del-table"}};
        for (const auto &op : ops) {
            if (op.first.isEmpty())
                table->addSeparator();
            else
                table->addAction(op.first, this, [this, op] { tableOp(op.second); });
        }
    }
    {   // a cell that is a function from a learned folder (see relink): the file it is from
        const QTextBlock head = cellHead(at.block());
        QString info, code;
        if (head.isValid())
            cellSource(head, &info, &code);
        const QString from = infoValue(info, QStringLiteral("from"));
        if (!from.isEmpty()) {
            QString name = from.section('#', 0, 0).section('/', -1);
            name.replace('&', "&&");
            menu.addSeparator();
            menu.addAction(tr("Edit the Original (%1) in Jotter").arg(name), this, [this, info] { emit originalRequested(info); });
        }
    }
    QString file;       // a file's name in a cell, or in what one printed: the one the selection ends in, or the one clicked
    int fileLine = 0;
    if (cur.hasSelection()) {
        QTextCursor last(document());
        last.setPosition(cur.selectionEnd());
        file = fileAt(last, &fileLine);
    }
    if (file.isEmpty())
        file = fileAt(at, &fileLine);
    if (!file.isEmpty()) {
        const QFileInfo fi(file);
        const bool folder = fi.isDir();
        QString name = fi.fileName();
        if (name.size() > 40)
            name = name.left(18) + QString::fromUtf8("\xE2\x80\xA6") + name.right(18);
        menu.addSeparator();
        if (isTextFile(file)) {
            name.replace('&', "&&");
            menu.addAction(tr("Load %1 in a Cell").arg(name), this, [this, file, at] {
                setTextCursor(at);
                loadFileCell(file);
            });
            menu.addAction(fileLine > 0 ? tr("Edit %1 in Jotter, at Line %2").arg(name).arg(fileLine) : tr("Edit %1 in Jotter").arg(name), this,
                           [this, file, fileLine] { emit editRequested(file, fileLine); });
        }
        if (isData(file)) {
            menu.addAction(tr("Read %1 into a Data Frame").arg(QString(name).replace('&', "&&")), this, [this, file, at] {
                setTextCursor(at);
                insertDataCell(file);
            });
        }
        menu.addAction(folder ? tr("Open Folder") : tr("Open Containing Folder"), this, [fi, folder] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(folder ? fi.absoluteFilePath() : fi.absolutePath()));
        });
    }
    menu.exec(e->globalPos());
}

// A link: where it leads, opened by what the machine opens such things with.
// One to a line of a file on this machine (file:///home/me/plot.py#L12) is
// that file in a window of Jotter's own, at that line.
void Editor::followLink(const QString &href)
{
    const QUrl url = QUrl::fromUserInput(href, m_store.docDir());
    static const QRegularExpression line(QStringLiteral("^L(\\d+)$"));
    const auto m = line.match(url.fragment());
    if (url.isLocalFile() && m.hasMatch() && isTextFile(url.toLocalFile())) {
        emit editRequested(url.toLocalFile(), m.captured(1).toInt());
        return;
    }
    QDesktopServices::openUrl(url);
}

// ---- clipboard --------------------------------------------------------------

QMimeData *Editor::createMimeDataFromSelection() const
{
    const QTextCursor c = textCursor();
    auto *data = new QMimeData;
    QString plain = c.selection().toPlainText();
    plain.remove(QChar::ObjectReplacementCharacter);
    data->setText(plain);
    const QString markdown = selectionMarkdown(c);
    data->setData(kMime, markdown.toUtf8());                // lossless between Jotter windows
    QTextDocument tmp;                                      // formatted, for other applications
    AssetStore loose;
    jot::loadMarkdown(&tmp, markdown, &loose);
    data->setHtml(bodyHtml(&tmp, loose, false));
    return data;
}

bool Editor::canInsertFromMimeData(const QMimeData *source) const
{
    return source->hasImage() || source->hasUrls() || source->hasFormat(kMime) || QTextEdit::canInsertFromMimeData(source);
}

void Editor::pasteMarkdownText(const QString &markdown, bool importImages, const QString &baseDir)
{
    QTextCursor c = textCursor();
    c.beginEditBlock();
    c.removeSelectedText();
    MarkdownReader reader(c, &m_store, importImages);
    reader.baseDir = baseDir;
    reader.insert(markdown);
    c = reader.cursor();
    c.endEditBlock();
    setTextCursor(c);
}

void Editor::insertFromMimeData(const QMimeData *source)
{
    QTextCursor c = textCursor();
    if (m_kernel->canType() && inRunningOutput(c) && source->hasText()) {
        // into the running cell's input: each line that is ended goes, the last waits for Enter
        QStringList lines = source->text().replace("\r\n", "\n").split('\n');
        m_typed += lines.takeFirst();
        for (const QString &line : qAsConst(lines)) {
            m_kernel->type(m_typed);
            m_typed = line;
        }
        showLive();
        return;
    }
    if (spareCells() != Fine)       // (what is pasted replaces what is selected: not the cells in it)
        c = textCursor();
    if (kindOf(c.block()) == Output && kindOf(document()->findBlock(c.selectionStart())) == Output) {
        paragraphBelow();       // not into what a cell printed (see guardOutput): on a line of its own below the cell
        c = textCursor();
    }
    const Kind kind = kindOf(c.block());
    const bool verbatim = kind == Code || kind == Output || kind == Raw || c.currentTable();
    if (kind != Code && kind != Output && kind != Raw) {
        if (source->hasImage()) {                   // a screenshot on the clipboard
            insertImage(qvariant_cast<QImage>(source->imageData()));
            return;
        }
        bool any = false;
        QStringList documents;
        for (const QUrl &url : source->urls()) {    // files dropped (or copied) from the file manager
            const QString path = url.toLocalFile();
            if (path.isEmpty())
                continue;
            if (!QImageReader::imageFormat(path).isEmpty()) {
                insertImageFile(path);
                any = true;
            } else if (isData(path)) {
                insertDataCell(path);       // a csv, a spreadsheet: read into a data frame
                any = true;
            } else if (isDocument(path)) {
                documents << path;
            }
        }
        if (!documents.isEmpty()) {
            // Whether that means "open it" or "put it here" is the window's call,
            // and not one to make in the middle of a drop.
            QMetaObject::invokeMethod(this, [this, documents] { emit filesDropped(documents); }, Qt::QueuedConnection);
            return;
        }
        if (any)
            return;
    }
    if (verbatim) {
        QString text = source->text();
        text.replace("\r\n", "\n");
        if (c.currentTable())
            text = text.trimmed().replace('\n', ' ');
        c.insertText(text, c.currentTable() ? c.charFormat() : QTextCharFormat());
    } else if (source->hasFormat(kMime)) {
        pasteMarkdownText(QString::fromUtf8(source->data(kMime)), true);
    } else if (source->hasHtml()) {
        // Keep what formatting means (bold, headings, lists, links), drop the styling.
        QTextDocument tmp;
        tmp.setHtml(source->html());
        pasteMarkdownText(MarkdownWriter(&tmp).text(), false);
    } else if (source->hasText()) {
        c.insertText(source->text());
    }
    ensureCursorVisible();
}

// A Markdown (or plain text) file's content, formatted, at the cursor. Its
// pictures come along into this document's folder.
bool Editor::importFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        emit status(tr("Could not read %1: %2").arg(path, file.errorString()));
        return false;
    }
    QString text = QString::fromUtf8(file.readAll()), body;
    splitFrontMatter(text.replace("\r\n", "\n"), &body);
    const Kind kind = kindOf(textCursor().block());
    if (kind == Code || kind == Output || kind == Raw || kind == Fold || textCursor().currentTable())
        paragraphBelow();       // not into the middle of a cell or table
    pasteMarkdownText(body, true, QFileInfo(path).absolutePath());
    ensureCursorVisible();
    emit status(tr("Imported %1").arg(QFileInfo(path).fileName()));
    return true;
}

void Editor::pastePlain()
{
    const QMimeData *data = QApplication::clipboard()->mimeData();
    if (data && data->hasText()) {
        spareCells();
        textCursor().insertText(data->text());
    }
}

void Editor::pasteMarkdown()
{
    const QMimeData *data = QApplication::clipboard()->mimeData();
    if (data && data->hasText()) {
        spareCells();
        pasteMarkdownText(data->text(), true);
    }
}

// ---- painting ---------------------------------------------------------------
// Code bands, output and quote bars and rules are drawn under the text from the
// theme, so they never become part of the document.

QRectF Editor::bandRect(const QTextBlock &first, const QTextBlock &last) const
{
    const QTextDocument *doc = document();
    auto *layout = doc->documentLayout();
    const qreal x0 = doc->documentMargin(), x1 = layout->documentSize().width() - x0;
    const qreal pad = PadV * theme.layoutEm();
    const qreal top = layout->blockBoundingRect(first).top() - pad;
    const qreal bottom = layout->blockBoundingRect(last).bottom() + pad;
    return QRectF(x0, top, x1 - x0, bottom - top).adjusted(0.5, 0.5, -0.5, -0.5);
}

void Editor::tagRects(const QTextBlock &head, QRectF *play, QRectF *label, QRectF *close) const
{
    const QRectF band = bandRect(head, runLast(head));
    const QFontMetricsF fm(theme.uiFont(0.78));
    const QString state = cellState(head);
    QString info, code;
    cellSource(head, &info, &code);
    QString text = cellLabel(info);
    if (!state.isEmpty())
        text = state + QString::fromUtf8("\xE2\x80\xA6");
    const qreal h = fm.height() + 4, w = fm.horizontalAdvance(text) + 12;
    *close = QRectF(band.right() - h - 4, band.top() + 3, h, h);
    *label = QRectF(close->left() - w - 2, close->top(), w, h);
    *play = QRectF(label->left() - h - 2, label->top(), h, h);
}

// Where a cell let go at a point lands: before or after what is there (a whole
// cell, table or list, never inside one), whichever half the point is in.
// -2 for nowhere; `y` is where to draw the line that shows it.
int Editor::dropTarget(const QPoint &viewportPos, qreal *y) const
{
    const QPointF point = docPoint(viewportPos);
    QTextBlock first, last;
    unitBounds(cursorForPosition(viewportPos).block(), &first, &last);
    if (!first.isValid())
        return -2;
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    const QRectF top = layout->blockBoundingRect(first), bottom = layout->blockBoundingRect(last);
    if (point.y() < (top.top() + bottom.bottom()) / 2) {
        *y = top.top();
        return first.position();
    }
    *y = bottom.bottom();
    const QTextBlock after = last.next();
    return after.isValid() ? after.position() : -1;
}

bool Editor::tagAt(const QPoint &viewportPos, QTextBlock *head, int *part) const
{
    // The tag sits in the band's top padding, so the nearest line may be the
    // first code line or the block above it.
    const QPointF point = docPoint(viewportPos);
    const QTextBlock near = cursorForPosition(viewportPos).block();
    for (const QTextBlock &b : {near, near.next(), near.previous()}) {
        if (!b.isValid() || kindOf(b) != Code || tableOf(b))
            continue;
        const QTextBlock first = runFirst(b);
        QRectF playRect, labelRect, closeRect;
        tagRects(first, &playRect, &labelRect, &closeRect);
        QString info, code;
        cellSource(first, &info, &code);
        const bool runnable = Kernel::canRun(info) || !cellState(first).isEmpty();
        if (closeRect.contains(point))
            *part = TagClose;
        else if (runnable && playRect.contains(point))
            *part = TagPlay;
        else if (labelRect.contains(point))
            *part = TagLabel;
        else
            continue;
        *head = first;
        return true;
    }
    return false;
}

void Editor::paintEvent(QPaintEvent *e)
{
    {
        QPainter p(viewport());
        p.setRenderHint(QPainter::Antialiasing);
        const QPointF offset(horizontalScrollBar()->value(), verticalScrollBar()->value());
        p.translate(-offset);
        paintUnder(p, QRectF(e->rect()).translated(offset), e->rect().top());
        paintBoardMarks(p, QRectF(e->rect()).translated(offset), e->rect().top());
    }
    QTextEdit::paintEvent(e);
    if (m_cellDragging && m_dropBefore != -2) {     // where the dragged cell would land
        QPainter p(viewport());
        const qreal y = m_dropY - verticalScrollBar()->value();
        p.setPen(QPen(palette().highlight().color(), 3, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(12, y), QPointF(viewport()->width() - 12, y));
    }
}

void Editor::paintUnder(QPainter &p, const QRectF &clip, int firstVisibleY)
{
    const QTextDocument *doc = document();
    auto *layout = doc->documentLayout();
    const qreal x0 = doc->documentMargin(), x1 = layout->documentSize().width() - x0;
    QTextBlock b = runFirst(cursorForPosition(QPoint(0, firstVisibleY)).block());
    if (b.previous().isValid())
        b = runFirst(b.previous());     // a band's padding reaches above its first line
    while (b.isValid()) {
        const QRectF r = layout->blockBoundingRect(b);
        if (r.top() > clip.bottom() + theme.layoutEm() * 2)
            break;
        const Kind k = kindOf(b);
        if ((k == Code || k == Output || k == Quote) && !tableOf(b)) {
            const QTextBlock first = runFirst(b), last = runLast(b);
            const qreal top = layout->blockBoundingRect(first).top(), bottom = layout->blockBoundingRect(last).bottom();
            if (k == Code) {
                const QRectF band = bandRect(first, last);
                const QString state = cellState(first);
                QPainterPath path;
                path.addRoundedRect(band, 6, 6);
                p.fillPath(path, theme.codeBg);
                p.setPen(QPen(state.isEmpty() ? theme.codeBorder : theme.accent, 1));
                p.drawPath(path);

                QRectF play, label, close;
                tagRects(first, &play, &label, &close);
                QString info, code;
                cellSource(first, &info, &code);
                QString text = cellLabel(info);
                if (!state.isEmpty())
                    text = state + QString::fromUtf8("\xE2\x80\xA6");
                p.fillRect(play.united(close).adjusted(-4, 0, 0, 0), theme.codeBg);     // keep long first lines legible
                p.setFont(theme.uiFont(0.78));
                p.setPen(state.isEmpty() ? theme.muted : theme.accent);
                p.drawText(label, Qt::AlignCenter, text);
                const QPointF cross = close.center();       // the x: delete this cell and what it printed
                const qreal d = close.height() * 0.17;
                p.setPen(QPen(theme.muted, 1.4, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(cross + QPointF(-d, -d), cross + QPointF(d, d));
                p.drawLine(cross + QPointF(-d, d), cross + QPointF(d, -d));
                p.setPen(Qt::NoPen);
                p.setBrush(state.isEmpty() ? theme.muted : theme.accent);
                const QPointF mid = play.center();
                const qreal s = play.height() * 0.22;
                if (state == "running")
                    drawReel(&p, mid, play.height() * 0.4, reelAngle(), theme.accent, theme.codeBg);
                else if (Kernel::canRun(info))
                    p.drawPolygon(QPolygonF({QPointF(mid.x() - s * 0.8, mid.y() - s), QPointF(mid.x() + s, mid.y()),
                                             QPointF(mid.x() - s * 0.8, mid.y() + s)}));
                p.setBrush(Qt::NoBrush);
            } else {
                bool error = false;
                if (k == Output)
                    for (QTextBlock x = first; x.isValid() && x.blockNumber() <= last.blockNumber(); x = x.next())
                        error = error || x.blockFormat().boolProperty(PErr);
                p.fillRect(QRectF(x0 + 1, top, 3, bottom - top), error ? theme.error : theme.rule);
            }
            b = last.next();
            continue;
        }
        if (k == Rule && !tableOf(b)) {
            p.setPen(QPen(theme.rule, 1.5));
            p.drawLine(QPointF(x0, r.center().y()), QPointF(x1, r.center().y()));
        }
        b = b.next();
    }
}

}  // namespace jot
