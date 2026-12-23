// The page you type on: a QTextEdit that knows about cells, figures and math.
//
// editor.cpp           what happens as you type, click and paste; painting
// editor_commands.cpp  the things menus and the toolbar ask for
#pragma once

#include "assets.h"
#include "kernel.h"
#include "model.h"
#include "objects.h"
#include "theme.h"

#include <QElapsedTimer>
#include <QSet>
#include <functional>
#include <QStringList>
#include <QTextEdit>

class QCompleter;
class QLocalServer;
class QStringListModel;

namespace jot {

class Renderer;
struct PhotoMarks;

class Editor : public QTextEdit
{
    Q_OBJECT
public:
    explicit Editor(QWidget *parent = nullptr);
    ~Editor() override;

    // ---- the document ------------------------------------------------------
    void loadMarkdown(const QString &text, const QString &path = QString(), bool importImages = false);
    QString toMarkdown(bool absolute = false, QSet<QString> *assets = nullptr) const;
    bool save(const QString &path, QString *error = nullptr);
    void showVersion(const QString &text, bool modified);  // the same document as it was at another save (see history.h)
    QString selectionMarkdown(const QTextCursor &cursor, bool wholeBlocks = false) const;   // wholeBlocks: as blocks, even just one
    AssetStore &store() { return m_store; }
    const AssetStore &store() const { return m_store; }
    QString frontMatter;

    // ---- looks -------------------------------------------------------------
    Theme theme;
    void applyTheme();
    QString face() const { return m_face; }     // the text face the document is set in, as the menu names it
    void setFace(const QString &name);          // an edit: it is saved with the document and can be undone
    bool isScript() const { return m_script; }  // the document is a screenplay (see model.h)
    void setScript(bool on);                    // an edit, likewise
    Renderer *renderer() const { return m_renderer; }
    Kernel *kernel() const { return m_kernel; }

    // ---- used by the object handlers ---------------------------------------
    ImageCache &images() { return m_images; }
    qreal availWidth(int pos) const;
    QHash<int, qreal> resizePreview;        // figure position -> width while its grip is dragged
    void noteObject(int pos, const QRectF &rect, int type);
    QImage mathImage(const QString &tex, bool display, const QColor &color, int width, int height);
    QString cellState(const QTextBlock &block) const;   // "", "queued" or "running"
    void deleteCell(const QTextBlock &head);            // the cell and what it printed (the x on its tag)
    // A cell and what it printed (pictures too), put somewhere else: before the
    // block at `before`, or at the end for -1. Moved, or copied (keep). One undo step.
    bool placeCell(const QTextBlock &head, int before, bool keep);
    void tagRects(const QTextBlock &head, QRectF *play, QRectF *label, QRectF *close) const;   // the tag on a cell, where its parts are
    void duplicateCell();
    void setInk(bool mark, const QString &color);       // text colour (or highlight) of the selection: "#rrggbb", "" for none
    QString currentInk(bool mark) const;
    void alignParagraphs(int align);                    // Qt::AlignLeft (none), AlignHCenter, AlignRight, AlignJustify
    int currentAlignment() const;                               // the cursor's cell, again, just below it
    void moveCell(int direction);                       // the cursor's cell, past what is above (-1) or below (1)
    QStringList completions();                          // what a code cell offers to finish, where the cursor is
    // The file or folder that a cell (or what it printed) names there: its path, or "".
    // line: the line of it that is named with it (plot.py:12:), or 0.
    QString fileAt(const QTextCursor &at, int *line = nullptr) const;
    void followLink(const QString &href);
    static bool isTextFile(const QString &path);        // a file, of text, not too long to be a cell
    static QString fileLanguage(const QString &path);   // the language a cell holding that file's text is in, going by its name
    void loadFileCell(const QString &path);             // a file's text as a new cell, below the one the cursor is in
    // A cell's code kept as a file in place of being in the document (frozen):
    // the file is written, and the cell becomes what runs it. For a bash or
    // a Python cell. false, and why: it was not done.
    static QString frozenSuffix(const QString &lang);   // ".sh", ".py", or "" (not a language that can be)
    bool freezeCell(const QTextBlock &head, const QString &path, QString *why);
    // What is selected in a cell's code, kept as an environment variable in
    // place of being in the document: its value (the text, without the quotes
    // around it); then swapped for what reads the variable in the cell's
    // language. false, and why: it cannot be.
    bool variableValue(QString *value, QString *why) const;
    bool swapForVariable(const QString &name, QString *why);
    static QString variableRead(const QString &lang, const QString &name);  // os.environ["NAME"], $NAME...; "": that language is not known to read one
    // A file of data (csv, Excel) read into a data frame: a cell that does it, below the one the cursor is in, and run.
    static bool isData(const QString &path);
    void insertDataCell(const QString &path);
    // A cell can be a function from a learned folder (recall.h); its fence line
    // says which. Each cell (or only the one at `only`) is offered to `fetch`,
    // which says what its fence line and its text are to be now (false: as they
    // are). quiet: the change is not something typed, and Undo goes through it
    // as through what a run printed. How many cells changed.
    using Fetch = std::function<bool(const QString &info, const QString &code, QString *newInfo, QString *newCode)>;
    int relink(const Fetch &fetch, bool quiet, const QTextBlock &only = QTextBlock());
    // A cell given to the page by a program that a cell runs (`jotter --put`,
    // as Claude does from a claude cell: see Kernel::page). It goes under the
    // running cell and what that printed - under the last one given in the
    // same run, so that they stand in the order they came - or, with nothing
    // running, under the cell the cursor is in. It is not something typed:
    // the cursor stays where it is, nothing runs it, and it is part of the
    // run's own undo step. What to say back to the program; ok: it is in.
    QString putCell(const QString &info, const QString &code, bool *ok = nullptr);
    // Claude is at work from its window (ClaudePanel), not from a cell: the cells it puts in go one under another,
    // from the cell the cursor was in, as those of a running cell do from that cell.
    void askingOutside(bool on) { m_outside = on; m_lastPut = QTextCursor(); }
    bool takesCells = true;     // (false: the file is a program shown as one cell, and a second would be written into it)
    // ...and the program's side of it: a cell given to the page at that door. What the page said back; ok: it was put in.
    static QString giveCell(const QString &page, const QString &info, const QString &code, bool *ok = nullptr);
    // A cell that is in the document already, given new text (`jotter --edit`). Which one is said by what it
    // says now: the `nth` (from 0) of the cells of that language whose text is `was`. So a cell that was
    // changed since whoever asks last read it is left alone. Not the running cell, nor one that follows a file.
    QString editCell(const QString &lang, const QString &was, int nth, const QString &code, bool *ok = nullptr);
    static QString giveEdit(const QString &page, const QString &lang, const QString &was, int nth, const QString &code,
                            bool *ok = nullptr);
    // The cell that `line` (from 1) is in, in a document's file: its language and text, and which of the
    // cells that say the same it is. False: no cell is at that line.
    static bool cellInFile(const QString &markdown, int line, QString *lang, QString *code, int *nth);

    // ---- the storyboard: frames to doodle in, each belonging to a line ------
    struct Board { QTextBlock block; QString drawing; };
    QVector<Board> boards() const;                      // in the order of their lines
    int boardAtCursor() const;                          // which of them is for the line the cursor is on, or -1
    int addBoard();                                     // a frame for that line (if it has none); which one it is, or -1 in a table
    void drawBoard(int index, const QString &drawing);  // what is drawn in a frame, replaced
    void removeBoard(int index);
    void showBoardLine(int index);                      // put the cursor on a frame's line

    // ---- what the cursor is in (for the toolbar) ---------------------------
    Kind currentKind() const;
    int currentHeading() const;
    bool hasStyle(Style style) const;
    int listState() const;                  // 0 none, 1 bullets, 2 numbers, 3 checklist
    bool cellBusy() const { return m_isRunning || !m_queue.isEmpty(); }
    qreal reelAngle() const;                        // how far round the running cell's tape reel is, in degrees
    bool hasVisibleCode() const;
    bool hasHiddenCode() const;
    QTextCharFormat formatAt(int pos) const;            // of the character at pos

public slots:
    void undoStep();
    void redoStep();
    // formatting
    void toggleStyle(jot::Style style);
    void setBlockKind(jot::Kind kind, int level = 0);
    void toggleList(bool ordered, bool checklist = false);
    void indentList(int delta);
    void clearFormatting();
    void editLink();
    // inserting
    void insertCell(const QString &code = QString(), const QString &lang = QString(), bool run = false);
    void insertImageFile(const QString &path);
    void insertImage(const QImage &image, const QString &alt = QString(), qreal pageShare = 0);
    // A picture of the document's, drawn and written on (photo.h). pictureMarks: the photo under the picture
    // at pos and what is on it (false: it is not a picture that is a file on this computer). setPictureMarks:
    // the picture in the document becomes that photo with these on it (with none, the photo as it went in),
    // which is one edit of the document and one step to undo. drawOnPicture: the window to do it in, for the
    // picture at pos (-1: the one that is selected).
    bool pictureMarks(int pos, QImage *photo, PhotoMarks *marks) const;
    bool setPictureMarks(int pos, const PhotoMarks &marks);
    void drawOnPicture(int pos = -1);
    void insertTable(int rows, int columns, const QStringList &headers = QStringList());
    static QStringList commandHeaders();            // the header of a table of commands
    void tableOp(const QString &op);        // row-above row-below col-left col-right del-row del-col del-table
    void editMath(bool display = false);    // the formula at the cursor, or a new one
    void editValue();                       // the live value at the cursor, or a new one
    void refreshValues();                   // work every live value out again, in the Python session
    void insertRule();
    void paragraphBelow();
    void cut();                             // (QTextEdit's, with the cells in what is selected spared)
    void freeze();                          // the cursor's cell, frozen as a file that is asked for
    void pastePlain();
    void pasteMarkdown();
    bool importFile(const QString &path);   // a Markdown or text file, into this document at the cursor
    // cells
    void runCell(bool advance = false);
    void runAll();
    void interrupt();
    void restartKernel();
    void clearOutputs(bool all = false);
    void reverseOutput();                   // what the cell printed, last line first
    void toggleFold();
    void foldAll(bool hide);                // every cell's code at once

signals:
    void status(const QString &message);
    void cellsChanged();                    // something started or stopped running
    void asked();                           // a claude cell was sent: the window saves, so Claude reads the document as it is
    void answered(const QString &asked, const QVector<Kernel::Item> &items);    // ...and was answered (not: stopped)
    void faceChanged();                     // the document's text face is another one now, or it became a script (or no longer is)
    void zoomRequested(int steps);          // Ctrl+wheel
    void filesDropped(const QStringList &paths);    // Markdown/text files dropped or pasted onto the page
    void editRequested(const QString &path, int line = 0);      // a file a cell names is to be opened, in a window of its own (at that line of it)
    void originalRequested(const QString &info);    // ...or the file a linked cell is from (its fence line)
    void pastEdits(bool undo);              // Undo (or Redo) was asked for and there is nothing typed left to undo (redo)
    void themeChanged();                    // colours, fonts or zoom
    void boardsChanged();                   // a storyboard frame came, went, moved or was drawn in
    void boardPicked(int index);            // a frame's small picture in the page's margin was clicked
    void lookUpRequested(const QString &word);      // the thesaurus and rhymes for it, in their panel
    void variableRequested();               // what is selected is to be made an environment variable (the window keeps those)

protected:
    bool event(QEvent *e) override;
    bool viewportEvent(QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    bool pickedWord(const QTextCursor &cur, const QTextCursor &at, int *start, int *end, QString *word);
    void paintEvent(QPaintEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    QMimeData *createMimeDataFromSelection() const override;
    bool canInsertFromMimeData(const QMimeData *source) const override;
    void insertFromMimeData(const QMimeData *source) override;

private:
    // keeping spacing in step with structure
    void onContentsChange(int pos, int removed, int added);
    void onContentsChanged();
    void dirtyBlocks(QTextBlock *first, QTextBlock *last) const;
    void normalizeRange(const QTextBlock &first, const QTextBlock &last, bool join);
    void replay(bool undo, bool held = false);
    bool followFace();

    // the storyboard
    struct Tracked { QTextCursor at; QString drawing; int number; bool hadText; };  // a frame; its line's text (selected), and number
    void tendBoards(const QTextBlock &first, const QTextBlock &last);
    void syncBoards();
    void changeBoard(const QTextBlock &block, const QString &drawing, bool keep);
    QRectF boardMark(const QTextBlock &block) const;
    int boardMarkAt(const QPoint &viewportPos) const;
    void paintBoardMarks(QPainter &p, const QRectF &clip, int firstVisibleY);

    // typing
    void typeKey(QKeyEvent *e);
    bool handleEnter(QTextCursor &c);
    bool guardOutput(QKeyEvent *e, QTextCursor &c);   // a key that would edit what a cell printed: eaten
    // A cell is taken out by its own ×, and by nothing typed, pasted or cut. A
    // selection that an edit is about to replace, and that would take a cell
    // with it, is first made one that does not. With an end of it in a cell's
    // code it becomes the part of it in that cell (Clipped): a drag over the
    // code that overshot. With whole cells inside it, what is around them goes
    // at once and they stay (Stripped); the cursor is left where that began.
    enum Spared { Fine, Clipped, Stripped };
    Spared spareCells(bool strip = true);           // strip false: only say what would be done, where it is Stripped
    bool terminalKey(QKeyEvent *e);                 // a key typed into a running cell's output: the cell's input
    QVector<int> valuePositions(QStringList *exprs) const;
    void applyValues(const QStringList &exprs, const QJsonArray &values);
    bool inRunningOutput(const QTextCursor &c) const;
    void turnReel();                                // the running cell's reel, a step on
    void showLive();                                // the running cell's output as it is so far, with what is being typed
    void toOutputEnd(const QTextBlock &head);
    bool handleBackspace(QTextCursor &c);
    bool handleDelete(QTextCursor &c);
    void handleTab(QTextCursor &c, bool back);
    bool handleSpace(QTextCursor &c);
    bool scriptEnter(QTextCursor &c);
    bool scriptTab(QTextCursor &c, bool back);
    void indentCode(QTextCursor &c, bool back);
    void inlineAutoformat();

    // helpers
    QVector<QTextBlock> selectedBlocks(const QTextCursor &c) const;
    void flatten(const QTextBlock &block);
    void pasteMarkdownText(const QString &markdown, bool importImages, const QString &baseDir = QString());
    void commit(QTextCursor &c);
    QPointF docPoint(const QPoint &viewportPos) const;
    bool objectAt(const QPointF &point, int *pos, QRectF *rect, int *type) const;
    void selectObject(int pos);
    void setFigureWidth(int pos, qreal width);
    bool toggleMarkerAt(const QPoint &viewportPos);
    void layoutPage();

    // finishing what is typed in a code cell, from what the document already holds
    struct Completion { QString text; int replaces; QString label; };   // replaces: how many characters before the cursor it stands for; label: what the list shows, if not the text
    void catalog();
    QVector<Completion> completionsAt(const QTextCursor &c);
    bool completionKey(QKeyEvent *e);
    void suggest(QKeyEvent *e);
    void complete(int row);

    // cells
    QRectF bandRect(const QTextBlock &first, const QTextBlock &last) const;
    enum TagPart { TagLabel, TagPlay, TagClose };
    bool tagAt(const QPoint &viewportPos, QTextBlock *head, int *part) const;
    void languageMenu(const QTextBlock &head, const QPoint &globalPos);
    void setCellLanguage(const QTextBlock &head, const QString &lang);
    bool enqueue(const QTextBlock &head);           // false: it cannot run here (it is not queued)
    void runNext();
    void finishRun(const QVector<Kernel::Item> &items, bool ok);
    void setOutputs(const QTextBlock &head, const QVector<Kernel::Item> &items, bool live = false);
    void foldCell(QTextCursor &c, int start);
    void paintUnder(QPainter &p, const QRectF &clip, int firstVisibleY);

    AssetStore m_store;
    ImageCache m_images;
    Renderer *m_renderer = nullptr;
    Kernel *m_kernel = nullptr;
    QHash<int, QPair<QRectF, int>> m_objects;       // where inline objects were last painted (document coords)
    QHash<QString, QImage> m_mathImages;
    bool m_normalizing = false, m_replaying = false;
    QString m_face;                                 // the face the theme was last set up for
    bool m_script = false;                          // ...and whether that was for a script
    int m_pageWidth = PageWidth;                    // logical px of paper: narrower for a script
    int m_dirtyFrom = -1, m_dirtyTo = -1;
    QVector<Tracked> m_boards;                      // the storyboard's frames as of the last edit, in document order
    QSet<int> m_boardJoins;                         // undo depths where an edit is done but its frames are not yet put right
    int m_undoDepth = 0;                            // how many steps could be undone after the last change
    // What running put in (a cell's output, the live values worked out after)
    // is not something typed: Undo and Redo go through it without moving the
    // cursor or the page. Each such step: the undo depth after it -> before it.
    QHash<int, int> m_runEdits;
    void noteRunEdit(int before);                   // the step just ended was a run's (begun at `before`)
    bool runEditNext(bool undo) const;              // the next step Undo (or Redo) would take is a run's
    // A cell that is waiting to run, or running: where its first line starts
    // and ends. Editing moves both along; a cell taken out by ordinary editing
    // leaves them together, or not at the start of a cell, and so is not
    // mistaken for the cell that now sits where it was.
    struct RunRef {
        QTextCursor start, end;
        bool empty = false;         // its first line was empty (then only the start can tell)
    };
    RunRef runRef(const QTextBlock &head) const;
    QTextBlock headOf(const RunRef &ref) const;      // the cell, or invalid if it is gone
    QVector<RunRef> m_queue;                        // cells waiting to run
    RunRef m_running;
    bool m_isRunning = false;
    bool m_stopped = false;                         // Stop was pressed: the cell that ends now does not empty the queue
    QString m_typed;                                // typed into the running cell, not yet sent (Enter sends it)
    bool m_asking = false;                          // the running cell is a claude cell...
    QString m_asked;                                // ...this was asked in it...
    QString m_saidBefore;                           // ...and this was said under it already
    QTextCursor m_lastPut;                          // in the cell that was last given to the page in this run (putCell); null: none yet
    bool m_outside = false;                         // (askingOutside)
    QLocalServer *m_door = nullptr;                 // where `jotter --put` reaches this page
    struct Picked;                                  // what is selected, as what a variable would stand for
    bool pickVariable(Picked *p, QString *why) const;
    // a claude cell's own cells, under it: what Claude did (thinking, folded) and what it said (response)
    QTextBlock claudePart(const QTextBlock &head, const QString &which) const;      // the one of that name, or invalid
    QTextBlock claudeEnd(const QTextBlock &head) const;
    void setThinking(const QTextBlock &head, const QString &steps);
    void setResponse(const QTextBlock &head, const QString &text);
    QString responseText(const QVector<Kernel::Item> &items) const;
    void showClaude(const QTextBlock &head, const QVector<Kernel::Item> &items, bool live);
    struct RunEdit { int steps = 0, at = -1, user = 0, anchor = 0; bool endsThere = false; };
    RunEdit beginRunEdit(QTextCursor &c, int at);   // an edit a run makes under its cell...
    void endRunEdit(QTextCursor &c, const RunEdit &e);
    void removeBelow(QTextCursor &c, const QTextBlock &above, const QTextBlock &last);
    QTimer *m_reel = nullptr;                       // ticks while a cell runs
    QElapsedTimer m_reelClock;
    QTimer *m_live = nullptr;                       // output arriving is shown at most this often
    int m_liveSteps = -1;                           // the undo depth after the running cell's last output: the next joins it
    bool m_touched = false;                         // keys pressed elsewhere since the cell started: the cursor is left where it is
    int m_runSteps = -1;                            // the undo depth when the last run's output went in: new values join it
    QString m_lastLang = QStringLiteral("python");
    QCompleter *m_completer = nullptr;
    QStringListModel *m_offered = nullptr;
    QVector<Completion> m_completions;              // what the list is showing
    QStringList m_phrases, m_words;                 // the catalogue: whole lines and commands, single names
    struct Command { QString name, command; };      // ...and what the document's tables of commands call a command
    QVector<Command> m_commands;
    int m_catalogRevision = -1;
    int m_dragPos = -1;                             // figure being resized
    qreal m_dragStartX = 0, m_dragStartWidth = 0;
    bool m_dragCentered = false;
    // a cell dragged by its tag
    void unitBounds(const QTextBlock &block, QTextBlock *first, QTextBlock *last) const;
    int dropTarget(const QPoint &viewportPos, qreal *y) const;      // where a cell let go there goes (see placeCell)
    QTextCursor m_cellDrag;                         // the dragged cell's head; null when no cell is dragged
    QPoint m_cellDragFrom;
    bool m_cellDragging = false;                    // moved far enough to be a drag (not a click on the tag)
    int m_dropBefore = -2;
    qreal m_dropY = 0;
};

}  // namespace jot
