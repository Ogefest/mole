#include "ui/ModelCatalog.h"

#include "core/diagnostics/Diagnostics.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>

namespace mole {

QUrl ModelCatalog::defaultManifestUrl()
{
    const QByteArray elsewhere = qgetenv("MOLE_MODEL_MANIFEST");
    if (!elsewhere.isEmpty())
        return QUrl(QString::fromLocal8Bit(elsewhere));
    // Raw, not the API: see UpdateCheck::defaultManifestUrl(), whose reasons
    // hold unchanged. This file can move only by a release, which is why it is
    // the only address about models a binary carries -- everything else is in it.
    return QUrl(QStringLiteral("https://raw.githubusercontent.com/Ogefest/mole/main/models.json"));
}

ModelCatalog::ModelCatalog(QString directory, QObject* parent)
    : QObject(parent)
    , m_directory(std::move(directory))
    , m_manifest(defaultManifestUrl())
{
    loadCopy();
}

ModelCatalog::~ModelCatalog() = default;

void ModelCatalog::setManifestUrl(QUrl url)
{
    m_manifest = std::move(url);
}

void ModelCatalog::setTimeout(int milliseconds)
{
    m_timeout = milliseconds;
}

QString ModelCatalog::copyPath() const
{
    return QDir(m_directory).filePath(QStringLiteral("models.json"));
}

QString ModelCatalog::statePath() const
{
    // Beside the copy rather than in the preferences: the ETag describes these
    // bytes, and a copy deleted by hand must not leave behind a tag that makes
    // the server answer "nothing changed" about a file that is not there.
    return QDir(m_directory).filePath(QStringLiteral("models.state.json"));
}

std::optional<ModelEntry> ModelCatalog::offeredFor(const QString& role) const
{
    for (const ModelEntry& entry : m_offered) {
        if (entry.role == role)
            return entry;
    }
    return std::nullopt;
}

void ModelCatalog::loadCopy()
{
    QFile copy(copyPath());
    if (!copy.open(QIODevice::ReadOnly))
        return;
    if (!adopt(copy.readAll())) {
        qCDebug(modelLog) << "the kept copy of the model list is not one this build reads";
        return;
    }
    QFile state(statePath());
    if (state.open(QIODevice::ReadOnly)) {
        const QJsonObject object = QJsonDocument::fromJson(state.readAll()).object();
        m_etag = object.value(QStringLiteral("etag")).toString();
        m_checkedAt = QDateTime::fromString(object.value(QStringLiteral("checked")).toString(), Qt::ISODate);
    }
    if (!m_checkedAt.isValid())
        m_checkedAt = QFileInfo(copy).lastModified();
}

bool ModelCatalog::adopt(const QByteArray& body)
{
    ++m_parses;
    std::optional<QList<ModelEntry>> entries = modelManifest::parse(body);
    if (!entries)
        return false;
    m_offered = std::move(*entries);
    m_hasCopy = true;
    return true;
}

void ModelCatalog::saveState() const
{
    QSaveFile state(statePath());
    if (!state.open(QIODevice::WriteOnly))
        return;
    state.write(QJsonDocument(QJsonObject {
                                  { QStringLiteral("etag"), m_etag },
                                  { QStringLiteral("checked"), m_checkedAt.toString(Qt::ISODate) },
                              })
            .toJson());
    state.commit();
}

bool ModelCatalog::refresh()
{
    if (m_inFlight)
        return false;
    if (!m_network)
        m_network = new QNetworkAccessManager(this);

    QNetworkRequest request(m_manifest);
    request.setTransferTimeout(m_timeout);
    // Nothing that identifies anybody: the same request UpdateCheck makes.
    request.setRawHeader("Accept-Language", "en");
    request.setRawHeader("User-Agent", "Mole");
    // Only with a copy to fall back on: a 304 means "what you have", which is
    // nothing at all when there is no copy.
    if (m_hasCopy && !m_etag.isEmpty())
        request.setRawHeader("If-None-Match", m_etag.toLatin1());

    m_inFlight = m_network->get(request);
    connect(m_inFlight, &QNetworkReply::finished, this, [this, reply = m_inFlight] { handle(reply); });
    qCDebug(modelLog) << "asking" << m_manifest.toString() << "which models there are";
    return true;
}

void ModelCatalog::handle(QNetworkReply* reply)
{
    reply->deleteLater();
    m_inFlight = nullptr;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (status == 304 && m_hasCopy) {
        // Still true, and not read again: the copy in force is these bytes.
        qCDebug(modelLog) << "the model list has not changed";
        m_checkedAt = QDateTime::currentDateTime();
        saveState();
        emit finished();
        return;
    }

    if (reply->error() != QNetworkReply::NoError || status != 200) {
        qCDebug(modelLog) << "no model list worth having:" << status << reply->errorString();
        emit finished();
        return;
    }

    const QByteArray body = reply->readAll();
    // A body that is not a manifest of this format leaves the copy as it was --
    // a truncated one most of all, since it is the likeliest and the one that
    // would otherwise replace a good list with nothing.
    const QList<ModelEntry> before = m_offered;
    if (!adopt(body)) {
        emit finished();
        return;
    }

    QDir().mkpath(m_directory);
    QSaveFile copy(copyPath());
    if (copy.open(QIODevice::WriteOnly) && copy.write(body) == body.size() && copy.commit()) {
        m_etag = QString::fromLatin1(reply->rawHeader("ETag"));
        m_checkedAt = QDateTime::currentDateTime();
        saveState();
    } else {
        qCWarning(modelLog) << "the model list could not be kept at" << copyPath();
    }

    qCDebug(modelLog) << "the model list offers" << m_offered.size() << "model(s)";
    bool same = before.size() == m_offered.size();
    for (qsizetype i = 0; same && i < before.size(); ++i)
        same = before.at(i).revision == m_offered.at(i).revision;
    if (!same)
        emit changed();
    emit finished();
}

} // namespace mole
