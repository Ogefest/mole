#include "ui/ModelDownloadTask.h"

#include "core/diagnostics/Diagnostics.h"
#include "core/vision/ModelStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTimer>

namespace mole {
namespace {

    /// How long a source may send nothing before it counts as failed. Not a
    /// bound on the whole download, which over a poor connection is long and
    /// fine; a bound on silence.
    constexpr int kSilenceMs = 60000;

    QString megabytes(qint64 bytes)
    {
        return TaskMetric::format(double(bytes), TaskMetric::Kind::Bytes);
    }

    /// The volume holding `directory`, asked through the nearest part of the
    /// path that exists -- the models directory is made by the first download.
    qint64 bytesFreeAt(const QString& directory)
    {
        QFileInfo here(directory);
        while (!here.exists() && here.absoluteFilePath() != here.absolutePath())
            here = QFileInfo(here.absolutePath());
        return QStorageInfo(here.absoluteFilePath()).bytesAvailable();
    }

} // namespace

qint64 ModelDownloadTask::marginFor(qint64 total)
{
    // A twentieth, and never less than 64 MiB: the index, the session log and
    // everything else on that volume have to go on fitting once this has.
    return qMax<qint64>(64LL * 1024 * 1024, total / 20);
}

ModelDownloadTask::ModelDownloadTask(ModelEntry entry, QString modelsDirectory, QObject* parent)
    : Task(QStringLiteral("Download %1").arg(entry.title), parent)
    , m_entry(std::move(entry))
    , m_directory(std::move(modelsDirectory))
{
}

bool ModelDownloadTask::sourceAllowed(const QUrl& url) const
{
    if (url.scheme() == QLatin1String("https") && !url.host().isEmpty())
        return true;
    return m_seams.allowLoopbackHttp && url.scheme() == QLatin1String("http")
        && url.host() == QLatin1String("127.0.0.1");
}

QString ModelDownloadTask::fetch(const ModelFile& file, const QUrl& source, const QString& path, qint64 doneBefore)
{
    // What is already there: a download cancelled or cut short earlier, by this
    // source or another -- every source serves the same bytes, which is what the
    // hash is for, so any of them may continue it.
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 have = 0;
    {
        QFile existing(path);
        if (existing.exists() && existing.size() > file.size)
            existing.remove();
        if (existing.exists() && existing.open(QIODevice::ReadOnly)) {
            hash.addData(&existing);
            have = existing.size();
        }
    }
    if (have == file.size) {
        if (QString::fromLatin1(hash.result().toHex()) == file.sha256)
            return {};
        QFile::remove(path);
        hash.reset();
        have = 0;
    }

    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Append))
        return QStringLiteral("%1 could not be written").arg(path);

    QNetworkAccessManager network;
    QNetworkRequest request(source);
    // Followed, because Hugging Face sends every file on to its CDN, and never
    // from HTTPS down to HTTP.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(kSilenceMs);
    // Nothing that identifies anybody: the request UpdateCheck makes.
    request.setRawHeader("User-Agent", "Mole");
    request.setRawHeader("Accept-Language", "en");
    if (have > 0)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(have) + "-");
    const qint64 resumedFrom = have;

    QNetworkReply* reply = network.get(request);
    QString why;
    bool decided = false;
    const auto decide = [&] {
        decided = true;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!sourceAllowed(reply->url())) {
            why = QStringLiteral("it redirected to %1, which is not HTTPS").arg(reply->url().toString());
        } else if (status == 206 && resumedFrom > 0) {
            // Continued, but only from exactly where this stopped: a range from
            // anywhere else would splice two halves of different files.
            const QByteArray range = reply->rawHeader("Content-Range");
            const QByteArray expected = "bytes " + QByteArray::number(resumedFrom) + "-";
            if (!range.startsWith(expected))
                why = QStringLiteral("it resumed from somewhere else (%1)").arg(QString::fromLatin1(range));
        } else if (status == 200) {
            if (have > 0) {
                // A source that cannot resume answers with the whole file, and
                // the whole file is what gets written.
                qCInfo(modelLog).noquote() << source.toString() << "does not resume; starting" << file.name
                                           << "again";
                out.resize(0);
                hash.reset();
                have = 0;
                setBytesDone(doneBefore);
            }
        } else {
            why = QStringLiteral("it answered %1").arg(status);
        }
        if (!why.isEmpty())
            reply->abort();
    };
    const auto take = [&] {
        if (!decided)
            decide();
        if (!why.isEmpty())
            return;
        const QByteArray chunk = reply->readAll();
        if (have + chunk.size() > file.size) {
            why = QStringLiteral("it sent more than the %1 bytes the file has").arg(file.size);
            reply->abort();
            return;
        }
        if (out.write(chunk) != chunk.size()) {
            why = QStringLiteral("%1 could not be written").arg(path);
            reply->abort();
            return;
        }
        hash.addData(chunk);
        have += chunk.size();
        setBytesDone(doneBefore + have);
    };

    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, take);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    // The cancel is a flag on another thread; this loop asks it.
    QTimer poll;
    poll.setInterval(int(kDrainIntervalMs));
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (isCancelRequested())
            reply->abort();
    });
    poll.start();
    if (!reply->isFinished())
        loop.exec();
    if (reply->bytesAvailable() > 0 && why.isEmpty())
        take();
    // The last buffer reaches the disk here, and nothing used to read whether it
    // did: a volume that filled as the final kilobytes arrived left the file
    // short while the hash in memory matched, and the model was recorded as
    // installed. A failure is the same "could not be written" as any other,
    // and keeps the partial for the next attempt. See MOLE-537.
    const bool flushed = out.flush();
    out.close();
    if (why.isEmpty() && (!flushed || out.error() != QFileDevice::NoError))
        why = QStringLiteral("%1 could not be written: %2").arg(path, out.errorString());
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError error = reply->error();
    const QString errorText = reply->errorString();
    delete reply;

    if (isCancelRequested())
        return QStringLiteral("cancelled");
    if (!why.isEmpty())
        return why;
    if (!decided && status != 200 && status != 206)
        return status > 0 ? QStringLiteral("it answered %1").arg(status) : errorText;
    if (error != QNetworkReply::NoError && have < file.size)
        return errorText;
    // Kept: a body that stopped short is the start of the file, and the next
    // source, or the next attempt, continues it.
    if (have < file.size)
        return QStringLiteral("the body stopped at %1 of %2 bytes").arg(have).arg(file.size);
    if (QString::fromLatin1(hash.result().toHex()) != file.sha256) {
        // Not kept: somewhere in it is a byte that is wrong, and nobody can say
        // where.
        QFile::remove(path);
        return QStringLiteral("its bytes do not match the published SHA-256");
    }
    return {};
}

void ModelDownloadTask::run()
{
    const ModelStore store(m_directory);
    const QString partial = store.partialDirectory(m_entry.revision);
    const QString target = store.installDirectory(m_entry.revision);
    const qint64 total = m_entry.totalSize();
    setByteTotal(total);

    // What is still to come, against the room there is -- before the first
    // request, so a full disk costs nobody a download.
    qint64 have = 0;
    for (const ModelFile& f : m_entry.files)
        have += qMin(f.size, QFileInfo(QDir(partial).filePath(f.name)).size());
    const qint64 needed = total - have + marginFor(total);
    const qint64 free = m_seams.freeSpace ? m_seams.freeSpace(m_directory) : bytesFreeAt(m_directory);
    if (free >= 0 && free < needed) {
        fail(VfsError::make(VfsError::IoError,
            QStringLiteral("Not enough space for %1: it needs %2 and %3 is free on the drive holding %4")
                .arg(m_entry.title, megabytes(needed), megabytes(free), m_directory)));
        return;
    }
    if (!QDir().mkpath(partial)) {
        fail(VfsError::make(VfsError::IoError, QStringLiteral("Could not create %1").arg(partial)));
        return;
    }

    qint64 doneBefore = 0;
    for (const ModelFile& file : m_entry.files) {
        const QString path = QDir(partial).filePath(file.name);
        setStatusText(file.name);
        QString lastWhy;
        bool whole = false;
        for (const QUrl& source : file.sources) {
            if (!sourceAllowed(source)) {
                lastWhy = QStringLiteral("%1 is not HTTPS").arg(source.toString());
                qCInfo(modelLog).noquote() << "not trying" << source.toString() << "for" << file.name
                                           << "-- it is not HTTPS";
                continue;
            }
            const QString why = fetch(file, source, path, doneBefore);
            if (isCancelRequested()) {
                fail(VfsError::make(VfsError::Cancelled, QStringLiteral("Cancelled")));
                return;
            }
            if (why.isEmpty()) {
                whole = true;
                break;
            }
            lastWhy = why;
            qCInfo(modelLog).noquote() << file.name << "from" << source.toString() << "failed:" << why;
        }
        if (!whole) {
            fail(VfsError::make(VfsError::NetworkError,
                QStringLiteral("Could not download %1 of %2: every source was tried, and the last %3")
                    .arg(file.name, m_entry.title, lastWhy)));
            return;
        }
        doneBefore += file.size;
        setBytesDone(doneBefore);
    }

    if (m_seams.beforeInstall && !m_seams.beforeInstall()) {
        fail(VfsError::make(VfsError::Unknown, QStringLiteral("Stopped before %1 was installed").arg(m_entry.title)));
        return;
    }

    // Whatever is at the target and is not a finished install -- a rename from
    // a crash that never got its entry.json -- is not a model and is replaced.
    if (QFileInfo(target).exists()) {
        if (QFile::exists(QDir(target).filePath(QStringLiteral("entry.json")))) {
            QDir(partial).removeRecursively();
            setStatusText(QStringLiteral("Already installed"));
            return;
        }
        QDir(target).removeRecursively();
    }
    if (!QDir().rename(partial, target)) {
        fail(VfsError::make(VfsError::IoError, QStringLiteral("Could not move %1 into place").arg(m_entry.title)));
        return;
    }
    // Last, because its presence is what makes the directory a model.
    QSaveFile entry(QDir(target).filePath(QStringLiteral("entry.json")));
    if (!entry.open(QIODevice::WriteOnly) || entry.write(QJsonDocument(m_entry.toJson()).toJson()) < 0
        || !entry.commit()) {
        fail(VfsError::make(VfsError::IoError, QStringLiteral("Could not record %1 as installed").arg(m_entry.title)));
        return;
    }
    qCInfo(modelLog).noquote() << "installed model" << m_entry.revision << "in" << target;
    setStatusText(QStringLiteral("Installed, %1").arg(megabytes(total)));
}

} // namespace mole
