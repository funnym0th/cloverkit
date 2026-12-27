#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"

#include <QString>

namespace hakchi::tasks {

// 100% read-only console backup & RAM-only recovery memboot workflows (1:1 with MembootTasks.cs)
class BackupTasks {
public:
    // Dumps original stock kernel from console's backup2 partition (hakchi getBackup2)
    static bool dumpStockKernel(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx);

    // Dumps save states from /var/saves as a .tar.gz archive (no reboot required)
    static bool dumpSaveStates(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx);

    // Boots into RAM-only recovery memboot via kexec detached-fallback (1:1 with MembootTasks.Memboot)
    static bool enterRecoveryMemboot(core::HakchiManager* mgr, core::TaskContext& ctx);

    // Dumps full 512 MiB NAND (or eMMC) image in recovery memboot (sntool sunxi_flash phy_read 0)
    static bool dumpFullNand(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx);

    // Dumps /newroot/var/lib user data partition as a .tar archive in recovery memboot
    static bool dumpUserPartition(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx);

    // Dumps system rootfs partition (.hsqs) in recovery memboot
    static bool dumpSystemPartition(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx);

private:
    static bool waitForShellCycle(core::HakchiManager* mgr,
                                  bool expectRecovery,
                                  int timeoutMs,
                                  core::TaskContext& ctx);
    static void uploadBytes(core::HakchiManager* mgr,
                            const std::vector<uint8_t>& data,
                            const QString& remotePath,
                            bool makeExec,
                            core::TaskContext& ctx);
};

} // namespace hakchi::tasks
