#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

class QLocalServer;
class QLockFile;

namespace mole {

/// One Mole per user session: a second launch hands over to the first and exits.
///
/// A `QLocalServer` in the running instance and a `QLocalSocket` in the new one,
/// which is a Unix socket on Linux and macOS and a named pipe on Windows, and
/// takes no library Mole did not already link. The name is injectable, so a test
/// runs two of these in one process without touching a real Mole. See ADR-0117.
///
/// The order matters and is main()'s: claim() before anything that opens a store,
/// so a launch that hands over never touches the databases, and listen() only once
/// there is a window to bring forward. Between the two the claim holds a lock
/// file, so a launch arriving in that gap waits for the first to be listening
/// rather than deciding it is first too.
class SingleInstance final : public QObject
{
    Q_OBJECT

public:
    /// What a second launch tells the first. Versioned, so opening a path in the
    /// running window can be added later without changing what is on the wire.
    struct Message
    {
        quint32 version = 1;
        /// The new process's arguments, carried and not yet acted on.
        QStringList arguments;
        /// What a Wayland compositor needs to let the window take focus: the
        /// launcher gives it to the *new* process, which is the one that cannot
        /// use it.
        QByteArray activationToken;
        /// The X11 equivalent, for the same reason.
        QByteArray startupId;
    };

    enum class Outcome {
        /// Nobody else is running: this is Mole. Call listen() once there is a
        /// window.
        Primary,
        /// Another Mole took the message: this one should exit with 0.
        HandedOver,
        /// Another Mole is there and did not answer in time. Exit non-zero rather
        /// than start a second one.
        NoAnswer,
    };

    /// `serverName` is a full socket path, or a bare name Qt places itself.
    explicit SingleInstance(QString serverName, QObject* parent = nullptr);
    ~SingleInstance() override;

    /// The name for this user: in `XDG_RUNTIME_DIR` when it is set, since a name
    /// in `/tmp` is shared with every other account on the machine, and otherwise
    /// a name carrying the user, so two users each get their own Mole.
    static QString defaultServerName();

    /// Hands `message` to a running Mole, or becomes the one that is running.
    /// Waits at most `lockWaitMs` for another launch that is still starting up,
    /// and `answerWaitMs` for a running one to acknowledge.
    Outcome claim(const Message& message, int answerWaitMs = 2000, int lockWaitMs = 30000);

    /// Starts answering later launches. Only after claim() said Primary. A socket
    /// left behind by a Mole that crashed is removed first: claim() has already
    /// found that nobody answers on it, and the lock says nobody else is asking.
    bool listen();

    QString lastError() const { return m_error; }

    static QByteArray encode(const Message& message);
    /// False when `bytes` is not a message this build understands.
    static bool decode(const QByteArray& bytes, Message* out);

signals:
    void messageReceived(const mole::SingleInstance::Message& message);

private:
    QString lockPath() const;

    QString m_serverName;
    std::unique_ptr<QLockFile> m_lock;
    QLocalServer* m_server = nullptr;
    QString m_error;
};

} // namespace mole

Q_DECLARE_METATYPE(mole::SingleInstance::Message)
