#pragma once

#include <QByteArray>
#include <QString>

namespace hakchi::games {

/**
 * Native IPS and BPS ROM patcher.
 * Supports raw ROMs (.nes, .sfc, .smc, .gba, etc.) and Canoe .sfrom containers
 * (automatically unwraps the SNES ROM payload, applies the patch, and updates SFROM headers).
 */
class RomPatcher {
public:
    static bool applyIps(const QByteArray& source,
                         const QByteArray& patch,
                         QByteArray& outTarget,
                         QString* errorOut = nullptr);

    static bool applyBps(const QByteArray& source,
                         const QByteArray& patch,
                         QByteArray& outTarget,
                         QString* errorOut = nullptr);

    static bool applyPatchBytes(const QByteArray& source,
                                const QByteArray& patch,
                                QByteArray& outTarget,
                                QString* errorOut = nullptr);

    static bool patchRomFile(const QString& romPath,
                             const QString& patchPath,
                             QString* errorOut = nullptr);
};

} // namespace hakchi::games
