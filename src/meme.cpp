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
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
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
// where they have one). A word too long for any line stays whole: the size
// is then made smaller until it fits.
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

// The largest size, from `start` down, at which the words fit in width x height.
QFont fitted(const QString &family, const QString &text, qreal width, qreal height, qreal start, QStringList *lines)
{
    QFont font(family);
    for (qreal size = start;; size *= 0.92) {
        font.setPixelSize(qMax(8, qRound(size)));
        const QFontMetricsF m(font);
        *lines = wrap(text, m, width);
        qreal widest = 0;
        for (const QString &line : *lines)
            widest = qMax(widest, m.horizontalAdvance(line));
        if ((widest <= width && lines->size() * m.lineSpacing() <= height) || font.pixelSize() <= 8)
            return font;
    }
}

// White letters with a black edge, each line centred; `top` is where the first line's top goes.
void outlined(QPainter &p, const QFont &font, const QStringList &lines, qreal width, qreal top)
{
    const QFontMetricsF m(font);
    QPainterPath path;
    qreal y = top + m.ascent();
    for (const QString &line : lines) {
        path.addText((width - m.horizontalAdvance(line)) / 2, y, font, line);
        y += m.lineSpacing();
    }
    QPen edge(Qt::black, qMax(2.0, font.pixelSize() / 7.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.strokePath(path, edge);
    p.fillPath(path, Qt::white);
}

}  // namespace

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

QImage renderMeme(const QImage &source, const MemeSpec &spec)
{
    if (source.isNull())
        return QImage();
    // Big enough for the letters to be crisp, small enough for a document.
    QImage picture = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int longest = qMax(picture.width(), picture.height());
    if (longest > 1200)
        picture = picture.scaled(picture.size() * (1200.0 / longest), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    else if (picture.width() < 500)
        picture = picture.scaled(picture.size() * (500.0 / picture.width()), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const qreal w = picture.width(), h = picture.height();
    const QString family = spec.family.isEmpty() ? memeFamily(spec.style) : spec.family;
    auto words = [&](const QString &text) { return (spec.capitals ? text.toUpper() : text).trimmed(); };

    if (spec.style == MemeSpec::Caption) {
        // The newer kind: the words on white, above the picture.
        const QString text = words(spec.top);
        const qreal pad = qRound(w * 0.045);
        QStringList lines;
        QFont font = fitted(family, text, w - 2 * pad, h * 0.6, qMax(16.0, w / 17), &lines);
        const QFontMetricsF m(font);
        const int bar = text.isEmpty() ? 0 : qRound(2 * pad + lines.size() * m.lineSpacing());
        QImage out(int(w), int(h) + bar, QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::white);
        QPainter p(&out);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
        p.drawImage(0, bar, picture);
        p.setFont(font);
        p.setPen(Qt::black);
        qreal y = pad + m.ascent();
        for (const QString &line : lines) {
            p.drawText(QPointF(pad, y), line);
            y += m.lineSpacing();
        }
        return out;
    }

    // The classic kind: white capitals with a black edge, at the top and at the bottom.
    QImage out = picture;
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const qreal margin = h * 0.03, width = w * 0.92, room = h * 0.3, start = qMin(h / 7, w / 6);
    const QString top = words(spec.top), bottom = words(spec.bottom);
    if (!top.isEmpty()) {
        QStringList lines;
        const QFont font = fitted(family, top, width, room, start, &lines);
        outlined(p, font, lines, w, margin);
    }
    if (!bottom.isEmpty()) {
        QStringList lines;
        const QFont font = fitted(family, bottom, width, room, start, &lines);
        const QFontMetricsF m(font);
        outlined(p, font, lines, w, h - margin - lines.size() * m.lineSpacing());
    }
    return out;
}

// ---- the dialog ----------------------------------------------------------------

namespace {
QString cacheDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/jotter/memes";
}
}  // namespace

MemeDialog::MemeDialog(QWidget *parent) : QDialog(parent)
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
    m_templates->setMinimumWidth(400);
    left->addWidget(m_templates, 1);
    m_fetch = new QPushButton(tr("Get the Popular Templates (from imgflip.com)"), this);
    left->addWidget(m_fetch);
    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    left->addWidget(m_note);
    layout->addLayout(left, 1);

    // Right: the words, and how it looks.
    auto *right = new QVBoxLayout;
    m_preview = new QLabel(tr("Open a picture, paste one, or pick a template."), this);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setMinimumSize(440, 360);
    m_preview->setFrameShape(QFrame::StyledPanel);
    right->addWidget(m_preview, 1);
    auto *form = new QFormLayout;
    m_style = new QComboBox(this);
    m_style->addItem(tr("Classic: words on the picture, top and bottom"));
    m_style->addItem(tr("Caption: words on white above the picture"));
    form->addRow(tr("Style:"), m_style);
    m_font = new QComboBox(this);
    m_font->addItem(tr("Impact (the classic)"), "impact");
    m_font->addItem(tr("Arial (captions)"), "caption");
    m_font->addItem(tr("Comic"), "comic");
    m_font->addItem(tr("Typewriter"), "typewriter");
    form->addRow(tr("Lettering:"), m_font);
    m_top = new QLineEdit(this);
    m_bottom = new QLineEdit(this);
    form->addRow(tr("Top text:"), m_top);
    form->addRow(tr("Bottom text:"), m_bottom);
    m_capitals = new QCheckBox(tr("ALL CAPITALS"), this);
    m_capitals->setChecked(true);
    form->addRow(QString(), m_capitals);
    right->addLayout(form);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_insert = buttons->addButton(tr("Insert"), QDialogButtonBox::AcceptRole);
    m_insert->setEnabled(false);
    right->addWidget(buttons);
    layout->addLayout(right, 1);

    connect(open, &QPushButton::clicked, this, &MemeDialog::openPicture);
    connect(paste, &QPushButton::clicked, this, &MemeDialog::pastePicture);
    connect(m_fetch, &QPushButton::clicked, this, [this] { loadTemplates(); });
    connect(m_find, &QLineEdit::textChanged, this, &MemeDialog::filterTemplates);
    connect(m_templates, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (item)
            setPicture(QImage(item->data(Qt::UserRole).toString()));
    });
    connect(m_style, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MemeDialog::styleChanged);
    connect(m_font, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MemeDialog::refresh);
    connect(m_top, &QLineEdit::textChanged, this, &MemeDialog::refresh);
    connect(m_bottom, &QLineEdit::textChanged, this, &MemeDialog::refresh);
    connect(m_capitals, &QCheckBox::toggled, this, &MemeDialog::refresh);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    resize(980, 620);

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
    MemeSpec s;
    s.style = m_style->currentIndex() == 1 ? MemeSpec::Caption : MemeSpec::Classic;
    s.top = m_top->text();
    s.bottom = s.style == MemeSpec::Classic ? m_bottom->text() : QString();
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
    const MemeSpec s = spec();
    QStringList said;
    for (const QString &text : {s.top.trimmed(), s.bottom.trimmed()})
        if (!text.isEmpty())
            said << text;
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
    m_insert->setEnabled(true);
    refresh();
}

void MemeDialog::styleChanged()
{
    m_bottom->setEnabled(m_style->currentIndex() == 0);
    m_font->setCurrentIndex(m_style->currentIndex() == 1 ? 1 : 0);      // the style's own lettering
    m_capitals->setChecked(m_style->currentIndex() == 0);
    refresh();
}

void MemeDialog::refresh()
{
    if (m_picture.isNull())
        return;
    const QImage shown = meme();
    const qreal ratio = devicePixelRatioF();
    QPixmap pixmap = QPixmap::fromImage(shown.scaled(m_preview->contentsRect().size() * ratio, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    pixmap.setDevicePixelRatio(ratio);
    m_preview->setPixmap(pixmap);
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
