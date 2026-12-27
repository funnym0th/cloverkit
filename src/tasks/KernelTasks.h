#pragma once

#include "core/ConsoleTypes.h"
#include "core/HakchiManager.h"
#include "core/TaskRunner.h"

#include <QString>

namespace hakchi::tasks {

// 1:1 with Hakchi2-CE MembootTasks.cs + GrowTask.cs
class KernelTasks {
public:
    // Install / Repair (isReset = false) or Reset (isReset = true) Hakchi custom kernel & base hmods
    static bool installOrResetHakchi(core::HakchiManager* mgr, bool isReset, core::TaskContext& ctx);

    // Uninstall Hakchi (and optionally format user data partition for Factory Reset)
    // If backup2 is not on the console, stockKernelFallbackPath is used.
    static bool uninstallHakchi(core::HakchiManager* mgr,
                                const QString& stockKernelFallbackPath,
                                bool factoryReset,
                                core::TaskContext& ctx);

    // Flash Normal or SD-enabled U-Boot (`sntool sd disable` / `sntool sd enable`)
    static bool flashUboot(core::HakchiManager* mgr, core::UbootType type, core::TaskContext& ctx);

    // Restore / Flash User Data Partition (.tar archive or raw ext4 partition image) in recovery memboot
    static bool flashUserPartition(core::HakchiManager* mgr,
                                   const QString& archiveOrImgPath,
                                   core::TaskContext& ctx);

    // Flash an original or custom kernel image (.img with ANDROID! header) in recovery memboot
    static bool flashKernelImage(core::HakchiManager* mgr,
                                 const QString& kernelImgPath,
                                 core::TaskContext& ctx);

    // Flash system rootfs partition (.hsqs) in recovery memboot
    static bool flashSystemPartition(core::HakchiManager* mgr,
                                     const QString& hsqsPath,
                                     core::TaskContext& ctx);

    // Format user data partition (mkfs.ext4 -F) in recovery memboot
    static bool formatUserDataPartition(core::HakchiManager* mgr, core::TaskContext& ctx);

    // Exposed for unit testing: validates tar structure and ensures at least one regular file/symlink
    static bool validateTarArchive(const QByteArray& tarBytes);

private:
    static bool ensureRecoveryMemboot(core::HakchiManager* mgr, core::TaskContext& ctx);
    static bool transferBaseHmods(core::HakchiManager* mgr, core::TaskContext& ctx);
    static bool transferHakchiHmod(core::HakchiManager* mgr, core::TaskContext& ctx);
    static bool bootHakchi(core::HakchiManager* mgr, core::TaskContext& ctx);
};

} // namespace hakchi::tasks
