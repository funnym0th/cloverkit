#include "tasks/KernelTasks.h"
#include "fel/FelProtocol.h"
#include "games/TarBuilder.h"
#include "tasks/BackupTasks.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QThread>
#include <chrono>
#include <cstring>

namespace hakchi::tasks {

bool KernelTasks::validateTarArchive(const QByteArray& tarBytes) {
    if (tarBytes.size() < 512) return false;
    const auto* base = reinterpret_cast<const uint8_t*>(tarBytes.constData());
    const size_t total = static_cast<size_t>(tarBytes.size());
    size_t offset = 0;
    bool sawFileOrLink = false;

    while (offset + 512 <= total) {
        const uint8_t* hdr = base + offset;
        bool allZero = true;
        for (size_t i = 0; i < 512; ++i) {
            if (hdr[i] != 0) {
                allZero = false;
                break;
            }
        }
        if (allZero) {
            return sawFileOrLink;
        }

        const uint8_t typeFlag = hdr[156];
        std::string sizeStr(reinterpret_cast<const char*>(hdr + 124),
                            strnlen(reinterpret_cast<const char*>(hdr + 124), 12));
        uint64_t fileSize = 0;
        bool sawOctal = false;
        for (char c : sizeStr) {
            if (c >= '0' && c <= '7') {
                fileSize = (fileSize << 3) | static_cast<uint64_t>(c - '0');
                sawOctal = true;
            } else if (c != ' ' && c != '\0') {
                return false;
            }
        }
        if (!sawOctal) return false;

        offset += 512;
        if (fileSize > total - offset) {
            return false; // Truncated entry
        }
        if (typeFlag == '0' || typeFlag == '\0' || typeFlag == '1' || typeFlag == '2') {
            sawFileOrLink = true;
        }

        const uint64_t padded = (fileSize + 511u) & ~511ull;
        if (padded > total - offset) {
            return false; // Truncated block padding
        }
        offset += static_cast<size_t>(padded);
    }
    return sawFileOrLink;
}

bool KernelTasks::ensureRecoveryMemboot(core::HakchiManager* mgr, core::TaskContext& ctx) {
    if (mgr->info().state == core::ConnectionState::RecoveryMemboot) {
        return true;
    }

    if (mgr->shell()->isOnline()) {
        return BackupTasks::enterRecoveryMemboot(mgr, ctx);
    }

    if (mgr->info().state == core::ConnectionState::FelDetected || fel::FelDevice::deviceExists()) {
        ctx.setStatus(QStringLiteral("Booting recovery kernel into RAM via FEL..."));
        if (!mgr->membootViaFel()) {
            return false;
        }
        ctx.setStatus(QStringLiteral("Waiting for recovery mode..."));
        const auto start = std::chrono::steady_clock::now();
        while (mgr->info().state != core::ConnectionState::RecoveryMemboot) {
            if (ctx.isCancelled()) return false;
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - start)
                               .count();
            if (elapsed > 120000) {
                ctx.log(QStringLiteral("Timed out waiting for recovery mode after FEL boot."));
                return false;
            }
            QThread::msleep(250);
        }
        mgr->showSplashScreen();
        return true;
    }

    ctx.log(QStringLiteral("Console must be connected over SSH or in FEL mode."));
    return false;
}

bool KernelTasks::transferBaseHmods(core::HakchiManager* mgr, core::TaskContext& ctx) {
    ctx.setStatus(QStringLiteral("Transferring base modules..."));
    mgr->shell()->execute(QStringLiteral("mkdir -p /hakchi/transfer"), {}, nullptr, nullptr, 3000, true);

    const QString hmodsRoot = mgr->assets().resolveAssetPath(QStringLiteral("mods/hmods"));
    if (hmodsRoot.isEmpty() || !QDir(hmodsRoot).exists()) {
        ctx.log(QStringLiteral("Base hmods directory not found; skipping optional base hmods."));
        return true;
    }

    games::TarBuilder tar;
    int fileCount = 0;
    QDir rootDir(hmodsRoot);
    const QStringList subdirs = rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& sub : subdirs) {
        if (!sub.endsWith(QStringLiteral(".hmod")) || sub == QStringLiteral("hakchi.hmod")) {
            continue;
        }
        QDirIterator it(rootDir.filePath(sub), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QString fPath = it.next();
            QString rel = QStringLiteral("./") + rootDir.relativeFilePath(fPath);
            tar.addFileFromDisk(rel, fPath);
            ++fileCount;
        }
    }

    if (fileCount == 0) return true;

    QByteArray payload = tar.finish();
    mgr->shell()->executeStream(
        QStringLiteral("tar -xC /hakchi/transfer"),
        payload,
        nullptr, nullptr, 0, true,
        [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
        [&ctx]() { return ctx.isCancelled(); });
    return true;
}

bool KernelTasks::transferHakchiHmod(core::HakchiManager* mgr, core::TaskContext& ctx) {
    if (!mgr->assets().hasHakchiHmod()) {
        ctx.setStatus(QStringLiteral("Downloading hakchi.hmod..."));
        if (!mgr->assets().downloadMissingSupplementalAssets([&ctx](const QString& m) { ctx.log(m); })) {
            return false;
        }
    }

    ctx.setStatus(QStringLiteral("Transferring hakchi.hmod..."));
    auto hmod = mgr->assets().loadHakchiHmod();
    QByteArray payload(reinterpret_cast<const char*>(hmod.data()), static_cast<qsizetype>(hmod.size()));
    mgr->shell()->execute(QStringLiteral("mkdir -p /hakchi/transfer"), {}, nullptr, nullptr, 3000, true);
    mgr->shell()->executeStream(
        QStringLiteral("cat > /hakchi/transfer/hakchi.hmod"),
        payload,
        nullptr, nullptr, 0, true,
        [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
        [&ctx]() { return ctx.isCancelled(); });
    return true;
}

bool KernelTasks::bootHakchi(core::HakchiManager* mgr, core::TaskContext& ctx) {
    ctx.setStatus(QStringLiteral("Flashing and booting Hakchi..."));
    ctx.setProgress(0, 0);

    QByteArray out, err;
    int rc = -1;
    bool disconnectedDuringBoot = false;
    try {
        rc = mgr->shell()->execute(QStringLiteral("boot"), {}, &out, &err, 0, false);
    } catch (...) {
        // Expected if console reboots/disconnects during boot
        disconnectedDuringBoot = true;
    }

    const QString combined = QString::fromUtf8(out) + QLatin1Char('\n') + QString::fromUtf8(err);
    for (const QString& line : combined.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        ctx.log(line);
        if (line.startsWith(QStringLiteral("flash md5 mismatch! "))) {
            ctx.log(QStringLiteral("Kernel flash verification failed: %1").arg(line));
            return false;
        }
    }

    if (!disconnectedDuringBoot && rc != 0) {
        ctx.log(QStringLiteral("Boot/flash command failed (exit %1).").arg(rc));
        return false;
    }

    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    return true;
}

bool KernelTasks::installOrResetHakchi(core::HakchiManager* mgr, bool isReset, core::TaskContext& ctx) {
    if (!mgr->assets().hasHakchiHmod()) {
        ctx.setStatus(QStringLiteral("Downloading Hakchi kernel package..."));
        if (!mgr->assets().downloadLatestHakchiHmod([&ctx](const QString& m) { ctx.log(m); },
                                                    [&ctx]() { return ctx.isCancelled(); })) {
            return false;
        }
    }
    if (!ensureRecoveryMemboot(mgr, ctx)) {
        return false;
    }

    // GrowTask (1:1 with GrowTask.cs): expand data partition if unused UDISK partition exists
    auto nandInfo = mgr->queryNandInfo();
    bool hasUdisk = false;
    for (const auto& p : nandInfo.partitions) {
        if (p.label == QStringLiteral("UDISK")) {
            hasUdisk = true;
            break;
        }
    }
    if (hasUdisk) {
        ctx.setStatus(QStringLiteral("Expanding data partition..."));
        QByteArray growOut, growErr;
        mgr->shell()->execute(QStringLiteral("sunxi-part grow"), {}, &growOut, &growErr, 30000, true);
        if (!growOut.isEmpty()) ctx.log(QString::fromUtf8(growOut).trimmed());
        if (!BackupTasks::enterRecoveryMemboot(mgr, ctx)) {
            return false;
        }
    }

    if (isReset) {
        ctx.setStatus(QStringLiteral("Resetting Hakchi..."));
        mgr->shell()->execute(QStringLiteral("hakchi mount_base"), {}, nullptr, nullptr, 5000, true);
        mgr->shell()->execute(QStringLiteral("hakchi mod_uninstall reset"), {}, nullptr, nullptr, 15000, false);
        mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 5000, true);
    } else {
        ctx.setStatus(QStringLiteral("Installing Hakchi..."));
    }

    mgr->shell()->execute(QStringLiteral(R"sh(echo "cf_install=y" >> /hakchi/config)sh"), {}, nullptr, nullptr, 2000, true);
    mgr->shell()->execute(QStringLiteral(R"sh(echo "cf_update=y" >> /hakchi/config)sh"), {}, nullptr, nullptr, 2000, true);
    mgr->shell()->execute(QStringLiteral("mkdir -p /hakchi/transfer/"), {}, nullptr, nullptr, 2000, true);

    if (!transferBaseHmods(mgr, ctx)) return false;
    if (!transferHakchiHmod(mgr, ctx)) return false;
    if (!bootHakchi(mgr, ctx)) return false;

    ctx.log(isReset ? QStringLiteral("Hakchi reset complete.") : QStringLiteral("Hakchi install/repair complete."));
    return true;
}

bool KernelTasks::uninstallHakchi(core::HakchiManager* mgr,
                                  const QString& stockKernelFallbackPath,
                                  bool factoryReset,
                                  core::TaskContext& ctx) {
    if (!ensureRecoveryMemboot(mgr, ctx)) {
        return false;
    }

    // 1. Obtain stock kernel (from backup2 on console, or local file fallback)
    ctx.setStatus(QStringLiteral("Locating original stock kernel..."));
    QByteArray stockKernel;
    int rcBackup = mgr->shell()->execute(QStringLiteral("hakchi getBackup2"), {}, &stockKernel, nullptr, 30000, false);
    if (rcBackup != 0 || stockKernel.isEmpty()) {
        if (stockKernelFallbackPath.isEmpty()) {
            ctx.log(QStringLiteral("Stock kernel backup (backup2) not found on console and no local kernel image was provided."));
            return false;
        }
        QFile f(stockKernelFallbackPath);
        if (!f.open(QIODevice::ReadOnly)) {
            ctx.log(QStringLiteral("Cannot open stock kernel file: %1").arg(stockKernelFallbackPath));
            return false;
        }
        stockKernel = f.readAll();
    }

    if (stockKernel.size() > static_cast<qsizetype>(fel::kKernelMaxSize) || !stockKernel.startsWith("ANDROID!")) {
        ctx.log(QStringLiteral("Invalid stock kernel image (missing ANDROID! header or oversized)."));
        return false;
    }

    // 2. Upload, verify, and flash stock kernel (1:1 with MembootTasks.FlashKernel)
    ctx.setStatus(QStringLiteral("Uploading original kernel..."));
    mgr->shell()->executeStream(
        QStringLiteral("cat > /kernel.img"),
        stockKernel,
        nullptr, nullptr, 0, true,
        [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
        [&ctx]() { return ctx.isCancelled(); });

    ctx.setStatus(QStringLiteral("Verifying and flashing original kernel..."));
    ctx.setProgress(0, 0);
    if (mgr->shell()->execute(QStringLiteral("sntool check /kernel.img"), {}, nullptr, nullptr, 5000, false) != 0) {
        ctx.log(QStringLiteral("Stock kernel verification failed (sntool check)."));
        return false;
    }
    mgr->shell()->execute(QStringLiteral("sntool kernel /kernel.img"), {}, nullptr, nullptr, 15000, true);
    if (mgr->shell()->execute(QStringLiteral("hakchi flashBoot2 /kernel.img"), {}, nullptr, nullptr, 30000, false) != 0) {
        ctx.log(QStringLiteral("Failed to flash original kernel (hakchi flashBoot2)."));
        return false;
    }

    // 3. Uninstall Hakchi mods
    ctx.setStatus(QStringLiteral("Removing Hakchi modules..."));
    mgr->shell()->execute(QStringLiteral("hakchi mount_base"), {}, nullptr, nullptr, 5000, true);
    if (mgr->shell()->execute(QStringLiteral("hakchi mod_uninstall"), {}, nullptr, nullptr, 15000, false) != 0) {
        ctx.log(QStringLiteral("Failed to uninstall Hakchi modules."));
        mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 5000, false);
        return false;
    }
    mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 5000, true);

    // 4. Optional Factory Reset: format data partition
    if (factoryReset) {
        auto nandInfo = mgr->queryNandInfo();
        auto dataPart = nandInfo.dataPartition();
        if (dataPart.has_value()) {
            ctx.setStatus(QStringLiteral("Formatting user data partition..."));
            const QString devPath = QStringLiteral("/dev/%1").arg(dataPart->device);
            mgr->shell()->execute(
                QStringLiteral("mkfs.ext4 -F %1").arg(core::escapeShellArg(devPath)),
                {}, nullptr, nullptr, 60000, true);
        }
    }

    ctx.log(QStringLiteral("Rebooting console..."));
    try {
        mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
    } catch (...) {
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    return true;
}

bool KernelTasks::flashUboot(core::HakchiManager* mgr, core::UbootType type, core::TaskContext& ctx) {
    if (!ensureRecoveryMemboot(mgr, ctx)) {
        return false;
    }

    ctx.setStatus(type == core::UbootType::SD
                      ? QStringLiteral("Flashing SD-enabled U-Boot...")
                      : QStringLiteral("Flashing Normal U-Boot..."));
    ctx.setProgress(0, 0);

    QByteArray out, err;
    const QString cmd = QStringLiteral("sntool sd %1")
                            .arg(type == core::UbootType::SD ? QStringLiteral("enable") : QStringLiteral("disable"));
    int rc = mgr->shell()->execute(cmd, {}, &out, &err, 30000, false);
    if (!out.isEmpty()) ctx.log(QString::fromUtf8(out).trimmed());
    if (!err.isEmpty()) ctx.log(QString::fromUtf8(err).trimmed());
    if (rc != 0) {
        ctx.log(QStringLiteral("U-Boot flash failed (exit code %1).").arg(rc));
        return false;
    }

    ctx.log(QStringLiteral("Rebooting console..."));
    try {
        mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
    } catch (...) {
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    return true;
}

bool KernelTasks::flashUserPartition(core::HakchiManager* mgr,
                                     const QString& archiveOrImgPath,
                                     core::TaskContext& ctx) {
    QFile inFile(archiveOrImgPath);
    if (!inFile.open(QIODevice::ReadOnly)) {
        ctx.log(QStringLiteral("Cannot open file: %1").arg(archiveOrImgPath));
        return false;
    }

    // Detect tar vs raw image (check ustar magic at offset 257 or .tar extension)
    const QByteArray header = inFile.read(512);
    inFile.seek(0);
    const bool isTar = (header.size() >= 262 && header.mid(257, 5) == "ustar")
                       || archiveOrImgPath.endsWith(QStringLiteral(".tar"), Qt::CaseInsensitive);

    const QByteArray payload = inFile.readAll();
    inFile.close();

    if (payload.isEmpty()) {
        ctx.log(QStringLiteral("Backup file is empty."));
        return false;
    }
    if (isTar && !validateTarArchive(payload)) {
        ctx.log(QStringLiteral("Invalid or truncated tar archive: %1").arg(archiveOrImgPath));
        return false;
    }

    if (!ensureRecoveryMemboot(mgr, ctx)) {
        return false;
    }

    if (isTar) {
        ctx.setStatus(QStringLiteral("Restoring user data archive..."));
        mgr->shell()->execute(QStringLiteral("hakchi mount_base"), {}, nullptr, nullptr, 10000, true);
        mgr->shell()->execute(
            QStringLiteral("rm -rf /newroot/var/lib/.hakchi_restore_tmp && mkdir -p /newroot/var/lib/.hakchi_restore_tmp"),
            {}, nullptr, nullptr, 10000, true);

        int rc = -1;
        try {
            rc = mgr->shell()->executeStream(
                QStringLiteral("tar -xC /newroot/var/lib/.hakchi_restore_tmp"),
                payload,
                nullptr,
                nullptr,
                0,
                false,
                [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
                [&ctx]() { return ctx.isCancelled(); });
        } catch (...) {
            mgr->shell()->execute(QStringLiteral("rm -rf /newroot/var/lib/.hakchi_restore_tmp"),
                                  {}, nullptr, nullptr, 10000, false);
            mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 10000, false);
            throw;
        }

        if (rc != 0) {
            mgr->shell()->execute(QStringLiteral("rm -rf /newroot/var/lib/.hakchi_restore_tmp"),
                                  {}, nullptr, nullptr, 10000, false);
            mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 10000, false);
            ctx.log(QStringLiteral("Failed to restore user data tar (exit %1). Existing user data was preserved.").arg(rc));
            return false;
        }

        int swapRc = mgr->shell()->execute(
            QStringLiteral(R"sh(
[ -n "$(ls -A /newroot/var/lib/.hakchi_restore_tmp 2>/dev/null)" ] || exit 1
find /newroot/var/lib -mindepth 1 -maxdepth 1 ! -name '.hakchi_restore_tmp' -exec rm -rf {} + || exit 1
for f in /newroot/var/lib/.hakchi_restore_tmp/* /newroot/var/lib/.hakchi_restore_tmp/.[!.]* /newroot/var/lib/.hakchi_restore_tmp/..?*; do
    [ -e "$f" ] || [ -L "$f" ] || continue
    mv "$f" /newroot/var/lib/ || exit 1
done
rmdir /newroot/var/lib/.hakchi_restore_tmp || exit 1
)sh"),
            {}, nullptr, nullptr, 30000, false);
        mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 10000, false);
        if (swapRc != 0) {
            ctx.log(QStringLiteral("Failed to finalize restored user data (exit %1).").arg(swapRc));
            return false;
        }
    } else {
        auto nandInfo = mgr->queryNandInfo();
        auto dataPart = nandInfo.dataPartition();
        if (!dataPart.has_value()) {
            ctx.log(QStringLiteral("Could not locate user data partition on console."));
            return false;
        }
        const QString devPath = QStringLiteral("/dev/%1").arg(dataPart->device);
        const QString escapedDev = core::escapeShellArg(devPath);
        QByteArray sizeOut;
        if (mgr->shell()->execute(
                QStringLiteral("blockdev --getsize64 %1").arg(escapedDev), {}, &sizeOut, nullptr, 5000, false) != 0) {
            ctx.log(QStringLiteral("Failed to query user data partition size."));
            return false;
        }
        const qint64 partSize = QString::fromUtf8(sizeOut).trimmed().toLongLong();
        if (partSize <= 0) {
            ctx.log(QStringLiteral("Invalid user data partition size reported (%1).").arg(partSize));
            return false;
        }
        if (payload.size() > partSize) {
            ctx.log(QStringLiteral("Image size (%1 bytes) exceeds partition size (%2 bytes).")
                        .arg(payload.size())
                        .arg(partSize));
            return false;
        }

        ctx.setStatus(QStringLiteral("Flashing user data partition..."));
        if (mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 10000, false) != 0) {
            ctx.log(QStringLiteral("Failed to unmount user data partition before flashing."));
            return false;
        }
        int rc = mgr->shell()->executeStream(
            QStringLiteral("dd of=%1 bs=128K").arg(escapedDev),
            payload,
            nullptr,
            nullptr,
            0,
            false,
            [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
            [&ctx]() { return ctx.isCancelled(); });
        if (rc != 0) {
            ctx.log(QStringLiteral("Failed to flash user data partition (exit %1).").arg(rc));
            return false;
        }
    }

    ctx.log(QStringLiteral("User data partition restored. Rebooting console..."));
    try {
        mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
    } catch (...) {
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    return true;
}

bool KernelTasks::flashKernelImage(core::HakchiManager* mgr,
                                   const QString& kernelImgPath,
                                   core::TaskContext& ctx) {
    QFile inFile(kernelImgPath);
    if (!inFile.open(QIODevice::ReadOnly)) {
        ctx.log(QStringLiteral("Cannot open kernel image: %1").arg(kernelImgPath));
        return false;
    }
    const QByteArray kernelBytes = inFile.readAll();
    inFile.close();

    if (kernelBytes.size() > static_cast<qsizetype>(fel::kKernelMaxSize) || !kernelBytes.startsWith("ANDROID!")) {
        ctx.log(QStringLiteral("Invalid kernel image (missing ANDROID! header or oversized)."));
        return false;
    }

    if (!ensureRecoveryMemboot(mgr, ctx)) {
        return false;
    }

    ctx.setStatus(QStringLiteral("Uploading kernel image..."));
    mgr->shell()->executeStream(
        QStringLiteral("cat > /kernel.img"),
        kernelBytes,
        nullptr, nullptr, 0, true,
        [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
        [&ctx]() { return ctx.isCancelled(); });

    ctx.setStatus(QStringLiteral("Verifying and flashing kernel..."));
    ctx.setProgress(0, 0);
    if (mgr->shell()->execute(QStringLiteral("sntool check /kernel.img"), {}, nullptr, nullptr, 5000, false) != 0) {
        ctx.log(QStringLiteral("Kernel verification failed (sntool check)."));
        return false;
    }
    mgr->shell()->execute(QStringLiteral("sntool kernel /kernel.img"), {}, nullptr, nullptr, 15000, true);
    if (mgr->shell()->execute(QStringLiteral("hakchi flashBoot2 /kernel.img"), {}, nullptr, nullptr, 30000, false) != 0) {
        ctx.log(QStringLiteral("Failed to flash kernel image (hakchi flashBoot2)."));
        return false;
    }

    ctx.log(QStringLiteral("Kernel flashed. Rebooting console..."));
    try {
        mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
    } catch (...) {
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    return true;
}

bool KernelTasks::flashSystemPartition(core::HakchiManager* mgr,
                                       const QString& hsqsPath,
                                       core::TaskContext& ctx) {
    QFile inFile(hsqsPath);
    if (!inFile.open(QIODevice::ReadOnly)) {
        ctx.log(QStringLiteral("Cannot open system image: %1").arg(hsqsPath));
        return false;
    }
    const QByteArray payload = inFile.readAll();
    inFile.close();

    if (payload.isEmpty()) {
        ctx.log(QStringLiteral("System partition image is empty."));
        return false;
    }

    if (!ensureRecoveryMemboot(mgr, ctx)) {
        return false;
    }

    auto nandInfo = mgr->queryNandInfo();
    QString sysDev;
    for (const auto& p : nandInfo.partitions) {
        if (p.label == QStringLiteral("rootfs") || p.device == QStringLiteral("nandb")) {
            sysDev = QStringLiteral("/dev/%1").arg(p.device);
            break;
        }
    }
    if (sysDev.isEmpty()) {
        ctx.log(QStringLiteral("Could not locate system rootfs partition on console."));
        return false;
    }

    if (mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 10000, false) != 0) {
        ctx.log(QStringLiteral("Failed to unmount base partitions before flashing system image."));
        return false;
    }
    const QString escapedSysDev = core::escapeShellArg(sysDev);
    QByteArray sizeOut;
    if (mgr->shell()->execute(
            QStringLiteral("blockdev --getsize64 %1").arg(escapedSysDev), {}, &sizeOut, nullptr, 5000, false) != 0) {
        ctx.log(QStringLiteral("Failed to query system partition size."));
        return false;
    }
    const qint64 partSize = QString::fromUtf8(sizeOut).trimmed().toLongLong();
    if (partSize <= 0) {
        ctx.log(QStringLiteral("Invalid system partition size reported (%1).").arg(partSize));
        return false;
    }
    if (payload.size() > partSize) {
        ctx.log(QStringLiteral("System image (%1 bytes) exceeds partition size (%2 bytes).")
                    .arg(payload.size())
                    .arg(partSize));
        return false;
    }

    ctx.setStatus(QStringLiteral("Flashing system partition..."));
    int rc = mgr->shell()->executeStream(
        QStringLiteral("dd of=%1 bs=128K").arg(escapedSysDev),
        payload,
        nullptr,
        nullptr,
        0,
        false,
        [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
        [&ctx]() { return ctx.isCancelled(); });

    if (rc != 0) {
        ctx.log(QStringLiteral("Failed to flash system partition (exit %1).").arg(rc));
        return false;
    }

    ctx.log(QStringLiteral("System partition flashed. Rebooting console..."));
    try {
        mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
    } catch (...) {
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    return true;
}

bool KernelTasks::formatUserDataPartition(core::HakchiManager* mgr, core::TaskContext& ctx) {
    if (!ensureRecoveryMemboot(mgr, ctx)) {
        return false;
    }

    auto nandInfo = mgr->queryNandInfo();
    auto dataPart = nandInfo.dataPartition();
    if (!dataPart.has_value()) {
        ctx.log(QStringLiteral("Could not locate user data partition on console."));
        return false;
    }

    const QString devPath = QStringLiteral("/dev/%1").arg(dataPart->device);
    ctx.setStatus(QStringLiteral("Formatting user data partition (%1)...").arg(devPath));
    if (mgr->shell()->execute(QStringLiteral("hakchi umount_base"), {}, nullptr, nullptr, 10000, false) != 0) {
        ctx.log(QStringLiteral("Failed to unmount user data partition before formatting."));
        return false;
    }
    mgr->shell()->execute(
        QStringLiteral("mkfs.ext4 -F %1").arg(core::escapeShellArg(devPath)),
        {}, nullptr, nullptr, 60000, true);

    ctx.log(QStringLiteral("User data partition formatted. Rebooting console..."));
    try {
        mgr->shell()->executeSimple(QStringLiteral("reboot"), 200, false);
    } catch (...) {
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    return true;
}

} // namespace hakchi::tasks
