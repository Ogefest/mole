#pragma once

#include "core/tasks/Task.h"
#include "core/vfs/IFileSystem.h"

#include <QList>
#include <QStringList>

#include <optional>

namespace mole {

/// Packs files and folders into a new archive, in the background.
///
/// Both ends go through IFileSystem, so packing a selection on a remote drive is
/// the same code as packing one on local disk. It writes a new archive and never
/// touches an existing one -- see docs/adr/0007-writing-archives.md.
class CompressTask final : public Task
{
    Q_OBJECT

public:
    /// What the archive is. Zip first because it is the one anyone can open
    /// anywhere. `Xz` is a bare xz stream with no container, which is why it holds
    /// exactly one file and nothing else -- see takesOneFileOnly().
    enum class Format { Zip, TarGz, TarXz, SevenZip, Xz };

    /// The names as the interface offers them, in the order it offers them.
    static QStringList formatNames();
    /// Zip for a name this does not know, which is right for the form: its
    /// picker only ever hands back a name it offered, and zip is the one anyone
    /// can open anywhere.
    static Format formatFromName(const QString& name);
    /// The same, refusing a name that is not one of them.
    ///
    /// On a command line `--format tar.bz2` is a typo, and answering it by
    /// writing a zip called `x.tar.bz2` is a file nobody can open by its name.
    /// See MOLE-391.
    static std::optional<Format> formatIfKnown(const QString& name);
    /// The suffix a chosen format wants, so a name can be completed for the user.
    static QString suffixFor(Format format);
    /// Only zip carries a password: a tar has no notion of one and gzip and xz
    /// encrypt nothing. Asked rather than assumed, so the interface never offers a
    /// box that would be quietly ignored.
    static bool formatSupportsPassword(Format format);
    /// True for a format with no container to put a second thing in: a bare `.xz`
    /// is one compressed stream, so it can carry one file and not a folder. Asked
    /// rather than discovered halfway through writing.
    static bool takesOneFileOnly(Format format);
    /// The same name with the suffix this format wants. Keeps the base -- including
    /// any dots in it -- because changing the kind must not throw away a name
    /// somebody typed.
    static QString nameWithSuffix(const QString& name, Format format);

    struct Request
    {
        FileSystemPtr sourceFileSystem;
        FileSystemPtr targetFileSystem;
        /// Files and folders to pack. Folders are packed with what is inside them.
        QList<VfsUri> sources;
        /// The archive to write. Must not already exist.
        VfsUri target;
        Format format = Format::Zip;
        /// Delete the sources once the archive is written, for "I want the archive
        /// and not the files". Only ever after a complete success -- see
        /// removeSources() for the three cases where it declines.
        bool removeSourcesWhenDone = false;
        /// Empty for an archive anyone can open. Set, the contents are encrypted --
        /// AES-256 for zip, and refused outright for a format that cannot carry it,
        /// because writing something unencrypted when a password was asked for is
        /// the worst possible answer.
        QString passphrase;
    };

    explicit CompressTask(Request request, QObject* parent = nullptr);

    int packedCount() const { return m_packed; }
    /// Sources deleted afterwards, empty unless that was asked for.
    const QList<VfsUri>& removedSources() const { return m_removed; }
    /// One human-readable line per entry that could not be read.
    const QStringList& failures() const { return m_failures; }

protected:
    void run() override;

private:
    /// Everything to write, in the order it will be written, with the name it will
    /// have inside the archive.
    struct Item
    {
        VfsUri source;
        QString archivePath;
        bool isDirectory = false;
        /// A symbolic link, stored as one: its text, and nothing read through
        /// it. See MOLE-523.
        bool isLink = false;
        QString linkTarget;
        qint64 size = 0;
        /// What goes into the entry's header, taken from the listing that found
        /// the item. Invalid or empty where the drive does not say -- run() has an
        /// answer for that which is not zero. See MOLE-438.
        QDateTime modified;
        QString permissions;
    };

    static Item itemFor(const FileEntry& entry, const VfsUri& source, const QString& archivePath);
    /// "rwxr-xr-x" as a mode, or -1 for a string that is not nine such letters.
    static int modeFromPermissions(const QString& permissions);

    bool plan(QList<Item>& items);
    /// Adds what was found to the plan: a file or a folder as itself, a link
    /// as a link, and a pipe, socket or device -- or a link nobody can read --
    /// as a failure by name. See MOLE-523.
    void admit(const FileEntry& entry, const VfsUri& source, const QString& archivePath, QList<Item>& items);
    /// Deletes the sources after a successful write. Declines -- and says so in the
    /// status -- when anything failed to be read, and never touches a source that
    /// contains the archive itself.
    void removeSources();
    /// Removes a partly written archive. An archive that exists is one that
    /// finished; anything else would be mistaken for a good one.
    void discardPartialArchive();

    Request m_request;
    int m_packed = 0;
    QStringList m_failures;
    QList<VfsUri> m_removed;
};

} // namespace mole
