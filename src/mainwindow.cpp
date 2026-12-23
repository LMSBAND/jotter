#include "mainwindow.h"

#include "claudepanel.h"

#include "editor.h"
#include "exporter.h"
#include "history.h"
#include "markdown.h"
#include "meme.h"
#include "render.h"
#include "storyboard.h"
#include "vault.h"
#include "words.h"

#include <QAbstractItemView>
#include <QAbstractTextDocumentLayout>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QCloseEvent>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QMovie>
#include <memory>
#include <QElapsedTimer>
#include <QThread>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QDockWidget>
#include <QFileDialog>
#include <QFontInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QTextCodec>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QStatusBar>
#include <QStylePainter>
#include <QTableWidget>
#include <QStyleOptionComboBox>
#include <QToolBar>
#include <QPainter>
#include <QToolButton>
#include <QTreeWidget>
#include <QTextBrowser>
#include <QSplitter>
#include <QUrl>
#include <QVBoxLayout>
#include <QVersionNumber>
#include <algorithm>
#include <functional>
#include <cstdio>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <signal.h>
#endif
#ifdef JOTTER_XCB
#include <cstdlib>
#include <xcb/xcb.h>
#endif

namespace jot {

namespace {

const char *kSite = "https://lmsband.github.io/LMS/";       // where the LMS programs are

const char *kPlot = "import numpy as np\n"
                    "import matplotlib.pyplot as plt\n"
                    "\n"
                    "x = np.linspace(0, 10, 200)\n"
                    "plt.plot(x, np.sin(x))\n"
                    "plt.xlabel(\"x\")\n"
                    "plt.ylabel(\"sin(x)\")";

// The parts of a script, in the order the Script menu and the style box list them.
const Kind kParts[] = {Scene, Para, Character, Paren, Dialogue, Transition};

// Whether a cell's questions (sudo's password, yes or no) are brought up in a
// window, until the user says otherwise. On by default on Windows, where a
// cell has no other way at all to be asked anything.
#ifdef Q_OS_WIN
const bool kPromptByDefault = true;
#else
const bool kPromptByDefault = false;
#endif

QString recoveryDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/jotter/recovery";
    QDir().mkpath(dir);
    return dir;
}

// The font box in the toolbar. Its list shows each face in its own letters,
// which takes having them all loaded: that waits until the list is opened.
class FaceBox : public QComboBox
{
public:
    explicit FaceBox(QWidget *parent) : QComboBox(parent)
    {
        for (const Face &face : faces())
            addItem(face.name);
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumContentsLength(11);       // leaves room on the toolbar: a longer name is shortened (see paintEvent)
    }
    void showPopup() override
    {
        if (!itemData(0, Qt::FontRole).isValid()) {
            for (int i = 0; i < count(); ++i)
                setItemData(i, fontOf(faceNamed(itemText(i)), QFontInfo(font()).pointSizeF()), Qt::FontRole);
            view()->setMinimumWidth(view()->sizeHintForColumn(0) + 28);
        }
        QComboBox::showPopup();
    }

protected:
    void paintEvent(QPaintEvent *) override     // as QComboBox paints itself, but a name too long for the box ends in "..."
    {
        QStylePainter painter(this);
        painter.setPen(palette().color(QPalette::Text));
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const QRect field = style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, this);
        option.currentText = fontMetrics().elidedText(option.currentText, Qt::ElideRight, field.width() - 2);
        painter.drawComplexControl(QStyle::CC_ComboBox, option);
        painter.drawControl(QStyle::CE_ComboBoxLabel, option);
    }
};

// A table or column name as SQL wants it: as typed if it is a plain word,
// in double quotes if it has spaces in it or is one of SQL's own words.
QString sqlName(const QString &name)
{
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    static const QStringList words = QString::fromLatin1(
        "abort action add after all alter always analyze and as asc attach autoincrement before begin between by cascade "
        "case cast check collate column commit conflict constraint create cross current current_date current_time "
        "current_timestamp database default deferrable deferred delete desc detach distinct do drop each else end escape "
        "except exclude exclusive exists explain fail filter first following for foreign from full generated glob group "
        "groups having if ignore immediate in index indexed initially inner insert instead intersect into is isnull join "
        "key last left like limit match materialized natural no not nothing notnull null nulls of offset on or order "
        "others outer over partition plan pragma preceding primary query raise range recursive references regexp reindex "
        "release rename replace restrict returning right rollback row rows savepoint select set table temp temporary then "
        "ties to transaction trigger unbounded union unique update using vacuum values view virtual when where window "
        "with without").split(' ');
    static const QSet<QString> reserved(words.begin(), words.end());
    if (plain.match(name).hasMatch() && !reserved.contains(name.toLower()))
        return name;
    return '"' + QString(name).replace('"', "\"\"") + '"';
}

// Run the update helper (data/update_worker.py) while a box says what is going
// on and offers to stop. False if it failed (*why says how) or was stopped
// (*why is empty); otherwise *out is what it printed.
bool runUpdater(QWidget *parent, const QString &python, const QStringList &args, const QString &label, bool percent,
                QByteArray *out, QString *why)
{
    QProgressDialog progress(label, QObject::tr("Cancel"), 0, percent ? 100 : 0, parent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    progress.setValue(0);
    QProcess p;
    p.setProcessEnvironment(pythonEnvironment(python));
    QEventLoop loop;
    QObject::connect(&p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &loop, &QEventLoop::quit);
    QObject::connect(&p, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
    QObject::connect(&progress, &QProgressDialog::canceled, &loop, &QEventLoop::quit);
    QObject::connect(&p, &QProcess::readyReadStandardOutput, &progress, [&] {
        out->append(p.readAllStandardOutput());
        if (percent)
            progress.setValue(qBound(0, out->trimmed().split('\n').last().trimmed().toInt(), 99));
    });
    p.start(python, QStringList{scriptPath("update_worker.py")} + args);
    loop.exec();
    why->clear();
    if (progress.wasCanceled()) {
        p.kill();
        p.waitForFinished(3000);
        return false;
    }
    progress.reset();
    out->append(p.readAllStandardOutput());
    if (p.error() == QProcess::FailedToStart)
        *why = QObject::tr("Could not start Python (%1).").arg(python);
    else if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)
        *why = QString::fromUtf8(p.readAllStandardError()).trimmed().section('\n', -1);
    return why->isEmpty();
}

// Is the process with this id a Jotter that is still running?
bool jotterRuns(const QString &pid)
{
#ifdef Q_OS_WIN
    bool runs = false;
    if (const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid.toULong())) {
        wchar_t name[MAX_PATH];
        DWORD size = MAX_PATH, code = 0;
        runs = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE && QueryFullProcessImageNameW(process, 0, name, &size)
            && QFileInfo(QString::fromWCharArray(name, int(size))).completeBaseName().compare("jotter", Qt::CaseInsensitive) == 0;
        CloseHandle(process);
    }
    return runs;
#elif defined(Q_OS_LINUX)
    QFile comm("/proc/" + pid + "/comm");
    return comm.open(QIODevice::ReadOnly) && comm.readAll().trimmed() == "jotter";
#else
    return pid.toLongLong() > 0 && ::kill(pid_t(pid.toLongLong()), 0) == 0;     // (a Mac has no /proc to read its name from)
#endif
}

// Every window is a process of its own. One that has a file listens under a
// name made from that file's, so that opening the file anywhere else finds it
// (see MainWindow::elsewhere). This is that name.
QString claimName(const QString &path)
{
    const QFileInfo fi(path);
    QString real = fi.canonicalFilePath();      // through links: one file, one name
    if (real.isEmpty()) {                       // a file that is not there yet: its folder is
        const QString dir = QDir(fi.absolutePath()).canonicalPath();
        real = dir.isEmpty() ? fi.absoluteFilePath() : dir + "/" + fi.fileName();
    }
#ifdef Q_OS_WIN
    real = real.toLower();
#endif
    const QString name = "jotter-" + QString::fromLatin1(QCryptographicHash::hash(real.toUtf8(), QCryptographicHash::Sha1).toHex());
#ifdef Q_OS_WIN
    return name;        // a pipe
#else
    static const QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);       // a socket, where only this user's are
    return dir.isEmpty() ? name : dir + "/" + name;
#endif
}

#ifdef JOTTER_XCB
// A window manager gives the focus to a program that asks for it only if the
// user was just doing something in that program, and here they were in another
// one: asked by the window itself, it would do no more than flash the taskbar.
// So it is asked the way a taskbar asks, and that it does.
void activateX11(WId window)
{
    if (QGuiApplication::platformName() != "xcb")
        return;
    int number = 0;
    xcb_connection_t *x = xcb_connect(nullptr, &number);
    if (!xcb_connection_has_error(x)) {
        xcb_screen_iterator_t screen = xcb_setup_roots_iterator(xcb_get_setup(x));
        for (int i = 0; i < number && screen.rem > 1; ++i)
            xcb_screen_next(&screen);
        xcb_intern_atom_reply_t *atom = xcb_intern_atom_reply(x, xcb_intern_atom(x, 0, 18, "_NET_ACTIVE_WINDOW"), nullptr);
        if (atom && screen.rem) {
            xcb_client_message_event_t e = {};
            e.response_type = XCB_CLIENT_MESSAGE;
            e.format = 32;
            e.window = xcb_window_t(window);
            e.type = atom->atom;
            e.data.data32[0] = 2;       // the request comes from a pager
            e.data.data32[1] = XCB_CURRENT_TIME;
            xcb_send_event(x, 0, screen.data->root, XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
                           reinterpret_cast<const char *>(&e));
            xcb_flush(x);
        }
        std::free(atom);
    }
    xcb_disconnect(x);
}
#endif

}  // namespace

MainWindow::MainWindow()
{
    setScheme(m_settings.value("colours").toString());      // (before anything is drawn in its colours)
    m_editor = new Editor(this);
    buildUi();
    applySettings();
    if (!blank().isEmpty())
        m_editor->loadMarkdown(blank());
    restoreGeometry(m_settings.value("geometry").toByteArray());
    if (!m_settings.contains("geometry"))
        resize(1500, 900);      // the page with a list on either side of it

    connect(m_editor->document(), &QTextDocument::modificationChanged, this, &QWidget::setWindowModified);
    connect(m_editor, &QTextEdit::cursorPositionChanged, this, &MainWindow::updateState);
    connect(m_editor, &QTextEdit::currentCharFormatChanged, this, &MainWindow::updateState);
    connect(m_editor, &Editor::cellsChanged, this, &MainWindow::updateState);
    // Claude reads the document from its file: what it is asked about is in it. (A document with no file yet is not asked where to put one.)
    connect(m_editor, &Editor::asked, this, [this] {
        if (!m_path.isEmpty() && m_program.isEmpty() && m_editor->document()->isModified())
            save();
    }, Qt::QueuedConnection);
    connect(m_editor->document(), &QTextDocument::contentsChanged, this, &MainWindow::updateState);     // (Tab in a script changes what a line is)
    connect(m_editor, &Editor::faceChanged, this, &MainWindow::updateFace);
    connect(m_editor, &Editor::status, this, [this](const QString &m) { statusBar()->showMessage(m, 6000); });
    connect(m_editor, &Editor::zoomRequested, this, &MainWindow::zoomBy);
    connect(m_editor, &Editor::filesDropped, this, &MainWindow::dropped);
    connect(m_editor, &Editor::variableRequested, this, [this] { makeVariable(); });
    connect(m_editor, &Editor::editRequested, this, [](const QString &path, int line) {
        QStringList args = {path};
        if (line > 0)
            args << "--line" << QString::number(line);
        QProcess::startDetached(QCoreApplication::applicationFilePath(), args);
    });
    connect(m_editor, &Editor::originalRequested, this, [this](const QString &info) {
        m_recall.load();
        const QString path = m_recall.original(info);
        if (path.isEmpty())
            statusBar()->showMessage(tr("The file this cell is from is not in a folder learned on this machine."), 6000);
        else
            QProcess::startDetached(QCoreApplication::applicationFilePath(), {path});
    });
    connect(m_editor, &Editor::pastEdits, this, &MainWindow::throughSaves);
    connect(m_editor->document(), &QTextDocument::contentsChanged, &m_wordTimer, QOverload<>::of(&QTimer::start));
    connect(m_editor, &QTextEdit::selectionChanged, &m_wordTimer, QOverload<>::of(&QTimer::start));
    m_wordTimer.setSingleShot(true);
    m_wordTimer.setInterval(400);
    connect(&m_wordTimer, &QTimer::timeout, this, &MainWindow::updateWords);
    // Where the cursor's cell was seen before: looked up once the typing or the moving about stops.
    connect(m_editor, &QTextEdit::cursorPositionChanged, &m_seenTimer, QOverload<>::of(&QTimer::start));
    connect(m_editor->document(), &QTextDocument::contentsChanged, &m_seenTimer, QOverload<>::of(&QTimer::start));
    m_seenTimer.setSingleShot(true);
    m_seenTimer.setInterval(500);
    connect(&m_seenTimer, &QTimer::timeout, this, &MainWindow::updateSeen);
    m_recoveryTimer.setInterval(30000);
    connect(&m_recoveryTimer, &QTimer::timeout, this, &MainWindow::writeRecovery);
    m_recoveryTimer.start();

    updateTitle();
    updateState();
    updateFace();
    updateWords();
    m_editor->setFocus();
    if (m_settings.value("libraryCheck", true).toBool() && !QStandardPaths::isTestModeEnabled())    // (the tests do not ask the network)
        QTimer::singleShot(2500, this, &MainWindow::checkLibraries);
}

MainWindow::~MainWindow()
{
    if (m_libraryLister) {      // still asking Python what it has, and nobody is left to tell
        m_libraryLister->disconnect(this);
        m_libraryLister->kill();
        m_libraryLister->waitForFinished(1000);
    }
    if (m_libraryChecker) {
        m_libraryChecker->disconnect(this);
        m_libraryChecker->kill();
        m_libraryChecker->waitForFinished(1000);
    }
    if (m_libraryUpdater) {     // pip, half way through putting a library in place: it is let finish
        m_libraryUpdater->disconnect(this);
        m_libraryUpdater->waitForFinished(120000);
    }
}

// ---- menus and toolbar --------------------------------------------------------

// The colours offered for text and for highlighting it. (A dark page shows
// them lighter, or a highlight darker: see Renderer.)
struct Ink { const char *name; const char *hex; };
static const Ink kTextInks[] = {{QT_TR_NOOP("Red"), "#c0392b"}, {QT_TR_NOOP("Orange"), "#d35400"}, {QT_TR_NOOP("Green"), "#1e8449"},
                                {QT_TR_NOOP("Blue"), "#1f5fbf"}, {QT_TR_NOOP("Purple"), "#7d3c98"}, {QT_TR_NOOP("Grey"), "#7f8c8d"}};
static const Ink kMarkInks[] = {{QT_TR_NOOP("Yellow"), "#fff3a3"}, {QT_TR_NOOP("Green"), "#c8f7c5"}, {QT_TR_NOOP("Blue"), "#cfe8ff"},
                                {QT_TR_NOOP("Pink"), "#ffd6e7"}, {QT_TR_NOOP("Orange"), "#ffe0b8"}};

// A small picture of a colour: an "A" over a bar of it (text), or a patch of it (highlight).
static QIcon swatch(const QColor &color, bool letter)
{
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor text = QGuiApplication::palette().color(QPalette::WindowText);
    if (letter) {
        QFont f = QGuiApplication::font();
        f.setPixelSize(11);
        f.setBold(true);
        p.setFont(f);
        p.setPen(text);
        p.drawText(QRectF(0, 0, 16, 12), Qt::AlignCenter, QStringLiteral("A"));
        p.fillRect(QRectF(2, 12.5, 12, 2.5), color.isValid() ? color : text);
    } else {
        p.setPen(QPen(text, 0.8));
        p.setBrush(color.isValid() ? QBrush(color) : QBrush(Qt::NoBrush));
        p.drawRoundedRect(QRectF(2.5, 2.5, 11, 11), 2, 2);
        if (!color.isValid())
            p.drawLine(QPointF(4, 12), QPointF(12, 4));
    }
    return QIcon(pm);
}

namespace {

// Keeps a widget in the top right corner of another, over what is in it.
class Corner : public QObject
{
public:
    Corner(QWidget *widget, QWidget *over) : QObject(widget), m_widget(widget), m_over(over)
    {
        widget->setParent(over);
        over->installEventFilter(this);
        place();
        widget->show();
        widget->raise();
    }

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (o == m_over && e->type() == QEvent::Resize)
            place();
        return QObject::eventFilter(o, e);
    }

private:
    void place() { m_widget->move(m_over->width() - m_widget->width() - 26, 8); m_widget->raise(); }
    QWidget *m_widget, *m_over;
};

}  // namespace

namespace {

// A label at the foot of the window that can be clicked.
class Pressable : public QLabel
{
public:
    Pressable(QWidget *parent, std::function<void()> pressed) : QLabel(parent), m_pressed(std::move(pressed)) {}

protected:
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()))
            m_pressed();
    }

private:
    std::function<void()> m_pressed;
};

}  // namespace

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *column = new QVBoxLayout(central);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(m_editor, 1);
    setCentralWidget(central);

    // find bar
    m_findBar = new QWidget(central);
    m_findBar->setObjectName("findBar");
    m_findBar->setAttribute(Qt::WA_StyledBackground);
    auto *row = new QHBoxLayout(m_findBar);
    row->setContentsMargins(8, 4, 8, 4);
    m_find = new QLineEdit(m_findBar);
    m_find->setPlaceholderText(tr("Find"));
    m_find->setClearButtonEnabled(true);
    m_replace = new QLineEdit(m_findBar);
    m_replace->setPlaceholderText(tr("Replace with"));
    auto button = [this, row](const QString &iconName, const QString &text, const QString &tip, auto slot) {
        auto *b = new QToolButton(m_findBar);
        const QIcon picture = icon(iconName);
        if (picture.isNull())
            b->setText(text);
        else
            b->setIcon(picture);
        b->setProperty("iconName", iconName);       // (to be drawn again in another scheme's colour: see setColours)
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, slot);
        row->addWidget(b);
        return b;
    };
    row->addWidget(m_find, 2);
    button("go-up", tr("Previous"), tr("Previous match (Shift+Enter)"), [this] { find(true); });
    button("go-down", tr("Next"), tr("Next match (Enter)"), [this] { find(false); });
    row->addSpacing(12);
    row->addWidget(m_replace, 2);
    button(QString(), tr("Replace"), tr("Replace this match"), [this] { replaceOne(); });
    button(QString(), tr("All"), tr("Replace every match"), [this] { replaceAll(); });
    row->addStretch(1);
    button("window-close", tr("Close"), tr("Close (Esc)"), [this] {
        m_findBar->hide();
        m_editor->setFocus();
    });
    column->addWidget(m_findBar);
    m_findBar->hide();
    connect(m_find, &QLineEdit::returnPressed, this, [this] { find(false); });
    connect(m_replace, &QLineEdit::returnPressed, this, [this] { replaceOne(); });
    auto *prev = new QShortcut(QKeySequence(Qt::SHIFT + Qt::Key_Return), m_find, nullptr, nullptr, Qt::WidgetShortcut);
    connect(prev, &QShortcut::activated, this, [this] { find(true); });
    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), m_findBar, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(esc, &QShortcut::activated, this, [this] {
        m_findBar->hide();
        m_editor->setFocus();
    });

    // One helper for every menu entry: text, icon, shortcut, what it does.
    auto add = [this](QMenu *menu, const QString &text, const QString &iconName, const QKeySequence &key, auto slot) {
        QAction *a = menu->addAction(icon(iconName), text);
        a->setProperty("iconName", iconName);
        if (!key.isEmpty())
            a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    Editor *ed = m_editor;

    QMenu *file = menuBar()->addMenu(tr("&File"));
    add(file, tr("&New Window"), "window-new", QKeySequence::New, [this] { newWindow(); });
    add(file, tr("&Open…"), "document-open", QKeySequence::Open, [this] { openDialog(); });
    m_recent = file->addMenu(icon("document-open-recent"), tr("Open &Recent"));
    m_recent->menuAction()->setProperty("iconName", "document-open-recent");
    connect(m_recent, &QMenu::aboutToShow, this, &MainWindow::fillRecent);
    add(file, tr("&Import…"), "document-import", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_O), [this] { importDialog(); });
    QAction *reload = add(file, tr("Re&load from Disk"), "view-refresh", QKeySequence(Qt::Key_F5), [this] { this->reload(); });
    reload->setToolTip(tr("Reload from disk: the document as its file is now (F5)"));
    file->addSeparator();
    add(file, tr("&Save"), "document-save", QKeySequence::Save, [this] { save(); });
    add(file, tr("Save &As…"), "document-save-as", QKeySequence::SaveAs, [this] { saveAs(); });
    file->addSeparator();
    add(file, tr("Export as &PDF…"), "application-pdf", QKeySequence(Qt::CTRL + Qt::Key_P), [this] { exportPdf(); });
    add(file, tr("Export as &HTML…"), "text-html", QKeySequence(), [this] { exportHtml(); });
    file->addSeparator();
    add(file, tr("&Close"), "window-close", QKeySequence::Close, [this] { close(); });

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    add(edit, tr("&Undo"), "edit-undo", QKeySequence::Undo, [ed] { ed->undoStep(); });
    add(edit, tr("&Redo"), "edit-redo", QKeySequence::Redo, [ed] { ed->redoStep(); });
    edit->addSeparator();
    add(edit, tr("Cu&t"), "edit-cut", QKeySequence::Cut, [ed] { ed->cut(); });
    add(edit, tr("&Copy"), "edit-copy", QKeySequence::Copy, [ed] { ed->copy(); });
    add(edit, tr("&Paste"), "edit-paste", QKeySequence::Paste, [ed] { ed->paste(); });
    add(edit, tr("Paste as P&lain Text"), QString(), QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_V), [ed] { ed->pastePlain(); });
    add(edit, tr("Paste &Markdown"), QString(), QKeySequence(Qt::CTRL + Qt::ALT + Qt::Key_V), [ed] { ed->pasteMarkdown(); });
    add(edit, tr("Select &All"), "edit-select-all", QKeySequence::SelectAll, [ed] { ed->selectAll(); });
    edit->addSeparator();
    add(edit, tr("&Find…"), "edit-find", QKeySequence::Find, [this] { showFind(false); });
    add(edit, tr("R&eplace…"), "edit-find-replace", QKeySequence(Qt::CTRL + Qt::Key_H), [this] { showFind(true); });

    QMenu *insert = menuBar()->addMenu(tr("&Insert"));
    QAction *cell = add(insert, tr("&Code Cell"), "code-context", QKeySequence(Qt::CTRL + Qt::ALT + Qt::Key_C), [ed] { ed->insertCell(); });
    // A cell that is put to Claude Code, which answers under it (see Kernel::claudeMode).
    add(insert, tr("Cl&aude Cell"), QString(), QKeySequence(Qt::CTRL + Qt::ALT + Qt::Key_A), [ed] { ed->insertCell(QString(), "claude"); });
    QAction *plot = add(insert, tr("&Plot"), "office-chart-line", QKeySequence(Qt::CTRL + Qt::ALT + Qt::Key_P), [this] { insertPlot(); });
    QAction *picture = add(insert, tr("P&icture…"), "insert-image", QKeySequence(), [this] { insertPicture(); });
    // One or several, from a camera or a phone: each upright and at a size a document has use for (photo.h).
    add(insert, tr("P&hoto…"), "insert-image", QKeySequence(), [this] { insertPhoto(); });
    add(insert, tr("&Meme…"), "insert-image", QKeySequence(Qt::CTRL + Qt::ALT + Qt::Key_M), [this] { insertMeme(); });
    // A csv or a spreadsheet, read into a data frame by a cell (dropped on the page, a file does the same).
    add(insert, tr("&Data File…"), QString(), QKeySequence(), [this] {
        const QString dir = m_path.isEmpty() ? QDir::homePath() : QFileInfo(m_path).absolutePath();
        const QString path = QFileDialog::getOpenFileName(this, tr("Read a Data File into a Data Frame"), dir,
                                                          tr("Data (*.csv *.tsv *.tab *.xlsx *.xls *.xlsm);;All files (*)"));
        if (!path.isEmpty())
            m_editor->insertDataCell(path);
    });
    QAction *table = add(insert, tr("&Table…"), "insert-table", QKeySequence(), [this] { insertTable(); });
    QAction *formula = add(insert, tr("&Formula…"), "insert-math-expression", QKeySequence(Qt::CTRL + Qt::Key_M), [ed] { ed->editMath(); });
    add(insert, tr("Live &Value…"), QString(), QKeySequence(), [ed] { ed->editValue(); });
    QAction *link = add(insert, tr("&Link…"), "insert-link", QKeySequence(Qt::CTRL + Qt::Key_K), [ed] { ed->editLink(); });
    add(insert, tr("&Database…"), "server-database", QKeySequence(), [this] { insertDatabase(); });
    add(insert, tr("Horizontal &Rule"), "insert-horizontal-rule", QKeySequence(), [ed] { ed->insertRule(); });
    add(insert, tr("&Storyboard Frame"), QString(), QKeySequence(Qt::CTRL + Qt::ALT + Qt::Key_F), [this] { addFrame(); });
    insert->addSeparator();
    add(insert, tr("Paragraph &Below"), QString(), QKeySequence(Qt::ALT + Qt::Key_Return), [ed] { ed->paragraphBelow(); });

    QMenu *format = menuBar()->addMenu(tr("F&ormat"));
    m_faces = format->addMenu(icon("preferences-desktop-font"), tr("&Font"));
    m_faces->menuAction()->setProperty("iconName", "preferences-desktop-font");
    auto *faceGroup = new QActionGroup(this);
    for (const Face &face : faces()) {
        QAction *a = add(m_faces, face.name, QString(), QKeySequence(), [this, name = face.name] { pickFace(name); });
        a->setData(face.name);
        a->setCheckable(true);
        faceGroup->addAction(a);
    }
    connect(m_faces, &QMenu::aboutToShow, this, [this] {        // each in its own letters, as in the toolbar's list
        for (QAction *a : m_faces->actions())
            a->setFont(fontOf(faceNamed(a->data().toString()), QFontInfo(m_faces->font()).pointSizeF()));
    });
    format->addSeparator();
    add(format, tr("Body &Text"), QString(), QKeySequence(Qt::CTRL + Qt::ALT + Qt::Key_0), [ed] { ed->setBlockKind(Para); });
    for (int level = 1; level <= 3; ++level)
        add(format, tr("Heading &%1").arg(level), QString(), QKeySequence(Qt::CTRL + Qt::ALT + (Qt::Key_0 + level)),
            [ed, level] { ed->setBlockKind(Heading, level); });
    QAction *quote = m_quote = add(format, tr("&Quote"), "format-text-blockquote", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_Q), [ed] { ed->setBlockKind(Quote); });
    add(format, tr("&Code Block"), "format-text-code", QKeySequence(), [ed] { ed->setBlockKind(Code); });
    format->addSeparator();
    m_bold = add(format, tr("&Bold"), "format-text-bold", QKeySequence::Bold, [ed] { ed->toggleStyle(Bold); });
    m_italic = add(format, tr("&Italic"), "format-text-italic", QKeySequence::Italic, [ed] { ed->toggleStyle(Italic); });
    m_underline = add(format, tr("&Underline"), "format-text-underline", QKeySequence::Underline, [ed] { ed->toggleStyle(Underline); });
    m_strike = add(format, tr("&Strikethrough"), "format-text-strikethrough", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_X), [ed] { ed->toggleStyle(Strike); });
    m_code = add(format, tr("Inline C&ode"), "format-text-code", QKeySequence(Qt::CTRL + Qt::Key_E), [ed] { ed->toggleStyle(CodeSpan); });
    format->addSeparator();
    m_bullets = add(format, tr("Bulleted &List"), "format-list-unordered", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_8), [ed] { ed->toggleList(false); });
    m_numbers = add(format, tr("&Numbered List"), "format-list-ordered", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_7), [ed] { ed->toggleList(true); });
    m_checks = add(format, tr("Chec&klist"), "checkbox", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_9), [ed] { ed->toggleList(false, true); });
    for (int mark = 0; mark < 2; ++mark) {
        QMenu *inks = m_inks[mark] = format->addMenu(swatch(QColor(mark ? kMarkInks[0].hex : kTextInks[0].hex), !mark),
                                                     mark ? tr("&Highlight") : tr("Text Co&lour"));
        add(inks, mark ? tr("None") : tr("Automatic"), QString(), QKeySequence(), [ed, mark] { ed->setInk(mark, QString()); })
            ->setIcon(swatch(QColor(), !mark));
        for (const Ink &ink : mark ? QVector<Ink>(std::begin(kMarkInks), std::end(kMarkInks))
                                   : QVector<Ink>(std::begin(kTextInks), std::end(kTextInks))) {
            const QString hex = QString::fromLatin1(ink.hex);
            add(inks, tr(ink.name), QString(), QKeySequence(), [ed, mark, hex] { ed->setInk(mark, hex); })->setIcon(swatch(QColor(hex), !mark));
        }
        inks->addSeparator();
        add(inks, tr("More Colours…"), QString(), QKeySequence(), [this, ed, mark] {
            const QString now = ed->currentInk(mark);
            const QColor picked = QColorDialog::getColor(now.isEmpty() ? QColor(mark ? kMarkInks[0].hex : kTextInks[0].hex) : QColor(now), this,
                                                         mark ? tr("Highlight") : tr("Text Colour"));
            if (picked.isValid())
                ed->setInk(mark, picked.name());
        });
    }
    format->addSeparator();
    {
        const struct { const char *text; const char *icon; int key; int align; } aligns[] = {
            {QT_TR_NOOP("Align &Left"), "format-justify-left", Qt::Key_L, int(Qt::AlignLeft)},
            {QT_TR_NOOP("&Centre"), "format-justify-center", Qt::Key_E, int(Qt::AlignHCenter)},
            {QT_TR_NOOP("Align &Right"), "format-justify-right", Qt::Key_R, int(Qt::AlignRight)},
            {QT_TR_NOOP("&Justify"), "format-justify-fill", Qt::Key_J, int(Qt::AlignJustify)}};
        auto *group = new QActionGroup(this);
        for (int i = 0; i < 4; ++i) {
            const int align = aligns[i].align;
            m_aligns[i] = add(format, tr(aligns[i].text), aligns[i].icon, QKeySequence(Qt::CTRL + Qt::SHIFT + aligns[i].key),
                              [ed, align] { ed->alignParagraphs(align); });
            m_aligns[i]->setCheckable(true);
            group->addAction(m_aligns[i]);
        }
    }
    format->addSeparator();
    add(format, tr("Clea&r Formatting"), "edit-clear", QKeySequence(Qt::CTRL + Qt::Key_Backslash), [ed] { ed->clearFormatting(); });
    for (QAction *a : {m_bold, m_italic, m_underline, m_strike, m_code, m_bullets, m_numbers, m_checks})
        a->setCheckable(true);

    // A screenplay: the document as one, and what the line the cursor is on is in it.
    m_script = menuBar()->addMenu(tr("&Script"));
    m_scriptMode = add(m_script, tr("Script &Mode"), QString(), QKeySequence(), [this](bool on) {
        m_editor->setScript(on);
        m_editor->setFocus();
    });
    m_scriptMode->setCheckable(true);
    m_script->addSeparator();
    const QStringList parts = {tr("&Scene Heading"), tr("&Action"), tr("&Character"), tr("&Parenthetical"), tr("&Dialogue"), tr("&Transition")};
    for (int i = 0; i < parts.size(); ++i)
        add(m_script, parts[i], QString(), QKeySequence(Qt::CTRL + (Qt::Key_1 + i)), [this, i] { setPart(i); });

    QMenu *cells = menuBar()->addMenu(tr("&Cell"));
    QAction *run = add(cells, tr("&Run"), "media-playback-start", QKeySequence(Qt::CTRL + Qt::Key_Return), [ed] { ed->runCell(false); });
    add(cells, tr("Run and &Move On"), QString(), QKeySequence(Qt::SHIFT + Qt::Key_Return), [ed] { ed->runCell(true); });
    QAction *runAll = add(cells, tr("Run &All"), "media-seek-forward", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_Return), [ed] { ed->runAll(); });
    m_stop = add(cells, tr("&Stop"), "media-playback-stop", QKeySequence(Qt::CTRL + Qt::Key_Period), [ed] { ed->interrupt(); });
    QAction *restart = add(cells, tr("Restart &Python"), "view-refresh", QKeySequence(), [ed] { ed->restartKernel(); });
    cells->addSeparator();
    add(cells, tr("&Hide / Show Code"), "view-hidden", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_H), [ed] { ed->toggleFold(); });
    m_hideAll = add(cells, tr("Hide All Code"), "view-hidden", QKeySequence(), [this] {
        m_editor->foldAll(m_editor->hasVisibleCode());      // anything showing: hide it all; otherwise bring it back
        updateHideAll();
    });
    add(cells, tr("&Duplicate Cell"), "edit-copy", QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_D), [ed] { ed->duplicateCell(); });
    add(cells, tr("Move Cell &Up"), "go-up", QKeySequence(Qt::ALT + Qt::Key_Up), [ed] { ed->moveCell(-1); });
    add(cells, tr("Move Cell Do&wn"), "go-down", QKeySequence(Qt::ALT + Qt::Key_Down), [ed] { ed->moveCell(1); });
    cells->addSeparator();
    add(cells, tr("Update &Live Values"), QString(), QKeySequence(), [ed] { ed->refreshValues(); });
    add(cells, tr("&Clear Output"), QString(), QKeySequence(), [ed] { ed->clearOutputs(false); });
    add(cells, tr("Clear All &Outputs"), QString(), QKeySequence(), [ed] { ed->clearOutputs(true); });
    cells->addSeparator();
    add(cells, tr("&Freeze as a File…"), QString(), QKeySequence(), [ed] { ed->freeze(); });
    cells->addSeparator();
    add(cells, tr("Environment &Variables…"), QString(), QKeySequence(), [this] { editEnvironment(); });
    add(cells, tr("Make the Selection an &Environment Variable…"), QString(), QKeySequence(), [this] { makeVariable(); });
    cells->addSeparator();
    // Code Jotter has seen before, and where (recall.h). Folders are learned when asked, never on their own.
    QMenu *seen = cells->addMenu(tr("Seen &Before"));
    add(seen, tr("&Learn a Folder…"), QString(), QKeySequence(), [this] {
        const QString from = m_path.isEmpty() ? QDir::homePath() : QFileInfo(m_path).absolutePath();
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Learn a Folder"), from);
        if (!folder.isEmpty())
            learnFolder(folder);
    });
    add(seen, tr("Learn Them &Again"), QString(), QKeySequence(), [this] { learnAgain(); });
    m_forget = seen->addMenu(tr("&Forget a Folder"));
    connect(m_forget, &QMenu::aboutToShow, this, &MainWindow::fillForget);
    // What a folder has more than once: a document that lists it.
    m_twice = seen->addMenu(tr("What Is There &Twice"));
    connect(m_twice, &QMenu::aboutToShow, this, &MainWindow::fillTwice);
    seen->addSeparator();
    // A cell that was seen can be the function itself instead of a copy of it: it follows the file.
    add(seen, tr("&Use the Original"), QString(), QKeySequence(), [this] { linkCell(); });
    add(seen, tr("U&nlink the Cell"), QString(), QKeySequence(), [this] { unlinkCell(); });
    add(seen, tr("U&pdate Linked Cells"), QString(), QKeySequence(), [this] { relink(true); });
    seen->addSeparator();
    m_seenOn = add(seen, tr("&Say Where a Cell Was Seen"), QString(), QKeySequence(), [this](bool on) {
        m_settings.setValue("seen", on);
        updateSeen();
    });
    m_seenOn->setCheckable(true);
    m_seenOn->setChecked(m_settings.value("seen", true).toBool());
    // Whenever the window comes forward, the files of the learned folders that have changed are read again.
    m_freshOn = add(seen, tr("&Keep Learned Folders As They Are Now"), QString(), QKeySequence(), [this](bool on) {
        m_settings.setValue("seenFresh", on);
        if (on)
            freshen();
    });
    m_freshOn->setCheckable(true);
    m_freshOn->setChecked(m_settings.value("seenFresh", true).toBool());

    // What Claude may do from a claude cell, where nobody is asked: the user's own choice, kept on this machine.
    QMenu *claude = cells->addMenu(tr("Clau&de Cells"));
    auto *mayDo = new QActionGroup(this);
    const QString mode = m_settings.value("claudeMode").toString();
    const QVector<QPair<QString, QString>> choices = {{tr("May &Look: what needs permission is refused"), QString()},
                                                      {tr("May &Change Files"), QStringLiteral("acceptEdits")},
                                                      {tr("&Decides What Is Safe (auto mode)"), QStringLiteral("auto")}};
    for (const QPair<QString, QString> &choice : choices) {
        const QString text = choice.first, v = choice.second;
        QAction *a = add(claude, text, QString(), QKeySequence(), [this, v](bool) {
            m_settings.setValue("claudeMode", v);
            m_editor->kernel()->claudeMode = v;
        });
        a->setCheckable(true);
        a->setChecked(v == mode);
        a->setObjectName("claudeMode-" + (v.isEmpty() ? QStringLiteral("look") : v));
        mayDo->addAction(a);
    }
    if (!mayDo->checkedAction())
        mayDo->actions().first()->setChecked(true);

    QMenu *view = menuBar()->addMenu(tr("&View"));
    m_dark = add(view, tr("&Dark Paper"), QString(), QKeySequence(), [this](bool on) {
        m_settings.setValue("dark", on);
        applySettings();
    });
    m_dark->setCheckable(true);
    m_spell = add(view, tr("Check &Spelling"), "tools-check-spelling", QKeySequence(), [this](bool on) {
        m_settings.setValue("spell", on);
        applySettings();
    });
    m_spell->setCheckable(true);
    // The colours around the page: the LMS programs' own, or another scheme.
    QMenu *colours = view->addMenu(tr("&Colours"));
    auto *colourGroup = new QActionGroup(this);
    for (const Scheme &each : schemes()) {
        const QString name = each.name;
        QAction *a = colours->addAction(name);
        a->setObjectName("colours-" + name);
        a->setCheckable(true);
        a->setChecked(name == scheme().name);
        colourGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, name] { setColours(name); });
    }
    QAction *shortcuts = view->addAction(QString());        // the list down the left side (set up below)
    QAction *libraries = view->addAction(QString());        // ...and the one down the right
    // Claude in a window of its own: it works on the document from there, and what is said stays out of the document.
    QAction *claudeShown = view->addAction(tr("&Claude"));
    claudeShown->setCheckable(true);
    claudeShown->setShortcut(QKeySequence(Qt::CTRL + Qt::SHIFT + Qt::Key_A));
    m_claude = new QDockWidget(tr("Claude"), this);
    m_claude->setObjectName("claude");
    m_claude->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    m_claude->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    m_claudePanel = new ClaudePanel(m_claude);
    m_claude->setWidget(m_claudePanel);
    addDockWidget(Qt::RightDockWidgetArea, m_claude);
    m_claude->setFloating(true);            // a window of its own to begin with; dragged to a side, it stays there
    m_claude->resize(460, 560);
    m_claude->hide();
    connect(claudeShown, &QAction::triggered, this, [this](bool on) {
        m_claude->setVisible(on);
        if (on) {
            m_claude->raise();
            m_claude->activateWindow();
            m_claudePanel->typeIn();
        }
    });
    connect(m_claude, &QDockWidget::visibilityChanged, claudeShown, [this, claudeShown] { claudeShown->setChecked(!m_claude->isHidden()); });
    connect(m_claudePanel, &ClaudePanel::asking, this, [this](const QString &text) {
        // (as for a claude cell: it reads the document from its file)
        if (!m_path.isEmpty() && m_program.isEmpty() && m_editor->document()->isModified())
            save();
        Kernel *own = m_claudePanel->kernel();
        own->page = m_editor->kernel()->page;
        own->claudeMode = m_editor->kernel()->claudeMode;
        m_editor->askingOutside(true);
        const AssetStore &store = m_editor->store();
        m_claudePanel->ask(text, store.docPath, store.docPath.isEmpty() ? QDir::homePath() : store.docDir(), store.writeDir());
    });
    connect(m_claudePanel, &ClaudePanel::done, this, [this] { m_editor->askingOutside(false); });
    // The heckler in that window's corner (heckler.h): off until it is turned on there, and remembered. It
    // hears what a claude cell of the document is asked and answers as well.
    m_claudePanel->setHeckler(m_settings.value("heckler", false).toBool(), m_settings.value("hecklerModel", "haiku").toString());
    connect(m_claudePanel, &ClaudePanel::hecklerChanged, this, [this](bool on, const QString &model) {
        m_settings.setValue("heckler", on);
        m_settings.setValue("hecklerModel", model);
    });
    connect(m_editor, &Editor::answered, m_claudePanel, [this](const QString &asked, const QVector<Kernel::Item> &items) {
        m_claudePanel->heard(asked, items, m_editor->store().docPath);
    });
    connect(m_claudePanel, &ClaudePanel::sidelinesWanted, this, [this] { openSidelines(); });
    // What the curiosity searches of the repos wrote since it was last shown (~/curiosity/curiosity.md,
    // or the file "ideas" in the settings names): listed in Claude's window as Jotter starts.
    if (!QStandardPaths::isTestModeEnabled())
        QTimer::singleShot(0, this, [this] {
            QFile file(m_settings.value("ideas", QDir::homePath() + "/curiosity/curiosity.md").toString());
            if (!file.open(QIODevice::ReadOnly))
                return;
            const QStringList all = ClaudePanel::ideas(QString::fromUtf8(file.readAll()));
            int seen = m_settings.value("ideasSeen", 0).toInt();
            if (seen > all.size())
                seen = 0;       // (the file was started again)
            if (seen == all.size())
                return;
            m_settings.setValue("ideasSeen", all.size());
            m_settings.sync();
            m_claudePanel->note(tr("New from the curiosity searches (%1):").arg(all.size() - seen) + "\n\n" + all.mid(seen).join("\n\n"));
            m_claude->show();
        });
    QAction *folders = view->addAction(QString());          // ...and the learned folders, down the left as well
    QAction *wordsShown = view->addAction(QString());       // ...and the thesaurus and rhymes, down the right
    wordsShown->setShortcut(QKeySequence(Qt::SHIFT + Qt::Key_F7));
    // Asking pip what is out of date asks the network: it can be left to the Libraries list's right-click menu.
    QAction *newer = add(view, tr("Look for &Newer Libraries at Start"), QString(), QKeySequence(), [this](bool on) {
        m_settings.setValue("libraryCheck", on);
    });
    newer->setCheckable(true);
    newer->setChecked(m_settings.value("libraryCheck", true).toBool());
    view->addSeparator();
    add(view, tr("Zoom &In"), "zoom-in", QKeySequence(), [this] { zoomBy(1); })
        ->setShortcuts({QKeySequence(Qt::CTRL + Qt::Key_Equal), QKeySequence(Qt::CTRL + Qt::Key_Plus)});
    add(view, tr("Zoom &Out"), "zoom-out", QKeySequence(Qt::CTRL + Qt::Key_Minus), [this] { zoomBy(-1); });
    add(view, tr("&Actual Size"), "zoom-original", QKeySequence(Qt::CTRL + Qt::Key_0), [this] { zoomBy(0); });

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    add(help, tr("&Welcome Tour"), QString(), QKeySequence(), [this] { welcome(true); });
    add(help, tr("Check for &Updates…"), QString(), QKeySequence(), [this] { checkForUpdates(); });

    // Editing shortcuts belong to the page: Shift+Enter in the find box must not run a cell.
    for (QMenu *menu : {insert, format, m_script, cells}) {
        for (QAction *a : menu->actions()) {
            a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            m_editor->addAction(a);
        }
    }

    // Around the page, the colours of the LMS programs; and in the top right
    // corner their shakebot, which leads to where the others are.
    setStyleSheet(chrome());
    auto *bot = new QPushButton(this);
    bot->setObjectName("lms");
    bot->setFlat(true);
    bot->setCursor(Qt::PointingHandCursor);
    bot->setFocusPolicy(Qt::NoFocus);
    bot->setToolTip(tr("LMS - lmsband.github.io/LMS"));
    bot->setStyleSheet("background: transparent; border: none; padding: 0;");
    bot->setFixedSize(40, 40);
    auto *botPicture = new QLabel(bot);
    auto *movie = new QMovie(":/shakebot.gif", QByteArray(), this);
    movie->setScaledSize(QSize(40, 40));
    botPicture->setMovie(movie);
    botPicture->setGeometry(0, 0, 40, 40);
    botPicture->setAttribute(Qt::WA_TransparentForMouseEvents);
    botPicture->setStyleSheet("background: transparent;");
    movie->start();
    connect(bot, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kSite))); });
    // NOTICE beside it, a button like the menus are (as at the top of Bridge
    // Burner). A Mac's menus are not in the window: there the shakebot's corner
    // is the one over the page's desk, and NOTICE is at the foot.
    m_noticeButton = new QPushButton(tr("Notice"), this);
    m_noticeButton->setObjectName("notice");
    m_noticeButton->setFocusPolicy(Qt::NoFocus);
    m_noticeButton->setCursor(Qt::PointingHandCursor);
    connect(m_noticeButton, &QPushButton::clicked, this, &MainWindow::showNotice);
    if (!menuBar()->isNativeMenuBar()) {
        auto *corner = new QWidget(menuBar());
        corner->setStyleSheet("background: transparent;");
        auto *row = new QHBoxLayout(corner);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(12);
        row->addWidget(m_noticeButton);
        row->addWidget(bot);
        menuBar()->setCornerWidget(corner, Qt::TopRightCorner);
    }
    else
        new Corner(bot, centralWidget());

    // toolbar: the things reached for while writing
    QToolBar *bar = addToolBar(tr("Tools"));
    bar->setObjectName("tools");
    bar->setMovable(false);
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_style = new QComboBox(bar);
    m_style->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_style->setToolTip(tr("Paragraph style"));
    m_style->setFocusPolicy(Qt::NoFocus);
    connect(m_style, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
        if (m_editor->isScript())
            setPart(i);
        else if (i == 0)
            m_editor->setBlockKind(Para);
        else if (i <= 3)
            m_editor->setBlockKind(Heading, i);
        else if (m_editor->currentKind() != (i == 4 ? Quote : Code))
            m_editor->setBlockKind(i == 4 ? Quote : Code);
        m_editor->setFocus();
    });
    bar->addWidget(m_style);
    m_face = new FaceBox(bar);
    m_face->setToolTip(tr("Font of the whole document"));
    m_face->setFocusPolicy(Qt::NoFocus);
    connect(m_face, QOverload<int>::of(&QComboBox::activated), this, [this](int i) { pickFace(m_face->itemText(i)); });
    bar->addWidget(m_face);
    bar->addSeparator();
    bar->addActions({m_bold, m_italic, m_underline, m_strike, m_code});
    for (int mark = 0; mark < 2; ++mark) {
        auto *button = new QToolButton(bar);
        button->setIcon(m_inks[mark]->icon());
        button->setToolTip(mark ? tr("Highlight") : tr("Text colour"));
        button->setMenu(m_inks[mark]);
        button->setPopupMode(QToolButton::InstantPopup);
        button->setFocusPolicy(Qt::NoFocus);
        bar->addWidget(button);
    }
    bar->addSeparator();
    bar->addActions({m_aligns[0], m_aligns[1], m_aligns[2], m_aligns[3]});
    bar->addSeparator();
    bar->addActions({m_bullets, m_numbers, m_checks, quote});
    bar->addSeparator();
    bar->addActions({cell, plot, picture, table, formula, link});
    bar->addSeparator();
    bar->addActions({run, runAll, m_stop, restart});
    bar->addSeparator();
    bar->addAction(m_hideAll);
    if (auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(m_hideAll)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);      // this one says what it does
    bar->addSeparator();
    bar->addAction(reload);

    // shortcuts: every menu entry that has a key, listed down the left side
    m_shortcuts = new QDockWidget(tr("Shortcuts"), this);
    m_shortcuts->setObjectName("shortcuts");
    m_shortcuts->setFeatures(QDockWidget::DockWidgetClosable);
    m_shortcuts->setAllowedAreas(Qt::LeftDockWidgetArea);
    auto *list = new QTreeWidget(m_shortcuts);
    list->setColumnCount(2);
    list->setHeaderHidden(true);
    list->setRootIsDecorated(false);
    list->setItemsExpandable(false);
    list->setIndentation(10);
    list->setFrameShape(QFrame::NoFrame);
    list->setFocusPolicy(Qt::NoFocus);      // the keys stay with the page
    list->setSelectionMode(QAbstractItemView::NoSelection);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    for (QAction *top : menuBar()->actions()) {
        QTreeWidgetItem *group = nullptr;
        for (QAction *a : top->menu()->actions()) {
            if (a->shortcut().isEmpty())
                continue;
            if (!group) {
                group = new QTreeWidgetItem(list, {top->text().remove('&')});
                group->setFirstColumnSpanned(true);
                QFont bold = list->font();
                bold.setBold(true);
                group->setFont(0, bold);
            }
            auto *item = new QTreeWidgetItem(group, {a->text().remove('&').remove(QString::fromUtf8("\xE2\x80\xA6")),
                                                     a->shortcut().toString(QKeySequence::NativeText)});
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        }
    }
    list->expandAll();
    m_shortcuts->setWidget(list);
    addDockWidget(Qt::LeftDockWidgetArea, m_shortcuts);
    const QAbstractItemView *items = list;
    resizeDocks({m_shortcuts}, {items->sizeHintForColumn(0) + items->sizeHintForColumn(1) + 40}, Qt::Horizontal);
    shortcuts->setText(tr("&Keyboard Shortcuts"));
    shortcuts->setCheckable(true);
    connect(shortcuts, &QAction::triggered, m_shortcuts, &QWidget::setVisible);
    connect(m_shortcuts, &QDockWidget::visibilityChanged, shortcuts, [this, shortcuts] { shortcuts->setChecked(!m_shortcuts->isHidden()); });
    m_shortcuts->setVisible(m_settings.value("shortcuts", true).toBool());
    shortcuts->setChecked(!m_shortcuts->isHidden());

    // learned folders: the folders Seen Before has read, and the files in them, down the left
    // side: a file is opened (in a window of its own, as from anywhere) with a double click
    m_folders = new QDockWidget(tr("Learned Folders"), this);
    m_folders->setObjectName("folders");
    m_folders->setFeatures(QDockWidget::DockWidgetClosable);
    m_folders->setAllowedAreas(Qt::LeftDockWidgetArea);
    m_folderTree = new QTreeWidget(m_folders);
    m_folderTree->setObjectName("folderTree");
    m_folderTree->setHeaderHidden(true);
    m_folderTree->setIndentation(14);
    m_folderTree->setFrameShape(QFrame::NoFrame);
    m_folderTree->setFocusPolicy(Qt::NoFocus);      // the keys stay with the page
    m_folderTree->setTextElideMode(Qt::ElideMiddle);
    m_folders->setWidget(m_folderTree);
    addDockWidget(Qt::LeftDockWidgetArea, m_folders);
    connect(m_folderTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        const QString file = item->data(0, Qt::UserRole).toString();
        if (file.isEmpty())
            return;
        if (QFileInfo(file).isFile())
            openThere({file, 0});
        else
            statusBar()->showMessage(tr("%1 is not there any more.").arg(QDir::toNativeSeparators(file)), 6000);
    });
    folders->setText(tr("Learned &Folders"));
    folders->setCheckable(true);
    connect(folders, &QAction::triggered, m_folders, &QWidget::setVisible);
    connect(m_folders, &QDockWidget::visibilityChanged, folders, [this, folders](bool visible) {
        folders->setChecked(!m_folders->isHidden());
        if (visible)
            fillFolders();
    });
    m_folders->setVisible(m_settings.value("folders", false).toBool());
    folders->setChecked(!m_folders->isHidden());

    // libraries: what the Python behind the cells can import, down the right side
    m_libraries = new QDockWidget(tr("Libraries"), this);
    m_libraries->setObjectName("libraries");
    m_libraries->setFeatures(QDockWidget::DockWidgetClosable);
    m_libraries->setAllowedAreas(Qt::RightDockWidgetArea);
    auto *side = new QWidget(m_libraries);
    auto *sideColumn = new QVBoxLayout(side);
    sideColumn->setContentsMargins(0, 0, 0, 0);
    sideColumn->setSpacing(2);
    m_libraryFind = new QLineEdit(side);
    m_libraryFind->setPlaceholderText(tr("Find a library"));
    m_libraryFind->setClearButtonEnabled(true);
    m_libraryList = new QTreeWidget(side);
    m_libraryList->setColumnCount(2);
    m_libraryList->setHeaderHidden(true);
    m_libraryList->setRootIsDecorated(false);
    m_libraryList->setItemsExpandable(false);
    m_libraryList->setIndentation(10);
    m_libraryList->setFrameShape(QFrame::NoFrame);
    m_libraryList->setFocusPolicy(Qt::NoFocus);
    m_libraryList->setSelectionMode(QAbstractItemView::NoSelection);
    m_libraryList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_libraryList, &QWidget::customContextMenuRequested, this, &MainWindow::libraryMenu);
    m_libraryList->header()->setStretchLastSection(false);
    m_libraryList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_libraryList->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_libraryPython = new QLabel(side);
    m_libraryPython->setContentsMargins(6, 2, 6, 4);
    m_libraryPython->setEnabled(false);         // quiet: it only says whose Python this is
    sideColumn->addWidget(m_libraryFind);
    sideColumn->addWidget(m_libraryList, 1);
    sideColumn->addWidget(m_libraryPython);
    m_libraries->setWidget(side);
    addDockWidget(Qt::RightDockWidgetArea, m_libraries);
    resizeDocks({m_libraries}, {290}, Qt::Horizontal);
    connect(m_libraryFind, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int g = 0; g < m_libraryList->topLevelItemCount(); ++g) {
            QTreeWidgetItem *group = m_libraryList->topLevelItem(g);
            for (int i = 0; i < group->childCount(); ++i)
                group->child(i)->setHidden(!group->child(i)->text(0).contains(text.trimmed(), Qt::CaseInsensitive));
        }
    });
    libraries->setText(tr("&Libraries"));
    libraries->setCheckable(true);
    connect(libraries, &QAction::triggered, m_libraries, &QWidget::setVisible);
    connect(m_libraries, &QDockWidget::visibilityChanged, libraries, [this, libraries](bool visible) {
        libraries->setChecked(!m_libraries->isHidden());
        if (visible)
            loadLibraries();        // as it is now: something may have been installed since
    });
    // A restarted Python may be another one, or have had something added to it.
    connect(m_editor->kernel(), &Kernel::stateChanged, this, [this](const QString &state) {
        if (state == "off" && m_libraries->isVisible())
            loadLibraries();
        // ...and a cell may have installed a library (pip install: see librariesDir).
        const QString python = m_editor->kernel()->python.isEmpty() ? defaultPython() : m_editor->kernel()->python;
        const QString libs = state == "idle" ? librariesDir(python) : QString();
        if (!libs.isEmpty()) {
            QDateTime changed = QFileInfo(libs).lastModified();
            if (m_librariesAt.isValid() && changed != m_librariesAt) {
                tidyLibraries(libs);
                changed = QFileInfo(libs).lastModified();
                if (m_libraries->isVisible())
                    loadLibraries();
            }
            m_librariesAt = changed;
        }
    });
    m_libraries->setVisible(m_settings.value("libraries", true).toBool());
    libraries->setChecked(!m_libraries->isHidden());

    // thesaurus and rhymes (and definitions): for the word typed in, or else the word at the cursor, down the right
    // side; a double click puts a word in the page, in place of that word (or the selection)
    m_thesaurus = new QDockWidget(tr("Thesaurus & Rhymes"), this);
    m_thesaurus->setObjectName("words");
    m_thesaurus->setFeatures(QDockWidget::DockWidgetClosable);
    m_thesaurus->setAllowedAreas(Qt::RightDockWidgetArea);
    auto *wordSide = new QWidget(m_thesaurus);
    auto *wordColumn = new QVBoxLayout(wordSide);
    wordColumn->setContentsMargins(0, 0, 0, 0);
    wordColumn->setSpacing(2);
    m_wordFind = new QLineEdit(wordSide);
    m_wordFind->setPlaceholderText(tr("Look up a word"));
    m_wordFind->setClearButtonEnabled(true);
    m_wordTree = new QTreeWidget(wordSide);
    m_wordTree->setObjectName("wordTree");
    m_wordTree->setHeaderHidden(true);
    m_wordTree->setIndentation(10);
    m_wordTree->setFrameShape(QFrame::NoFrame);
    m_wordTree->setFocusPolicy(Qt::NoFocus);    // the keys stay with the page
    m_wordMeans = new QTextBrowser(wordSide);
    m_wordMeans->setObjectName("wordMeans");
    m_wordMeans->setFrameShape(QFrame::NoFrame);
    m_wordMeans->setFocusPolicy(Qt::NoFocus);
    m_wordMeans->setOpenLinks(false);
    auto *wordSplit = new QSplitter(Qt::Vertical, wordSide);
    wordSplit->addWidget(m_wordMeans);
    wordSplit->addWidget(m_wordTree);
    wordSplit->setStretchFactor(0, 1);
    wordSplit->setStretchFactor(1, 2);
    wordColumn->addWidget(m_wordFind);
    wordColumn->addWidget(wordSplit, 1);
    m_thesaurus->setWidget(wordSide);
    addDockWidget(Qt::RightDockWidgetArea, m_thesaurus);
    if (!m_libraries->isHidden())
        tabifyDockWidget(m_libraries, m_thesaurus);
    connect(m_wordFind, &QLineEdit::returnPressed, this, [this] { lookUp(m_wordFind->text().trimmed()); });
    connect(m_wordFind, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (text.trimmed().isEmpty())
            lookUp(wordAtCursor());
    });
    auto *follow = new QTimer(this);        // the word at the cursor, once the cursor has rested
    follow->setSingleShot(true);
    follow->setInterval(250);
    connect(follow, &QTimer::timeout, this, [this] {
        const QString word = wordAtCursor();
        if (m_wordFind->text().trimmed().isEmpty() && !word.isEmpty())
            lookUp(word);
    });
    connect(m_editor, &QTextEdit::cursorPositionChanged, follow, [this, follow] {
        if (m_thesaurus->isVisible())
            follow->start();
    });
    connect(m_editor, &Editor::lookUpRequested, this, [this](const QString &word) {
        m_thesaurus->show();
        m_thesaurus->raise();
        m_wordFind->setText(word);
        lookUp(word);
    });
    connect(m_wordTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        if (item->childCount() || item->data(0, Qt::UserRole).toString().isEmpty())
            return;
        QTextCursor c = m_editor->textCursor();
        QString like = c.selectedText();
        int start = 0, end = 0;
        const QString here = like.isEmpty() ? wordAtCursor(&start, &end) : QString();
        const QString looked = m_wordTree->property("word").toString();
        if (!here.isEmpty() && here.compare(looked, Qt::CaseInsensitive) == 0) {
            c.setPosition(c.block().position() + start);
            c.setPosition(c.block().position() + end, QTextCursor::KeepAnchor);
            like = here;
        }
        const QString word = item->data(0, Qt::UserRole).toString();
        c.insertText(like.isEmpty() ? word : Words::matchCase(word, like));
        m_editor->setTextCursor(c);
        m_editor->setFocus();
    });
    wordsShown->setText(tr("&Thesaurus && Rhymes"));
    wordsShown->setCheckable(true);
    connect(wordsShown, &QAction::triggered, this, [this](bool on) {
        m_thesaurus->setVisible(on);
        if (on) {
            m_thesaurus->raise();
            m_wordFind->clear();
            lookUp(wordAtCursor());
        }
    });
    connect(m_thesaurus, &QDockWidget::visibilityChanged, wordsShown, [this, wordsShown] { wordsShown->setChecked(!m_thesaurus->isHidden()); });
    m_thesaurus->setVisible(m_settings.value("words", false).toBool());
    wordsShown->setChecked(!m_thesaurus->isHidden());
    QTimer::singleShot(2000, this, &Words::warm);     // ready for the first right-click on a word

    m_seen = new Pressable(this, [this] { openThere(m_seenAt); });
    m_seen->setObjectName("seen");
    m_named = new Pressable(this, [this] { openThere(m_namedAt); });
    m_named->setObjectName("named");
    m_kernel = new QLabel(this);
    m_words = new QLabel(this);
    statusBar()->addPermanentWidget(m_seen);
    statusBar()->addPermanentWidget(m_named);
    statusBar()->addPermanentWidget(m_kernel);
    statusBar()->addPermanentWidget(m_words);
    if (menuBar()->isNativeMenuBar()) {     // (see where it is made)
        m_noticeButton->setText(tr("NOTICE"));
        m_noticeButton->setStyleSheet("QPushButton { background: #99804d; color: black; border: 0; padding: 1px 7px; font-size: 8pt; }");
        statusBar()->addPermanentWidget(m_noticeButton);
    }
    connect(m_editor->kernel(), &Kernel::stateChanged, this, [this](const QString &state) {
        m_kernel->setText(state == "busy" ? tr("Python: running…") : state == "idle" ? tr("Python: ready") : QString());
    });
    // Variables under a password are asked for when the first cell is run, once.
    connect(m_editor->kernel(), &Kernel::aboutToRun, this, [this] {
        if (m_envAsked || !m_envPassword.isEmpty() || !m_settings.contains("envSealed"))
            return;
        m_envAsked = true;
        QString text;
        if (openEnvironment(&text, false))
            m_editor->kernel()->setEnvironment(Kernel::parseEnvironment(text));
        else
            statusBar()->showMessage(tr("Cells run without the environment variables: Cell > Environment Variables takes the password."), 10000);
    });
    // Cell > Environment Variables has the tick box for this.
    connect(m_editor->kernel(), &Kernel::passwordWanted, this, [this](const QString &prompt, bool secret) {
        bool ok = false;
        const QString asked = prompt.isEmpty() ? tr("The running cell asks for a password:") : prompt;
        const QString password = QInputDialog::getText(this, tr("Jotter: the running cell asks"), asked,
                                                       secret ? QLineEdit::Password : QLineEdit::Normal, QString(), &ok);
        if (ok)
            m_editor->kernel()->answerPassword(password);
        else
            m_editor->kernel()->interrupt();
    });
    addStoryboard(view);
}

// The storyboard: frames to doodle in, one for each line that has one, down the
// right side. View > Storyboard shows it; so does a click on a frame's small
// picture in the page's margin.
void MainWindow::addStoryboard(QMenu *view)
{
    m_board = new QDockWidget(tr("Storyboard"), this);
    m_board->setObjectName("storyboard");
    m_board->setFeatures(QDockWidget::DockWidgetClosable);
    m_board->setAllowedAreas(Qt::RightDockWidgetArea);
    m_storyboard = new Storyboard(m_editor, m_board);
    m_board->setWidget(m_storyboard);
    addDockWidget(Qt::RightDockWidgetArea, m_board);
    resizeDocks({m_board}, {m_storyboard->sizeHint().width()}, Qt::Horizontal);
    auto *show = new QAction(tr("Story&board"), this);
    show->setCheckable(true);
    QAction *below = nullptr;       // with the other panels: above the line that sets the zoom apart
    for (QAction *a : view->actions()) {
        if (a->isSeparator()) {
            below = a;
            break;
        }
    }
    view->insertAction(below, show);
    connect(show, &QAction::triggered, m_board, &QWidget::setVisible);
    connect(m_board, &QDockWidget::visibilityChanged, show, [this, show] { show->setChecked(!m_board->isHidden()); });
    m_board->setVisible(m_settings.value("storyboard", false).toBool());
    show->setChecked(!m_board->isHidden());
    connect(m_editor, &Editor::boardPicked, this, [this](int frame) {
        m_board->show();
        m_storyboard->reveal(frame);
    });
}

// Insert > Storyboard Frame: the line the cursor is on gets a frame, and the storyboard is shown.
void MainWindow::addFrame()
{
    m_board->show();
    m_storyboard->addFrame();
    if (m_editor->boardAtCursor() < 0)
        statusBar()->showMessage(tr("A line of a table cannot have a storyboard frame."), 4000);
}

// Another scheme of colours around the page: at once, in this window (the
// others have it when they are next started).
void MainWindow::setColours(const QString &name)
{
    setScheme(name);
    m_settings.setValue("colours", scheme().name);
    setStyleSheet(chrome());
    for (QAction *a : findChildren<QAction *>()) {          // the icons are drawn in the scheme's colour
        const QString iconName = a->property("iconName").toString();
        if (!iconName.isEmpty())
            a->setIcon(icon(iconName));
    }
    for (QToolButton *b : findChildren<QToolButton *>()) {
        const QString iconName = b->property("iconName").toString();
        if (!iconName.isEmpty() && !b->icon().isNull())
            b->setIcon(icon(iconName));
    }
    updateHideAll();
    applySettings();        // (the desk the page lies on)
}

void MainWindow::applySettings()
{
    Theme th(m_settings.contains("dark") ? m_settings.value("dark").toBool() : Theme::systemIsDark());
    th.zoom = qBound(0.6, m_settings.value("zoom", 1.0).toDouble(), 2.5);
    th.size = qBound(8.0, m_settings.value("fontSize", 11.0).toDouble(), 24.0);
    m_editor->theme = th;
    m_editor->applyTheme();
    m_editor->renderer()->setSpellCheck(m_settings.value("spell", true).toBool());
    m_editor->kernel()->python = m_settings.value("python").toString();     // empty: Jotter chooses
    if (!m_settings.contains("envSealed"))      // (under a password: given to the cells once that is known)
        m_editor->kernel()->setEnvironment(Kernel::parseEnvironment(m_settings.value("env").toString()));
    if (m_settings.contains("envSealed") || m_settings.contains("env"))
        QFile::setPermissions(m_settings.fileName(), QFile::ReadOwner | QFile::WriteOwner);     // nobody else's to read
    m_editor->kernel()->setPasswordPrompt(m_settings.value("passwordPrompt", kPromptByDefault).toBool());
    m_editor->kernel()->claudeMode = m_settings.value("claudeMode").toString();
    m_dark->setChecked(th.dark);
    m_spell->setChecked(m_editor->renderer()->spellCheck());
}

void MainWindow::updateTitle()
{
    const QString name = m_path.isEmpty() ? tr("Untitled") : QFileInfo(m_path).fileName();
    setWindowTitle(name + QString::fromUtf8("[*] \xE2\x80\x94 Jotter"));
    setWindowFilePath(m_path);
    setWindowModified(m_editor->document()->isModified());
}

void MainWindow::updateState()
{
    const Kind kind = m_editor->currentKind();
    const int level = m_editor->currentHeading();
    if (m_editor->isScript()) {     // (a heading or a cell in a script is none of its parts: the box shows nothing)
        const Kind *part = std::find(std::begin(kParts), std::end(kParts), kind);
        m_style->setCurrentIndex(part == std::end(kParts) ? -1 : int(part - std::begin(kParts)));
    }
    else
        m_style->setCurrentIndex(kind == Heading ? qBound(1, level, 3) : kind == Quote ? 4 : (kind == Code || kind == Output || kind == Raw) ? 5 : 0);
    m_bold->setChecked(m_editor->hasStyle(Bold));
    m_italic->setChecked(m_editor->hasStyle(Italic));
    m_underline->setChecked(m_editor->hasStyle(Underline));
    m_strike->setChecked(m_editor->hasStyle(Strike));
    m_code->setChecked(m_editor->hasStyle(CodeSpan));
    const int list = m_editor->listState();
    m_bullets->setChecked(list == 1);
    m_numbers->setChecked(list == 2);
    m_checks->setChecked(list == 3);
    const int align = m_editor->currentAlignment();
    m_aligns[align == Qt::AlignHCenter ? 1 : align == Qt::AlignRight ? 2 : align == Qt::AlignJustify ? 3 : 0]->setChecked(true);
    m_stop->setEnabled(m_editor->cellBusy());
}

void MainWindow::updateHideAll()
{
    const bool visible = m_editor->hasVisibleCode(), hidden = m_editor->hasHiddenCode();
    const bool showing = !visible && hidden;        // everything is hidden: the button brings it back
    m_hideAll->setText(showing ? tr("Show All Code") : tr("Hide All Code"));
    m_hideAll->setIcon(icon(showing ? "view-visible" : "view-hidden"));
}

void MainWindow::updateWords()
{
    updateHideAll();        // same moment: the document just changed
    static const QRegularExpression word(QStringLiteral(R"(\w[\w'\x{2019}-]*)"), QRegularExpression::UseUnicodePropertiesOption);
    auto count = [](const QString &text) {
        int n = 0;
        auto it = word.globalMatch(text);
        while (it.hasNext()) {
            it.next();
            ++n;
        }
        return n;
    };
    const QLocale locale;
    const int total = count(m_editor->document()->toPlainText());
    const QTextCursor c = m_editor->textCursor();
    if (c.hasSelection())
        m_words->setText(tr("%1 of %2 words").arg(locale.toString(count(c.selectedText())), locale.toString(total)));
    else
        m_words->setText(tr("%1 words").arg(locale.toString(total)));
}

// ---- code seen before (recall.h) -------------------------------------------------

void MainWindow::learnFolder(const QString &folder)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString said;
    m_recall.learn(folder, &said);
    QApplication::restoreOverrideCursor();
    statusBar()->showMessage(said, 8000);
    updateSeen();
    fillFolders();
}

void MainWindow::learnAgain()
{
    m_recall.load();
    QStringList folders;
    for (const Recall::Folder &f : m_recall.folders())
        folders.append(f.path);
    if (folders.isEmpty()) {
        statusBar()->showMessage(tr("No folder has been learned yet: Cell > Seen Before > Learn a Folder."), 6000);
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (const QString &folder : folders)
        m_recall.learn(folder);     // one that is gone, or empty now, stays as it was learned
    QApplication::restoreOverrideCursor();
    statusBar()->showMessage(tr("Learned %n folder(s) again: %1 functions and cells.", nullptr, folders.size())
                                 .arg(QLocale().toString(m_recall.places())), 8000);
    updateSeen();
    fillFolders();
}

void MainWindow::fillForget()
{
    m_forget->clear();
    m_recall.load();
    for (const Recall::Folder &f : m_recall.folders()) {
        const QString path = f.path;
        m_forget->addAction(tr("%1  (%2 functions and cells, learned %3)")
                                .arg(QDir::toNativeSeparators(path), QLocale().toString(f.units.size()),
                                     QLocale().toString(f.when, QLocale::ShortFormat)),
                            this, [this, path] {
                                m_recall.forget(path);
                                statusBar()->showMessage(tr("Forgot %1.").arg(QFileInfo(path).fileName()), 5000);
                                updateSeen();
                                fillFolders();
                            });
    }
    if (m_forget->isEmpty())
        m_forget->addAction(tr("No folder has been learned"))->setEnabled(false);
}

void MainWindow::linkCell()
{
    const QTextBlock head = cellHead(m_editor->textCursor().block());
    if (!head.isValid()) {
        statusBar()->showMessage(tr("Put the cursor in a code cell to use the original of it."), 5000);
        return;
    }
    m_recall.load();
    QString from;
    const int changed = m_editor->relink([&](const QString &info, const QString &code, QString *newInfo, QString *newCode) {
        if (!m_recall.link(info, code, m_path, newInfo, newCode))
            return false;
        from = infoValue(*newInfo, "from");
        return true;
    }, false, head);
    if (from.isEmpty())
        statusBar()->showMessage(tr("This cell was not seen as a function in a learned folder (Cell > Seen Before > Learn a Folder)."), 7000);
    else
        statusBar()->showMessage(changed ? tr("This cell is now %1 of %2, and follows the file.").arg(from.section('#', -1), from.section('#', 0, 0))
                                         : tr("This cell is %1 of %2 already.").arg(from.section('#', -1), from.section('#', 0, 0)), 7000);
    updateSeen();
}

void MainWindow::unlinkCell()
{
    const QTextBlock head = cellHead(m_editor->textCursor().block());
    const int changed = head.isValid() ? m_editor->relink([](const QString &info, const QString &, QString *newInfo, QString *) {
        *newInfo = Recall::unlinked(info);
        return true;
    }, false, head) : 0;
    statusBar()->showMessage(changed ? tr("The cell is its own text again: it no longer follows the file.") : tr("The cursor is not in a linked cell."), 5000);
    updateSeen();
}

int MainWindow::relink(bool asked)
{
    if (!m_program.isEmpty() || m_editor->cellBusy())
        return 0;
    m_recall.load();
    int same = 0, taken = 0, edited = 0, lost = 0;
    QStringList missing;        // folders this machine has not learned: where to clone them from, or their names
    const int changed = m_editor->relink([&](const QString &info, const QString &code, QString *newInfo, QString *newCode) {
        switch (m_recall.fetch(info, code, m_path, newInfo, newCode)) {
        case Recall::NotLinked: return false;
        case Recall::Same: ++same; return true;
        case Recall::Changed: case Recall::Followed: ++taken; return true;
        case Recall::EditedHere: ++edited; return false;
        case Recall::Lost: ++lost; return false;
        case Recall::NoFolder: {
            const QString repo = infoValue(info, "repo"), name = infoValue(info, "from").section('/', 0, 0);
            if (!missing.contains(repo.isEmpty() ? name : repo))
                missing.append(repo.isEmpty() ? name : repo);
            return false;
        }
        }
        return false;
    }, true);
    if (!missing.isEmpty() && (asked || !m_toldMissing)) {
        m_toldMissing = true;
        statusBar()->showMessage(tr("This document uses code from %1: with that folder on this machine (cloned, say), "
                                    "Cell > Seen Before > Learn a Folder makes its cells follow it.").arg(missing.join(", ")), 20000);
    }
    else if (asked) {
        const int all = same + taken + edited + lost;
        QStringList said;
        if (taken)
            said << tr("%n taken again from the file", nullptr, taken);
        if (same)
            said << tr("%n as the file has it", nullptr, same);
        if (edited)
            said << tr("%n changed here and left alone", nullptr, edited);
        if (lost)
            said << tr("%n not found", nullptr, lost);
        statusBar()->showMessage(all ? tr("Linked cells: %1.").arg(said.join(", ")) : tr("This document has no linked cells."), 8000);
    }
    else if (taken)
        statusBar()->showMessage(tr("%n linked cell(s) taken again from the file.", nullptr, taken), 5000);
    return changed;
}

// Back in this window (the file a linked cell is from may have been edited in another).
void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::ActivationChange && isActiveWindow() && m_editor)
        QTimer::singleShot(0, this, [this] {
            relink(false);
            fillFolders();
            if (keepsFresh)
                freshen();
        });
}

bool MainWindow::keepsFresh = true;

// The learned folders as they are now: looked through in a thread of its own
// (a big folder takes a moment), and what it finds changed is in the file
// that every window reads what was learned from.
void MainWindow::freshen()
{
    if (!m_freshOn->isChecked() || m_freshening || (m_freshened.isValid() && m_freshened.elapsed() < 10000))
        return;
    m_recall.load();
    if (m_recall.folders().isEmpty())
        return;
    m_freshening = true;
    auto anew = std::make_shared<int>(0);
    QThread *thread = QThread::create([anew] {
        Recall recall;
        *anew = recall.refresh();
    });
    connect(thread, &QThread::finished, this, [this, thread, anew] {
        thread->deleteLater();
        m_freshening = false;
        m_freshened.start();
        if (*anew) {
            statusBar()->showMessage(*anew == 1 ? tr("Seen Before: a file that changed was read again.")
                                                : tr("Seen Before: %L1 files that changed were read again.").arg(*anew), 5000);
            updateSeen();
            fillFolders();
        }
    });
    connect(qApp, &QCoreApplication::aboutToQuit, thread, [thread] { thread->wait(10000); });
    thread->start();
}

// The tree of View > Learned Folders: each folder that was learned, and under
// it the files that were read there, in the folders they are in. Made again
// only when what is learned is not what it shows (what was open stays open).
QString MainWindow::wordAtCursor(int *start, int *end) const
{
    const QTextCursor c = m_editor->textCursor();
    int from = 0, to = 0;
    QString word;
    if (!m_editor->renderer()->wordAt(c.block(), c.positionInBlock(), &from, &to, &word, false))
        return QString();
    if (start)
        *start = from;
    if (end)
        *end = to;
    return word;
}

// The thesaurus and the rhymes for a word, in the panel: its senses, then its rhymes by
// syllables, then the near ones.
void MainWindow::lookUp(const QString &word)
{
    if (!m_wordTree)
        return;
    m_wordTree->clear();
    m_wordMeans->clear();
    m_wordTree->setProperty("word", word);
    if (word.isEmpty())
        return;
    QFont bold = m_wordTree->font();
    bold.setBold(true);
    QFont quiet = m_wordTree->font();
    quiet.setItalic(true);
    auto group = [&](QTreeWidgetItem *parent, const QString &title, bool top) {
        auto *g = parent ? new QTreeWidgetItem(parent, {title}) : new QTreeWidgetItem(m_wordTree, {title});
        g->setFont(0, top ? bold : quiet);
        g->setFlags(Qt::ItemIsEnabled);
        return g;
    };
    auto words = [&](QTreeWidgetItem *parent, const QStringList &list) {
        for (const QString &w : list) {
            auto *item = new QTreeWidgetItem(parent, {w});
            item->setData(0, Qt::UserRole, w);
        }
    };
    const QVector<Words::Meaning> meanings = Words::meanings(word);
    QString html = "<p><b>" + word.toHtmlEscaped() + "</b></p>";
    if (meanings.isEmpty())
        html += "<p><i>" + tr("No definition.") + "</i></p>";
    QString pos;
    for (const Words::Meaning &m : meanings) {
        if (m.pos != pos) {
            html += (pos.isEmpty() ? "" : "</ol>") + QString("<p><i>%1</i></p><ol>").arg(m.pos);
            pos = m.pos;
        }
        html += "<li>" + m.definition.toHtmlEscaped();
        if (!m.examples.isEmpty())
            html += QString::fromUtf8(" <i>\xE2\x80\x9C") + m.examples.first().toHtmlEscaped() + QString::fromUtf8("\xE2\x80\x9D</i>");
        html += "</li>";
    }
    if (!pos.isEmpty())
        html += "</ol>";
    m_wordMeans->setHtml(html);
    const QVector<Words::Sense> senses = Words::senses(word);
    QTreeWidgetItem *syn = group(nullptr, senses.isEmpty() ? tr("No synonyms for \"%1\"").arg(word)
                                                           : tr("Synonyms of \"%1\"").arg(word), true);
    for (const Words::Sense &s : senses) {
        QStringList all = s.same;
        for (const QString &w : s.related)
            if (!all.contains(w))
                all << w;
        words(group(syn, s.pos + QString::fromUtf8(" \xE2\x80\x94 ") + all.mid(0, 3).join(", "), false), all);
    }
    Renderer *r = m_editor->renderer();
    const Words::Rhymes rhymes = Words::rhymes(word, [r](const QString &w) { return !r->misspelled(w); });
    QTreeWidgetItem *rhy = group(nullptr, rhymes.perfect.isEmpty() && rhymes.slant.isEmpty()
                                     ? tr("No rhymes for \"%1\"").arg(word) : tr("Rhymes for \"%1\"").arg(word), true);
    for (const auto &g : rhymes.perfect)
        words(group(rhy, g.first == 1 ? tr("1 syllable") : tr("%1 syllables").arg(g.first), false), g.second);
    if (!rhymes.slant.isEmpty())
        words(group(rhy, tr("Near rhymes"), false), rhymes.slant.mid(0, 150));
    syn->setExpanded(true);
    for (int i = 0; i < syn->childCount() && i < 3; ++i)
        syn->child(i)->setExpanded(true);
    rhy->setExpanded(true);
    for (int i = 0; i < rhy->childCount(); ++i)
        rhy->child(i)->setExpanded(true);
}

void MainWindow::fillFolders()
{
    if (!m_folders || m_folders->isHidden())
        return;
    m_recall.load();
    QString now;
    for (const Recall::Folder &f : m_recall.folders())
        now += f.path + QChar(0x1f) + QString::number(f.when.toMSecsSinceEpoch()) + QChar(0x1f)
               + QString::number(f.read.isEmpty() ? f.files.size() : f.read.size()) + QChar(0x1e);
    if (now == m_foldersShown && m_folderTree->topLevelItemCount())
        return;
    m_foldersShown = now;
    QSet<QString> open;
    const std::function<void(QTreeWidgetItem *)> note = [&](QTreeWidgetItem *item) {
        if (item->isExpanded())
            open.insert(item->data(0, Qt::UserRole + 1).toString());
        for (int i = 0; i < item->childCount(); ++i)
            note(item->child(i));
    };
    for (int i = 0; i < m_folderTree->topLevelItemCount(); ++i)
        note(m_folderTree->topLevelItem(i));
    m_folderTree->clear();
    if (m_recall.folders().isEmpty()) {
        auto *none = new QTreeWidgetItem(m_folderTree, {tr("No folder has been learned yet.")});
        none->setToolTip(0, tr("Cell > Seen Before > Learn a Folder"));
        none->setFlags(Qt::ItemIsEnabled);
        return;
    }
    const QIcon dirIcon = style()->standardIcon(QStyle::SP_DirIcon), fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
    for (const Recall::Folder &f : m_recall.folders()) {
        QStringList files;
        if (f.read.isEmpty())
            files = f.files;        // (learned before the files read were kept)
        else
            for (const Recall::Read &r : f.read)
                if (Recall::branchOf(r.file).isEmpty() && !r.file.endsWith("@@"))
                    files << r.file;
        auto *top = new QTreeWidgetItem(m_folderTree, {QFileInfo(f.path).fileName()});
        QFont bold = m_folderTree->font();
        bold.setBold(true);
        top->setFont(0, bold);
        top->setIcon(0, dirIcon);
        top->setToolTip(0, tr("%1\n%L2 files, learned %3").arg(QDir::toNativeSeparators(f.path)).arg(files.size())
                               .arg(QLocale().toString(f.when, QLocale::ShortFormat)));
        top->setData(0, Qt::UserRole + 1, f.path);
        QHash<QString, QTreeWidgetItem *> dirs;         // by path in the folder
        dirs.insert(QString(), top);
        const std::function<QTreeWidgetItem *(const QString &)> dirItem = [&](const QString &dir) {
            if (QTreeWidgetItem *known = dirs.value(dir))
                return known;
            auto *item = new QTreeWidgetItem(dirItem(dir.contains('/') ? dir.section('/', 0, -2) : QString()), {dir.section('/', -1)});
            item->setIcon(0, dirIcon);
            item->setData(0, Qt::UserRole + 1, f.path + "/" + dir);
            item->setData(0, Qt::UserRole + 2, 0);      // (folders before files)
            dirs.insert(dir, item);
            return item;
        };
        for (const QString &file : files) {
            auto *item = new QTreeWidgetItem(dirItem(file.contains('/') ? file.section('/', 0, -2) : QString()), {file.section('/', -1)});
            item->setIcon(0, fileIcon);
            item->setData(0, Qt::UserRole, f.path + "/" + file);
            item->setData(0, Qt::UserRole + 2, 1);
            item->setToolTip(0, QDir::toNativeSeparators(f.path + "/" + file));
        }
        // folders first, then files, each by name
        const std::function<void(QTreeWidgetItem *)> sort = [&](QTreeWidgetItem *item) {
            QList<QTreeWidgetItem *> children = item->takeChildren();
            std::sort(children.begin(), children.end(), [](QTreeWidgetItem *a, QTreeWidgetItem *b) {
                const int ka = a->data(0, Qt::UserRole + 2).toInt(), kb = b->data(0, Qt::UserRole + 2).toInt();
                return ka != kb ? ka < kb : a->text(0).compare(b->text(0), Qt::CaseInsensitive) < 0;
            });
            item->addChildren(children);
            for (QTreeWidgetItem *child : children)
                if (child->childCount())
                    sort(child);
        };
        sort(top);
    }
    const std::function<void(QTreeWidgetItem *)> reopen = [&](QTreeWidgetItem *item) {
        if (open.contains(item->data(0, Qt::UserRole + 1).toString()))
            item->setExpanded(true);
        for (int i = 0; i < item->childCount(); ++i)
            reopen(item->child(i));
    };
    for (int i = 0; i < m_folderTree->topLevelItemCount(); ++i)
        reopen(m_folderTree->topLevelItem(i));
    // (the first time, with one folder only: open, since there is nothing else to see)
    if (open.isEmpty() && m_folderTree->topLevelItemCount() == 1)
        m_folderTree->topLevelItem(0)->setExpanded(true);
}

void MainWindow::fillTwice()
{
    m_twice->clear();
    m_recall.load();
    for (const Recall::Folder &f : m_recall.folders()) {
        const QString path = f.path;
        m_twice->addAction(QDir::toNativeSeparators(path), this, [this, path] {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const QString report = copiesReport(path);
            QApplication::restoreOverrideCursor();
            if (report.isEmpty()) {
                statusBar()->showMessage(tr("Nothing in %1 is there twice (six lines of code or more, the same line for line).")
                                             .arg(QFileInfo(path).fileName()), 8000);
                return;
            }
            // (a document of its own, in a window of its own: to read, to write in, to keep if it is wanted)
            const QString dir = QDir::tempPath() + "/jotter-twice";
            QDir().mkpath(dir);
            QFile file(dir + "/" + tr("Twice in %1.md").arg(QFileInfo(path).fileName()));
            if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                file.write(report.toUtf8());
                file.close();
                QProcess::startDetached(QCoreApplication::applicationFilePath(), {file.fileName()});
            }
        });
    }
    if (m_twice->isEmpty())
        m_twice->addAction(tr("No folder has been learned"))->setEnabled(false);
}

QString MainWindow::copiesReport(const QString &folder)
{
    m_recall.load();
    const QVector<Recall::Copies> all = m_recall.copies(folder);
    if (all.isEmpty())
        return QString();
    int spare = 0;
    for (const Recall::Copies &c : all)
        spare += c.lines * (c.places.size() - 1);
    const int most = 80, longest = 40;
    QString out = tr("# Twice in %1\n\n").arg(QFileInfo(folder).fileName());
    out += tr("%1 has %L2 pieces of code in it more than once (six lines of code or more, the same line for line): "
              "%L3 lines that are somewhere else as well. Those where the most would be saved by having them once come first. "
              "Ctrl+click a place to open it there.\n\n").arg(QDir::toNativeSeparators(folder)).arg(all.size()).arg(spare);
    if (all.size() > most)
        out += tr("Here are the first %1.\n\n").arg(most);
    for (int i = 0; i < all.size() && i < most; ++i) {
        const Recall::Copies &c = all[i];
        out += tr("## %1. %2 lines, in %3 places\n\n").arg(i + 1).arg(c.lines).arg(c.places.size());
        for (const Recall::Copies::At &at : c.places) {
            const QString path = folder + "/" + at.file;
            out += QStringLiteral("- [%1, lines %2 to %3](%4#L%2)%5\n")
                       .arg(QString(at.file).replace('[', "\\[").replace(']', "\\]")).arg(at.from).arg(at.to)
                       .arg(QString::fromLatin1(QUrl::fromLocalFile(path).toEncoded()),
                            at.name.isEmpty() ? QString() : tr(", in %1").arg(QString(at.name).replace('_', "\\_").replace('*', "\\*")));
        }
        // the code itself, as the first of them has it
        const Recall::Copies::At &first = c.places.first();
        QFile file(folder + "/" + first.file);
        if (file.open(QIODevice::ReadOnly)) {
            const QStringList lines = QString::fromUtf8(file.readAll()).replace("\r\n", "\n").split('\n');
            QStringList code = lines.mid(first.from - 1, qMin(first.to - first.from + 1, longest));
            int pad = std::numeric_limits<int>::max();      // flush left
            for (const QString &l : code) {
                if (!l.trimmed().isEmpty())
                    pad = qMin(pad, int(l.size() - QString(l).replace(QRegularExpression("^[ \\t]+"), QString()).size()));
            }
            if (pad > 0 && pad != std::numeric_limits<int>::max()) {
                for (QString &l : code)
                    l = l.mid(pad);
            }
            const QString text = code.join('\n');
            const QString fence = text.contains("```") ? QStringLiteral("````") : QStringLiteral("```");
            const QString suffix = QFileInfo(first.file).suffix().toLower();
            out += "\n" + fence + (suffix == "md" || suffix == "markdown" ? QString() : suffix) + "\n" + text + "\n" + fence + "\n\n";
            if (first.to - first.from + 1 > longest)
                out += tr("(the first %1 of its lines)\n\n").arg(longest);
        }
    }
    return out;
}

// The cell the cursor is in: said at the foot of the window if two columns or more know it.
void MainWindow::updateSeen()
{
    QString text, tip, named, namedTip;
    There seenAt, namedAt;
    const QTextBlock head = cellHead(m_editor->textCursor().block());
    if (head.isValid() && m_seenOn->isChecked()) {
        QString info, code;
        cellSource(head, &info, &code);
        m_recall.load();
        const QString from = infoValue(info, "from");
        if (!from.isEmpty()) {      // a linked cell: where it is from, and how it stands with the file
            QString newInfo, newCode;
            const Recall::Fetched how = m_recall.fetch(info, code, m_path, &newInfo, &newCode);
            seenAt.file = m_recall.original(info);
            text = tr("From %1: %2").arg(from.section('#', 0, 0).section('/', -1), from.section('#', -1));
            text += how == Recall::EditedHere ? tr(" (changed here: it no longer follows the file)")
                    : how == Recall::NoFolder ? tr(" (its folder is not learned on this machine)")
                    : how == Recall::Lost ? tr(" (not found in its folder)") : QString();
            const QString repo = infoValue(info, "repo");
            tip = from.section('#', 0, 0) + (repo.isEmpty() ? QString() : "\n" + repo);
        }
        else if (!m_recall.folders().isEmpty() && !code.trimmed().isEmpty()) {
            const Recall::Answer a = m_recall.where(code, langName(info), m_path);
            if (a.sure) {
                const QString file = QFileInfo(a.file).fileName();
                seenAt = {a.folder + "/" + a.file, a.line};
                if (a.part) {       // not a whole function or cell: lines that were seen, and what they are in
                    const QString lines = a.to > a.line ? tr("lines %1 to %2").arg(a.line).arg(a.to) : tr("line %1").arg(a.line);
                    text = a.name.isEmpty() ? tr("Seen before: %1, %2").arg(file, lines) : tr("Seen before: in %1, %2, %3").arg(a.name, file, lines);
                }
                else
                    text = a.name.isEmpty() ? tr("Seen before: %1, line %2").arg(file).arg(a.line)
                                            : tr("Seen before: %1 in %2, line %3").arg(a.name, file).arg(a.line);
                if (a.alike)
                    text += tr(" (and %n more like it)", nullptr, a.alike);
                tip = tr("%1\n%2 of %3 columns stand by it: %4.")
                          .arg(QDir::toNativeSeparators(a.folder + "/" + a.file)).arg(a.agree).arg(a.of).arg(a.columns.join(", "));
            }
        }
        // The name the cursor is on: where it is a function's or a class's, and how much it is used.
        QTextCursor on = m_editor->textCursor();
        if (!on.hasSelection())
            on.select(QTextCursor::WordUnderCursor);
        static const QRegularExpression name(R"(^[A-Za-z_]\w{2,}$)");
        const QString word = on.selectedText();
        if (!m_recall.folders().isEmpty() && name.match(word).hasMatch()) {
            const Recall::Known k = m_recall.known(word);
            if (!k.defined.isEmpty() || (k.lines && !k.keyword)) {
                QString said = word;
                QStringList more;
                if (!k.defined.isEmpty()) {
                    const Recall::Known::At &at = k.defined.first();
                    namedAt = {at.folder + "/" + at.file, at.line};
                    said += tr(": %1, line %2").arg(QFileInfo(at.file).fileName()).arg(at.line);
                    if (k.defined.size() > 1)
                        said += tr(" (and %n more)", nullptr, k.defined.size() - 1);
                    for (const Recall::Known::At &d : k.defined.mid(0, 12))
                        more << tr("%1 %2: %3, line %4").arg(d.scope ? tr("class") : tr("function"), d.name,
                                                             QDir::toNativeSeparators(d.folder + "/" + d.file)).arg(d.line);
                }
                if (k.lines) {
                    if (namedAt.file.isEmpty())
                        namedAt.file = k.most.value(0).first;       // nobody's: the file that uses it most
                    said += QLatin1String(k.defined.isEmpty() ? ": " : ", ")
                            + (k.lines == 1 ? tr("on 1 line") : tr("on %L1 lines").arg(k.lines))
                            + (k.files == 1 ? tr(" of 1 file") : tr(" of %L1 files").arg(k.files));
                    more << tr("Used in:");
                    for (const QPair<QString, int> &f : k.most.mid(0, 12))
                        more << QStringLiteral("    %1 (%2)").arg(QDir::toNativeSeparators(f.first)).arg(f.second);
                    if (k.most.size() > 12)
                        more << tr("    and %n more", nullptr, k.most.size() - 12);
                }
                named = said;
                namedTip = more.join('\n');
            }
        }
    }
    auto show = [this](QLabel *label, const QString &said, QString about, const There &there) {
        const bool opens = !said.isEmpty() && !there.file.isEmpty() && QFileInfo(there.file).isFile();
        if (opens)
            about += (about.isEmpty() ? QString() : QStringLiteral("\n\n")) + tr("Click to open it.");
        label->setText(said);
        label->setToolTip(about);
        label->setCursor(opens ? Qt::PointingHandCursor : Qt::ArrowCursor);
    };
    m_seenAt = seenAt;
    m_namedAt = namedAt;
    show(m_seen, text, tip, m_seenAt);
    show(m_named, named, namedTip, m_namedAt);
}

// A click on what the foot of the window says: the file, in a window of its own, at that line.
void MainWindow::openThere(const There &there)
{
    if (there.file.isEmpty() || !QFileInfo(there.file).isFile())
        return;
    QStringList args = {there.file};
    if (there.line > 0)
        args << "--line" << QString::number(there.line);
    QProcess::startDetached(QCoreApplication::applicationFilePath(), args);
}

// A file of code is one cell: its lines are the cell's.
void MainWindow::goToLine(int line)
{
    if (m_program.isEmpty() || line < 1)
        return;
    const QVector<QTextBlock> heads = cellHeads(m_editor->document());
    if (heads.isEmpty())
        return;
    const QTextBlock block = m_editor->document()->findBlockByNumber(heads.first().blockNumber() + line - 1);
    if (!block.isValid())
        return;
    QTextCursor c(block);
    m_editor->setTextCursor(c);
    m_editor->ensureCursorVisible();
    QScrollBar *bar = m_editor->verticalScrollBar();        // a third of the way down the window: what follows it shows too
    bar->setValue(bar->value() + m_editor->cursorRect().top() - m_editor->viewport()->height() / 3);
    m_editor->setFocus();
}

// ---- NOTICE ---------------------------------------------------------------------

// As Bridge Burner says it.
void MainWindow::showNotice()
{
    if (auto *open = findChild<QDialog *>("noticeDialog")) {
        open->raise();
        return;
    }
    auto *dialog = new QDialog(this);
    dialog->setObjectName("noticeDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Notice"));
    auto *box = new QVBoxLayout(dialog);
    box->setContentsMargins(36, 28, 36, 28);
    box->setSpacing(14);
    auto *bot = new QLabel;
    auto *movie = new QMovie(":/shakebot.gif", QByteArray(), dialog);
    movie->setScaledSize(QSize(120, 120));
    bot->setMovie(movie);
    bot->setFixedSize(120, 120);
    movie->start();
    box->addWidget(bot, 0, Qt::AlignHCenter);
    auto *head = new QLabel(tr("THEY ARE TRYING TO\nSTEAL YOUR COMPUTER"));
    head->setObjectName("noticeText");
    head->setAlignment(Qt::AlignCenter);
    head->setStyleSheet("font-size: 28px; font-weight: bold; color: " + scheme().mark + ";");
    box->addWidget(head);
    auto *text = new QLabel(tr("The algorithms in our favorite software are decades old. "
                               "A mathematical model is a truth about the world, not a copyrightable product. "
                               "Our digital products are all Turing machines replicating our favorite physical machines, with math. "
                               "You do not have to stay a slave to subscription software. "
                               "Install Linux. Build your own tools. Believe in yourself."));
    text->setWordWrap(true);
    text->setFixedWidth(520);
    text->setStyleSheet("color: " + scheme().button + "; font-size: 15px;");
    box->addWidget(text, 0, Qt::AlignHCenter);
    dialog->ensurePolished();       // (so that the text is measured in the letters it will be shown in)
    text->ensurePolished();
    text->setFixedHeight(text->heightForWidth(520));
    auto *cta = new QLabel(tr("INSTALL LINUX NOW."));
    cta->setAlignment(Qt::AlignCenter);
    // (what is under the mouse elsewhere is the loud colour here, where it is bright enough to be read on the ground)
    cta->setStyleSheet("font-size: 22px; font-weight: bold; color: " + (qGray(QColor(scheme().hot).rgb()) < 120 ? scheme().accent : scheme().hot) + ";");
    box->addWidget(cta);
    auto *link = new QPushButton("lmsband.github.io/LMS");
    link->setCursor(Qt::PointingHandCursor);
    link->setFocusPolicy(Qt::NoFocus);
    link->setStyleSheet("background: transparent; color: " + scheme().accent + "; border: none; text-decoration: underline;");
    connect(link, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kSite))); });
    box->addWidget(link, 0, Qt::AlignHCenter);
    auto *close = new QPushButton(tr("Close"));
    close->setObjectName("noticeClose");
    close->setCursor(Qt::PointingHandCursor);
    close->setAutoDefault(false);
    connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
    box->addWidget(close, 0, Qt::AlignHCenter);
    dialog->open();
}

// ---- files --------------------------------------------------------------------

void MainWindow::newWindow()
{
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
}

// ---- one window to a file -------------------------------------------------------

// Does another window have this file? If so it is asked to come forward.
bool MainWindow::elsewhere(const QString &path, bool show)
{
    QLocalSocket other;
    other.connectToServer(claimName(path));
    if (!other.waitForConnected(1000))
        return false;       // nobody listening (a name left behind by a Jotter that went down refuses, too)
    if (show) {
#ifdef Q_OS_WIN
        AllowSetForegroundWindow(ASFW_ANY);     // Windows lets it only flash its taskbar button otherwise
#endif
        other.write("show\n");
        other.waitForBytesWritten(1000);
    }
    return true;
}

bool MainWindow::mine(const QString &path) const
{
    return m_claim && m_claim->serverName() == claimName(path);
}

// This window takes the file, and answers for it until it closes or has another.
// Not if another window has it: then that one is asked to come forward. Two
// windows started at the same moment would both find the file free and both
// take it, so the asking and the taking are done by one of them at a time.
bool MainWindow::claim(const QString &path, bool show)
{
    const QString name = claimName(path);
    if (m_claim && m_claim->serverName() == name)
        return true;
    QLockFile turn(QDir::tempPath() + "/" + QFileInfo(name).fileName() + ".lock");
    turn.tryLock(5000);
    if (elsewhere(path, show))
        return false;
    delete m_claim;
    m_claim = new QLocalServer(this);
    m_claim->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_claim->listen(name)) {
        QLocalServer::removeServer(name);       // left behind by a Jotter that went down
        m_claim->listen(name);
    }
    connect(m_claim, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *asker = m_claim->nextPendingConnection()) {
            connect(asker, &QLocalSocket::disconnected, asker, &QObject::deleteLater);
            connect(asker, &QLocalSocket::readyRead, this, [this, asker] {
                if (asker->readAll().contains("show"))
                    comeForward();
            });
            if (asker->bytesAvailable())
                emit asker->readyRead();
        }
    });
    return true;
}

void MainWindow::comeForward()
{
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
#ifdef JOTTER_XCB
    activateX11(winId());
#endif
}

// A file that is not a document is a program (or a configuration, or any other
// text in a notation of its own), and reading it as Markdown would wreck it.
// It is shown as one cell, and saving writes that cell's text as the file.
// This is the cell's language, or "" for a document.
static QString programLanguage(const QString &path, const QString &text)
{
    static const QSet<QString> documents = {"md", "markdown", "mdown", "mkd", "txt", "text"};
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (documents.contains(suffix))
        return QString();
    if (!suffix.isEmpty())
        return Editor::fileLanguage(path);
    // no suffix: a script's first line says what runs it (#!/usr/bin/env python3)
    static const QRegularExpression shebang(QStringLiteral(R"(^#!\s*(?:\S*/)?(?:env\s+(?:-\S+\s+)*)?(?:\S*/)?([A-Za-z+]+))"));
    return shebang.match(text).captured(1).toLower();
}

// A file's text, and what it was written in. UTF-8 (with or without the mark
// in front) is by far the most usual; a mark in front says UTF-16 (as Windows
// PowerShell writes); a file that is none of those is read in the code page
// this computer uses for text on Windows, or Windows-1252 elsewhere, which
// is what most such files are in. Read as UTF-8, its accented letters would
// be lost, and lost again in the file at the next save.
static QString decodeText(const QByteArray &bytes, QByteArray *codec, QByteArray *bom)
{
    codec->clear();
    bom->clear();
    if (QTextCodec *marked = QTextCodec::codecForUtfText(bytes, nullptr)) {
        const QByteArray name = marked->name();
        if (name.startsWith("UTF-16")) {
            *codec = name;
            *bom = bytes.left(2);
            return marked->toUnicode(bytes.mid(2));
        }
    }
    QByteArray body = bytes;
    if (body.startsWith("\xEF\xBB\xBF")) {
        *bom = body.left(3);
        body.remove(0, 3);
    }
    QTextCodec::ConverterState state;
    const QString text = QTextCodec::codecForName("UTF-8")->toUnicode(body.constData(), body.size(), &state);
    if (state.invalidChars == 0 && state.remainingChars == 0)
        return text;
#ifdef Q_OS_WIN
    QTextCodec *fallback = QTextCodec::codecForLocale();
#else
    QTextCodec *fallback = QTextCodec::codecForName("Windows-1252");
#endif
    *codec = fallback->name();
    return fallback->toUnicode(body);
}

void MainWindow::open(const QString &path)
{
    if (!mine(path) && elsewhere(path))
        return;         // one window to a file: the one that has it has come forward
    QString text = blank();
    QFile file(path);
    QString code;
    m_codec.clear();
    m_bom.clear();
    m_trailing = 1;
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, tr("Jotter"), tr("Could not open %1:\n%2").arg(path, file.errorString()));
            return;
        }
        text = code = decodeText(file.readAll(), &m_codec, &m_bom);
    }
    m_program = programLanguage(path, code);
    m_editor->takesCells = m_program.isEmpty();
    if (!m_program.isEmpty()) {
        m_crlf = code.contains("\r\n");
        code.replace("\r\n", "\n");
        m_trailing = 0;
        while (code.endsWith('\n')) {       // put back as many as there were when it is saved
            code.chop(1);
            ++m_trailing;
        }
        if (!file.exists())
            m_trailing = 1;
        text.clear();
    } else {
        m_codec.clear();        // a document is saved in UTF-8, whatever it was read in
        m_bom.clear();
    }
    if (!claim(path))
        return;         // taken in the moment since it was asked about
    m_path = QFileInfo(path).absoluteFilePath();
    m_shown.clear();
    if (m_claudePanel)
        m_claudePanel->forget();        // another document: what was said was about the one before
    m_editor->loadMarkdown(text, m_path);
    m_toldMissing = false;
    if (m_program.isEmpty() && relink(false))
        m_editor->document()->setModified(false);       // (the file's own copy of a linked cell's text is only for those without the folder)
    if (!m_program.isEmpty()) {
        // Typed in, not read as Markdown: that would make spaces of the tabs a line starts with.
        m_editor->insertCell(code, m_program);
        m_editor->moveCursor(QTextCursor::Start);
        m_editor->document()->clearUndoRedoStacks();
        m_editor->document()->setModified(false);
    }
    if (file.exists())
        addRecent(m_path);
    updateTitle();
    updateWords();

    // Did Jotter go down with unsaved changes to this document?
    // Asked even when the file has changed since (a sync, an assistant, another
    // program wrote it): the changes are still the user's, and theirs to drop.
    const QString recovery = recoveryFile();
    if (QFile::exists(recovery)) {
        const bool changedSince = file.exists() && QFileInfo(m_path).lastModified() > QFileInfo(recovery).lastModified();
        const QString question = changedSince
            ? tr("Jotter closed without saving changes to this document, and the file has been changed since by something else.\n\n"
                 "Restore the unsaved changes? The file as it is now is kept among the document's saves, so Undo can go back to it. "
                 "No throws the unsaved changes away.")
            : tr("Jotter closed without saving changes to this document. Restore them?\n\nNo throws them away.");
        if (QMessageBox::question(this, tr("Jotter"), question, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes)
            restoreFrom(recovery, m_path);
        QFile::remove(recovery);
    }
    m_found = QByteArray();
    if (file.exists())
        page(&m_found, &m_foundPictures);       // as it came: to be kept before the first save of this sitting (see save)
}

void MainWindow::openDialog()
{
    const QString dir = m_path.isEmpty() ? m_settings.value("dir", QDir::homePath()).toString() : QFileInfo(m_path).absolutePath();
    const QString path = QFileDialog::getOpenFileName(this, tr("Open"), dir, tr("Markdown (*.md *.markdown *.txt);;All files (*)"));
    if (path.isEmpty())
        return;
    m_settings.setValue("dir", QFileInfo(path).absolutePath());
    if (pristine())
        open(path);
    else
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {path});
}

bool MainWindow::pristine() const       // an empty, untitled, untouched window
{
    return m_path.isEmpty() && !m_editor->document()->isModified() && m_editor->document()->isEmpty();
}

// File > Import: another Markdown file's content, into this document.
void MainWindow::importDialog()
{
    const QString dir = m_path.isEmpty() ? m_settings.value("dir", QDir::homePath()).toString() : QFileInfo(m_path).absolutePath();
    const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Import"), dir, tr("Markdown and text (*.md *.markdown *.txt);;All files (*)"));
    for (const QString &path : paths)
        m_editor->importFile(path);
}

// A document dragged onto the page (or copied in the file manager and pasted):
// an empty window becomes that document, a window with work in it takes the
// file's content at that spot.
void MainWindow::dropped(const QStringList &paths)
{
    QStringList rest = paths;
    if (pristine())
        open(rest.takeFirst());
    for (const QString &path : rest)
        m_editor->importFile(path);
}

// A program: the file is its cell's text, and nothing else that is on the page.
bool MainWindow::saveProgram()
{
    const QVector<QTextBlock> heads = cellHeads(m_editor->document());
    const QString name = QFileInfo(m_path).fileName();
    if (heads.isEmpty()) {
        QMessageBox::warning(this, tr("Jotter"), tr("%1 is saved from its cell, and there is no cell on the page.").arg(name));
        return false;
    }
    QString info, code;
    cellSource(heads.first(), &info, &code);
    code += QString(m_trailing, '\n');
    if (m_crlf)
        code.replace("\n", "\r\n");
    // In what it was written in, if what is in it now can be (see decodeText).
    QTextCodec *codec = m_codec.isEmpty() ? nullptr : QTextCodec::codecForName(m_codec);
    if (codec && !codec->canEncode(code)) {
        if (QMessageBox::question(this, tr("Jotter"),
                                  tr("%1 is in %2, which cannot hold some of the characters now in it. Save it in UTF-8 instead?")
                                      .arg(name, QString::fromLatin1(m_codec)))
            != QMessageBox::Yes)
            return false;
        codec = nullptr;
        m_codec.clear();
        m_bom.clear();
    }
    const QByteArray bytes = m_bom + (codec ? codec->fromUnicode(code) : code.toUtf8());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) < 0 || !file.commit()) {
        QMessageBox::warning(this, tr("Jotter"), tr("Could not save %1:\n%2").arg(m_path, file.errorString()));
        return false;
    }
    m_editor->document()->setModified(false);
    clearRecovery();
    addRecent(m_path);
    statusBar()->showMessage(tr("Saved"), 2500);
    return true;
}

bool MainWindow::save()
{
    if (m_path.isEmpty())
        return saveAs();
    if (!m_program.isEmpty())
        return saveProgram();
    QString error;
    if (!m_editor->save(m_path, &error)) {
        QMessageBox::warning(this, tr("Jotter"), tr("Could not save %1:\n%2").arg(m_path, error));
        return false;
    }
    keepFound();
    keep();
    clearRecovery();
    addRecent(m_path);
    statusBar()->showMessage(tr("Saved"), 2500);
    return true;
}

// File > Reload from Disk: the document as its file is now, for when something
// else has written it (another program, an assistant working on the same
// file). Changes on the page that were not saved are not lost to it: they
// become one of the document's saves first, which Undo then goes back to, and
// the file itself is left as it was found. (A program has no saves: there it asks.)
void MainWindow::reload()
{
    if (m_path.isEmpty() || !QFile::exists(m_path)) {
        statusBar()->showMessage(tr("This document has no file to read it from again."), 5000);
        return;
    }
    if (m_editor->cellBusy()) {
        statusBar()->showMessage(tr("A cell is running: reload when it is done."), 5000);
        return;
    }
    bool kept = false;
    if (m_editor->document()->isModified()) {
        if (m_program.isEmpty()) {
            keepFound();
            kept = !keep().isEmpty();
        }
        if (!kept && QMessageBox::warning(this, tr("Jotter"), tr("Reloading %1 throws away the changes made here.").arg(QFileInfo(m_path).fileName()),
                                          QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Discard)
            return;
    }
    clearRecovery();        // (of the page that is being left)
    const int scroll = m_editor->verticalScrollBar()->value(), position = m_editor->textCursor().position();
    open(m_path);
    QTextCursor c(m_editor->document());
    c.setPosition(qMin(position, m_editor->document()->characterCount() - 1));
    m_editor->setTextCursor(c);
    m_editor->document()->documentLayout()->documentSize();     // (laid out to the end, so that the bar can go where it was)
    m_editor->verticalScrollBar()->setValue(scroll);
    statusBar()->showMessage(kept ? tr("Reloaded. What was on the page is kept: Undo goes back to it.") : tr("Reloaded"), 8000);
}

// The page as it is: its text, and the picture files that text refers to.
void MainWindow::page(QByteArray *text, QStringList *pictures) const
{
    QSet<QString> names;
    *text = m_editor->toMarkdown(false, &names).toUtf8();
    pictures->clear();
    for (const QString &name : qAsConst(names))
        *pictures << m_editor->store().path(name);
}

// Every save is kept (history.h). This is the page as it is, as one more.
QString MainWindow::keep()
{
    QByteArray text;
    QStringList pictures;
    page(&text, &pictures);
    return History(m_path).commit(text, pictures);
}

// The document as it was when it was opened, if that is not one of its saves:
// it was written by something else, or before saves were kept. It goes in
// ahead of what this sitting saves, so that going back arrives at it.
void MainWindow::keepFound()
{
    if (m_found.isNull())
        return;
    History history(m_path);
    if (history.find(m_found).isEmpty())
        history.commit(m_found, m_foundPictures);
    m_found = QByteArray();
    m_foundPictures.clear();
}

// Undo, with nothing typed left to undo, goes back through the document's
// saves; Redo comes forward through them again. Nothing is lost by it: what
// is on the page and is not a save yet becomes one first, and the saves stay in
// one line - saving an old one puts it after the newest.
void MainWindow::throughSaves(bool back)
{
    QTextDocument *doc = m_editor->document();
    if (m_path.isEmpty() || doc->isUndoAvailable())
        return;
    History history(m_path);
    if (history.head().isEmpty())
        return;             // never saved by a Jotter that keeps them
    // Which save is this? (Here, with nothing to undo, the page is as it was opened or last set.)
    QString at = history.find(m_editor->toMarkdown().toUtf8(), m_shown), to;
    if (back) {
        if (at.isEmpty()) {         // none of them
            keepFound();
            at = history.find(m_editor->toMarkdown().toUtf8());
            if (at.isEmpty() && doc->isEmpty())
                return;             // a new document, before anything was written in it
            if (at.isEmpty())
                at = keep();
        }
        to = history.parent(at);
        if (to.isEmpty() || !history.holds(to)) {
            statusBar()->showMessage(tr("This is the first save of this document."), 4000);
            return;
        }
        if (doc->isRedoAvailable()) {       // typed, and undone: kept as well, as the newest
            while (doc->isRedoAvailable())
                m_editor->redoStep();
            keep();
        }
    } else {
        to = history.child(at);
        if (at.isEmpty() || to.isEmpty() || !history.holds(to))
            return;
    }
    for (const QString &name : history.restorePictures(to, m_editor->store().dir()))
        m_editor->store().noteCreated(name);
    const QByteArray text = history.text(to);
    QFile file(m_path);
    const bool same = file.open(QIODevice::ReadOnly) && file.readAll() == text;
    m_editor->showVersion(QString::fromUtf8(text), !same);
    m_shown = to;
    updateWords();
    statusBar()->showMessage(tr("As saved %1 (save %2 of %3)")
                                 .arg(QLocale().toString(history.when(to), QLocale::ShortFormat))
                                 .arg(history.number(to)).arg(history.count()), 8000);
}

bool MainWindow::saveAs()
{
    const QString dir = m_path.isEmpty() ? m_settings.value("dir", QDir::homePath()).toString() + "/" + documentTitle() + ".md" : m_path;
    const bool program = !m_program.isEmpty();
    QString path = QFileDialog::getSaveFileName(this, tr("Save As"), dir, program ? tr("All files (*)") : tr("Markdown (*.md)"));
    if (path.isEmpty())
        return false;
    if (!program && QFileInfo(path).suffix().isEmpty())
        path += ".md";
    if (!claim(path, false)) {
        QMessageBox::warning(this, tr("Jotter"), tr("%1 is open in another window.").arg(QFileInfo(path).fileName()));
        return false;
    }
    clearRecovery();        // it is filed under the old name
    m_settings.setValue("dir", QFileInfo(path).absolutePath());
    m_path = QFileInfo(path).absoluteFilePath();
    m_shown.clear();        // another document now, with saves of its own
    m_found = QByteArray();
    updateTitle();
    return save();
}

bool MainWindow::maybeSave()
{
    if (!m_editor->document()->isModified())
        return true;
    const auto answer = QMessageBox::warning(this, tr("Jotter"), tr("Save changes to %1?").arg(m_path.isEmpty() ? tr("this document") : QFileInfo(m_path).fileName()),
                                             QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save();
    return answer == QMessageBox::Discard;
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (!maybeSave()) {
        e->ignore();
        return;
    }
    m_settings.setValue("storyboard", !m_board->isHidden());
    m_settings.setValue("geometry", saveGeometry());
    m_settings.setValue("shortcuts", !m_shortcuts->isHidden());
    m_settings.setValue("libraries", !m_libraries->isHidden());
    m_settings.setValue("folders", !m_folders->isHidden());
    m_settings.setValue("words", !m_thesaurus->isHidden());
    clearRecovery();
    delete m_claim;         // the file is nobody's now
    m_claim = nullptr;
    m_claudePanel->kernel()->shutdown();
    m_editor->kernel()->shutdown();
    m_editor->store().tidy();
    e->accept();
}

QString MainWindow::documentTitle() const
{
    for (QTextBlock b = m_editor->document()->firstBlock(); b.isValid(); b = b.next()) {
        if (kindOf(b) == Heading) {
            QString t = b.text();
            t.remove(QChar::ObjectReplacementCharacter).remove(QRegularExpression(QStringLiteral(R"([/\\:*?"<>|])")));
            if (!t.trimmed().isEmpty())
                return t.trimmed();
        }
    }
    return m_path.isEmpty() ? tr("Untitled") : QFileInfo(m_path).completeBaseName();
}

void MainWindow::addRecent(const QString &path)
{
    QStringList recent = m_settings.value("recent").toStringList();
    recent.removeAll(path);
    recent.prepend(path);
    m_settings.setValue("recent", QStringList(recent.mid(0, 12)));
}

void MainWindow::fillRecent()
{
    m_recent->clear();
    for (const QString &path : m_settings.value("recent").toStringList()) {
        if (!QFile::exists(path))
            continue;
        m_recent->addAction(QDir::toNativeSeparators(path).replace(QDir::homePath(), "~"), this, [this, path] {
            if (pristine())
                open(path);
            else
                QProcess::startDetached(QCoreApplication::applicationFilePath(), {path});
        });
    }
    if (m_recent->isEmpty())
        m_recent->addAction(tr("Nothing yet"))->setEnabled(false);
}

void MainWindow::exportHtml()
{
    const QString base = m_path.isEmpty() ? QDir::homePath() + "/" + documentTitle() : QFileInfo(m_path).absolutePath() + "/" + QFileInfo(m_path).completeBaseName();
    QString path = QFileDialog::getSaveFileName(this, tr("Export as HTML"), base + ".html", tr("HTML (*.html)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".html";
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(pageHtml(m_editor->document(), m_editor->store(), documentTitle()).toUtf8()) < 0
        || !file.commit()) {
        QMessageBox::warning(this, tr("Jotter"), tr("Could not write %1:\n%2").arg(path, file.errorString()));
        return;
    }
    statusBar()->showMessage(tr("Exported %1").arg(path), 6000);
}

void MainWindow::exportPdf()
{
    if (!canExportPdf()) {
        QMessageBox::information(this, tr("Jotter"), tr("PDF export needs either the jotter-pdf helper next to Jotter (it is built "
                                                        "when the Qt WebEngine development package is installed), or Chrome, "
                                                        "Chromium or Edge."));
        return;
    }
    const QString base = m_path.isEmpty() ? QDir::homePath() + "/" + documentTitle() : QFileInfo(m_path).absolutePath() + "/" + QFileInfo(m_path).completeBaseName();
    QString path = QFileDialog::getSaveFileName(this, tr("Export as PDF"), base + ".pdf", tr("PDF (*.pdf)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".pdf";
    const QString paper = QLocale().measurementSystem() == QLocale::MetricSystem ? "a4" : "letter";
    statusBar()->showMessage(tr("Exporting PDF…"));
    jot::exportPdf(m_editor->document(), m_editor->store(), documentTitle(), path, paper, this, [this, path](bool ok) {
        statusBar()->showMessage(ok ? tr("Exported %1").arg(path) : tr("PDF export failed"), 8000);
    });
}

// ---- find ---------------------------------------------------------------------

void MainWindow::showFind(bool replace)
{
    m_findBar->show();
    const QTextCursor c = m_editor->textCursor();
    if (c.hasSelection() && !c.selectedText().contains(QChar::ParagraphSeparator))
        m_find->setText(c.selectedText());
    QLineEdit *target = replace && !m_find->text().isEmpty() ? m_replace : m_find;
    target->setFocus();
    target->selectAll();
}

bool MainWindow::find(bool backward)
{
    const QString text = m_find->text();
    if (text.isEmpty())
        return false;
    const QTextDocument::FindFlags flags = backward ? QTextDocument::FindBackward : QTextDocument::FindFlags();
    if (m_editor->find(text, flags))
        return true;
    const QTextCursor saved = m_editor->textCursor();   // wrap around
    QTextCursor c = saved;
    c.movePosition(backward ? QTextCursor::End : QTextCursor::Start);
    m_editor->setTextCursor(c);
    if (m_editor->find(text, flags))
        return true;
    m_editor->setTextCursor(saved);
    statusBar()->showMessage(tr("Not found: %1").arg(text), 3000);
    return false;
}

void MainWindow::replaceOne()
{
    QTextCursor c = m_editor->textCursor();
    if (c.hasSelection() && c.selectedText().compare(m_find->text(), Qt::CaseInsensitive) == 0)
        c.insertText(m_replace->text());
    find(false);
}

void MainWindow::replaceAll()
{
    const QString text = m_find->text();
    if (text.isEmpty())
        return;
    QTextDocument *doc = m_editor->document();
    QTextCursor edit(doc);
    edit.beginEditBlock();
    int n = 0;
    for (QTextCursor hit = doc->find(text, 0); !hit.isNull(); hit = doc->find(text, hit)) {
        hit.insertText(m_replace->text());
        ++n;
    }
    edit.endEditBlock();
    statusBar()->showMessage(tr("Replaced %n occurrence(s)", nullptr, n), 4000);
}

// ---- view and insert ------------------------------------------------------------

void MainWindow::zoomBy(int steps)
{
    const qreal zoom = steps == 0 ? 1.0 : qBound(0.6, m_editor->theme.zoom + 0.1 * steps, 2.5);
    m_settings.setValue("zoom", zoom);
    m_editor->theme.zoom = zoom;
    m_editor->applyTheme();
    statusBar()->showMessage(tr("Zoom %1%").arg(qRound(zoom * 100)), 1500);
}

// The text face belongs to the document (it is saved in it). A new document
// starts in the one that was picked last.
void MainWindow::pickFace(const QString &name)
{
    m_editor->setFace(name);
    m_settings.setValue("font", m_editor->face());
    updateFace();
    m_editor->setFocus();
}

void MainWindow::updateFace()
{
    const QString name = m_editor->face();
    m_face->setCurrentIndex(qMax(0, m_face->findText(name)));
    for (QAction *a : m_faces->actions())
        a->setChecked(a->data().toString() == name);

    // A script is always in its Courier, and has parts where other documents have styles.
    const bool script = m_editor->isScript();
    m_scriptMode->setChecked(script);
    m_face->setEnabled(!script);
    m_faces->setEnabled(!script);
    m_quote->setEnabled(!script);
    for (QAction *a : m_script->actions())
        a->setEnabled(script || a == m_scriptMode);
    const QStringList styles = script
        ? QStringList{tr("Scene Heading"), tr("Action"), tr("Character"), tr("Parenthetical"), tr("Dialogue"), tr("Transition")}
        : QStringList{tr("Body Text"), tr("Heading 1"), tr("Heading 2"), tr("Heading 3"), tr("Quote"), tr("Code")};
    if (m_style->count() == 0 || m_style->itemText(0) != styles[0]) {
        m_style->clear();
        m_style->addItems(styles);
    }
    updateState();
}

// Script menu, the style box of a script: make the line(s) at the cursor that part of it.
void MainWindow::setPart(int index)
{
    if (m_editor->isScript() && index >= 0 && index < 6)
        m_editor->setBlockKind(kParts[index]);
}

QString MainWindow::blank() const
{
    return faceComment(m_settings.value("font").toString());
}

void MainWindow::insertPicture()
{
    const QString dir = m_settings.value("pictureDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    const QString path = QFileDialog::getOpenFileName(this, tr("Insert Picture"), dir, tr("Pictures (*.png *.jpg *.jpeg *.gif *.svg *.webp *.bmp);;All files (*)"));
    if (path.isEmpty())
        return;
    m_settings.setValue("pictureDir", QFileInfo(path).absolutePath());
    m_editor->insertImageFile(path);
}

// Insert > Photo: the photos picked, each on a line of its own (double-click one to draw and write on it).
void MainWindow::insertPhoto()
{
    const QString pictures = m_settings.value("pictureDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Insert Photo"), m_settings.value("photoDir", pictures).toString(),
                                                            tr("Photos (*.jpg *.jpeg *.heic *.heif *.png *.webp *.tif *.tiff);;All files (*)"));
    if (paths.isEmpty())
        return;
    m_settings.setValue("photoDir", QFileInfo(paths.first()).absolutePath());
    insertPhotos(paths);
}

void MainWindow::insertPhotos(const QStringList &paths)
{
    bool first = true;
    for (const QString &path : paths) {
        if (QImageReader::imageFormat(path).isEmpty()) {
            statusBar()->showMessage(tr("%1 is not a picture Jotter can read.").arg(QFileInfo(path).fileName()), 6000);
            continue;
        }
        const Kind kind = m_editor->currentKind();
        if (!first || kind == Code || kind == Output || kind == Raw)
            m_editor->paragraphBelow();     // a line of its own; and in the text, not in a cell
        m_editor->insertImageFile(path);
        first = false;
    }
}

QString MainWindow::sidelines()
{
    const QString path = Heckler::sidePath(m_path);
    return Heckler::begin(path, m_path) ? path : QString();
}

// In a window of its own, as any document is (the one that has it open comes forward).
void MainWindow::openSidelines()
{
    const QString path = sidelines();
    if (path.isEmpty()) {
        statusBar()->showMessage(tr("The sidelines are kept beside the document, and this one has no file yet."), 6000);
        return;
    }
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {path});
}

// Insert > Meme: a picture with words on it (see meme.h), as a picture of the document's.
void MainWindow::insertMeme()
{
    MemeDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QImage meme = dialog.meme();
    if (meme.isNull())
        return;
    const Kind kind = m_editor->currentKind();
    if (kind == Code || kind == Output || kind == Raw)
        m_editor->paragraphBelow();     // a picture goes in the text, not in a cell
    m_editor->insertImage(meme, dialog.words(), 0.5);     // half the page: a meme is seen whole, without scrolling
}

void MainWindow::insertTable()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Insert Table"));
    auto *form = new QFormLayout(&dialog);
    auto *rows = new QSpinBox(&dialog), *columns = new QSpinBox(&dialog);
    rows->setRange(1, 200);
    rows->setValue(3);
    columns->setRange(1, 20);
    columns->setValue(3);
    // A table of commands is a table like any other, with a header that says
    // so: the name in its first column, typed in a cell, is offered as the
    // command in its second (see Editor::catalog).
    auto *kind = new QComboBox(&dialog);
    kind->setObjectName("kind");
    kind->addItem(tr("Plain"));
    kind->addItem(tr("Commands: what you call it, the command, what it does"));
    auto *hint = new QLabel(tr("Type a name from the first column in a code cell, and the command beside it is offered."), &dialog);
    hint->setWordWrap(true);
    hint->setVisible(false);
    form->addRow(tr("Kind:"), kind);
    form->addRow(tr("Rows (the first is the header):"), rows);
    form->addRow(tr("Columns:"), columns);
    form->addRow(hint);
    connect(kind, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, [columns, hint](int index) {
        columns->setEnabled(index == 0);
        if (index == 1)
            columns->setValue(3);
        hint->setVisible(index == 1);
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted)
        m_editor->insertTable(kind->currentIndex() == 1 ? qMax(2, rows->value()) : rows->value(), columns->value(),
                              kind->currentIndex() == 1 ? Editor::commandHeaders() : QStringList());
}

void MainWindow::insertPlot()
{
    m_editor->insertCell(QString::fromLatin1(kPlot), "python", true);
}

// Starting a database: which file, what the table is called, what its columns
// are and what kind of data each one holds. The answer goes into the document
// as a sql cell and is run, so the document shows how its database was made.
void MainWindow::insertDatabase()
{
    static const struct { const char *label, *type; } kinds[] = {
        {QT_TR_NOOP("Text"), "text"}, {QT_TR_NOOP("Whole number"), "integer"}, {QT_TR_NOOP("Decimal number"), "real"},
        {QT_TR_NOOP("Date"), "date"}, {QT_TR_NOOP("Yes / No"), "boolean"}};
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Database"));
    auto *form = new QFormLayout(&dialog);
    auto *file = new QLineEdit((m_path.isEmpty() ? QString("data") : QFileInfo(m_path).completeBaseName()) + ".db", &dialog);
    file->setObjectName("database");
    auto *table = new QLineEdit(&dialog);
    table->setObjectName("table");
    table->setPlaceholderText(tr("for example  orders"));
    auto *columns = new QTableWidget(0, 2, &dialog);
    columns->setHorizontalHeaderLabels({tr("Column"), tr("Kind of data")});
    columns->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    columns->verticalHeader()->hide();
    columns->setMinimumSize(360, 200);
    auto addRow = [&] {
        const int row = columns->rowCount();
        columns->insertRow(row);
        auto *kind = new QComboBox(columns);
        for (const auto &k : kinds)
            kind->addItem(tr(k.label), QString::fromLatin1(k.type));
        columns->setCellWidget(row, 1, kind);
    };
    for (int i = 0; i < 4; ++i)
        addRow();
    columns->setColumnWidth(1, columns->cellWidget(0, 1)->sizeHint().width() + 8);      // room for the longest kind
    form->addRow(tr("Database file:"), file);
    form->addRow(tr("Table:"), table);
    form->addRow(tr("Columns:"), columns);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    auto name = [columns](int row) {
        const QTableWidgetItem *item = columns->item(row, 0);
        return item ? item->text().trimmed() : QString();
    };
    auto update = [&] {
        if (!name(columns->rowCount() - 1).isEmpty())
            addRow();           // always a free line for one more column
        bool any = false;
        for (int row = 0; row < columns->rowCount(); ++row)
            any = any || !name(row).isEmpty();
        buttons->button(QDialogButtonBox::Ok)->setEnabled(any && !table->text().trimmed().isEmpty());
    };
    connect(table, &QLineEdit::textChanged, &dialog, update);
    connect(columns, &QTableWidget::itemChanged, &dialog, update);
    update();
    table->setFocus();
    if (dialog.exec() != QDialog::Accepted)
        return;

    QStringList lines;
    for (int row = 0; row < columns->rowCount(); ++row)
        if (!name(row).isEmpty())
            lines << "    " + sqlName(name(row)) + " " + static_cast<QComboBox *>(columns->cellWidget(row, 1))->currentData().toString();
    QString code;
    const QString db = file->text().trimmed();
    if (!db.isEmpty())
        code = ".open " + (db.contains(' ') ? '"' + db + '"' : db) + "\n";
    const QString t = sqlName(table->text().trimmed());
    code += "create table if not exists " + t + " (\n" + lines.join(",\n") + "\n);\nselect * from " + t + ";";
    m_editor->insertCell(code, "sql", true);
}

// Fill the Libraries panel: ask the Python that runs the cells what it can
// import. That takes a moment, so it happens beside the window, not in its way.
void MainWindow::loadLibraries()
{
    if (m_libraryLister)
        return;             // already asking
    const QString python = m_editor->kernel()->python.isEmpty() ? defaultPython() : m_editor->kernel()->python;
    auto *p = m_libraryLister = new QProcess(this);
    p->setProcessEnvironment(pythonEnvironment(python));
    auto done = [this, p, python] {
        if (p != m_libraryLister)
            return;
        m_libraryLister = nullptr;
        p->deleteLater();
        const QJsonObject found = QJsonDocument::fromJson(p->readAllStandardOutput()).object();
        m_libraryList->clear();
        if (found.isEmpty()) {
            m_libraryPython->setText(tr("Could not ask Python (%1).").arg(python));
            return;
        }
        QFont bold = m_libraryList->font();
        bold.setBold(true);
        auto group = [&](const QString &title) {
            auto *item = new QTreeWidgetItem(m_libraryList, {title});
            item->setFirstColumnSpanned(true);
            item->setFont(0, bold);
            return item;
        };
        QTreeWidgetItem *added = group(tr("Installed"));
        for (const QJsonValue &row : found.value("installed").toArray()) {
            const QJsonArray r = row.toArray();
            auto *item = new QTreeWidgetItem(added, {r.at(0).toString(), r.at(1).toString()});
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setToolTip(0, r.at(2).toString());
            item->setToolTip(1, r.at(2).toString());
            static const QRegularExpression joins(QStringLiteral("[-_.]+"));
            item->setData(0, Qt::UserRole, r.at(3).toString().replace(joins, "-").toLower());   // what pip calls it
            item->setData(1, Qt::UserRole, r.at(1).toString());
        }
        markOutdated();
        QTreeWidgetItem *builtin = group(tr("Comes with Python"));
        for (const QJsonValue &name : found.value("builtin").toArray())
            new QTreeWidgetItem(builtin, {name.toString()});
        m_libraryList->expandAll();
        emit m_libraryFind->textChanged(m_libraryFind->text());        // what was being looked for still is
        m_libraryPython->setText(python == bundledPython() ? tr("Python %1, Jotter's own").arg(found.value("python").toString())
                                                           : tr("Python %1, this computer's").arg(found.value("python").toString()));
    };
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, done);
    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done();
    });
    p->start(python, {scriptPath("libraries_worker.py")});
}

// ---- libraries that are out of date ------------------------------------------------
// When Jotter starts, pip is asked which libraries have something newer (the
// ones it can update: see libraries_worker.py). Those are marked in the list;
// right-click one to update it, or them all.

void MainWindow::checkLibraries()
{
    if (m_libraryChecker)
        return;
    const QString python = m_editor->kernel()->python.isEmpty() ? defaultPython() : m_editor->kernel()->python;
    auto *p = m_libraryChecker = new QProcess(this);
    p->setProcessEnvironment(pythonEnvironment(python));
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, p] {
        if (p != m_libraryChecker)
            return;
        m_libraryChecker = nullptr;
        p->deleteLater();
        const QJsonObject found = QJsonDocument::fromJson(p->readAllStandardOutput()).object();
        if (found.contains("outdated"))
            librariesOutdated(found.value("outdated").toObject());
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && p == m_libraryChecker) {
            m_libraryChecker = nullptr;
            p->deleteLater();
        }
    });
    QStringList args{scriptPath("libraries_worker.py"), "outdated"};
    if (python == bundledPython())
        args << "shipped";
    p->start(python, args);
}

void MainWindow::librariesOutdated(const QJsonObject &newest)
{
    m_outdated.clear();
    for (auto it = newest.begin(); it != newest.end(); ++it)
        m_outdated.insert(it.key(), it.value().toString());
    markOutdated();
    if (!m_outdated.isEmpty())
        statusBar()->showMessage(m_outdated.size() == 1 ? tr("1 library can be updated: right-click it in the Libraries list.")
                                                        : tr("%1 libraries can be updated: right-click one marked in the Libraries list.").arg(m_outdated.size()),
                                 12000);
}

void MainWindow::markOutdated()
{
    for (int g = 0; g < m_libraryList->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_libraryList->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i) {
            QTreeWidgetItem *item = group->child(i);
            const QString package = item->data(0, Qt::UserRole).toString(), has = item->data(1, Qt::UserRole).toString();
            if (package.isEmpty())
                continue;
            const QString newest = m_outdated.value(package);
            item->setText(1, newest.isEmpty() ? has : has + QString::fromUtf8(" \xE2\x86\x92 ") + newest);
            item->setForeground(1, newest.isEmpty() ? QBrush() : QBrush(m_editor->theme.accent));
            item->setToolTip(1, newest.isEmpty() ? item->toolTip(0) : tr("%1 %2 is out: right-click to update.").arg(package, newest));
        }
    }
}

void MainWindow::libraryMenu(const QPoint &at)
{
    QMenu menu(this);
    const QTreeWidgetItem *item = m_libraryList->itemAt(at);
    const QString package = item ? item->data(0, Qt::UserRole).toString() : QString();
    if (m_outdated.contains(package))
        menu.addAction(tr("Update %1 to %2").arg(package, m_outdated.value(package)), this, [this, package] { updateLibraries({package}); })
            ->setEnabled(!m_libraryUpdater);
    if (!m_outdated.isEmpty()) {
        QStringList all = m_outdated.keys();
        all.sort();
        menu.addAction(tr("Update All (%1)").arg(all.size()), this, [this, all] { updateLibraries(all); })->setEnabled(!m_libraryUpdater);
        menu.addSeparator();
    }
    menu.addAction(tr("Look for Newer Libraries"), this, [this] {
        statusBar()->showMessage(tr("Asking which libraries have something newer…"), 8000);
        checkLibraries();
    })->setEnabled(!m_libraryChecker);
    menu.exec(m_libraryList->viewport()->mapToGlobal(at));
}

void MainWindow::updateLibraries(const QStringList &packages)
{
    if (m_libraryUpdater || packages.isEmpty())
        return;
    const QString python = m_editor->kernel()->python.isEmpty() ? defaultPython() : m_editor->kernel()->python;
    const QString libs = librariesDir(python);      // (none on Windows: there the Python Jotter comes with is updated as it is)
    QStringList args{"-m", "pip", "install", "--upgrade", "--disable-pip-version-check"};
    if (!libs.isEmpty())
        args << "--target" << libs;
    auto *p = m_libraryUpdater = new QProcess(this);
    p->setProcessEnvironment(pythonEnvironment(python));
    p->setProcessChannelMode(QProcess::MergedChannels);
    const QString names = packages.join(", ");
    auto done = [this, p, packages, names, libs](bool ok) {
        if (p != m_libraryUpdater)
            return;
        m_libraryUpdater = nullptr;
        p->deleteLater();
        if (ok) {
            for (const QString &package : packages)
                m_outdated.remove(package);
            statusBar()->showMessage(tr("Updated %1. Cell > Restart Python to use what is new.").arg(names), 15000);
            tidyLibraries(libs);
            loadLibraries();
            return;
        }
        QString why;
        for (const QString &line : QString::fromUtf8(p->readAll()).split('\n', Qt::SkipEmptyParts))
            why = line.trimmed();
        statusBar()->showMessage(tr("Could not update %1: %2").arg(names, why.isEmpty() ? tr("pip did not start") : why), 20000);
    };
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [done](int code, QProcess::ExitStatus status) {
        done(status == QProcess::NormalExit && code == 0);
    });
    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done(false);
    });
    statusBar()->showMessage(tr("Updating %1…").arg(names));
    p->start(python, args + packages);
}

QString MainWindow::versionOffered(const QJsonObject &release, bool mac)
{
    if (mac) {
        static const QRegularExpression carried(QStringLiteral("^Jotter ([0-9][0-9.]*) for Mac"));
        const QRegularExpressionMatch m = carried.match(release.value("labels").toObject().value("Jotter-arm64.dmg").toString());
        if (m.hasMatch())
            return m.captured(1);
    }
    return release.value("version").toString();
}

// Help > Check for Updates: ask where releases are published whether there is
// a newer Jotter, and put it in place of this one if this one can be replaced
// (the Windows installer, the AppImage). Nothing is asked of the network until
// this is chosen.
void MainWindow::checkForUpdates()
{
    const QString python = m_editor->kernel()->python.isEmpty() ? defaultPython() : m_editor->kernel()->python;
    const QString mine = QStringLiteral(JOTTER_VERSION);
    QByteArray out;
    QString why;
    if (!runUpdater(this, python, {"latest"}, tr("Looking for a newer Jotter…"), false, &out, &why)) {
        if (!why.isEmpty())
            QMessageBox::warning(this, tr("Jotter"), tr("Could not look for a newer Jotter:\n%1").arg(why));
        return;
    }
    const QJsonObject info = QJsonDocument::fromJson(out).object();
#ifdef Q_OS_MAC
    const QString version = versionOffered(info, true);
#else
    const QString version = versionOffered(info, false);
#endif
    if (QVersionNumber::fromString(version) <= QVersionNumber::fromString(mine)) {
        QMessageBox::information(this, tr("Jotter"), tr("Jotter %1 is the newest there is.").arg(mine));
        return;
    }
#ifdef Q_OS_WIN
    const QString name = "Jotter-Setup-x86_64.exe", target = QDir::tempPath() + "/" + name;
    const bool replaceable = true;
#else
    // Only an AppImage is one file that can be swapped for another; a build
    // from source or an unpacked tarball is shown where the new one is.
    const QString image = qEnvironmentVariable("APPIMAGE");
    const QString name = "Jotter-x86_64.AppImage", target = image + ".new";
    const bool replaceable = !image.isEmpty() && QFileInfo(QFileInfo(image).absolutePath()).isWritable();
#endif
    const QString url = info.value("files").toObject().value(name).toString();
    // Only what the release's list of checksums vouches for is put in place:
    // a download cut short, or a file swapped for another, is not.
    const QString sumsUrl = info.value("files").toObject().value("SHA256SUMS").toString();
    if (!replaceable || url.isEmpty() || sumsUrl.isEmpty()) {
        if (QMessageBox::question(this, tr("Jotter"), tr("Jotter %1 is out (this is %2). Open the page it can be downloaded from?").arg(version, mine))
            == QMessageBox::Yes)
            QDesktopServices::openUrl(QUrl(info.value("page").toString()));
        return;
    }
    if (QMessageBox::question(this, tr("Jotter"), tr("Jotter %1 is out (this is %2). Install it now?").arg(version, mine)) != QMessageBox::Yes)
        return;
    out.clear();
    const QString sumsFile = target + ".sha256sums";
    if (!runUpdater(this, python, {"fetch", sumsUrl, sumsFile}, tr("Downloading Jotter %1…").arg(version), false, &out, &why)
        || !runUpdater(this, python, {"fetch", url, target}, tr("Downloading Jotter %1…").arg(version), true, &out, &why)) {
        QFile::remove(target);
        QFile::remove(sumsFile);
        if (!why.isEmpty())
            QMessageBox::warning(this, tr("Jotter"), tr("Could not download Jotter %1:\n%2").arg(version, why));
        return;
    }
    QByteArray expected;
    QFile sums(sumsFile);
    if (sums.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : sums.readAll().split('\n')) {     // "<hex>  <name>", as sha256sum writes it
            const QList<QByteArray> parts = line.simplified().split(' ');
            if (parts.size() != 2)
                continue;
            QByteArray file = parts[1];
            if (file.startsWith('*'))
                file.remove(0, 1);      // (binary mode)
            if (file == name.toUtf8())
                expected = parts[0].toLower();
        }
        sums.close();
    }
    QFile::remove(sumsFile);
    QFile downloaded(target);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (expected.isEmpty() || !downloaded.open(QIODevice::ReadOnly) || !hash.addData(&downloaded) || hash.result().toHex() != expected) {
        downloaded.close();
        QFile::remove(target);
        QMessageBox::warning(this, tr("Jotter"), tr("The download of Jotter %1 is not the file the release lists, so it was not installed. "
                                                    "Try again later, or get it from the release's page.").arg(version));
        return;
    }
    downloaded.close();
#ifdef Q_OS_WIN
    // The installer replaces the program's files, so this Jotter has to be gone first.
    if (!close())
        return;         // there were unsaved changes and the answer was Cancel
    QProcess::startDetached(target, {});
    QCoreApplication::quit();
#else
    QFile::setPermissions(target, QFile::permissions(image) | QFile::ExeOwner);
    if (std::rename(QFile::encodeName(target).constData(), QFile::encodeName(image).constData()) != 0) {
        QFile::remove(target);
        QMessageBox::warning(this, tr("Jotter"), tr("Could not replace %1.").arg(image));
        return;
    }
    QMessageBox::information(this, tr("Jotter"), tr("Jotter %1 is in place. It starts the next time Jotter is opened.").arg(version));
#endif
}

// Passwords, keys, which database: things cells need and a document should not
// carry. They live in Jotter's settings and reach every cell as environment
// variables. That file is the user's alone to read, and with a password set
// what is in it is sealed (vault.h): "envSealed" in place of "env".

// The variables' text, which takes the password if there is one: asked for
// until it is right or given up. With mayForget the way out of a forgotten
// password is offered, which is to start again with none of them.
bool MainWindow::openEnvironment(QString *text, bool mayForget)
{
    m_settings.sync();      // another window may have changed them
    const QByteArray sealed = m_settings.value("envSealed").toString().toLatin1();
    if (sealed.isEmpty()) {
        m_envPassword.clear();
        *text = m_settings.value("env").toString();
        return true;
    }
    if (!m_envPassword.isEmpty() && unseal(sealed, m_envPassword, text))
        return true;
    QString note = tr("The environment variables are kept under a password.");
    for (;;) {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Environment Variables"));
        auto *layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(note, &dialog));
        auto *edit = new QLineEdit(&dialog);
        edit->setEchoMode(QLineEdit::Password);
        layout->addWidget(edit);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        bool forget = false;
        if (mayForget) {
            QPushButton *button = buttons->addButton(tr("Forgotten…"), QDialogButtonBox::ResetRole);
            connect(button, &QPushButton::clicked, &dialog, [&] {
                forget = QMessageBox::warning(&dialog, tr("Jotter"), tr("Without the password the variables cannot be read by anyone. "
                                                                         "Throw them away and start again with none?"),
                                              QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
                if (forget)
                    dialog.reject();
            });
        }
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        const bool given = dialog.exec() == QDialog::Accepted;
        if (forget) {
            m_settings.remove("envSealed");
            m_envPassword.clear();
            text->clear();
            return true;
        }
        if (!given)
            return false;
        if (unseal(sealed, edit->text(), text)) {
            m_envPassword = edit->text();
            return true;
        }
        note = tr("That is not the password.");
    }
}

void MainWindow::editEnvironment()
{
    QString text;
    if (!openEnvironment(&text, true))
        return;
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Environment Variables"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *label = new QLabel(tr("One NAME=value per line. Every cell can read them, in any language. They are kept "
                                "in Jotter's settings on this computer, not in the document; with a password set, "
                                "sealed, so that the file tells nothing without it.\n"
                                "DATABASE names the SQLite file that sql cells use, BASH the bash that bash cells run with."), &dialog);
    label->setWordWrap(true);
    layout->addWidget(label);
    auto *edit = new QPlainTextEdit(&dialog);
    edit->setFont(m_editor->theme.monoFont());      // as in the formula box
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    edit->setPlaceholderText("API_KEY=...\nDATABASE=shop.db");
    edit->setPlainText(text);
    layout->addWidget(edit);
    auto *prompt = new QCheckBox(tr("Bring up a password prompt when a cell asks for one (sudo, ssh, …)"), &dialog);
    prompt->setChecked(m_settings.value("passwordPrompt", kPromptByDefault).toBool());
    prompt->setToolTip(tr("ssh and git ask Jotter for passwords either way. This is for the rest: sudo, a password or yes/no "
                          "question a command stops at (on Windows, also sudo -S on another machine over ssh).\n"
                          "With it on, a command that waits for input waits until it gets it, or until Stop."));
    layout->addWidget(prompt);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QString password = m_envPassword;       // as the dialog leaves it
    QPushButton *lock = buttons->addButton(QString(), QDialogButtonBox::ActionRole);
    lock->setObjectName("password");
    auto name = [&] { lock->setText(password.isEmpty() ? tr("Set a Password…") : tr("Change the Password…")); };
    name();
    connect(lock, &QPushButton::clicked, &dialog, [&] {
        QDialog ask(&dialog);
        ask.setWindowTitle(tr("Password"));
        auto *form = new QFormLayout(&ask);
        auto *note = new QLabel(tr("Asked for once in each window, when the variables are first needed. Nothing gets them back "
                                   "if it is forgotten. Leave both lines empty to keep them without a password."), &ask);
        note->setWordWrap(true);
        form->addRow(note);
        auto *first = new QLineEdit(&ask), *second = new QLineEdit(&ask);
        first->setEchoMode(QLineEdit::Password);
        second->setEchoMode(QLineEdit::Password);
        form->addRow(tr("Password:"), first);
        form->addRow(tr("Once more:"), second);
        auto *choice = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ask);
        form->addRow(choice);
        connect(choice, &QDialogButtonBox::rejected, &ask, &QDialog::reject);
        connect(choice, &QDialogButtonBox::accepted, &ask, [&] {
            if (first->text() == second->text())
                ask.accept();
            else
                QMessageBox::warning(&ask, tr("Jotter"), tr("The two lines are not the same."));
        });
        if (ask.exec() == QDialog::Accepted) {
            password = first->text();
            name();
        }
    });
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(520, 340);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_envPassword = password;
    m_settings.setValue("passwordPrompt", prompt->isChecked());
    keepEnvironment(edit->toPlainText());
    m_editor->kernel()->setPasswordPrompt(prompt->isChecked());
}

void MainWindow::keepEnvironment(const QString &text)
{
    if (m_envPassword.isEmpty()) {
        m_settings.setValue("env", text);
        m_settings.remove("envSealed");
    } else {
        m_settings.setValue("envSealed", QString::fromLatin1(seal(text, m_envPassword)));
        m_settings.remove("env");
    }
    m_settings.sync();
    QFile::setPermissions(m_settings.fileName(), QFile::ReadOwner | QFile::WriteOwner);
    m_editor->kernel()->setEnvironment(Kernel::parseEnvironment(text));
}

// The text with NAME=value in it: in place of the line that gave that name a value, or as a new last line.
QString MainWindow::withVariable(const QString &text, const QString &name, const QString &value)
{
    static const QRegularExpression rx(QStringLiteral(R"(^\s*(?:export\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*=)"));
    const QString line = name + "=\"" + value + "\"";       // (between quotes: it is read back as it is, spaces at its ends too)
    QStringList lines = text.split('\n');
    while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
        lines.removeLast();
    bool there = false;
    for (QString &l : lines) {
        if (rx.match(l).captured(1) == name) {
            l = line;
            there = true;
        }
    }
    if (!there)
        lines << line;
    return lines.join('\n') + "\n";
}

// Cell > Make the Selection an Environment Variable: something in a cell that
// a document should not carry (a password, a key, a machine's name) goes to
// the variables, and the cell reads it from there, as its language does.
bool MainWindow::makeVariable(const QString &name, QString *why)
{
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    QString value, text;
    if (!m_editor->variableValue(&value, why))
        return false;
    if (!plain.match(name).hasMatch()) {
        *why = tr("A variable's name is letters, digits and _, and does not start with a digit.");
        return false;
    }
    if (!openEnvironment(&text, false)) {
        *why = tr("The environment variables are under a password, which was not given.");
        return false;
    }
    keepEnvironment(withVariable(text, name, value));
    return m_editor->swapForVariable(name, why);
}

void MainWindow::makeVariable()
{
    QString value, why, text, name;
    if (!m_editor->variableValue(&value, &why)) {
        statusBar()->showMessage(why, 8000);
        return;
    }
    if (!openEnvironment(&text, false))
        return;
    const QMap<QString, QString> has = Kernel::parseEnvironment(text);
    for (;;) {
        bool ok = false;
        name = QInputDialog::getText(this, tr("Environment Variable"),
                                     tr("What is selected leaves the document and is kept with Jotter's environment\n"
                                        "variables, on this computer. The cell reads it from there. Its name:"),
                                     QLineEdit::Normal, name, &ok).trimmed();
        if (!ok)
            return;
        if (has.contains(name) && has.value(name) != value
            && QMessageBox::question(this, tr("Jotter"), tr("There is a %1 already, with another value. Give it this one?").arg(name),
                                     QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            continue;
        if (makeVariable(name, &why))
            break;
        QMessageBox::warning(this, tr("Jotter"), why);
        if (!m_editor->variableValue(&value, &why))
            return;
    }
    statusBar()->showMessage(tr("%1 is an environment variable now (Cell > Environment Variables), and the cell reads it.").arg(name), 8000);
}

// ---- crash recovery -------------------------------------------------------------
// While there are unsaved changes, a copy is kept outside the document. A clean
// save or close removes it; finding one later means Jotter (or the machine) went
// down, and the changes are offered back.

QString MainWindow::recoveryFile() const
{
    if (m_path.isEmpty())
        return recoveryDir() + QString("/untitled-%1.md").arg(QCoreApplication::applicationPid());
    return recoveryDir() + "/" + QString::fromLatin1(QCryptographicHash::hash(m_path.toUtf8(), QCryptographicHash::Sha1).toHex()) + ".md";
}

void MainWindow::writeRecovery()
{
    if (!m_editor->document()->isModified())
        return;
    QSaveFile file(recoveryFile());
    if (file.open(QIODevice::WriteOnly)) {
        file.write(m_editor->toMarkdown(true).toUtf8());    // pictures by absolute path
        file.commit();
    }
}

void MainWindow::clearRecovery()
{
    QFile::remove(recoveryFile());
}

bool MainWindow::restoreFrom(const QString &file, const QString &path)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    m_editor->loadMarkdown(QString::fromUtf8(f.readAll()), path, true);
    m_editor->document()->setModified(true);
    updateTitle();
    updateWords();
    return true;
}

bool MainWindow::offerRecovery()
{
    QFileInfoList leftovers;
    for (const QFileInfo &fi : QDir(recoveryDir()).entryInfoList({"untitled-*.md"}, QDir::Files, QDir::Time)) {
        if (jotterRuns(fi.completeBaseName().section('-', 1)))
            continue;       // that window is still open
        leftovers.append(fi);
    }
    if (leftovers.isEmpty())
        return false;
    // Every one of them is offered: each window that went down had its own.
    // The newest comes back in this window, the others in windows of their own.
    const QFileInfo newest = leftovers.first();
    QMessageBox box(QMessageBox::Question, tr("Jotter"),
                    leftovers.size() == 1
                        ? tr("An unsaved document from %1 was left behind when Jotter closed unexpectedly. Restore it?")
                              .arg(QLocale().toString(newest.lastModified(), QLocale::ShortFormat))
                        : tr("%1 unsaved documents were left behind when Jotter closed unexpectedly, the newest from %2. Restore them?")
                              .arg(leftovers.size()).arg(QLocale().toString(newest.lastModified(), QLocale::ShortFormat)),
                    QMessageBox::NoButton, this);
    QPushButton *restore = box.addButton(tr("Restore"), QMessageBox::AcceptRole);
    QPushButton *discard = box.addButton(tr("Discard"), QMessageBox::DestructiveRole);
    box.addButton(tr("Not Now"), QMessageBox::RejectRole);      // asked again at the next start
    box.setDefaultButton(restore);
    box.exec();
    if (box.clickedButton() == discard) {
        for (const QFileInfo &fi : leftovers)
            QFile::remove(fi.absoluteFilePath());
        return true;
    }
    if (box.clickedButton() != restore)
        return true;
    if (restoreFrom(newest.absoluteFilePath(), QString())) {
        writeRecovery();        // this window's own copy, before the one it came from goes
        QFile::remove(newest.absoluteFilePath());
    }
    for (int i = 1; i < leftovers.size(); ++i)      // (each of those removes its leftover once it has it)
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {"--restore", leftovers[i].absoluteFilePath()});
    return true;
}

// The welcome tour: by itself the first time each version starts (a new
// install, or an update), and from Help > Welcome Tour. It is a copy of the
// user's own, so that its cells run and its boxes tick and stay ticked; a new
// version's tour takes the place of the last one's.
void MainWindow::welcome(bool always)
{
    const QString version = QCoreApplication::applicationVersion();
    if (!always && m_settings.contains("welcomed") && m_settings.value("welcomed").toString() == version)
        return;
    m_settings.setValue("welcomed", version);
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/welcome";
    const QString path = dir + "/Welcome to Jotter.md";
    if (!QFile::exists(path) || m_settings.value("welcomeCopy").toString() != version) {
        QFile tour(":/welcome.md");
        QSaveFile copy(path);
        if (!QDir().mkpath(dir) || !tour.open(QIODevice::ReadOnly) || !copy.open(QIODevice::WriteOnly))
            return;
        copy.write(tour.readAll());     // (written, not copied: a copy of a resource cannot be written to)
        if (!copy.commit())
            return;
        m_settings.setValue("welcomeCopy", version);
    }
    if (pristine())
        open(path);
    else
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {path});
}

// Started with --restore: a leftover from a window that went down, as an
// untitled document of this window's own (see offerRecovery).
void MainWindow::restoreLeftover(const QString &file)
{
    if (!QFileInfo(file).absolutePath().startsWith(recoveryDir()) || !restoreFrom(file, QString()))
        return;
    writeRecovery();
    QFile::remove(file);
}

}  // namespace jot
