#include "support/MoleTestMain.h"
#include "support/ScriptedHttpServer.h"
#include "support/TestSupport.h"
#include "ui/ModelDownloadTask.h"

#include "core/tasks/TaskManager.h"
#include "core/vision/ModelStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>

using namespace mole;
using namespace mole::test;

namespace {

/// The bytes of a "model": random, so a hash that happened to match by accident
/// is out of the question, and large enough to arrive in several reads.
QByteArray modelBytes(int size, quint32 seed)
{
    QByteArray bytes(size, Qt::Uninitialized);
    QRandomGenerator random(seed);
    random.fillRange(reinterpret_cast<quint32*>(bytes.data()), size / 4);
    return bytes;
}

QString sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

/// A server that serves `body` at every path it is asked for, honouring a Range
/// the way a CDN does, unless told to answer otherwise.
ScriptedHttpServer::Reply serve(const QByteArray& body, const ScriptedHttpServer::Request& request, bool honourRange = true)
{
    ScriptedHttpServer::Reply reply;
    const QByteArray range = request.header("Range");
    if (honourRange && range.startsWith("bytes=")) {
        const qint64 from = range.mid(6, range.indexOf('-') - 6).toLongLong();
        reply.status = 206;
        reply.reason = "Partial Content";
        reply.headers = { "Content-Range: bytes " + QByteArray::number(from) + "-"
            + QByteArray::number(body.size() - 1) + "/" + QByteArray::number(body.size()) };
        reply.body = body.mid(from);
        return reply;
    }
    reply.body = body;
    return reply;
}

} // namespace

/// Downloading a model: sources in order, the hash proven, a partial download
/// continued, an install that is all or nothing, and a full disk refused before
/// anything is asked. Against a scripted local server -- nothing here reaches the
/// internet -- and every wait is on a condition. See MOLE-476.
class TestModelDownload : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aFailingFirstSourceFallsThroughToTheSecond();
    void aBodyWithTheWrongHashIsDeletedAndTheNextSourceTried();
    void everySourceFailingIsAnErrorNamingTheFile();
    void aCancelledDownloadIsContinuedWithARangeNextTime();
    void aSourceAnswering200ToARangeStartsTheFileAgain();
    void aCrashBeforeTheRenameLeavesNothingInstalled();
    void tooLittleSpaceIsRefusedBeforeAnyRequest();
    void aSourceThatIsNotHttpsIsNotTried();
    void aModelInUseCannotBeRemoved();
    void theNewestInstallOfARoleIsTheOneAScanUses();

private:
    /// An entry of two files, each with the given sources in order.
    ModelEntry entryWith(const QStringList& sources, const QString& revision = QStringLiteral("ppocr-test-1")) const;
    /// Runs `task` to its end and answers the state it ended in.
    Task::State runToTheEnd(ModelDownloadTask* task);
    ModelDownloadTask* download(const ModelEntry& entry);

    std::unique_ptr<QTemporaryDir> m_models;
    std::unique_ptr<TaskManager> m_tasks;
    QByteArray m_det;
    QByteArray m_rec;
};

void TestModelDownload::init()
{
    m_models = std::make_unique<QTemporaryDir>();
    QVERIFY(m_models->isValid());
    m_tasks = std::make_unique<TaskManager>();
    m_det = modelBytes(300 * 1024, 1);
    m_rec = modelBytes(200 * 1024, 2);
}

void TestModelDownload::cleanup()
{
    m_tasks.reset();
    m_models.reset();
}

ModelEntry TestModelDownload::entryWith(const QStringList& sources, const QString& revision) const
{
    ModelEntry entry;
    entry.role = modelManifest::imageTextRole();
    entry.family = QStringLiteral("ppocr");
    entry.revision = revision;
    entry.title = QStringLiteral("A test OCR model");
    entry.licence = QStringLiteral("Apache-2.0");
    for (const auto& [name, bytes] : { std::pair { QStringLiteral("det.onnx"), m_det }, std::pair { QStringLiteral("rec.onnx"), m_rec } }) {
        ModelFile file;
        file.name = name;
        file.size = bytes.size();
        file.sha256 = sha256(bytes);
        for (const QString& source : sources)
            file.sources.append(QUrl(source + QLatin1Char('/') + name));
        entry.files.append(file);
    }
    return entry;
}

ModelDownloadTask* TestModelDownload::download(const ModelEntry& entry)
{
    auto* task = new ModelDownloadTask(entry, m_models->path());
    ModelDownloadTask::Seams seams;
    seams.allowLoopbackHttp = true;
    task->setSeams(seams);
    return task;
}

Task::State TestModelDownload::runToTheEnd(ModelDownloadTask* task)
{
    QSignalSpy finished(task, &Task::finished);
    m_tasks->submit(task);
    if (!finished.wait(60000))
        return Task::State::Running;
    return task->state();
}

void TestModelDownload::aFailingFirstSourceFallsThroughToTheSecond()
{
    ScriptedHttpServer broken([](const ScriptedHttpServer::Request&) {
        ScriptedHttpServer::Reply reply;
        reply.status = 500;
        reply.reason = "Internal Server Error";
        return reply;
    });
    const QByteArray det = m_det, rec = m_rec;
    ScriptedHttpServer good([det, rec](const ScriptedHttpServer::Request& request) {
        return serve(request.path.endsWith("det.onnx") ? det : rec, request);
    });
    QVERIFY(broken.start() && good.start());

    ModelDownloadTask* task = download(entryWith({ broken.url(), good.url() }));
    QCOMPARE(runToTheEnd(task), Task::State::Succeeded);
    QCOMPARE(broken.received().size(), 2); // asked once per file
    QCOMPARE(task->bytesDone(), qint64(m_det.size() + m_rec.size()));

    const QList<InstalledModel> installed = ModelStore(m_models->path()).installed();
    QCOMPARE(installed.size(), 1);
    QCOMPARE(installed.first().entry.revision, QStringLiteral("ppocr-test-1"));
    QFile det2(QDir(installed.first().directory).filePath(QStringLiteral("det.onnx")));
    QVERIFY(det2.open(QIODevice::ReadOnly));
    QCOMPARE(det2.readAll(), m_det);
    QVERIFY(!QFileInfo::exists(ModelStore(m_models->path()).partialDirectory(QStringLiteral("ppocr-test-1"))));
}

void TestModelDownload::aBodyWithTheWrongHashIsDeletedAndTheNextSourceTried()
{
    // The same length and different bytes: the mirror that would be trusted if
    // a size were enough.
    QByteArray forged = m_det;
    forged[1000] = char(forged[1000] ^ 0x5a);
    const QByteArray det = m_det, rec = m_rec;
    ScriptedHttpServer lying([forged, rec](const ScriptedHttpServer::Request& request) {
        return serve(request.path.endsWith("det.onnx") ? forged : rec, request);
    });
    ScriptedHttpServer honest([det, rec](const ScriptedHttpServer::Request& request) {
        return serve(request.path.endsWith("det.onnx") ? det : rec, request);
    });
    QVERIFY(lying.start() && honest.start());

    ModelDownloadTask* task = download(entryWith({ lying.url(), honest.url() }));
    QCOMPARE(runToTheEnd(task), Task::State::Succeeded);
    // The forged file was not continued from: the honest source was asked for
    // the whole of it, with no Range.
    QCOMPARE(honest.received().first().path, QByteArray("/det.onnx"));
    QCOMPARE(honest.received().first().header("Range"), QByteArray());
    const InstalledModel model = ModelStore(m_models->path()).installed().first();
    QFile installed(QDir(model.directory).filePath(QStringLiteral("det.onnx")));
    QVERIFY(installed.open(QIODevice::ReadOnly));
    QCOMPARE(sha256(installed.readAll()), sha256(m_det));
}

void TestModelDownload::everySourceFailingIsAnErrorNamingTheFile()
{
    ScriptedHttpServer gone([](const ScriptedHttpServer::Request&) {
        ScriptedHttpServer::Reply reply;
        reply.status = 404;
        reply.reason = "Not Found";
        return reply;
    });
    QVERIFY(gone.start());
    ModelDownloadTask* task = download(entryWith({ gone.url(), gone.url() }));
    QCOMPARE(runToTheEnd(task), Task::State::Failed);
    const QString message = task->error().message;
    QVERIFY2(message.contains(QStringLiteral("det.onnx")), qPrintable(message));
    QVERIFY2(message.contains(QStringLiteral("every source was tried")), qPrintable(message));
    QVERIFY2(message.contains(QStringLiteral("404")), qPrintable(message));
    QVERIFY(ModelStore(m_models->path()).installed().isEmpty());
}

void TestModelDownload::aCancelledDownloadIsContinuedWithARangeNextTime()
{
    const qint64 sent = 100 * 1024;
    const QByteArray det = m_det, rec = m_rec;
    std::atomic<int> attempts { 0 };
    ScriptedHttpServer server([&attempts, det, rec, sent](const ScriptedHttpServer::Request& request) {
        const QByteArray& body = request.path.endsWith("det.onnx") ? det : rec;
        if (attempts++ == 0) {
            // The first attempt: a third of the file, then nothing, with the
            // connection open -- a stall the person gives up on.
            ScriptedHttpServer::Reply reply = serve(body, request);
            reply.goQuietAfter = sent;
            reply.stayQuietMs = 30000;
            return reply;
        }
        return serve(body, request);
    });
    QVERIFY(server.start());

    ModelDownloadTask* first = download(entryWith({ server.url() }));
    QSignalSpy finished(first, &Task::finished);
    m_tasks->submit(first);
    // Cancelled once the bytes have arrived -- on the condition, not a clock.
    QVERIFY(waitFor([first, sent] { return first->bytesDone() >= sent; }, 20000));
    first->requestCancel();
    QVERIFY(finished.wait(20000));
    QCOMPARE(first->state(), Task::State::Cancelled);

    const QString partial = QDir(ModelStore(m_models->path()).partialDirectory(QStringLiteral("ppocr-test-1")))
                                .filePath(QStringLiteral("det.onnx"));
    QCOMPARE(QFileInfo(partial).size(), sent);
    QVERIFY(ModelStore(m_models->path()).installed().isEmpty());

    ModelDownloadTask* second = download(entryWith({ server.url() }));
    QCOMPARE(runToTheEnd(second), Task::State::Succeeded);
    const ScriptedHttpServer::Request resumed = server.received().at(1);
    QCOMPARE(resumed.path, QByteArray("/det.onnx"));
    QCOMPARE(resumed.header("Range"), QByteArray("bytes=") + QByteArray::number(sent) + "-");
    QCOMPARE(ModelStore(m_models->path()).installed().size(), 1);
}

void TestModelDownload::aSourceAnswering200ToARangeStartsTheFileAgain()
{
    // A partial file left by an earlier attempt.
    const QString partial = ModelStore(m_models->path()).partialDirectory(QStringLiteral("ppocr-test-1"));
    QVERIFY(QDir().mkpath(partial));
    QFile left(QDir(partial).filePath(QStringLiteral("det.onnx")));
    QVERIFY(left.open(QIODevice::WriteOnly));
    left.write(m_det.left(50 * 1024));
    left.close();

    const QByteArray det = m_det, rec = m_rec;
    ScriptedHttpServer stubborn([det, rec](const ScriptedHttpServer::Request& request) {
        return serve(request.path.endsWith("det.onnx") ? det : rec, request, /*honourRange=*/false);
    });
    QVERIFY(stubborn.start());
    ModelDownloadTask* task = download(entryWith({ stubborn.url() }));
    QCOMPARE(runToTheEnd(task), Task::State::Succeeded);
    QVERIFY(!stubborn.received().first().header("Range").isEmpty());
    const InstalledModel model = ModelStore(m_models->path()).installed().first();
    QFile installed(QDir(model.directory).filePath(QStringLiteral("det.onnx")));
    QVERIFY(installed.open(QIODevice::ReadOnly));
    QCOMPARE(installed.readAll(), m_det);
}

void TestModelDownload::aCrashBeforeTheRenameLeavesNothingInstalled()
{
    const QByteArray det = m_det, rec = m_rec;
    ScriptedHttpServer server([det, rec](const ScriptedHttpServer::Request& request) {
        return serve(request.path.endsWith("det.onnx") ? det : rec, request);
    });
    QVERIFY(server.start());
    ModelDownloadTask* task = download(entryWith({ server.url() }));
    ModelDownloadTask::Seams seams;
    seams.allowLoopbackHttp = true;
    seams.beforeInstall = [] { return false; };
    task->setSeams(seams);
    QCOMPARE(runToTheEnd(task), Task::State::Failed);

    // Every file whole and proven, and still not a model.
    const ModelStore store(m_models->path());
    QCOMPARE(QFileInfo(QDir(store.partialDirectory(QStringLiteral("ppocr-test-1"))).filePath(QStringLiteral("rec.onnx"))).size(),
        qint64(m_rec.size()));
    QVERIFY(store.installed().isEmpty());

    // A directory renamed into place whose entry.json never arrived is not one
    // either.
    QVERIFY(QDir().rename(store.partialDirectory(QStringLiteral("ppocr-test-1")), store.installDirectory(QStringLiteral("ppocr-test-1"))));
    QVERIFY(store.installed().isEmpty());
}

void TestModelDownload::tooLittleSpaceIsRefusedBeforeAnyRequest()
{
    ScriptedHttpServer server([](const ScriptedHttpServer::Request&) { return ScriptedHttpServer::Reply {}; });
    QVERIFY(server.start());
    ModelDownloadTask* task = download(entryWith({ server.url() }));
    ModelDownloadTask::Seams seams;
    seams.allowLoopbackHttp = true;
    seams.freeSpace = [](const QString&) { return qint64(10 * 1024 * 1024); };
    task->setSeams(seams);
    QCOMPARE(runToTheEnd(task), Task::State::Failed);
    QVERIFY2(task->error().message.startsWith(QStringLiteral("Not enough space")), qPrintable(task->error().message));
    QCOMPARE(server.received().size(), 0);
}

void TestModelDownload::aSourceThatIsNotHttpsIsNotTried()
{
    ScriptedHttpServer server([](const ScriptedHttpServer::Request&) { return ScriptedHttpServer::Reply {}; });
    QVERIFY(server.start());
    // Without the loopback seam: what the application does.
    auto* task = new ModelDownloadTask(entryWith({ server.url() }), m_models->path());
    QCOMPARE(runToTheEnd(task), Task::State::Failed);
    QVERIFY2(task->error().message.contains(QStringLiteral("not HTTPS")), qPrintable(task->error().message));
    QCOMPARE(server.received().size(), 0);
}

void TestModelDownload::aModelInUseCannotBeRemoved()
{
    const QByteArray det = m_det, rec = m_rec;
    ScriptedHttpServer server([det, rec](const ScriptedHttpServer::Request& request) {
        return serve(request.path.endsWith("det.onnx") ? det : rec, request);
    });
    QVERIFY(server.start());
    QCOMPARE(runToTheEnd(download(entryWith({ server.url() }))), Task::State::Succeeded);

    ModelStore store(m_models->path());
    {
        // A scan holds it, through a store of its own.
        ModelStore::Hold held = ModelStore(m_models->path()).hold(QStringLiteral("ppocr-test-1"));
        QVERIFY(store.isHeld(QStringLiteral("ppocr-test-1")));
        const Result<void> refused = store.remove(QStringLiteral("ppocr-test-1"));
        QVERIFY(!refused.ok());
        QVERIFY2(refused.error().message.contains(QStringLiteral("scan")), qPrintable(refused.error().message));
        QCOMPARE(store.installed().size(), 1);
    }
    QVERIFY(!store.isHeld(QStringLiteral("ppocr-test-1")));
    QVERIFY(store.remove(QStringLiteral("ppocr-test-1")).ok());
    QVERIFY(store.installed().isEmpty());
    QVERIFY(!QFileInfo::exists(store.installDirectory(QStringLiteral("ppocr-test-1"))));
}

void TestModelDownload::theNewestInstallOfARoleIsTheOneAScanUses()
{
    const QByteArray det = m_det, rec = m_rec;
    ScriptedHttpServer server([det, rec](const ScriptedHttpServer::Request& request) {
        return serve(request.path.endsWith("det.onnx") ? det : rec, request);
    });
    QVERIFY(server.start());
    QCOMPARE(runToTheEnd(download(entryWith({ server.url() }, QStringLiteral("ppocr-test-1")))), Task::State::Succeeded);
    // Installed a moment later, by the clock the file system keeps.
    const QString older = QDir(ModelStore(m_models->path()).installDirectory(QStringLiteral("ppocr-test-1")))
                              .filePath(QStringLiteral("entry.json"));
    QFile stamp(older);
    QVERIFY(stamp.open(QIODevice::ReadWrite));
    QVERIFY(stamp.setFileTime(QDateTime::currentDateTime().addDays(-1), QFileDevice::FileModificationTime));
    stamp.close();
    QCOMPARE(runToTheEnd(download(entryWith({ server.url() }, QStringLiteral("ppocr-test-2")))), Task::State::Succeeded);

    const ModelStore store(m_models->path());
    QCOMPARE(store.installed().size(), 2);
    QCOMPARE(store.forRole(modelManifest::imageTextRole())->entry.revision, QStringLiteral("ppocr-test-2"));
    QVERIFY(!store.forRole(modelManifest::imageSearchRole()).has_value());
    QCOMPARE(store.installed().first().sizeOnDisk,
        qint64(m_det.size() + m_rec.size()) + QFileInfo(older).size());
}

MOLE_TEST_MAIN(TestModelDownload)
#include "tst_ModelDownload.moc"
