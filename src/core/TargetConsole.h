#pragma once

#include "core/ConsoleTypes.h"

#include <QSet>
#include <QSettings>
#include <QString>
#include <QVector>

namespace hakchi::core {

inline constexpr const char* kTargetConsoleSettingsKey = "games/targetConsole";

// Supported selectable target console models (in UI display order).
QVector<ConsoleType> selectableTargetConsoles();
bool isTargetConsole(ConsoleType type);

// Persist / load the saved target console (returns ConsoleType::Unknown when unset or invalid).
ConsoleType loadTargetConsole(const QSettings& settings);
ConsoleType loadTargetConsole();
void saveTargetConsole(QSettings& settings, ConsoleType type);
void saveTargetConsole(ConsoleType type);
bool hasTargetConsole(const QSettings& settings);
bool hasTargetConsole();

// While connected, sync always uses the detected hardware console (falling back to savedTarget only if Unknown).
ConsoleType effectiveSyncConsole(ConsoleType detectedConsole, ConsoleType savedTargetConsole);

// Active console for workspace operations: detected console while online, saved target console while offline.
ConsoleType effectiveWorkspaceConsole(bool consoleOnline,
                                      ConsoleType detectedConsole,
                                      ConsoleType savedTargetConsole);

// Inventory /bin and check native emulators on PATH without running them.
// Only consume the inventory when the command exits successfully.
QString remoteBinaryProbeCommand();
bool builtInEmulatorAvailable(const QString& coreId, ConsoleType targetConsole,
                              const QSet<QString>& remoteBinaries);

// Built-in emulator (Canoe / Kachikachi) mismatch note:
// Returns a note ONLY when coreId is a built-in emulator that does not match targetConsole
// (and is not available via remoteBinaries). Returns empty string on match, Unknown target, or RetroArch cores.
QString builtInEmulatorMismatchNote(const QString& coreId,
                                    ConsoleType targetConsole,
                                    const QSet<QString>& remoteBinaries = {});

} // namespace hakchi::core
