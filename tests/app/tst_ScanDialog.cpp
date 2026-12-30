#include "plugins/builtin/ImageModels.h"
#include "plugins/builtin/IndexesFeature.h"
#include "plugins/builtin/SearchFeatures.h"
#include "support/MoleTestMain.h"
#include "support/QmlAppHarness.h"
#include "support/ScriptedHttpServer.h"
#include "support/TestSupport.h"
#include "support/VisionBuild.h"
#include "ui/AppController.h"
#include "ui/ModelDownloadTask.h"
#include "ui/models/TabsModel.h"

#include "core/CoreMetaTypes.h"
#include "core/index/IndexSummary.h"
#include "core/index/ScanTask.h"
#include "core/tasks/TaskManager.h"
#include "core/vision/ModelStore.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlProperty>
#include <QQuickItem>
#include <QTemporaryDir>
#include <QTest>

using namespace mole;
using namespace mole::test;

namespace {

const QString kTiny = QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/tiny");

/// A list of models offering one of each role, with sources nothing here will
/// fetch: the test is about the window, and tst_ModelDownload is about bytes.
QByteArray catalogue()
{
    const auto entry = [](const QString& role, const QString& family, const QString& title, qint64 size,
                           const QJsonObject& parameters) {
        return QJsonObject {
            { QStringLiteral("role"), role },
            { QStringLiteral("family"), family },
            { QStringLiteral("revision"), family + QStringLiteral("-offered-1") },
            { QStringLiteral("title"), title },
            { QStringLiteral("licence"), QStringLiteral("Apache-2.0") },
            { QStringLiteral("licenceUrl"), QStringLiteral("https://www.apache.org/licenses/LICENSE-2.0") },
            { QStringLiteral("files"),
                QJsonArray { QJsonObject {
                    { QStringLiteral("name"), QStringLiteral("model.onnx") },
                    { QStringLiteral("size"), size },
                    { QStringLiteral("sha256"), QString(64, QLatin1Char('0')) },
                    { QStringLiteral("sources"), QJsonArray { QStringLiteral("https://example.invalid/model.onnx") } },
                } } },
            { QStringLiteral("parameters"), parameters },
        };
    };
    return QJsonDocument(QJsonObject {
                             { QStringLiteral("format"), 1 },
                             { QStringLiteral("models"),
                                 QJsonArray {
                                     entry(QStringLiteral("image-text"), QStringLiteral("ppocr"),
                                         QStringLiteral("An OCR model"), 13'000'000,
                                         QJsonObject { { QStringLiteral("secondsPerImage"), QJsonArray { 0.2, 0.5 } } }),
                                     entry(QStringLiteral("image-search"), QStringLiteral("siglip2"),
                                         QStringLiteral("A search model"), 755'000'000,
                                         QJsonObject { { QStringLiteral("dimension"), 768 },
                                             { QStringLiteral("secondsPerImage"), QJsonArray { 0.08, 0.3 } } }),
                                 } },
                         })
        .toJson();
}

QByteArray png(int width, int height)
{
    QImage image(width, height, QImage::Format_RGB888);
    image.fill(Qt::white);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

} // namespace

/// The two ticks that make a scan read images, the cost said under each, the
/// model each needs and the button that fetches it; and the indexes tab's account
/// of what each volume holds and which models are installed. Through the real
/// window, against a list of models served locally. See MOLE-479.
class TestScanDialog : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

#ifndef MOLE_TEST_WITHOUT_VISION
    void theTwoTicksAreThereAndOffByDefault();
    void tickingOneSaysWhatItCostsAndWhichModelItNeeds();
    void theDownloadIsAButtonAndTheScanNeedNotWaitForIt();
    void anIndexedFolderSaysHowManyImagesItHolds();
    void withTheModelInstalledNothingNeedsFetching();
    void withNoListAndNoConnectionTheLineSaysSo();
    void anOldListStillOffersItsModelsAndSaysHowOldItIs();
    void theFullRescanSaysWhatItKeeps();
    void aRescanFromTheIndexesTabRepeatsWhatTheVolumeWasAskedFor();
    void theIndexesTabListsTheModelsAndRemovesThemExceptUnderAScan();
#else
    void withoutTheModuleBothTicksAreShownDisabledWithTheReason();
#endif

private:
    LiveSearchController* openSearch();
    /// Opens the scan dialog on `uri` and answers its content item.
    QQuickItem* openScanDialog(LiveSearchController* search, const QString& uri);
    QQuickItem* in(QQuickItem* root, const QString& name) const { return QmlAppHarness::itemIn(root, name); }
    /// Puts a tiny model of `family` into the models directory, as a download
    /// would have left it.
    bool installTiny(const QString& family, const QString& revision);

    std::unique_ptr<QmlAppHarness> m_harness;
    std::unique_ptr<ScriptedHttpServer> m_server;
    std::unique_ptr<QTemporaryDir> m_models;
};

void TestScanDialog::init()
{
    m_models = std::make_unique<QTemporaryDir>();
    QVERIFY(m_models->isValid());
    qputenv("MOLE_MODELS_PATH", m_models->path().toLocal8Bit());
    const QByteArray list = catalogue();
    m_server = std::make_unique<ScriptedHttpServer>([list](const ScriptedHttpServer::Request&) {
        ScriptedHttpServer::Reply reply;
        reply.headers = { "Content-Type: application/json", "ETag: \"x\"" };
        reply.body = list;
        return reply;
    });
    QVERIFY(m_server->start());
    qputenv("MOLE_MODEL_MANIFEST", (m_server->url() + QStringLiteral("/models.json")).toLocal8Bit());

    m_harness = std::make_unique<QmlAppHarness>();
    QString error;
    QVERIFY2(m_harness->start({}, &error), qPrintable(error));
}

void TestScanDialog::cleanup()
{
    m_harness.reset();
    m_server.reset();
    qunsetenv("MOLE_MODEL_MANIFEST");
    qunsetenv("MOLE_MODELS_PATH");
    m_models.reset();
}

LiveSearchController* TestScanDialog::openSearch()
{
    const int row = m_harness->app()->openFeatureTab(QStringLiteral("mole.livesearch"));
    m_harness->settle();
    return row < 0 ? nullptr : qobject_cast<LiveSearchController*>(m_harness->app()->tabs()->controllerAt(row));
}

QQuickItem* TestScanDialog::openScanDialog(LiveSearchController*, const QString& uri)
{
    QObject* dialog = m_harness->object(QStringLiteral("scanDialog"));
    if (!dialog)
        return nullptr;
    QMetaObject::invokeMethod(dialog, "open");
    m_harness->until([dialog] { return dialog->property("opened").toBool(); });
    QQuickItem* content = QQmlProperty::read(dialog, QStringLiteral("contentItem")).value<QQuickItem*>();
    if (QQuickItem* path = in(content, QStringLiteral("scanPath")))
        path->setProperty("text", uri);
    m_harness->settle(4);
    return content;
}

bool TestScanDialog::installTiny(const QString& family, const QString& revision)
{
    const QString directory = QDir(m_models->path()).filePath(revision);
    QDir().mkpath(directory);
    const QStringList files = family == QLatin1String("ppocr")
        ? QStringList { QStringLiteral("det.onnx"), QStringLiteral("rec.onnx"), QStringLiteral("rec.yml") }
        : QStringList { QStringLiteral("vision.onnx"), QStringLiteral("text.onnx"), QStringLiteral("tokenizer.model") };
    QJsonArray listed;
    for (const QString& name : files) {
        QFile source(QDir(kTiny + QLatin1Char('/') + family).filePath(name));
        if (!source.open(QIODevice::ReadOnly) || !QFile::copy(source.fileName(), QDir(directory).filePath(name)))
            return false;
        const QByteArray bytes = source.readAll();
        listed.append(QJsonObject { { QStringLiteral("name"), name }, { QStringLiteral("size"), bytes.size() },
            { QStringLiteral("sha256"),
                QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) } });
    }
    QFile entry(QDir(directory).filePath(QStringLiteral("entry.json")));
    return entry.open(QIODevice::WriteOnly)
        && entry.write(QJsonDocument(QJsonObject {
                                         { QStringLiteral("role"),
                                             family == QLatin1String("ppocr") ? QStringLiteral("image-text")
                                                                              : QStringLiteral("image-search") },
                                         { QStringLiteral("family"), family },
                                         { QStringLiteral("revision"), revision },
                                         { QStringLiteral("title"), QStringLiteral("Tiny %1").arg(family) },
                                         { QStringLiteral("licence"), QStringLiteral("Apache-2.0") },
                                         { QStringLiteral("files"), listed },
                                         { QStringLiteral("parameters"), QJsonObject {} },
                                     })
                .toJson())
        > 0;
}

#ifndef MOLE_TEST_WITHOUT_VISION

void TestScanDialog::theTwoTicksAreThereAndOffByDefault()
{
    MOLE_SKIP_WITHOUT_VISION();
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    QVERIFY(dialog);
    for (const QString& name : { QStringLiteral("scanImageTextToggle"), QStringLiteral("scanImageSearchToggle") }) {
        QQuickItem* toggle = in(dialog, name);
        QVERIFY2(toggle, qPrintable(name));
        QVERIFY(toggle->isVisible());
        QVERIFY(toggle->property("enabled").toBool());
        QVERIFY2(!toggle->property("checked").toBool(), "off unless chosen");
    }
    QVERIFY(!search->scanReadsImageText());
    QVERIFY(!search->scanDescribesImages());
    QVERIFY(!in(dialog, QStringLiteral("scanImageTextCost"))->isVisible());
}

void TestScanDialog::tickingOneSaysWhatItCostsAndWhichModelItNeeds()
{
    MOLE_SKIP_WITHOUT_VISION();
    LiveSearchController* search = openSearch();
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    QVERIFY(dialog);
    // Opening the dialog is what asks for the list.
    QVERIFY(m_harness->until([this] { return !m_server->received().isEmpty(); }));
    QVERIFY(m_harness->until([search] { return search->imageModels()->hasCatalogue(); }));

    search->setScanReadsImageText(true);
    m_harness->settle(4);
    QQuickItem* cost = in(dialog, QStringLiteral("scanImageTextCost"));
    QVERIFY(cost && cost->isVisible());
    const QString costText = cost->property("text").toString();
    QVERIFY2(costText.contains(QStringLiteral("Every image in the folder")), qPrintable(costText));
    QVERIFY2(costText.contains(QStringLiteral("0.20–0.50 s an image the first time")), qPrintable(costText));
    QVERIFY2(costText.contains(QStringLiteral("the index grows by about")), qPrintable(costText));

    QQuickItem* model = in(dialog, QStringLiteral("scanImageTextModel"));
    QVERIFY(m_harness->until([model] { return model->isVisible(); }));
    const QString modelText = model->property("text").toString();
    QVERIFY2(modelText.startsWith(QStringLiteral("Needs a model: An OCR model, ")), qPrintable(modelText));
    QVERIFY2(modelText.endsWith(QStringLiteral(", Apache-2.0")), qPrintable(modelText));
    QVERIFY(in(dialog, QStringLiteral("scanImageTextDownload"))->isVisible());
    QVERIFY(in(dialog, QStringLiteral("scanImageTextLicence"))->isVisible());
    // The other tick says nothing until it is ticked.
    QVERIFY(!in(dialog, QStringLiteral("scanImageSearchCost"))->isVisible());
}

void TestScanDialog::theDownloadIsAButtonAndTheScanNeedNotWaitForIt()
{
    MOLE_SKIP_WITHOUT_VISION();
    LiveSearchController* search = openSearch();
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    QVERIFY(m_harness->until([search] { return search->imageModels()->hasCatalogue(); }));
    search->setScanDescribesImages(true);
    m_harness->settle(4);

    // Ticking downloaded nothing: no task, nothing asked of a source.
    QVERIFY(!search->imageModels()->downloading(QStringLiteral("image-search")));
    QQuickItem* download = in(dialog, QStringLiteral("scanImageSearchDownload"));
    QVERIFY(download && download->isVisible());
    QVERIFY(m_harness->clickOn(download));

    // Pressing is the consent: a task, in the strip, for the list's own entry.
    QVERIFY(m_harness->until([this] {
        for (Task* task : m_harness->app()->services().tasks->tasks()) {
            if (qobject_cast<ModelDownloadTask*>(task))
                return task->title() == QStringLiteral("Download A search model");
        }
        return false;
    }));
    // And the scan can be started before it arrives.
    QQuickItem* accept = m_harness->item(QStringLiteral("dialogAccept"));
    QVERIFY(accept);
    QVERIFY(accept->property("enabled").toBool());
}

void TestScanDialog::anIndexedFolderSaysHowManyImagesItHolds()
{
    MOLE_SKIP_WITHOUT_VISION();
    for (int i = 0; i < 12; ++i)
        QVERIFY(m_harness->writeFile(QStringLiteral("shots/s%1.png").arg(i), png(80, 80)));
    const QString uri = m_harness->fixtureUri() + QStringLiteral("/shots");
    LiveSearchController* search = openSearch();
    search->scanDirectory(uri, QStringLiteral("shots"));
    QVERIFY(m_harness->until([this, uri] {
        for (const IndexVolume& volume : m_harness->app()->services().indexSummary->volumes()) {
            if (volume.rootUri == uri)
                return volume.images == 12;
        }
        return false;
    }, 20000));

    QQuickItem* dialog = openScanDialog(search, uri);
    QVERIFY(m_harness->until([search] { return search->imageModels()->hasCatalogue(); }));
    search->setScanReadsImageText(true);
    m_harness->settle(4);
    const QString cost = in(dialog, QStringLiteral("scanImageTextCost"))->property("text").toString();
    QVERIFY2(cost.startsWith(QStringLiteral("About 12 images · roughly under a minute the first time, seconds after that")),
        qPrintable(cost));
    QVERIFY2(cost.contains(QStringLiteral("the index grows by about")), qPrintable(cost));
}

void TestScanDialog::withTheModelInstalledNothingNeedsFetching()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(installTiny(QStringLiteral("ppocr"), QStringLiteral("ppocr-tiny-1")));
    LiveSearchController* search = openSearch();
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    QVERIFY(m_harness->until([search] { return search->imageModels()->hasCatalogue(); }));
    search->setScanReadsImageText(true);
    m_harness->settle(4);
    QVERIFY(in(dialog, QStringLiteral("scanImageTextCost"))->isVisible());
    QVERIFY2(!in(dialog, QStringLiteral("scanImageTextModel"))->isVisible(), "an installed model needs no line");
    QVERIFY(!in(dialog, QStringLiteral("scanImageTextDownload"))->isVisible());
}

void TestScanDialog::withNoListAndNoConnectionTheLineSaysSo()
{
    MOLE_SKIP_WITHOUT_VISION();
    m_server->stop();
    LiveSearchController* search = openSearch();
    search->imageModels()->setManifestUrl(QUrl(QStringLiteral("http://127.0.0.1:9/models.json")));
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    search->setScanReadsImageText(true);
    QQuickItem* model = in(dialog, QStringLiteral("scanImageTextModel"));
    QVERIFY(m_harness->until([model] {
        return model->property("text").toString() == QStringLiteral("No model list could be fetched; check the connection");
    }));
    // And the tick stays usable: a model already installed would still do.
    QVERIFY(in(dialog, QStringLiteral("scanImageTextToggle"))->property("enabled").toBool());
}

void TestScanDialog::anOldListStillOffersItsModelsAndSaysHowOldItIs()
{
    MOLE_SKIP_WITHOUT_VISION();
    // The copy a fetch three weeks ago left, and no network now.
    QFile copy(QDir(m_models->path()).filePath(QStringLiteral("models.json")));
    QVERIFY(copy.open(QIODevice::WriteOnly));
    copy.write(catalogue());
    copy.close();
    QFile state(QDir(m_models->path()).filePath(QStringLiteral("models.state.json")));
    QVERIFY(state.open(QIODevice::WriteOnly));
    state.write(QJsonDocument(QJsonObject { { QStringLiteral("etag"), QStringLiteral("\"x\"") },
                                  { QStringLiteral("checked"),
                                      QDateTime::currentDateTime().addDays(-21).toString(Qt::ISODate) } })
                    .toJson());
    state.close();
    m_server->stop();

    LiveSearchController* search = openSearch();
    search->imageModels()->setManifestUrl(QUrl(QStringLiteral("http://127.0.0.1:9/models.json")));
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    search->setScanReadsImageText(true);
    m_harness->settle(4);
    const QString text = in(dialog, QStringLiteral("scanImageTextModel"))->property("text").toString();
    QVERIFY2(text.startsWith(QStringLiteral("Needs a model: An OCR model")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("from a list checked")), qPrintable(text));
    QVERIFY(in(dialog, QStringLiteral("scanImageTextDownload"))->isVisible());
}

void TestScanDialog::theFullRescanSaysWhatItKeeps()
{
    LiveSearchController* search = openSearch();
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    QQuickItem* full = in(dialog, QStringLiteral("fullRescanToggle"));
    QVERIFY(full);
    QVERIFY2(!full->property("text").toString().contains(QStringLiteral("keep nothing")),
        "a full rescan keeps what was read from unchanged images, so it must not say it keeps nothing");
    const QString tip = QQmlProperty::read(full, QStringLiteral("ToolTip.text"), qmlContext(full)).toString();
    QVERIFY2(tip.contains(QStringLiteral("Text read from images")) && tip.contains(QStringLiteral("unchanged")),
        qPrintable(tip));
}

void TestScanDialog::aRescanFromTheIndexesTabRepeatsWhatTheVolumeWasAskedFor()
{
    QVERIFY(m_harness->writeFile(QStringLiteral("shots/a.png"), png(80, 80)));
    const QString uri = m_harness->fixtureUri() + QStringLiteral("/shots");
    // Asked to read text with no model installed: skipped, and recorded so.
    LiveSearchController* search = openSearch();
    search->setScanReadsImageText(true);
    search->scanDirectory(uri, QStringLiteral("shots"));
    QVERIFY(m_harness->until([this, uri] {
        for (const IndexVolume& volume : m_harness->app()->services().indexSummary->volumes()) {
            if (volume.rootUri == uri)
                return volume.imageTextSkipped;
        }
        return false;
    }, 20000));

    const int row = m_harness->app()->tabs()->openTab(QStringLiteral("core.indexes"));
    auto* indexes = qobject_cast<IndexesController*>(m_harness->app()->tabs()->controllerAt(row));
    QVERIFY(indexes);
    QVERIFY(m_harness->until([indexes] { return indexes->volumeCount() > 0; }));
    const QVariantMap volume = indexes->volumes().first().toMap();
    QCOMPARE(volume.value(QStringLiteral("imagesText")).toString(),
        QStringLiteral("text in images not read: no model was installed"));

    // Rescanned from the tab, it asks again -- the model may have arrived since.
    QVERIFY(indexes->rescan(volume.value(QStringLiteral("id")).toLongLong()));
    ScanTask* rescan = nullptr;
    for (Task* task : m_harness->app()->services().tasks->tasks()) {
        if (auto* scan = qobject_cast<ScanTask*>(task); scan && !scan->isFinished())
            rescan = scan;
    }
    QVERIFY(rescan);
    QVERIFY(rescan->options().imageText);
    QVERIFY(!rescan->options().imageSearch);
}

void TestScanDialog::theIndexesTabListsTheModelsAndRemovesThemExceptUnderAScan()
{
    QVERIFY(installTiny(QStringLiteral("ppocr"), QStringLiteral("ppocr-tiny-1")));
    QVERIFY(installTiny(QStringLiteral("siglip2"), QStringLiteral("siglip2-tiny-1")));
    const int row = m_harness->app()->tabs()->openTab(QStringLiteral("core.indexes"));
    auto* indexes = qobject_cast<IndexesController*>(m_harness->app()->tabs()->controllerAt(row));
    QVERIFY(indexes);
    m_harness->settle(4);
    QCOMPARE(indexes->models().size(), 2);
    const QVariantMap first = indexes->models().first().toMap();
    QCOMPARE(first.value(QStringLiteral("title")).toString(), QStringLiteral("Tiny ppocr"));
    QCOMPARE(first.value(QStringLiteral("roleText")).toString(), QStringLiteral("reads the text in images"));
    QVERIFY(first.value(QStringLiteral("sizeText")).toString().endsWith(QStringLiteral("B")));
    QVERIFY(m_harness->item(QStringLiteral("installedModels"))->isVisible());

    // A scan holding it: Remove says why it cannot, and the model stays.
    {
        ModelStore::Hold held = ModelStore(m_models->path()).hold(QStringLiteral("ppocr-tiny-1"));
        const QString refused = indexes->removeModel(QStringLiteral("ppocr-tiny-1"));
        QVERIFY2(refused.contains(QStringLiteral("scan")), qPrintable(refused));
        QCOMPARE(indexes->models().size(), 2);
    }
    // Free again, it goes.
    QCOMPARE(indexes->removeModel(QStringLiteral("ppocr-tiny-1")), QString());
    QCOMPARE(indexes->models().size(), 1);
    QVERIFY(!QFileInfo::exists(QDir(m_models->path()).filePath(QStringLiteral("ppocr-tiny-1"))));
}

#else

void TestScanDialog::withoutTheModuleBothTicksAreShownDisabledWithTheReason()
{
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    QVERIFY(!search->visionAvailable());
    QQuickItem* dialog = openScanDialog(search, m_harness->fixturePath());
    QVERIFY(dialog);
    for (const QString& prefix : { QStringLiteral("scanImageText"), QStringLiteral("scanImageSearch") }) {
        QQuickItem* toggle = in(dialog, prefix + QStringLiteral("Toggle"));
        QVERIFY2(toggle && toggle->isVisible(), "present rather than hidden, so the guide's description is findable");
        QVERIFY(!toggle->property("enabled").toBool());
        QQuickItem* why = in(dialog, prefix + QStringLiteral("Unavailable"));
        QVERIFY(why && why->isVisible());
        QCOMPARE(why->property("text").toString(), QStringLiteral("Not available in this build"));
    }
}

#endif

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Mole"));
    app.setApplicationName(QStringLiteral("mole-tests"));
    mole::registerCoreMetaTypes();
    TestScanDialog testObject;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_ScanDialog.moc"
