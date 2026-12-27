#include "tasks/ConsoleToolsTasks.h"

#include <QBuffer>
#include <QFileInfo>
#include <QPainter>
#include <QSaveFile>
#include <QSet>
#include <cstring>

namespace hakchi::tasks {

QImage ConsoleToolsTasks::decodeFramebuffer(const QByteArray& raw, int width, int height) {
    const qsizetype expected = static_cast<qsizetype>(width) * height * 4;
    if (width <= 0 || height <= 0 || raw.size() < expected) {
        return {};
    }

    QImage img(width, height, QImage::Format_RGB888);
    const auto* src = reinterpret_cast<const uint8_t*>(raw.constData());
    for (int y = 0; y < height; ++y) {
        uint8_t* dst = img.scanLine(y);
        const uint8_t* srcRow = src + static_cast<size_t>(y) * width * 4;
        for (int x = 0; x < width; ++x) {
            // Console /dev/fb0 is 32-bit BGRX (matching Hakchi2-CE ScreenshotForm.cs)
            dst[x * 3 + 0] = srcRow[x * 4 + 2]; // R
            dst[x * 3 + 1] = srcRow[x * 4 + 1]; // G
            dst[x * 3 + 2] = srcRow[x * 4 + 0]; // B
        }
    }
    return img;
}

QByteArray ConsoleToolsTasks::encodeBootSplashPng(const QImage& source) {
    QImage canvas(kFramebufferWidth, kFramebufferHeight, QImage::Format_RGB888);
    canvas.fill(Qt::black);

    if (!source.isNull()) {
        QImage scaled = source.scaled(kFramebufferWidth, kFramebufferHeight,
                                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPainter p(&canvas);
        const int x = (kFramebufferWidth - scaled.width()) / 2;
        const int y = (kFramebufferHeight - scaled.height()) / 2;
        p.drawImage(x, y, scaled);
        p.end();
    }

    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    canvas.save(&buf, "PNG");
    return out;
}

QImage ConsoleToolsTasks::takeScreenshot(core::HakchiManager* mgr, QString* errorOut) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        if (errorOut) *errorOut = QStringLiteral("Console is not connected.");
        return {};
    }

    QByteArray raw;
    try {
        mgr->shell()->executeSimple(QStringLiteral("hakchi uipause"), 2000, false);
        int rc = mgr->shell()->execute(QStringLiteral("cat /dev/fb0"), {}, &raw, nullptr, 5000, false);
        mgr->shell()->executeSimple(QStringLiteral("hakchi uiresume"), 2000, false);

        if (rc != 0 || raw.isEmpty()) {
            if (errorOut) *errorOut = QStringLiteral("Failed to read /dev/fb0 from console.");
            return {};
        }
    } catch (const std::exception& ex) {
        try {
            mgr->shell()->executeSimple(QStringLiteral("hakchi uiresume"), 1000, false);
        } catch (...) {
        }
        if (errorOut) *errorOut = QString::fromUtf8(ex.what());
        return {};
    }

    QImage img = decodeFramebuffer(raw);
    if (img.isNull() && errorOut) {
        *errorOut = QStringLiteral("Framebuffer data too small (%1 bytes, expected %2).")
                        .arg(raw.size())
                        .arg(kFramebufferWidth * kFramebufferHeight * 4);
    }
    return img;
}

namespace {
bool uploadSplashPng(core::HakchiManager* mgr, const QByteArray& pngBytes, core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    ctx.setStatus(QStringLiteral("Uploading boot splash..."));
    int rc = mgr->shell()->execute(
        QStringLiteral(R"sh(hakchi unset cfg_boot_logo; cat > "$(hakchi get rootfs)/etc/boot.png")sh"),
        pngBytes,
        nullptr,
        nullptr,
        10000,
        false,
        [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); });

    if (rc != 0) {
        ctx.log(QStringLiteral("Failed to write boot splash (exit %1).").arg(rc));
        return false;
    }

    const QString hasUsbHost = mgr->shell()->executeSimple(
        QStringLiteral("if [ -d /media/hakchi/ ]; then echo 1; else echo 0; fi"), 2000, false).trimmed();
    if (hasUsbHost == QStringLiteral("1")) {
        const int usbRc = mgr->shell()->execute(
            QStringLiteral(R"sh(cat > "/media/hakchi/boot.png")sh"),
            pngBytes, nullptr, nullptr, 10000, false);
        if (usbRc != 0) {
            ctx.log(QStringLiteral("Failed to write USB-HOST boot splash (exit %1).").arg(usbRc));
            return false;
        }
    }

    ctx.log(QStringLiteral("Boot splash updated."));
    return true;
}
} // namespace

bool ConsoleToolsTasks::setBootSplash(core::HakchiManager* mgr,
                                      const QString& imagePath,
                                      core::TaskContext& ctx) {
    QImage src(imagePath);
    if (src.isNull()) {
        ctx.log(QStringLiteral("Failed to load image: %1").arg(imagePath));
        return false;
    }
    const QByteArray png = encodeBootSplashPng(src);
    return uploadSplashPng(mgr, png, ctx);
}

bool ConsoleToolsTasks::fetchBootSplash(core::HakchiManager* mgr,
                                        const QString& destPath,
                                        core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    ctx.setStatus(QStringLiteral("Fetching boot splash..."));
    QByteArray pngBytes;
    const int rc = mgr->shell()->execute(
        QStringLiteral(R"sh(if [ -f /media/hakchi/boot.png ]; then cat /media/hakchi/boot.png; elif [ -f "$(hakchi get rootfs)/etc/boot.png" ]; then cat "$(hakchi get rootfs)/etc/boot.png"; else exit 44; fi)sh"),
        {},
        &pngBytes,
        nullptr,
        10000,
        false);

    if (ctx.isCancelled()) {
        return false;
    }
    if (rc == 44) {
        ctx.log(QStringLiteral("No custom boot splash is set on the console (using default splash)."));
        return false;
    }
    if (rc != 0 || pngBytes.isEmpty()) {
        ctx.log(QStringLiteral("Failed to read boot splash from console (exit %1).").arg(rc));
        return false;
    }

    QSaveFile out(destPath);
    if (!out.open(QIODevice::WriteOnly)) {
        ctx.log(QStringLiteral("Failed to write %1.").arg(destPath));
        return false;
    }
    if (out.write(pngBytes) != pngBytes.size() || !out.commit()) {
        ctx.log(QStringLiteral("Failed to save complete boot splash to %1.").arg(destPath));
        return false;
    }

    ctx.log(QStringLiteral("Saved boot splash to %1.").arg(destPath));
    return true;
}

bool ConsoleToolsTasks::disableBootSplash(core::HakchiManager* mgr, core::TaskContext& ctx) {
    const QByteArray blankPng = encodeBootSplashPng(QImage());
    return uploadSplashPng(mgr, blankPng, ctx);
}

bool ConsoleToolsTasks::resetBootSplash(core::HakchiManager* mgr, core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }
    ctx.setStatus(QStringLiteral("Resetting boot splash..."));
    const int rc = mgr->shell()->execute(
        QStringLiteral(R"sh(hakchi unset cfg_boot_logo; rm -f "$(hakchi get rootfs)/etc/boot.png" /media/hakchi/boot.png)sh"),
        {}, nullptr, nullptr, 5000, false);
    if (rc != 0) {
        ctx.log(QStringLiteral("Failed to reset boot splash (exit %1).").arg(rc));
        return false;
    }
    ctx.log(QStringLiteral("Boot splash reset to default."));
    return true;
}

bool ConsoleToolsTasks::rebootConsole(core::HakchiManager* mgr,
                                      bool bootFromRecovery,
                                      core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    const QString cmd = bootFromRecovery ? QStringLiteral("boot") : QStringLiteral("reboot");
    ctx.setStatus(bootFromRecovery ? QStringLiteral("Booting console...") : QStringLiteral("Rebooting console..."));
    try {
        mgr->shell()->executeSimple(cmd, 300, false);
    } catch (...) {
        // Expected: SSH drops immediately on reboot/boot
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    ctx.log(bootFromRecovery ? QStringLiteral("Sent boot command to console.") : QStringLiteral("Sent reboot command to console."));
    return true;
}

bool ConsoleToolsTasks::saveKernelLog(core::HakchiManager* mgr,
                                      const QString& destPath,
                                      core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    QSaveFile outFile(destPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        ctx.log(QStringLiteral("Failed to open output file: %1").arg(destPath));
        return false;
    }

    ctx.setStatus(QStringLiteral("Reading console kernel log (dmesg)..."));
    int64_t written = 0;
    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            QStringLiteral("dmesg"),
            {},
            [&](const char* data, size_t len) -> bool {
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                    return false;
                }
                written += static_cast<int64_t>(len);
                ctx.setProgress(written, 0);
                return true;
            },
            nullptr,
            5000,
            false,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.cancelWriting();
        throw;
    }

    if (ctx.isCancelled() || rc != 0) {
        outFile.cancelWriting();
        ctx.log(QStringLiteral("Failed to save kernel log (exit %1).").arg(rc));
        return false;
    }
    if (!outFile.commit()) {
        ctx.log(QStringLiteral("Failed to finalize kernel log file: %1").arg(destPath));
        return false;
    }
    ctx.log(QStringLiteral("Saved console kernel log to %1 (%2 bytes).").arg(destPath).arg(written));
    return true;
}

QVector<FirmwareEntry> ConsoleToolsTasks::parseFirmwareListOutput(const QString& findOutput,
                                                                  const QString& currentFirmware) {
    const QString cur = currentFirmware.trimmed().isEmpty()
        ? QStringLiteral("_nand_")
        : currentFirmware.trimmed();

    QVector<FirmwareEntry> list;
    list.push_back({QStringLiteral("_nand_"), QStringLiteral("Internal NAND (Default)"),
                    cur == QStringLiteral("_nand_")});

    QSet<QString> seen;
    seen.insert(QStringLiteral("_nand_"));

    for (const QString& rawLine : findOutput.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString path = rawLine.trimmed();
        if (path.isEmpty() || !path.endsWith(QStringLiteral(".hsqs"), Qt::CaseInsensitive) || seen.contains(path)) {
            continue;
        }
        seen.insert(path);
        const QString label = QStringLiteral("%1 (%2)").arg(QFileInfo(path).fileName(), path);
        list.push_back({path, label, path == cur});
    }
    return list;
}

QVector<FirmwareEntry> ConsoleToolsTasks::listAvailableFirmwares(core::HakchiManager* mgr,
                                                                 QString* errorOut) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        if (errorOut) *errorOut = QStringLiteral("Console is not connected.");
        return {};
    }

    try {
        const QString cur = mgr->shell()->executeSimple(QStringLiteral("hakchi currentFirmware"), 2000, false).trimmed();
        const QString findOut = mgr->shell()->executeSimple(
            QStringLiteral(R"sh(find /media /var/lib/hakchi -iname "*.hsqs" 2>/dev/null)sh"), 5000, false);
        return parseFirmwareListOutput(findOut, cur);
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = QString::fromUtf8(ex.what());
        return {};
    }
}

bool ConsoleToolsTasks::switchFirmware(core::HakchiManager* mgr,
                                       const QString& firmwarePath,
                                       core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }
    if (firmwarePath.trimmed().isEmpty()) {
        ctx.log(QStringLiteral("No firmware selected."));
        return false;
    }

    ctx.setStatus(QStringLiteral("Switching firmware..."));
    try {
        mgr->shell()->executeSimple(
            QStringLiteral("/bin/detached hsqs %1").arg(core::escapeShellArg(firmwarePath.trimmed())),
            2000, false);
    } catch (...) {
        // Expected: console switches rootfs and drops SSH
    }
    QMetaObject::invokeMethod(mgr->shell(), &shell::SshShell::disconnectFromHost, Qt::QueuedConnection);
    ctx.log(QStringLiteral("Switched firmware to %1.").arg(firmwarePath.trimmed()));
    return true;
}

QString ConsoleToolsTasks::formatTechnicalInfo(const core::ConsoleInfo& info,
                                               const core::NandInfo& nand,
                                               const QStringList& installedHmods) {
    auto stateName = [](core::ConnectionState st) {
        switch (st) {
            case core::ConnectionState::Disconnected: return QStringLiteral("Disconnected");
            case core::ConnectionState::FelDetected: return QStringLiteral("FEL Mode");
            case core::ConnectionState::RecoveryMemboot: return QStringLiteral("Recovery Memboot");
            case core::ConnectionState::Online: return QStringLiteral("Online");
        }
        return QStringLiteral("Unknown");
    };
    auto fmtMb = [](int64_t bytes) {
        if (bytes < 0) return QStringLiteral("N/A");
        return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    };

    QStringList lines;
    lines << QStringLiteral("Connection: %1").arg(stateName(info.state));
    if (!info.ipAddress.isEmpty()) lines << QStringLiteral("IP Address: %1").arg(info.ipAddress);
    lines << QStringLiteral("Console: %1 (%2)")
                 .arg(core::consoleTypeDisplayName(info.detectedConsole),
                      info.systemCode.isEmpty() ? QStringLiteral("unknown") : info.systemCode);
    lines << QStringLiteral("Hardware ID: %1").arg(info.uniqueId.isEmpty() ? QStringLiteral("N/A") : info.uniqueId);
    lines << QStringLiteral("Boot Version: %1").arg(info.rawBootVersion.isEmpty() ? QStringLiteral("N/A") : info.rawBootVersion);
    lines << QStringLiteral("Kernel Version: %1").arg(info.rawKernelVersion.isEmpty() ? QStringLiteral("N/A") : info.rawKernelVersion);
    lines << QStringLiteral("Script Version: %1").arg(info.rawScriptVersion.isEmpty() ? QStringLiteral("N/A") : info.rawScriptVersion);
    lines << QStringLiteral("Custom Firmware: %1").arg(info.customFirmwareLoaded ? QStringLiteral("Yes") : QStringLiteral("No"));
    lines << QStringLiteral("Game Sync Path: %1").arg(info.remoteGameSyncPath);
    lines << QString();
    lines << QStringLiteral("Storage Total: %1").arg(fmtMb(info.memoryStats.storageTotal));
    lines << QStringLiteral("Storage Used: %1").arg(fmtMb(info.memoryStats.storageUsed));
    lines << QStringLiteral("Storage Free: %1").arg(fmtMb(info.memoryStats.storageFree));
    lines << QStringLiteral("Games Size: %1").arg(fmtMb(info.memoryStats.allGamesSize));
    lines << QStringLiteral("Save States Size: %1").arg(fmtMb(info.memoryStats.saveStatesSize));
    lines << QStringLiteral("External Saves: %1").arg(info.memoryStats.externalSaves ? QStringLiteral("Yes") : QStringLiteral("No"));

    if (!nand.partitions.isEmpty() || nand.nandSize > 0) {
        lines << QString();
        lines << QStringLiteral("NAND Size: %1 (page %2, %3 pages/block, %4 blocks)")
                     .arg(fmtMb(nand.nandSize))
                     .arg(nand.nandPageSize)
                     .arg(nand.nandPagesPerBlock)
                     .arg(nand.nandBlockCount);
        for (const auto& p : nand.partitions) {
            lines << QStringLiteral("  /dev/%1  %2  %3")
                         .arg(p.device, p.label.leftJustified(12), fmtMb(p.size));
        }
    }

    if (!installedHmods.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("Installed Modules (%1):").arg(installedHmods.size());
        for (const QString& mod : installedHmods) {
            lines << QStringLiteral("  %1").arg(mod);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace hakchi::tasks
