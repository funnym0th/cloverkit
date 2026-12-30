#include "tasks/UsbLayout.h"
#include "core/TargetConsole.h"

#include <QDir>
#include <algorithm>

namespace hakchi::tasks {

bool isNumberedFolderName(const QString& name) {
    if (name.size() < 3) return false;
    for (QChar ch : name) {
        if (!ch.isDigit()) return false;
    }
    return true;
}

QStringList listNumberedFoldersSorted(const QString& baseDir) {
    QDir dir(baseDir);
    if (!dir.exists()) return {};
    QStringList names;
    const auto subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const QFileInfo& fi : subdirs) {
        const QString name = fi.fileName();
        if (isNumberedFolderName(name)) {
            names.append(name);
        }
    }
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
        const int ai = a.toInt();
        const int bi = b.toInt();
        if (ai != bi) return ai < bi;
        return a < b;
    });
    return names;
}

QString resolveUsbGamesBaseDir(const QString& usbRoot) {
    const QString rawGamesDir = QDir(usbRoot).filePath(QStringLiteral("hakchi/games"));
    QDir rawDir(rawGamesDir);
    if (!rawDir.exists()) {
        return rawGamesDir;
    }

    if (!listNumberedFoldersSorted(rawGamesDir).isEmpty()
        || !rawDir.entryList({QStringLiteral("CLV-*")}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks).isEmpty()) {
        return rawGamesDir;
    }

    QStringList separateSysBases;
    const auto subdirs = rawDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const QFileInfo& sub : subdirs) {
        const QString name = sub.fileName();
        if (name.startsWith(QLatin1Char('.'))
            || name.startsWith(QStringLiteral("CLV-"))
            || isNumberedFolderName(name)) {
            continue;
        }
        const QString subPath = sub.absoluteFilePath();
        if (!listNumberedFoldersSorted(subPath).isEmpty()
            || !QDir(subPath).entryList({QStringLiteral("CLV-*")}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks).isEmpty()) {
            separateSysBases.append(subPath);
        }
    }

    if (separateSysBases.size() == 1) {
        return separateSysBases.first();
    }
    return rawGamesDir;
}

// Never infer the target from a different system's games. Keep existing
// numbered exports in place, and isolate new drives by system code.
QString usbExportBase(const QString& usbRoot, core::ConsoleType target) {
    if (!core::isTargetConsole(target) || usbRoot.isEmpty()) return {};
    const QDir games(QDir(usbRoot).filePath(QStringLiteral("hakchi/games")));
    const QString system = games.filePath(core::consoleTypeToSystemCode(target));
    if (QFileInfo::exists(system) || QFileInfo(system).isSymLink()) return system;
    if (!listNumberedFoldersSorted(games.path()).isEmpty()
        || games.exists(QStringLiteral(".cloverkit-export.json"))
        || games.exists(QStringLiteral(".cloverkit-progress.json"))) return games.path();
    return system;
}

} // namespace hakchi::tasks
