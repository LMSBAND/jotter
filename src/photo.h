// Photos in a document, and drawing and writing on them.
//
// A photo goes in as any picture does, copied into the folder beside the
// document. A camera's file is made fit for a document on the way
// (preparePhoto): turned the right way up, where the camera only noted which
// way up it was held (EXIF), and no bigger than 2560 pixels on its longer
// side, which is more than a page shows or prints at 300 to the inch. The
// copy is the document's own, kept with every save and put inside what is
// exported, so it is made the size a document can use; the camera's file
// stays where it was, as it was. A picture that is upright and no bigger than
// that goes in as the file it is.
//
// Any picture of the document's can be drawn on (freehand, in a colour and a
// width) and written on (boxes of words, as on a meme: see meme.h). Nothing
// is done to the picture itself. What was drawn and written is kept beside it
// as a layer, and the document shows the two flattened into one:
//
//     notes.assets/beach.jpg                    the photo, as it went in
//     notes.assets/beach.drawn-1c9f02ab.json    the layer: strokes and words, and which photo they are on
//     notes.assets/beach.drawn-1c9f02ab.jpg     the photo with the layer on it: what the Markdown refers to
//
// So the Markdown is plain Markdown with an ordinary picture in it, which any
// other program shows as Jotter does, and here the picture is opened again
// with its strokes and words still strokes and words, to change or take off.
// Each change is a new layer and a new flattened picture under a name of its
// own (the number is of what the layer says), and the document moves from one
// to the other: Undo moves it back. Those no longer used are tidied away when
// the window closes, as plots that were run again are.
#pragma once

#include <QColor>
#include <QDialog>
#include <QImage>
#include <QPointF>
#include <QVector>
#include <functional>

class QLineEdit;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace jot {

class AssetStore;

constexpr int kPhotoLongest = 2560;     // the longer side of a photo in a document, at most

struct PhotoStroke {
    QVector<QPointF> points;    // as fractions of the picture's width and height
    QColor colour = Qt::red;
    qreal width = 0.006;        // as a fraction of the picture's longer side
    bool operator==(const PhotoStroke &o) const { return points == o.points && colour == o.colour && width == o.width; }
};

struct PhotoText {
    QString text;
    QPointF at{0.5, 0.5};       // the middle of it, as fractions of the picture's width and height
    qreal size = 0.08;          // its letters' size as a fraction of the picture's height
    QColor colour = Qt::white;
    bool operator==(const PhotoText &o) const { return text == o.text && at == o.at && size == o.size && colour == o.colour; }
};

// What is on a photo that is not the photo.
struct PhotoMarks {
    QVector<PhotoStroke> strokes;
    QVector<PhotoText> texts;

    bool isEmpty() const;       // nothing that would show
    bool operator==(const PhotoMarks &o) const { return strokes == o.strokes && texts == o.texts; }
    bool operator!=(const PhotoMarks &o) const { return !(*this == o); }
    // As the layer's file has them: with the name of the photo they are on (a file of the same folder).
    QByteArray toJson(const QString &photo) const;
    static PhotoMarks fromJson(const QByteArray &json, QString *photo = nullptr);
};

// The marks drawn over `area`, where the picture is (on the picture itself, or on a smaller one of it on
// the screen). boxes: where each text came out, as marks.texts has them.
void paintMarks(QPainter &painter, const QRectF &area, const PhotoMarks &marks, QVector<QRectF> *boxes = nullptr);
QImage renderPhoto(const QImage &photo, const PhotoMarks &marks);       // the photo with the marks on it, at its own size

// A picture file as it goes into a document: false if it goes in as the file it is (it is upright and not
// too big, or is not a kind that is taken apart: an SVG, a GIF). Otherwise the bytes to keep, and the
// name to keep them under (a JPEG, or a PNG if it can be seen through).
bool preparePhoto(const QString &path, QByteArray *data, QString *name);
QImage readUpright(const QString &path);        // a picture file, the right way up

// The files of a drawn-on picture. A flattened picture's name says it is one ("beach.drawn-1c9f02ab.jpg").
bool isDrawnName(const QString &name);
QString layerName(const QString &drawn);        // "beach.drawn-1c9f02ab.json"
// What goes with a picture of that name and has to be kept wherever it is: its layer and the photo under it
// (none, if it is not a drawn-on one).
QStringList photoCompanions(const AssetStore &store, const QString &name);

// The picture, to draw and write on. The pen draws; the eraser takes out the strokes it is drawn across;
// with the text tool a text is picked, dragged where it goes, and pulled bigger or smaller by its corner.
class PhotoCanvas : public QWidget
{
public:
    enum Tool { Pen, Eraser, Text };
    explicit PhotoCanvas(QWidget *parent = nullptr);

    void setPhoto(const QImage &photo, const PhotoMarks &marks);
    PhotoMarks marks() const { return m_marks; }
    Tool tool() const { return m_tool; }
    void setTool(Tool tool);
    QColor colour() const { return m_colour; }
    void setColour(const QColor &colour);           // the pen's, and the picked text's
    qreal penWidth() const { return m_width; }
    void setPenWidth(qreal width);                  // (see PhotoStroke::width)
    int picked() const { return m_picked; }         // the text that is picked (-1: none)
    void pick(int index);
    int addText(const QString &text);               // in the middle, picked; the text tool with it
    void setText(const QString &text);              // the picked one's words...
    void setTextSize(qreal size);                   // ...and its letters' size (see PhotoText::size)
    void removeText();
    void clear();                                   // everything off
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    void undo();
    void redo();
    QRectF target() const;                          // where the picture is drawn, fitted in the widget
    QRectF textBox(int index) const { return m_boxes.value(index); }    // ...and a text on it, in the widget

    std::function<void()> changed;                  // the marks, or which text is picked

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;

private:
    void remember(const QString &what = QString());     // before a change: what Undo goes back to
    void erase(const QPointF &at);
    QPointF share(const QPointF &widget) const;         // a place in the widget as fractions of the picture
    QRectF grip(int index) const;                       // the corner a text is pulled by
    void said();

    QImage m_photo, m_shown;                            // ...and as small as it is drawn here
    PhotoMarks m_marks;
    QVector<QRectF> m_boxes;
    QVector<PhotoMarks> m_undo, m_redo;
    QString m_last;                                     // what the last change was, if more of the same is one change
    Tool m_tool = Pen;
    QColor m_colour = QColor(0xe0, 0x1b, 0x24);
    qreal m_width = 0.006;
    int m_picked = -1;
    enum { Idle, Drawing, Erasing, Moving, Sizing } m_doing = Idle;
    QPointF m_grab;                                     // from the pointer to the middle of the text being dragged
    qreal m_sizeWas = 0, m_reachWas = 0;                // (sizing) the size it had, and how far the pointer was from where it was put
};

class PhotoDialog : public QDialog
{
public:
    PhotoDialog(const QImage &photo, const PhotoMarks &marks, QWidget *parent = nullptr);
    PhotoMarks marks() const { return m_canvas->marks(); }
    PhotoCanvas *canvas() const { return m_canvas; }

protected:
    void keyPressEvent(QKeyEvent *e) override;

private:
    void sync();

    PhotoCanvas *m_canvas = nullptr;
    QVector<QToolButton *> m_tools, m_colours, m_widths;
    QToolButton *m_undo = nullptr, *m_redo = nullptr;
    QLineEdit *m_text = nullptr;
    QSpinBox *m_size = nullptr;
    QPushButton *m_remove = nullptr, *m_clear = nullptr;
};

}  // namespace jot
