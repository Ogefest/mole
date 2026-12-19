#pragma once

#include "plugins/network/CurlTransport.h"
#include "plugins/network/S3Listing.h"
#include "plugins/network/S3Signer.h"

#include "core/vfs/IFileSystem.h"
#include "core/vfs/IFileSystemFactory.h"

#include <memory>

namespace mole {

/// What an S3 drive is configured with.
///
/// The endpoint and the addressing style are ordinary fields rather than a
/// variant per provider, and that is the whole reason one engine serves AWS,
/// Backblaze B2, MinIO, Ceph, Wasabi and R2 alike -- see ADR-0011.
struct S3Settings
{
    QString accessKeyId;
    QString secretAccessKey;
    QString region = QStringLiteral("us-east-1");
    /// Host only, no scheme: "s3.us-east-005.backblazeb2.com". Empty means AWS,
    /// derived from the region.
    QString endpoint;
    QString bucket;
    /// What the user asked for: put the bucket in the path rather than in the host
    /// name. Required by MinIO and most Ceph installs; AWS and B2 accept either.
    /// Ask usesPathStyle() for what will actually happen.
    bool pathStyleAddressing = false;
    bool useHttps = true;
    bool verifyTls = true;
    /// Key prefix this drive is rooted at, without a trailing slash.
    QString prefix;

    /// Whether the bucket goes in the path. True when it was asked for, and also
    /// whenever the bucket name could not go in the host name even if we tried.
    bool usesPathStyle() const;

    /// Whether this bucket name can be a single host label.
    ///
    /// A wildcard certificate covers exactly one label, so a bucket with a dot in
    /// its name -- "my.backups" -- cannot be addressed through the host: TLS
    /// verification fails with "no alternative certificate subject name matches
    /// target host name". That reads like a broken server rather than like a name
    /// that was never going to work, so it is not left to be discovered.
    bool bucketFitsInHostName() const;

    /// The host requests go to, once the addressing style is applied.
    QString hostName() const;
    /// "s3.<region>.amazonaws.com" when no endpoint was given.
    QString resolvedEndpoint() const;
};

/// An S3-compatible object store as a drive.
///
/// S3 has no directories, so they are the usual convention: a zero-byte object
/// whose key ends in "/". A prefix that merely has keys under it is treated as a
/// directory too, because that is what a bucket written by anything else looks
/// like -- but only the marker is created, so what Mole writes is what the AWS
/// console would write.
class S3FileSystem final : public IFileSystem
{
public:
    S3FileSystem(QString scheme, S3Settings settings);

    QString scheme() const override { return m_scheme; }
    VfsCapabilities capabilities() const override;

    Result<FileEntryList> list(const VfsUri& dir, const CancelToken& cancel) override;
    Result<FileEntry> stat(const VfsUri& target) override;

    Result<void> makeDirectory(const VfsUri& target) override;
    Result<void> remove(const VfsUri& target, bool recursive, const CancelToken& cancel = {}) override;
    Result<void> rename(const VfsUri& from, const VfsUri& to, const CancelToken& cancel = {}) override;

    Result<std::unique_ptr<QIODevice>> openRead(
        const VfsUri& target, qint64 expectedSize = -1, const CancelToken& cancel = {}) override;
    Result<std::unique_ptr<QIODevice>> openWrite(
        const VfsUri& target, qint64 expectedSize = -1, const CancelToken& cancel = {}) override;

    /// Uploads begun and never finished, which S3 keeps -- and charges for --
    /// until somebody says otherwise. See DriveLeftover.
    Result<QList<DriveLeftover>> leftovers(
        std::chrono::seconds olderThan, const CancelToken& cancel) override;
    Result<void> discardLeftover(const DriveLeftover& leftover) override;

    /// What this drive can do that another could not: hand out a link to one
    /// object that works for a while without an account. Offered on an object
    /// and not on a folder, and only where there is a key to sign with.
    FileActionList actionsFor(const VfsUri& target, const FileEntry& entry) override;
    Result<FileActionOutcome> invoke(
        const QString& id, const VfsUri& target, const CancelToken& cancel) override;

    Result<QStringList> entriesWithActions(const VfsUri& dir, const CancelToken& cancel) override;

    /// True, and it means it: a uri naming a version is read with that version
    /// id, so every read goes through the ordinary path.
    bool understandsVersions() const override { return true; }

    /// The id of the action above. Namespaced like every other, and public so a
    /// test can name it without spelling the string twice.
    static QString linkActionId() { return QStringLiteral("org.mole.s3.link"); }
    /// Earlier states of an object, where the container keeps them.
    static QString versionsActionId() { return QStringLiteral("org.mole.s3.versions"); }
    /// How long a link is good for. Long enough to send to somebody, short
    /// enough that a link left in a chat window stops working.
    static std::chrono::seconds linkLifetime() { return std::chrono::minutes(15); }

protected:
    /// Whether *this container* keeps earlier objects. A per-container fact and
    /// not a per-service one, asked once and held for the life of the mount --
    /// and asked rather than recorded, because a stored "no" would go on being
    /// wrong for ever after somebody switched it on. See ADR-0076.
    Result<QStringList> askWhatIsOffered(const VfsUri& target, const CancelToken& cancel) override;

private:
    /// Every state of every key under `prefix`, in as many pages as it takes.
    /// `delimited` stops at one level, the way a listing does.
    Result<QList<net::S3Version>> versionsUnder(
        const QString& prefix, bool delimited, const CancelToken& cancel);

    /// One signed request, described before it is sent.
    struct Call
    {
        QByteArray method = "GET";
        /// Object key, without a leading slash. Empty addresses the bucket.
        QString key;
        QList<QPair<QString, QString>> query;
        net::HeaderList headers;
        QIODevice* body = nullptr;
        qint64 bodySize = 0;
        /// A range past the start was asked for, so only a 206 is the file. See
        /// CurlPool::Lease::expectPartialContent().
        bool partialOnly = false;
    };

    net::Response send(const Call& call, const CancelToken& cancel, QIODevice* sink = nullptr);

    /// One span of a ranged read, with the ETag the read began on attached.
    ///
    /// The unit StreamingDownload asks for. `validator` empty means the store
    /// gave no ETag, and then nothing is checked -- see MOLE-370.
    VfsError fetchSpan(const QString& key, const QString& versionId, const QByteArray& validator,
        const QString& what, QIODevice& sink, qint64 offset, qint64 span, const CancelToken& cancel);
    /// The signable form of a GET for `key`, without sending anything: the host,
    /// the path and the timestamp, which is everything a presigned url needs.
    net::SignableRequest readRequestFor(const QString& key, const QDateTime& at) const;

    // ---- multipart upload ------------------------------------------------
    //
    // How an object larger than one request gets there. It is also the only way
    // to send an object without knowing its length first: each part is a request
    // of its own, so only one part has to be measured and signed at a time, and
    // the local cost of writing a hundred-gigabyte object is one part.

    /// Starts one, and returns the id every later request has to carry.
    Result<QString> beginMultipart(const QString& key);
    /// Sends one part, and returns the tag the server gives it -- completing the
    /// upload means handing all of them back in order.
    Result<QByteArray> uploadPart(const QString& key, const QString& uploadId, int partNumber,
        QIODevice& body, qint64 size, const CancelToken& cancel = CancelToken());
    /// Assembles the parts into the object.
    Result<void> completeMultipart(
        const QString& key, const QString& uploadId, const QList<QByteArray>& tags);
    /// Throws away an upload that cannot be finished. Best effort: it is
    /// housekeeping, and the failure that led here is the one worth reporting.
    /// Without it the parts sit in the bucket being charged for.
    void abandonMultipart(const QString& key, const QString& uploadId);
    /// Every unfinished upload under this drive's prefix, a page at a time.
    Result<QList<net::S3Upload>> listUnfinishedUploads(const CancelToken& cancel);
    /// The VFS error for a finished call, preferring the server's own words.
    VfsError errorFor(const net::Response& response, const QString& what) const;

    /// Object key for a uri, with the drive's prefix applied.
    QString keyFor(const VfsUri& uri) const;
    /// The drive's prefix as a key, without leading or trailing separators.
    /// Empty for a drive rooted at the bucket.
    QString rootKey() const;
    /// The other direction: a key back to the path a reader would recognise,
    /// with the drive's prefix taken off again.
    QString keyToPath(const QString& key) const;
    /// Lists one page under `prefix`, with or without a delimiter.
    Result<net::S3ListPage> listPage(
        const QString& prefix, bool delimited, const QString& token, int maxKeys, const CancelToken& cancel);
    /// Every key under a prefix, following the continuation tokens.
    Result<QList<net::S3Object>> allKeysUnder(const QString& prefix, const CancelToken& cancel);

    Result<void> putObject(
        const QString& key, QIODevice* body, qint64 size, const CancelToken& cancel = CancelToken());
    /// Copies one object to another key.
    ///
    /// `size` is what the source is known to hold, or -1 when it is not known.
    /// It decides *how*: a single PUT carrying x-amz-copy-source is refused by
    /// S3, B2 and MinIO alike above 5 GB, so anything at or over that is copied
    /// part by part instead. Passing -1 for something large is therefore a
    /// rename that fails, which is why every caller that has just listed or
    /// stat()ed the source passes what it was told. See MOLE-347.
    ///
    /// `cancel` is asked between the parts of a copy too large for one request,
    /// and each part is sent with it; a stopped copy abandons its upload, so
    /// nothing is left at `toKey`. The single request is sent whole: stopping it
    /// part way could leave the copy made and reported as not. See MOLE-527.
    Result<void> copyObject(const QString& fromKey, const QString& toKey, qint64 size = -1,
        const CancelToken& cancel = CancelToken());
    /// The above, for a source too big for one request: begin an upload, copy a
    /// range into each part, complete it.
    Result<void> copyObjectInParts(
        const QString& fromKey, const QString& toKey, qint64 size, const CancelToken& cancel);
    /// One UploadPartCopy: bytes `first` to `last` of `fromKey`, as part
    /// `partNumber` of the upload `toKey` has open. Answers with its ETag.
    Result<QByteArray> copyPart(const QString& fromKey, const QString& toKey, const QString& uploadId,
        int partNumber, qint64 first, qint64 last, const CancelToken& cancel);
    /// The value x-amz-copy-source takes to name `key` in this bucket.
    QByteArray copySourceFor(const QString& key) const;
    Result<void> deleteObject(const QString& key, const CancelToken& cancel = CancelToken());
    /// True when a key exists exactly as given.
    bool objectExists(const QString& key);

    QString m_scheme;
    S3Settings m_settings;
    net::SigningIdentity m_identity;
    std::unique_ptr<net::CurlPool> m_pool;
};

class S3FileSystemFactory final : public IFileSystemFactory
{
public:
    QString scheme() const override { return QStringLiteral("s3"); }
    QString displayName() const override { return QStringLiteral("S3 (AWS, Backblaze B2, MinIO, ...)"); }
    QString iconName() const override { return QStringLiteral("\U00002601"); }

    QList<ConnectionField> connectionFields() const override;
    FileSystemPtr create(const QVariantMap& config, QString* errorOut) override;

    static S3Settings settingsFrom(const QVariantMap& config);
};

} // namespace mole
