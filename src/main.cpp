// Jotter: a word processor with runnable code cells.
//   jotter [file.md]
#include "askpass.h"
#include "kernel.h"
#include "mainwindow.h"

#include <QApplication>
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
            std::printf("usage: jotter [file.md]\n");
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
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == "--restore" && i + 1 < args.size())
            leftover = args[++i];       // (from offerRecovery: an unsaved document of a window that went down)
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
        if (window.windowFilePath().isEmpty() && jot::MainWindow::elsewhere(file, false))
            return 0;   // another window, started in the same moment, took it and has come forward
    } else if (!leftover.isEmpty()) {
        window.restoreLeftover(leftover);
    } else if (!window.offerRecovery()) {
        window.welcome(false);      // a new install, or a new version: the tour of it
    }
    return app.exec();
}
