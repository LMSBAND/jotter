#include "photo.h"

#include "assets.h"
#include "meme.h"

#include <QButtonGroup>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace jot {

namespace {

const QRegularExpression &drawnRx()
{
    static const QRegularExpression rx(QStringLiteral("^(.+)\\.drawn-[0-9a-f]{8}\\.(jpg|png)$"));
    return rx;
}

qreal rounded(qreal value)      // (a layer's numbers, to a hundred-thousandth of the picture)
{
    return qRound64(value * 100000) / 100000.0;
}

QPointF place(const QRectF &area, const QPointF &share)
{
    return QPointF(area.left() + share.x() * area.width(), area.top() + share.y() * area.height());
}

// A text's letters, the lines it breaks into, and where it comes out on a picture that is at `area`: its
// middle where it was put, and all of it on the picture if it fits there.
QRectF textRect(const QRectF &area, const PhotoText &text, QFont *font, QStringList *lines)
{
    QFont face(memeFont("caption"));
    face.setBold(true);
    face.setPixelSize(qMax(6, qRound(text.size * area.height())));
    QSizeF room;
    const QStringList broken = memeLines(text.text.trimmed(), face, area.width() * 0.92, &room);
    QRectF box(place(area, text.at) - QPointF(room.width() / 2, room.height() / 2), room);
    if (box.width() <= area.width())
        box.moveLeft(qBound(area.left(), box.left(), area.right() - box.width()));
    else
        box.moveLeft(area.left() + (area.width() - box.width()) / 2);
    if (box.height() <= area.height())
        box.moveTop(qBound(area.top(), box.top(), area.bottom() - box.height()));
    else
        box.moveTop(area.top() + (area.height() - box.height()) / 2);
    if (font)
        *font = face;
    if (lines)
        *lines = broken;
    return box;
}

qreal distance(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const qreal length2 = QPointF::dotProduct(ab, ab);
    const qreal t = length2 > 0 ? qBound(0.0, QPointF::dotProduct(p - a, ab) / length2, 1.0) : 0;
    return QLineF(p, a + t * ab).length();
}

}  // namespace

// ---- the layer ------------------------------------------------------------------

bool PhotoMarks::isEmpty() const
{
    for (const PhotoStroke &stroke : strokes)
        if (!stroke.points.isEmpty())
            return false;
    for (const PhotoText &text : texts)
        if (!text.text.trimmed().isEmpty())
            return false;
    return true;
}

QByteArray PhotoMarks::toJson(const QString &photo) const
{
    QJsonArray lines, words;
    for (const PhotoStroke &stroke : strokes) {
        if (stroke.points.isEmpty())
            continue;
        QJsonArray points;      // x, y, x, y...
        for (const QPointF &p : stroke.points) {
            points.append(rounded(p.x()));
            points.append(rounded(p.y()));
        }
        lines.append(QJsonObject{{"colour", stroke.colour.name()}, {"width", rounded(stroke.width)}, {"points", points}});
    }
    for (const PhotoText &text : texts) {
        if (text.text.trimmed().isEmpty())
            continue;
        words.append(QJsonObject{{"text", text.text}, {"at", QJsonArray{rounded(text.at.x()), rounded(text.at.y())}},
                                 {"size", rounded(text.size)}, {"colour", text.colour.name()}});
    }
    const QJsonObject layer{{"jotter", "what is drawn and written on a photo"}, {"photo", photo}, {"strokes", lines}, {"texts", words}};
    return QJsonDocument(layer).toJson(QJsonDocument::Compact) + "\n";
}

PhotoMarks PhotoMarks::fromJson(const QByteArray &json, QString *photo)
{
    PhotoMarks marks;
    const QJsonObject layer = QJsonDocument::fromJson(json).object();
    if (photo)
        *photo = layer.value("photo").toString();
    auto colour = [](const QJsonValue &named, const QColor &otherwise) {
        const QColor c(named.toString());
        return c.isValid() ? c : otherwise;
    };
    for (const QJsonValue &v : layer.value("strokes").toArray()) {
        const QJsonObject o = v.toObject();
        const QJsonArray points = o.value("points").toArray();
        PhotoStroke stroke;
        stroke.colour = colour(o.value("colour"), stroke.colour);
        stroke.width = qBound(0.0005, o.value("width").toDouble(stroke.width), 0.2);
        for (int i = 0; i + 1 < points.size(); i += 2)
            stroke.points.append(QPointF(points[i].toDouble(), points[i + 1].toDouble()));
        if (!stroke.points.isEmpty())
            marks.strokes.append(stroke);
    }
    for (const QJsonValue &v : layer.value("texts").toArray()) {
        const QJsonObject o = v.toObject();
        const QJsonArray at = o.value("at").toArray();
        PhotoText text;
        text.text = o.value("text").toString();
        if (at.size() == 2)
            text.at = QPointF(at[0].toDouble(), at[1].toDouble());
        text.size = qBound(0.005, o.value("size").toDouble(text.size), 1.0);
        text.colour = colour(o.value("colour"), text.colour);
        if (!text.text.trimmed().isEmpty())
            marks.texts.append(text);
    }
    return marks;
}

void paintMarks(QPainter &painter, const QRectF &area, const PhotoMarks &marks, QVector<QRectF> *boxes)
{
    if (boxes)
        boxes->clear();
    if (area.isEmpty())
        return;
    painter.save();
    painter.setClipRect(area, Qt::IntersectClip);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const qreal longer = qMax(area.width(), area.height());
    for (const PhotoStroke &stroke : marks.strokes) {
        if (stroke.points.isEmpty())
            continue;
        const qreal width = qMax(1.0, stroke.width * longer);
        if (stroke.points.size() == 1) {        // the pen put down and taken up: a dot
            painter.setPen(Qt::NoPen);
            painter.setBrush(stroke.colour);
            painter.drawEllipse(place(area, stroke.points.first()), width / 2, width / 2);
            continue;
        }
        // through the middle of each two points, bent at the point between: a hand's line, not a row of corners
        QPainterPath path(place(area, stroke.points.first()));
        for (int i = 1; i < stroke.points.size() - 1; ++i) {
            const QPointF at = place(area, stroke.points[i]), next = place(area, stroke.points[i + 1]);
            path.quadTo(at, (at + next) / 2);
        }
        path.lineTo(place(area, stroke.points.last()));
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(stroke.colour, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
    }
    for (const PhotoText &text : marks.texts) {     // the words over the lines
        QFont font;
        QStringList lines;
        const QRectF box = textRect(area, text, &font, &lines);
        if (!text.text.trimmed().isEmpty())
            drawMemeLines(painter, font, lines, box, text.colour);
        if (boxes)
            boxes->append(box);
    }
    painter.restore();
}

QImage renderPhoto(const QImage &photo, const PhotoMarks &marks)
{
    if (photo.isNull())
        return QImage();
    QImage out = photo.convertToFormat(photo.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    out.setDevicePixelRatio(1);
    QPainter painter(&out);
    paintMarks(painter, QRectF(out.rect()), marks);
    painter.end();
    return out;
}

// ---- the files ------------------------------------------------------------------

QImage readUpright(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    return reader.read();
}

bool preparePhoto(const QString &path, QByteArray *data, QString *name)
{
    // What cameras and phones write. A PNG is somebody's screenshot or drawing: it is kept as it is, to the pixel.
    static const QSet<QByteArray> kinds = {"jpeg", "jpg", "heic", "heif", "avif", "tiff", "tif"};
    QImageReader reader(path);
    if (!kinds.contains(reader.format().toLower()))
        return false;
    const QSize size = reader.size();
    const bool turned = reader.transformation() != QImageIOHandler::TransformationNone;
    const bool big = qMax(size.width(), size.height()) > kPhotoLongest;
    if (!size.isValid() || (!turned && !big))
        return false;
    reader.setAutoTransform(true);
    if (big)
        reader.setScaledSize(size.scaled(kPhotoLongest, kPhotoLongest, Qt::KeepAspectRatio));    // (as it lies in the file: turned after)
    const QImage image = reader.read();
    if (image.isNull())
        return false;
    const bool through = image.hasAlphaChannel();
    QBuffer buffer(data);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, through ? "PNG" : "JPG", through ? -1 : 90))
        return false;
    *name = QFileInfo(path).completeBaseName() + (through ? ".png" : ".jpg");
    return true;
}

bool isDrawnName(const QString &name)
{
    return drawnRx().match(name).hasMatch();
}

QString layerName(const QString &drawn)
{
    return QFileInfo(drawn).completeBaseName() + ".json";
}

QStringList photoCompanions(const AssetStore &store, const QString &name)
{
    if (!isDrawnName(name))
        return {};
    QFile file(store.path(layerName(name)));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QString photo;
    PhotoMarks::fromJson(file.readAll(), &photo);
    QStringList with = {layerName(name)};
    if (!photo.isEmpty() && QFileInfo(photo).fileName() == photo)
        with << photo;
    return with;
}

// ---- the canvas -----------------------------------------------------------------

PhotoCanvas::PhotoCanvas(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(480, 360);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
}

void PhotoCanvas::setPhoto(const QImage &photo, const PhotoMarks &marks)
{
    m_photo = photo;
    m_shown = QImage();
    m_marks = marks;
    m_undo.clear();
    m_redo.clear();
    m_last.clear();
    m_picked = -1;
    said();
}

QRectF PhotoCanvas::target() const
{
    if (m_photo.isNull())
        return QRectF();
    QSizeF size = m_photo.size();
    size.scale(QSizeF(this->size()) - QSizeF(8, 8), Qt::KeepAspectRatio);
    return QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size);
}

QPointF PhotoCanvas::share(const QPointF &widget) const
{
    const QRectF t = target();
    if (t.isEmpty())
        return QPointF();
    return QPointF(qBound(0.0, (widget.x() - t.left()) / t.width(), 1.0), qBound(0.0, (widget.y() - t.top()) / t.height(), 1.0));
}

QRectF PhotoCanvas::grip(int index) const
{
    const QRectF box = m_boxes.value(index);
    return box.isNull() ? QRectF() : QRectF(box.right() - 1, box.bottom() - 1, 12, 12);
}

// The marks changed, or the room there is: where the texts are now, and whoever wants to know is told.
void PhotoCanvas::said()
{
    m_boxes.clear();
    const QRectF t = target();
    for (const PhotoText &text : m_marks.texts)
        m_boxes.append(textRect(t, text, nullptr, nullptr));
    if (m_picked >= m_marks.texts.size())
        m_picked = -1;
    update();
    if (changed)
        changed();
}

void PhotoCanvas::remember(const QString &what)
{
    if (!what.isEmpty() && what == m_last)
        return;                 // (more of the same: the letters of one word, the steps of one drag)
    m_undo.append(m_marks);
    while (m_undo.size() > 200)
        m_undo.removeFirst();
    m_redo.clear();
    m_last = what;
}

void PhotoCanvas::undo()
{
    if (m_undo.isEmpty())
        return;
    m_redo.append(m_marks);
    m_marks = m_undo.takeLast();
    m_last.clear();
    said();
}

void PhotoCanvas::redo()
{
    if (m_redo.isEmpty())
        return;
    m_undo.append(m_marks);
    m_marks = m_redo.takeLast();
    m_last.clear();
    said();
}

void PhotoCanvas::setTool(Tool tool)
{
    m_tool = tool;
    if (tool != Text)
        m_picked = -1;
    setCursor(tool == Text ? Qt::ArrowCursor : Qt::CrossCursor);
    said();
}

void PhotoCanvas::setColour(const QColor &colour)
{
    if (!colour.isValid())
        return;
    m_colour = colour;
    if (m_tool == Text && m_picked >= 0 && m_marks.texts[m_picked].colour != colour) {
        remember();
        m_marks.texts[m_picked].colour = colour;
    }
    said();
}

void PhotoCanvas::setPenWidth(qreal width)
{
    m_width = qBound(0.0005, width, 0.2);
    said();
}

void PhotoCanvas::pick(int index)
{
    m_picked = index >= 0 && index < m_marks.texts.size() ? index : -1;
    if (m_picked >= 0) {
        m_tool = Text;
        m_colour = m_marks.texts[m_picked].colour;      // in hand: what it is in
    }
    said();
}

int PhotoCanvas::addText(const QString &text)
{
    remember();
    PhotoText added;
    added.text = text;
    added.colour = m_colour;
    added.at = QPointF(0.5, qMin(0.9, 0.5 + 0.12 * (m_marks.texts.size() % 4)));       // (not one right on top of the other)
    m_marks.texts.append(added);
    m_tool = Text;
    m_picked = m_marks.texts.size() - 1;
    setCursor(Qt::ArrowCursor);
    said();
    return m_picked;
}

void PhotoCanvas::setText(const QString &text)
{
    if (m_picked < 0 || m_marks.texts[m_picked].text == text)
        return;
    remember(QStringLiteral("words of %1").arg(m_picked));
    m_marks.texts[m_picked].text = text;
    said();
}

void PhotoCanvas::setTextSize(qreal size)
{
    size = qBound(0.01, size, 0.6);
    if (m_picked < 0 || qFuzzyCompare(m_marks.texts[m_picked].size, size))
        return;
    remember(QStringLiteral("size of %1").arg(m_picked));
    m_marks.texts[m_picked].size = size;
    said();
}

void PhotoCanvas::removeText()
{
    if (m_picked < 0)
        return;
    remember();
    m_marks.texts.remove(m_picked);
    m_picked = -1;
    said();
}

void PhotoCanvas::clear()
{
    if (m_marks.strokes.isEmpty() && m_marks.texts.isEmpty())
        return;
    remember();
    m_marks = PhotoMarks();
    m_picked = -1;
    said();
}

// The strokes the eraser is on go, each whole.
void PhotoCanvas::erase(const QPointF &at)
{
    const QRectF t = target();
    const qreal longer = qMax(t.width(), t.height());
    for (int i = m_marks.strokes.size() - 1; i >= 0; --i) {
        const PhotoStroke &stroke = m_marks.strokes[i];
        const qreal reach = stroke.width * longer / 2 + 8;
        bool touched = false;
        for (int j = 0; j < stroke.points.size() && !touched; ++j)
            touched = distance(at, place(t, stroke.points[qMax(0, j - 1)]), place(t, stroke.points[j])) <= reach;
        if (!touched)
            continue;
        remember(QStringLiteral("rubbing"));        // (one rub is one thing to undo, however many it took out)
        m_marks.strokes.remove(i);
    }
    update();
}

void PhotoCanvas::resizeEvent(QResizeEvent *)
{
    m_shown = QImage();
    said();
}

void PhotoCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0x20, 0x20, 0x24));
    if (m_photo.isNull())
        return;
    const QRectF t = target();
    const qreal ratio = devicePixelRatioF();
    const QSize pixels = (t.size() * ratio).toSize().expandedTo(QSize(1, 1));
    if (m_shown.size() != pixels)
        m_shown = m_photo.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    p.drawImage(t, m_shown);
    paintMarks(p, t, m_marks);
    if (m_tool != Text)
        return;
    for (int i = 0; i < m_boxes.size(); ++i) {      // the texts, to be seen as things to pick up
        const QRectF box = m_boxes[i].adjusted(-4, -2, 4, 2);
        p.setBrush(Qt::NoBrush);
        p.setPen(i == m_picked ? QPen(QColor(80, 160, 255), 2, Qt::DashLine) : QPen(QColor(255, 255, 255, 130), 1, Qt::DotLine));
        p.drawRect(box);
        if (i == m_picked)
            p.fillRect(grip(i), QColor(80, 160, 255));
    }
}

void PhotoCanvas::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || m_photo.isNull())
        return;
    const QPointF at = e->localPos();
    m_last.clear();             // (what is done now is a thing of its own to undo)
    if (m_tool == Pen) {
        if (!target().adjusted(-4, -4, 4, 4).contains(at))
            return;
        remember();
        PhotoStroke stroke;
        stroke.colour = m_colour;
        stroke.width = m_width;
        stroke.points.append(share(at));
        m_marks.strokes.append(stroke);
        m_doing = Drawing;
        update();
    } else if (m_tool == Eraser) {
        m_doing = Erasing;
        erase(at);
    } else {
        if (m_picked >= 0 && grip(m_picked).adjusted(-4, -4, 4, 4).contains(at)) {
            m_doing = Sizing;
            m_sizeWas = m_marks.texts[m_picked].size;
            m_reachWas = qMax(4.0, QLineF(at, place(target(), m_marks.texts[m_picked].at)).length());
            return;
        }
        int over = -1;
        for (int i = m_boxes.size() - 1; i >= 0 && over < 0; --i)      // the one drawn last is on top
            if (m_boxes[i].adjusted(-6, -6, 6, 6).contains(at))
                over = i;
        if (over >= 0) {
            m_doing = Moving;
            m_grab = place(target(), m_marks.texts[over].at) - at;
        }
        pick(over);
    }
}

void PhotoCanvas::mouseMoveEvent(QMouseEvent *e)
{
    const QPointF at = e->localPos();
    if (m_doing == Drawing && !m_marks.strokes.isEmpty()) {
        QVector<QPointF> &points = m_marks.strokes.last().points;
        if (QLineF(place(target(), points.last()), at).length() >= 1.5) {
            points.append(share(at));
            update();
        }
    } else if (m_doing == Erasing) {
        erase(at);
    } else if (m_doing == Moving && m_picked >= 0) {
        const QPointF to = share(at + m_grab);
        if (to != m_marks.texts[m_picked].at) {
            remember(QStringLiteral("moving"));
            m_marks.texts[m_picked].at = to;
            said();
        }
    } else if (m_doing == Sizing && m_picked >= 0) {
        // (as far again from where it was put, twice the size)
        const qreal size = qBound(0.01, m_sizeWas * QLineF(at, place(target(), m_marks.texts[m_picked].at)).length() / m_reachWas, 0.6);
        if (!qFuzzyCompare(size, m_marks.texts[m_picked].size)) {
            remember(QStringLiteral("pulling"));
            m_marks.texts[m_picked].size = size;
            said();
        }
    } else if (m_tool == Text) {
        bool over = false;
        for (const QRectF &box : qAsConst(m_boxes))
            over = over || box.adjusted(-6, -6, 6, 6).contains(at);
        const bool corner = m_picked >= 0 && grip(m_picked).adjusted(-4, -4, 4, 4).contains(at);
        setCursor(corner ? Qt::SizeFDiagCursor : over ? Qt::SizeAllCursor : Qt::ArrowCursor);
    }
}

void PhotoCanvas::mouseReleaseEvent(QMouseEvent *)
{
    if (m_doing == Idle)
        return;
    m_doing = Idle;
    m_last.clear();
    said();
}

// ---- the window -----------------------------------------------------------------

PhotoDialog::PhotoDialog(const QImage &photo, const PhotoMarks &marks, QWidget *parent) : QDialog(parent)
{
    setObjectName("photo");
    setWindowTitle(tr("Draw and Write on Picture"));
    auto *column = new QVBoxLayout(this);
    m_canvas = new PhotoCanvas(this);
    m_canvas->setObjectName("photoCanvas");

    auto *tools = new QHBoxLayout;
    tools->setSpacing(2);
    auto button = [this, tools](const QString &name, const QString &text, const QString &tip, bool checkable) {
        auto *b = new QToolButton(this);
        b->setObjectName(name);
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(checkable);
        b->setFocusPolicy(Qt::NoFocus);
        b->setIconSize(QSize(18, 18));
        tools->addWidget(b);
        return b;
    };
    auto icon = [this](const std::function<void(QPainter &)> &draw) {
        const qreal ratio = devicePixelRatioF();
        QPixmap picture(QSize(18, 18) * ratio);
        picture.setDevicePixelRatio(ratio);
        picture.fill(Qt::transparent);
        QPainter p(&picture);
        p.setRenderHint(QPainter::Antialiasing);
        draw(p);
        return QIcon(picture);
    };
    const struct { const char *name; QString text, tip; PhotoCanvas::Tool tool; } hands[] = {
        {"photoPen", tr("Pen"), tr("Draw on the picture"), PhotoCanvas::Pen},
        {"photoEraser", tr("Eraser"), tr("Rub out the lines it touches"), PhotoCanvas::Eraser},
        {"photoText", tr("Text"), tr("Pick up a text: drag it where it goes, pull its corner to make it bigger or smaller"), PhotoCanvas::Text},
    };
    for (const auto &hand : hands) {
        QToolButton *b = button(hand.name, hand.text, hand.tip, true);
        const PhotoCanvas::Tool tool = hand.tool;
        connect(b, &QToolButton::clicked, this, [this, tool] { m_canvas->setTool(tool); });
        m_tools.append(b);
    }
    tools->addSpacing(10);
    const struct { const char *colour; QString name; } inks[] = {
        {"#e01b24", tr("Red")}, {"#ff7800", tr("Orange")}, {"#f6d32d", tr("Yellow")}, {"#33d17a", tr("Green")},
        {"#3584e4", tr("Blue")}, {"#c061cb", tr("Purple")}, {"#ffffff", tr("White")}, {"#000000", tr("Black")},
    };
    for (const auto &ink : inks) {
        const QColor colour(ink.colour);
        QToolButton *b = button(QStringLiteral("photoColour-") + ink.colour, QString(), ink.name, true);
        b->setProperty("colour", colour);
        b->setIcon(icon([&](QPainter &p) {
            p.setPen(QPen(QColor(0x80, 0x80, 0x80), 1));
            p.setBrush(colour);
            p.drawRoundedRect(QRectF(1.5, 1.5, 15, 15), 3, 3);
        }));
        connect(b, &QToolButton::clicked, this, [this, colour] { m_canvas->setColour(colour); });
        m_colours.append(b);
    }
    QToolButton *other = button("photoColourOther", tr("Other…"), tr("Any other colour"), false);
    connect(other, &QToolButton::clicked, this, [this] {
        const QColor colour = QColorDialog::getColor(m_canvas->colour(), this, tr("Colour"));
        if (colour.isValid())
            m_canvas->setColour(colour);
    });
    tools->addSpacing(10);
    const struct { qreal width; QString name; } nibs[] = {
        {0.003, tr("Fine")}, {0.006, tr("Medium")}, {0.012, tr("Broad")}, {0.03, tr("Marker")}};
    int n = 0;
    for (const auto &nib : nibs) {
        const qreal width = nib.width;
        QToolButton *b = button(QStringLiteral("photoWidth-%1").arg(n), QString(), nib.name, true);
        b->setProperty("width", width);
        const qreal radius = 1.5 + 2.2 * n++;
        b->setIcon(icon([&](QPainter &p) {
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::black);
            p.drawEllipse(QPointF(9, 9), radius, radius);
        }));
        connect(b, &QToolButton::clicked, this, [this, width] { m_canvas->setPenWidth(width); });
        m_widths.append(b);
    }
    tools->addStretch(1);
    m_undo = button("photoUndo", tr("Undo"), tr("Take back the last thing done here (Ctrl+Z)"), false);
    m_redo = button("photoRedo", tr("Redo"), tr("Do it again (Ctrl+Shift+Z)"), false);
    connect(m_undo, &QToolButton::clicked, this, [this] { m_canvas->undo(); });
    connect(m_redo, &QToolButton::clicked, this, [this] { m_canvas->redo(); });

    auto *words = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add Text"), this);
    add->setObjectName("photoAdd");
    add->setAutoDefault(false);
    m_text = new QLineEdit(this);
    m_text->setObjectName("photoWords");
    m_text->setPlaceholderText(tr("What it says (drag it on the picture to move it)"));
    m_size = new QSpinBox(this);
    m_size->setObjectName("photoSize");
    m_size->setRange(6, qMax(60, photo.height()));
    m_size->setSuffix(tr(" px"));
    m_size->setKeyboardTracking(false);
    m_size->setToolTip(tr("The size of this text's letters, in the picture's own pixels"));
    m_remove = new QPushButton(tr("Remove Text"), this);
    m_remove->setObjectName("photoRemove");
    m_remove->setAutoDefault(false);
    m_clear = new QPushButton(tr("Take Everything Off"), this);
    m_clear->setObjectName("photoClear");
    m_clear->setAutoDefault(false);
    m_clear->setToolTip(tr("The picture as it was, with nothing drawn or written on it"));
    words->addWidget(add);
    words->addWidget(m_text, 1);
    words->addWidget(m_size);
    words->addWidget(m_remove);
    words->addSpacing(10);
    words->addWidget(m_clear);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton *done = buttons->addButton(tr("Done"), QDialogButtonBox::AcceptRole);
    done->setObjectName("photoDone");

    column->addLayout(tools);
    column->addWidget(m_canvas, 1);
    column->addLayout(words);
    column->addWidget(buttons);

    connect(add, &QPushButton::clicked, this, [this] {
        m_canvas->addText(tr("Text"));
        m_text->setFocus();
        m_text->selectAll();
    });
    connect(m_text, &QLineEdit::textEdited, this, [this](const QString &text) { m_canvas->setText(text); });
    connect(m_size, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, photo](int px) {
        m_canvas->setTextSize(px / qreal(qMax(1, photo.height())));
    });
    connect(m_remove, &QPushButton::clicked, this, [this] { m_canvas->removeText(); });
    connect(m_clear, &QPushButton::clicked, this, [this] { m_canvas->clear(); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    m_canvas->changed = [this, photo] {
        const int picked = m_canvas->picked();
        const PhotoMarks now = m_canvas->marks();
        for (int i = 0; i < m_tools.size(); ++i)
            m_tools[i]->setChecked(i == int(m_canvas->tool()));
        for (QToolButton *b : qAsConst(m_colours))
            b->setChecked(b->property("colour").value<QColor>() == m_canvas->colour());
        for (QToolButton *b : qAsConst(m_widths))
            b->setChecked(qFuzzyCompare(b->property("width").toDouble(), m_canvas->penWidth()));
        m_undo->setEnabled(m_canvas->canUndo());
        m_redo->setEnabled(m_canvas->canRedo());
        m_text->setEnabled(picked >= 0);
        m_size->setEnabled(picked >= 0);
        m_remove->setEnabled(picked >= 0);
        m_clear->setEnabled(!now.strokes.isEmpty() || !now.texts.isEmpty());
        const QSignalBlocker quiet(m_size), hush(m_text);
        if (picked >= 0) {
            if (m_text->text() != now.texts[picked].text)
                m_text->setText(now.texts[picked].text);
            m_size->setValue(qRound(now.texts[picked].size * photo.height()));
        } else {
            m_text->clear();
        }
    };
    m_canvas->setPhoto(photo, marks);
    // As big as shows the picture well, on a screen of any size.
    const QScreen *screen = parent && parent->screen() ? parent->screen() : QGuiApplication::primaryScreen();
    const QSize most = screen ? (screen->availableGeometry().size() - QSize(80, 230)).boundedTo(QSize(1100, 700)) : QSize(1100, 700);
    const QSize room = photo.size().scaled(most.expandedTo(QSize(560, 380)), Qt::KeepAspectRatio).expandedTo(QSize(560, 380));
    resize(room + QSize(40, 150));
}

void PhotoDialog::keyPressEvent(QKeyEvent *e)
{
    const bool control = e->modifiers() & Qt::ControlModifier, shift = e->modifiers() & Qt::ShiftModifier;
    if (control && e->key() == Qt::Key_Z && !shift) {
        m_canvas->undo();
    } else if (control && (e->key() == Qt::Key_Y || (e->key() == Qt::Key_Z && shift))) {
        m_canvas->redo();
    } else if (e->key() == Qt::Key_Delete && m_canvas->picked() >= 0) {
        m_canvas->removeText();
    } else {
        QDialog::keyPressEvent(e);
    }
}

}  // namespace jot
