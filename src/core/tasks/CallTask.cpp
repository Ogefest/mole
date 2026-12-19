#include "core/tasks/CallTask.h"

namespace mole {

CallTask::CallTask(QString title, FileSystemPtr drive, Call call, QObject* parent)
    : Task(std::move(title), parent)
    , m_drive(std::move(drive))
    , m_call(std::move(call))
{
    setBackground(true);
    if (m_drive)
        noteRunsOn(m_drive);
}

void CallTask::run()
{
    if (m_call)
        m_call(cancelToken());
}

} // namespace mole
