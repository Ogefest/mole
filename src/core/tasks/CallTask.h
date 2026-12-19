#pragma once

#include "core/tasks/Task.h"
#include "core/vfs/IFileSystem.h"

#include <functional>

namespace mole {

/// One call to a drive, run as a task and nothing more.
///
/// For the small questions that used to go to QtConcurrent::run -- where a link
/// points, whether an archive lists -- and so went round the task manager: no
/// lane, no cancellation, no quit grace. A drive that had stopped answering
/// pinned a thread of Qt's global pool per question, and that pool is waited for
/// at exit with no bound, which is the hang kQuitGraceMs exists to prevent. As a
/// task the call runs on its drive's lane, sees the task's own token and is cut
/// loose with everything else at quit. See MOLE-535.
///
/// In the background, as such questions always were: no row in the strip and
/// no line in the log. What it found is the caller's to keep -- `call` writes it
/// wherever the caller can read it from finished().
class CallTask final : public Task
{
    Q_OBJECT

public:
    using Call = std::function<void(const CancelToken& cancel)>;

    /// `drive` is the lane the call runs on and is held for as long as the task;
    /// null is allowed, for a call that touches no drive.
    CallTask(QString title, FileSystemPtr drive, Call call, QObject* parent = nullptr);

protected:
    void run() override;

private:
    FileSystemPtr m_drive;
    Call m_call;
};

} // namespace mole
