#include "core/vision/ModelStore.h"

#include "core/diagnostics/Diagnostics.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>

#include <algorithm>

namespace mole {
namespace {

    /// Which installed models are in use, by their directory, across every
    /// ModelStore in the process.
    QMutex& holdsMutex()
    {
        static QMutex mutex;
        return mutex;
    }

    QHash<QString, int>& holds()
    {
        static QHash<QString, int> counts;
        return counts;
    }

    qint64 sizeOf(const QString& directory)
    {
        qint64 total = 0;
        QDirIterator it(directory, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            total += it.fileInfo().size();
        }
        return total;
    }

} // namespace

QString ModelStore::defaultDirectory()
{
    // Elsewhere for a test or a second profile, the way MOLE_INDEX_PATH moves
    // the index.
    const QByteArray elsewhere = qgetenv("MOLE_MODELS_PATH");
    if (!elsewhere.isEmpty())
        return QString::fromLocal8Bit(elsewhere);
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("models"));
}

ModelStore::ModelStore(QString directory)
    : m_directory(QDir::cleanPath(std::move(directory)))
{
}

QString ModelStore::installDirectory(const QString& revision) const
{
    return QDir(m_directory).filePath(revision);
}

QString ModelStore::partialDirectory(const QString& revision) const
{
    return QDir(m_directory).filePath(revision + QStringLiteral(".partial"));
}

QList<InstalledModel> ModelStore::installed() const
{
    QList<InstalledModel> out;
    const QDir root(m_directory);
    for (const QFileInfo& info : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (info.fileName().endsWith(QLatin1String(".partial")))
            continue;
        QFile file(QDir(info.absoluteFilePath()).filePath(QStringLiteral("entry.json")));
        if (!file.open(QIODevice::ReadOnly))
            continue; // never finished installing: not a model
        std::optional<ModelEntry> entry
            = ModelEntry::fromJson(QJsonDocument::fromJson(file.readAll()).object(), ModelEntry::Sources::Ignored);
        if (!entry || entry->revision != info.fileName()) {
            qCDebug(modelLog) << "not a model this build can use:" << info.absoluteFilePath();
            continue;
        }
        // Every file it names, at the size it names. A file deleted or cut short
        // by hand is a model that cannot be opened, and offering it to a scan
        // would turn a fact about the disk into a fault in the scan.
        bool whole = true;
        for (const ModelFile& f : entry->files)
            whole = whole && QFileInfo(QDir(info.absoluteFilePath()).filePath(f.name)).size() == f.size;
        if (!whole) {
            qCDebug(modelLog) << "a model with files missing or cut short:" << info.absoluteFilePath();
            continue;
        }
        InstalledModel model;
        model.entry = *entry;
        model.directory = info.absoluteFilePath();
        model.sizeOnDisk = sizeOf(model.directory);
        model.installedAt = QFileInfo(file).lastModified();
        out.append(model);
    }
    return out;
}

std::optional<InstalledModel> ModelStore::forRole(const QString& role) const
{
    std::optional<InstalledModel> best;
    for (const InstalledModel& model : installed()) {
        if (model.entry.role != role)
            continue;
        if (!best || model.installedAt > best->installedAt)
            best = model;
    }
    return best;
}

Result<void> ModelStore::remove(const QString& revision)
{
    if (!modelManifest::isPlainName(revision))
        return Result<void>::failure(VfsError::NotFound, QStringLiteral("No installed model %1").arg(revision));
    const QString directory = installDirectory(revision);
    if (!QFileInfo(directory).isDir())
        return Result<void>::failure(VfsError::NotFound, QStringLiteral("No installed model %1").arg(revision));

    // Checked and removed under the lock that taking a hold also takes, so a
    // scan cannot start using the model between the question and the deletion.
    QMutexLocker lock(&holdsMutex());
    if (holds().value(directory) > 0) {
        return Result<void>::failure(VfsError::AccessDenied,
            QStringLiteral("%1 is being used by a scan that is running; remove it once the scan is done")
                .arg(revision));
    }
    // The entry first: from that moment it is not a model, whatever the rest of
    // the deletion manages.
    QFile::remove(QDir(directory).filePath(QStringLiteral("entry.json")));
    if (!QDir(directory).removeRecursively())
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Could not delete %1").arg(directory));
    qCInfo(modelLog).noquote() << "removed model" << revision;
    return {};
}

ModelStore::Hold ModelStore::hold(const QString& revision) const
{
    const QString key = installDirectory(revision);
    QMutexLocker lock(&holdsMutex());
    ++holds()[key];
    return Hold(key);
}

bool ModelStore::isHeld(const QString& revision) const
{
    QMutexLocker lock(&holdsMutex());
    return holds().value(installDirectory(revision)) > 0;
}

ModelStore::Hold::Hold(QString key)
    : m_key(std::move(key))
{
}

ModelStore::Hold::Hold(Hold&& other) noexcept
    : m_key(std::exchange(other.m_key, QString()))
{
}

ModelStore::Hold& ModelStore::Hold::operator=(Hold&& other) noexcept
{
    if (this != &other) {
        release();
        m_key = std::exchange(other.m_key, QString());
    }
    return *this;
}

ModelStore::Hold::~Hold()
{
    release();
}

void ModelStore::Hold::release()
{
    if (m_key.isEmpty())
        return;
    QMutexLocker lock(&holdsMutex());
    if (--holds()[m_key] <= 0)
        holds().remove(m_key);
    m_key.clear();
}

} // namespace mole
