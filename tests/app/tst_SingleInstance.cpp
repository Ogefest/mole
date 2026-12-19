#include "SingleInstance.h"
#include "support/MoleTestMain.h"

#include <QLocalServer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <thread>

#ifdef Q_OS_UNIX
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace mole;

/// One Mole per user session, asked of the class that decides it, with a server
/// name of the test's own so a Mole the developer has open is never involved.
///
/// The second launch of each case runs on a thread of its own, because it blocks
/// -- on the lock, on the answer -- and the first one answers from this thread's
/// event loop. Nothing here sleeps: every wait is for the other side to have
/// done something. See MOLE-508.
class TestSingleInstance : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void theFirstBecomesPrimary();
    void aSecondHandsItsMessageOverAndIsToldToExit();
    void twoStartedBackToBackMakeExactlyOnePrimary();
    void aSocketLeftByACrashIsCleanedUp();
    void aPrimaryThatNeverAnswersIsGivenUpOn();
    void aMessageSurvivesTheWireAndGarbageDoesNot();

private:
    QString name() const { return m_dir->filePath(QStringLiteral("mole.socket")); }

    /// Runs `second.claim()` on a thread and spins this one's loop until it is
    /// done, so a primary on this thread can answer.
    SingleInstance::Outcome claimElsewhere(
        SingleInstance& second, const SingleInstance::Message& message, int answerWaitMs = 5000)
    {
        std::atomic<bool> done { false };
        SingleInstance::Outcome outcome = SingleInstance::Outcome::NoAnswer;
        std::thread worker([&] {
            outcome = second.claim(message, answerWaitMs, 30000);
            done = true;
        });
        const bool finished = QTest::qWaitFor([&done] { return done.load(); }, 60000);
        worker.join();
        if (!finished)
            qWarning("the second claim never returned");
        return outcome;
    }

    std::unique_ptr<QTemporaryDir> m_dir;
};

void TestSingleInstance::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
}

void TestSingleInstance::theFirstBecomesPrimary()
{
    SingleInstance first(name());
    QCOMPARE(first.claim({}), SingleInstance::Outcome::Primary);
    QVERIFY2(first.listen(), qPrintable(first.lastError()));
}

void TestSingleInstance::aSecondHandsItsMessageOverAndIsToldToExit()
{
    SingleInstance first(name());
    QCOMPARE(first.claim({}), SingleInstance::Outcome::Primary);
    QVERIFY(first.listen());
    QSignalSpy received(&first, &SingleInstance::messageReceived);

    SingleInstance second(name());
    SingleInstance::Message hello;
    hello.arguments = { QStringLiteral("/home/somebody/Ünïcode folder"), QStringLiteral("--flag") };
    hello.activationToken = QByteArrayLiteral("kwin-token-123");
    hello.startupId = QByteArrayLiteral("startup_456");
    const auto handed = claimElsewhere(second, hello);
    QVERIFY2(handed == SingleInstance::Outcome::HandedOver, qPrintable(second.lastError()));

    QVERIFY(QTest::qWaitFor([&received] { return received.size() == 1; }));
    const auto got = received.first().first().value<SingleInstance::Message>();
    QCOMPARE(got.arguments, hello.arguments);
    QCOMPARE(got.activationToken, hello.activationToken);
    QCOMPARE(got.startupId, hello.startupId);
}

void TestSingleInstance::twoStartedBackToBackMakeExactlyOnePrimary()
{
    // The first has claimed and is still starting -- no window, not listening.
    // The second arrives in that gap and must wait for it rather than decide it
    // is first too, which is what a double-click on the launcher does.
    SingleInstance first(name());
    QCOMPARE(first.claim({}), SingleInstance::Outcome::Primary);

    SingleInstance second(name());
    std::atomic<bool> done { false };
    SingleInstance::Outcome outcome = SingleInstance::Outcome::Primary;
    std::thread worker([&] {
        outcome = second.claim({}, 5000, 30000);
        done = true;
    });
    // Waiting on the lock, so it cannot have finished.
    QVERIFY(!done.load());
    QVERIFY(first.listen());
    const bool finished = QTest::qWaitFor([&done] { return done.load(); }, 60000);
    worker.join();
    QVERIFY(finished);
    QCOMPARE(outcome, SingleInstance::Outcome::HandedOver);
}

void TestSingleInstance::aSocketLeftByACrashIsCleanedUp()
{
#ifdef Q_OS_UNIX
    // What a Mole killed with SIGKILL leaves: a socket file nobody listens on.
    const QByteArray path = QFile::encodeName(name());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    QVERIFY(fd >= 0);
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    qstrncpy(address.sun_path, path.constData(), sizeof(address.sun_path));
    QCOMPARE(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
    ::close(fd);
    QVERIFY(QFile::exists(name()));

    SingleInstance next(name());
    QCOMPARE(next.claim({}, 2000), SingleInstance::Outcome::Primary);
    QVERIFY2(next.listen(), qPrintable(next.lastError()));

    // And it really is the one answering now.
    SingleInstance after(name());
    QCOMPARE(claimElsewhere(after, {}), SingleInstance::Outcome::HandedOver);
#else
    QSKIP("a named pipe leaves nothing behind when its owner dies");
#endif
}

void TestSingleInstance::aPrimaryThatNeverAnswersIsGivenUpOn()
{
    // Something holds the name and accepts, and never says anything back: a
    // Mole that has hung. The second launch must say so and stop, not start a
    // second Mole beside it.
    QLocalServer hung;
    QVERIFY(hung.listen(name()));

    SingleInstance second(name());
    QCOMPARE(claimElsewhere(second, {}, 300), SingleInstance::Outcome::NoAnswer);
    QVERIFY(!second.lastError().isEmpty());
}

void TestSingleInstance::aMessageSurvivesTheWireAndGarbageDoesNot()
{
    SingleInstance::Message message;
    message.arguments = { QStringLiteral("a") };
    message.activationToken = "t";
    SingleInstance::Message back;
    QVERIFY(SingleInstance::decode(SingleInstance::encode(message), &back));
    QCOMPARE(back.arguments, message.arguments);
    QCOMPARE(back.activationToken, message.activationToken);
    QVERIFY(!SingleInstance::decode(QByteArrayLiteral("GET / HTTP/1.1\r\n"), nullptr));
}

MOLE_TEST_MAIN(TestSingleInstance)
#include "tst_SingleInstance.moc"
