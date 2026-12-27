#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QVector>

namespace hakchi::tasks {

struct FirmwareEntry {
    QString path;   // "_nand_" or full path to .hsqs file
    QString label;
    bool current = false;
};

/**
 * 1:1 port of Hakchi2-CE's ScreenshotForm.cs and MainForm.cs console tools:
 *   - TakeScreenshot: hakchi uipause -> cat /dev/fb0 -> hakchi uiresume (1280x720 BGRX)
 *   - SetBootSplash / DisableBootSplash / ResetBootSplash: $(hakchi get rootfs)/etc/boot.png
 *   - RebootConsole / SaveKernelLog (dmesg) / SwitchFirmware (hsqs)
 */
class ConsoleToolsTasks {
public:
    static constexpr int kFramebufferWidth = 1280;
    static constexpr int kFramebufferHeight = 720;

    static QImage decodeFramebuffer(const QByteArray& raw,
                                    int width = kFramebufferWidth,
                                    int height = kFramebufferHeight);

    static QByteArray encodeBootSplashPng(const QImage& source);

    static QImage takeScreenshot(core::HakchiManager* mgr, QString* errorOut = nullptr);

    static bool setBootSplash(core::HakchiManager* mgr,
                              const QString& imagePath,
                              core::TaskContext& ctx);

    static bool fetchBootSplash(core::HakchiManager* mgr,
                                const QString& destPath,
                                core::TaskContext& ctx);

    static bool disableBootSplash(core::HakchiManager* mgr, core::TaskContext& ctx);

    static bool resetBootSplash(core::HakchiManager* mgr, core::TaskContext& ctx);

    static bool rebootConsole(core::HakchiManager* mgr,
                              bool bootFromRecovery,
                              core::TaskContext& ctx);

    static bool saveKernelLog(core::HakchiManager* mgr,
                              const QString& destPath,
                              core::TaskContext& ctx);

    static QVector<FirmwareEntry> parseFirmwareListOutput(const QString& findOutput,
                                                          const QString& currentFirmware);

    static QVector<FirmwareEntry> listAvailableFirmwares(core::HakchiManager* mgr,
                                                         QString* errorOut = nullptr);

    static bool switchFirmware(core::HakchiManager* mgr,
                               const QString& firmwarePath,
                               core::TaskContext& ctx);

    static QString formatTechnicalInfo(const core::ConsoleInfo& info,
                                       const core::NandInfo& nand = {},
                                       const QStringList& installedHmods = {});
};

} // namespace hakchi::tasks
