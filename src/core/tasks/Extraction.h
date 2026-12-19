#pragma once

#include "core/tasks/TransferTask.h"
#include "core/vfs/IFileSystem.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

namespace mole {

/// Unpacking an archive into a folder, which is a copy and nothing else.
///
/// **There is no extraction code here, on purpose.** An archive is a mounted
/// drive (ArchiveFileSystem), and copying out of a drive is TransferTask -- the
/// same one `F5` runs. So an extraction inherits links written as links, special
/// files refused by name, the destination's name rules, a path that climbs out
/// of the archive refused, background running, the jobs list and cancelling,
/// without a second implementation of any of them. What is here is the part the
/// copy cannot know: what to call the folder, and how to hand it several
/// archives as one job. See MOLE-507.
namespace extraction {

    /// The folder an archive unpacks into by default: its name with the suffixes
    /// that say it is an archive taken off, as many as there are --
    /// `photos.tar.gz` is `photos`, `notes.txt.gz` is `notes.txt`, and
    /// `backup.2026.zip` keeps its year. `suffixes` are the ones something can
    /// mount, without the dot. A name that is nothing but a suffix keeps it, so
    /// there is always something to call the folder.
    QString folderNameFor(const QString& archiveFileName, const QStringList& suffixes);

    /// `wanted`, or the first of `wanted (2)`, `wanted (3)`… that `taken` says is
    /// free. An unpacking never merges silently into a folder that was already
    /// there; a destination somebody chose themselves is a different matter and
    /// goes through the copy's own collision handling instead.
    QString freeName(const QString& wanted, const std::function<bool(const QString&)>& taken);

    /// One archive to unpack: the root of its mount, the drive that reads it,
    /// and the name of the folder it arrives as.
    struct Item
    {
        VfsUri root;
        FileSystemPtr archive;
        QString folderName;
        /// The archive's own file name, for the job's title.
        QString archiveName;
    };

    /// Everything the one job needs.
    struct Request
    {
        QList<Item> items;
        FileSystemPtr targetFileSystem;
        /// The folder every item's own folder is made in.
        VfsUri targetDirectory;
        TransferTask::Conflict onConflict = TransferTask::Conflict::Fail;
    };

    /// The copy that unpacks them: every archive's root as a source, each one
    /// arriving under its own folder name. Several archives are one job, read
    /// through one drive that hands each uri to the archive it names. Null when
    /// there is nothing to unpack.
    TransferTask* makeTask(const Request& request);

} // namespace extraction
} // namespace mole
