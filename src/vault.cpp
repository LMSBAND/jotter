#include "vault.h"

#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QtEndian>

namespace jot {

namespace {

const char kMagic[] = "JV1";
const int kSalt = 16, kTag = 32;
const quint32 kRounds = 200000;     // of PBKDF2: a fraction of a second here, that long for every guess

QByteArray hmac(const QByteArray &key, const QByteArray &message)
{
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha256);
}

QByteArray number(quint64 n, int bytes)
{
    QByteArray b(8, '\0');
    qToBigEndian(n, b.data());
    return b.right(bytes);
}

// PBKDF2 (RFC 8018), its first block: as long as the hash, which is what is needed.
QByteArray derive(const QString &password, const QByteArray &salt, quint32 rounds)
{
    const QByteArray key = password.toUtf8();
    QByteArray u = hmac(key, salt + number(1, 4)), out = u;
    for (quint32 i = 1; i < rounds; ++i) {
        u = hmac(key, u);
        for (int j = 0; j < out.size(); ++j)
            out[j] = char(out[j] ^ u[j]);
    }
    return out;
}

// XOR with the key's stream: the same call seals and unseals.
QByteArray crypt(const QByteArray &key, const QByteArray &data)
{
    QByteArray out = data, block;
    for (int i = 0; i < out.size(); ++i) {
        if (i % 32 == 0)
            block = hmac(key, number(quint64(i / 32), 8));
        out[i] = char(out[i] ^ block[i % 32]);
    }
    return out;
}

}  // namespace

QByteArray seal(const QString &text, const QString &password)
{
    QByteArray salt(kSalt, '\0');
    for (char &c : salt)
        c = char(QRandomGenerator::system()->bounded(256));
    const QByteArray master = derive(password, salt, kRounds);       // (a new salt each time: no stream is used twice)
    const QByteArray body = QByteArray(kMagic) + number(kRounds, 4) + salt + crypt(hmac(master, "text"), text.toUtf8());
    return (body + hmac(hmac(master, "seal"), body)).toBase64();
}

bool unseal(const QByteArray &sealed, const QString &password, QString *text)
{
    const QByteArray all = QByteArray::fromBase64(sealed);
    const int head = int(sizeof kMagic) - 1 + 4 + kSalt;
    if (all.size() < head + kTag || !all.startsWith(kMagic))
        return false;
    const quint32 rounds = qFromBigEndian<quint32>(all.constData() + sizeof kMagic - 1);
    if (rounds == 0 || rounds > 50 * kRounds)
        return false;
    const QByteArray body = all.left(all.size() - kTag), tag = all.right(kTag);
    const QByteArray master = derive(password, body.mid(head - kSalt, kSalt), rounds);
    const QByteArray want = hmac(hmac(master, "seal"), body);
    int differ = 0;         // (every byte looked at, whatever the first ones were)
    for (int i = 0; i < kTag; ++i)
        differ |= want[i] ^ tag[i];
    if (differ)
        return false;
    *text = QString::fromUtf8(crypt(hmac(master, "text"), body.mid(head)));
    return true;
}

}  // namespace jot
