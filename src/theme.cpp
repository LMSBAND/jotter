#include "theme.h"

#include <QBuffer>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QImageReader>
#include <QPalette>
#include <QScreen>
#include <cmath>

namespace jot {

const QVector<Scheme> &schemes()
{
    static const QVector<Scheme> all = {
        //                    ground     deep       panel      bar        accent     hot        mark       button     well       ink
        {"LMS",              "#1a1a2e", "#10101c", "#16213e", "#008080", "#00FFFF", "#FF00FF", "#FFFF00", "#C0C0C0", "#000000", "#00FF00"},
        {"Black and White",  "#000000", "#000000", "#141414", "#303030", "#FFFFFF", "#707070", "#FFFFFF", "#D0D0D0", "#000000", "#FFFFFF"},
        {"Autumn",           "#24140a", "#170c05", "#331c0d", "#8f3b12", "#f4a836", "#b02a1f", "#ffe0a3", "#dcc9ac", "#140a04", "#f4c063"},
        {"Halloween",        "#0b0b0b", "#000000", "#170f20", "#4a148c", "#ff7a00", "#7b2cbf", "#a7ff3c", "#c9c9c9", "#000000", "#a7ff3c"},
        {"Winter Solstice",  "#0b1728", "#060d18", "#11233c", "#24527d", "#bfe6ff", "#5a5fc7", "#ffffff", "#dde8f2", "#050c16", "#8dffcf"},
        {"Summer Solstice",  "#0b3a53", "#072636", "#0e4a69", "#c85a00", "#ffd23f", "#e23e6b", "#fff3b0", "#ffe7bd", "#062434", "#ffd23f"},
    };
    return all;
}

static int g_scheme = 0;

const Scheme &scheme()
{
    return schemes()[g_scheme];
}

void setScheme(const QString &name)
{
    g_scheme = 0;
    for (int i = 0; i < schemes().size(); ++i)
        if (schemes()[i].name.compare(name, Qt::CaseInsensitive) == 0)
            g_scheme = i;
}

QIcon icon(const QString &name)
{
    if (name.isEmpty())
        return QIcon();
    QFile file(":/icons/" + name + ".svg");
    if (!file.open(QIODevice::ReadOnly))
        return QIcon::hasThemeIcon(name) ? QIcon::fromTheme(name) : QIcon();
    // Breeze draws its symbols in one colour: make that the colour things are written in around the page.
    QByteArray svg = file.readAll();
    svg.replace("#232629", scheme().accent.toLatin1());
    QIcon out;
    for (const int size : {22, 44, 88}) {
        QBuffer buffer(&svg);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "svg");
        reader.setScaledSize(QSize(size, size));
        const QImage image = reader.read();
        if (!image.isNull())
            out.addPixmap(QPixmap::fromImage(image));
    }
    return out;
}

QString chrome()
{
    // (Courier Prime is part of Jotter: the same letters on every machine)
    const QString family = fontOf(faceNamed("Courier Prime"), 10).family();
    // Written out in the LMS colours; in another scheme each is that scheme's
    // colour for the same thing. (Black is where something is typed when it is
    // a background, and the black written on a button otherwise.)
    QString sheet = QStringLiteral(R"(
QMainWindow { background: #1a1a2e; }
QMenuBar { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #008080, stop:1 #16213e); color: #FFFFFF;
           border-bottom: 3px solid #00FFFF; padding: 4px 8px; font-family: "%1"; font-weight: bold; }
QMenuBar::item { background: transparent; color: #FFFFFF; border: 2px solid #FFFFFF; padding: 4px 14px; margin: 9px 5px; }
QMenuBar::item:selected { background: #FF00FF; }
QMenuBar::item:pressed { background: #00FFFF; color: #000000; border-color: #00FFFF; }
QMenuBar QPushButton#notice { background: transparent; color: #FFFFFF; border: 2px solid #FFFFFF; padding: 4px 14px; font-family: "%1"; font-weight: bold; }
QMenuBar QPushButton#notice:hover { background: #FF00FF; }
QMenuBar QPushButton#notice:pressed { background: #00FFFF; color: #000000; border-color: #00FFFF; }
QMenu { background: #16213e; color: #00FFFF; border: 2px solid #00FFFF; padding: 4px; font-family: "%1"; }
QMenu::item { padding: 5px 26px 5px 30px; background: transparent; }
QMenu::item:selected { background: #FF00FF; color: #FFFFFF; }
QMenu::item:disabled { color: #808080; }
QMenu::separator { height: 2px; background: #008080; margin: 4px 8px; }
QMenu::icon { left: 6px; }
QMenu::indicator { width: 11px; height: 11px; left: 7px; border: 2px solid #808080; background: #000000; }
QMenu::indicator:checked { border-color: #00FF00; background: #00FF00; }
QToolBar { background: #16213e; border: none; border-bottom: 2px solid #808080; padding: 4px 6px; spacing: 3px; }
QToolBar::separator { width: 2px; background: #008080; margin: 4px 5px; }
QToolBar QToolButton { background: transparent; color: #00FFFF; border: 2px solid transparent; padding: 3px; font-family: "%1"; font-weight: bold; }
QToolBar QToolButton:hover { background: #008080; border-color: #00FFFF; }
QToolBar QToolButton:pressed, QToolBar QToolButton:checked { background: #FF00FF; border: 2px inset #FF00FF; }
QToolBar QToolButton::menu-indicator { image: none; }
QToolBar QToolButton#qt_toolbar_ext_button { background: #C0C0C0; border: 2px outset #C0C0C0; }
QWidget#findBar { background: #16213e; border-top: 2px solid #808080; }
QWidget#findBar QLineEdit { background: #000000; color: #00FF00; border: 2px inset #808080; padding: 4px; selection-background-color: #FF00FF; font-family: "%1"; }
QWidget#findBar QToolButton { background: transparent; color: #00FFFF; border: 2px solid #008080; padding: 3px 8px; font-family: "%1"; font-weight: bold; }
QWidget#findBar QToolButton:hover { background: #008080; border-color: #00FFFF; }
QWidget#findBar QToolButton:pressed { background: #FF00FF; }
QDockWidget QToolButton { background: #C0C0C0; color: #000000; border: 2px outset #C0C0C0; padding: 2px 4px; font-family: "%1"; }
QDockWidget QToolButton#eraser { min-width: 4em; }
QDockWidget QToolButton:hover { background: #00FFFF; }
QDockWidget QToolButton:pressed, QDockWidget QToolButton:checked { background: #FF00FF; border-style: inset; }
QDockWidget QToolButton:disabled { background: #808080; color: #404040; }
QToolBar QComboBox, QDialog QComboBox, QDockWidget QComboBox { background: #000000; color: #00FF00; border: 2px inset #808080; padding: 3px 6px;
           selection-background-color: #FF00FF; font-family: "%1"; }
QComboBox QAbstractItemView { background: #000000; color: #00FF00; selection-background-color: #FF00FF; selection-color: #FFFFFF; border: 2px solid #00FFFF; }
QStatusBar { background: #16213e; color: #C0C0C0; border-top: 3px solid #00FFFF; font-family: "%1"; }
QStatusBar::item { border: none; }
QStatusBar QLabel { background: transparent; color: #C0C0C0; font-family: "%1"; padding: 0 6px; }
QStatusBar QLabel#seen { color: #FFFF00; }
QStatusBar QLabel#named { color: #00FFFF; }
QDockWidget { color: #FFFF00; font-family: "%1"; font-weight: bold; }
QDockWidget::title { background: #008080; padding: 6px 8px; border-bottom: 2px solid #00FFFF; }
QDockWidget > QWidget { background: #1a1a2e; color: #00FFFF; font-family: "%1"; }
QDockWidget QLabel { background: transparent; color: #00FFFF; font-family: "%1"; }
QDockWidget QTabWidget::pane { border: none; border-top: 2px solid #008080; }
QDockWidget QTabBar { font-family: "%1"; font-weight: bold; }
QDockWidget QTabBar::tab { background: #16213e; color: #00FFFF; border: 2px solid #008080; padding: 4px 12px; margin: 4px 0 0 4px; }
QDockWidget QTabBar::tab:hover { border-color: #00FFFF; }
QDockWidget QTabBar::tab:selected { background: #FF00FF; color: #FFFFFF; border-color: #FF00FF; }
QDockWidget QAbstractItemView, QDialog QAbstractItemView { background: #1a1a2e; color: #00FFFF; border: none; font-family: "%1";
           selection-background-color: #FF00FF; selection-color: #FFFFFF; }
QHeaderView::section { background: #008080; color: #FFFFFF; border: 1px solid #16213e; padding: 4px; font-family: "%1"; font-weight: bold; }
QDialog { background: #1a1a2e; border: 3px solid #00FFFF; }
QDialog QLabel, QDialog QCheckBox, QDialog QRadioButton, QDialog QGroupBox { background: transparent; color: #00FFFF; font-family: "%1"; }
QDialog QPushButton, QDockWidget QPushButton { background: #C0C0C0; color: #000000; border: 2px outset #C0C0C0; padding: 6px 14px;
           font-family: "%1"; font-weight: bold; }
QDialog QPushButton:hover, QDockWidget QPushButton:hover { background: #00FFFF; }
QDialog QPushButton:pressed, QDockWidget QPushButton:pressed { border-style: inset; }
QDialog QPushButton:disabled, QDockWidget QPushButton:disabled { background: #808080; color: #404040; }
QDialog QPushButton:default { background: #FF00FF; color: #FFFFFF; border-color: #FF00FF; }
QDialog QPushButton:default:hover { background: #FFFF00; color: #000000; }
QDialog QLineEdit, QDialog QPlainTextEdit, QDialog QSpinBox, QDockWidget QLineEdit { background: #000000; color: #00FF00; border: 2px inset #808080;
           padding: 4px; selection-background-color: #FF00FF; font-family: "%1"; }
QDialog#photo QToolButton { background: #C0C0C0; color: #000000; border: 2px outset #C0C0C0; padding: 3px 6px; font-family: "%1"; }
QDialog#photo QToolButton:hover { background: #00FFFF; }
QDialog#photo QToolButton:pressed, QDialog#photo QToolButton:checked { background: #FF00FF; border-style: inset; }
QDialog#photo QToolButton:disabled { background: #808080; color: #404040; }
QDialog QTextBrowser { background: #16213e; color: #C0C0C0; border: none; }
QDialog QProgressBar { background: #000000; border: 2px inset #808080; text-align: center; color: #FFFFFF; }
QDialog QProgressBar::chunk { background: #FF00FF; }
QScrollBar:vertical { background: #16213e; width: 16px; }
QScrollBar::handle:vertical { background: #008080; min-height: 30px; border: 2px outset #008080; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar:horizontal { background: #16213e; height: 16px; }
QScrollBar::handle:horizontal { background: #008080; min-width: 30px; border: 2px outset #008080; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: #16213e; }
QToolTip { background: #000000; color: #00FFFF; border: 1px solid #00FFFF; font-family: "%1"; }
)").arg(family);
    const Scheme &to = scheme(), &from = schemes().first();
    if (&to == &from)
        return sheet;
    sheet.replace(QLatin1String("background: #000000"), QLatin1String("background: @well"));
    const QVector<QPair<QString, QString>> colours = {
        {from.ground, to.ground}, {from.panel, to.panel}, {from.bar, to.bar}, {from.accent, to.accent}, {from.hot, to.hot},
        {from.mark, to.mark}, {from.button, to.button}, {from.ink, to.ink}, {"@well", to.well},
    };
    QString out;
    out.reserve(sheet.size());
    for (int i = 0; i < sheet.size();) {            // in one pass: a colour put in is not taken for one to be changed
        bool put = false;
        for (const auto &colour : colours) {
            if (sheet.midRef(i, colour.first.size()).compare(colour.first, Qt::CaseInsensitive) == 0) {
                out += colour.second;
                i += colour.first.size();
                put = true;
                break;
            }
        }
        if (!put)
            out += sheet[i++];
    }
    return out;
}

static QString pick(const QStringList &candidates, const QString &fallback)
{
    const QStringList have = QFontDatabase().families();
    for (const QString &name : candidates)
        if (have.contains(name))
            return name;
    return fallback;
}

static qreal pxPerPt()
{
    const QScreen *screen = QGuiApplication::primaryScreen();
    return (screen ? screen->logicalDotsPerInchY() : 96.0) / 72.0;
}

// ---- faces --------------------------------------------------------------------

const QVector<Face> &faces()
{
    auto files = [](const QString &stem, const QStringList &styles, const QString &ext = QStringLiteral(".ttf")) {
        QStringList out;
        for (const QString &style : styles)
            out << stem + style + ext;
        return out;
    };
    const QStringList four = {"Regular", "Italic", "Bold", "BoldItalic"};
    // (the sizes: x-heights brought to about half an em, which is where the system fonts have theirs)
    static const QVector<Face> all = {
        {"Default", QString(), {}, 1.0, QString()},
        {"Roboto", "Roboto", files("roboto/Roboto-", four), 1.0, "sans-serif"},
        {"Atkinson Hyperlegible", "Atkinson Hyperlegible Next", files("atkinson/AtkinsonHyperlegibleNext-", four), 1.03, "sans-serif"},
        {"EB Garamond", "EB Garamond", files("ebgaramond/EBGaramond-", four), 1.16, "serif"},
        {"Source Serif", "Source Serif 4", files("sourceserif/SourceSerif4-", {"Regular", "It", "Bold", "BoldIt"}), 1.06, "serif"},
        // (Computer Modern is what formulas are set in: at this size the text is exactly as big as they are)
        {"Computer Modern", "CMU Serif", files("cmu/cmun", {"rm", "ti", "bx", "bi"}, ".otf"), 1.15, "serif"},
        {"Courier Prime", "Courier Prime", files("courierprime/CourierPrime-", four), 1.04, "monospace"},
        {"Comic Relief", "Comic Relief", files("comicrelief/ComicRelief-", {"Regular", "Bold"}), 0.97, "cursive"},
    };
    return all;
}

const Face &faceNamed(const QString &name)
{
    const QString wanted = name.trimmed();
    for (const Face &face : faces())
        if (face.builtIn() && face.name.compare(wanted, Qt::CaseInsensitive) == 0)
            return face;
    return faces().first();
}

// The family Qt has a built-in face under. Its files are handed to Qt the first
// time it is asked for, so starting up costs nothing for faces not in use.
static QString familyOf(const Face &face)
{
    static QHash<QString, QString> known;
    auto it = known.constFind(face.name);
    if (it == known.constEnd()) {
        QString family;
        for (const QString &file : face.files) {
            const int id = QFontDatabase::addApplicationFont(":/fonts/" + file);
            if (family.isEmpty() && id >= 0)
                family = QFontDatabase::applicationFontFamilies(id).value(0);
        }
        it = known.insert(face.name, family);
    }
    return *it;
}

QFont fontOf(const Face &face, qreal pointSize)
{
    const QString family = face.builtIn() ? familyOf(face) : QString();
    QFont font = family.isEmpty() ? QGuiApplication::font() : QFont(family);
    font.setPointSizeF(pointSize * (family.isEmpty() ? 1.0 : face.scale));
    return font;
}

void Theme::setFace(const Face &face)
{
    const QString family = face.builtIn() ? familyOf(face) : QString();
    body = family.isEmpty() ? ui : family;
    bodyScale = family.isEmpty() ? 1.0 : face.scale;
    bodyHint = QFont::AnyStyle;
    leading = 1.0;
    if (family.isEmpty())
        return;
    // (for the letters a face lacks: borrowed from a font of the same kind)
    bodyHint = face.generic == "serif" ? QFont::Serif : face.generic == "monospace" ? QFont::Monospace : QFont::SansSerif;
    // Fonts differ a lot in how tall they say a line is. Every built-in face is
    // given the line of one that says 1.2 em, so that changing face changes the
    // letters and not how much room the text takes. (Measured at zoom 1, in
    // whole pixels as the layout does: spacing is kept in the document, and
    // must not follow zoom.)
    QFont probe(family);
    probe.setPointSizeF(size * bodyScale);
    const QFontMetricsF fm(probe);
    const qreal natural = std::ceil(fm.ascent() + fm.descent() + fm.leading());
    if (natural > 0)
        leading = std::round(1.2 * size * pxPerPt()) / natural;
}

bool Theme::systemIsDark()
{
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

Theme::Theme(bool isDark) : dark(isDark)
{
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    ui = body = pick({"Inter", "Noto Sans", "Ubuntu"}, QGuiApplication::font().family());
#ifdef Q_OS_WIN
    // (what Windows itself answers is Courier New)
    mono = pick({"Cascadia Mono", "Consolas", "Lucida Console", "Liberation Mono", "DejaVu Sans Mono"}, fixed.family());
#else
    mono = QFontInfo(fixed).fixedPitch()
        ? fixed.family()
        : pick({"Hack", "JetBrains Mono", "DejaVu Sans Mono", "Ubuntu Mono", "Liberation Mono"}, "monospace");
#endif

    const QColor highlight = QGuiApplication::palette().color(QPalette::Highlight);
    if (dark) {
        canvas = scheme().deep;     // (the desk the page lies on: the window's own colour, a shade down under dark paper)
        paper = "#1e1e1e";
        text = "#dcdcdc";
        muted = "#8f959e";
        codeBg = "#272727";
        codeBorder = "#383838";
        inlineBg = "#2e2e2e";
        error = "#f28b82";
        link = "#8ab4f8";
        accent = highlight.lightness() > 110 ? highlight : QColor("#8ab4f8");
    } else {
        canvas = scheme().ground;
        paper = "#ffffff";
        text = "#1f2328";
        muted = "#6b7280";
        codeBg = "#f5f6f8";
        codeBorder = "#dcdfe4";
        inlineBg = "#eef0f2";
        error = "#c5221f";
        link = "#1a5fb4";
        accent = highlight.lightness() < 150 ? highlight : QColor("#1a73e8");
    }
    rule = codeBorder;
    spell = "#e5534b";
}

qreal Theme::em() const
{
    return pt() * pxPerPt();
}

qreal Theme::layoutEm() const
{
    return zoom > 0 ? em() / zoom : em();
}

QFont Theme::bodyFont(qreal scale) const
{
    QFont f(body);
    if (bodyHint != QFont::AnyStyle)
        f.setStyleHint(bodyHint);
    f.setPointSizeF(bodyPt() * scale);
    return f;
}

QFont Theme::uiFont(qreal scale) const
{
    QFont f(ui);
    f.setPointSizeF(pt() * scale);
    return f;
}

QFont Theme::monoFont(qreal scale) const
{
    QFont f(mono);
    f.setStyleHint(QFont::Monospace);
    f.setPointSizeF(monoPt() * scale);
    return f;
}

qreal Theme::headingScale(int level)
{
    static const qreal scales[] = {2.0, 1.5, 1.25, 1.1, 1.0, 1.0};
    return scales[qBound(1, level, 6) - 1];
}

}  // namespace jot
