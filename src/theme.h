// Fonts, colours and sizes. The document holds meaning; this decides how it looks.
#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QString>
#include <QStringList>
#include <QVector>

namespace jot {

// An icon by its freedesktop name: Jotter's built-in copy, in the colour of
// the window around the page (else the desktop's, if Jotter has none).
QIcon icon(const QString &name);

// The colours of everything around the page. The first scheme is the LMS
// programs' own, as Bridge Burner has them; the others are for whoever would
// rather look at something else (View > Colours).
struct Scheme {
    QString name;       // in the menu and in the settings
    QString ground;     // the window, and the desk the page lies on
    QString deep;       // ...the desk under dark paper
    QString panel;      // bars, menus, lists
    QString bar;        // the top of the window, the heads of lists (white is written on it)
    QString accent;     // what is written and drawn on the ground: text, icons, frames
    QString hot;        // what is under the mouse, or picked (white is written on it)
    QString mark;       // what stands out: the head of a list, Seen Before
    QString button;     // buttons, and the quiet text at the foot (black is written on it)
    QString well;       // where something is typed
    QString ink;        // ...and what is typed there
};
const QVector<Scheme> &schemes();
const Scheme &scheme();                     // the one in force
void setScheme(const QString &name);        // (one that is not known: the first)

// How everything around the page looks, in the scheme in force: a style sheet
// for the window. The page is the document's own, and is not in it.
QString chrome();

constexpr int PageWidth = 860;      // logical px of "paper"
constexpr int PageMargin = 70;      // px between the paper edge and the text

// A text face a document can be set in. The first is the system's own text
// font; the others are part of Jotter (data/fonts), so a document set in one
// looks the same on every machine and in what is exported from it.
struct Face {
    QString name;           // in the menu, and in the file: <!--font: EB Garamond-->
    QString family;         // the font family behind it
    QStringList files;      // regular, italic, bold, bold italic (two for a family without italics)
    qreal scale = 1.0;      // type size next to the system font's, so that the letters look as big
    QString generic;        // what CSS calls this kind of face
    bool builtIn() const { return !files.isEmpty(); }
};
const QVector<Face> &faces();
const Face &faceNamed(const QString &name);     // the system's for a name that is not one of them
QFont fontOf(const Face &face, qreal pointSize);    // for showing a face's name in itself

struct Theme {
    explicit Theme(bool dark = false);

    bool dark;
    QString ui;             // the system's text font: labels, and the text of a document that names no face
    QString body, mono;     // font families
    qreal bodyScale = 1.0;  // the document's face: its type size next to the system font's...
    qreal leading = 1.0;    // ...and its line height, likewise (see setFace)
    QFont::StyleHint bodyHint = QFont::AnyStyle;
    qreal size = 11.0;      // body point size
    qreal zoom = 1.0;

    QColor canvas, paper, text, muted, codeBg, codeBorder, inlineBg, error, link, accent, rule, spell;

    void setFace(const Face &face);

    qreal pt() const { return size * zoom; }
    qreal bodyPt() const { return pt() * bodyScale; }
    qreal monoPt() const { return pt() * 0.9; }
    qreal em() const;                       // body font size in logical px
    qreal layoutEm() const;                 // the same at zoom 1: spacing is stored in the document, so it must not follow zoom
    QFont bodyFont(qreal scale = 1.0) const;
    QFont monoFont(qreal scale = 1.0) const;
    QFont uiFont(qreal scale = 1.0) const;
    static qreal headingScale(int level);

    static bool systemIsDark();
};

}  // namespace jot
