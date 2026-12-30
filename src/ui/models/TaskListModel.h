#pragma once

#include "core/tasks/TaskManager.h"

#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QTimer>

namespace mole {

/// One half of the task list: what has not finished, or what has.
///
/// Two models rather than one list with rows hidden in the view, which would
/// leave gaps and have the view count what it was showing. Running work is in the
/// order it was asked for, so a row stays put while somebody reaches for it;
/// finished work is newest first, because what just ended is what somebody looks
/// for. See MOLE-556.
class TaskHalfModel : public QSortFilterProxyModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum class Half { Running, Finished };

    TaskHalfModel(Half half, QAbstractItemModel* tasks, QObject* parent = nullptr);

    int count() const { return rowCount(); }

signals:
    void countChanged();

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;

private:
    const Half m_half;
};

/// Background work, visible. Every scan, listing and search shows up here so
/// nothing the application does behind the user's back is actually hidden.
class TaskListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int activeCount READ activeCount NOTIFY activeCountChanged)
    /// The two halves the open strip shows, one at a time.
    Q_PROPERTY(mole::TaskHalfModel* running READ running CONSTANT)
    Q_PROPERTY(mole::TaskHalfModel* finished READ finished CONSTANT)
    /// How many tasks have failed since somebody last looked at the finished ones.
    Q_PROPERTY(int unseenFailures READ unseenFailures NOTIFY unseenFailuresChanged)

public:
    /// What is happening right now, for the collapsed strip. Without it the
    /// only sign of background work was a count, which reads as decoration
    /// rather than as something in progress.
    Q_PROPERTY(QString activeTitle READ activeTitle NOTIFY activeSummaryChanged)
    Q_PROPERTY(QString activeStatus READ activeStatus NOTIFY activeSummaryChanged)
    Q_PROPERTY(int activeProgress READ activeProgress NOTIFY activeSummaryChanged)
    /// Finished tasks still in the list, i.e. what "Clear finished" would drop.
    Q_PROPERTY(int finishedCount READ finishedCount NOTIFY activeSummaryChanged)
    Q_PROPERTY(QString activeElapsedText READ activeElapsedText NOTIFY activeSummaryChanged)
    Q_PROPERTY(QString activeRateText READ activeRateText NOTIFY activeSummaryChanged)
    /// How long is left on the running task, or empty when it cannot be known --
    /// no byte total, or a rate that has not settled yet.
    Q_PROPERTY(QString activeTimeLeftText READ activeTimeLeftText NOTIFY activeSummaryChanged)

    enum Role {
        TitleRole = Qt::UserRole + 1,
        StateRole,
        StateTextRole,
        ProgressRole,
        StatusTextRole,
        IsFinishedRole,
        /// Whether it ended badly, for the view that marks those.
        HasFailedRole,
        CanCancelRole,
        /// When it started and how long it has been going, so a long copy can
        /// be watched rather than guessed at.
        StartedAtTextRole,
        ElapsedTextRole,
        /// Everything the task chose to publish, as {label, text} for the view
        /// to lay out. The strip knows nothing about what any of them mean.
        MetricsRole,
        /// What cancelTask() takes. An id and not a row, because a row means a
        /// different task in each of the lists there are.
        TaskIdRole,
        /// Which one it was to end, counting up: what puts the finished ones in
        /// order. 0 while it has not.
        EndedAsRole,
    };

    explicit TaskListModel(TaskManager* tasks, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int activeCount() const;

    TaskHalfModel* running() const { return m_running; }
    TaskHalfModel* finished() const { return m_finished; }
    int unseenFailures() const { return static_cast<int>(m_unseenFailures.size()); }

    /// Stops the task whose TaskIdRole is `id`; nothing when there is none.
    Q_INVOKABLE void cancelTask(const QString& id);
    /// Stops everything this list shows, and only that. The housekeeping and the
    /// crowds it leaves out are not stopped by a button under a list they are not
    /// in; TaskManager::cancelAll() is the one that stops those too.
    Q_INVOKABLE void cancelAll();
    Q_INVOKABLE void clearFinished();
    /// The finished ones are in front of somebody, failures included.
    Q_INVOKABLE void markFailuresSeen();

    /// Ticks while anything is running, so elapsed times count up on their own.
    QString activeTitle() const;
    QString activeStatus() const;
    int activeProgress() const;
    int finishedCount() const;
    QString activeElapsedText() const;
    QString activeRateText() const;
    QString activeTimeLeftText() const;

signals:
    void countChanged();
    void activeCountChanged();
    void activeSummaryChanged();
    void unseenFailuresChanged();

private:
    /// The task the strip should be talking about: the first one still running.
    Task* firstRunning() const;

    void onTaskAppended(Task* task);
    void reload();
    /// Gives a finished task its place among the finished ones.
    void noteEnded(const Task* task);
    void emitRowChanged(const Task* task);

    TaskManager* m_tasks = nullptr;
    QList<Task*> m_rows;
    TaskHalfModel* m_running = nullptr;
    TaskHalfModel* m_finished = nullptr;
    /// The order tasks ended in, by id. Counted here rather than read off the
    /// clock, which cannot tell two ends of the same millisecond apart and can be
    /// set back between one and the next.
    QHash<QString, qint64> m_endedAs;
    qint64 m_ends = 0;
    /// The ids of failed tasks nobody has looked at yet.
    QSet<QString> m_unseenFailures;
    /// Elapsed time changes with the clock and nothing else, so something has
    /// to say so. Runs only while there is work in flight.
    QTimer* m_clock = nullptr;
};

} // namespace mole
