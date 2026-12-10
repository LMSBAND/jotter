// Jotter: a word processor with runnable code cells.
//   jotter [file.md]
#include "askpass.h"
#include "kernel.h"
#include "mainwindow.h"
#include "recall.h"

#include <QApplication>
#include <QFile>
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
                        "           Alone: the folders.\n");
            return 0;
        }
        if (!std::strcmp(argv[i], "--seen")) {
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
            std::fputs(jot::seenSaid(recall, what, text, lang).toUtf8().constData(), stdout);
            return 0;
        }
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
