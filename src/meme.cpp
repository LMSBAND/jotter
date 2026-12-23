#include "meme.h"

#include "kernel.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>

// The fonts are compiled in as a Qt resource (data/resources.qrc).
static void initResources()
{
    Q_INIT_RESOURCE(resources);
}

namespace jot {

namespace {

// A family of the computer's own, or else one of the faces inside Jotter.
QString familyOr(const QStringList &wanted, const QString &builtIn)
{
    const QStringList have = QFontDatabase().families();
    for (const QString &family : wanted)
        if (have.contains(family, Qt::CaseInsensitive))
            return family;
    static QHash<QString, QString> loaded;
    auto it = loaded.constFind(builtIn);
    if (it == loaded.constEnd()) {
        initResources();
        const int id = QFontDatabase::addApplicationFont(":/fonts/" + builtIn);
        it = loaded.insert(builtIn, id < 0 ? QString() : QFontDatabase::applicationFontFamilies(id).value(0));
    }
    return *it;
}

// The words broken into lines no wider than `width` (a line of their own
// where they have one). A word too long for any line stays whole.
QStringList wrap(const QString &text, const QFontMetricsF &metrics, qreal width)
{
    QStringList lines;
    for (const QString &paragraph : text.split('\n')) {
        QString line;
        for (const QString &word : paragraph.split(' ', Qt::SkipEmptyParts)) {
            const QString longer = line.isEmpty() ? word : line + ' ' + word;
            if (!line.isEmpty() && metrics.horizontalAdvance(longer) > width) {
                lines << line;
                line = word;
            } else {
                line = longer;
            }
        }
        if (!line.isEmpty())
            lines << line;
    }
    return lines;
}

qreal widest(const QStringList &lines, const QFontMetricsF &m)
{
    qreal w = 0;
    for (const QString &line : lines)
        w = qMax(w, m.horizontalAdvance(line));
    return w;
}

// The largest size, from `start` down, at which the words fit in width x height.
QFont fitted(const QString &family, const QString &text, qreal width, qreal height, qreal start, QStringList *lines)
{
    QFont font(family);
    for (qreal size = start;; size *= 0.92) {
        font.setPixelSize(qMax(8, qRound(size)));
        const QFontMetricsF m(font);
        *lines = wrap(text, m, width);
        if ((widest(*lines, m) <= width && lines->size() * m.lineSpacing() <= height) || font.pixelSize() <= 8)
            return font;
    }
}

// Letters with an edge that sets them off the picture, each line centred in `box`: white ones with a black
// edge, as memes have them, or any colour, with a white edge where the letters are dark.
void outlined(QPainter &p, const QFont &font, const QStringList &lines, const QRectF &box, const QColor &colour = Qt::white)
{
    const QFontMetricsF m(font);
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);      // (a letter whose strokes cross, a k, is filled where they cross too)
    qreal y = box.top() + m.ascent();
    for (const QString &line : lines) {
        path.addText(box.left() + (box.width() - m.horizontalAdvance(line)) / 2, y, font, line);
        y += m.lineSpacing();
    }
    const QColor around = colour.lightnessF() < 0.35 ? Qt::white : Qt::black;
    QPen edge(around, qMax(2.0, font.pixelSize() / 7.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.strokePath(path, edge);
    p.fillPath(path, colour);
}

}  // namespace

QStringList memeLines(const QString &text, const QFont &font, qreal width, QSizeF *room)
{
    const QFontMetricsF m(font);
    const QStringList lines = wrap(text, m, width);
    if (room)
        *room = QSizeF(qMax(widest(lines, m), m.averageCharWidth()), qMax(1, lines.size()) * m.lineSpacing());
    return lines;
}

void drawMemeLines(QPainter &painter, const QFont &font, const QStringList &lines, const QRectF &box, const QColor &colour)
{
    outlined(painter, font, lines, box, colour);
}

MemeSpec MemeSpec::classic(const QString &top, const QString &bottom)
{
    MemeSpec spec;
    spec.texts = {MemeText{top, {0.5, 0.0}, 0}, MemeText{bottom, {0.5, 1.0}, 0}};     // (kept inside the picture: see renderMeme)
    return spec;
}

QString memeFamily(MemeSpec::Style style)
{
    return style == MemeSpec::Classic ? memeFont("impact") : memeFont("caption");
}

QString memeFont(const QString &name)
{
    if (name == "caption")
        return familyOr({"Arial", "Helvetica", "Helvetica Neue", "Liberation Sans"}, "roboto/Roboto-Bold.ttf");
    if (name == "comic")
        return familyOr({"Comic Sans MS"}, "comicrelief/ComicRelief-Bold.ttf");
    if (name == "typewriter")
        return familyOr({}, "courierprime/CourierPrime-Bold.ttf");
    return familyOr({"Impact"}, "anton/Anton-Regular.ttf");
}

QImage renderMeme(const QImage &source, const MemeSpec &spec, MemeLayout *layout)
{
    if (source.isNull())
        return QImage();
    // The part used, big enough for the letters to be crisp and small enough for a document.
    const QRect crop = spec.crop.isEmpty() ? source.rect() : spec.crop.intersected(source.rect());
    QImage picture = source.copy(crop.isEmpty() ? source.rect() : crop).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int longest = qMax(picture.width(), picture.height());
    if (longest > 1200)
        picture = picture.scaled(picture.size() * (1200.0 / longest), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    else if (picture.width() < 500)
        picture = picture.scaled(picture.size() * (500.0 / picture.width()), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const qreal w = picture.width(), h = picture.height();
    const QString family = spec.family.isEmpty() ? memeFamily(spec.style) : spec.family;
    auto words = [&](const QString &text) { return (spec.capitals ? text.toUpper() : text).trimmed(); };

    // The newer kind: a caption on white, above the picture.
    int bar = 0;
    QStringList captionLines;
    QFont captionFont;
    const qreal pad = qRound(w * 0.045);
    const QString caption = spec.style == MemeSpec::Caption ? words(spec.caption) : QString();
    if (!caption.isEmpty()) {
        const QString captionFamily = spec.family.isEmpty() ? memeFamily(MemeSpec::Caption) : spec.family;
        captionFont = fitted(captionFamily, caption, w - 2 * pad, h * 0.6, qMax(16.0, w / 17), &captionLines);
        bar = qRound(2 * pad + captionLines.size() * QFontMetricsF(captionFont).lineSpacing());
    }
    QImage out(int(w), int(h) + bar, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::white);
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    p.drawImage(0, bar, picture);
    if (!caption.isEmpty()) {
        const QFontMetricsF m(captionFont);
        p.setFont(captionFont);
        p.setPen(Qt::black);
        qreal y = pad + m.ascent();
        for (const QString &line : captionLines) {
            p.drawText(QPointF(pad, y), line);
            y += m.lineSpacing();
        }
    }
    const QRectF area(0, bar, w, h);
    if (layout) {
        layout->picture = area;
        layout->texts.clear();
        layout->sizes.clear();
    }

    // The words on the picture: each as big as asked, or as big as fits, its
    // middle where it was put, and all of it kept on the picture.
    const qreal margin = h * 0.03, width = w * 0.92;
    for (const MemeText &t : spec.texts) {
        const QString text = words(t.text);
        QStringList lines;
        QFont font(family);
        if (t.size > 0) {
            font.setPixelSize(qMax(6, qRound(t.size * h)));
            lines = wrap(text, QFontMetricsF(font), width);
        } else {
            font = fitted(family, text, width, h * 0.3, qMin(h / 7, w / 6), &lines);
        }
        const QFontMetricsF m(font);
        const QSizeF size(qMax(widest(lines, m), m.averageCharWidth()), qMax(1, lines.size()) * m.lineSpacing());
        QRectF box(QPointF(t.at.x() * w - size.width() / 2, bar + t.at.y() * h - size.height() / 2), size);
        // Kept on the picture (and off its very edge); one too big for it is centred on it.
        auto keep = [](qreal at, qreal length, qreal from, qreal room, qreal edge) {
            if (length >= room)
                return from + (room - length) / 2;
            edge = qMin(edge, (room - length) / 2);
            return qBound(from + edge, at, from + room - edge - length);
        };
        box.moveLeft(keep(box.left(), box.width(), 0, w, 0));
        box.moveTop(keep(box.top(), box.height(), area.top(), h, margin));
        if (!text.isEmpty())
            outlined(p, font, lines, box);
        if (layout) {
            layout->texts.append(box);
            layout->sizes.append(font.pixelSize());
        }
    }
    return out;
}

// ---- the canvas -----------------------------------------------------------------

MemeCanvas::MemeCanvas(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(440, 360);
    setMouseTracking(true);
}

void MemeCanvas::showMeme(const QImage &meme, const MemeLayout &layout, int selected)
{
    m_cropping = false;
    m_image = meme;
    m_layout = layout;
    m_selected = selected;
    update();
}

void MemeCanvas::showCrop(const QImage &picture, const QRect &crop)
{
    m_cropping = true;
    m_image = picture;
    m_crop = crop.isEmpty() ? picture.rect() : crop;
    update();
}

QRectF MemeCanvas::target() const
{
    if (m_image.isNull())
        return QRectF();
    QSizeF size = m_image.size();
    size.scale(QSizeF(this->size()) - QSizeF(8, 8), Qt::KeepAspectRatio);
    return QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size);
}

QPointF MemeCanvas::toImage(const QPointF &widget) const
{
    const QRectF t = target();
    if (t.isEmpty())
        return QPointF();
    return (widget - t.topLeft()) * (m_image.width() / t.width());
}

void MemeCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (m_image.isNull()) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, tr("Open a picture, paste one, or pick a template."));
        return;
    }
    const QRectF t = target();
    p.drawImage(t, m_image);
    const qreal scale = t.width() / m_image.width();
    auto toWidget = [&](const QRectF &r) { return QRectF(t.topLeft() + r.topLeft() * scale, r.size() * scale); };
    if (m_cropping) {
        // What is left out, dimmed; what is used, outlined.
        const QRectF kept = toWidget(m_crop);
        QPainterPath outside;
        outside.addRect(t);
        outside.addRect(kept);
        p.fillPath(outside, QColor(0, 0, 0, 150));
        p.setPen(QPen(Qt::white, 1, Qt::DashLine));
        p.drawRect(kept.adjusted(0, 0, -1, -1));
        return;
    }
    for (int i = 0; i < m_layout.texts.size(); ++i) {
        const QRectF box = toWidget(m_layout.texts[i]).adjusted(-4, -2, 4, 2);
        if (i == m_selected) {
            p.setPen(QPen(QColor(80, 160, 255), 2, Qt::DashLine));
            p.drawRect(box);
        } else {
            p.setPen(QPen(QColor(255, 255, 255, 110), 1, Qt::DotLine));
            p.drawRect(box);
        }
    }
}

void MemeCanvas::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || m_image.isNull())
        return;
    const QPointF at = toImage(e->localPos());
    if (m_cropping) {
        m_marking = true;
        m_cropFrom = at;
        return;
    }
    m_drag = -1;
    for (int i = m_layout.texts.size() - 1; i >= 0; --i) {     // the one drawn last is on top
        if (m_layout.texts[i].adjusted(-6, -6, 6, 6).contains(at)) {
            m_drag = i;
            m_grab = m_layout.texts[i].center() - at;
            break;
        }
    }
    if (picked)
        picked(m_drag);
}

void MemeCanvas::mouseMoveEvent(QMouseEvent *e)
{
    const QPointF at = toImage(e->localPos());
    if (m_cropping) {
        setCursor(Qt::CrossCursor);
        if (m_marking) {
            m_crop = QRectF(m_cropFrom, at).normalized().toAlignedRect().intersected(m_image.rect());
            update();
        }
        return;
    }
    if (m_drag < 0) {
        bool over = false;
        for (const QRectF &box : m_layout.texts)
            over = over || box.adjusted(-6, -6, 6, 6).contains(at);
        setCursor(over ? Qt::SizeAllCursor : Qt::ArrowCursor);
        return;
    }
    const QRectF area = m_layout.picture;
    const QPointF middle = at + m_grab;
    if (moved && !area.isEmpty())
        moved(m_drag, QPointF(qBound(0.0, (middle.x() - area.left()) / area.width(), 1.0),
                              qBound(0.0, (middle.y() - area.top()) / area.height(), 1.0)));
}

void MemeCanvas::mouseReleaseEvent(QMouseEvent *)
{
    if (m_cropping && m_marking) {
        m_marking = false;
        if (m_crop.width() < 8 || m_crop.height() < 8)      // a click, not a box: all of it again
            m_crop = m_image.rect();
        update();
        if (cropped)
            cropped(m_crop == m_image.rect() ? QRect() : m_crop);
    }
    m_drag = -1;
}

// ---- the dialog ----------------------------------------------------------------

namespace {
QString cacheDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/jotter/memes";
}
}  // namespace

MemeDialog::MemeDialog(QWidget *parent) : QDialog(parent), m_spec(MemeSpec::classic())
{
    setWindowTitle(tr("Insert Meme"));
    auto *layout = new QHBoxLayout(this);

    // Left: where the picture comes from.
    auto *left = new QVBoxLayout;
    auto *own = new QHBoxLayout;
    auto *open = new QPushButton(tr("Open Picture…"), this);
    auto *paste = new QPushButton(tr("Paste Picture"), this);
    own->addWidget(open);
    own->addWidget(paste);
    left->addLayout(own);
    left->addWidget(new QLabel(tr("Or start from a popular template:"), this));
    m_find = new QLineEdit(this);
    m_find->setPlaceholderText(tr("Find a template (Drake, Distracted Boyfriend…)"));
    m_find->setClearButtonEnabled(true);
    left->addWidget(m_find);
    m_templates = new QListWidget(this);
    m_templates->setViewMode(QListView::IconMode);
    m_templates->setIconSize(QSize(96, 96));
    m_templates->setGridSize(QSize(120, 130));
    m_templates->setResizeMode(QListView::Adjust);
    m_templates->setMovement(QListView::Static);
    m_templates->setWordWrap(true);
    m_templates->setMinimumWidth(380);
    left->addWidget(m_templates, 1);
    m_fetch = new QPushButton(tr("Get the Popular Templates (from imgflip.com)"), this);
    left->addWidget(m_fetch);
    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    left->addWidget(m_note);
    layout->addLayout(left, 2);

    // Right: the meme, to drag the words about on, and what they say.
    auto *right = new QVBoxLayout;
    m_canvas = new MemeCanvas(this);
    m_canvas->setObjectName("memeCanvas");
    right->addWidget(m_canvas, 1);
    auto *tools = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add Text"), this);
    m_remove = new QPushButton(tr("Remove Text"), this);
    m_crop = new QPushButton(tr("Crop"), this);
    m_crop->setCheckable(true);
    m_crop->setToolTip(tr("Drag over the part of the picture to keep. A click keeps all of it."));
    tools->addWidget(add);
    tools->addWidget(m_remove);
    tools->addStretch();
    tools->addWidget(m_crop);
    right->addLayout(tools);
    auto *form = new QFormLayout;
    m_style = new QComboBox(this);
    m_style->addItem(tr("Classic: the words on the picture"));
    m_style->addItem(tr("Caption: words on white above the picture"));
    form->addRow(tr("Style:"), m_style);
    m_caption = new QLineEdit(this);
    form->addRow(tr("Caption:"), m_caption);
    m_which = new QComboBox(this);
    form->addRow(tr("Text box:"), m_which);
    m_text = new QLineEdit(this);
    m_text->setPlaceholderText(tr("What it says (drag it on the picture to move it)"));
    form->addRow(tr("Text:"), m_text);
    m_size = new QSpinBox(this);
    m_size->setRange(0, 600);
    m_size->setSuffix(tr(" px"));
    m_size->setSpecialValueText(tr("As big as fits"));
    m_size->setKeyboardTracking(false);     // a number typed counts when it is all there
    m_size->setToolTip(tr("The size of this box's letters. All the way down: as big as fits."));
    form->addRow(tr("Size:"), m_size);
    m_font = new QComboBox(this);
    m_font->addItem(tr("Impact (the classic)"), "impact");
    m_font->addItem(tr("Arial (captions)"), "caption");
    m_font->addItem(tr("Comic"), "comic");
    m_font->addItem(tr("Typewriter"), "typewriter");
    form->addRow(tr("Lettering:"), m_font);
    m_capitals = new QCheckBox(tr("ALL CAPITALS"), this);
    m_capitals->setChecked(true);
    form->addRow(QString(), m_capitals);
    right->addLayout(form);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_insert = buttons->addButton(tr("Insert"), QDialogButtonBox::AcceptRole);
    m_insert->setEnabled(false);
    right->addWidget(buttons);
    layout->addLayout(right, 3);

    connect(open, &QPushButton::clicked, this, &MemeDialog::openPicture);
    connect(paste, &QPushButton::clicked, this, &MemeDialog::pastePicture);
    connect(m_fetch, &QPushButton::clicked, this, &MemeDialog::loadTemplates);
    connect(m_find, &QLineEdit::textChanged, this, &MemeDialog::filterTemplates);
    connect(m_templates, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (item)
            setPicture(QImage(item->data(Qt::UserRole).toString()));
    });
    connect(add, &QPushButton::clicked, this, &MemeDialog::addText);
    connect(m_remove, &QPushButton::clicked, this, &MemeDialog::removeText);
    connect(m_crop, &QPushButton::toggled, this, [this](bool on) {
        if (on && !m_picture.isNull())
            m_canvas->showCrop(m_picture, m_spec.crop);
        else
            refresh();
    });
    connect(m_style, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MemeDialog::styleChanged);
    connect(m_which, QOverload<int>::of(&QComboBox::activated), this, &MemeDialog::select);
    connect(m_caption, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_spec.caption = text;
        refresh();
    });
    connect(m_text, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (m_selected < 0 || m_selected >= m_spec.texts.size())
            return;
        m_spec.texts[m_selected].text = text;
        m_which->setItemText(m_selected, text.trimmed().isEmpty() ? tr("Text %1 (empty)").arg(m_selected + 1) : text.trimmed());
        refresh();
    });
    connect(m_size, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int px) {
        if (m_selected < 0 || m_selected >= m_spec.texts.size() || m_layout.picture.height() <= 0)
            return;
        MemeText &t = m_spec.texts[m_selected];
        if (t.size <= 0 && px == 1) {       // the arrow up from "as big as fits": a step up from the size it was drawn at
            px = m_layout.sizes.value(m_selected, 40) + 2;
            QSignalBlocker quiet(m_size);
            m_size->setValue(px);
        }
        t.size = px / m_layout.picture.height();
        refresh();
    });
    connect(m_font, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MemeDialog::refresh);
    connect(m_capitals, &QCheckBox::toggled, this, &MemeDialog::refresh);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_canvas->picked = [this](int index) {
        if (index >= 0)
            select(index);
    };
    m_canvas->moved = [this](int index, QPointF at) {
        if (index < 0 || index >= m_spec.texts.size())
            return;
        m_spec.texts[index].at = at;
        refresh();
    };
    m_canvas->cropped = [this](QRect crop) { m_spec.crop = crop; };

    m_caption->setEnabled(false);
    listTexts();
    select(0);
    resize(1080, 680);

    // Fetched before: they are on this computer, and come up without asking anyone.
    if (QFile::exists(cacheDir() + "/templates.json"))
        loadTemplates();
    else
        m_note->setText(tr("Nothing is asked of the network until that button is pressed."));
}

MemeDialog::~MemeDialog()
{
    if (m_worker) {
        m_worker->disconnect(this);
        m_worker->kill();
        m_worker->waitForFinished(1000);
    }
}

MemeSpec MemeDialog::spec() const
{
    MemeSpec s = m_spec;
    s.style = m_style->currentIndex() == 1 ? MemeSpec::Caption : MemeSpec::Classic;
    s.family = memeFont(m_font->currentData().toString());
    s.capitals = m_capitals->isChecked();
    return s;
}

QImage MemeDialog::meme() const
{
    return renderMeme(m_picture, spec());
}

QString MemeDialog::words() const
{
    QStringList said;
    if (m_style->currentIndex() == 1 && !m_spec.caption.trimmed().isEmpty())
        said << m_spec.caption.trimmed();
    for (const MemeText &t : m_spec.texts)
        if (!t.text.trimmed().isEmpty())
            said << t.text.trimmed();
    return said.join(" / ");
}

void MemeDialog::openPicture()
{
    QSettings settings;
    const QString dir = settings.value("pictureDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Picture"), dir, tr("Pictures (*.png *.jpg *.jpeg *.gif *.webp *.bmp);;All files (*)"));
    if (path.isEmpty())
        return;
    settings.setValue("pictureDir", QFileInfo(path).absolutePath());
    QImageReader reader(path);
    reader.setAutoTransform(true);      // (a phone's photo is the right way up)
    const QImage image = reader.read();
    if (image.isNull())
        m_note->setText(tr("Could not read %1 as a picture.").arg(QFileInfo(path).fileName()));
    else
        setPicture(image);
}

void MemeDialog::pastePicture()
{
    const QMimeData *data = QApplication::clipboard()->mimeData();
    QImage image;
    if (data && data->hasImage())
        image = qvariant_cast<QImage>(data->imageData());
    else if (data && data->hasUrls() && !data->urls().isEmpty())
        image = QImage(data->urls().first().toLocalFile());
    if (image.isNull())
        m_note->setText(tr("There is no picture on the clipboard."));
    else
        setPicture(image);
}

void MemeDialog::setPicture(const QImage &image)
{
    if (image.isNull())
        return;
    m_picture = image;
    m_spec.crop = QRect();      // (another picture: none of the old one's crop)
    m_insert->setEnabled(true);
    if (m_crop->isChecked())
        m_canvas->showCrop(m_picture, m_spec.crop);
    else
        refresh();
}

void MemeDialog::styleChanged()
{
    const bool caption = m_style->currentIndex() == 1;
    m_caption->setEnabled(caption);
    m_font->setCurrentIndex(caption ? 1 : 0);       // the style's own lettering
    m_capitals->setChecked(!caption);
    if (caption) {
        // The words of a caption meme are above the picture: the top text, if
        // it is still where a classic meme has it, becomes the caption.
        if (m_spec.caption.isEmpty() && !m_spec.texts.isEmpty() && m_spec.texts.first().at == QPointF(0.5, 0.0)) {
            m_caption->setText(m_spec.texts.first().text);
            m_spec.texts.removeFirst();
        }
    }
    listTexts();
    select(qMin(m_selected, m_spec.texts.size() - 1));
    refresh();
}

void MemeDialog::listTexts()
{
    QSignalBlocker quiet(m_which);
    m_which->clear();
    for (int i = 0; i < m_spec.texts.size(); ++i) {
        const QString text = m_spec.texts[i].text.trimmed();
        m_which->addItem(text.isEmpty() ? tr("Text %1 (empty)").arg(i + 1) : text);
    }
    m_remove->setEnabled(!m_spec.texts.isEmpty());
}

void MemeDialog::select(int index)
{
    m_selected = index;
    const bool any = index >= 0 && index < m_spec.texts.size();
    m_text->setEnabled(any);
    m_size->setEnabled(any);
    {
        QSignalBlocker quietWhich(m_which), quietText(m_text), quietSize(m_size);
        m_which->setCurrentIndex(any ? index : -1);
        m_text->setText(any ? m_spec.texts[index].text : QString());
        m_size->setValue(any && m_spec.texts[index].size > 0 ? qRound(m_spec.texts[index].size * m_layout.picture.height()) : 0);
    }
    if (any)
        m_text->setFocus();
    if (!m_crop->isChecked())
        refresh();
}

void MemeDialog::addText()
{
    // In the middle, or a little below the last one added there, so that it can be seen.
    QPointF at(0.5, 0.5);
    for (const MemeText &t : m_spec.texts)
        if (qAbs(t.at.x() - at.x()) < 0.01 && qAbs(t.at.y() - at.y()) < 0.01)
            at.ry() = qMin(0.95, at.y() + 0.12);
    m_spec.texts.append(MemeText{QString(), at, 0});
    listTexts();
    m_crop->setChecked(false);
    select(m_spec.texts.size() - 1);
}

void MemeDialog::removeText()
{
    if (m_selected < 0 || m_selected >= m_spec.texts.size())
        return;
    m_spec.texts.remove(m_selected);
    listTexts();
    select(qMin(m_selected, m_spec.texts.size() - 1));
}

void MemeDialog::refresh()
{
    if (m_picture.isNull() || m_crop->isChecked())
        return;
    const QImage shown = renderMeme(m_picture, spec(), &m_layout);
    m_canvas->showMeme(shown, m_layout, m_selected);
}

// The templates, from the helper (data/meme_worker.py) as it gets them: the
// most used first. It asks the network only when what it has is more than a week old.
void MemeDialog::loadTemplates()
{
    if (m_worker)
        return;
    m_templates->clear();
    m_fetch->setEnabled(false);
    m_note->setText(tr("Getting the templates…"));
    m_worker = new QProcess(this);
    const QString python = defaultPython();
    m_worker->setProcessEnvironment(pythonEnvironment(python));
    connect(m_worker, &QProcess::readyReadStandardOutput, this, [this] {
        m_pending += m_worker->readAllStandardOutput();
        int end;
        while ((end = m_pending.indexOf('\n')) >= 0) {
            const QStringList parts = QString::fromUtf8(m_pending.left(end)).trimmed().split('\t');
            m_pending.remove(0, end + 1);
            if (parts.size() != 4)
                continue;
            QImageReader reader(parts[3]);
            const QSize size = reader.size();
            if (size.isValid())
                reader.setScaledSize(size.scaled(96, 96, Qt::KeepAspectRatio));
            const QImage thumb = reader.read();
            if (thumb.isNull())
                continue;
            auto *item = new QListWidgetItem(QIcon(QPixmap::fromImage(thumb)), parts[0], m_templates);
            item->setData(Qt::UserRole, parts[3]);
            item->setToolTip(parts[0]);
            item->setHidden(!m_find->text().isEmpty() && !parts[0].contains(m_find->text(), Qt::CaseInsensitive));
        }
    });
    connect(m_worker, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
        const QString why = QString::fromUtf8(m_worker->readAllStandardError()).trimmed().section('\n', -1);
        m_worker->deleteLater();
        m_worker = nullptr;
        m_fetch->setEnabled(true);
        if (status != QProcess::NormalExit || code != 0) {
            m_note->setText(tr("Could not get the templates: %1").arg(why.isEmpty() ? tr("the helper stopped") : why));
            return;
        }
        m_fetch->hide();
        m_note->setText(tr("%1 templates, the most used first (from imgflip.com, kept on this computer for a week).")
                            .arg(m_templates->count()));
    });
    connect(m_worker, &QProcess::errorOccurred, this, [this, python](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_worker->deleteLater();
        m_worker = nullptr;
        m_fetch->setEnabled(true);
        m_note->setText(tr("Could not start Python (%1), which gets the templates.").arg(python));
    });
    m_worker->start(python, {scriptPath("meme_worker.py"), "list", cacheDir()});
}

void MemeDialog::filterTemplates(const QString &text)
{
    for (int i = 0; i < m_templates->count(); ++i)
        m_templates->item(i)->setHidden(!text.isEmpty() && !m_templates->item(i)->text().contains(text, Qt::CaseInsensitive));
}

}  // namespace jot
