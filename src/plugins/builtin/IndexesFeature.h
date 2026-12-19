#pragma once

#include "sdk/FeatureController.h"
#include "sdk/IFeature.h"
#include "sdk/PluginServices.h"

#include "core/automation/ScheduleRule.h"
#include "core/index/IndexDatabase.h"
#include "core/tasks/Task.h"

#include <QVariantList>

namespace mole {

class ImageModels;

/// Every index that exists, in one place.
///
/// An index is a claim about a tree that goes quietly out of date, and until
/// this tab existed the only place an indexed volume appeared in the whole
/// interface was a dropdown inside the search form, as "<label> (<n> entries)".
/// Not the tree it covers, not when it was last scanned, not what kind of scan
/// produced it, not whether anything is keeping it fresh -- so the freshness of
/// every search answered from an index was decided by something nobody could
/// look at.
///
/// The same argument as *Reports*, which exists because a series is only useful
/// if you can find it.
class IndexesController final : public FeatureController
{
    Q_OBJECT
    /// One entry per indexed volume, stalest first: the one worth looking at is
    /// the one that has not been scanned for longest.
    Q_PROPERTY(QVariantList volumes READ volumes NOTIFY volumesChanged)
    Q_PROPERTY(int volumeCount READ volumeCount NOTIFY volumesChanged)
    /// Entries across every index, which is what an index costs in one number.
    Q_PROPERTY(QString totalEntriesText READ totalEntriesText NOTIFY volumesChanged)
    /// How many are kept fresh by a schedule. The rest are as old as their last
    /// scan and no newer.
    Q_PROPERTY(int scheduledCount READ scheduledCount NOTIFY volumesChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    /// The models installed for reading images, each with its title, what it is
    /// for, its size on disk, and whether the list of models still offers it. See
    /// MOLE-479.
    Q_PROPERTY(QVariantList models READ models NOTIFY modelsChanged)

public:
    explicit IndexesController(PluginServices services, QObject* parent = nullptr);

    QVariantList volumes() const;
    int volumeCount() const;
    QString totalEntriesText() const;
    int scheduledCount() const;

    QString filter() const { return m_filter; }
    void setFilter(const QString& filter);

    /// Re-reads the index and the schedule store. Called when a scan finishes
    /// elsewhere, so the list is never older than the tab.
    Q_INVOKABLE void refresh();

    /// The intervals to offer. The same list the index dialog offers, so the two
    /// places cannot drift apart.
    Q_INVOKABLE QVariantList schedulePresets() const;

    /// Walks the tree again, repeating the kind of scan this volume records --
    /// not a poorer one. `full` keeps nothing and walks everything, which is what
    /// somebody reaches for when they suspect the index.
    ///
    /// Re-indexing a tree used to mean typing its path back into the *Index a
    /// folder* dialog from memory.
    Q_INVOKABLE bool rescan(qint64 volumeId, bool full = false);

    /// Puts this volume on a clock every `seconds`, or takes it off when
    /// `seconds <= 0`. What the volume's own scan was asked for is what the rule
    /// carries, so the nightly run repeats it.
    Q_INVOKABLE bool setSchedule(qint64 volumeId, qint64 seconds);

    /// Deletes the index. Nothing else: it holds nothing that is not already in
    /// your files, so this costs a rescan and no data at all -- which is the
    /// wording the confirmation uses, and the promise the guide already made
    /// about something no interface could actually do.
    Q_INVOKABLE bool forget(qint64 volumeId);

    /// Stops a scan running against this volume. The index is left exactly as it
    /// was, which the generation swap already guarantees.
    Q_INVOKABLE bool stopScan(qint64 volumeId);

    QVariantList models() const;
    /// Removes an installed model, and answers why not when it cannot be: a scan
    /// is using it. Empty means it is gone.
    Q_INVOKABLE QString removeModel(const QString& revision);

    QVariantMap saveState() const override;
    void restoreState(const QVariantMap& state) override;

signals:
    void volumesChanged();
    void filterChanged();
    void modelsChanged();

private:
    /// Emits volumesChanged() on the next turn of the event loop, never straight
    /// out of a slot QML called.
    ///
    /// It is the notify signal for the `volumes` property and the list's model binds
    /// to it, so emitting it re-enters the QML engine, rebuilds the delegates, and
    /// destroys whichever one called us -- while that delegate's own handler is still
    /// on the stack. See MOLE-265 for the crash that is, and Task::execute(), which
    /// queues finished() for the same reason.
    void announceVolumes();

    void rebuild();
    /// Follows a scan so the row it belongs to can show what it has covered, and
    /// rebuilds when it ends.
    void watch(Task* task);
    /// The scan running against `rootUri`, if one is.
    Task* scanOf(const QString& rootUri) const;
    /// The volume with this id, or nothing when the list has moved on.
    std::optional<IndexVolume> volumeWithId(qint64 volumeId) const;
    /// What a rescan of `volume` should ask for: what it records, or what the
    /// index dialog opens on when it records nothing.
    ScanOptions optionsFor(const IndexVolume& volume, bool full) const;
    /// The rule keeping `rootUri` fresh, if there is one. A volume's rule is the
    /// index job whose root matches, which is what the search form already looks
    /// for one uri at a time.
    std::optional<ScheduleRule> ruleFor(const QString& rootUri) const;

    PluginServices m_services;
    ImageModels* m_models = nullptr;
    QList<IndexVolume> m_volumes;
    QString m_filter;
};

class IndexesFeature final : public IFeature
{
public:
    explicit IndexesFeature(PluginServices services);

    QString id() const override { return QStringLiteral("core.indexes"); }
    QString title() const override { return QStringLiteral("Indexes"); }
    QString description() const override
    {
        return QStringLiteral("Every indexed tree: how old it is and what is in it");
    }
    QString iconText() const override { return QStringLiteral("⛁"); }
    QString icon() const override { return QStringLiteral("database"); }
    /// Beside Reports, which is the same idea for the other thing Mole keeps.
    int sortOrder() const override { return 43; }
    QUrl viewSource() const override;
    FeatureController* createController(QObject* parent) override;

private:
    PluginServices m_services;
};

} // namespace mole
