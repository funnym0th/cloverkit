#pragma once

#include "core/ConsoleTypes.h"

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

namespace hakchi::games {

struct CoreInfo {
    QString id;              // e.g. "canoe", "snes9x2010", "mgba"
    QString displayName;     // e.g. "SNES — Canoe (Built-in)"
    QString binCommand;      // e.g. "/bin/clover-canoe-shvc-wr -rom" or "/bin/snes9x2010"
    QString defaultArgs;     // e.g. "--volume 100 -rollback-snapshot-period 600"
    QString systemName;      // e.g. "SNES", "NES", "GBA", "GB/GBC", "Genesis", "N64", "PS1"
    char clvPrefix = 'Z';    // CLV-<prefix>-XXXXX
    QStringList extensions;  // lowercase without dot: "sfc", "smc", "sfrom"
    bool isBuiltIn = false;  // true only for built-in Canoe and Kachikachi
};

class CoreRegistry {
public:
    static const QVector<CoreInfo>& allCores();
    static bool isCoreAvailableForConsole(const CoreInfo& core,
                                          core::ConsoleType consoleType,
                                          const QSet<QString>& remoteBinaries = {});
    static QVector<CoreInfo> coresForExtension(const QString& extLower);
    static QVector<CoreInfo> compatibleCoresForGame(const QString& code,
                                                    const QString& directory,
                                                    const QString& execLine,
                                                    core::ConsoleType consoleType = core::ConsoleType::Unknown,
                                                    const QSet<QString>& remoteBinaries = {});
    static std::optional<CoreInfo> defaultCoreForExtension(const QString& extLower,
                                                           core::ConsoleType consoleType = core::ConsoleType::Unknown,
                                                           const QSet<QString>& remoteBinaries = {});
    static std::optional<CoreInfo> matchCoreFromExec(const QString& execLine);

    // Rewrites the emulator binary & args in an Exec= line while preserving the ROM path
    static QString applyCoreToExec(const QString& currentExec, const CoreInfo& core);
    static QString buildExec(const CoreInfo& core, const QString& code, const QString& romFileName);

    static bool isSupportedExtension(const QString& extLower);
    static QString fileDialogFilter();

    // Resolves Libretro Thumbnails CDN system directory name from Exec= line / CLV-* code
    static QString libretroSystemForGame(const QString& code,
                                         const QString& execLine,
                                         core::ConsoleType fallbackConsole = core::ConsoleType::SNES_USA);

    // Checks whether execLine assigns a built-in emulator (Canoe / Kachikachi) that does not
    // match consoleType (works both offline and online).
    static QString builtInMismatchNote(const QString& execLine,
                                       core::ConsoleType consoleType,
                                       const QSet<QString>& remoteBinaries = {});

    // Checks whether a RetroArch core in execLine is missing RetroArch and/or its core module
    // on the connected console, or whether an unavailable built-in core is assigned.
    static QString missingCoreModuleReminder(const QString& execLine,
                                             const QSet<QString>& remoteBinaries,
                                             const QStringList& installedHmods,
                                             core::ConsoleType consoleType = core::ConsoleType::Unknown);
};

} // namespace hakchi::games
