#include "core/vision/ModelManifest.h"

#include "core/diagnostics/Diagnostics.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace mole {

qint64 ModelEntry::totalSize() const
{
    qint64 total = 0;
    for (const ModelFile& f : files)
        total += f.size;
    return total;
}

const ModelFile* ModelEntry::file(const QString& name) const
{
    for (const ModelFile& f : files) {
        if (f.name == name)
            return &f;
    }
    return nullptr;
}

QJsonObject ModelEntry::toJson() const
{
    QJsonArray list;
    for (const ModelFile& f : files) {
        QJsonArray sources;
        for (const QUrl& source : f.sources)
            sources.append(source.toString());
        list.append(QJsonObject {
            { QStringLiteral("name"), f.name },
            { QStringLiteral("size"), f.size },
            { QStringLiteral("sha256"), f.sha256 },
            { QStringLiteral("sources"), sources },
        });
    }
    return QJsonObject {
        { QStringLiteral("role"), role },
        { QStringLiteral("family"), family },
        { QStringLiteral("revision"), revision },
        { QStringLiteral("title"), title },
        { QStringLiteral("licence"), licence },
        { QStringLiteral("licenceUrl"), licenceUrl.toString() },
        { QStringLiteral("homepage"), homepage.toString() },
        { QStringLiteral("files"), list },
        { QStringLiteral("parameters"), parameters },
    };
}

std::optional<ModelEntry> ModelEntry::fromJson(const QJsonObject& object, Sources sources)
{
    ModelEntry entry;
    entry.role = object.value(QStringLiteral("role")).toString();
    entry.family = object.value(QStringLiteral("family")).toString();
    entry.revision = object.value(QStringLiteral("revision")).toString();
    entry.title = object.value(QStringLiteral("title")).toString();
    entry.licence = object.value(QStringLiteral("licence")).toString();
    entry.licenceUrl = QUrl(object.value(QStringLiteral("licenceUrl")).toString());
    entry.homepage = QUrl(object.value(QStringLiteral("homepage")).toString());
    entry.parameters = object.value(QStringLiteral("parameters")).toObject();

    if (entry.role != modelManifest::imageTextRole() && entry.role != modelManifest::imageSearchRole()) {
        qCDebug(modelLog) << "a model for a role this build does not ask for:" << entry.role;
        return std::nullopt;
    }
    if (!modelManifest::knownFamilies().contains(entry.family)) {
        qCDebug(modelLog) << "a model of a family this build cannot drive:" << entry.family;
        return std::nullopt;
    }
    if (!modelManifest::isPlainName(entry.revision) || entry.title.isEmpty()) {
        qCDebug(modelLog) << "a model with no usable revision or title:" << entry.revision;
        return std::nullopt;
    }

    static const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
    QSet<QString> names;
    const QJsonArray files = object.value(QStringLiteral("files")).toArray();
    for (const QJsonValue& value : files) {
        const QJsonObject one = value.toObject();
        ModelFile file;
        file.name = one.value(QStringLiteral("name")).toString();
        file.size = one.value(QStringLiteral("size")).toInteger(-1);
        file.sha256 = one.value(QStringLiteral("sha256")).toString();
        for (const QJsonValue& source : one.value(QStringLiteral("sources")).toArray()) {
            const QUrl url(source.toString());
            // HTTPS only: the hash would catch a changed byte, but a manifest is
            // also a promise about who the bytes come from.
            if (url.isValid() && url.scheme() == QLatin1String("https") && !url.host().isEmpty())
                file.sources.append(url);
        }
        if (!modelManifest::isPlainName(file.name) || names.contains(file.name) || file.size <= 0
            || !sha256.match(file.sha256).hasMatch() || (sources == Sources::Required && file.sources.isEmpty())) {
            qCDebug(modelLog) << "model" << entry.revision << "has a file this build cannot fetch:" << file.name;
            return std::nullopt;
        }
        names.insert(file.name);
        entry.files.append(file);
    }
    if (entry.files.isEmpty()) {
        qCDebug(modelLog) << "model" << entry.revision << "names no files";
        return std::nullopt;
    }
    return entry;
}

namespace modelManifest {

    QString imageTextRole()
    {
        return QStringLiteral("image-text");
    }

    QString imageSearchRole()
    {
        return QStringLiteral("image-search");
    }

    QStringList knownFamilies()
    {
        // The two ADR-0108 chose. A third is code in src/modules/vision and a line
        // here, and it needs a release; a new model of one of these does not.
        return { QStringLiteral("ppocr"), QStringLiteral("siglip2") };
    }

    bool isPlainName(const QString& name)
    {
        static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_-][A-Za-z0-9._-]*$"));
        return plain.match(name).hasMatch() && !name.contains(QStringLiteral(".."));
    }

    std::optional<QList<ModelEntry>> parse(const QByteArray& body)
    {
        QJsonParseError error {};
        const QJsonDocument document = QJsonDocument::fromJson(body, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) {
            qCDebug(modelLog) << "the model list is not a document:" << error.errorString();
            return std::nullopt;
        }
        const QJsonObject manifest = document.object();
        const int format = manifest.value(QStringLiteral("format")).toInt(-1);
        if (format != knownFormat) {
            qCDebug(modelLog) << "the model list is format" << format << "and this build reads" << knownFormat;
            return std::nullopt;
        }

        QList<ModelEntry> entries;
        QSet<QString> roles;
        for (const QJsonValue& value : manifest.value(QStringLiteral("models")).toArray()) {
            std::optional<ModelEntry> entry = ModelEntry::fromJson(value.toObject());
            if (!entry)
                continue;
            // One live entry per role: the file says which is offered, and an
            // application offering two models for one job would be asking
            // somebody to choose between things they cannot tell apart.
            if (roles.contains(entry->role)) {
                qCDebug(modelLog) << "a second model for" << entry->role << "is ignored:" << entry->revision;
                continue;
            }
            roles.insert(entry->role);
            entries.append(*entry);
        }
        return entries;
    }

} // namespace modelManifest

} // namespace mole
