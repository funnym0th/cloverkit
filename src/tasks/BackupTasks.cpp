#include "tasks/BackupTasks.h"

#include <QCryptographicHash>
#include <QFile>
#include <QThread>
#include <chrono>

namespace hakchi::tasks {

void BackupTasks::uploadBytes(core::HakchiManager* mgr,
                              const std::vector<uint8_t>& data,
                              const QString& remotePath,
                              bool makeExec,
                              core::TaskContext& ctx) {
    QByteArray ba(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
    const QString escapedPath = core::escapeShellArg(remotePath);
    QString cmd = QStringLiteral("cat > %1").arg(escapedPath);
    if (makeExec) {
        cmd += QStringLiteral(" && chmod +x %1").arg(escapedPath);
    }
    mgr->shell()->execute(
        cmd, ba, nullptr, nullptr, 0, true,
        [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); });
}

bool BackupTasks::waitForShellCycle(core::HakchiManager* mgr,
                                    bool expectRecovery,
                                    int timeoutMs,
                                    core::TaskContext& ctx) {
    ctx.setStatus(QStringLiteral("Waiting for console to reboot into %1...")
                      .arg(expectRecovery ? QStringLiteral("recovery") : QStringLiteral("normal mode")));
    ctx.setProgress(0, 0);

    const auto start = std::chrono::steady_clock::now();

    // First wait briefly for the existing shell to drop
    while (mgr->shell()->isOnline()) {
        if (ctx.isCancelled()) return false;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - start)
                           .count();
        if (elapsed > 15000) {
            break;
        }
        QThread::msleep(200);
    }

    // Now wait for the new shell connection & expected state
    while (true) {
        if (ctx.isCancelled()) return false;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - start)
                           .count();
        if (elapsed > timeoutMs) {
            ctx.log(QStringLiteral("Timed out waiting for console SSH shell to reconnect."));
            return false;
        }

        const auto state = mgr->info().state;
        if (expectRecovery && state == core::ConnectionState::RecoveryMemboot) {
            return true;
        }
        if (!expectRecovery && state == core::ConnectionState::Online) {
            return true;
        }
        QThread::msleep(250);
    }
}

bool BackupTasks::enterRecoveryMemboot(core::HakchiManager* mgr, core::TaskContext& ctx) {
    if (mgr->info().state == core::ConnectionState::RecoveryMemboot) {
        ctx.log(QStringLiteral("Console is already in Recovery / Minimal Memboot mode."));
        return true;
    }

    if (!mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console must be connected over SSH (or membooted via FEL) first."));
        return false;
    }

    // Ensure supplemental assets (hakchi.hmod, detached-fallback) are present
    if (!mgr->assets().hasHakchiHmod() || !mgr->assets().hasDetachedFallback()) {
        ctx.setStatus(QStringLiteral("Downloading supplemental Hakchi assets..."));
        if (!mgr->assets().downloadMissingSupplementalAssets([&ctx](const QString& m) { ctx.log(m); })) {
            ctx.log(QStringLiteral("Failed to download required assets (hakchi.hmod / detached-fallback)."));
            return false;
        }
    }

    ctx.setStatus(QStringLiteral("Preparing RAM-only kexec recovery memboot..."));
    auto kexecBin = mgr->assets().loadKexecStatic();
    auto detachedFallback = mgr->assets().loadDetachedFallback();
    auto hmod = mgr->assets().loadHakchiHmod();
    auto bootImg = core::HakchiAssets::extractMembootImage(hmod);

    ctx.log(QStringLiteral("Stopping console UI and uploading kexec recovery tools to /tmp/kexec/..."));
    mgr->shell()->executeSimple(QStringLiteral("uistop"), 2000, false);
    mgr->shell()->executeSimple(QStringLiteral("mkdir -p /tmp/kexec/"), 2000, true);

    uploadBytes(mgr, kexecBin, QStringLiteral("/tmp/kexec/kexec"), true, ctx);
    uploadBytes(mgr, detachedFallback, QStringLiteral("/tmp/kexec/detached-fallback"), true, ctx);

    ctx.setStatus(QStringLiteral("Uploading recovery boot.img to console RAM..."));
    uploadBytes(mgr, bootImg, QStringLiteral("/tmp/kexec/boot.img"), false, ctx);

    ctx.setStatus(QStringLiteral("Triggering RAM-only recovery memboot..."));
    try {
        mgr->shell()->executeSimple(
            QStringLiteral("cd /tmp/kexec/; /bin/sh /tmp/kexec/detached-fallback recovery /tmp/kexec/boot.img"),
            200, false);
    } catch (...) {
        // Expected: connection drops immediately on kexec
    }

    if (!waitForShellCycle(mgr, true, 120000, ctx)) {
        return false;
    }

    ctx.log(QStringLiteral("Console is now in Recovery / Minimal Memboot mode."));
    mgr->showSplashScreen();
    return true;
}

bool BackupTasks::dumpStockKernel(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx) {
    if (!mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    bool enteredRecovery = false;
    ctx.setStatus(QStringLiteral("Checking for stock kernel backup..."));

    // Check if hakchi haveBackup2 works directly in current mode
    bool hasBackupDirect = (mgr->shell()->execute(QStringLiteral("hakchi haveBackup2")) == 0);
    if (!hasBackupDirect && mgr->info().state != core::ConnectionState::RecoveryMemboot) {
        ctx.log(QStringLiteral("Entering RAM-only recovery memboot to read backup2..."));
        if (!enterRecoveryMemboot(mgr, ctx)) {
            return false;
        }
        enteredRecovery = true;
    }

    ctx.setStatus(QStringLiteral("Dumping stock kernel..."));
    ctx.setProgress(0, 0);

    QFile outFile(destPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ctx.log(QStringLiteral("Failed to open output file: %1").arg(destPath));
        return false;
    }

    QCryptographicHash md5(QCryptographicHash::Md5);
    int64_t totalBytes = 0;
    QByteArray headerSample;

    auto rebootFromRecovery = [&]() {
        if (!enteredRecovery) return;
        ctx.log(QStringLiteral("Rebooting console back to normal mode..."));
        try {
            mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
        } catch (...) {
        }
        QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    };

    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            QStringLiteral("hakchi getBackup2"),
            {},
            [&](const char* data, size_t len) -> bool {
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                    return false;
                }
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
                md5.addData(QByteArrayView(data, static_cast<qsizetype>(len)));
#else
                md5.addData(data, static_cast<qsizetype>(len));
#endif
                if (headerSample.size() < 64) {
                    headerSample.append(data, static_cast<qsizetype>(std::min<size_t>(len, 64 - headerSample.size())));
                }
                totalBytes += static_cast<int64_t>(len);
                ctx.setProgress(totalBytes, 0);
                return true;
            },
            nullptr,
            0,
            false,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.close();
        QFile::remove(destPath);
        rebootFromRecovery();
        throw;
    }

    outFile.close();
    rebootFromRecovery();

    if (rc != 0 || totalBytes == 0) {
        QFile::remove(destPath);
        ctx.log(QStringLiteral("Stock kernel backup (backup2) was not found on this console."));
        return false;
    }

    QString hashHex = QString::fromLatin1(md5.result().toHex());
    bool validHeader = headerSample.startsWith("ANDROID!");
    ctx.log(QStringLiteral("Saved stock kernel to %1 (%2 bytes, MD5: %3, valid ANDROID! header: %4)")
                .arg(destPath)
                .arg(totalBytes)
                .arg(hashHex)
                .arg(validHeader ? QStringLiteral("YES") : QStringLiteral("NO")));
    return validHeader;
}

bool BackupTasks::dumpSaveStates(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx) {
    if (!mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    ctx.setStatus(QStringLiteral("Backing up save states..."));

    QFile outFile(destPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ctx.log(QStringLiteral("Failed to open output file: %1").arg(destPath));
        return false;
    }

    int64_t writtenBytes = 0;
    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            QStringLiteral(R"sh(saves="$(readlink -f /var/saves 2>/dev/null)"; [ -d "$saves" ] || exit 1; tar -czC "$saves" .)sh"),
            {},
            [&](const char* data, size_t len) -> bool {
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                    return false;
                }
                writtenBytes += static_cast<int64_t>(len);
                ctx.setProgress(writtenBytes, 0);
                return true;
            },
            nullptr,
            0,
            true,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.close();
        QFile::remove(destPath);
        throw;
    }

    outFile.close();
    if (rc != 0) {
        QFile::remove(destPath);
        return false;
    }

    ctx.log(QStringLiteral("Saved save states archive to %1 (%2 bytes)").arg(destPath).arg(writtenBytes));
    return true;
}

bool BackupTasks::dumpFullNand(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx) {
    QFile outFile(destPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ctx.log(QStringLiteral("Failed to open output file: %1").arg(destPath));
        return false;
    }

    if (!enterRecoveryMemboot(mgr, ctx)) {
        outFile.close();
        QFile::remove(destPath);
        return false;
    }

    auto rebootToNormal = [&]() {
        ctx.log(QStringLiteral("Rebooting console back to normal mode..."));
        try {
            mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
        } catch (...) {
        }
        QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    };

    const bool hasNand =
        (mgr->shell()->executeSimple(QStringLiteral("[ -b /dev/nanda ] && echo 1 || echo 0"), 2000, false)
         == QStringLiteral("1"));
    const bool hasMmc =
        (mgr->shell()->executeSimple(QStringLiteral("[ -b /dev/mmcblk0 ] && echo 1 || echo 0"), 2000, false)
         == QStringLiteral("1"));

    int64_t totalSize = 536870912LL; // 512 MiB default for NES/SNES Classic NAND
    QString dumpCmd;

    if (hasNand) {
        mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 5000, true);
        dumpCmd = QStringLiteral("sntool sunxi_flash phy_read 0");
    } else if (hasMmc) {
        totalSize = mgr->shell()->executeSimple(QStringLiteral("blockdev --getsize64 /dev/mmcblk0"), 2000, true).toLongLong();
        dumpCmd = QStringLiteral("dd if=/dev/mmcblk0 bs=1M");
    } else {
        outFile.close();
        QFile::remove(destPath);
        rebootToNormal();
        ctx.log(QStringLiteral("Neither /dev/nanda nor /dev/mmcblk0 found on console."));
        return false;
    }

    ctx.setStatus(QStringLiteral("Dumping full NAND (%1 MB)...").arg(totalSize / (1024 * 1024)));
    ctx.setProgress(0, totalSize);

    int64_t writtenBytes = 0;
    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            dumpCmd,
            {},
            [&](const char* data, size_t len) -> bool {
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                    return false;
                }
                writtenBytes += static_cast<int64_t>(len);
                ctx.setProgress(writtenBytes, totalSize);
                return true;
            },
            nullptr,
            0,
            true,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.close();
        QFile::remove(destPath);
        rebootToNormal();
        throw;
    }

    outFile.close();
    rebootToNormal();

    if (rc != 0) {
        QFile::remove(destPath);
        return false;
    }

    ctx.log(QStringLiteral("Full NAND dump saved to %1 (%2 bytes)").arg(destPath).arg(writtenBytes));
    return true;
}

bool BackupTasks::dumpUserPartition(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx) {
    QFile outFile(destPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ctx.log(QStringLiteral("Failed to open output file: %1").arg(destPath));
        return false;
    }

    if (!enterRecoveryMemboot(mgr, ctx)) {
        outFile.close();
        QFile::remove(destPath);
        return false;
    }

    auto rebootToNormal = [&]() {
        ctx.log(QStringLiteral("Rebooting console back to normal mode..."));
        try {
            mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
        } catch (...) {
        }
        QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    };

    ctx.setStatus(QStringLiteral("Mounting user data partition..."));
    mgr->shell()->execute(QStringLiteral("hakchi mount_base"), {}, nullptr, nullptr, 5000, true);
    int64_t estSize = mgr->shell()->executeSimple(
        QStringLiteral(R"sh(df -k | grep /newroot/var/lib | head -n 1 | awk '{print $3 * 1024}')sh"),
        3000, false).toLongLong();

    ctx.setStatus(QStringLiteral("Backing up user data..."));
    ctx.setProgress(0, estSize);

    int64_t writtenBytes = 0;
    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            QStringLiteral("tar -cC /newroot/var/lib/ ."),
            {},
            [&](const char* data, size_t len) -> bool {
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                    return false;
                }
                writtenBytes += static_cast<int64_t>(len);
                ctx.setProgress(writtenBytes, estSize);
                return true;
            },
            nullptr,
            0,
            true,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.close();
        QFile::remove(destPath);
        rebootToNormal();
        throw;
    }

    outFile.close();
    rebootToNormal();

    if (rc != 0) {
        QFile::remove(destPath);
        return false;
    }

    ctx.log(QStringLiteral("User partition backup saved to %1 (%2 bytes)").arg(destPath).arg(writtenBytes));
    return true;
}

bool BackupTasks::dumpSystemPartition(core::HakchiManager* mgr, const QString& destPath, core::TaskContext& ctx) {
    QFile outFile(destPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ctx.log(QStringLiteral("Failed to open output file: %1").arg(destPath));
        return false;
    }

    if (!enterRecoveryMemboot(mgr, ctx)) {
        outFile.close();
        QFile::remove(destPath);
        return false;
    }

    auto rebootToNormal = [&]() {
        ctx.log(QStringLiteral("Rebooting console back to normal mode..."));
        try {
            mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
        } catch (...) {
        }
        QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    };

    auto nandInfo = mgr->queryNandInfo();
    QString sysDev;
    for (const auto& p : nandInfo.partitions) {
        if (p.label == QStringLiteral("rootfs") || p.device == QStringLiteral("nandb")) {
            sysDev = QStringLiteral("/dev/%1").arg(p.device);
            break;
        }
    }
    if (sysDev.isEmpty()) {
        outFile.close();
        QFile::remove(destPath);
        rebootToNormal();
        ctx.log(QStringLiteral("Could not locate system rootfs partition on console."));
        return false;
    }

    mgr->shell()->executeSimple(QStringLiteral("hakchi umount_base"), 10000, false);
    const QString escapedSysDev = core::escapeShellArg(sysDev);
    const qint64 partSize = mgr->shell()->executeSimple(
        QStringLiteral("blockdev --getsize64 %1").arg(escapedSysDev), 5000, false).trimmed().toLongLong();

    ctx.setStatus(QStringLiteral("Dumping system partition..."));
    int64_t writtenBytes = 0;
    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            QStringLiteral("dd if=%1 bs=128K").arg(escapedSysDev),
            {},
            [&](const char* data, size_t len) -> bool {
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                    return false;
                }
                writtenBytes += static_cast<int64_t>(len);
                ctx.setProgress(writtenBytes, partSize > 0 ? partSize : 0);
                return true;
            },
            nullptr,
            0,
            false,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.close();
        QFile::remove(destPath);
        rebootToNormal();
        throw;
    }

    outFile.close();
    rebootToNormal();

    if (rc != 0 || writtenBytes == 0) {
        QFile::remove(destPath);
        return false;
    }

    ctx.log(QStringLiteral("System partition saved to %1 (%2 bytes).").arg(destPath).arg(writtenBytes));
    return true;
}

} // namespace hakchi::tasks
