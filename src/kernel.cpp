#include "kernel.h"

#include "model.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextCodec>
#include <csignal>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

// The worker script is compiled in as a Qt resource (data/resources.qrc).
static void initResources()
{
    Q_INIT_RESOURCE(resources);
}

namespace jot {

namespace {

const char kMark = 0x1e;    // starts a control record in the kernel's output stream

bool isPython(const QString &name)
{
    return name == "python" || name == "python3" || name == "py" || name == "ipython";
}

// Runs in the Python kernel as well (SQLite, through Python's sqlite3).
bool isSql(const QString &name)
{
    return name == "sql";
}

struct Runner { QString ext, command, prelude = QString(); };

// language -> how to run it. {file} is the cell's source, {out} a .png the tool
// may write, {exe} the program a compiler is to produce. A prelude is put in
// front of the cell's source.
const QHash<QString, Runner> &runners()
{
    static const QHash<QString, Runner> table = {
#ifdef Q_OS_WIN
        {"powershell", {".ps1", "powershell -NoProfile -ExecutionPolicy Bypass -File {file}"}},
        {"ps1", {".ps1", "powershell -NoProfile -ExecutionPolicy Bypass -File {file}"}},
        {"pwsh", {".ps1", "pwsh -NoProfile -File {file}"}},
        {"batch", {".bat", "cmd /D /C {file}"}},
        {"bat", {".bat", "cmd /D /C {file}"}},
        {"cmd", {".bat", "cmd /D /C {file}"}},
#endif
        {"bash", {".sh", "bash {file}"}},
        {"sh", {".sh", "sh {file}"}},
        {"zsh", {".sh", "zsh {file}"}},
        {"javascript", {".js", "node {file}"}},
        {"js", {".js", "node {file}"}},
        {"node", {".js", "node {file}"}},
        {"lua", {".lua", "lua {file}"}},
        {"ruby", {".rb", "ruby {file}"}},
        {"perl", {".pl", "perl {file}"}},
        {"r", {".R", "Rscript {file}"}},
        {"c", {".c", "gcc {file} -o {exe} -lm && {exe}"}},
        {"cpp", {".cpp", "g++ {file} -o {exe} && {exe}"}},
        {"c++", {".cpp", "g++ {file} -o {exe} && {exe}"}},
        {"rust", {".rs", "rustc {file} -o {exe} && {exe}"}},
        {"go", {".go", "go run {file}"}},
        {"lean", {".lean", "lean {file}"}},
        {"lean4", {".lean", "lean {file}"}},
        {"dot", {".dot", "dot -Tpng -Gdpi=192 -o {out} {file}"}},
        {"graphviz", {".dot", "dot -Tpng -Gdpi=192 -o {out} {file}"}},
        {"gnuplot", {".gp", "gnuplot {file}",
                     "set terminal pngcairo size 1228,920 fontscale 2 linewidth 2\nset output '{out}'\n"}},
        {"mermaid", {".mmd", "mmdc -i {file} -o {out} -s 2 -b transparent"}},
    };
    return table;
}

// The bash that bash cells run with: the one BASH names in the environment
// variables; or else, on Windows, the one Git brings, which it leaves off the
// PATH (the "bash" Windows itself may have there starts Linux, where a file
// named the Windows way is not found); or else the one on the PATH.
QString s_bash;     // BASH, as the variables have it

QString bashProgram()
{
    if (!s_bash.isEmpty())
        return QStandardPaths::findExecutable(s_bash);
#ifdef Q_OS_WIN
    for (const QString &git : {QDir::fromNativeSeparators(qEnvironmentVariable("ProgramFiles")) + "/Git",
                               QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + "/Programs/Git"}) {
        if (QFile::exists(git + "/bin/bash.exe"))
            return git + "/bin/bash.exe";
    }
#endif
    return QStandardPaths::findExecutable("bash");
}

// A process that can be stopped together with everything it started: a shell
// cell's server, the program a C cell built, what a Python cell's `!` ran.
// Killing just the process would leave those running, and holding the pipe
// its output comes through. On Linux and the Mac it leads a process group of
// its own; on Windows it is put in a job object as soon as it has started.
// What is left running after a cell ends of itself is left alone, as a
// terminal would.
class GroupProcess : public QProcess
{
public:
    explicit GroupProcess(QObject *parent) : QProcess(parent) {}
    ~GroupProcess() override
    {
#ifdef Q_OS_WIN
        if (m_job)
            CloseHandle(m_job);
#endif
    }
    void adopt()    // right after start()
    {
#ifdef Q_OS_WIN
        if (m_job || state() == QProcess::NotRunning)
            return;
        m_job = CreateJobObjectW(nullptr, nullptr);
        if (!m_job)
            return;
        HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(processId()));
        if (!process || !AssignProcessToJobObject(m_job, process)) {
            CloseHandle(m_job);
            m_job = nullptr;
        }
        if (process)
            CloseHandle(process);
#endif
    }
    void stopTree()
    {
#ifdef Q_OS_WIN
        if (m_job)
            TerminateJobObject(m_job, 1);
#else
        if (processId() > 0)
            ::kill(-pid_t(processId()), SIGKILL);
#endif
        kill();
    }

protected:
#ifndef Q_OS_WIN
    void setupChildProcess() override
    {
        ::setpgid(0, 0);
    }
#endif

private:
#ifdef Q_OS_WIN
    HANDLE m_job = nullptr;
#endif
};

void stopTree(QProcess *p)
{
    if (auto *g = dynamic_cast<GroupProcess *>(p))
        g->stopTree();
    else
        p->kill();
}

// See runOnce: a bash `read` that shows its -p question even where its input
// is not a terminal. Options are read as bash reads them (-rp "x", -p"x",
// -n 1 -p "x"); what it is given goes on to the real read unchanged.
const char kReadPrompt[] = R"BASH(read() {
    case " $* " in *" -"*p*) ;; *) builtin read "$@"; return ;; esac
    local __jp= __ja= __jv= __jc= __ji=0 __jn=0 __jargs=("$@")
    while [ "$__jn" -lt "${#__jargs[@]}" ]; do
        __ja=${__jargs[__jn]}
        case $__ja in --) break ;; -?*) ;; *) break ;; esac
        __ji=1
        while [ "$__ji" -lt "${#__ja}" ]; do
            __jc=${__ja:__ji:1}
            case $__jc in
                [adinNptu])
                    if [ $((__ji + 1)) -lt "${#__ja}" ]; then __jv=${__ja:__ji+1}; else __jn=$((__jn + 1)); __jv=${__jargs[__jn]}; fi
                    [ "$__jc" = p ] && __jp=$__jv
                    break ;;
            esac
            __ji=$((__ji + 1))
        done
        __jn=$((__jn + 1))
    done
    if [ -n "$__jp" ] && [ ! -t 0 ]; then printf '%s' "$__jp" >&2; fi
    builtin read "$@"
}
if [ -n "$JOTTER_BASH_ENV" ]; then . "$JOTTER_BASH_ENV"; fi
)BASH";

// A last line that asks something and waits for the answer: a password
// (secret), or yes or no. Escape sequences already taken out.
bool asksSecret(const QString &line)
{
    static const QRegularExpression rx(QStringLiteral(R"((password|passphrase|passcode|\bPIN\b|token)[^\n]*[:?]\s*$)"),
                                       QRegularExpression::CaseInsensitiveOption);
    return rx.match(line).hasMatch();
}

bool asksQuestion(const QString &line)
{
    static const QRegularExpression rx(QStringLiteral(R"((\(yes/no[^)]*\)\s*\??|\[y(es)?/n(o)?\]\s*\??|\(y/n\)\s*\??|\[y/N\]|\[Y/n\])\s*:?\s*$)"),
                                       QRegularExpression::CaseInsensitiveOption);
    return rx.match(line).hasMatch();
}

#ifdef Q_OS_WIN
const char *const kSystemPython = "python";     // (python3.exe there is the Store's "install Python" stub)

QString shellQuote(const QString &path)
{
    return '"' + QDir::toNativeSeparators(path) + '"';
}

// What a tool printed: UTF-8 from most, the console's code page from the
// system's own commands.
QString decodeOutput(const QByteArray &bytes)
{
    QTextCodec::ConverterState state;
    const QString text = QTextCodec::codecForName("UTF-8")->toUnicode(bytes.constData(), bytes.size(), &state);
    if (state.invalidChars == 0 && state.remainingChars == 0)
        return text;
    QString wide(MultiByteToWideChar(CP_OEMCP, 0, bytes.constData(), bytes.size(), nullptr, 0), Qt::Uninitialized);
    MultiByteToWideChar(CP_OEMCP, 0, bytes.constData(), bytes.size(), reinterpret_cast<wchar_t *>(wide.data()), wide.size());
    return wide;
}
#else
const char *const kSystemPython = "python3";

QString shellQuote(QString s)
{
    return "'" + s.replace("'", "'\\''") + "'";
}

QString decodeOutput(const QByteArray &bytes)
{
    return QString::fromUtf8(bytes);
}

// A process that reads from a terminal of its own, which is also the one
// /dev/tty names for it and its children. What it prints still comes through
// the pipe, so tools go on seeing that nobody is watching (no colours, no pager).
class TerminalProcess : public GroupProcess
{
public:
    explicit TerminalProcess(QObject *parent) : GroupProcess(parent)
    {
        m_master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (m_master < 0)
            return;
        const char *name = nullptr;
        if (::grantpt(m_master) == 0 && ::unlockpt(m_master) == 0 && (name = ::ptsname(m_master)))
            m_slave = ::open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (m_slave < 0) {
            ::close(m_master);
            m_master = -1;
            return;
        }
        ::fcntl(m_master, F_SETFL, ::fcntl(m_master, F_GETFL) | O_NONBLOCK);
        struct termios t;
        if (::tcgetattr(m_slave, &t) == 0) {
            t.c_oflag &= ~tcflag_t(ONLCR);      // a line ends the way it does in the pipe
            ::tcsetattr(m_slave, TCSANOW, &t);
        }
    }
    ~TerminalProcess() override
    {
        if (m_master >= 0) {
            ::close(m_slave);
            ::close(m_master);      // hangs up on whatever the cell left running
        }
    }
    int master() const { return m_master; }

protected:
    void setupChildProcess() override
    {
        if (m_master < 0) {
            GroupProcess::setupChildProcess();
            return;
        }
        ::setsid();         // (which makes it the leader of a process group as well)
        ::ioctl(m_slave, TIOCSCTTY, 0);
        ::dup2(m_slave, STDIN_FILENO);
    }

private:
    int m_master = -1, m_slave = -1;
};

// Whatever is waiting to be read from our end of a terminal.
QByteArray readTerminal(int fd)
{
    QByteArray all;
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n <= 0)
            return all;
        all.append(buf, int(n));
    }
}
#endif

// A Lean cell inside a Lake project should see the project's imports.
QString lakeRoot(const QString &start)
{
    QDir d(start);
    do {
        if (d.exists("lakefile.lean") || d.exists("lakefile.toml"))
            return d.absolutePath();
    } while (d.cdUp());
    return QString();
}

}  // namespace

void Kernel::Job::add(const QString &s, Item::Type type)
{
    if (s.isEmpty())
        return;
    if (!items.isEmpty() && items.last().type == type && type != Item::Image)
        items.last().text += s;
    else
        items.append(Item{type, s});
}

QString Kernel::askpassProgram;

namespace {
// Bytes as far as the last whole UTF-8 character: the rest may be halfway
// through arriving.
QByteArray wholeCharacters(const QByteArray &bytes)
{
    int i = bytes.size() - 1, back = 0;
    while (i >= 0 && back < 4 && (uchar(bytes[i]) & 0xC0) == 0x80) {
        --i;
        ++back;
    }
    if (i < 0)
        return bytes;
    const uchar lead = uchar(bytes[i]);
    const int need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    return need > back + 1 ? bytes.left(i) : bytes;
}
}  // namespace

Kernel::Kernel(QObject *parent) : QObject(parent)
{
    m_token = QByteArray::number(QRandomGenerator::global()->generate64(), 16);
    m_watch.setInterval(150);
    connect(&m_watch, &QTimer::timeout, this, &Kernel::watchTerminal);
}

QString bundledPython()
{
#ifdef Q_OS_WIN
    const QString path = QCoreApplication::applicationDirPath() + "/python/python.exe";
#else
    const QString path = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../python/bin/python3");
#endif
    return QFile::exists(path) ? path : QString();
}

// ---- R ---------------------------------------------------------------------------
// The R that Jotter comes with, if it was packaged with one: a whole R in a
// folder beside the program (R/ on Windows, ../R elsewhere).
static QString bundledR()
{
#ifdef Q_OS_WIN
    const QString path = QCoreApplication::applicationDirPath() + "/R/bin/Rscript.exe";
#else
    const QString path = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../R/bin/Rscript");
#endif
    return QFile::exists(path) ? path : QString();
}

// As with Python, the machine's own R wins: it has the user's packages.
QString rProgram()
{
    static QString found, own;
    static bool looked = false;
    if (!looked) {
        looked = true;
        own = bundledR();
        found = QStandardPaths::findExecutable("Rscript");
        if (found.isEmpty())
            found = own;
    }
    return found;
}

void rEnvironment(QProcessEnvironment &env)
{
    const QString own = bundledR();
    if (own.isEmpty() || rProgram() != own)
        return;         // the machine's R is set up as the machine has it
    // Jotter's own R is wherever Jotter was put: it is told where that is, and
    // given a folder of Jotter's to install packages into (its own cannot be written to).
    const QString root = QFileInfo(own).absolutePath() + "/..";     // .../R
#ifdef Q_OS_WIN
    const QString home = QDir::cleanPath(root);
#else
    const QString home = QDir::cleanPath(root + "/lib/R");
    env.insert("RHOME", home);          // (what Rscript goes by to find R)
#endif
    QString version;
    QFile f(QDir::cleanPath(root) + "/VERSION");        // "4.6.2": written there when Jotter was packaged
    if (f.open(QIODevice::ReadOnly))
        version = QString::fromLatin1(f.readAll()).trimmed().section('.', 0, 1);
    const QString libs = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/libraries/R" + version;
    QDir().mkpath(libs);
    env.insert("R_LIBS_USER", libs);
    env.insert("JOTTER_R_LIBRARIES", libs);
#if defined(Q_OS_LINUX)
    // What R is linked against came along too, beside Jotter's own libraries.
    const QString lib = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../lib");
    const QString has = env.value("LD_LIBRARY_PATH");
    env.insert("LD_LIBRARY_PATH", has.isEmpty() ? lib : lib + ":" + has);
    env.insert("JOTTER_R_BINARIES", "https://packagemanager.posit.co/cran/__linux__/jammy/latest");
#endif
}

QString defaultPython()
{
    static QString found;
    if (!found.isEmpty())
        return found;
    found = QString::fromLatin1(kSystemPython);
    const QString bundled = bundledPython();
    if (!bundled.isEmpty()) {
#ifdef Q_OS_MAC
        // On a Mac without Apple's developer tools /usr/bin/python3 is not a Python
        // but an offer to install them, and trying it brings that up.
        if (QStandardPaths::findExecutable(found) == "/usr/bin/python3" && !QFile::exists("/Applications/Xcode.app")
            && !QFile::exists("/Library/Developer/CommandLineTools/usr/bin/python3"))
            return found = bundled;
#endif
        // The machine's own Python has the user's other packages, so it wins if it can plot.
        QProcess probe;
        probe.start(found, {"-c", "import numpy, matplotlib"});
        const bool ok = probe.waitForFinished(10000) && probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0;
        if (!ok) {
            probe.kill();
            probe.waitForFinished(500);
            found = bundled;
        }
    }
    return found;
}

// ---- libraries installed from a cell ---------------------------------------------
// `pip install` in a cell puts a library in a folder of Jotter's own, where the
// Python of every cell looks first. The Python Jotter comes with cannot be
// written to (an AppImage is read-only), and the machine's own is not Jotter's
// to change, and often refuses to be. One folder for each version of Python:
// what is built for one does not load in another.
QString librariesDir(const QString &python)
{
#ifdef Q_OS_WIN
    Q_UNUSED(python)
    return QString();
#else
    static QHash<QString, QString> found;
    if (!found.contains(python)) {
        QProcess probe;
        probe.start(python, {"-c", "import sys; print('%d.%d' % sys.version_info[:2])"});
        QString dir;
        if (probe.waitForFinished(10000) && probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0) {
            const QString version = QString::fromLatin1(probe.readAllStandardOutput()).trimmed();
            static const QRegularExpression number(QStringLiteral(R"(^\d+\.\d+$)"));
            if (number.match(version).hasMatch()) {
                dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/libraries/python" + version;
                QDir().mkpath(dir);
            }
        } else {
            probe.kill();
            probe.waitForFinished(500);
        }
        found.insert(python, dir);
    }
    return found.value(python);
#endif
}

void tidyLibraries(const QString &dir)
{
    if (dir.isEmpty())
        return;
    static const QRegularExpression joins(QStringLiteral("[-_.]+"));
    QHash<QString, QFileInfo> newest;
    QVector<QFileInfo> all;
    for (const QFileInfo &info : QDir(dir).entryInfoList({"*.dist-info"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString base = info.completeBaseName();       // name-version
        const QString name = base.left(base.lastIndexOf('-')).replace(joins, "-").toLower();
        all.append(info);
        if (!newest.contains(name) || info.lastModified() > newest.value(name).lastModified())
            newest.insert(name, info);
    }
    for (const QFileInfo &info : all) {
        const QString base = info.completeBaseName();
        const QString name = base.left(base.lastIndexOf('-')).replace(joins, "-").toLower();
        if (newest.value(name).fileName() != info.fileName())
            QDir(info.absoluteFilePath()).removeRecursively();
    }
}

namespace {

#ifndef Q_OS_WIN
// What `pip` means in a cell: the pip of the Python the cells run in, installing
// into Jotter's folder. Someone who says where to install, or is in a virtual
// environment of their own, gets what they ask for.
QString pipDir()
{
    static const char script[] =
        "#!/bin/sh\n"
        "# pip, in a Jotter cell (written by Jotter each time it starts: changes here are lost).\n"
        "py=${JOTTER_PYTHON:-python3}\n"
        "if [ \"$1\" = install ] && [ -n \"$JOTTER_LIBRARIES\" ] && [ -z \"$VIRTUAL_ENV\" ]; then\n"
        "    own=\n"
        "    for a in \"$@\"; do\n"
        "        case $a in\n"
        "            --target|--target=*|-t|--user|--prefix|--prefix=*|--root|--root=*|-e|--editable|--editable=*) own=1 ;;\n"
        "        esac\n"
        "    done\n"
        "    if [ -z \"$own\" ]; then\n"
        "        shift\n"
        "        exec \"$py\" -m pip install --target \"$JOTTER_LIBRARIES\" \"$@\"\n"
        "    fi\n"
        "fi\n"
        "exec \"$py\" -m pip \"$@\"\n";
    static QString dir;
    if (dir.isEmpty()) {
        dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/libraries/bin";
        QDir().mkpath(dir);
        for (const char *name : {"pip", "pip3"}) {
            QFile f(dir + "/" + name);
            if (!f.open(QIODevice::ReadOnly) || f.readAll() != script) {
                f.close();
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    f.write(script);
            }
            f.close();
            f.setPermissions(f.permissions() | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther);
        }
    }
    return dir;
}
#endif

// ...and what a process needs to find it all. shell: the process is not that
// Python itself, and whatever `python3` it runs may be another.
void withLibraries(QProcessEnvironment &env, const QString &python, bool shell)
{
#ifdef Q_OS_WIN
    Q_UNUSED(env)
    Q_UNUSED(python)
    Q_UNUSED(shell)
#else
    const QString libs = librariesDir(python);
    if (libs.isEmpty())
        return;
    const QString exe = QFileInfo(python).isAbsolute() ? python : QStandardPaths::findExecutable(python);
    env.insert("JOTTER_PYTHON", exe.isEmpty() ? python : exe);
    env.insert("JOTTER_LIBRARIES", libs);
    const QString bin = pipDir(), path = env.value("PATH");
    if (!path.split(':').contains(bin))
        env.insert("PATH", bin + ":" + path);
    // A Python of another version must not be handed what was built for this one.
    if (shell && QFileInfo(QStandardPaths::findExecutable("python3")).canonicalFilePath() != QFileInfo(exe).canonicalFilePath())
        return;
    const QString has = env.value("PYTHONPATH");
    if (!has.split(':').contains(libs))
        env.insert("PYTHONPATH", has.isEmpty() ? libs : libs + ":" + has);
#endif
}

}  // namespace

QProcessEnvironment pythonEnvironment(const QString &python)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONIOENCODING", "utf-8");
    env.insert("PYTHONUNBUFFERED", "1");
    withLibraries(env, python, false);
    if (python == bundledPython()) {
        env.insert("PYTHONNOUSERSITE", "1");    // the shipped Python uses the packages shipped with it, nothing else
#ifdef Q_OS_WIN
        // ...and is the one that "!python" and "!pip" in a cell mean.
        const QString dir = QDir::toNativeSeparators(QFileInfo(python).absolutePath());
        env.insert("PATH", dir + ";" + dir + "\\Scripts;" + env.value("PATH"));
#endif
    }
    return env;
}

// What every cell runs with: the user's variables, Jotter as the program that
// asks for passwords (where nothing else is named for that), and on Windows
// Jotter's own Python where "python" would otherwise be the Store's stub.
QProcessEnvironment Kernel::cellEnvironment(QProcessEnvironment env) const
{
#ifdef Q_OS_WIN
    const QString bundled = bundledPython();
    const QString onPath = QStandardPaths::findExecutable("python");
    if (!bundled.isEmpty() && (onPath.isEmpty() || onPath.contains("WindowsApps", Qt::CaseInsensitive))) {
        const QString dir = QDir::toNativeSeparators(QFileInfo(bundled).absolutePath());
        env.insert("PATH", dir + ";" + dir + "\\Scripts;" + env.value("PATH"));
    }
#endif
    withLibraries(env, python.isEmpty() ? defaultPython() : python, true);
    if (!askpassProgram.isEmpty()) {
        for (const char *name : {"SSH_ASKPASS", "GIT_ASKPASS", "SUDO_ASKPASS"})
            if (!env.contains(name) && !m_env.contains(name))
                env.insert(name, askpassProgram);
        if (!env.contains("SSH_ASKPASS_REQUIRE") && !m_env.contains("SSH_ASKPASS_REQUIRE"))
            env.insert("SSH_ASKPASS_REQUIRE", "force");     // ssh asks through it even where it has a terminal
        env.insert("JOTTER_ASKPASS", "1");
    }
    for (auto it = m_env.constBegin(); it != m_env.constEnd(); ++it)
        env.insert(it.key(), it.value());
    if (!page.isEmpty())
        env.insert("JOTTER_PAGE", page);        // (see kernel.h: what `jotter --put` gives a cell to)
    return env;
}

QString scriptPath(const QString &name)
{
    static QTemporaryDir dir(QDir::tempPath() + "/jotter-scripts-XXXXXX");
    initResources();
    const QString path = dir.path() + "/" + name;
    if (!QFile::exists(path))
        QFile::copy(":/" + name, path);
    return path;
}

Kernel::~Kernel()
{
    shutdown();
    delete m_python.decoder;
    delete m_r.decoder;
}

bool Kernel::canRun(const QString &info)
{
    const QString name = langName(info);
    if (isPython(name) || isSql(name))
        return true;
    if (name == "bash")
        return !bashProgram().isEmpty();
    if (name == "claude")
        return !claudeProgram().isEmpty();
    if (name == "r")
        return !rProgram().isEmpty();
    const auto it = runners().constFind(name);
    if (it == runners().constEnd())
        return false;
    return !QStandardPaths::findExecutable(it->command.section(' ', 0, 0)).isEmpty();
}

void Kernel::setEnvironment(const QMap<QString, QString> &vars)
{
    QJsonArray unset;
    for (auto it = m_env.constBegin(); it != m_env.constEnd(); ++it)
        if (!vars.contains(it.key()))
            unset.append(it.key());
    m_env = vars;
    s_bash = vars.value("BASH");
    for (Session *s : {&m_python, &m_r}) {
        if (!s->proc || s->proc->state() == QProcess::NotRunning)
            continue;
        QJsonObject set;        // a session that is already going learns of the change
        for (auto it = vars.constBegin(); it != vars.constEnd(); ++it)
            set.insert(it.key(), it.value());
        send(s, {{"op", "env"}, {"set", set}, {"unset", unset}});
    }
}

// One NAME=value per line, as in a .env file: blank lines and # comments are
// skipped, "export " in front and quotes around the value are allowed.
QMap<QString, QString> Kernel::parseEnvironment(const QString &text)
{
    static const QRegularExpression rx(QStringLiteral(R"(^\s*(?:export\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*=(.*)$)"));
    QMap<QString, QString> vars;
    for (const QString &line : text.split('\n')) {
        const auto m = rx.match(line);
        if (!m.hasMatch())
            continue;
        QString value = m.captured(2).trimmed();
        if (value.size() >= 2 && (value.startsWith('"') || value.startsWith('\'')) && value.endsWith(value.at(0)))
            value = value.mid(1, value.size() - 2);
        vars.insert(m.captured(1), value);
    }
    return vars;
}

void Kernel::run(const QString &info, const QString &code, const QString &cwd, const QString &figdir, Done done)
{
    m_queue.enqueue(new Job{info, code, cwd, figdir, std::move(done), {}, QString()});
    emit aboutToRun();
    pump();
}

QVector<Kernel::Item> Kernel::output() const
{
    if (!m_job)
        return {};
    QVector<Item> items = m_job->items;
    if (m_once && !m_onceOut.isEmpty()) {
        const QString text = decodeOutput(wholeCharacters(m_onceOut));
        if (!items.isEmpty() && items.last().type == Item::Text)
            items.last().text += text;
        else
            items.append(Item{Item::Text, text});
    }
    return items;
}

bool Kernel::canType() const
{
    if (!m_job)
        return false;
    if (m_pyWaiting)
        return true;
    return m_once && m_once->state() == QProcess::Running && (m_tty >= 0 || m_inputOpen);
}

bool Kernel::typingSecret() const
{
    if (m_pyWaiting)
        return m_pySecret;
    if (!m_once)
        return false;
#ifndef Q_OS_WIN
    if (m_tty >= 0) {
        struct termios t;
        return ::tcgetattr(m_tty, &t) == 0 && !(t.c_lflag & ECHO) && (t.c_lflag & ICANON);
    }
#endif
    static const QRegularExpression escapes(QStringLiteral("\x1b\\[[0-9;?]*[A-Za-z]"));
    return asksSecret(decodeOutput(m_said).remove(escapes).remove('\r').section('\n', -1).trimmed());
}

void Kernel::type(const QString &line)
{
    if (m_pyWaiting) {
        m_pyWaiting = false;
        send(m_in, {{"op", "input"}, {"text", line}});
        return;
    }
    if (!canType())
        return;
    m_askedAt = m_waitedAt = m_printed;     // (it is answered: not asked about again)
#ifndef Q_OS_WIN
    if (m_tty >= 0) {
        const QByteArray bytes = line.toUtf8() + '\n';
        if (::write(m_tty, bytes.constData(), size_t(bytes.size())) < 0)
            return;
        drainTerminal();        // its echo, if it echoes: what a terminal shows of what was typed
        return;
    }
#endif
    if (!typingSecret()) {      // nothing echoes here: Jotter does, as a terminal would
        m_onceOut += line.toUtf8() + '\n';
        emit printed();
    }
    m_once->write(line.toLocal8Bit() + '\n');
}

void Kernel::endInput()
{
    if (m_pyWaiting) {
        m_pyWaiting = false;
        send(m_in, {{"op", "input"}, {"eof", true}});
        return;
    }
    if (!canType())
        return;
#ifndef Q_OS_WIN
    if (m_tty >= 0) {
        const char eof = 4;     // Ctrl+D, as a terminal sends it
        if (::write(m_tty, &eof, 1) < 0)
            return;
        return;
    }
#endif
    m_once->closeWriteChannel();
    m_inputOpen = false;
}

// What has been written to the cell's terminal (what it echoed of the typing,
// a question a tool put to /dev/tty): part of what it printed, as in a terminal.
void Kernel::drainTerminal()
{
#ifndef Q_OS_WIN
    if (m_tty < 0)
        return;
    const QByteArray said = readTerminal(m_tty);
    if (said.isEmpty())
        return;
    m_said = (m_said + said).right(400);
    m_printed += said.size();
    m_onceOut += said;
    emit printed();
#endif
}

void Kernel::interrupt()
{
    qDeleteAll(m_queue);
    m_queue.clear();
    if (!m_job)
        return;
    if (m_once) {
        m_stopping = true;
        stopTree(m_once);
    } else if (m_in && m_in->proc && m_in->proc->state() == QProcess::Running) {
#ifdef Q_OS_WIN
        if (m_in == &m_r) {                 // R cannot be told while it is busy: its session is ended
            stopSession(&m_r);
            m_job->add("Stopped. The R session was ended: the next R cell starts a new one.", Item::Error);
            finish(false);
        } else
            send(m_in, {{"op", "interrupt"}});      // no signals there: the worker raises it in itself
#else
        ::kill(pid_t(m_in->proc->processId()), SIGINT);
#endif
    }
}

void Kernel::restart()
{
    qDeleteAll(m_queue);
    m_queue.clear();
    stopSession(&m_python);
    stopSession(&m_r);
    if (m_job && !m_once) {
        m_job->add("Kernel restarted.", Item::Error);
        finish(false);
    }
    setState(m_job ? "busy" : "off");
}

void Kernel::shutdown()
{
    qDeleteAll(m_queue);
    m_queue.clear();
    delete m_job;
    m_job = nullptr;
    stopSession(&m_python);
    stopSession(&m_r);
    if (m_once) {
        m_once->disconnect(this);
        stopTree(m_once);
        m_once->waitForFinished(500);
        delete m_once;
        m_once = nullptr;
    }
}

void Kernel::setState(const QString &state)
{
    if (state == m_state)
        return;
    m_state = state;
    emit stateChanged(state);
}

void Kernel::pump()
{
    if (m_job || m_queue.isEmpty())
        return;
    m_job = m_queue.dequeue();
    setState("busy");
#ifdef Q_OS_WIN
    AllowSetForegroundWindow(ASFW_ANY);     // the window a cell's ssh brings up to ask for a password may come to the front
#endif
    const QString name = langName(m_job->info);
    if (isPython(name) || isSql(name))
        runSession(m_job, &m_python);
    else if (name == "r" && !rProgram().isEmpty())
        runSession(m_job, &m_r);
    else if (name == "claude")
        runClaude(m_job);
    else
        runOnce(m_job);
}

QString Kernel::sessionOf(const QString &info)
{
    const QString name = langName(info);
    return isPython(name) || isSql(name) ? QStringLiteral("python") : name == "r" ? QStringLiteral("r") : QString();
}

bool Kernel::evaluate(const QString &session, const QStringList &exprs, const QString &cwd, const QString &figdir,
                      std::function<void(const QJsonArray &)> done)
{
    const bool r = session == "r";
    const Session &s = r ? m_r : m_python;
    if (!s.proc || s.proc->state() != QProcess::Running || exprs.isEmpty())
        return false;
    auto *job = new Job{r ? "r" : "python", QString(), cwd, figdir, Done(), {}, QString()};
    job->exprs = exprs;
    job->values = std::move(done);
    const Session &other = r ? m_python : m_r;
    if (other.proc && other.proc->state() == QProcess::Running) {
        auto *lend = new Job{r ? "python" : "r", QString(), cwd, figdir, Done(), {}, QString()};
        lend->lend = true;
        lend->given = job->given = std::make_shared<QJsonObject>();
        m_queue.enqueue(lend);
    }
    m_queue.enqueue(job);
    pump();
    return true;
}

void Kernel::finish(bool ok)
{
    Job *job = m_job;
    m_job = nullptr;
    m_in = nullptr;
    m_pyWaiting = false;
    if (!job)
        return;
    if (!job->tmp.isEmpty())
        QDir(job->tmp).removeRecursively();
    setState(m_python.proc || m_r.proc ? "idle" : "off");
    if (job->values)
        job->values(job->got);
    else if (job->done)
        job->done(job->items, ok);
    delete job;
    pump();
}

// ---- the sessions: Python, and R ------------------------------------------------
// Each is a process that stays, so that what one cell makes the next one has.
// They speak the same way with Jotter (kernel_worker.py, kernel_worker.R).

void Kernel::runSession(Job *job, Session *s)
{
    const bool r = s == &m_r;
    m_in = s;
    if (!s->proc || s->proc->state() == QProcess::NotRunning) {
        delete s->proc;
        auto *py = new GroupProcess(this);
        s->proc = py;
        s->proc->setProcessChannelMode(QProcess::MergedChannels);
        const QString exe = r ? rProgram() : python.isEmpty() ? defaultPython() : python;
        QProcessEnvironment env = cellEnvironment(r ? QProcessEnvironment::systemEnvironment() : pythonEnvironment(exe));
        if (r)
            rEnvironment(env);
        env.insert("JOTTER_KERNEL_TOKEN", QString::fromLatin1(m_token));
        s->proc->setProcessEnvironment(env);
        s->proc->setWorkingDirectory(job->cwd);
        connect(s->proc, &QProcess::readyReadStandardOutput, this, [this, s] { readSession(s); });
        connect(s->proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, s, r](int code, QProcess::ExitStatus) {
            s->proc->deleteLater();
            s->proc = nullptr;
            if (m_job && m_in == s) {
                m_job->add(QString("The %1 kernel stopped (exit code %2). It will restart on the next run.").arg(r ? "R" : "Python").arg(code), Item::Error);
                finish(false);
            } else if (!m_job) {
                setState(m_python.proc || m_r.proc ? "idle" : "off");
            }
        });
        connect(s->proc, &QProcess::errorOccurred, this, [this, s, r, exe](QProcess::ProcessError err) {
            if (err != QProcess::FailedToStart)
                return;
            s->proc->deleteLater();
            s->proc = nullptr;
            if (m_job && m_in == s) {
                m_job->add(QString("Could not start %1 (%2).").arg(r ? "R" : "Python", exe), Item::Error);
                finish(false);
            }
        });
        s->cwd = job->cwd;
        s->buf.clear();
        delete s->decoder;
        s->decoder = QTextCodec::codecForName("UTF-8")->makeDecoder();
        if (r)
            s->proc->start(exe, {scriptPath("kernel_worker.R")});
        else
            s->proc->start(exe, {"-u", scriptPath("kernel_worker.py")});
        py->adopt();
    } else if (job->cwd != s->cwd) {
        s->cwd = job->cwd;
        send(s, {{"op", "chdir"}, {"path", job->cwd}});
    }
    if (job->lend) {
        send(s, {{"op", "lend"}, {"id", ++m_seq}});
        return;
    }
    if (!job->exprs.isEmpty()) {
        QJsonObject request{{"op", "eval"}, {"id", ++m_seq}, {"exprs", QJsonArray::fromStringList(job->exprs)}, {"figdir", job->figdir}};
        if (job->given && !job->given->isEmpty())
            request.insert("given", *job->given);
        send(s, request);
        return;
    }
    QJsonObject request{{"op", "exec"}, {"id", ++m_seq}, {"code", job->code}, {"figdir", job->figdir}};
    if (isSql(langName(job->info)))
        request.insert("lang", "sql");
    send(s, request);
}

void Kernel::send(Session *s, const QJsonObject &msg)
{
    if (s && s->proc)
        s->proc->write(QJsonDocument(msg).toJson(QJsonDocument::Compact) + "\n");
}

void Kernel::stopSession(Session *s)
{
    if (!s->proc)
        return;
    QProcess *p = s->proc;
    s->proc = nullptr;
    p->disconnect(this);
    stopTree(p);        // with whatever its `!` lines started
    p->waitForFinished(1000);
    delete p;
}

void Kernel::readSession(Session *s)
{
    // Everything the cell prints arrives verbatim; control records are
    // \x1e<token>{json}\n and may start anywhere, even mid-line. The token is
    // this session's own, so a \x1e that a cell prints is text like any other.
    if (!s->proc)
        return;
    s->buf += s->proc->readAllStandardOutput();
    auto text = [this, s](const QByteArray &bytes) {
        if (m_job && m_in == s) {
            m_job->add(s->decoder->toUnicode(bytes));
            emit printed();
        }
    };
    const QByteArray lead = kMark + m_token;
    int from = 0;           // where to look for the next mark: what is before it is the cell's
    while (from < s->buf.size()) {
        const int mark = s->buf.indexOf(kMark, from);
        if (mark < 0) {
            text(s->buf);
            s->buf.clear();
            return;
        }
        const QByteArray seen = s->buf.mid(mark, lead.size());
        if (!lead.startsWith(seen)) {       // not ours: the cell printed it
            from = mark + 1;
            continue;
        }
        if (mark > 0) {
            text(s->buf.left(mark));
            s->buf.remove(0, mark);
        }
        from = 0;
        if (seen.size() < lead.size())
            return;         // perhaps a record: the rest of its start has not come yet
        const int end = s->buf.indexOf('\n');
        if (end < 0)
            return;         // control record not complete yet
        const QByteArray record = s->buf.mid(lead.size(), end - lead.size());
        s->buf.remove(0, end + 1);
        const QJsonObject msg = QJsonDocument::fromJson(record).object();
        const QString type = msg.value("type").toString();
        if (!m_job || m_in != s) {
            continue;
        } else if (type == "image") {
            m_job->items.append(Item{Item::Image, msg.value("name").toString()});
        } else if (type == "error") {
            m_job->add(msg.value("text").toString(), Item::Error);
        } else if (type == "values") {
            m_job->got = msg.value("values").toArray();
        } else if (type == "lent") {
            if (m_job->given)
                *m_job->given = msg.value("names").toObject();
        } else if (type == "input") {           // input() or getpass(): it waits for a line
            m_pyWaiting = true;
            m_pySecret = msg.value("secret").toBool();
            emit printed();
            emit waiting();
        } else if (type == "done" && msg.value("id").toInt() == m_seq) {
            finish(msg.value("ok").toBool());
            if (!s->proc)
                return;
        }
    }
    if (!s->buf.isEmpty()) {     // all of it the cell's (any \x1e in it was not a record)
        text(s->buf);
        s->buf.clear();
    }
}

// ---- everything else --------------------------------------------------------

void Kernel::runOnce(Job *job)
{
    const QString name = langName(job->info);
    const Runner runner = runners().value(name);
    QTemporaryDir dir(QDir::tempPath() + "/jotter-run-XXXXXX");
    dir.setAutoRemove(false);
    job->tmp = dir.path();
    const QString src = job->tmp + "/cell" + runner.ext, out = job->tmp + "/out.png";
    QFile f(src);
    if (f.open(QIODevice::WriteOnly)) {
        if (runner.ext == ".ps1")
            f.write("\xEF\xBB\xBF");        // Windows PowerShell reads a script as UTF-8 only if it says so
        f.write(QString(runner.prelude).replace("{out}", QString(out).replace("'", "''")).toUtf8());
        f.write(job->code.toUtf8() + "\n");
    }
    f.close();

    QString cwd = job->cwd, command = runner.command;
    if (name.startsWith("lean")) {
        const QString root = lakeRoot(cwd);
        if (!root.isEmpty()) {
            cwd = root;
            command = "lake env " + command;
        }
    }
#ifdef Q_OS_WIN
    const QString exe = job->tmp + "/a.exe";
#else
    const QString exe = job->tmp + "/a.out";
#endif
    command.replace("{file}", shellQuote(src)).replace("{out}", shellQuote(out)).replace("{exe}", shellQuote(exe));
    if (name == "bash" && !bashProgram().isEmpty())
        command = shellQuote(bashProgram()) + command.mid(4);       // (see bashProgram)

    GroupProcess *p = nullptr;
    m_onceOut.clear();
    m_said.clear();
    m_tty = -1;
    m_hidden = 0;
    m_quiet = 0;
    m_printed = 0;
    m_looked = -1;
    m_asking = false;
    m_askedAt = -1;
    m_stopping = false;
    m_waitedAt = -1;
    m_inputOpen = false;
    // Its input is a terminal (or, on Windows, a pipe kept open): what is
    // typed into the running cell goes there. See output().
#ifndef Q_OS_WIN
    {
        auto *t = new TerminalProcess(this);
        m_tty = t->master();
        p = t;
    }
#else
    m_inputOpen = true;
#endif
    if (!p)
        p = new GroupProcess(this);
    m_once = p;
    p->setProcessChannelMode(QProcess::MergedChannels);
    connect(p, &QProcess::readyReadStandardOutput, this, [this, p] {
        if (p != m_once)
            return;
        drainTerminal();        // (first: what it echoed came before what it printed after)
        const QByteArray more = p->readAllStandardOutput();
        m_onceOut += more;
        m_said = (m_said + more).right(400);
        m_printed += more.size();
        emit printed();
    });
    p->setWorkingDirectory(cwd);
    QProcessEnvironment env = cellEnvironment(QProcessEnvironment::systemEnvironment());
    if (m_inputOpen && (name == "bash" || name == "sh")) {
        // bash's `read -p` shows its question only when its input is a
        // terminal, and here it is not: without it there would be nothing to
        // see that the cell is asking. BASH_ENV (which bash reads before the
        // cell, and before any script the cell runs) puts a `read` in front
        // of the real one that shows it. Whatever BASH_ENV the user had is
        // read after it.
        QFile prelude(job->tmp + "/jotter-read.sh");
        if (prelude.open(QIODevice::WriteOnly)) {
            prelude.write(kReadPrompt);
            prelude.close();
            if (env.contains("BASH_ENV"))
                env.insert("JOTTER_BASH_ENV", env.value("BASH_ENV"));
            env.insert("BASH_ENV", prelude.fileName());
        }
    }
    p->setProcessEnvironment(env);
    const QString code = job->code;
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, p, out, name, code](int exit, QProcess::ExitStatus status) {
        if (p != m_once)
            return;
        drainTerminal();
        m_once = nullptr;
        m_asking = false;
        p->deleteLater();
        Job *job = m_job;
        if (!job)
            return;
        const bool ok = status == QProcess::NormalExit && exit == 0 && !m_stopping;
        const QString printed = decodeOutput(m_onceOut + p->readAllStandardOutput());
        if (!printed.trimmed().isEmpty())
            job->add(printed, ok ? Item::Text : Item::Error);
#ifdef Q_OS_WIN
        // bash takes a backslash for an escape, so C:\Users\me is C:Usersme to it.
        static const QRegularExpression windowsPath(QStringLiteral(R"((^|[\s=])[A-Za-z]:\\[^\s'"]*)"), QRegularExpression::MultilineOption);
        if (!ok && !m_stopping && (name == "bash" || name == "sh") && windowsPath.match(code).hasMatch())
            job->add("\nbash takes \\ for an escape, so a Windows path loses its backslashes: write C:/Users/... "
                     "(or /c/Users/...), or put the path in single quotes.", Item::Error);
#else
        Q_UNUSED(name);
        Q_UNUSED(code);
#endif
        QFile pic(out);
        if (pic.open(QIODevice::ReadOnly)) {
            const QByteArray data = pic.readAll();
            const QString picName = "out-" + QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex().left(12)) + ".png";
            QDir().mkpath(job->figdir);
            QFile dest(job->figdir + "/" + picName);
            if (!dest.exists() && dest.open(QIODevice::WriteOnly))
                dest.write(data);
            job->items.append(Item{Item::Image, picName});
        }
        if (m_stopping)
            job->add(job->items.isEmpty() ? QString("Stopped.") : QString("\nStopped."), Item::Error);
        else if (!ok && job->items.isEmpty())
            job->add(status != QProcess::NormalExit ? QString("Stopped.") : QString("Exit code %1.").arg(exit), Item::Error);
        m_stopping = false;
        finish(ok);
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError err) {
        if (p != m_once || err != QProcess::FailedToStart)
            return;
        m_once = nullptr;
        p->deleteLater();
        if (m_job) {
            m_job->add("Could not start the shell.", Item::Error);
            finish(false);
        }
    });
#ifdef Q_OS_WIN
    p->setNativeArguments("/D /S /C \"" + command + "\"");     // (/S: the command line is taken as written)
    p->start("cmd.exe", QStringList());
#else
    p->start("sh", {"-c", command});
#endif
    p->adopt();
    if (m_tty >= 0 || m_inputOpen)
        m_watch.start();
    if (!m_inputOpen)
        p->closeWriteChannel();     // (what reads its input finds it empty, rather than waiting for nobody)
}

// ---- Claude ---------------------------------------------------------------------
// A claude cell is what it says, put to Claude Code (`claude -p`), which sends
// back a line of JSON for everything that happens: each piece of what it says
// as it comes, each tool it uses, and at the end how it went.

QString claudeProgram()
{
    const QString named = qEnvironmentVariable("JOTTER_CLAUDE");       // (the tests have one of their own)
    if (!named.isEmpty())
        return QFileInfo(named).isExecutable() ? named : QString();
    const QString found = QStandardPaths::findExecutable("claude");
    if (!found.isEmpty())
        return found;
    // (a program started from the desktop's menu is not told all that a terminal is)
    const QString home = QDir::homePath();
    return QStandardPaths::findExecutable("claude", {home + "/.npm-global/bin", home + "/.local/bin", home + "/.claude/local",
                                                     "/usr/local/bin", "/opt/homebrew/bin"});
}

QProcess *groupProcess(QObject *parent)
{
    return new GroupProcess(parent);
}

void adoptGroup(QProcess *process)
{
    if (auto *group = dynamic_cast<GroupProcess *>(process))
        group->adopt();
}

void stopGroup(QProcess *process)
{
    stopTree(process);
}

// Claude Code is a program for node, which has to be found too.
void claudeEnvironment(QProcessEnvironment &env, const QString &program)
{
#ifndef Q_OS_WIN
    const QString home = QDir::homePath();
    QStringList path = env.value("PATH").split(':', Qt::SkipEmptyParts);
    for (const QString &dir : {QFileInfo(program).absolutePath(), home + "/.npm-global/bin", home + "/.local/bin",
                               QStringLiteral("/usr/local/bin"), QStringLiteral("/opt/homebrew/bin")}) {
        if (!path.contains(dir))
            path.append(dir);
    }
    env.insert("PATH", path.join(':'));
#else
    Q_UNUSED(env);
    Q_UNUSED(program);
#endif
}

// Where `jotter` is this program, to be put on Claude's PATH: `jotter --seen`
// is how it asks what Jotter has seen before. The program's own folder, or
// where it goes by another name (an AppImage, a Mac bundle) one with a link
// to it. "": there is none (it was not started as Jotter).
static QString jotterDir()
{
    if (Kernel::askpassProgram.isEmpty())
        return QString();
    const QFileInfo program(Kernel::askpassProgram);
#ifdef Q_OS_WIN
    return program.completeBaseName().toLower() == "jotter" ? program.absolutePath() : QString();
#else
    if (program.fileName() == "jotter")
        return program.absolutePath();
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/bin";
    const QString link = dir + "/jotter";
    if (QFileInfo(link).symLinkTarget() != program.absoluteFilePath()) {
        QDir().mkpath(dir);
        QFile::remove(link);
        QFile::link(program.absoluteFilePath(), link);
    }
    return QFileInfo(link).symLinkTarget() == program.absoluteFilePath() ? dir : QString();
#endif
}

QString Kernel::claudeMade() const
{
    const QString made = m_cells && m_cells->isValid() ? QDir::fromNativeSeparators(m_cells->path()) + "/made" : QString();
    return !made.isEmpty() && QFileInfo(made).isDir() ? made : QString();
}

void Kernel::runClaude(Job *job)
{
    const QString program = claudeProgram();
    QStringList args = {"-p", "--output-format", "stream-json", "--verbose", "--include-partial-messages", "--permission-prompts", "none"};
    static const QSet<QString> modes = {"acceptEdits", "auto"};
    if (modes.contains(claudeMode))
        args << "--permission-mode" << claudeMode;
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9._:\\[\\]-]+$"));
    const QString resume = infoValue(job->info, "resume"), model = infoValue(job->info, "model"), doc = infoValue(job->info, "doc");
    if (plain.match(resume).hasMatch())
        args << "--resume" << resume;
    if (plain.match(model).hasMatch())
        args << "--model" << model;
    // Asking what Jotter has seen before changes nothing, so it needs no permission. Nor does a cell given to the
    // page: it goes in under this one, in sight, nothing runs it, and Undo takes it out with the answer. (What
    // else Claude may do: claudeMode.)
    // The text of a cell it has written does not go to `jotter --put` in the command itself: Claude Code looks
    // a command over before running it, and refuses one it cannot make out, which code inside it often is. It is
    // written as a file, in a folder that is for nothing else and is the one place Claude may write unasked.
    const QString jotter = jotterDir();
    const bool puts = !jotter.isEmpty() && !page.isEmpty();
    if (puts && !m_cells)
        m_cells.reset(new QTemporaryDir(QDir::tempPath() + "/jotter-cells-XXXXXX"));
    const QString cells = puts && m_cells->isValid() ? QDir::fromNativeSeparators(m_cells->path()) : QString();
    if (!jotter.isEmpty()) {
        args << "--allowedTools" << "Bash(jotter --seen)" << "Bash(jotter --seen *)" << "Bash(jotter --help)";
        if (puts)
            args << "Bash(jotter --put *)" << "Bash(jotter --edit *)";
        if (!cells.isEmpty())
            args << "Edit(/" + (cells.startsWith('/') ? cells : "/" + cells) + "/**)";
    }
    QString prompt = QStringLiteral("You are being run from a code cell in Jotter, a word processor with runnable code cells%1. "
                           "What the cell says is what you are asked; your working folder is the document's. "
                           "Your reply is shown under the cell as plain text, so write it plain: short paragraphs and "
                           "simple lists, no Markdown headings or tables. Name a place in a file as path:line.%2%3")
                .arg(doc.isEmpty() ? QString() : QStringLiteral(", in the document ") + doc,
                     doc.isEmpty() ? QString()
                                   : QStringLiteral(" Do not change that document's own file: it is open in Jotter, which does not "
                                                    "see changes made to it from outside and would write over them. The file was "
                                                    "saved as you were asked, so it says what the document says."),
                     jotter.isEmpty() ? QString()
                                      : QStringLiteral(" Jotter remembers the code of folders its user had it learn, and recognises "
                                                       "code it has seen there even with every name changed. Ask it with the "
                                                       "command `jotter --seen`: `jotter --seen FILE` says which functions of a "
                                                       "file are somewhere else in those folders too, `jotter --seen FILE:FROM-TO` "
                                                       "the same of those lines, `jotter --seen NAME` where a function or class of "
                                                       "that name is (its head, what is written about it, what it calls, which "
                                                       "functions use it), `jotter --seen SOME WORDS` the functions and classes "
                                                       "those words fit, where no word need be a whole name, `jotter --seen "
                                                       "FOLDER` what is in a folder and `jotter --seen --in FILE` in a file "
                                                       "(add `--in PATH` to words to look only there), and `jotter --seen` alone "
                                                       "which folders it has learned. Use it when asked whether code was seen or "
                                                       "written before, is a copy, or where something is, and before writing code "
                                                       "that may be there already.")
                                        + (puts ? QStringLiteral(" Code that is asked for goes into the document as a cell of its own, "
                                                                 "under this one, with the command `jotter --put`; do not also print "
                                                                 "it in your reply. `jotter --put NAME` puts in the function of that "
                                                                 "name from a learned folder, as it is, and the cell then follows its "
                                                                 "file: when the file changes, so does the cell. Do that when a "
                                                                 "function that is there already is what is wanted. `jotter --put "
                                                                 "FILE:LINE` is the same for the function at that place, where a name "
                                                                 "is several. For code you write, write the cell's text with the "
                                                                 "Write tool to a file in the folder %1, named for its language "
                                                                 "(cell.py), and then run `jotter --put` with that file's path: the "
                                                                 "text goes in exactly as written, and the file is taken away. Do not "
                                                                 "pass code in the command itself. Each call is one cell; they go in, "
                                                                 "in order, and nothing runs them. Say in a line what you put in. "
                                                                 "To change a cell that is in the document already, write its new "
                                                                 "text to a file in that folder in the same way and run `jotter "
                                                                 "--edit DOC:LINE FILE`, where LINE is any line of the cell in the "
                                                                 "document's file: the cell's whole text becomes the file's. A cell "
                                                                 "that was changed since the document was saved is left alone (so a "
                                                                 "cell is changed once in an answer), as is the running one. Text "
                                                                 "that is not in a cell you cannot change: say what you would.")
                                                      .arg(cells)
                                                 : QString()));
    if (!infoValue(job->info, "panel").isEmpty()) {
        // Asked from the window beside the document (ClaudePanel), not from a cell of it: nothing it says goes into
        // the document, so what is wanted there it has to put there.
        prompt.replace("from a code cell in Jotter", "from a window of your own beside a document open in Jotter");
        prompt.replace("What the cell says is what you are asked", "What is typed in that window is what you are asked");
        prompt.replace("shown under the cell as plain text", "shown in that window, not in the document, as plain text");
        prompt.replace("as a cell of its own, under this one,", "as a cell of its own, under the cell the cursor is in,");
        prompt += QStringLiteral(" You work on the document: what is asked for is to end up in it, as cells put in or changed, "
                                 "and your reply says in a line or two what you did there.");
        if (!cells.isEmpty() && QDir().mkpath(cells + "/made")) {
            prompt += QStringLiteral(" A file that is asked for and is not text for the document (a picture as a jpg or png, a "
                                     "table as a csv, a pdf) you make in the folder %1, under the name it should be saved as, "
                                     "and nowhere else. It is then shown in your window, a picture as itself, where the user "
                                     "saves it where they want it or removes it: say in a line what it is, not where it is.")
                              .arg(cells + "/made");
        }
    }
    args << "--append-system-prompt" << prompt;

    m_onceOut.clear();
    m_claudeBuf.clear();
    m_claudeSession.clear();
    m_claudeSpoke = false;
    m_claudeGap = false;
    m_claudeFailed = false;
    m_tty = -1;
    m_inputOpen = false;
    m_stopping = false;
    m_asking = false;
    auto *p = new GroupProcess(this);
    m_once = p;
    p->setWorkingDirectory(job->cwd);
    QProcessEnvironment env = cellEnvironment(QProcessEnvironment::systemEnvironment());
    claudeEnvironment(env, program);
    if (!jotter.isEmpty())
        env.insert("PATH", jotter + QDir::listSeparator() + env.value("PATH"));     // first: this Jotter, not another that is about
    if (!cells.isEmpty())
        env.insert("JOTTER_CELLS", cells);      // (`jotter --put` takes a file it has put in out of there)
    if (!cells.isEmpty() && QFileInfo(cells + "/made").isDir())
        env.insert("JOTTER_MADE", cells + "/made");
    p->setProcessEnvironment(env);
    connect(p, &QProcess::readyReadStandardOutput, this, [this, p] {
        if (p != m_once)
            return;
        m_claudeBuf += p->readAllStandardOutput();
        int end;
        while (m_job && (end = m_claudeBuf.indexOf('\n')) >= 0) {
            const QByteArray line = m_claudeBuf.left(end);
            m_claudeBuf.remove(0, end + 1);
            claudeSaid(line);
        }
        emit printed();
    });
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, p](int exit, QProcess::ExitStatus status) {
        if (p != m_once)
            return;
        m_once = nullptr;
        p->deleteLater();
        Job *job = m_job;
        if (!job)
            return;
        m_claudeBuf += p->readAllStandardOutput();
        for (const QByteArray &line : m_claudeBuf.split('\n'))
            claudeSaid(line);
        m_claudeBuf.clear();
        const bool ok = status == QProcess::NormalExit && exit == 0 && !m_stopping && !m_claudeFailed;
        const QString complaint = decodeOutput(p->readAllStandardError()).trimmed();
        auto say = [job](const QString &what) {
            const bool more = !job->items.isEmpty() && job->items.last().type == Item::Error && !job->items.last().text.endsWith('\n');
            job->add((more ? QStringLiteral("\n") : QString()) + what, Item::Error);
        };
        if (!ok && !complaint.isEmpty() && !m_stopping)
            say(complaint);
        if (m_stopping)
            say("Stopped.");
        else if (!ok && job->items.isEmpty())
            say(status != QProcess::NormalExit ? QString("Stopped.") : QString("Claude Code ended with exit code %1.").arg(exit));
        m_stopping = false;
        finish(ok);
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError err) {
        if (p != m_once || err != QProcess::FailedToStart)
            return;
        m_once = nullptr;
        p->deleteLater();
        if (m_job) {
            m_job->add("Could not start Claude Code.", Item::Error);
            finish(false);
        }
    });
    p->start(program, args);
    p->adopt();
    p->write(job->code.toUtf8() + "\n");
    p->closeWriteChannel();
}

// One line of what Claude Code sends. What it says (Item::Text), what it does
// on the way there (Item::Step, a line for each thing) and what went wrong
// (Item::Error) are kept apart: the page puts each where it belongs.
void Kernel::claudeSaid(const QByteArray &line)
{
    Job *job = m_job;
    if (!job || line.trimmed().isEmpty())
        return;
    // (what it says after doing something, or after saying something else, is a paragraph of its own)
    auto say = [this, job](const QString &text) {
        job->add((m_claudeGap ? QStringLiteral("\n\n") : QString()) + text);
        m_claudeGap = false;
        m_claudeSpoke = true;
    };
    QJsonParseError err;
    const QJsonObject o = QJsonDocument::fromJson(line, &err).object();
    if (err.error != QJsonParseError::NoError || o.isEmpty()) {
        say(decodeOutput(line));            // not what was expected: shown as it is
        m_claudeGap = true;
        return;
    }
    const QString session = o.value("session_id").toString();
    if (!session.isEmpty())
        m_claudeSession = session;
    if (!o.value("parent_tool_use_id").isNull() && !o.value("parent_tool_use_id").isUndefined())
        return;         // what a helper it started is doing: its own affair
    const QString type = o.value("type").toString();
    if (type == "stream_event") {
        const QJsonObject event = o.value("event").toObject(), delta = event.value("delta").toObject();
        if (event.value("type").toString() == "content_block_start" && event.value("content_block").toObject().value("type").toString() == "text")
            m_claudeGap = m_claudeSpoke;
        const QString text = delta.value("type").toString() == "text_delta" ? delta.value("text").toString() : QString();
        if (!text.isEmpty())
            say(text);
    }
    else if (type == "assistant") {
        for (const QJsonValue &v : o.value("message").toObject().value("content").toArray()) {
            const QJsonObject block = v.toObject();
            if (block.value("type").toString() != "tool_use")
                continue;
            // What it does, in a line: the tool, and what it is used on.
            const QJsonObject input = block.value("input").toObject();
            QString on;
            for (const char *key : {"file_path", "path", "notebook_path", "command", "pattern", "url", "query", "description", "skill"}) {
                on = input.value(QLatin1String(key)).toString();
                if (!on.isEmpty())
                    break;
            }
            if (on.startsWith(job->cwd + "/"))
                on = on.mid(job->cwd.size() + 1);
            on = on.section('\n', 0, 0);
            if (on.size() > 110)
                on = on.left(107) + "...";
            job->add(QString::fromUtf8("\xE2\x80\xBA ") + block.value("name").toString() + (on.isEmpty() ? QString() : " " + on) + "\n", Item::Step);
            m_claudeGap = m_claudeSpoke;
        }
    }
    else if (type == "result") {
        if (o.value("is_error").toBool()) {
            m_claudeFailed = true;
            const QString why = o.value("result").toString();
            job->add((why.isEmpty() ? QStringLiteral("Claude Code could not finish (%1).").arg(o.value("subtype").toString()) : why) + "\n", Item::Error);
        }
        // What it wanted to do and was not let: said, with where that is decided.
        QStringList refused;
        for (const QJsonValue &v : o.value("permission_denials").toArray()) {
            const QJsonObject denied = v.toObject(), input = denied.value("tool_input").toObject();
            QString on = input.value("file_path").toString();
            if (on.isEmpty())
                on = input.value("command").toString().section('\n', 0, 0).left(80);
            if (on.startsWith(job->cwd + "/"))
                on = on.mid(job->cwd.size() + 1);
            const QString what = denied.value("tool_name").toString() + (on.isEmpty() ? QString() : " " + on);
            if (!refused.contains(what))
                refused << what;
        }
        if (!refused.isEmpty())
            job->add("Not allowed: " + refused.join(", ") + ".\n(Cell > Claude Cells says what Claude may do from a cell.)\n", Item::Error);
    }
}

// Is the running cell asking something? Looked at every 150 ms while it runs.
//
// A tool that is about to read a password from its terminal turns the echo
// off and leaves line editing on (an editor or a pager turns both off): seen
// twice running, so that the line it asks with has had time to arrive. Where
// there is no terminal to watch (Windows), or the question is yes or no, the
// last line printed is what tells: one that asks, left unanswered for half a
// second with nothing more printed.
void Kernel::watchTerminal()
{
    if (!m_once || (m_tty < 0 && !m_inputOpen)) {
        m_watch.stop();
        return;
    }
    drainTerminal();
    if (m_asking)
        return;
    static const QRegularExpression escapes(QStringLiteral("\x1b\\[[0-9;?]*[A-Za-z]"));
    const QString seen = decodeOutput(m_said).remove(escapes).remove('\r');
#ifndef Q_OS_WIN
    if (m_tty >= 0) {
        struct termios t;
        if (::tcgetattr(m_tty, &t) != 0 || (t.c_lflag & ECHO) || !(t.c_lflag & ICANON)) {
            m_hidden = 0;
        } else if (++m_hidden == 2) {
            if (m_passwordPrompt)
                ask(seen.trimmed().section('\n', -1).trimmed(), true);
            else if (m_waitedAt != m_printed) {
                m_waitedAt = m_printed;
                emit waiting();
            }
            return;
        }
    }
#endif
    if (m_printed != m_looked) {
        m_looked = m_printed;
        m_quiet = 0;
        return;
    }
    if (++m_quiet != 3 || m_printed == m_askedAt)
        return;
    const QString line = seen.section('\n', -1).trimmed();     // the line it stopped on, not ended
    if (line.isEmpty())
        return;
    if (m_passwordPrompt && asksSecret(line))
        ask(line, true);
    else if (m_passwordPrompt && asksQuestion(line))
        ask(line, false);
    else if (m_waitedAt != m_printed) {
        m_waitedAt = m_printed;
        emit waiting();
    }
}

void Kernel::ask(const QString &prompt, bool secret)
{
    m_asking = true;
    m_askSecret = secret;
    emit passwordWanted(prompt, secret);
}

void Kernel::answerPassword(const QString &password)
{
    if (!m_once || !m_asking)       // it stopped asking
        return;
    m_asking = false;
    m_askedAt = m_printed;
    const QByteArray line = password.toLocal8Bit() + '\n';
#ifndef Q_OS_WIN
    if (m_tty >= 0) {
        if (::write(m_tty, line.constData(), size_t(line.size())) < 0)
            m_hidden = 0;
        return;
    }
#endif
    if (m_inputOpen) {
        if (!m_askSecret) {         // the answer shows, as it would have in a terminal
            m_onceOut += password.toUtf8() + '\n';
            emit printed();
        }
        m_once->write(line);
    }
}

}  // namespace jot
