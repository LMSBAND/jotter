// Markdown <-> document.
//
// The file on disk is plain Markdown that renders sensibly anywhere:
//
//     ```python                    a code cell
//     print(6 * 7)
//     ```
//
//     ```output                    what it printed (```error for a traceback)
//     42
//     ```
//
//     ![output](notes.assets/out-3fa1c2d4e5f6.png)      a figure a cell produced
//
//     <!--cell python              a cell whose code is hidden in the document
//     plt.plot(x, y)
//     -->
//
//     $e^{i\pi} = -1$              math, inline or $$display$$
//
//     <!--storyboard k3:12,30,40,52-->     the storyboard frame of the line above it, and what is drawn there
//
//     <!--font: EB Garamond-->     the face the document is set in (last line; none for the default)
//
// A screenplay ends in <!--script--> and its paragraphs are read the way
// Fountain reads them, so the file is one a screenwriting program opens too:
//
//     INT. KITCHEN - NIGHT         a scene heading (.ANYTHING ELSE with a full stop before it)
//
//     Rain on the window.          action (!SOMETHING THAT LOOKS LIKE ANOTHER PART with a ! before it)
//
//     MARA                         who speaks: capitals, and lines right under it (otherwise @MARA)
//     (not looking up)             how: a parenthetical
//     You're late.                 what they say
//
//     CUT TO:                      a transition (> ANYTHING NOT ENDING IN TO: as a quote)
//
// Reading goes through md4c (CommonMark + tables, strikethrough, task lists,
// math), so any Markdown opens. Writing checks itself: every paragraph is parsed
// back and compared, and if the pretty form would not round-trip it is written
// again with HTML tags / full escaping. Formatting is never silently lost.
#pragma once

#include "model.h"

#include <QSet>
#include <QStringList>

namespace jot {

class AssetStore;

// ---- inline content --------------------------------------------------------
struct Atom {
    enum Type { None, Image, Math, Value } type = None;
    QString src;            // image source, LaTeX for math, or a live value's expression (its value is alt)
    QString alt;
    qreal width = 0;
    bool display = false;   // math: display style
    QString image;          // live value: the picture it came to, if it is one (a picture's source)
    bool operator==(const Atom &o) const;
};

// A stretch of inline content: styled text, or one object (atom).
struct Run {
    QString text;
    Styles styles;
    QString href;
    Atom atom;
    QString color, mark;    // text colour, highlight: "#rrggbb", or none
    bool isAtom() const { return atom.type != Atom::None; }
    bool operator==(const Run &o) const;
};
using Runs = QVector<Run>;

// ---- parsed Markdown -------------------------------------------------------
struct MdBlock {
    enum Type { Paragraph, Heading, CodeBlock, HtmlBlock, Rule, ListOpen, ListClose,
                ItemOpen, ItemClose, QuoteOpen, QuoteClose, Table } type = Paragraph;
    int level = 0;                  // Heading
    bool ordered = false;           // ListOpen
    int task = 0;                   // ItemOpen: 0 plain, 1 unchecked, 2 checked
    QString info;                   // CodeBlock: fence info string
    QString text;                   // CodeBlock / HtmlBlock: raw content
    Runs runs;                      // Paragraph / Heading
    QVector<QVector<Runs>> rows;    // Table
};
// (lines: a paragraph of the text itself keeps where its lines end, as a run "\n" -- how a script is read)
QVector<MdBlock> parseMarkdown(const QString &text, bool lines = false);

// A paragraph of a script as the parts it is: a scene heading, a transition,
// action, or a speech (who, how, what). `paragraph` is one read with lines.
struct ScriptPart {
    Kind kind;
    Runs runs;
};
QVector<ScriptPart> scriptParts(const Runs &paragraph);

// YAML front matter is kept verbatim: returns it (or ""), puts the rest in *body.
QString splitFrontMatter(const QString &text, QString *body);

// ---- document -> Markdown ---------------------------------------------------
class MarkdownWriter
{
public:
    explicit MarkdownWriter(const QTextDocument *doc, const AssetStore *store = nullptr, bool absolute = false,
                            const QString &frontMatter = QString());
    QString text();

    QSet<QString> assets;       // names of every "asset:" picture written
    int modeUsed = 0;           // deepest fallback inlineText() needed (0 = plain Markdown); for tests

    Runs runsOf(const QTextBlock &block) const;
    enum { OneLine = 1, Cell = 2 };      // flags: no raw line breaks / inside a table cell
    QString inlineText(Runs runs, int flags = 0, int heading = 0, int mode = 0);     // mode: start at that fallback
    static Runs prepared(const Runs &runs);     // runs in the form they will read back in

private:
    struct Item { QTextBlock block; QTextTable *table = nullptr; };
    void collect(QTextFrame *frame, QVector<Item> &items) const;
    Kind kind(const QTextBlock &b) const;
    QString lang(const QTextBlock &b) const;
    QString fileSrc(const QString &src);
    static QString board(const QTextBlock &b, bool alone = false);
    QString atomText(const Atom &a, bool html) const;
    struct Escape { bool oneLine, cell, everything, tilde, dollar; };
    QString emitRuns(const Runs &runs, int mode, const Escape &esc) const;
    QString table(QTextTable *t);
    QString list(const QVector<Item> &items, int &i);
    QString script(const QVector<Item> &items, int &i);
    static QString fence(const QString &info, const QStringList &lines);

    const QTextDocument *m_doc;
    const AssetStore *m_store;
    bool m_absolute;
    QString m_front;
};

// ---- Markdown -> document ---------------------------------------------------
class MarkdownReader
{
public:
    explicit MarkdownReader(const QTextCursor &cursor, AssetStore *store = nullptr, bool importImages = false);
    void read(const QString &text);         // into an empty block: everything becomes blocks
    void insert(const QString &text);       // paste: a single paragraph goes inline
    void insertRuns(const Runs &runs);
    QTextCursor cursor() const { return m_c; }
    QString baseDir;            // where relative picture paths in the text are relative to (importing a file)
    QString face;               // the text face the Markdown asked for, if it did (see loadMarkdown)
    bool script;                // the text is a script's: it says so, or it is going into one

private:
    void begin(const QTextBlockFormat &fmt);
    void lines(const QTextBlockFormat &fmt, const QString &text);
    void paragraph(Runs runs);
    void imageBlock(Runs runs);
    void fence(const QString &info, const QString &content);
    void html(const QString &content);
    void board(const QString &drawing, bool alone);
    void table(const MdBlock &block);
    void blocks(const QVector<MdBlock> &blocks);

    struct ListCtx { bool ordered; QTextList *list; };
    QTextCursor m_c;
    AssetStore *m_store;
    bool m_import;              // copy foreign pictures in (pasting)
    bool m_parts;               // the document being written into is a script: its paragraphs are a script's parts
    bool m_fresh = true;        // the cursor's block is empty and ours to use
    QVector<ListCtx> m_lists;
    bool m_itemOpen = false;
    int m_itemTask = 0;
    int m_quote = 0;
    int m_align = 0;            // inside <div align="...">: how its paragraphs are aligned
};

// The line that records a document's text face ("" for the default one, which needs none).
QString faceComment(const QString &face);
extern const char *const kScriptComment;        // ...and the one that says it is a script

// The line that records a storyboard frame. It belongs to the line written
// before it; `alone` says that line is empty (which Markdown has no way to
// write), so the frame gets a line of its own when it is read.
QString boardComment(const QString &drawing, bool alone = false);

// Replace the document's content (and its text face) with Markdown's. Returns the front matter.
QString loadMarkdown(QTextDocument *doc, const QString &text, AssetStore *store = nullptr, bool importImages = false);

}  // namespace jot
