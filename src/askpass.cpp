#include "askpass.h"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <cstdio>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace jot {

bool isAskpassCall(int argc, char **argv)
{
    // The tools pass the question as the one argument. A question has spaces
    // in it, and is not a file: "jotter notes.md" in a cell still opens notes.md.
    if (!qEnvironmentVariableIsSet("JOTTER_ASKPASS") || argc > 2)
        return false;
    if (argc == 1)
        return true;
    const QString arg = QString::fromLocal8Bit(argv[1]);
    return !arg.startsWith('-') && (arg.contains(' ') || arg.endsWith(':')) && !QFileInfo::exists(arg);
}

namespace {

// Written straight to the handle the tool reads from: a Windows program
// without a console has no stdout of its own to print to.
void answer(const QByteArray &text)
{
#ifdef Q_OS_WIN
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    if (out && out != INVALID_HANDLE_VALUE && WriteFile(out, text.constData(), DWORD(text.size()), &written, nullptr))
        return;
#endif
    std::fwrite(text.constData(), 1, size_t(text.size()), stdout);
    std::fflush(stdout);
}

}  // namespace

int askpassMain(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setWindowIcon(QIcon(":/jotter.svg"));
    QString prompt = argc > 1 ? QString::fromLocal8Bit(argv[1]).trimmed() : QString();
    if (prompt.isEmpty())
        prompt = QObject::tr("Password:");

    // ssh's first visit to a machine asks to trust it: yes, no, or its fingerprint.
    static const QRegularExpression yesNo(QStringLiteral(R"(\(yes/no[^)]*\)\??\s*$)"), QRegularExpression::CaseInsensitiveOption);
    const bool question = yesNo.match(prompt).hasMatch();

    QDialog dialog;
    dialog.setWindowTitle(QObject::tr("Jotter: a cell asks"));
    dialog.setWindowFlags(dialog.windowFlags() | Qt::WindowStaysOnTopHint);
    auto *layout = new QVBoxLayout(&dialog);
    auto *label = new QLabel(prompt, &dialog);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(label);
    auto *edit = new QLineEdit(&dialog);
    auto *buttons = new QDialogButtonBox(&dialog);
    QString reply;
    if (question) {
        QPushButton *yes = buttons->addButton(QObject::tr("Yes"), QDialogButtonBox::AcceptRole);
        buttons->addButton(QObject::tr("No"), QDialogButtonBox::RejectRole);
        yes->setDefault(true);
        QObject::connect(yes, &QPushButton::clicked, &dialog, [&] { reply = "yes"; });
        edit->hide();
    } else {
        edit->setEchoMode(QLineEdit::Password);
        edit->setMinimumWidth(320);
        layout->addWidget(edit);
        buttons->setStandardButtons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    }
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    dialog.show();
    dialog.raise();
    dialog.activateWindow();
#ifdef Q_OS_WIN
    SetForegroundWindow(reinterpret_cast<HWND>(dialog.winId()));    // (Jotter allowed this when the cell started)
#endif
    edit->setFocus();
    if (dialog.exec() != QDialog::Accepted)
        return 1;           // the tool takes that for no password, and gives up
    if (!question)
        reply = edit->text();
    answer(reply.toUtf8() + '\n');
    return 0;
}

}  // namespace jot
