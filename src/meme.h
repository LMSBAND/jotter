// Insert > Meme: a picture with words on it, the way memes are made.
//
// The picture is one of the templates memes are usually made on (the most used
// ones, from imgflip.com, fetched when asked for: see data/meme_worker.py), or
// any picture of the user's own, cropped if need be. The words go on it in the
// lettering memes use: white capitals with a black edge (Impact where the
// computer has it, otherwise Anton, which ships with Jotter and looks the
// same), in as many boxes as wanted, each dragged where it should be and as
// big as it should be. Or the newer kind: a caption on white above the
// picture (Arial, Helvetica or Roboto). What comes out is an ordinary picture
// in the document.
#pragma once

#include <QDialog>
#include <QImage>
#include <QVector>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProcess;
class QPushButton;
class QSpinBox;

namespace jot {

struct MemeText {
    QString text;
    QPointF at{0.5, 0.5};       // the middle of it, as fractions of the picture's width and height
    qreal size = 0;             // its letters' size as a fraction of the picture's height; 0: as big as fits
};

struct MemeSpec {
    enum Style { Classic, Caption };
    Style style = Classic;
    QString caption;            // (Caption) the words on white above the picture
    QVector<MemeText> texts;    // the words on the picture
    QRect crop;                 // the part of the picture used, in its pixels; empty: all of it
    QString family;             // "" for the style's own lettering
    bool capitals = true;

    static MemeSpec classic(const QString &top = QString(), const QString &bottom = QString());
};

// Where things came out on a rendered meme, in its pixels.
struct MemeLayout {
    QRectF picture;             // the picture (below the caption, if there is one)
    QVector<QRectF> texts;      // each text's box, as spec.texts has them
    QVector<int> sizes;         // ...and the pixel size its letters were drawn at
};

QString memeFamily(MemeSpec::Style style);          // the style's own lettering, as this computer has it
QString memeFont(const QString &name);              // "impact", "caption", "comic", "typewriter": its family
QImage renderMeme(const QImage &picture, const MemeSpec &spec, MemeLayout *layout = nullptr);
// Words set as a meme's are, for other pictures with words on them (photo.h): the lines they break into
// where no line may be wider than `width`, the room those take, and the lines drawn in `box`, each centred,
// in a colour, with an edge that sets them off what is behind (black, or white around dark letters).
QStringList memeLines(const QString &text, const QFont &font, qreal width, QSizeF *room = nullptr);
void drawMemeLines(QPainter &painter, const QFont &font, const QStringList &lines, const QRectF &box, const QColor &colour = Qt::white);

// The meme as it will be, to drag the words about on; or, cropping, the
// whole picture with the part that is used marked out.
class MemeCanvas : public QWidget
{
public:
    explicit MemeCanvas(QWidget *parent = nullptr);
    void showMeme(const QImage &meme, const MemeLayout &layout, int selected);
    void showCrop(const QImage &picture, const QRect &crop);
    bool cropping() const { return m_cropping; }

    std::function<void(int)> picked;                // a text was clicked (-1: none)
    std::function<void(int, QPointF)> moved;        // ...and dragged: where its middle is now (see MemeText::at)
    std::function<void(QRect)> cropped;             // a part of the picture was marked out (empty: all of it)

protected:
    void paintEvent(QPaintEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;

private:
    QRectF target() const;                          // where the image is drawn, fitted in the widget
    QPointF toImage(const QPointF &widget) const;
    QImage m_image;
    MemeLayout m_layout;
    int m_selected = -1;
    bool m_cropping = false;
    QRect m_crop;
    int m_drag = -1;
    QPointF m_grab;                                 // from the mouse to the middle of the text being dragged
    QPointF m_cropFrom;
    bool m_marking = false;
};

class MemeDialog : public QDialog
{
public:
    explicit MemeDialog(QWidget *parent = nullptr);
    ~MemeDialog() override;
    QImage meme() const;        // what is to go in the document
    QString words() const;      // ...and what it says, for its alt text

private:
    void openPicture();
    void pastePicture();
    void setPicture(const QImage &image);
    void loadTemplates();
    void filterTemplates(const QString &text);
    void styleChanged();
    void select(int index);
    void addText();
    void removeText();
    void refresh();
    void listTexts();
    MemeSpec spec() const;

    QImage m_picture;
    MemeSpec m_spec;
    MemeLayout m_layout;
    int m_selected = -1;
    MemeCanvas *m_canvas = nullptr;
    QLabel *m_note = nullptr;
    QListWidget *m_templates = nullptr;
    QLineEdit *m_find = nullptr, *m_caption = nullptr, *m_text = nullptr;
    QComboBox *m_style = nullptr, *m_font = nullptr, *m_which = nullptr;
    QSpinBox *m_size = nullptr;
    QCheckBox *m_capitals = nullptr;
    QPushButton *m_fetch = nullptr, *m_insert = nullptr, *m_crop = nullptr, *m_remove = nullptr;
    QProcess *m_worker = nullptr;
    QByteArray m_pending;       // what the worker has printed of a line that is not finished yet
};

}  // namespace jot
