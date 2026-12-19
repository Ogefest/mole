#include "SingleInstance.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>

namespace mole {
namespace {

    /// What every frame starts with, so a stray connection to the socket is told
    /// apart from a Mole.
    constexpr quint32 kMagic = 0x4d4f4c45; // "MOLE"
    /// The one byte that says a message arrived.
    constexpr char kAcknowledged = 'k';

    /// A frame is its length and then the message, so a reader knows when it
    /// has the whole of one.
    QByteArray framed(const QByteArray& payload)
    {
        QByteArray out;
        QDataStream stream(&out, QIODevice::WriteOnly);
        stream << static_cast<quint32>(payload.size());
        out.append(payload);
        return out;
    }

} // namespace

SingleInstance::SingleInstance(QString serverName, QObject* parent)
    : QObject(parent)
    , m_serverName(std::move(serverName))
{
}

SingleInstance::~SingleInstance() = default;

QString SingleInstance::defaultServerName()
{
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!runtime.isEmpty() && QFileInfo(runtime).isDir())
        return QDir(runtime).filePath(QStringLiteral("mole.socket"));
    // Hashed rather than spelled out: a user name can hold anything, and a pipe
    // or socket name cannot.
    QString user = qEnvironmentVariable("USER");
    if (user.isEmpty())
        user = qEnvironmentVariable("USERNAME");
    const QByteArray hash
        = QCryptographicHash::hash(user.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QStringLiteral("mole-") + QString::fromLatin1(hash);
}

QString SingleInstance::lockPath() const
{
    // Beside the socket when the name is a path, in the temporary folder when Qt
    // is placing the socket itself. Either way it carries the same name.
    if (QFileInfo(m_serverName).isAbsolute())
        return m_serverName + QStringLiteral(".lock");
    return QDir(QDir::tempPath()).filePath(m_serverName + QStringLiteral(".lock"));
}

QByteArray SingleInstance::encode(const Message& message)
{
    QByteArray out;
    QDataStream stream(&out, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << kMagic << message.version << message.arguments << message.activationToken << message.startupId;
    return out;
}

bool SingleInstance::decode(const QByteArray& bytes, Message* out)
{
    QDataStream stream(bytes);
    stream.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    Message message;
    stream >> magic >> message.version;
    if (magic != kMagic || message.version < 1 || stream.status() != QDataStream::Ok)
        return false;
    // Version 1's fields. A later version appends, so these still read.
    stream >> message.arguments >> message.activationToken >> message.startupId;
    if (stream.status() != QDataStream::Ok)
        return false;
    if (out)
        *out = message;
    return true;
}

SingleInstance::Outcome SingleInstance::claim(const Message& message, int answerWaitMs, int lockWaitMs)
{
    // The lock serialises "is anybody there, and if not it is me": two launches a
    // few milliseconds apart -- a double-click does it -- must not both find
    // nobody and both become Mole. A lock left by a process that died is stale by
    // its PID, which QLockFile checks for itself.
    m_lock = std::make_unique<QLockFile>(lockPath());
    m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock(lockWaitMs)) {
        m_error = QStringLiteral("Another Mole is starting and did not finish within %1 s")
                      .arg(lockWaitMs / 1000);
        m_lock.reset();
        return Outcome::NoAnswer;
    }

    QLocalSocket socket;
    socket.connectToServer(m_serverName);
    if (!socket.waitForConnected(answerWaitMs)) {
        // Nobody is listening: no Mole, or a socket left by one that crashed.
        // Either way this one is Mole, and keeps the lock until it listens.
        return Outcome::Primary;
    }

    socket.write(framed(encode(message)));
    // Not a condition: it answers false when flush() has already written the
    // lot, which on a local socket is nearly always -- and treating that as no
    // answer made every hand-over look like a hung Mole.
    socket.flush();
    socket.waitForBytesWritten(answerWaitMs);
    const bool answered = (socket.bytesAvailable() > 0 || socket.waitForReadyRead(answerWaitMs))
        && socket.read(1) == QByteArray(1, kAcknowledged);
    socket.disconnectFromServer();
    m_lock->unlock();
    m_lock.reset();
    if (!answered) {
        m_error = QStringLiteral("A Mole is running and did not answer within %1 ms").arg(answerWaitMs);
        return Outcome::NoAnswer;
    }
    return Outcome::HandedOver;
}

bool SingleInstance::listen()
{
    if (m_server)
        return true;
    m_server = new QLocalServer(this);
    // Only this user, wherever the platform lets that be said.
    m_server->setSocketOptions(QLocalServer::UserAccessOption);

    // A socket left behind by a Mole that died: on Unix listen() fails on it with
    // AddressInUseError. claim() connected and nobody answered, and the lock says
    // nobody else is in the middle of asking, so it is safe to take away.
    QLocalServer::removeServer(m_serverName);
    const bool listening = m_server->listen(m_serverName);
    if (!listening)
        m_error = m_server->errorString();

    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* socket = m_server->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            // Once now as well as on readyRead: the message can already be
            // buffered by the time the connection is taken, and then readyRead
            // has already fired for nobody.
            const auto readWhatArrived = [this, socket] {
                const QByteArray buffered = socket->peek(socket->bytesAvailable());
                if (buffered.size() < 4)
                    return;
                QDataStream header(buffered);
                quint32 length = 0;
                header >> length;
                if (buffered.size() < static_cast<qsizetype>(4 + length))
                    return; // the rest is still on its way
                socket->read(4);
                Message message;
                if (!decode(socket->read(length), &message)) {
                    socket->disconnectFromServer();
                    return;
                }
                socket->write(QByteArray(1, kAcknowledged));
                socket->flush();
                emit messageReceived(message);
            };
            connect(socket, &QLocalSocket::readyRead, this, readWhatArrived);
            readWhatArrived();
        }
    });

    if (m_lock) {
        m_lock->unlock();
        m_lock.reset();
    }
    return listening;
}

} // namespace mole
