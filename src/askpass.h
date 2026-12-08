// Jotter as an askpass program. A cell's ssh, git or sudo -A that wants a
// password starts the program SSH_ASKPASS (GIT_ASKPASS, SUDO_ASKPASS) names
// with the question, and reads the answer from what it prints. Jotter names
// itself there (see Kernel::cellEnvironment), with JOTTER_ASKPASS set; started
// that way it shows a small window that asks, prints the answer and ends.
#pragma once

namespace jot {

bool isAskpassCall(int argc, char **argv);      // started as above, rather than to open a document
int askpassMain(int argc, char **argv);         // 0 and the answer printed, or 1 if it was cancelled

}  // namespace jot
