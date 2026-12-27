#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"

#include <QString>
#include <QStringList>

namespace hakchi::tasks {

// 1:1 with Hakchi2-CE ModTasks.cs
class ModTasks {
public:
    // Transfer one or more .hmod files/directories to /tmp/hmods and run `hakchi packs_install`
    static bool installHmods(core::HakchiManager* mgr,
                             const QStringList& hmodPaths,
                             core::TaskContext& ctx);

    // Run `hakchi pack_uninstall` for each module name
    static bool uninstallHmods(core::HakchiManager* mgr,
                               const QStringList& modNames,
                               core::TaskContext& ctx);
};

} // namespace hakchi::tasks
