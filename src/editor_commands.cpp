// What menus, the toolbar and shortcuts ask the editor to do.
#include "editor.h"

#include "markdown.h"
#include "mathtex.h"
#include "photo.h"
#include "render.h"

#include <memory>
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QSaveFile>
#include <QFileDialog>
#include <QHash>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QLabel>
#include <QLocalSocket>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextList>
#include <QTimer>
#include <QVBoxLayout>

namespace jot {

namespace {

bool isOrdered(const QTextList *list)
{
    const auto s = list->format().style();
    return s != QTextListFormat::ListDisc && s != QTextListFormat::ListCircle && s != QTextListFormat::ListSquare;
}

QTextListFormat::Style bulletFor(int level)
{
    static const QTextListFormat::Style bullets[] = {QTextListFormat::ListDisc, QTextListFormat::ListCircle,
                                                     QTextListFormat::ListSquare};
    return bullets[qBound(1, level, 3) - 1];
}

bool verbatim(Kind k)
{
    return k == Code || k == Output || k == Raw || k == Fold;
}

// What a cell printed, made fit for a document: no terminal colour codes, the
// last state of any progress bar, and not thousands of lines.
QStringList cleanOutput(QString text)
{
    static const QRegularExpression ansi(QStringLiteral(R"(\x1b\[[0-9;?]*[A-Za-z])"));
    text.remove(ansi);
    while (text.endsWith('\n') || text.endsWith('\r'))
        text.chop(1);
    QStringList lines = text.split('\n');
    for (QString &line : lines) {
        if (line.endsWith('\r'))
            line.chop(1);
        const int cr = line.lastIndexOf('\r');
        if (cr >= 0)
            line = line.mid(cr + 1);
    }
    const int limit = 500;
    if (lines.size() > limit) {
        const int cut = lines.size() - limit;
        lines = lines.mid(0, limit - 50) + QStringList(QString::fromUtf8("\xE2\x80\xA6 %1 more lines \xE2\x80\xA6").arg(cut))
            + lines.mid(lines.size() - 50);
    }
    return lines;
}

// A small box to type LaTeX in, with the typeset result underneath.
class MathDialog : public QDialog
{
public:
    MathDialog(QWidget *parent, const Theme &theme, const QString &tex, bool display) : QDialog(parent), m_theme(theme)
    {
        setWindowTitle(tr("Formula"));
        auto *layout = new QVBoxLayout(this);
        m_edit = new QPlainTextEdit(tex, this);
        m_edit->setFont(theme.monoFont());
        m_edit->setPlaceholderText(tr("LaTeX, for example  \\frac{a}{b}  or  e^{i\\pi} = -1"));
        m_edit->setTabChangesFocus(true);
        m_edit->setMinimumSize(420, 90);
        m_preview = new QLabel(this);
        m_preview->setAlignment(Qt::AlignCenter);
        m_preview->setMinimumHeight(70);
        m_preview->setWordWrap(true);
        m_display = new QCheckBox(tr("On its own line, centred"), this);
        m_display->setChecked(display);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        layout->addWidget(m_edit);
        layout->addWidget(m_preview, 1);
        layout->addWidget(m_display);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        auto *timer = new QTimer(this);
        timer->setSingleShot(true);
        timer->setInterval(250);
        connect(m_edit, &QPlainTextEdit::textChanged, timer, QOverload<>::of(&QTimer::start));
        connect(timer, &QTimer::timeout, this, [this] { refresh(); });
        connect(m_display, &QCheckBox::toggled, this, [this] { refresh(); });
        connect(MathRenderer::instance(), &MathRenderer::changed, this, [this] { refresh(); });
        refresh();
        m_edit->selectAll();
    }
    QString tex() const { return m_edit->toPlainText(); }
    bool display() const { return m_display->isChecked(); }

private:
    void refresh()
    {
        const QString t = tex().trimmed();
        m_preview->setStyleSheet(QString());
        if (t.isEmpty()) {
            m_preview->setText(QString());
            return;
        }
        const auto &f = MathRenderer::instance()->get(t, display());
        if (f.state == MathRenderer::Formula::Pending) {
            m_preview->setText(QString::fromUtf8("\xE2\x80\xA6"));
        } else if (f.state == MathRenderer::Formula::Failed) {
            m_preview->setStyleSheet(QString("color: %1").arg(m_theme.error.name()));
            m_preview->setText(f.error);
        } else {
            const qreal em = 20, dpr = devicePixelRatioF();
            QImage img = MathRenderer::tinted(f, palette().color(QPalette::WindowText), qRound(f.width * em * dpr),
                                              qRound(f.height * em * dpr));
            img.setDevicePixelRatio(dpr);
            m_preview->setPixmap(QPixmap::fromImage(img));
        }
    }
    Theme m_theme;
    QPlainTextEdit *m_edit;
    QLabel *m_preview;
    QCheckBox *m_display;
};

}  // namespace

// ---- what the cursor is in ---------------------------------------------------

Kind Editor::currentKind() const
{
    return kindOf(textCursor().block());
}

int Editor::currentHeading() const
{
    return textCursor().block().blockFormat().headingLevel();
}

bool Editor::hasStyle(Style style) const
{
    const QTextCursor c = textCursor();
    const QTextCharFormat f = c.hasSelection() ? formatAt(c.selectionStart()) : currentCharFormat();
    return stylesOf(f) & style;
}

int Editor::listState() const
{
    const QTextBlock block = textCursor().block();
    const QTextList *list = block.textList();
    if (!list)
        return 0;
    if (block.blockFormat().marker() != QTextBlockFormat::MarkerType::NoMarker)
        return 3;
    return isOrdered(list) ? 2 : 1;
}

QVector<QTextBlock> Editor::selectedBlocks(const QTextCursor &c) const
{
    QVector<QTextBlock> out;
    const QTextDocument *doc = document();
    QTextBlock b = doc->findBlock(c.selectionStart());
    const QTextBlock endBlock = doc->findBlock(c.selectionEnd());
    int last = endBlock.blockNumber();
    if (c.hasSelection() && endBlock.position() == c.selectionEnd() && last > b.blockNumber())
        --last;         // a selection ending at the very start of a line does not include that line
    for (; b.isValid() && b.blockNumber() <= last; b = b.next())
        out.append(b);
    return out;
}

// ---- character formatting ------------------------------------------------------

void Editor::toggleStyle(Style style)
{
    if (verbatim(currentKind()))
        return;
    const bool on = !hasStyle(style);
    QTextCharFormat d;
    switch (style) {
    case Bold: d.setFontWeight(on ? QFont::Bold : QFont::Normal); break;
    case Italic: d.setFontItalic(on); break;
    case Strike: d.setFontStrikeOut(on); break;
    case Underline: d.setFontUnderline(on); break;
    case CodeSpan: d.setFontFixedPitch(on); break;
    default: return;
    }
    mergeCurrentCharFormat(d);
}

// Colour the selected text (or what is typed next), or highlight it: "#rrggbb", or "" for none.
void Editor::setInk(bool mark, const QString &color)
{
    const int prop = mark ? PMark : PColor;
    auto inked = [&](QTextCharFormat f) {
        if (color.isEmpty())
            f.clearProperty(prop);
        else
            f.setProperty(prop, color);
        return f;
    };
    QTextCursor c = textCursor();
    if (verbatim(kindOf(c.block())) && !c.hasSelection())
        return;
    if (!c.hasSelection()) {
        setCurrentCharFormat(inked(currentCharFormat()));
        return;
    }
    const int from = c.selectionStart(), to = c.selectionEnd();
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const QTextBlock &b : selectedBlocks(c)) {
        if (verbatim(kindOf(b)))
            continue;
        for (const QTextFragment &frag : fragments(b)) {
            if (frag.charFormat().objectType() != QTextFormat::NoObject)
                continue;
            const int a = qMax(from, frag.position()), z = qMin(to, frag.position() + frag.length());
            if (a >= z)
                continue;
            edit.setPosition(a);
            edit.setPosition(z, QTextCursor::KeepAnchor);
            edit.setCharFormat(inked(frag.charFormat()));
        }
    }
    edit.endEditBlock();
}

QString Editor::currentInk(bool mark) const
{
    return currentCharFormat().stringProperty(mark ? PMark : PColor);
}

// Centre (etc.) the paragraphs and headings the cursor or selection is in.
void Editor::alignParagraphs(int align)
{
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const QTextBlock &b : selectedBlocks(textCursor())) {
        if (!alignable(b))
            continue;
        QTextBlockFormat f = b.blockFormat();
        if (alignName(align).isEmpty())
            f.clearProperty(PAlign);
        else
            f.setProperty(PAlign, align);
        edit.setPosition(b.position());
        edit.setBlockFormat(f);
    }
    edit.endEditBlock();
}

int Editor::currentAlignment() const
{
    const QTextBlock b = textCursor().block();
    return alignable(b) ? b.blockFormat().intProperty(PAlign) : 0;
}

void Editor::clearFormatting()
{
    QTextCursor c = textCursor();
    if (!c.hasSelection()) {
        setCurrentCharFormat(QTextCharFormat());
        return;
    }
    const int from = c.selectionStart(), to = c.selectionEnd();
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (const QTextBlock &b : selectedBlocks(c)) {
        for (const QTextFragment &frag : fragments(b)) {
            if (frag.charFormat().objectType() != QTextFormat::NoObject)
                continue;       // pictures and formulas stay what they are
            const int a = qMax(from, frag.position()), z = qMin(to, frag.position() + frag.length());
            if (a >= z)
                continue;
            edit.setPosition(a);
            edit.setPosition(z, QTextCursor::KeepAnchor);
            edit.setCharFormat(QTextCharFormat());
        }
    }
    edit.endEditBlock();
}

void Editor::editLink()
{
    QTextCursor c = textCursor();
    if (verbatim(currentKind()))
        return;
    QString href;
    if (c.hasSelection()) {
        href = formatAt(c.selectionStart()).anchorHref();
    } else if (c.charFormat().isAnchor() || formatAt(c.position()).isAnchor()) {
        // inside a link: act on all of it
        href = c.charFormat().isAnchor() ? c.charFormat().anchorHref() : formatAt(c.position()).anchorHref();
        int a = c.position(), z = c.position();
        const QTextBlock b = c.block();
        while (a > b.position() && formatAt(a - 1).anchorHref() == href)
            --a;
        while (z < b.position() + b.length() - 1 && formatAt(z).anchorHref() == href)
            ++z;
        c.setPosition(a);
        c.setPosition(z, QTextCursor::KeepAnchor);
    }
    bool ok = false;
    const QString url = QInputDialog::getText(this, tr("Link"), tr("Address (empty removes the link):"), QLineEdit::Normal,
                                              href, &ok).trimmed();
    if (!ok)
        return;
    if (!c.hasSelection()) {
        if (!url.isEmpty())
            c.insertText(url, charFmt(stylesOf(currentCharFormat()), url));
        return;
    }
    QTextCharFormat d;
    d.setAnchor(!url.isEmpty());
    d.setAnchorHref(url);
    c.mergeCharFormat(d);
}

// ---- paragraph formatting --------------------------------------------------------

// Pictures and formulas can't live in code: put a formula's source back, and
// drop the character formatting.
void Editor::flatten(const QTextBlock &block)
{
    QTextCursor c(block);
    const auto frags = fragments(block);
    for (int i = frags.size() - 1; i >= 0; --i) {
        const QTextCharFormat cf = frags[i].charFormat();
        if (cf.objectType() == QTextFormat::NoObject)
            continue;
        c.setPosition(frags[i].position());
        c.setPosition(frags[i].position() + frags[i].length(), QTextCursor::KeepAnchor);
        c.insertText(cf.objectType() == ObjMath ? "$" + cf.stringProperty(PTex) + "$" : QString(), QTextCharFormat());
    }
    c.setPosition(block.position());
    c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    c.setCharFormat(QTextCharFormat());
}

void Editor::setBlockKind(Kind kind, int level)
{
    QTextCursor c = textCursor();
    QVector<QTextBlock> blocks;
    for (const QTextBlock &b : selectedBlocks(c))
        if (!tableOf(b) && kindOf(b) != Fold)
            blocks.append(b);
    if (blocks.isEmpty())
        return;
    if (kind == Quote || kind == Code) {    // these two buttons toggle
        bool all = true;
        for (const QTextBlock &b : blocks)
            all = all && kindOf(b) == kind;
        if (all)
            kind = Para;
    }
    const QTextBlockFormat fmt = blockFmt(kind, level, m_lastLang);    // one format: selected lines become one cell
    c.beginEditBlock();
    for (const QTextBlock &b : blocks) {
        if (kind == Code && kindOf(b) != Code)
            flatten(b);
        QTextCursor bc(b);
        const bool wasParen = kindOf(b) == Paren;
        bc.setBlockFormat(fmt);
        bc.setBlockCharFormat(QTextCharFormat());
        // A script's parenthetical is written in its brackets; they come and go with it.
        const QString text = b.text();
        if (kind == Paren && !wasParen) {
            if (!text.endsWith(')')) {
                bc.movePosition(QTextCursor::EndOfBlock);
                bc.insertText(QStringLiteral(")"));
            }
            if (!text.startsWith('(')) {
                bc.setPosition(b.position());
                bc.insertText(QStringLiteral("("));
            }
        } else if (wasParen && kind != Paren && text == "()") {
            bc.select(QTextCursor::LineUnderCursor);
            bc.removeSelectedText();
        }
    }
    c.endEditBlock();
    if (kind == Paren && !c.hasSelection()) {       // ...and are typed between
        QTextCursor in = textCursor();
        if (in.atBlockEnd() && in.block().text().endsWith(')')) {
            in.movePosition(QTextCursor::Left);
            setTextCursor(in);
        }
    }
    viewport()->update();
}

void Editor::toggleList(bool ordered, bool checklist)
{
    QTextCursor c = textCursor();
    QVector<QTextBlock> blocks;
    for (const QTextBlock &b : selectedBlocks(c)) {
        const Kind k = kindOf(b);
        if ((k == Para || k == Heading || k == Quote) && !tableOf(b))
            blocks.append(b);
    }
    if (blocks.isEmpty())
        return;
    auto isIt = [&](const QTextBlock &b) {
        const QTextList *list = b.textList();
        if (!list)
            return false;
        const bool box = b.blockFormat().marker() != QTextBlockFormat::MarkerType::NoMarker;
        return checklist ? box : (!box && isOrdered(list) == ordered);
    };
    bool all = true;
    for (const QTextBlock &b : blocks)
        all = all && isIt(b);

    c.beginEditBlock();
    if (all) {
        for (const QTextBlock &b : blocks)
            QTextCursor(b).setBlockFormat(QTextBlockFormat());
    } else {
        QTextList *list = nullptr;
        // carry on a list of the same kind directly above, so numbering continues
        const QTextBlock prev = blocks.first().previous();
        if (prev.isValid() && prev.textList() && prev.textList()->format().indent() == 1
            && isOrdered(prev.textList()) == (ordered && !checklist))
            list = prev.textList();
        for (const QTextBlock &b : blocks) {
            QTextBlockFormat fmt;
            if (checklist) {
                const auto was = b.blockFormat().marker();
                fmt.setMarker(was == QTextBlockFormat::MarkerType::NoMarker ? QTextBlockFormat::MarkerType::Unchecked : was);
            }
            QTextCursor bc(b);
            bc.setBlockFormat(fmt);
            if (!list) {
                QTextListFormat lf;
                lf.setIndent(1);
                lf.setStyle(ordered && !checklist ? QTextListFormat::ListDecimal : QTextListFormat::ListDisc);
                list = bc.createList(lf);
            } else {
                list->add(b);
            }
        }
    }
    c.endEditBlock();
}

void Editor::indentList(int delta)
{
    QTextCursor c = textCursor();
    c.beginEditBlock();
    for (const QTextBlock &b : selectedBlocks(c)) {
        QTextList *list = b.textList();
        if (!list)
            continue;
        const QTextListFormat fmt = list->format();
        const int level = qBound(1, fmt.indent() + delta, 6);
        if (level == fmt.indent())
            continue;
        // join the neighbouring list at that depth (so siblings share numbering), else start one
        QTextList *target = nullptr;
        for (QTextBlock p = b.previous(); p.isValid() && p.textList(); p = p.previous()) {
            const QTextListFormat pf = p.textList()->format();
            if (pf.indent() == level && isOrdered(p.textList()) == isOrdered(list)) {
                target = p.textList();
                break;
            }
            if (pf.indent() < level)
                break;
        }
        if (target) {
            target->add(b);
        } else {
            QTextListFormat nf = fmt;
            nf.setIndent(level);
            if (!isOrdered(list))
                nf.setStyle(bulletFor(level));
            QTextCursor(b).createList(nf);
        }
    }
    c.endEditBlock();
}

// ---- inserting -----------------------------------------------------------------

void Editor::insertCell(const QString &code, const QString &lang, bool run)
{
    QTextCursor c = textCursor();
    const QString info = lang.isEmpty() ? m_lastLang : lang;
    c.beginEditBlock();
    c.clearSelection();
    if (QTextTable *table = c.currentTable())
        c.setPosition(table->lastPosition() + 1);
    const QTextBlock block = c.block();
    if (emptyParagraph(block)) {
        c.setBlockFormat(blockFmt(Code, 0, info));
        c.setBlockCharFormat(QTextCharFormat());
    } else {
        // below the block the cursor is in, or below the whole cell or run it belongs to
        const QTextBlock head = cellHead(block);
        const Kind k = kindOf(block);
        const QTextBlock tail = head.isValid() ? cellEnd(head) : (k == Para || k == Heading) ? block : runLast(block);
        c.setPosition(tail.position() + tail.length() - 1);
        c.insertBlock(blockFmt(Code, 0, info), QTextCharFormat());
    }
    c.insertText(code, QTextCharFormat());
    commit(c);
    ensureCursorVisible();
    setFocus();
    if (run)
        runCell(false);
}

// ---- files that cells name ----------------------------------------------------

// The folder a shell script is in after what it has run of itself so far: the
// one it started in, moved by each "cd" (one that names a folder there is).
static QString folderAfter(const QString &start, const QString &script)
{
    static const QRegularExpression cd(QStringLiteral(R"RX((?:^|\n|&&|\|\||;)\s*cd\s+("[^"\n]*"|'[^'\n]*'|[^\s;&|]+))RX"));
    QString dir = start;
    for (auto it = cd.globalMatch(script); it.hasNext();) {
        QString to = it.next().captured(1);
        if (to.size() >= 2 && (to.startsWith('"') || to.startsWith('\'')))
            to = to.mid(1, to.size() - 2);
        if (to == "~" || to.startsWith("~/"))
            to = QDir::homePath() + to.mid(1);
        const QFileInfo fi(QDir(dir), to);
        if (!to.contains('$') && fi.isDir())
            dir = QDir::cleanPath(fi.absoluteFilePath());
    }
    return dir;
}

// Where `at` is, in a cell or in what a cell printed: the file or folder named
// there, if there is one. A name means what it means to the cell, which runs
// in the folder the document is in - or, after a "cd" in a shell cell, in the
// folder it has gone to by then.
QString Editor::fileAt(const QTextCursor &at, int *lineNamed) const
{
    if (lineNamed)
        *lineNamed = 0;
    const QTextBlock block = at.block();
    const Kind k = kindOf(block);
    if ((k != Code && k != Output) || tableOf(block))
        return QString();
    const QString line = block.text();
    const int col = qBound(0, at.positionInBlock(), int(line.size()));
    QStringList names;
    // in quotes: all of what is quoted (a name can have spaces in it)
    for (const QChar quote : {QChar('"'), QChar('\'')}) {
        const int open = col > 0 ? line.lastIndexOf(quote, col - 1) : -1, close = line.indexOf(quote, col);
        if (open >= 0 && close > open && line.left(open + 1).count(quote) % 2 == 1)
            names << line.mid(open + 1, close - open - 1);
    }
    // otherwise what stands there between spaces and brackets...
    static const QString stops = QStringLiteral(" \t\"'`()[]{}<>,;=|*?");
    int from = col, to = col;
    while (from > 0 && !stops.contains(line[from - 1]))
        --from;
    while (to < line.size() && !stops.contains(line[to]))
        ++to;
    QString word = line.mid(from, to - from);
    names << word;
    // ...without the line a compiler names after it (plot.py:12:3:), or the full stop of a sentence
    static const QRegularExpression where(QStringLiteral(R"(^(.+?):(\d+)(?::\d+)*[:.,)]*$)"));
    const auto m = where.match(word);
    if (m.hasMatch()) {
        names << m.captured(1);
        if (lineNamed)
            *lineNamed = m.captured(2).toInt();
    }
    while (!word.isEmpty() && QStringLiteral(".,:!").contains(word.back())) {
        word.chop(1);
        names << word;
    }
    const QString home = m_store.docPath.isEmpty() ? QDir::homePath() : m_store.docDir();
    QStringList folders;
    const QTextBlock head = cellHead(block);
    static const QStringList shells = {"bash", "sh", "zsh"};
    if (head.isValid() && shells.contains(langName(langOf(head)))) {
        QString info, script;
        if (k == Code) {        // as far as the name
            for (QTextBlock b = head; b.isValid() && b != block; b = b.next())
                script += b.text() + '\n';
            script += line.left(from);
        } else {
            cellSource(head, &info, &script);
        }
        const QString there = folderAfter(home, script);
        if (there != home)
            folders << there;
    }
    folders << home;
    for (QString name : qAsConst(names)) {
        if (name.startsWith("~/"))
            name = QDir::homePath() + name.mid(1);
        if (name.size() > 1024 || QString(name).remove('.').remove('/').remove('\\').isEmpty())
            continue;           // (nothing, or "." and "..": a folder, but nobody meant it)
        for (const QString &folder : qAsConst(folders)) {
            const QFileInfo fi(QDir(folder), name);     // (a full path stays what it is)
            if (fi.exists())
                return QDir::cleanPath(fi.absoluteFilePath());
        }
    }
    return QString();
}

bool Editor::isTextFile(const QString &path)
{
    const QFileInfo fi(path);
    QFile f(path);
    if (!fi.isFile() || fi.size() > 2 * 1024 * 1024 || !f.open(QIODevice::ReadOnly))
        return false;
    return !f.read(8192).contains('\0');
}

QString Editor::fileLanguage(const QString &path) { return jot::fileLanguage(path); }

// ---- a cell's code, frozen as a file ------------------------------------------------

QString Editor::frozenSuffix(const QString &lang)
{
    if (lang == "bash" || lang == "sh" || lang == "zsh")
        return QStringLiteral(".sh");
    return Kernel::sessionOf(lang) == "python" && lang != "sql" ? QStringLiteral(".py") : QString();
}

// A file's name as a cell names it: from the folder the cell runs in, where the file is in there.
static QString namedFrom(const QString &cwd, const QString &path, bool *inside = nullptr)
{
    const QString rel = QDir(cwd).relativeFilePath(path);
    const bool in = !rel.startsWith("..") && !QDir::isAbsolutePath(rel);
    if (inside)
        *inside = in;
    return QDir::fromNativeSeparators(in ? rel : path);
}

// ...and between double quotes, in a language that has \ for what would end them.
static QString quoted(QString text)
{
    return "\"" + text.replace("\\", "\\\\").replace("\"", "\\\"") + "\"";
}

bool Editor::freezeCell(const QTextBlock &head, const QString &path, QString *why)
{
    QString info, code;
    if (head.isValid())
        cellSource(head, &info, &code);
    const QString lang = langName(info), suffix = frozenSuffix(lang);
    if (suffix.isEmpty()) {
        *why = tr("A bash or a Python cell can be frozen as a file: put the cursor in one.");
        return false;
    }
    if (code.trimmed().isEmpty()) {
        *why = tr("There is nothing in the cell to freeze.");
        return false;
    }
    if (cellBusy()) {
        *why = tr("A cell is running: freeze this one when it is done.");
        return false;
    }
    const bool shell = suffix == ".sh";
    QString text = code + (code.endsWith('\n') ? "" : "\n");
    if (shell && !text.startsWith("#!"))
        text = "#!/usr/bin/env " + lang + "\n" + text;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8()) < 0 || !file.commit()) {
        *why = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    if (shell)
        QFile::setPermissions(path, QFile::permissions(path) | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther);
    bool inside = false;
    const QString name = namedFrom(m_store.docPath.isEmpty() ? QDir::homePath() : m_store.docDir(), path, &inside);
    // what runs it: the script itself; in Python `%run`, which Jotter's Python runs as it would the cell (in
    // the session, the last line's value shown), so that the cell does what it did
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_./+-]+$"));
    const QString call = !shell ? "%run " + (plain.match(name).hasMatch() ? name : "\"" + name + "\"")
                       : plain.match(name).hasMatch() ? (inside ? "./" + name : name)
                                                       : "'" + QString(inside ? "./" + name : name).replace("'", "'\\''") + "'";
    relink([&call](const QString &was, const QString &, QString *now, QString *is) {
        *now = was;
        for (const char *key : {"from", "n", "repo", "at"})     // (a linked cell's file is this one now, and it is not followed)
            *now = withInfoValue(*now, QString::fromLatin1(key), QString());
        *is = call;
        return true;
    }, false, head);
    return true;
}

void Editor::freeze()
{
    const QTextBlock head = cellHead(textCursor().block());
    QString info, code, why;
    if (head.isValid())
        cellSource(head, &info, &code);
    const QString suffix = frozenSuffix(langName(info));
    if (suffix.isEmpty() || code.trimmed().isEmpty()) {
        freezeCell(head, QString(), &why);              // (says what is wrong)
        emit status(why);
        return;
    }
    const QString dir = m_store.docPath.isEmpty() ? QDir::homePath() : m_store.docDir();
    const QString path = QFileDialog::getSaveFileName(this, tr("Freeze the Cell as a File"), dir + "/cell" + suffix,
                                                      suffix == ".sh" ? tr("Shell scripts (*.sh);;All files (*)") : tr("Python (*.py);;All files (*)"));
    if (path.isEmpty())
        return;
    if (freezeCell(head, path, &why))
        emit status(tr("The cell's code is %1 now, and the cell runs it. Right-click its name to edit it.").arg(QFileInfo(path).fileName()));
    else
        emit status(why);
}

// ---- what is selected, as an environment variable ---------------------------------

QString Editor::variableRead(const QString &lang, const QString &name)
{
    if (lang == "bash" || lang == "sh" || lang == "zsh")
        return "$" + name;
    if (Kernel::sessionOf(lang) == "python" && lang != "sql")
        return "os.environ[\"" + name + "\"]";
    if (lang == "r")
        return "Sys.getenv(\"" + name + "\")";
    if (lang == "javascript" || lang == "js" || lang == "node")
        return "process.env." + name;
    if (lang == "ruby")
        return "ENV[\"" + name + "\"]";
    if (lang == "perl")
        return "$ENV{" + name + "}";
    if (lang == "lua")
        return "os.getenv(\"" + name + "\")";
    if (lang == "powershell" || lang == "ps1" || lang == "pwsh")
        return "$env:" + name;
    if (lang == "batch" || lang == "bat" || lang == "cmd")
        return "%" + name + "%";
    return QString();
}

// What is selected, in one line of a cell's code. Where it is in a piece of
// quoted text, that piece: from its opening quote to its closing one.
struct Editor::Picked {
    QTextBlock block;
    QString lang, value;
    int from = 0, to = 0;       // the selection, in the line
    QChar quote;                // the quotes it is between (null: none)
    int open = -1, close = -1;  // ...and where they are
    QString prefix;             // letters right before the opening quote (Python's f, r, b)
};

bool Editor::pickVariable(Picked *p, QString *why) const
{
    const QTextCursor c = textCursor();
    const QTextBlock block = document()->findBlock(c.selectionStart());
    if (!c.hasSelection() || kindOf(block) != Code || document()->findBlock(c.selectionEnd()) != block) {
        *why = tr("Select, in one line of a cell's code, what is to be an environment variable.");
        return false;
    }
    p->block = block;
    p->lang = langName(langOf(block));
    if (variableRead(p->lang, "X").isEmpty()) {
        *why = p->lang.isEmpty() ? tr("Give the cell a language first (click its tag).")
                                 : tr("Jotter does not know how a %1 cell reads an environment variable.").arg(p->lang);
        return false;
    }
    const QString line = block.text();
    p->from = c.selectionStart() - block.position();
    p->to = c.selectionEnd() - block.position();
    // the quoted text it starts in, if it starts in one
    const bool ticks = p->lang == "javascript" || p->lang == "js" || p->lang == "node";
    const bool escapes = !(p->lang == "batch" || p->lang == "bat" || p->lang == "cmd");     // (\ before a quote keeps it from ending the text)
    auto isQuote = [&](QChar ch) { return ch == '"' || ch == '\'' || (ticks && ch == '`'); };
    QChar in;
    int open = -1;
    for (int i = 0; i < p->from; ++i) {
        const QChar ch = line[i];
        if (in.isNull()) {
            if (isQuote(ch)) {
                in = ch;
                open = i;
            }
        } else if (ch == '\\' && escapes && !(in == '\'' && frozenSuffix(p->lang) == ".sh")) {
            ++i;
        } else if (ch == in) {
            in = QChar();
        }
    }
    // (or it is the whole of one, quotes and all)
    if (in.isNull() && p->to - p->from >= 2 && isQuote(line[p->from]) && line[p->to - 1] == line[p->from]
        && !line.mid(p->from + 1, p->to - p->from - 2).contains(line[p->from])) {
        in = line[p->from];
        open = p->from;
        ++p->from;
        --p->to;
    }
    if (!in.isNull()) {
        int close = -1;
        for (int i = p->from; i < line.size(); ++i) {
            if (line[i] == '\\' && escapes && !(in == '\'' && frozenSuffix(p->lang) == ".sh"))
                ++i;
            else if (line[i] == in) {
                close = i;
                break;
            }
        }
        if (close < 0 || p->to > close) {
            *why = tr("What is selected runs past the end of the quoted text it starts in.");
            return false;
        }
        p->quote = in;
        p->open = open;
        p->close = close;
        int start = open;
        while (start > 0 && line[start - 1].isLetter())
            --start;
        if (Kernel::sessionOf(p->lang) == "python" && open - start <= 2)
            p->prefix = line.mid(start, open - start);
    }
    p->value = line.mid(p->from, p->to - p->from);
    if (p->value.trimmed().isEmpty()) {
        *why = tr("There is nothing selected to make a variable of.");
        return false;
    }
    return true;
}

bool Editor::variableValue(QString *value, QString *why) const
{
    Picked p;
    if (!pickVariable(&p, why))
        return false;
    *value = p.value;
    return true;
}

bool Editor::swapForVariable(const QString &name, QString *why)
{
    Picked p;
    if (!pickVariable(&p, why))
        return false;
    const QString line = p.block.text(), lang = p.lang;
    const bool shell = frozenSuffix(lang) == ".sh";
    const bool power = lang == "powershell" || lang == "ps1" || lang == "pwsh";
    const bool batch = lang == "batch" || lang == "bat" || lang == "cmd";
    QString read = variableRead(lang, name);
    int from = p.from, to = p.to;       // what is replaced, in the line
    QString with;
    if (batch) {
        with = read;                    // (%NAME% is put in before the line is read at all)
    } else if (shell || power) {
        // a variable is read inside double quotes, and not inside single ones
        const QChar next = to < line.size() ? line[to] : QChar();
        if (shell && (next.isLetterOrNumber() || next == '_'))
            read = "${" + name + "}";
        if (power && !p.quote.isNull() && to < p.close)
            read = "$(" + read + ")";
        if (p.quote == '\'') {
            const bool whole = from == p.open + 1 && to == p.close;
            from = whole ? p.open : from;
            to = whole ? p.close + 1 : to;
            with = whole ? "\"" + read + "\"" : (shell ? "'\"" + read + "\"'" : "' + " + read + " + '");
        } else {
            with = read;
        }
    } else if (p.quote.isNull()) {
        with = read;
    } else if (p.quote == '`') {
        with = "${" + read + "}";       // (JavaScript's own way, in text between backticks)
    } else {
        // the quoted text becomes its pieces: what was before, the variable, what was after
        const QString q = p.prefix + p.quote, before = line.mid(p.open + 1, from - p.open - 1), after = line.mid(to, p.close - to);
        QStringList pieces;
        if (!before.isEmpty())
            pieces << q + before + p.quote;
        pieces << read;
        if (!after.isEmpty())
            pieces << q + after + p.quote;
        with = lang == "r" ? (pieces.size() > 1 ? "paste0(" + pieces.join(", ") + ")" : read)
                           : pieces.join(lang == "perl" ? " . " : lang == "lua" ? " .. " : " + ");
        from = p.open - p.prefix.size();
        to = p.close + 1;
    }
    QTextCursor c(document());
    c.beginEditBlock();
    c.setPosition(p.block.position() + from);
    c.setPosition(p.block.position() + to, QTextCursor::KeepAnchor);
    c.insertText(with);
    const int end = c.position();
    int added = 0;
    if (Kernel::sessionOf(lang) == "python") {
        // os has to be there to be asked
        QString info, code;
        const QTextBlock head = cellHead(c.block());
        cellSource(head, &info, &code);
        static const QRegularExpression has(QStringLiteral(R"((?:^|\n)\s*(?:import\s+(?:[\w.]+(?:\s+as\s+\w+)?\s*,\s*)*os\b|from\s+os\s+import\b))"));
        if (!has.match(code).hasMatch()) {
            c.setPosition(head.position());
            c.insertText("import os\n");
            added = 10;
        }
    }
    c.setPosition(end + added);
    c.endEditBlock();
    setTextCursor(c);
    return true;
}

// ---- a file of data, read into a data frame -----------------------------------------

bool Editor::isData(const QString &path)
{
    static const QStringList suffixes = {"csv", "tsv", "tab", "xlsx", "xls", "xlsm"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

void Editor::insertDataCell(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    const QString file = quoted(namedFrom(m_store.docPath.isEmpty() ? QDir::homePath() : m_store.docDir(), QFileInfo(path).absoluteFilePath()));
    // what it is called: the file's name, as far as that is a name
    static const QRegularExpression other(QStringLiteral("[^A-Za-z0-9_]+"));
    static const QSet<QString> taken = {"as", "class", "def", "for", "if", "in", "is", "not", "or", "and", "from", "import", "pass", "try",
                                        "with", "while", "lambda", "data", "list", "dict", "str", "int", "type", "function", "repeat", "next"};
    QString name = QFileInfo(path).completeBaseName().toLower().replace(other, "_");
    while (name.startsWith('_'))
        name.remove(0, 1);
    while (name.endsWith('_'))
        name.chop(1);
    if (name.isEmpty() || name[0].isDigit() || taken.contains(name))
        name = "df";
    // in R where the cursor's cell is R (or the last one made was), in Python otherwise
    QString info, code;
    const QTextBlock head = cellHead(textCursor().block());
    if (head.isValid())
        cellSource(head, &info, &code);
    const bool excel = suffix.startsWith("xls"), tabs = suffix == "tsv" || suffix == "tab";
    if ((head.isValid() ? langName(info) : m_lastLang) == "r") {
        const QString read = excel ? "readxl::read_excel(%1)" : tabs ? "read.delim(%1)" : "read.csv(%1)";
        insertCell(name + " <- " + read.arg(file) + "\nhead(" + name + ")", "r", true);
    } else {
        const QString read = excel ? "pd.read_excel(%1)" : tabs ? "pd.read_csv(%1, sep=\"\\t\")" : "pd.read_csv(%1)";
        insertCell("import pandas as pd\n\n" + name + " = " + read.arg(file) + "\n" + name + ".head()", "python", true);
    }
}

// A file's text as a cell of its own, below the cell the cursor is in: to read, to change, to run.
void Editor::loadFileCell(const QString &path)
{
    QFile f(path);
    if (!isTextFile(path) || !f.open(QIODevice::ReadOnly)) {
        emit status(tr("%1 is not a file of text that fits in a cell.").arg(QFileInfo(path).fileName()));
        return;
    }
    QString text = QString::fromUtf8(f.readAll());
    text.replace("\r\n", "\n");
    while (text.endsWith('\n'))
        text.chop(1);
    insertCell(text, fileLanguage(path));
    const QTextBlock head = cellHead(textCursor().block());
    if (head.isValid()) {       // a long file: its top is what to look at
        setTextCursor(QTextCursor(head));
        ensureCursorVisible();
    }
    emit status(tr("Loaded %1").arg(QFileInfo(path).fileName()));
}

void Editor::insertImageFile(const QString &path)
{
    if (verbatim(currentKind()))
        return;
    // (a camera's file goes in upright and no bigger than a document has use for: see photo.h)
    QByteArray photo;
    QString name;
    const QString src = preparePhoto(path, &photo, &name) ? m_store.addNamed(photo, name) : m_store.addFile(path);
    textCursor().insertText(QString(QChar::ObjectReplacementCharacter), figureFmt(src));
    ensureCursorVisible();
}

// The picture of the document's folder that is under the one `src` shows: for a drawn-on picture the photo
// its layer names (marks: what the layer says is on it), for any other of that folder itself. "": it is not
// of that folder.
static QString photoUnder(const AssetStore &store, const QString &src, PhotoMarks *marks)
{
    if (!src.startsWith("asset:"))
        return QString();
    const QString name = src.mid(6);
    QFile layer(store.path(layerName(name)));
    if (isDrawnName(name) && layer.open(QIODevice::ReadOnly)) {
        QString photo;
        const PhotoMarks on = PhotoMarks::fromJson(layer.readAll(), &photo);
        if (!photo.isEmpty() && QFileInfo(photo).fileName() == photo && QFile::exists(store.path(photo))) {
            if (marks)
                *marks = on;
            return photo;
        }
    }
    return name;        // (a drawn-on one whose layer is gone is a picture like any other)
}

bool Editor::pictureMarks(int pos, QImage *photo, PhotoMarks *marks) const
{
    const QTextCharFormat f = formatAt(pos);
    if (f.objectType() != ObjFigure)
        return false;
    const QString src = f.stringProperty(PSrc);
    PhotoMarks on;
    const QString under = photoUnder(m_store, src, &on);
    const QString path = under.isEmpty() ? m_store.resolve(src) : m_store.path(under);
    const QImage image = path.isEmpty() ? QImage() : readUpright(path);
    if (image.isNull())
        return false;
    *photo = image;
    *marks = on;
    return true;
}

bool Editor::setPictureMarks(int pos, const PhotoMarks &marks)
{
    QTextCharFormat f = formatAt(pos);
    if (f.objectType() != ObjFigure)
        return false;
    const QString src = f.stringProperty(PSrc);
    QString under = photoUnder(m_store, src, nullptr);
    if (under.isEmpty()) {
        // A picture that is somewhere else on this computer: the document gets a copy of its own to draw on.
        const QString path = m_store.resolve(src);
        if (path.isEmpty() || !QFileInfo(path).isFile())
            return false;
        under = m_store.addFile(path).mid(6);
    }
    QString now = "asset:" + under;
    if (!marks.isEmpty()) {
        // The layer, and the photo with the layer on it, under a name that is of what the layer says: the same
        // marks on the same photo are the same two files, and any others are two more.
        const QImage photo = readUpright(m_store.path(under));
        if (photo.isNull())
            return false;
        const QImage flat = renderPhoto(photo, marks);
        const QByteArray layer = marks.toJson(under);
        const QString suffix = QFileInfo(under).suffix().toLower();
        const bool jpg = (suffix == "jpg" || suffix == "jpeg") && !flat.hasAlphaChannel();
        const QString stem = QFileInfo(under).completeBaseName() + ".drawn-"
                             + QString::fromLatin1(QCryptographicHash::hash(layer, QCryptographicHash::Sha1).toHex().left(8));
        const QString drawn = stem + (jpg ? ".jpg" : ".png"), folder = m_store.writeDir();
        if (!QFile::exists(folder + "/" + drawn)) {
            if (!flat.save(folder + "/" + drawn, jpg ? "JPG" : "PNG", jpg ? 92 : -1))
                return false;
            m_store.noteCreated(drawn);
        }
        if (!QFile::exists(folder + "/" + stem + ".json")) {
            QSaveFile file(folder + "/" + stem + ".json");
            if (!file.open(QIODevice::WriteOnly) || file.write(layer) < 0 || !file.commit())
                return false;
            m_store.noteCreated(stem + ".json");
        }
        now = "asset:" + drawn;
    }
    if (now == src)
        return true;
    f.setProperty(PSrc, now);
    QTextCursor c(document());
    c.setPosition(pos);
    c.setPosition(pos + 1, QTextCursor::KeepAnchor);
    c.setCharFormat(f);
    return true;
}

void Editor::drawOnPicture(int pos)
{
    if (pos < 0) {
        const QTextCursor selected = textCursor();
        if (selected.selectionEnd() - selected.selectionStart() != 1)
            return;
        pos = selected.selectionStart();
    }
    QImage photo;
    PhotoMarks marks;
    if (!pictureMarks(pos, &photo, &marks)) {
        if (formatAt(pos).objectType() == ObjFigure)
            emit status(tr("That picture is not a file on this computer, so there is nothing here to draw on."));
        return;
    }
    QTextCursor at(document());         // (a cell that prints while the window is open moves the picture along)
    at.setPosition(pos);
    PhotoDialog dialog(photo, marks, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (!setPictureMarks(at.position(), dialog.marks()))
        emit status(tr("The picture could not be written into the document's folder."));
}

void Editor::insertImage(const QImage &image, const QString &alt, qreal pageShare)
{
    if (image.isNull() || verbatim(currentKind()))
        return;
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    // As wide as asked, as a share of the page, but never wider than it is.
    const qreal width = pageShare > 0 ? qMin<qreal>(image.width(), qRound(availWidth(textCursor().position()) * pageShare)) : 0;
    textCursor().insertText(QString(QChar::ObjectReplacementCharacter), figureFmt(m_store.addBytes(data), width, alt));
    ensureCursorVisible();
}

void Editor::insertTable(int rows, int columns, const QStringList &headers)
{
    QTextCursor c = textCursor();
    if (c.currentTable())
        return;
    c.beginEditBlock();
    c.clearSelection();
    if (!emptyParagraph(c.block())) {
        const QTextBlock block = c.block(), head = cellHead(block);
        const Kind k = kindOf(block);
        const QTextBlock tail = head.isValid() ? cellEnd(head) : (k == Para || k == Heading) ? block : runLast(block);
        c.setPosition(tail.position() + tail.length() - 1);
        c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    }
    QTextTable *table = jot::insertTable(c, qMax(1, rows), qMax(1, columns));
    for (int col = 0; col < headers.size() && col < table->columns(); ++col)
        table->cellAt(0, col).firstCursorPosition().insertText(headers[col]);
    c.endEditBlock();
    // (with its header filled in, what comes next is the first line under it)
    setTextCursor(table->cellAt(headers.isEmpty() || table->rows() < 2 ? 0 : 1, 0).firstCursorPosition());
    ensureCursorVisible();
}

void Editor::tableOp(const QString &op)
{
    QTextCursor c = textCursor();
    QPointer<QTextTable> table = c.currentTable();
    if (!table)
        return;
    const QTextTableCell cell = table->cellAt(c);
    const int row = cell.row(), col = cell.column();
    c.beginEditBlock();
    if (op == "row-above")
        table->insertRows(row, 1);
    else if (op == "row-below")
        table->insertRows(row + 1, 1);
    else if (op == "col-left")
        table->insertColumns(col, 1);
    else if (op == "col-right")
        table->insertColumns(col + 1, 1);
    else if (op == "del-row")
        table->removeRows(row, 1);
    else if (op == "del-col")
        table->removeColumns(col, 1);
    else if (op == "del-table")
        table->removeRows(0, table->rows());
    if (table && op.contains("col")) {      // keep the columns equal
        QTextTableFormat f = table->format();
        f.setColumnWidthConstraints(QVector<QTextLength>(table->columns(),
                                                         QTextLength(QTextLength::PercentageLength, 100.0 / table->columns())));
        table->setFormat(f);
    }
    c.endEditBlock();
}

void Editor::editMath(bool display)
{
    QTextCursor c = textCursor();
    if (verbatim(kindOf(c.block())))
        return;
    const QTextDocument *doc = document();
    auto isMath = [&](int p) {
        return p >= 0 && doc->characterAt(p) == QChar::ObjectReplacementCharacter && formatAt(p).objectType() == ObjMath;
    };
    int pos = -1;       // an existing formula: selected, or right next to the cursor
    if (c.hasSelection() && c.selectionEnd() - c.selectionStart() == 1 && isMath(c.selectionStart()))
        pos = c.selectionStart();
    else if (!c.hasSelection() && isMath(c.position()))
        pos = c.position();
    else if (!c.hasSelection() && isMath(c.position() - 1))
        pos = c.position() - 1;

    QString tex;
    if (pos >= 0) {
        const QTextCharFormat f = formatAt(pos);
        tex = f.stringProperty(PTex);
        display = f.boolProperty(PDisplay);
    } else if (c.hasSelection()) {
        tex = c.selectedText();
        tex.remove(QChar::ObjectReplacementCharacter);
    }
    MathDialog dialog(this, theme, tex, display);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString out = dialog.tex().simplified();
    c.beginEditBlock();
    if (pos >= 0) {
        c.setPosition(pos);
        c.setPosition(pos + 1, QTextCursor::KeepAnchor);
    }
    c.removeSelectedText();
    if (!out.isEmpty()) {
        if (dialog.display() && c.block().length() > 1) {       // gets a paragraph to itself
            if (!c.atBlockEnd()) {
                c.insertBlock();
                c.movePosition(QTextCursor::PreviousBlock);
                c.movePosition(QTextCursor::EndOfBlock);
            }
            c.insertBlock(QTextBlockFormat(), QTextCharFormat());
        }
        c.insertText(QString(QChar::ObjectReplacementCharacter), mathFmt(out, dialog.display()));
    }
    c.endEditBlock();
    setTextCursor(c);
}

void Editor::insertRule()
{
    QTextCursor c = textCursor();
    if (c.currentTable())
        return;
    c.beginEditBlock();
    c.clearSelection();
    if (emptyParagraph(c.block())) {
        c.setBlockFormat(blockFmt(Rule));
    } else {
        const QTextBlock block = c.block(), head = cellHead(block);
        const QTextBlock tail = head.isValid() ? cellEnd(head) : runLast(block);
        c.setPosition(tail.position() + tail.length() - 1);
        c.insertBlock(blockFmt(Rule), QTextCharFormat());
    }
    c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    c.endEditBlock();
    setTextCursor(c);
}

// A fresh paragraph after whatever the cursor is in: the way out of a cell or table.
void Editor::paragraphBelow()
{
    QTextCursor c = textCursor();
    c.beginEditBlock();
    c.clearSelection();
    if (QTextTable *table = c.currentTable()) {
        c.setPosition(table->lastPosition() + 1);
        if (!emptyParagraph(c.block())) {
            c.insertBlock(c.blockFormat(), c.blockCharFormat());
            c.movePosition(QTextCursor::PreviousBlock);
            c.setBlockFormat(QTextBlockFormat());
        }
    } else {
        const QTextBlock block = c.block(), head = cellHead(block);
        const QTextBlock tail = head.isValid() ? cellEnd(head) : runLast(block);
        c.setPosition(tail.position() + tail.length() - 1);
        c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    }
    c.endEditBlock();
    setTextCursor(c);
    ensureCursorVisible();
}

// ---- cells ---------------------------------------------------------------------

void Editor::runCell(bool advance)
{
    const QTextBlock head = cellHead(textCursor().block());
    if (!head.isValid()) {
        emit status(tr("Put the cursor in a code cell to run it."));
        return;
    }
    if (enqueue(head) && advance) {     // as in a notebook: move on to whatever follows the cell
        const QTextBlock after = cellEnd(head).next();
        QTextCursor c(document());
        if (after.isValid())
            c.setPosition(after.position());
        else
            c.movePosition(QTextCursor::End);
        setTextCursor(c);
        ensureCursorVisible();
    }
}

void Editor::runAll()
{
    for (const QTextBlock &head : cellHeads(document())) {
        QString info, code;
        cellSource(head, &info, &code);
        // (not what was asked of Claude: that is asked again when its own cell is run, not along with everything else)
        if (Kernel::canRun(info) && langName(info) != "claude")
            enqueue(head);
    }
}

bool Editor::enqueue(const QTextBlock &head)
{
    QString info, code;
    cellSource(head, &info, &code);
    if (!Kernel::canRun(info)) {
        const QString name = langName(info);
        emit status(name.isEmpty() ? tr("Give the cell a language to run it (click its tag).")
                    : name == "claude" ? tr("A claude cell is put to Claude Code, which is not installed on this machine (claude.com/claude-code).")
                    : name == "response" || name == "thinking" ? tr("That is Claude's: what to ask it goes in the claude cell above.")
                                       : tr("Jotter does not know how to run \"%1\" on this machine.").arg(name));
        return false;
    }
    if (!cellState(head).isEmpty())
        return true;
    if (langName(info) == "claude" && code.trimmed().isEmpty()) {
        emit status(tr("Type what to ask Claude, then Ctrl+Enter."));
        return false;
    }
    m_queue.append(runRef(head));
    runNext();
    return true;
}

// ---- a claude cell's own cells ---------------------------------------------------
// Under a claude cell come, each only when there is something for it: what
// went wrong (as what the cell printed); a "thinking" cell, what Claude did on
// the way to its answer, folded away for whoever wants to open it; and a
// "response" cell, what was asked and what it said, on top of what was said
// before. They are found by where they are: right under the cell, in that order.
QTextBlock Editor::claudePart(const QTextBlock &head, const QString &which) const
{
    QTextBlock b = cellEnd(head).next();
    for (int i = 0; i < 2 && b.isValid(); ++i) {
        if (cellHead(b) != b)
            break;
        QString info, code;
        cellSource(b, &info, &code);
        const QString name = langName(info);
        if (name == which)
            return b;
        if (name != "thinking")
            break;          // (only the thinking comes before the response)
        b = cellEnd(b).next();
    }
    return QTextBlock();
}

// The last block of a cell and, where it is a claude cell, of its own cells.
QTextBlock Editor::claudeEnd(const QTextBlock &head) const
{
    for (const char *which : {"response", "thinking"}) {
        const QTextBlock part = claudePart(head, QLatin1String(which));
        if (part.isValid())
            return cellEnd(part);
    }
    return cellEnd(head);
}

// What is under a block, as far as `last`, taken out. (An empty line that what
// came after it is taken up to would otherwise become what that was.)
void Editor::removeBelow(QTextCursor &c, const QTextBlock &above, const QTextBlock &last)
{
    const QTextBlockFormat format = above.blockFormat();
    const QTextCharFormat chars = above.charFormat();
    c.setPosition(above.position() + above.length() - 1);
    c.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
    c.removeSelectedText();
    c.setBlockFormat(format);
    c.setBlockCharFormat(chars);
}

// An edit that a run makes under the cell it is running (what Claude did and
// said, a cell given to the page) is the run's own: one undo step with what
// the cell has printed. at: where something goes in, if it does. A cursor
// standing there - the mark of where the running cell ends, the one someone
// is typing with - is not to be carried along by it.
Editor::RunEdit Editor::beginRunEdit(QTextCursor &c, int at)
{
    RunEdit e;
    e.at = at;
    e.user = textCursor().position();
    e.anchor = textCursor().anchor();
    e.endsThere = at >= 0 && m_isRunning && !m_running.end.isNull() && m_running.end.position() == at;
    e.steps = document()->availableUndoSteps();
    if (m_liveSteps >= 0 && e.steps == m_liveSteps)
        c.joinPreviousEditBlock();
    else
        c.beginEditBlock();
    return e;
}

void Editor::endRunEdit(QTextCursor &c, const RunEdit &e)
{
    c.endEditBlock();
    noteRunEdit(e.steps);
    m_liveSteps = document()->availableUndoSteps();     // (the run's next edit joins this one: finishRun ends that)
    if (e.endsThere)
        m_running.end.setPosition(e.at);
    QTextCursor now = textCursor();
    if (e.at >= 0 && e.user <= e.at && (now.position() != e.user || now.anchor() != e.anchor)) {
        now.setPosition(e.anchor);
        now.setPosition(e.user, QTextCursor::KeepAnchor);
        setTextCursor(now);
    }
    viewport()->update();
}

// A claude cell's thinking cell: gone, or (steps: a line for each thing Claude did) there, folded.
void Editor::setThinking(const QTextBlock &head, const QString &steps)
{
    const QTextBlock was = claudePart(head, "thinking");
    if (!was.isValid() && steps.isEmpty())
        return;
    const QTextBlock above = cellEnd(head);
    const int at = above.position() + above.length() - 1;
    QTextCursor c(document());
    const RunEdit e = beginRunEdit(c, at);
    if (was.isValid())
        removeBelow(c, above, cellEnd(was));
    if (!steps.isEmpty()) {
        c.setPosition(at);
        c.insertBlock(blockFmt(Fold), QTextCharFormat());
        c.insertText(QString(QChar::ObjectReplacementCharacter), foldFmt("thinking", steps));
    }
    endRunEdit(c, e);
}

// ...and its response cell: what it holds is `text` now. What is the same is
// left as it is: an answer that is still coming mostly adds to the middle of
// it, above what was said before.
void Editor::setResponse(const QTextBlock &head, const QString &text)
{
    const QTextBlock was = claudePart(head, "response");
    QTextCursor c(document());
    if (!was.isValid()) {
        const QTextBlock above = claudeEnd(head);
        const int at = above.position() + above.length() - 1;
        const RunEdit e = beginRunEdit(c, at);
        c.setPosition(at);
        c.insertBlock(blockFmt(Code, 0, "response"), QTextCharFormat());
        c.insertText(text, QTextCharFormat());
        endRunEdit(c, e);
        return;
    }
    QString info, old;
    cellSource(was, &info, &old);
    if (old == text)
        return;
    const RunEdit e = beginRunEdit(c, -1);
    if (kindOf(was) == Fold) {          // (someone hid it: it is kept up all the same)
        QTextCharFormat f;
        if (objectFormat(was, ObjFold, &f)) {
            f.setProperty(PCode, text);
            c.setPosition(was.position());
            c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            c.setCharFormat(f);
        }
    } else {
        int same = 0, tail = 0;
        const int most = qMin(old.size(), text.size());
        while (same < most && old[same] == text[same])
            ++same;
        while (tail < most - same && old[old.size() - 1 - tail] == text[text.size() - 1 - tail])
            ++tail;
        c.setPosition(was.position() + same);
        c.setPosition(was.position() + old.size() - tail, QTextCursor::KeepAnchor);
        c.insertText(text.mid(same, text.size() - tail - same));
    }
    endRunEdit(c, e);
}

// What a claude cell's response cell says: what was asked, what is answered to
// it so far, and under a line what was said before.
QString Editor::responseText(const QVector<Kernel::Item> &items) const
{
    QString answer;
    for (const Kernel::Item &item : items)
        if (item.type == Kernel::Item::Text)
            answer += item.text;
    static const QRegularExpression gaps(QStringLiteral("\n{3,}"));
    answer = answer.trimmed().replace(gaps, QStringLiteral("\n\n"));
    QString text = "> " + QString(m_asked).replace("\n", "\n  ");
    if (!answer.isEmpty())
        text += "\n\n" + answer;
    if (!m_saidBefore.isEmpty())
        text += "\n\n" + QString(24, QChar(0x2500)) + "\n\n" + m_saidBefore;
    return text;
}

// What a running claude cell has to show so far, put where it belongs. As it
// comes (live), what Claude does is under the cell to be watched; when it is
// done that is folded away, and only what went wrong stays there.
void Editor::showClaude(const QTextBlock &head, const QVector<Kernel::Item> &items, bool live)
{
    QVector<Kernel::Item> under;
    QString steps;
    for (const Kernel::Item &item : items) {
        if (item.type == Kernel::Item::Step)
            steps += item.text;
        if (item.type == Kernel::Item::Error || (live && item.type == Kernel::Item::Step))
            under.append(item);
    }
    while (steps.endsWith('\n'))
        steps.chop(1);
    const int pos = head.position();
    setOutputs(head, under, true);
    if (!live)
        setThinking(document()->findBlock(pos), steps);
    setResponse(document()->findBlock(pos), responseText(items));
}

void Editor::runNext()
{
    while (!m_isRunning && !m_queue.isEmpty()) {
        RunRef ref = m_queue.takeFirst();
        QTextBlock head = headOf(ref);
        if (!head.isValid())
            continue;           // deleted while it waited
        QString info, code;
        cellSource(head, &info, &code);
        m_asking = langName(info) == "claude";
        if (m_asking) {
            // A claude cell is where Claude is spoken to, as at a terminal:
            // what was typed goes from it when it is sent, and is said back
            // under it with the answer, on top of what was said before. The
            // cell is the conversation: it goes on with its own. (Taking what
            // was typed away is an edit like any other: Undo brings it back.)
            m_asked = code.trimmed();
            m_saidBefore.clear();
            const QTextBlock response = claudePart(head, "response");
            if (response.isValid()) {
                QString its, was;
                cellSource(response, &its, &was);
                m_saidBefore = was.split('\n').mid(0, 400).join('\n');     // (what was said longest ago goes first)
            }
            const int at = head.position();
            const QTextBlock tail = cellTail(head);
            QTextCursor c(document());
            c.beginEditBlock();
            c.setPosition(at);
            c.setPosition(tail.position() + tail.length() - 1, QTextCursor::KeepAnchor);
            c.removeSelectedText();
            c.endEditBlock();
            head = document()->findBlock(at);
            ref = runRef(head);
            // which conversation, and which document it is in: neither is kept as such
            info = withInfoValue(withInfoValue(withInfoValue(info, "session", QString()), "resume", infoValue(info, "session")),
                                 "doc", m_store.docPath);
        }
        m_running = ref;
        m_isRunning = true;
        m_lastPut = QTextCursor();
        m_stopped = false;
        m_typed.clear();
        m_liveSteps = -1;       // (its output is an undo step of its own)
        m_touched = false;
        const QString cwd = m_store.docPath.isEmpty() ? QDir::homePath() : m_store.docDir();
        if (m_asking) {
            // what the last answer left under it goes; what is asked now is there at once
            const int pos = head.position();
            setOutputs(head, {}, true);
            setThinking(document()->findBlock(pos), QString());
            setResponse(document()->findBlock(pos), responseText({}));
            emit asked();
        }
        m_kernel->run(info, code, cwd, m_store.writeDir(),
                      [this](const QVector<Kernel::Item> &items, bool ok) { finishRun(items, ok); });
    }
    viewport()->update();
    emit cellsChanged();
}

void Editor::finishRun(const QVector<Kernel::Item> &items, bool ok)
{
    QTextBlock head = headOf(m_running);
    const bool typing = inRunningOutput(textCursor());
    m_live->stop();
    m_isRunning = false;
    m_running = RunRef();
    m_typed.clear();
    if (head.isValid()) {
        // (Taking out all that is under an empty line makes that line another block: the cell is asked for
        // again by where it is, after anything that may have done so.)
        const int pos = head.position();
        if (m_asking)
            showClaude(head, items, false);
        else
            setOutputs(head, items);
        if (m_asking && !m_stopped)
            emit answered(m_asked, items);
        head = document()->findBlock(pos);
        if (typing)
            toOutputEnd(head);
        // A claude cell keeps which conversation it is: what is asked in it next goes on with it.
        QString info, code;
        cellSource(head, &info, &code);
        const QString session = m_kernel->claudeSession();
        if (langName(info) == "claude" && !session.isEmpty() && infoValue(info, "session") != session) {
            relink([&session](const QString &was, const QString &, QString *now, QString *) {
                *now = withInfoValue(was, "session", session);
                return true;
            }, true, head);
        }
    }
    m_liveSteps = -1;
    m_asking = false;
    m_asked.clear();
    m_saidBefore.clear();
    // Like a notebook, an error stops the cells queued behind it. Not after
    // Stop: that emptied the queue already, and what was queued since is new.
    if (!ok && !m_stopped)
        m_queue.clear();
    m_stopped = false;
    m_runSteps = document()->availableUndoSteps();
    runNext();
    if (!m_isRunning && m_queue.isEmpty())
        refreshValues();        // the last of the cells run: what the text says of them, again
}

// The live values in the text, in order: where each is, and what it says to work out.
QVector<int> Editor::valuePositions(QStringList *exprs) const
{
    QVector<int> at;
    for (QTextBlock b = document()->firstBlock(); b.isValid(); b = b.next()) {
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (frag.charFormat().objectType() != ObjValue)
                continue;
            for (int p = frag.position(); p < frag.position() + frag.length(); ++p) {
                at.append(p);
                exprs->append(frag.charFormat().stringProperty(PExpr));
            }
        }
    }
    return at;
}

// Work every live value out again. A document can have a Python session and
// an R one, each with names of its own: a live value is worked out in the
// session of the Python or R cell last above it (of the first one below, where
// none is above; in Python's, in a document with neither). A session that is
// not running has nothing new to say: what would be its values stay as they are.
void Editor::refreshValues()
{
    QStringList exprs;
    const QVector<int> at = valuePositions(&exprs);
    if (exprs.isEmpty())
        return;
    QVector<QPair<int, bool>> cells;        // where each Python or R cell starts, and whether it is R
    for (const QTextBlock &head : cellHeads(document())) {
        QString info, code;
        cellSource(head, &info, &code);
        const QString session = Kernel::sessionOf(info);
        if (!session.isEmpty())
            cells.append({head.position(), session == "r"});
    }
    QStringList python, r;
    QVector<int> pythonAt, rAt;             // which of the values each of them is
    for (int i = 0; i < at.size(); ++i) {
        bool inR = !cells.isEmpty() && cells.first().second;
        for (const auto &cell : cells) {
            if (cell.first > at[i])
                break;
            inR = cell.second;
        }
        (inR ? r : python).append(exprs[i]);
        (inR ? rAt : pythonAt).append(i);
    }
    const QString cwd = m_store.docPath.isEmpty() ? QDir::homePath() : m_store.docDir(), figdir = m_store.writeDir();
    auto all = std::make_shared<QJsonArray>();
    for (int i = 0; i < exprs.size(); ++i)
        all->append(QJsonValue());          // (none: that value stays as it is)
    auto place = [all](const QVector<int> &which, const QJsonArray &values) {
        for (int k = 0; k < which.size() && k < values.size(); ++k)
            all->replace(which[k], values[k]);
    };
    auto done = [this, exprs, all] { applyValues(exprs, *all); };
    auto thenR = [this, r, rAt, cwd, figdir, place, done] {
        if (!m_kernel->evaluate("r", r, cwd, figdir, [rAt, place, done](const QJsonArray &values) { place(rAt, values); done(); }))
            done();
    };
    if (!m_kernel->evaluate("python", python, cwd, figdir, [pythonAt, place, thenR](const QJsonArray &values) { place(pythonAt, values); thenR(); }))
        thenR();
}

void Editor::applyValues(const QStringList &exprs, const QJsonArray &values)
{
    QStringList now;
    const QVector<int> at = valuePositions(&now);
    if (now != exprs || values.size() != exprs.size())
        return;         // the text changed while they were worked out: they will be again
    QTextDocument *doc = document();
    QTextCursor c(doc);
    const int steps = doc->availableUndoSteps();
    bool open = false;
    for (int i = 0; i < at.size(); ++i) {
        if (!values[i].isObject())
            continue;       // its session is not running: it stays as it is
        const QTextCharFormat was = formatAt(at[i]);
        const QJsonObject v = values[i].toObject();
        QTextCharFormat f = was;
        if (v.value("ok").toBool() && v.contains("image")) {     // a picture: a graph, shown here too
            f.setProperty(PSrc, "asset:" + v.value("image").toString());
            f.setProperty(PValue, QString());
            f.clearProperty(PFail);
        } else if (v.value("ok").toBool()) {
            f.setProperty(PValue, v.value("text").toString());
            f.clearProperty(PSrc);
            f.clearProperty(PFail);
        } else {
            f.setProperty(PFail, v.value("text").toString());   // (what it said before stays, marked)
        }
        if (f == was)
            continue;
        if (!open) {
            // part of the run that changed them, if nothing else was edited since
            // (and the run did change something: else that step is the last edit typed)
            if (m_runSteps >= 0 && doc->availableUndoSteps() == m_runSteps && m_runEdits.contains(m_runSteps))
                c.joinPreviousEditBlock();
            else
                c.beginEditBlock();
            open = true;
        }
        c.setPosition(at[i]);
        c.setPosition(at[i] + 1, QTextCursor::KeepAnchor);
        c.setCharFormat(f);
    }
    if (open) {
        c.endEditBlock();
        noteRunEdit(steps);
    }
    m_runSteps = -1;
}

// The live value at the cursor, or a new one there: a Python expression,
// worked out in the document's session (Insert > Live Value, or `=total`).
void Editor::editValue()
{
    QTextCursor c = textCursor();
    if (verbatim(kindOf(c.block())))
        return;
    const QTextDocument *doc = document();
    auto isValue = [&](int p) {
        return p >= 0 && doc->characterAt(p) == QChar::ObjectReplacementCharacter && formatAt(p).objectType() == ObjValue;
    };
    int pos = -1;
    if (c.hasSelection() && c.selectionEnd() - c.selectionStart() == 1 && isValue(c.selectionStart()))
        pos = c.selectionStart();
    else if (!c.hasSelection() && isValue(c.position()))
        pos = c.position();
    else if (!c.hasSelection() && isValue(c.position() - 1))
        pos = c.position() - 1;
    QString expr = pos >= 0 ? formatAt(pos).stringProperty(PExpr) : c.selectedText();
    bool ok = false;
    expr = QInputDialog::getText(this, tr("Live Value"),
                                 tr("A Python expression, worked out in this document's Python session whenever cells run.\n"
                                    "For example  total   or   f\"{mean:.1f}\"   or   len(df)"),
                                 QLineEdit::Normal, expr, &ok).trimmed();
    if (!ok)
        return;
    c.beginEditBlock();
    if (pos >= 0) {
        c.setPosition(pos);
        c.setPosition(pos + 1, QTextCursor::KeepAnchor);
    }
    const QString keep = pos >= 0 && formatAt(pos).stringProperty(PExpr) == expr ? formatAt(pos).stringProperty(PValue) : QString();
    c.removeSelectedText();
    if (!expr.isEmpty())
        c.insertText(QString(QChar::ObjectReplacementCharacter), valueFmt(expr, keep));
    c.endEditBlock();
    setTextCursor(c);
    refreshValues();
}

// Replace whatever the cell printed last time with what it printed now. What
// is the same is left as it is: output that is still coming (live) mostly
// adds to the end. The output of one run, from its first line to its last, is
// one undo step, unless something else was edited in between.
void Editor::setOutputs(const QTextBlock &head, const QVector<Kernel::Item> &items, bool live)
{
    QTextDocument *doc = document();
    QScrollBar *bar = verticalScrollBar();
    const QTextBlock tail = cellTail(head);
    const int tailEnd = tail.position() + tail.length() - 1;
    const QTextBlockFormat tailFormat = tail.blockFormat();
    const QTextCharFormat tailChar = tail.charFormat();
    const qreal before = doc->size().height();
    const bool above = doc->documentLayout()->blockBoundingRect(tail).bottom() < bar->value();
    const QTextCursor user = textCursor();
    const int userPos = user.position(), userAnchor = user.anchor();

    struct Line { QString text; bool error, image; };
    QVector<Line> want;
    for (const Kernel::Item &item : items) {
        if (item.type == Kernel::Item::Image) {
            want.append({item.text, false, true});
            continue;
        }
        for (const QString &line : cleanOutput(item.text))
            want.append({line, item.type == Kernel::Item::Error, false});
    }
    QVector<QTextBlock> have;
    QTextBlock first, last;
    if (cellOutputs(head, &first, &last)) {
        for (QTextBlock b = first; b.isValid(); b = b.next()) {
            have.append(b);
            if (b == last)
                break;
        }
    }
    auto same = [this](const QTextBlock &b, const Line &line) {
        const QString object(QChar::ObjectReplacementCharacter);
        if (line.image)
            return b.text() == object && formatAt(b.position()).stringProperty(PSrc) == "asset:" + line.text;
        return b.text() == line.text && b.blockFormat().boolProperty(PErr) == line.error && !b.text().contains(object);
    };
    int keep = 0;
    while (keep < have.size() && keep < want.size() && same(have[keep], want[keep]))
        ++keep;
    if (keep == have.size() && keep == want.size())
        return;         // as it is already

    const int at = keep == 0 ? tailEnd : have[keep - 1].position() + have[keep - 1].length() - 1;
    QTextCursor c(doc);
    const int steps = doc->availableUndoSteps();
    if (m_liveSteps >= 0 && steps == m_liveSteps)
        c.joinPreviousEditBlock();
    else
        c.beginEditBlock();
    if (keep < have.size()) {
        c.setPosition(at);
        c.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        if (keep == 0) {
            c.setBlockFormat(tailFormat);       // an empty last code line would otherwise become output
            c.setBlockCharFormat(tailChar);
        }
    }
    c.setPosition(at);
    for (int i = keep; i < want.size(); ++i) {
        const Line &line = want[i];
        if (line.image) {
            m_store.noteCreated(line.text);
            c.insertBlock(blockFmt(Output), QTextCharFormat());
            c.insertText(QString(QChar::ObjectReplacementCharacter), figureFmt("asset:" + line.text));
        } else {
            c.insertBlock(blockFmt(Output, 0, QString(), line.error), QTextCharFormat());
            c.insertText(line.text, QTextCharFormat());
        }
    }
    c.endEditBlock();
    noteRunEdit(steps);
    m_liveSteps = live ? doc->availableUndoSteps() : -1;

    // Output arriving must not move the cursor someone is typing with...
    QTextCursor now = textCursor();
    if (userPos <= tailEnd && (now.position() != userPos || now.anchor() != userAnchor)) {
        now.setPosition(userAnchor);
        now.setPosition(userPos, QTextCursor::KeepAnchor);
        setTextCursor(now);
    }
    // ...nor shift the text they are reading further down.
    if (above)
        bar->setValue(bar->value() + qRound(doc->size().height() - before));
}

void Editor::interrupt()
{
    m_queue.clear();
    if (m_isRunning)
        m_stopped = true;
    m_kernel->interrupt();
    viewport()->update();
    emit cellsChanged();
}

void Editor::restartKernel()
{
    m_queue.clear();
    m_kernel->restart();
    viewport()->update();
    emit cellsChanged();
    emit status(tr("Python session restarted: variables are gone."));
}

void Editor::clearOutputs(bool all)
{
    QVector<QTextBlock> heads;
    if (all) {
        heads = cellHeads(document());
    } else {
        const QTextBlock head = cellHead(textCursor().block());
        if (head.isValid())
            heads.append(head);
    }
    QTextCursor c(document());
    c.beginEditBlock();
    for (int i = heads.size() - 1; i >= 0; --i) {
        // (of a claude cell, what Claude did and said go too: the conversation is over)
        QString info, code;
        cellSource(heads[i], &info, &code);
        const QTextBlock own = langName(info) == "claude" ? claudeEnd(heads[i]) : QTextBlock();
        if (own.isValid() && own != cellEnd(heads[i])) {
            const int pos = heads[i].position();
            removeBelow(c, cellEnd(heads[i]), own);
            heads[i] = document()->findBlock(pos);      // (an empty line that lost what was under it is another block now)
        }
        QTextBlock last;
        if (!cellOutputs(heads[i], nullptr, &last))
            continue;
        const QTextBlock tail = cellTail(heads[i]);
        const QTextBlockFormat tailFormat = tail.blockFormat();
        const QTextCharFormat tailChar = tail.charFormat();
        c.setPosition(tail.position() + tail.length() - 1);
        c.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setBlockFormat(tailFormat);
        c.setBlockCharFormat(tailChar);
    }
    c.endEditBlock();
    // A claude cell with nothing under it is a conversation not yet begun.
    if (heads.isEmpty())
        return;
    relink([](const QString &was, const QString &, QString *now, QString *) {
        if (langName(was) != "claude" || infoValue(was, "session").isEmpty())
            return false;
        *now = withInfoValue(was, "session", QString());
        return true;
    }, true, all ? QTextBlock() : cellHead(textCursor().block()));
}

// What the cell printed, turned over: the last line first. The end of a long
// log is the part that says how it went. Asked for twice, it is as it was.
void Editor::reverseOutput()
{
    const QTextBlock head = cellHead(textCursor().block());
    QTextBlock first, last;
    if (!head.isValid() || !cellOutputs(head, &first, &last) || first == last)
        return;
    struct Line {
        QTextBlockFormat format;
        QVector<QPair<QString, QTextCharFormat>> parts;     // a picture is a part too
    };
    QVector<Line> lines;
    for (QTextBlock b = last; b.isValid(); b = b.previous()) {
        Line line{b.blockFormat(), {}};
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it)
            line.parts.append({it.fragment().text(), it.fragment().charFormat()});
        lines.append(line);
        if (b == first)
            break;
    }
    const int start = first.position();
    QTextCursor c(document());
    c.beginEditBlock();
    c.setPosition(start);
    c.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
    c.removeSelectedText();
    for (int i = 0; i < lines.size(); ++i) {
        if (i == 0)
            c.setBlockFormat(lines[i].format);
        else
            c.insertBlock(lines[i].format, QTextCharFormat());
        for (const auto &part : lines[i].parts)
            c.insertText(part.first, part.second);
    }
    c.endEditBlock();
    c.setPosition(start);       // at what is now on top
    setTextCursor(c);
}

// Take a cell out of the document, with whatever it printed. One step to undo.
void Editor::deleteCell(const QTextBlock &head)
{
    if (!head.isValid() || cellHead(head) != head)
        return;
    auto same = [&](const RunRef &ref) {
        const QTextBlock other = headOf(ref);
        return other.isValid() && other.blockNumber() == head.blockNumber();
    };
    // It may be running or waiting to: nothing of that may land on the cell that takes its place.
    for (int i = m_queue.size() - 1; i >= 0; --i)
        if (same(m_queue[i]))
            m_queue.remove(i);
    if (m_isRunning && same(m_running)) {
        m_running = RunRef();           // what it prints from here on has nowhere to go
        m_queue.clear();
        m_stopped = true;
        m_kernel->interrupt();
    }

    const QTextBlock last = cellEnd(head), prev = head.previous(), next = last.next();
    const int start = head.position(), end = last.position() + last.length() - 1;
    auto plain = [](const QTextBlock &b) { return b.isValid() && !tableOf(b); };
    QTextCursor c(document());
    c.beginEditBlock();
    if (plain(prev)) {              // from the end of the line above, which stays as it is
        c.setPosition(start - 1);
        c.setPosition(end, QTextCursor::KeepAnchor);
        c.removeSelectedText();
    } else if (plain(next)) {       // nothing above: the line below moves up, as it is
        const QTextBlockFormat format = next.blockFormat();
        const QTextCharFormat chars = next.charFormat();
        c.setPosition(start);
        c.setPosition(end + 1, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setBlockFormat(format);
        c.setBlockCharFormat(chars);
    } else {                        // the cell is all there is: an empty paragraph is left
        c.setPosition(start);
        c.setPosition(end, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setBlockFormat(QTextBlockFormat());
        c.setBlockCharFormat(QTextCharFormat());
    }
    commit(c);
    viewport()->update();
    emit cellsChanged();
}

// What moves as one past a cell: another cell with its output, a table, a run
// of list items or quotes, or one paragraph or heading.
void Editor::unitBounds(const QTextBlock &block, QTextBlock *first, QTextBlock *last) const
{
    if (QTextTable *table = tableOf(block)) {
        *first = document()->findBlock(table->firstPosition());
        *last = document()->findBlock(table->lastPosition());
        return;
    }
    const QTextBlock head = cellHead(block);
    if (head.isValid()) {
        *first = head;
        *last = cellEnd(head);
        return;
    }
    if (block.textList()) {             // a whole list, and whatever is nested in it
        QTextBlock a = block, z = block;
        while (a.previous().isValid() && a.previous().textList() && !tableOf(a.previous()))
            a = a.previous();
        while (z.next().isValid() && z.next().textList() && !tableOf(z.next()))
            z = z.next();
        *first = a;
        *last = z;
        return;
    }
    const Kind k = kindOf(block);
    *first = (k == Para || k == Heading) ? block : runFirst(block);
    *last = (k == Para || k == Heading) ? block : runLast(block);
}

bool Editor::placeCell(const QTextBlock &head, int before, bool keep)
{
    if (!head.isValid() || cellHead(head) != head)
        return false;
    const QTextBlock last = cellEnd(head);
    const int start = head.position(), end = last.position() + last.length() - 1;
    if (!keep) {
        if (!cellState(head).isEmpty()) {
            emit status(tr("That cell is running or waiting to; move it once it is done."));
            return false;
        }
        if (before >= start && before <= end + 1)
            return false;                           // where it is already
        if (before < 0 && !last.next().isValid())
            return false;
    }
    QTextCursor sel(document());
    sel.setPosition(start);
    sel.setPosition(end, QTextCursor::KeepAnchor);
    QString markdown = selectionMarkdown(sel, true);
    while (markdown.endsWith('\n'))
        markdown.chop(1);

    QTextCursor at(document());                     // follows the edits until it is used
    at.setPosition(before < 0 ? 0 : before);
    QTextCursor c(document());
    c.beginEditBlock();
    if (!keep)
        deleteCell(head);
    QTextCursor ins(document());
    if (before < 0) {
        ins.movePosition(QTextCursor::End);
        if (!emptyParagraph(ins.block()))
            ins.insertBlock(QTextBlockFormat(), QTextCharFormat());
    } else {
        const QTextBlock b = document()->findBlock(at.position());
        const QTextBlock prev = b.previous();
        if (prev.isValid() && !tableOf(prev)) {     // a fresh line after the one above
            ins.setPosition(prev.position() + prev.length() - 1);
            ins.insertBlock(QTextBlockFormat(), QTextCharFormat());
        } else {                                    // at the top, or just after a table: a fresh line before it
            ins.setPosition(b.position());
            ins.insertBlock(b.blockFormat(), b.charFormat());
            ins.movePosition(QTextCursor::PreviousBlock);
            if (QTextList *list = ins.currentList())
                list->remove(ins.block());
            ins.setBlockFormat(QTextBlockFormat());
            ins.setBlockCharFormat(QTextCharFormat());
        }
    }
    const int placed = ins.position();
    MarkdownReader reader(ins, &m_store, true);
    reader.insert(markdown);
    c.setPosition(placed);
    commit(c);
    ensureCursorVisible();
    viewport()->update();
    emit cellsChanged();
    return true;
}

void Editor::duplicateCell()
{
    const QTextBlock head = cellHead(textCursor().block());
    if (!head.isValid()) {
        emit status(tr("Put the cursor in a code cell to duplicate it."));
        return;
    }
    const QTextBlock after = cellEnd(head).next();
    placeCell(head, after.isValid() ? after.position() : -1, true);
}

void Editor::moveCell(int direction)
{
    const QTextBlock head = cellHead(textCursor().block());
    if (!head.isValid()) {
        emit status(tr("Put the cursor in a code cell to move it."));
        return;
    }
    QTextBlock first, last;
    if (direction < 0) {
        const QTextBlock above = head.previous();
        if (!above.isValid())
            return;
        unitBounds(above, &first, &last);
        placeCell(head, first.position(), false);
    } else {
        const QTextBlock below = cellEnd(head).next();
        if (!below.isValid() || (!below.next().isValid() && emptyParagraph(below)))
            return;         // (nothing below but the empty line kept at the end)
        unitBounds(below, &first, &last);
        const QTextBlock after = last.next();
        placeCell(head, after.isValid() ? after.position() : -1, false);
    }
}

// Swap one cell between shown code and the small pill that stands for hidden
// code (its output stays either way). `start` is where the cell begins; the
// caller holds the edit block. Positions, not block handles, because the
// blocks do not survive the edit.
void Editor::foldCell(QTextCursor &c, int start)
{
    const QTextBlock head = document()->findBlock(start);
    QString info, code;
    cellSource(head, &info, &code);
    const bool framed = hasBoard(head);         // its storyboard frame is the cell's, shown or hidden
    const QString drawing = boardOf(head);
    auto format = [&](QTextBlockFormat f) {
        if (framed)
            f.setProperty(PBoard, drawing);
        return f;
    };
    if (kindOf(head) == Code) {
        const QTextBlock tail = cellTail(head);
        c.setPosition(start);
        c.setPosition(tail.position() + tail.length() - 1, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setBlockFormat(format(blockFmt(Fold)));
        c.setBlockCharFormat(QTextCharFormat());
        c.insertText(QString(QChar::ObjectReplacementCharacter), foldFmt(info, code));
    } else if (kindOf(head) == Fold) {
        c.setPosition(start);
        c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setBlockFormat(format(blockFmt(Code, 0, info)));
        c.setBlockCharFormat(QTextCharFormat());
        c.insertText(code, QTextCharFormat());
    }
}

void Editor::toggleFold()
{
    const QTextBlock head = cellHead(textCursor().block());
    if (!head.isValid())
        return;
    const int start = head.position();
    QTextCursor c(document());
    c.beginEditBlock();
    foldCell(c, start);
    c.endEditBlock();
    c.setPosition(start);
    setTextCursor(c);
}

// One click: a notebook becomes a report (or back). A single undo step.
void Editor::foldAll(bool hide)
{
    QVector<int> starts;
    for (const QTextBlock &head : cellHeads(document()))
        if ((kindOf(head) == Code) == hide)
            starts.append(head.position());
    if (starts.isEmpty())
        return;
    QTextCursor c(document());
    c.beginEditBlock();
    for (int i = starts.size() - 1; i >= 0; --i)    // last first, so the earlier positions stay put
        foldCell(c, starts[i]);
    c.endEditBlock();
    ensureCursorVisible();
}

bool Editor::hasVisibleCode() const
{
    for (const QTextBlock &head : cellHeads(document()))
        if (kindOf(head) == Code)
            return true;
    return false;
}

bool Editor::hasHiddenCode() const
{
    for (const QTextBlock &head : cellHeads(document()))
        if (kindOf(head) == Fold)
            return true;
    return false;
}

void Editor::setCellLanguage(const QTextBlock &head, const QString &lang)
{
    QVector<QTextBlock> blocks;         // collect first: changing the language changes what a run is
    const int last = cellTail(head).blockNumber();
    for (QTextBlock b = head; b.isValid() && b.blockNumber() <= last; b = b.next())
        blocks.append(b);
    QTextCursor c(document());
    c.beginEditBlock();
    if (kindOf(head) == Fold) {
        QTextCharFormat f;
        if (objectFormat(head, ObjFold, &f)) {
            f.setProperty(PLang, lang);
            c.setPosition(head.position());
            c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            c.setCharFormat(f);
        }
    } else {
        for (const QTextBlock &b : blocks) {
            QTextBlockFormat f = b.blockFormat();
            f.setProperty(PLang, lang);
            c.setPosition(b.position());
            c.setBlockFormat(f);
        }
    }
    c.endEditBlock();
    m_lastLang = lang;
    if (kindOf(head) == Code)
        m_renderer->rehighlightRun(head);
    viewport()->update();
}

QString Editor::putCell(const QString &info, const QString &code, bool *ok)
{
    if (ok)
        *ok = false;
    const QString lang = langName(info);
    if (lang.isEmpty() || code.trimmed().isEmpty())
        return tr("Nothing was given to put in the document.") + "\n";
    if (!takesCells)
        return tr("This is a program's file, not a document: it is the one cell.") + "\n";
    QTextDocument *doc = document();
    const QTextCursor user = textCursor();

    // under what: the last cell given in this run, the running cell (and what a claude cell has under it of
    // its own), or the one the cursor is in
    QTextBlock under;
    const QTextBlock running = m_isRunning ? headOf(m_running) : QTextBlock();
    const QTextBlock last = (m_isRunning || m_outside) && !m_lastPut.isNull() ? cellHead(m_lastPut.block()) : QTextBlock();
    if (last.isValid()) {
        under = cellEnd(last);
    } else if (running.isValid()) {
        under = claudeEnd(running);
    } else if (QTextTable *table = user.currentTable()) {
        QTextCursor past(doc);
        past.setPosition(table->lastPosition() + 1);
        under = past.block();
    } else {
        const QTextBlock block = user.block(), head = cellHead(block);
        const Kind k = kindOf(block);
        under = head.isValid() ? cellEnd(head) : (k == Para || k == Heading) ? block : runLast(block);
    }
    const int at = under.position() + under.length() - 1;

    QTextCursor c(doc);
    const RunEdit e = beginRunEdit(c, at);
    c.setPosition(at);
    c.insertBlock(blockFmt(Code, 0, info), QTextCharFormat());
    c.insertText(code, QTextCharFormat());
    endRunEdit(c, e);
    if (m_isRunning || m_outside)
        m_lastPut = QTextCursor(doc->findBlock(at + 1));
    if (!m_isRunning)
        m_liveSteps = -1;
    emit cellsChanged();
    if (ok)
        *ok = true;

    const QString from = infoValue(info, QStringLiteral("from"));
    const QString where = running.isValid() ? tr("under the cell that is running") : tr("under the cell the cursor is in");
    return (from.isEmpty() ? tr("Put in the document %1, as a %2 cell.").arg(where, lang)
                           : tr("Put in the document %1: a %2 cell that is %3 of %4, and follows that file.")
                                 .arg(where, lang, from.section('#', -1), from.section('#', 0, 0))) + "\n";
}

QString Editor::editCell(const QString &lang, const QString &was, int nth, const QString &code, bool *ok)
{
    if (ok)
        *ok = false;
    if (code.trimmed().isEmpty())
        return tr("Nothing was given for the cell to say.") + "\n";
    QTextDocument *doc = document();
    QTextBlock head;
    int same = 0;
    for (const QTextBlock &h : cellHeads(doc)) {
        QString info, text;
        cellSource(h, &info, &text);
        if (langName(info) == lang && text == was && same++ == nth)
            head = h;
    }
    if (!head.isValid())
        return tr("No cell of the document says that now: it was changed since the document was saved. Nothing was changed.") + "\n";
    QString info, text;
    cellSource(head, &info, &text);
    if (!cellState(head).isEmpty())
        return tr("That cell is running, or waiting to: it was not changed.") + "\n";
    if (!infoValue(info, QStringLiteral("from")).isEmpty())
        return tr("That cell follows %1: change the file, and the cell changes with it.")
                   .arg(infoValue(info, QStringLiteral("from")).section('#', 0, 0)) + "\n";
    if (code == text) {
        if (ok)
            *ok = true;
        return tr("The cell says that already.") + "\n";
    }

    const int pos = head.position();
    QTextCursor c(doc);
    const RunEdit e = beginRunEdit(c, -1);
    QTextCharFormat f;
    if (kindOf(head) == Fold && objectFormat(head, ObjFold, &f)) {
        f.setProperty(PCode, code);
        c.setPosition(pos);
        c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        c.setCharFormat(f);
    } else {
        const QTextBlock tail = cellTail(head);
        c.setPosition(pos);
        c.setPosition(tail.position() + tail.length() - 1, QTextCursor::KeepAnchor);
        c.insertText(code);
    }
    endRunEdit(c, e);
    if (!m_isRunning)
        m_liveSteps = -1;
    // (only now: highlighting inside the edit would keep the page from hearing what changed)
    if (kindOf(doc->findBlock(pos)) == Code)
        m_renderer->rehighlightRun(doc->findBlock(pos));
    viewport()->update();
    emit cellsChanged();
    if (ok)
        *ok = true;
    return tr("Changed the %1 cell that began \"%2\".").arg(lang, was.section('\n', 0, 0).left(60)) + "\n";
}

bool Editor::cellInFile(const QString &markdown, int line, QString *lang, QString *code, int *nth)
{
    struct Cell { QString lang, code; int from, to; };
    QVector<Cell> cells;
    static const QRegularExpression fence(QStringLiteral("^(`{3,}|~{3,})(.*)$"));
    const QStringList lines = QString(markdown).replace("\r\n", "\n").split('\n');
    for (int i = 0; i < lines.size(); ++i) {
        const QRegularExpressionMatch m = fence.match(lines[i]);
        if (!m.hasMatch())
            continue;
        const QString open = m.captured(1);
        int end = i + 1;        // the line that closes it: as many of the same, or more, and nothing else
        while (end < lines.size() && !(lines[end].startsWith(open) && lines[end].trimmed().count(open[0]) == lines[end].trimmed().size()))
            ++end;
        cells.append({langName(m.captured(2).trimmed()), lines.mid(i + 1, end - i - 1).join('\n'), i + 1, end + 1});
        i = end;
    }
    for (int k = 0; k < cells.size(); ++k) {
        if (line < cells[k].from || line > cells[k].to)
            continue;
        *lang = cells[k].lang;
        *code = cells[k].code;
        *nth = 0;
        for (int j = 0; j < k; ++j)
            *nth += cells[j].lang == cells[k].lang && cells[j].code == cells[k].code;
        return true;
    }
    return false;
}

// What a program says at a page's door, and what the page said back (its first character: whether it was done).
static QString atDoor(const QString &page, const QJsonObject &what, bool *ok)
{
    if (ok)
        *ok = false;
    QLocalSocket door;
    door.connectToServer(page);
    if (page.isEmpty() || !door.waitForConnected(3000))
        return Editor::tr("The document this cell was run from is not open any more: nothing was put in it.") + "\n";
    door.write(QJsonDocument(what).toJson(QJsonDocument::Compact) + '\n');
    QByteArray said;
    while (door.state() != QLocalSocket::UnconnectedState && door.waitForReadyRead(10000))
        said += door.readAll();
    said += door.readAll();
    if (said.size() < 2)
        return Editor::tr("The document did not answer: nothing may have been put in it.") + "\n";
    if (ok)
        *ok = said.startsWith('+');
    return QString::fromUtf8(said.mid(1));
}

QString Editor::giveCell(const QString &page, const QString &info, const QString &code, bool *ok)
{
    return atDoor(page, QJsonObject{{"info", info}, {"code", code}}, ok);
}

QString Editor::giveEdit(const QString &page, const QString &lang, const QString &was, int nth, const QString &code, bool *ok)
{
    return atDoor(page, QJsonObject{{"lang", lang}, {"was", was}, {"nth", nth}, {"code", code}}, ok);
}

int Editor::relink(const Fetch &fetch, bool quiet, const QTextBlock &only)
{
    if (cellBusy())
        return 0;
    QTextDocument *doc = document();
    QVector<int> heads;         // from the last one up: what is above a change stays where it is
    if (only.isValid())
        heads.append(only.position());
    else {
        for (const QTextBlock &head : cellHeads(doc))
            heads.prepend(head.position());
    }
    QTextCursor c(doc);
    const int steps = doc->availableUndoSteps();
    int changed = 0;
    QVector<QTextCursor> touched;       // (cursors: they stay with their cells as the ones above them change)
    for (int pos : heads) {
        const QTextBlock head = doc->findBlock(pos);
        QString info, code, newInfo, newCode;
        cellSource(head, &info, &code);
        newInfo = info;
        newCode = code;
        if (!fetch(info, code, &newInfo, &newCode) || (newInfo == info && newCode == code))
            continue;
        if (!changed++)
            c.beginEditBlock();
        if (kindOf(head) == Fold) {
            QTextCharFormat f;
            if (objectFormat(head, ObjFold, &f)) {
                f.setProperty(PLang, newInfo);
                f.setProperty(PCode, newCode);
                c.setPosition(pos);
                c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
                c.setCharFormat(f);
            }
            continue;
        }
        if (newCode != code) {
            const QTextBlock tail = cellTail(head);
            c.setPosition(pos);
            c.setPosition(tail.position() + tail.length() - 1, QTextCursor::KeepAnchor);
            c.insertText(newCode);
        }
        if (newInfo != info) {
            QVector<QTextBlock> blocks;     // collected first: the fence line is part of what makes them one cell
            const QTextBlock first = doc->findBlock(pos);
            const int last = cellTail(first).blockNumber();
            for (QTextBlock b = first; b.isValid() && b.blockNumber() <= last; b = b.next())
                blocks.append(b);
            for (const QTextBlock &b : blocks) {
                QTextBlockFormat f = b.blockFormat();
                f.setProperty(PLang, newInfo);
                c.setPosition(b.position());
                c.setBlockFormat(f);
            }
        }
        QTextCursor at(doc);
        at.setPosition(pos);
        touched.append(at);
    }
    if (changed) {
        c.endEditBlock();
        // (a step of its own after the run's, not more of the same one: both are gone through)
        if (quiet && doc->availableUndoSteps() != steps)
            m_runEdits.insert(doc->availableUndoSteps(), steps);
        // Only now: highlighting inside the edit would keep the page from hearing what changed, and so from spacing it.
        for (const QTextCursor &at : touched)
            m_renderer->rehighlightRun(at.block());
        viewport()->update();
    }
    return changed;
}

void Editor::languageMenu(const QTextBlock &head, const QPoint &globalPos)
{
    QMenu menu(this);
    const QString current = langName(langOf(head));
    QTextCursor at(document());
    at.setPosition(head.position());
    auto choose = [this, at](const QString &lang) {
        const QTextBlock h = cellHead(at.block());
        if (h.isValid())
            setCellLanguage(h, lang);
    };
    QStringList langs = {"python", "r", "bash", "javascript", "c", "cpp", "lean", "dot", "json", "yaml", "html", "sql"};
#ifdef Q_OS_WIN
    if (!Kernel::canRun("bash"))        // (there only with Git, or where BASH in the environment variables says)
        langs.removeAll("bash");
    langs.insert(1, "powershell");
#endif
    for (const QString &lang : qAsConst(langs)) {
        QAction *a = menu.addAction(lang, this, [choose, lang] { choose(lang); });
        a->setCheckable(true);
        a->setChecked(current == lang);
    }
    menu.addAction(tr("plain text"), this, [choose] { choose(QString()); });
    menu.addSeparator();
    menu.addAction(tr("Other…"), this, [this, choose, current] {
        bool ok = false;
        const QString lang = QInputDialog::getText(this, tr("Language"), tr("Language of this cell:"), QLineEdit::Normal, current, &ok);
        if (ok)
            choose(lang.trimmed());
    });
    menu.exec(globalPos);
}

}  // namespace jot
