#include "support/MoleTestMain.h"
#include "support/TestSupport.h"

#include "core/vision/ModelManifest.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTest>

using namespace mole;

namespace {

QJsonObject file(const QString& name, const QString& source = QStringLiteral("https://example.org/m/x.onnx"))
{
    return QJsonObject {
        { QStringLiteral("name"), name },
        { QStringLiteral("size"), 1234 },
        { QStringLiteral("sha256"), QString(64, QLatin1Char('a')) },
        { QStringLiteral("sources"), QJsonArray { source } },
    };
}

QJsonObject entry(const QString& role, const QString& family, const QString& revision,
    const QJsonArray& files = QJsonArray { file(QStringLiteral("det.onnx")) })
{
    return QJsonObject {
        { QStringLiteral("role"), role },
        { QStringLiteral("family"), family },
        { QStringLiteral("revision"), revision },
        { QStringLiteral("title"), QStringLiteral("A model") },
        { QStringLiteral("licence"), QStringLiteral("Apache-2.0") },
        { QStringLiteral("files"), files },
        { QStringLiteral("parameters"), QJsonObject { { QStringLiteral("threshold"), 0.08 } } },
    };
}

QByteArray manifest(const QJsonArray& models, int format = 1)
{
    return QJsonDocument(QJsonObject { { QStringLiteral("format"), format }, { QStringLiteral("models"), models } })
        .toJson();
}

} // namespace

/// What a `models.json` may say and what this build makes of it, and the
/// repository's own copy held to the rules the manifest exists to keep: every
/// address pinned, every file hashed. See ADR-0110 and MOLE-475.
class TestModelManifest : public QObject
{
    Q_OBJECT

private slots:
    void aKnownFormatIsRead();
    void aFormatFromTheFutureIsNotAManifest();
    void aFamilyThisBuildCannotDriveIsSkippedAndTheRestKept();
    void oneModelIsOfferedPerRoleAndTheFirstWins();
    void aNameThatIsNotPlainIsRefused();
    void aSourceThatIsNotHttpsIsDroppedAndAFileWithNoneIsRefused();
    void aHashThatIsNotASha256IsRefused();
    void anEntrySurvivesBeingWrittenOutAndReadBack();
    void theRepositorysListFollowsTheRules();

private:
    static QList<ModelEntry> parsed(const QByteArray& body)
    {
        const std::optional<QList<ModelEntry>> entries = modelManifest::parse(body);
        return entries ? *entries : QList<ModelEntry> {};
    }
};

void TestModelManifest::aKnownFormatIsRead()
{
    const QList<ModelEntry> entries = parsed(manifest({
        entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-1"),
            { file(QStringLiteral("det.onnx")), file(QStringLiteral("rec.onnx")) }),
        entry(QStringLiteral("image-search"), QStringLiteral("siglip2"), QStringLiteral("siglip2-1")),
    }));
    QCOMPARE(entries.size(), 2);
    QCOMPARE(entries.at(0).role, QStringLiteral("image-text"));
    QCOMPARE(entries.at(0).files.size(), 2);
    QCOMPARE(entries.at(0).totalSize(), 2468);
    QVERIFY(entries.at(0).file(QStringLiteral("rec.onnx")));
    QVERIFY(!entries.at(0).file(QStringLiteral("nothing.onnx")));
    QCOMPARE(entries.at(1).parameters.value(QStringLiteral("threshold")).toDouble(), 0.08);
}

void TestModelManifest::aFormatFromTheFutureIsNotAManifest()
{
    QVERIFY(!modelManifest::parse(manifest({ entry(QStringLiteral("image-text"), QStringLiteral("ppocr"),
                                                QStringLiteral("ppocr-1")) },
                                      2))
                 .has_value());
    QVERIFY(!modelManifest::parse("{\"format\": 1, \"models\": [").has_value());
    QVERIFY(!modelManifest::parse("[1, 2]").has_value());
    // A manifest of the right format offering nothing usable is still a
    // manifest: an empty list, not a missing one.
    const std::optional<QList<ModelEntry>> empty = modelManifest::parse(manifest({}));
    QVERIFY(empty.has_value());
    QVERIFY(empty->isEmpty());
}

void TestModelManifest::aFamilyThisBuildCannotDriveIsSkippedAndTheRestKept()
{
    // What every older copy of Mole sees the day a new family ships: not a
    // fault, and not a reason to offer nothing.
    const QList<ModelEntry> entries = parsed(manifest({
        entry(QStringLiteral("image-text"), QStringLiteral("trocr"), QStringLiteral("trocr-1")),
        entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-1")),
        entry(QStringLiteral("video-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-video-1")),
    }));
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.first().revision, QStringLiteral("ppocr-1"));
}

void TestModelManifest::oneModelIsOfferedPerRoleAndTheFirstWins()
{
    const QList<ModelEntry> entries = parsed(manifest({
        entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-2")),
        entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-1")),
    }));
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.first().revision, QStringLiteral("ppocr-2"));
}

void TestModelManifest::aNameThatIsNotPlainIsRefused()
{
    // A revision is a directory and a file name is a file under it. A manifest
    // that could say `..` could write anywhere the user can.
    for (const QString& bad : { QStringLiteral("../escape"), QStringLiteral(".hidden"), QStringLiteral("a/b"),
             QStringLiteral(""), QStringLiteral("a..b"), QStringLiteral("x y") }) {
        QVERIFY2(!modelManifest::isPlainName(bad), qPrintable(bad));
        QVERIFY2(parsed(manifest({ entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), bad) })).isEmpty(),
            qPrintable(bad));
        QVERIFY2(parsed(manifest({ entry(QStringLiteral("image-text"), QStringLiteral("ppocr"),
                            QStringLiteral("ppocr-1"), { file(bad) }) }))
                     .isEmpty(),
            qPrintable(bad));
    }
    QVERIFY(modelManifest::isPlainName(QStringLiteral("siglip2-base-p16-224-fp16-1")));
    QVERIFY(modelManifest::isPlainName(QStringLiteral("tokenizer.model")));
    // Two files of one name would overwrite each other on the way in.
    QVERIFY(parsed(manifest({ entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-1"),
                        { file(QStringLiteral("a.onnx")), file(QStringLiteral("a.onnx")) }) }))
                .isEmpty());
}

void TestModelManifest::aSourceThatIsNotHttpsIsDroppedAndAFileWithNoneIsRefused()
{
    QJsonObject mixed = file(QStringLiteral("det.onnx"));
    mixed.insert(QStringLiteral("sources"),
        QJsonArray { QStringLiteral("http://example.org/det.onnx"), QStringLiteral("ftp://example.org/det.onnx"),
            QStringLiteral("https://example.org/det.onnx") });
    const QList<ModelEntry> kept
        = parsed(manifest({ entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-1"), { mixed }) }));
    QCOMPARE(kept.size(), 1);
    QCOMPARE(kept.first().files.first().sources, (QList<QUrl> { QUrl(QStringLiteral("https://example.org/det.onnx")) }));

    const QJsonObject plain = file(QStringLiteral("det.onnx"), QStringLiteral("http://example.org/det.onnx"));
    QVERIFY(parsed(manifest({ entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-1"), { plain }) }))
                .isEmpty());
}

void TestModelManifest::aHashThatIsNotASha256IsRefused()
{
    for (const QString& bad : { QString(63, QLatin1Char('a')), QString(64, QLatin1Char('A')),
             QString(64, QLatin1Char('g')), QString() }) {
        QJsonObject f = file(QStringLiteral("det.onnx"));
        f.insert(QStringLiteral("sha256"), bad);
        QVERIFY2(parsed(manifest({ entry(QStringLiteral("image-text"), QStringLiteral("ppocr"), QStringLiteral("ppocr-1"), { f }) }))
                     .isEmpty(),
            qPrintable(bad));
    }
}

void TestModelManifest::anEntrySurvivesBeingWrittenOutAndReadBack()
{
    // What ModelStore keeps beside an installed model is toJson(), and the model
    // is used from that alone for the rest of its life.
    const ModelEntry original = parsed(manifest({ entry(QStringLiteral("image-search"), QStringLiteral("siglip2"),
                                           QStringLiteral("siglip2-1")) }))
                                    .first();
    const std::optional<ModelEntry> again = ModelEntry::fromJson(original.toJson());
    QVERIFY(again.has_value());
    QCOMPARE(again->toJson(), original.toJson());
}

void TestModelManifest::theRepositorysListFollowsTheRules()
{
    QFile list(QStringLiteral(MOLE_SOURCE_ROOT "/models.json"));
    QVERIFY2(list.open(QIODevice::ReadOnly), qPrintable(list.fileName()));
    const QByteArray body = list.readAll();
    const std::optional<QList<ModelEntry>> entries = modelManifest::parse(body);
    QVERIFY2(entries.has_value(), "models.json must be a manifest this build reads");

    // Every entry in the file is usable by this build: one skipped here is one
    // nobody would ever be offered.
    const QJsonArray raw = QJsonDocument::fromJson(body).object().value(QStringLiteral("models")).toArray();
    QCOMPARE(entries->size(), raw.size());
    QStringList roles;
    for (const ModelEntry& e : *entries)
        roles << e.role;
    QCOMPARE(roles, (QStringList { modelManifest::imageTextRole(), modelManifest::imageSearchRole() }));

    // Every address on Hugging Face pinned to a commit, never to a branch, so the
    // bytes behind it cannot change under the published hash. And every hash is
    // the one ADR-0108 recorded from the download it measured.
    QFile adr(QStringLiteral(MOLE_SOURCE_ROOT
        "/docs/adr/0108-which-models-read-text-in-images-and-find-images-by-description.md"));
    QVERIFY(adr.open(QIODevice::ReadOnly));
    const QString record = QString::fromUtf8(adr.readAll());
    static const QRegularExpression pinned(QStringLiteral("^/[^/]+/[^/]+/resolve/[0-9a-f]{40}/"));
    for (const ModelEntry& e : *entries) {
        for (const ModelFile& f : e.files) {
            QVERIFY2(record.contains(f.sha256), qPrintable(f.name + QStringLiteral(" has a hash ADR-0108 does not")));
            for (const QUrl& source : f.sources) {
                if (source.host() == QLatin1String("huggingface.co")) {
                    QVERIFY2(pinned.match(source.path()).hasMatch(),
                        qPrintable(source.toString() + QStringLiteral(" is not pinned to a commit")));
                }
            }
        }
        // The family's files are named by its parameters, and each one named is
        // one the entry carries.
        for (auto it = e.parameters.constBegin(); it != e.parameters.constEnd(); ++it) {
            const QString value = it.value().toString();
            if (value.endsWith(QLatin1String(".onnx")) || value.endsWith(QLatin1String(".yml"))
                || value.endsWith(QLatin1String(".model"))) {
                QVERIFY2(e.file(value), qPrintable(e.revision + QStringLiteral(" names a file it lacks: ") + value));
            }
        }
    }
}

MOLE_TEST_MAIN(TestModelManifest)
#include "tst_ModelManifest.moc"
