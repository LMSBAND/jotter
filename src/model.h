// Document semantics.
//
// A Jotter document is a plain QTextDocument. What a block *is* (code, output,
// heading, quote...) lives in a few QTextBlockFormat properties, and inline
// meaning lives in ordinary character formats (bold, italic, fixed pitch =
// inline code). Nothing in the document knows about colours or fonts: the theme
// supplies those at highlight/paint time, and normalize() derives spacing from
// structure.
#pragma once

#include <QPoint>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextTable>
#include <QVector>

namespace jot {

enum Prop {
    PKind = QTextFormat::UserProperty + 1,  // block: a Kind
    PLang,                                  // code block / fold object: fence info ("python", "bash"...)
    PErr,                                   // output block: this is an error/traceback
    PCell,                                  // code block: which cell a line belongs to, so that two cells
                                            // of the same language can sit next to each other
    PBoard,                                 // block: this line has a storyboard frame; what is drawn in it (see Stroke)
    PAlign,                                 // paragraph / heading: how it is aligned, if not to the left
                                            // (Qt::AlignHCenter, Qt::AlignRight or Qt::AlignJustify)
    PSrc = QTextFormat::UserProperty + 10,  // figure: "asset:name", a path relative to the document, or a URL
    PWidth,                                 // figure: display width in logical px (0 = natural)
    PAlt,                                   // figure: alt text
    PTex,                                   // math: LaTeX source
    PDisplay,                               // math: display (centred, own line) rather than inline
    PCode,                                  // fold object: the hidden cell's source
    PRaw,                                   // inline text written back to Markdown verbatim (unknown HTML)
    PExpr,                                  // live value: the Python expression it shows
    PValue,                                 // live value: what that came to, the last time it was worked out
    PFail,                                  // live value: why it could not be worked out the last time ("" if it could)
                                            // (a live value that came to a picture has it as PSrc)
    PColor,                                 // text: its colour, "#rrggbb" (none: the theme's)
    PMark,                                  // text: the colour it is highlighted in, "#rrggbb"
    PFace = QTextFormat::UserProperty + 30, // the document (its root frame): the text face it is set in, by name
    PScript,                                // the document: it is a screenplay
};

enum Kind { Para, Code, Output, Raw, Fold, Rule, Quote, Heading,
            Scene, Character, Paren, Dialogue, Transition };    // the parts of a screenplay (its action is Para)

// Inline objects: each occupies one QChar::ObjectReplacementCharacter in the text.
enum { ObjFigure = QTextFormat::UserObject + 1, ObjMath, ObjFold, ObjValue };

enum Style { Bold = 0x1, Italic = 0x2, Strike = 0x4, Underline = 0x8, CodeSpan = 0x10, RawSpan = 0x20 };
Q_DECLARE_FLAGS(Styles, Style)
Q_DECLARE_OPERATORS_FOR_FLAGS(Styles)

// ---- reading meaning ------------------------------------------------------
Kind kindOf(const QTextBlock &block);
QString langOf(const QTextBlock &block);
QString langName(const QString &info);          // 'python title="x"' / '{.python}' -> "python"
QString infoValue(const QString &info, const QString &name);     // 'python title="x"', "title" -> "x" ("": it has none)
QString withInfoValue(const QString &info, const QString &name, const QString &value);  // ...set, or taken out for ""
QString cellLabel(const QString &info);         // what a cell's tag says: its language, and the file it is from if it is linked
QString fileLanguage(const QString &path);      // the language a cell holding that file's text is in, going by its name
QTextTable *tableOf(const QTextBlock &block);
QVector<QTextFragment> fragments(const QTextBlock &block);
bool objectFormat(const QTextBlock &block, int objectType, QTextCharFormat *out = nullptr);
bool hasFigure(const QTextBlock &block);
bool loneObject(const QTextBlock &block, QTextCharFormat *out);   // the block is exactly one inline object
Styles stylesOf(const QTextCharFormat &format, QString *href = nullptr);

// The face the document's text is set in ("" = the system's own). It is kept
// in the document so that changing it is an edit like any other: it can be undone.
QString faceOf(const QTextDocument *doc);
void setFace(QTextDocument *doc, const QString &name);

// A screenplay ("script") is a document whose paragraphs are scene headings,
// action, who speaks, how (a parenthetical), what they say, and transitions.
// That it is one is kept in the document, like its face, and for the same
// reason. It is always set in Courier, sixty letters to the line: a page of
// that is about a minute on screen.
bool isScript(const QTextDocument *doc);
void setScript(QTextDocument *doc, bool on);
bool scriptKind(Kind kind);                     // one of the parts only a script has
QString textFace(const QTextDocument *doc);     // the face its text is shown in: a script's is not its own choice
constexpr qreal ScriptUnit = 0.624;     // em: a tenth of an inch on a script's page, which is one letter of its Courier
constexpr qreal ScriptLine = 1.2;       // em: one line of it, and the gap between its parts
constexpr int ScriptColumns = 60;       // letters across the page

// ---- making formats -------------------------------------------------------
QTextBlockFormat blockFmt(Kind kind = Para, int level = 0, const QString &lang = QString(), bool err = false);
QTextCharFormat charFmt(Styles styles, const QString &href = QString());
QTextCharFormat figureFmt(const QString &src, qreal width = 0, const QString &alt = QString());
QTextCharFormat mathFmt(const QString &tex, bool display);
// A live value: what a Python expression comes to, shown in the text and
// worked out again whenever cells run (see Editor::refreshValues).
QTextCharFormat valueFmt(const QString &expr, const QString &value);
QTextCharFormat foldFmt(const QString &lang, const QString &code);
QTextTableFormat tableFmt(int columns);
QTextTable *insertTable(QTextCursor &cursor, int rows, int columns);    // leaves no stray empty paragraph
void removeBlock(const QTextBlock &block);                             // neighbours keep their formats
bool emptyParagraph(const QTextBlock &block);                          // a plain, empty line of body text
bool alignable(const QTextBlock &block);                               // a paragraph or heading that can be centred etc.
QString alignName(int align);                                          // "center", "right", "justify", or "" (to the left)
int alignNamed(const QString &name);

// ---- runs and cells -------------------------------------------------------
// A "run" is a stretch of adjacent blocks drawn as one thing: the lines of a
// code block, the lines of its output, a multi-paragraph quote. A "cell" is a
// code run (or a folded cell) plus the output run right after it.
bool sameRun(const QTextBlock &a, const QTextBlock &b);
QTextBlock runFirst(QTextBlock block);
QTextBlock runLast(QTextBlock block);
QTextBlock cellHead(QTextBlock block);          // first code line / fold block of the cell, or invalid
QTextBlock cellTail(const QTextBlock &head);    // last block of the cell's source
void cellSource(const QTextBlock &head, QString *info, QString *code);
bool cellOutputs(const QTextBlock &head, QTextBlock *first, QTextBlock *last);
QTextBlock cellEnd(const QTextBlock &head);     // last block of the cell including its output
QVector<QTextBlock> cellHeads(const QTextDocument *doc);

// ---- the storyboard ----------------------------------------------------------
// A line can have a frame of the storyboard: a small sheet to doodle on, shown
// beside the page. The frame is kept in the line's block format, as text, so
// drawing in it is an edit like any other: it is saved with the document and
// can be undone.
//
// The text is one word per stroke of the pen: the pen (a letter for its colour,
// then its width), a colon, and the points it went through on a sheet BoardW
// wide and BoardH high:
//     k3:12,30,14,32,20,41 r6:300,200
constexpr int BoardW = 640, BoardH = 360;
constexpr char BoardInks[] = "krbgy";           // the paper's own ink (dark on light, light on dark), red, blue, green, yellow
struct Stroke {
    QChar ink = QLatin1Char('k');
    int width = 3;
    QVector<QPoint> points;
    bool operator==(const Stroke &o) const { return ink == o.ink && width == o.width && points == o.points; }
};
using Drawing = QVector<Stroke>;
Drawing parseDrawing(const QString &text);      // whatever does not read as a stroke is left out
QString drawingText(const Drawing &drawing);

bool hasBoard(const QTextBlock &block);
QString boardOf(const QTextBlock &block);
// The block that holds the frame for the line `block` is part of: the line
// itself, or the first line of the cell (or run, or speech of a script) it is
// in. None in a table.
QTextBlock boardHost(const QTextBlock &block);
void setBoard(const QTextBlock &block, const QString &drawing);
void clearBoard(const QTextBlock &block);

// ---- spacing --------------------------------------------------------------
// Margins depend on neighbours (the first line of a code block carries the
// band's top padding, the last list item carries the gap after the list), so
// they are recomputed around every edit rather than set once.
constexpr qreal PadV = 0.55;    // em of code-band padding above/below the text
constexpr qreal PadH = 0.9;     // em of code-band padding left/right

// (em: the body type size in px. leading: what the text face's own line height
// is to be multiplied by, see Theme::setFace.)
bool needsNormalize(const QTextDocument *doc, QTextBlock first, QTextBlock last, qreal em, qreal leading);
bool normalize(QTextDocument *doc, QTextBlock first, QTextBlock last, qreal em, qreal leading);

}  // namespace jot
