// Text kept under a password.
//
// The environment variables hold passwords and keys, and the settings file
// they are in can be read, copied and backed up like any other. Sealed, that
// file says nothing to whoever has it and not the password.
//
// Made of what Qt has: the key is PBKDF2-HMAC-SHA256 of the password and a
// fresh salt, the text is XORed with HMAC-SHA256 run as a counter, and an
// HMAC over all of it shows a wrong password or a changed file.
#pragma once

#include <QByteArray>
#include <QString>

namespace jot {

QByteArray seal(const QString &text, const QString &password);     // printable (base64)
// False for a wrong password, or for something that is not (or no longer) what seal() made.
bool unseal(const QByteArray &sealed, const QString &password, QString *text);

}  // namespace jot
