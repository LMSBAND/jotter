// Jotter: a word processor with runnable code cells.
//   jotter [file.md]
#include "askpass.h"
#include "editor.h"
#include "exporter.h"
#include "kernel.h"
#include "mainwindow.h"
#include "recall.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QSettings>
#include <QIcon>
#include <cstdio>
#include <cstring>
#ifdef Q_OS_MAC
#include <QFileOpenEvent>
#include <QProcess>

// A document opened from the Finder (or dropped on the icon in the Dock) is not
// named on the command line: the system hands it over once Jotter is running.
// An untouched window becomes that document; otherwise it gets a window of its own.
class FromFinder : public QObject
{
public:
    explicit FromFinder(jot::MainWindow *window) : m_window(window) {}
    bool eventFilter(QObject *, QEvent *e) override
    {
        if (e->type() != QEvent::FileOpen)
            return false;
        const QString path = static_cast<QFileOpenEvent *>(e)->file();
        if (path.isEmpty())
            return false;
        if (m_window->windowFilePath().isEmpty() && !m_window->isWindowModified())
            m_window->open(path);
        else
            QProcess::startDetached(QCoreApplication::applicationFilePath(), {path});
        return true;
    }

private:
    jot::MainWindow *m_window;
};
#endif

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {        // answered without needing a display
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("jotter %s\n", JOTTER_VERSION);
            return 0;
        }
        if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) {
            std::printf("usage: jotter [file.md]\n"
                        "       jotter --seen [file | file:from-to | name | -] [--lang py]\n"
                        "           where code was seen before in the folders Jotter has learned:\n"
                        "           the functions of a file, some lines of it, text on standard input;\n"
                        "           or where a name is a function's or a class's and how much it is used.\n"
                        "           Alone: the folders.\n"
                        "       jotter --seen name | some words | folder | --in file-or-folder\n"
                        "           looked up, as in a reference: a name's functions with their heads, what is\n"
                        "           written about them, what they call and which functions use them; what\n"
                        "           fits some words (no word need be a whole name); what is in a folder, or\n"
                        "           (--in) a file. Words with --in: only what is in there.\n"
                        "       jotter --put [name | file:line | file | -] [--lang py]\n"
                        "           from a cell of an open document: a cell put into that document, under it.\n"
                        "           A function of a learned folder, by its name or its place (the cell then\n"
                        "           follows its file); or a file's text, or text on standard input.\n"
                        "       jotter --edit doc.md:line file\n"
                        "           from a cell of an open document: the cell at that line of the document's\n"
                        "           file is given the text of the file. Not if it was changed since the save.\n"
                        "       jotter --pdf file.md out.pdf [a4|letter]\n"
                        "           the document printed to a PDF, as Export as PDF does, with no window.\n");
            return 0;
        }
        if (!std::strcmp(argv[i], "--pdf")) {
            if (i + 2 >= argc) {
                std::fprintf(stderr, "usage: jotter --pdf file.md out.pdf [a4|letter]\n");
                return 2;
            }
            if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
                qputenv("QT_QPA_PLATFORM", "offscreen");        // nothing to show
            QApplication app(argc, argv);
            QCoreApplication::setOrganizationName("jotter");
            QCoreApplication::setApplicationName("jotter");
            const QString in = QString::fromLocal8Bit(argv[i + 1]), out = QString::fromLocal8Bit(argv[i + 2]);
            QString paper = i + 3 < argc ? QString::fromLocal8Bit(argv[i + 3]).toLower() : QString();
            if (paper != "a4" && paper != "letter")
                paper = QLocale().measurementSystem() == QLocale::MetricSystem ? "a4" : "letter";
            QFile file(in);
            if (!file.open(QIODevice::ReadOnly)) {
                std::fprintf(stderr, "jotter: could not read %s\n", argv[i + 1]);
                return 1;
            }
            if (!jot::canExportPdf()) {
                std::fprintf(stderr, "jotter: nothing here prints PDFs (jotter-pdf, or a Chromium-family browser)\n");
                return 1;
            }
            jot::Editor editor;
            editor.loadMarkdown(QString::fromUtf8(file.readAll()), QFileInfo(in).absoluteFilePath());
            jot::exportPdf(editor.document(), editor.store(), QFileInfo(in).completeBaseName(), QFileInfo(out).absoluteFilePath(),
                           paper, &app, [](bool ok) { QCoreApplication::exit(ok ? 0 : 1); });
            return app.exec();
        }
        if (!std::strcmp(argv[i], "--seen")) {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("jotter");
            QCoreApplication::setApplicationName("jotter");
            QString what, lang, text, under;
            for (int j = i + 1; j < argc; ++j) {
                if (!std::strcmp(argv[j], "--lang") && j + 1 < argc)
                    lang = QString::fromLocal8Bit(argv[++j]);
                else if (!std::strcmp(argv[j], "--in") && j + 1 < argc)
                    under = QString::fromLocal8Bit(argv[++j]);
                else        // (words need no quotes: jotter --seen write a png)
                    what += (what.isEmpty() ? "" : " ") + QString::fromLocal8Bit(argv[j]);
            }
            if (what == "-") {
                QFile in;
                if (in.open(stdin, QIODevice::ReadOnly))
                    text = QString::fromUtf8(in.readAll());
            }
            jot::Recall recall;
            if (QSettings().value("seenFresh", true).toBool())
                recall.refresh();       // as the window keeps them: what has changed in the folders since is read first
            else
                recall.load();
            std::fputs(jot::seenSaid(recall, what, text, lang, under).toUtf8().constData(), stdout);
            return 0;
        }
        if (!std::strcmp(argv[i], "--put")) {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("jotter");
            QCoreApplication::setApplicationName("jotter");
            QString what, lang, text;
            for (int j = i + 1; j < argc; ++j) {
                if (!std::strcmp(argv[j], "--lang") && j + 1 < argc)
                    lang = QString::fromLocal8Bit(argv[++j]);
                else if (what.isEmpty())
                    what = QString::fromLocal8Bit(argv[j]);
            }
            const QString page = qEnvironmentVariable("JOTTER_PAGE");   // (Kernel::page: the document the cell is in)
            if (page.isEmpty()) {
                std::fputs("jotter --put is for a cell of a document open in Jotter: there is no document here to put anything in.\n", stdout);
                return 2;
            }
            jot::Recall recall;
            if (what.isEmpty() || what == "-") {
                QFile in;
                if (in.open(stdin, QIODevice::ReadOnly))
                    text = QString::fromUtf8(in.readAll());
            } else if (QSettings().value("seenFresh", true).toBool()) {
                recall.refresh();       // (as --seen: the folders as they are now)
            } else {
                recall.load();
            }
            QString info, code, said;
            bool ok = jot::cellAsked(recall, what, text, lang, &info, &code, &said);
            if (ok)
                said = jot::Editor::giveCell(page, info, code, &ok);
            // (a file Claude wrote for this, in the folder that is for it: its work is done)
            const QString cells = qEnvironmentVariable("JOTTER_CELLS"), path = QFileInfo(what).absoluteFilePath();
            if (ok && !cells.isEmpty() && QFileInfo(what).isFile() && QDir::cleanPath(path).startsWith(QDir::cleanPath(cells) + "/"))
                QFile::remove(path);
            std::fputs(said.toUtf8().constData(), stdout);
            return ok ? 0 : 1;
        }
    }
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--edit"))
            continue;
        QCoreApplication app(argc, argv);
        const QString where = i + 1 < argc ? QString::fromLocal8Bit(argv[i + 1]) : QString();
        const QString with = i + 2 < argc ? QString::fromLocal8Bit(argv[i + 2]) : QString();
        const QString page = qEnvironmentVariable("JOTTER_PAGE");
        static const QRegularExpression place(QStringLiteral(R"(^(.+):(\d+)$)"));
        const QRegularExpressionMatch m = place.match(where);
        QFile doc(m.captured(1)), text(with);
        if (!m.hasMatch() || with.isEmpty()) {
            std::fputs("usage: jotter --edit doc.md:line file\n", stdout);
            return 2;
        }
        if (page.isEmpty()) {
            std::fputs("jotter --edit is for a cell of a document open in Jotter: there is no document here to change.\n", stdout);
            return 2;
        }
        if (!doc.open(QIODevice::ReadOnly) || !text.open(QIODevice::ReadOnly)) {
            std::printf("%s cannot be read.\n", qPrintable(doc.isOpen() ? with : m.captured(1)));
            return 1;
        }
        QString lang, was, code = QString::fromUtf8(text.readAll()).replace("\r\n", "\n");
        while (code.endsWith('\n'))
            code.chop(1);
        int nth = 0;
        if (!jot::Editor::cellInFile(QString::fromUtf8(doc.readAll()), m.captured(2).toInt(), &lang, &was, &nth)) {
            std::printf("There is no cell at line %s of %s.\n", qPrintable(m.captured(2)), qPrintable(m.captured(1)));
            return 1;
        }
        bool ok = false;
        const QString said = jot::Editor::giveEdit(page, lang, was, nth, code, &ok);
        // (as --put: a file Claude wrote for this, in the folder that is for it)
        const QString cells = qEnvironmentVariable("JOTTER_CELLS"), path = QFileInfo(with).absoluteFilePath();
        if (ok && !cells.isEmpty() && QDir::cleanPath(path).startsWith(QDir::cleanPath(cells) + "/"))
            QFile::remove(path);
        std::fputs(said.toUtf8().constData(), stdout);
        return ok ? 0 : 1;
    }
    if (jot::isAskpassCall(argc, argv))
        return jot::askpassMain(argc, argv);    // a cell's ssh (or git, or sudo -A) wants a password
#ifdef Q_OS_MAC
    // Started from the Finder, a program is given a bare PATH: add where Homebrew
    // and MacPorts put what cells run.
    qputenv("PATH", qgetenv("PATH") + ":/opt/homebrew/bin:/usr/local/bin:/opt/local/bin");
#endif
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("jotter");
    QCoreApplication::setApplicationName("jotter");
    QCoreApplication::setApplicationVersion(JOTTER_VERSION);
    QGuiApplication::setApplicationDisplayName("Jotter");
    QGuiApplication::setDesktopFileName("jotter");
    QApplication::setWindowIcon(QIcon::fromTheme("jotter", QIcon(":/jotter.svg")));
    // What a cell's ssh starts to ask for a password: this program again (the
    // AppImage as a whole, where it is one, so that it finds its libraries).
    jot::Kernel::askpassProgram = qEnvironmentVariableIsEmpty("APPIMAGE") ? QCoreApplication::applicationFilePath()
                                                                          : qEnvironmentVariable("APPIMAGE");

    const QStringList args = app.arguments();
    QString file, leftover;
    int line = 0;
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == "--restore" && i + 1 < args.size())
            leftover = args[++i];       // (from offerRecovery: an unsaved document of a window that went down)
        else if (args[i] == "--line" && i + 1 < args.size())
            line = args[++i].toInt();   // (from a click on where code was seen before: the file, at that line)
        else if (!args[i].startsWith('-'))
            file = args[i];
    }
    if (!file.isEmpty() && jot::MainWindow::elsewhere(file))
        return 0;       // open already: that window has come forward
    jot::MainWindow window;
#ifdef Q_OS_MAC
    FromFinder finder(&window);
    app.installEventFilter(&finder);
#endif
    window.show();
    if (!file.isEmpty()) {
        window.open(file);
        if (line > 0)
            window.goToLine(line);
        if (window.windowFilePath().isEmpty() && jot::MainWindow::elsewhere(file, false))
            return 0;   // another window, started in the same moment, took it and has come forward
    } else if (!leftover.isEmpty()) {
        window.restoreLeftover(leftover);
    } else if (!window.offerRecovery()) {
        window.welcome(false);      // a new install, or a new version: the tour of it
    }
    return app.exec();
}
