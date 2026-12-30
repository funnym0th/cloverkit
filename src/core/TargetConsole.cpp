#include "core/TargetConsole.h"

namespace hakchi::core {

QVector<ConsoleType> selectableTargetConsoles() {
    return {
        ConsoleType::NES,
        ConsoleType::Famicom,
        ConsoleType::ShonenJump,
        ConsoleType::SNES_USA,
        ConsoleType::SNES_EUR,
        ConsoleType::SuperFamicom,
    };
}

bool isTargetConsole(ConsoleType type) {
    return isNes(type) || isSnes(type);
}

ConsoleType loadTargetConsole(const QSettings& settings) {
    const QString code = settings.value(QLatin1String(kTargetConsoleSettingsKey)).toString().trimmed();
    if (code.isEmpty()) {
        return ConsoleType::Unknown;
    }
    const auto type = systemCodeToConsoleType(code);
    return isTargetConsole(type) ? type : ConsoleType::Unknown;
}

ConsoleType loadTargetConsole() {
    QSettings qs;
    return loadTargetConsole(qs);
}

void saveTargetConsole(QSettings& settings, ConsoleType type) {
    if (type != ConsoleType::Unknown && !isTargetConsole(type)) return;
    const QString code = consoleTypeToSystemCode(type);
    if (code.isEmpty()) {
        settings.remove(QLatin1String(kTargetConsoleSettingsKey));
    } else {
        settings.setValue(QLatin1String(kTargetConsoleSettingsKey), code);
    }
}

void saveTargetConsole(ConsoleType type) {
    QSettings qs;
    saveTargetConsole(qs, type);
}

bool hasTargetConsole(const QSettings& settings) {
    return loadTargetConsole(settings) != ConsoleType::Unknown;
}

bool hasTargetConsole() {
    return loadTargetConsole() != ConsoleType::Unknown;
}

ConsoleType effectiveSyncConsole(ConsoleType detectedConsole, ConsoleType savedTargetConsole) {
    const auto type = detectedConsole == ConsoleType::Unknown ? savedTargetConsole : detectedConsole;
    return isTargetConsole(type) ? type : ConsoleType::Unknown;
}

ConsoleType effectiveWorkspaceConsole(bool consoleOnline,
                                      ConsoleType detectedConsole,
                                      ConsoleType savedTargetConsole) {
    return effectiveSyncConsole(consoleOnline ? detectedConsole : ConsoleType::Unknown, savedTargetConsole);
}

QString remoteBinaryProbeCommand() {
    // Hakchi wrappers can redirect to RetroArch. Exclude unverified basenames
    // and inspect the actual executable, including symlinks into /usr/bin.
    // A slash disambiguates a negative result from any /bin filename.
    return QStringLiteral(R"sh(
names=$(ls -1 /bin 2>/dev/null) || exit 1
printf '%s\n' "$names" | sed '/^canoe-shvc$/d;/^kachikachi$/d' || exit 1
for name in canoe-shvc kachikachi; do
    path=$(command -v "$name" 2>/dev/null)
    if [ -f "$path" ] && [ -x "$path" ]; then
        magic=$(head -c 4 "$path" 2>/dev/null) || continue
        if [ "$magic" = "$(printf '\177ELF')" ]; then
            echo "$name"
            continue
        fi
    fi
    echo "missing/$name"
done
)sh");
}

bool builtInEmulatorAvailable(const QString& coreId, ConsoleType targetConsole,
                              const QSet<QString>& remoteBinaries) {
    if (!isTargetConsole(targetConsole)) return true;
    const bool canoe = coreId == QStringLiteral("canoe");
    if (!canoe && coreId != QStringLiteral("kachikachi")) return true;
    const QString name = canoe ? QStringLiteral("canoe-shvc") : QStringLiteral("kachikachi");
    if (remoteBinaries.contains(name)) return true;
    if (remoteBinaries.contains(QStringLiteral("missing/") + name)) return false;
    return canoe ? isSnes(targetConsole) : isNes(targetConsole);
}

QString builtInEmulatorMismatchNote(const QString& coreId,
                                    ConsoleType targetConsole,
                                    const QSet<QString>& remoteBinaries) {
    if (builtInEmulatorAvailable(coreId, targetConsole, remoteBinaries)) {
        return {};
    }
    if (coreId == QStringLiteral("canoe")) {
        return QStringLiteral("Canoe is not available on this console; select a RetroArch SNES core instead.");
    }
    if (coreId == QStringLiteral("kachikachi")) {
        return QStringLiteral("Kachikachi is not available on this console; select a RetroArch NES core instead.");
    }
    return {};
}

} // namespace hakchi::core
