#include "support/MoleTestMain.h"
#include "support/ScriptedHttpServer.h"
#include "support/TestSupport.h"
#include "ui/ModelCatalog.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <mutex>
#include <vector>

using namespace mole;
using namespace mole::test;

namespace {

/// Every message at warning level or above, from anybody, Qt included -- the
/// catalogue's failures are supposed to be silent, and silence is only an
/// assertion if something is listening. The same arrangement as tst_UpdateCheck.
std::mutex g_saidMutex;
std::vector<QString> g_said;
QtMessageHandler g_previousHandler = nullptr;

void recordLoudMessages(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
        const std::lock_guard<std::mutex> hold(g_saidMutex);
        g_said.push_back(message);
    }
    if (g_previousHandler)
        g_previousHandler(type, context, message);
}

QByteArray manifest(const QStringList& families, int format = 1)
{
    QJsonArray models;
    for (const QString& family : families) {
        const QString role = family == QLatin1String("siglip2") ? QStringLiteral("image-search")
                                                                 : QStringLiteral("image-text");
        models.append(QJsonObject {
            { QStringLiteral("role"), role },
            { QStringLiteral("family"), family },
            { QStringLiteral("revision"), family + QStringLiteral("-1") },
            { QStringLiteral("title"), QStringLiteral("A model") },
            { QStringLiteral("licence"), QStringLiteral("Apache-2.0") },
            { QStringLiteral("files"),
                QJsonArray { QJsonObject {
                    { QStringLiteral("name"), QStringLiteral("model.onnx") },
                    { QStringLiteral("size"), 10 },
                    { QStringLiteral("sha256"), QString(64, QLatin1Char('0')) },
                    { QStringLiteral("sources"), QJsonArray { QStringLiteral("https://example.org/model.onnx") } },
                } } },
        });
    }
    return QJsonDocument(QJsonObject { { QStringLiteral("format"), format }, { QStringLiteral("models"), models } })
        .toJson();
}

ScriptedHttpServer::Reply ok(const QByteArray& body, const QByteArray& etag = "\"v1\"")
{
    ScriptedHttpServer::Reply reply;
    reply.headers = { "Content-Type: application/json", "ETag: " + etag };
    reply.body = body;
    return reply;
}

} // namespace

/// Where the list of models comes from, and everything it must survive. Served by
/// a local scripted server: nothing here reaches the internet. Every case waits
/// on `finished()`, never on a clock, and ends by asserting nobody said anything.
/// See MOLE-475 and ADR-0110.
class TestModelCatalog : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aKnownFormatIsReadAndKeptForTheNextStart();
    void aFormatFromTheFutureLeavesNothingOfferedAndSaysNothing();
    void aFamilyThisBuildCannotDriveIsLeftOutQuietly();
    void aServerErrorLeavesTheKeptCopyInForce();
    void aBodyCutShortLeavesTheKeptCopyInForce();
    void theSecondLookIsConditionalAndA304CostsNoParse();
    void withNoCopyAndNoNetworkNothingIsOfferedAndNothingIsSaid();
    void theRequestSaysNothingAboutTheMachine();
    void theListCanBePointedSomewhereElseFromTheEnvironment();
    void readmeStatesWhatLeavesTheMachine();

private:
    std::unique_ptr<ModelCatalog> catalogueAgainst(const ScriptedHttpServer& server) const;
    /// Asks, and waits for the answer to have been dealt with.
    static bool refreshed(ModelCatalog& catalogue);
    static QStringList loud();

    std::unique_ptr<QTemporaryDir> m_models;
};

void TestModelCatalog::init()
{
    m_models = std::make_unique<QTemporaryDir>();
    QVERIFY(m_models->isValid());
    const std::lock_guard<std::mutex> hold(g_saidMutex);
    g_said.clear();
    if (!g_previousHandler)
        g_previousHandler = qInstallMessageHandler(recordLoudMessages);
}

void TestModelCatalog::cleanup()
{
    QVERIFY2(loud().isEmpty(), qPrintable(loud().join(QLatin1Char('\n'))));
    m_models.reset();
}

std::unique_ptr<ModelCatalog> TestModelCatalog::catalogueAgainst(const ScriptedHttpServer& server) const
{
    auto catalogue = std::make_unique<ModelCatalog>(m_models->path());
    catalogue->setManifestUrl(QUrl(server.url() + QStringLiteral("/models.json")));
    catalogue->setTimeout(5000);
    return catalogue;
}

bool TestModelCatalog::refreshed(ModelCatalog& catalogue)
{
    QSignalSpy done(&catalogue, &ModelCatalog::finished);
    return catalogue.refresh() && (done.count() > 0 || done.wait(20000));
}

QStringList TestModelCatalog::loud()
{
    const std::lock_guard<std::mutex> hold(g_saidMutex);
    QStringList out;
    for (const QString& message : g_said)
        out << message;
    return out;
}

void TestModelCatalog::aKnownFormatIsReadAndKeptForTheNextStart()
{
    ScriptedHttpServer server(
        [](const ScriptedHttpServer::Request&) { return ok(manifest({ QStringLiteral("ppocr"), QStringLiteral("siglip2") })); });
    QVERIFY(server.start());

    auto catalogue = catalogueAgainst(server);
    QVERIFY(!catalogue->hasCopy());
    QVERIFY(catalogue->offered().isEmpty());
    QSignalSpy changed(catalogue.get(), &ModelCatalog::changed);
    QVERIFY(refreshed(*catalogue));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(catalogue->offered().size(), 2);
    QCOMPARE(catalogue->offeredFor(QStringLiteral("image-search"))->family, QStringLiteral("siglip2"));
    QVERIFY(catalogue->checkedAt().isValid());
    QVERIFY(QFile::exists(QDir(m_models->path()).filePath(QStringLiteral("models.json"))));

    // The next start, offline: the copy is the catalogue, and it says how old it
    // is.
    server.stop();
    ModelCatalog later(m_models->path());
    QVERIFY(later.hasCopy());
    QCOMPARE(later.offered().size(), 2);
    QCOMPARE(later.checkedAt().toSecsSinceEpoch(), catalogue->checkedAt().toSecsSinceEpoch());
}

void TestModelCatalog::aFormatFromTheFutureLeavesNothingOfferedAndSaysNothing()
{
    ScriptedHttpServer server(
        [](const ScriptedHttpServer::Request&) { return ok(manifest({ QStringLiteral("ppocr") }, 2)); });
    QVERIFY(server.start());
    auto catalogue = catalogueAgainst(server);
    QVERIFY(refreshed(*catalogue));
    QVERIFY(!catalogue->hasCopy());
    QVERIFY(catalogue->offered().isEmpty());
    QVERIFY(!QFile::exists(QDir(m_models->path()).filePath(QStringLiteral("models.json"))));
}

void TestModelCatalog::aFamilyThisBuildCannotDriveIsLeftOutQuietly()
{
    ScriptedHttpServer server([](const ScriptedHttpServer::Request&) {
        return ok(manifest({ QStringLiteral("florence"), QStringLiteral("siglip2") }));
    });
    QVERIFY(server.start());
    auto catalogue = catalogueAgainst(server);
    QVERIFY(refreshed(*catalogue));
    QCOMPARE(catalogue->offered().size(), 1);
    QCOMPARE(catalogue->offered().first().family, QStringLiteral("siglip2"));
    QVERIFY(!catalogue->offeredFor(QStringLiteral("image-text")).has_value());
}

void TestModelCatalog::aServerErrorLeavesTheKeptCopyInForce()
{
    std::atomic<int> asked { 0 };
    ScriptedHttpServer server([&asked](const ScriptedHttpServer::Request&) {
        if (asked++ == 0)
            return ok(manifest({ QStringLiteral("ppocr") }));
        ScriptedHttpServer::Reply reply;
        reply.status = 500;
        reply.reason = "Internal Server Error";
        reply.body = "<html>oops</html>";
        return reply;
    });
    QVERIFY(server.start());
    auto catalogue = catalogueAgainst(server);
    QVERIFY(refreshed(*catalogue));
    const QDateTime vouched = catalogue->checkedAt();

    QVERIFY(refreshed(*catalogue));
    QCOMPARE(catalogue->offered().size(), 1);
    QCOMPARE(catalogue->checkedAt(), vouched);
    QCOMPARE(ModelCatalog(m_models->path()).offered().size(), 1);
}

void TestModelCatalog::aBodyCutShortLeavesTheKeptCopyInForce()
{
    std::atomic<int> asked { 0 };
    const QByteArray good = manifest({ QStringLiteral("ppocr"), QStringLiteral("siglip2") });
    ScriptedHttpServer server([&asked, good](const ScriptedHttpServer::Request&) {
        if (asked++ == 0)
            return ok(manifest({ QStringLiteral("ppocr") }));
        // The likeliest failure, and the one that would replace a good list with
        // nothing: the connection drops half way through a newer list.
        ScriptedHttpServer::Reply reply = ok(good, "\"v2\"");
        reply.hangUpAfter = good.size() / 2;
        return reply;
    });
    QVERIFY(server.start());
    auto catalogue = catalogueAgainst(server);
    QVERIFY(refreshed(*catalogue));
    QFile kept(QDir(m_models->path()).filePath(QStringLiteral("models.json")));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    const QByteArray before = kept.readAll();
    kept.close();

    QVERIFY(refreshed(*catalogue));
    QCOMPARE(catalogue->offered().size(), 1);
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), before);
}

void TestModelCatalog::theSecondLookIsConditionalAndA304CostsNoParse()
{
    ScriptedHttpServer server([](const ScriptedHttpServer::Request& request) {
        if (request.header("If-None-Match") == "\"v1\"") {
            ScriptedHttpServer::Reply reply;
            reply.status = 304;
            reply.reason = "Not Modified";
            return reply;
        }
        return ok(manifest({ QStringLiteral("ppocr") }));
    });
    QVERIFY(server.start());

    auto first = catalogueAgainst(server);
    QVERIFY(refreshed(*first));
    QCOMPARE(server.received().at(0).header("If-None-Match"), QByteArray());

    // A new start reads the copy -- one parse -- and asks conditionally.
    auto catalogue = catalogueAgainst(server);
    QCOMPARE(catalogue->parseCount(), 1);
    QSignalSpy changed(catalogue.get(), &ModelCatalog::changed);
    QVERIFY(refreshed(*catalogue));
    QCOMPARE(server.received().size(), 2);
    QCOMPARE(server.received().at(1).header("If-None-Match"), QByteArray("\"v1\""));
    QCOMPARE(catalogue->parseCount(), 1);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(catalogue->offered().size(), 1);
}

void TestModelCatalog::withNoCopyAndNoNetworkNothingIsOfferedAndNothingIsSaid()
{
    // A port nobody is listening on: the offline machine.
    ScriptedHttpServer server([](const ScriptedHttpServer::Request&) { return ScriptedHttpServer::Reply {}; });
    QVERIFY(server.start());
    const QString url = server.url();
    server.stop();

    ModelCatalog catalogue(m_models->path());
    catalogue.setManifestUrl(QUrl(url + QStringLiteral("/models.json")));
    catalogue.setTimeout(5000);
    QVERIFY(refreshed(catalogue));
    QVERIFY(!catalogue.hasCopy());
    QVERIFY(catalogue.offered().isEmpty());
    QVERIFY(!catalogue.checkedAt().isValid());
}

void TestModelCatalog::theRequestSaysNothingAboutTheMachine()
{
    ScriptedHttpServer server(
        [](const ScriptedHttpServer::Request&) { return ok(manifest({ QStringLiteral("ppocr") })); });
    QVERIFY(server.start());
    auto catalogue = catalogueAgainst(server);
    QVERIFY(refreshed(*catalogue));
    const ScriptedHttpServer::Request request = server.received().first();
    QCOMPARE(request.method, QByteArray("GET"));
    QCOMPARE(request.header("User-Agent"), QByteArray("Mole"));
    QCOMPARE(request.header("Accept-Language"), QByteArray("en"));
    QCOMPARE(request.header("Cookie"), QByteArray());
}

void TestModelCatalog::theListCanBePointedSomewhereElseFromTheEnvironment()
{
    qputenv("MOLE_MODEL_MANIFEST", "http://127.0.0.1:9/elsewhere.json");
    QCOMPARE(ModelCatalog::defaultManifestUrl().toString(), QStringLiteral("http://127.0.0.1:9/elsewhere.json"));
    qunsetenv("MOLE_MODEL_MANIFEST");
    // Unset, the list on main is what is asked: the one address about models a
    // binary carries.
    QCOMPARE(ModelCatalog::defaultManifestUrl().toString(),
        QStringLiteral("https://raw.githubusercontent.com/Ogefest/mole/main/models.json"));
}

/// docs/network.md is where somebody decides whether they are comfortable with a
/// request made on their behalf, so the address and the headers it promises are
/// held to the ones this class sends -- as tst_UpdateCheck holds the version
/// check's. See MOLE-479.
void TestModelCatalog::readmeStatesWhatLeavesTheMachine()
{
    QFile readme(QStringLiteral(MOLE_SOURCE_ROOT "/docs/network.md"));
    QVERIFY2(readme.open(QIODevice::ReadOnly), qPrintable(readme.fileName()));
    const QString said = QString::fromUtf8(readme.readAll()).simplified();
    const QString url = ModelCatalog::defaultManifestUrl().toString();
    QVERIFY2(said.contains(url), qPrintable(QStringLiteral("docs/network.md does not state %1").arg(url)));
    QVERIFY(said.contains(QLatin1String("User-Agent: Mole")));
    QVERIFY(said.contains(QLatin1String("Accept-Language: en")));
    QVERIFY(said.contains(QLatin1String("SHA-256")));
}

MOLE_TEST_MAIN(TestModelCatalog)
#include "tst_ModelCatalog.moc"
