#include "tasks/SyncTasks.h"
#include "games/TarBuilder.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTimeZone>
#include <cmath>

namespace hakchi::tasks {

bool SyncFileInfo::matches(const SyncFileInfo& other) const {
    return relativePath == other.relativePath
        && fileSize == other.fileSize
        && std::abs(mtimeUnixSec - other.mtimeUnixSec) < 3;
}

QVector<SyncFileInfo> SyncTasks::parseRemoteStatOutput(const QString& output) {
    QVector<SyncFileInfo> result;
    // Matches: "./000/CLV-U-ABCDE/CLV-U-ABCDE.desktop 412 2020-04-03 11:12:31.000000000 +0000"
    // or without timezone suffix (BusyBox stat)
    static const QRegularExpression re(
        QStringLiteral(R"(^(.*?) (\d+) (\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})(?:\.\d+)?(?: [+-]\d{4})?$)"),
        QRegularExpression::MultilineOption);

    auto it = re.globalMatch(output);
    while (it.hasNext()) {
        auto m = it.next();
        SyncFileInfo info;
        info.relativePath = m.captured(1);
        info.fileSize = m.captured(2).toLongLong();
        QDateTime dt = QDateTime::fromString(m.captured(3), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        dt.setTimeZone(QTimeZone::utc());
#else
        dt.setTimeSpec(Qt::UTC);
#endif
        info.mtimeUnixSec = dt.isValid() ? dt.toSecsSinceEpoch() : 0;
        result.push_back(std::move(info));
    }
    return result;
}

namespace {
constexpr int64_t kGeneratedAssetMtime = 1585912351; // Stable timestamp so generated folder/fallback entries don't re-upload unnecessarily

struct FallbackCoverPngs {
    QByteArray mainPng;
    QByteArray smallPng;
};

const FallbackCoverPngs& defaultGameCoverPngs() {
    static const FallbackCoverPngs cached = []() {
        FallbackCoverPngs out;
        QImage img(204, 204, QImage::Format_RGB32);
        img.fill(QColor(0x2a, 0x2e, 0x36));
        const QRgb border = qRgb(0x45, 0x4b, 0x58);
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                if (x < 4 || x >= img.width() - 4 || y < 4 || y >= img.height() - 4) {
                    img.setPixel(x, y, border);
                }
            }
        }
        QBuffer b1(&out.mainPng);
        b1.open(QIODevice::WriteOnly);
        img.save(&b1, "PNG");

        const QImage smallImg = img.scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QBuffer b2(&out.smallPng);
        b2.open(QIODevice::WriteOnly);
        smallImg.save(&b2, "PNG");
        return out;
    }();
    return cached;
}

QString findFolderImagesDir() {
    QStringList searchDirs = {
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/folder_images"),
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/data/folder_images"),
    };
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        searchDirs << QDir::cleanPath(appDir + QStringLiteral("/../data/folder_images"))
                   << QDir::cleanPath(appDir + QStringLiteral("/data/folder_images"));
    }
    for (const QString& gen : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        searchDirs << QDir(gen).filePath(QStringLiteral("cloverkit/data/folder_images"))
                   << QDir(gen).filePath(QStringLiteral("cloverkit/folder_images"));
    }
    searchDirs << QStringLiteral("/usr/share/cloverkit/data/folder_images")
               << QStringLiteral("/usr/share/cloverkit/folder_images");
    for (const QString& dir : searchDirs) {
        if (QDir(dir).exists()) {
            return dir;
        }
    }
    return {};
}

bool loadFolderIconPngs(const QString& iconPath, QByteArray& mainPngOut, QByteArray& smallPngOut) {
    mainPngOut.clear();
    smallPngOut.clear();
    if (iconPath.isEmpty()) return false;
    QImage img(iconPath);
    if (img.isNull()) return false;

    const QImage mainImg = (img.width() <= 204 && img.height() <= 204)
        ? img
        : img.scaled(204, 204, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QImage smallImg = img.scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation);

    QBuffer b1(&mainPngOut);
    b1.open(QIODevice::WriteOnly);
    mainImg.save(&b1, "PNG");

    QBuffer b2(&smallPngOut);
    b2.open(QIODevice::WriteOnly);
    smallImg.save(&b2, "PNG");
    return !mainPngOut.isEmpty();
}

QByteArray makeFolderDesktop(const QString& folderCode,
                             const QString& label,
                             const QString& targetMenu,
                             bool hasIcon = false) {
    const QString iconLine = hasIcon
        ? QStringLiteral("/var/games/%1/%1.png").arg(folderCode)
        : QString();
    QString text = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Exec=/bin/chmenu %1\n"
        "Path=/var/saves/%2\n"
        "Name=%3\n"
        "Icon=%4\n\n"
        "[X-CLOVER Game]\n"
        "Code=%2\n"
        "TestID=777\n"
        "ID=0\n"
        "Players=1\n"
        "Simultaneous=0\n"
        "ReleaseDate=9999-99-99\n"
        "SaveCount=0\n"
        "SortRawTitle=%3\n"
        "SortRawPublisher=ZZZZZZZZZZ\n"
        "Copyright=\n")
        .arg(targetMenu, folderCode, label, iconLine);
    return text.toUtf8();
}

void appendFolderEntry(QVector<SyncFileInfo>& set,
                       const QString& menuDir,
                       const QString& folderCode,
                       const QString& label,
                       const QString& targetMenu,
                       int64_t folderMtime,
                       const QString& customIconPath = {},
                       bool isBack = false) {
    QByteArray iconPng;
    QByteArray smallPng;
    bool hasIcon = loadFolderIconPngs(customIconPath, iconPng, smallPng);
    if (!hasIcon) {
        const QString stockDir = findFolderImagesDir();
        if (!stockDir.isEmpty()) {
            const QString stockIcon = QDir(stockDir).filePath(
                isBack ? QStringLiteral("folder_back.png") : QStringLiteral("folder.png"));
            hasIcon = loadFolderIconPngs(stockIcon, iconPng, smallPng);
        }
    }

    SyncFileInfo desktopEntry;
    desktopEntry.relativePath = QStringLiteral("./%1/%2/%2.desktop").arg(menuDir, folderCode);
    desktopEntry.inlineData = makeFolderDesktop(folderCode, label, targetMenu, hasIcon);
    desktopEntry.fileSize = desktopEntry.inlineData.size();
    desktopEntry.mtimeUnixSec = folderMtime;
    set.push_back(std::move(desktopEntry));

    if (hasIcon) {
        SyncFileInfo iconEntry;
        iconEntry.relativePath = QStringLiteral("./%1/%2/%2.png").arg(menuDir, folderCode);
        iconEntry.inlineData = std::move(iconPng);
        iconEntry.fileSize = iconEntry.inlineData.size();
        iconEntry.mtimeUnixSec = folderMtime;
        set.push_back(std::move(iconEntry));

        if (!smallPng.isEmpty()) {
            SyncFileInfo smallEntry;
            smallEntry.relativePath = QStringLiteral("./%1/%2/%2_small.png").arg(menuDir, folderCode);
            smallEntry.inlineData = std::move(smallPng);
            smallEntry.fileSize = smallEntry.inlineData.size();
            smallEntry.mtimeUnixSec = folderMtime;
            set.push_back(std::move(smallEntry));
        }
    }
}

void appendGameFiles(QVector<SyncFileInfo>& set, const QString& folder, const games::GameEntry& game) {
    if (game.isOriginal || game.directory.isEmpty()) return;

    const QString mainPngRel = game.code + QStringLiteral(".png");
    const QString smallPngRel = game.code + QStringLiteral("_small.png");
    bool hasMainPng = false;
    bool hasSmallPng = false;
    QString mainPngLocalPath;
    int64_t mainPngMtime = kGeneratedAssetMtime;

    QDir gameDir(game.directory);
    QDirIterator it(game.directory, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        QFileInfo fi = it.fileInfo();
        QString relInsideGame = gameDir.relativeFilePath(fi.absoluteFilePath());
        if (relInsideGame == mainPngRel) {
            hasMainPng = true;
            mainPngLocalPath = fi.absoluteFilePath();
            mainPngMtime = fi.lastModified().toSecsSinceEpoch();
        } else if (relInsideGame == smallPngRel) {
            hasSmallPng = true;
        }

        SyncFileInfo info;
        info.relativePath = QStringLiteral("./%1/%2/%3").arg(folder, game.code, relInsideGame);
        info.fileSize = fi.size();
        info.mtimeUnixSec = fi.lastModified().toSecsSinceEpoch();
        info.localPath = fi.absoluteFilePath();
        set.push_back(std::move(info));
    }

    // clover-mcp stalls ~11s when a game's Icon=/var/games/<code>/<code>.png or _small.png is missing.
    // Emit inline fallback PNGs without modifying the user's PC library directory.
    if (!hasMainPng) {
        const auto& fallback = defaultGameCoverPngs();
        if (!fallback.mainPng.isEmpty()) {
            SyncFileInfo info;
            info.relativePath = QStringLiteral("./%1/%2/%3").arg(folder, game.code, mainPngRel);
            info.inlineData = fallback.mainPng;
            info.fileSize = info.inlineData.size();
            info.mtimeUnixSec = kGeneratedAssetMtime;
            set.push_back(std::move(info));
        }
    }

    if (!hasSmallPng) {
        QByteArray smallData;
        int64_t smallMtime = kGeneratedAssetMtime;
        if (hasMainPng && !mainPngLocalPath.isEmpty()) {
            QImage mainImg(mainPngLocalPath);
            if (!mainImg.isNull()) {
                const QImage scaled = mainImg.scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                QBuffer buf(&smallData);
                buf.open(QIODevice::WriteOnly);
                scaled.save(&buf, "PNG");
                if (!smallData.isEmpty()) {
                    smallMtime = mainPngMtime;
                }
            }
        }
        if (smallData.isEmpty()) {
            smallData = defaultGameCoverPngs().smallPng;
            smallMtime = kGeneratedAssetMtime;
        }
        if (!smallData.isEmpty()) {
            SyncFileInfo info;
            info.relativePath = QStringLiteral("./%1/%2/%3").arg(folder, game.code, smallPngRel);
            info.inlineData = std::move(smallData);
            info.fileSize = info.inlineData.size();
            info.mtimeUnixSec = smallMtime;
            set.push_back(std::move(info));
        }
    }
}

void buildCustomFolderRecursive(const games::FolderNode& node,
                                const QString& menuId,
                                int& nextMenuNum,
                                int& nextFolderCodeNum,
                                const QMap<QString, const games::GameEntry*>& selectedByCode,
                                QSet<QString>& placedCodes,
                                QVector<SyncFileInfo>& set,
                                int64_t folderMtime) {
    // Add subfolder entries
    for (const auto& sub : node.subfolders) {
        const QString childMenu = QStringLiteral("%1").arg(nextMenuNum++, 3, 10, QLatin1Char('0'));
        const QString folderCode = QStringLiteral("CLV-S-%1").arg(nextFolderCodeNum++, 5, 10, QLatin1Char('0'));

        appendFolderEntry(set, menuId, folderCode, sub.name, childMenu, folderMtime, sub.iconPath, false);

        // Back button inside childMenu pointing to menuId
        appendFolderEntry(set, childMenu, QStringLiteral("CLV-S-00000"), QStringLiteral("Back"),
                          menuId, folderMtime, {}, true);

        buildCustomFolderRecursive(sub, childMenu, nextMenuNum, nextFolderCodeNum,
                                   selectedByCode, placedCodes, set, folderMtime);
    }

    // Add games explicitly assigned to this folder
    for (const QString& code : node.gameCodes) {
        auto it = selectedByCode.constFind(code);
        if (it != selectedByCode.constEnd()) {
            appendGameFiles(set, menuId, *it.value());
            placedCodes.insert(code);
        }
    }
}

void mapCustomFolderMenusRecursive(const games::FolderNode& node,
                                   const QString& menuId,
                                   int& nextMenuNum,
                                   QHash<QString, QString>& menuByCode) {
    for (const auto& sub : node.subfolders) {
        const QString childMenu = QStringLiteral("%1").arg(nextMenuNum++, 3, 10, QLatin1Char('0'));
        mapCustomFolderMenusRecursive(sub, childMenu, nextMenuNum, menuByCode);
    }
    for (const QString& code : node.gameCodes) {
        if (!menuByCode.contains(code)) {
            menuByCode.insert(code, menuId);
        }
    }
}
} // namespace

QVector<SyncFileInfo> SyncTasks::buildLocalSyncSet(const games::GameLibrary& library, const SyncOptions& opts) {
    QVector<const games::GameEntry*> selectedGames;
    QVector<const games::GameEntry*> selectedOriginals;
    QVector<const games::GameEntry*> selectedCustom;
    for (const auto& g : library.games()) {
        if (!g.selected || library.isPendingDelete(g.code)) continue;
        selectedGames.push_back(&g);
        if (g.isOriginal) {
            selectedOriginals.push_back(&g);
        } else if (!g.directory.isEmpty()) {
            selectedCustom.push_back(&g);
        }
    }

    QVector<SyncFileInfo> set;
    const int64_t folderMtime = kGeneratedAssetMtime;

    if (opts.customFolders.enabled) {
        QMap<QString, const games::GameEntry*> selectedByCode;
        for (const auto* g : selectedGames) {
            selectedByCode.insert(g->code, g);
        }
        int nextMenuNum = 1;
        int nextFolderCodeNum = 1;
        QSet<QString> placedCodes;
        buildCustomFolderRecursive(opts.customFolders.root, QStringLiteral("000"),
                                   nextMenuNum, nextFolderCodeNum,
                                   selectedByCode, placedCodes, set, folderMtime);
        // Any selected custom game not assigned to a folder goes into Home (000)
        for (const auto* g : selectedGames) {
            if (!placedCodes.contains(g->code)) {
                appendGameFiles(set, QStringLiteral("000"), *g);
            }
        }
        return set;
    }

    // Hakchi2-CE Original_Auto layout: never mix original built-in games with custom games.
    const bool hasOriginals = !selectedOriginals.isEmpty();
    const int customCount = selectedCustom.size();
    if (customCount == 0) {
        // Originals (if any) are linked directly into root 000/ by buildOriginalGamesLinkScript().
        return set;
    }

    const QString customRootMenu = hasOriginals ? QStringLiteral("001") : QStringLiteral("000");
    if (hasOriginals) {
        // All originals stay in root 000/; add "More games..." -> 001/ and "Back" -> 000/.
        appendFolderEntry(set, QStringLiteral("000"), QStringLiteral("CLV-S-00001"),
                          QStringLiteral("More games..."), QStringLiteral("001"), folderMtime, {}, false);
        appendFolderEntry(set, QStringLiteral("001"), QStringLiteral("CLV-S-00000"),
                          QStringLiteral("Back"), QStringLiteral("000"), folderMtime, {}, true);
    }

    const bool splitCustom = (opts.maxGamesPerFolder > 0 && customCount > opts.maxGamesPerFolder);
    if (!splitCustom) {
        for (const auto* game : selectedCustom) {
            appendGameFiles(set, customRootMenu, *game);
        }
        return set;
    }

    const int partsCount = (customCount + opts.maxGamesPerFolder - 1) / opts.maxGamesPerFolder;
    const int perPart = (customCount + partsCount - 1) / partsCount;
    const int numPages = (customCount + perPart - 1) / perPart;
    const int firstPageMenuNum = hasOriginals ? 2 : 1;

    for (int p = 0; p < numPages; ++p) {
        const int menuNum = firstPageMenuNum + p;
        const QString pageDir = QStringLiteral("%1").arg(menuNum, 3, 10, QLatin1Char('0'));
        const QString folderCode = QStringLiteral("CLV-S-%1").arg(menuNum, 5, 10, QLatin1Char('0'));

        appendFolderEntry(set, customRootMenu, folderCode, QStringLiteral("Page %1").arg(p + 1),
                          pageDir, folderMtime, {}, false);
        appendFolderEntry(set, pageDir, QStringLiteral("CLV-S-00000"), QStringLiteral("Back"),
                          customRootMenu, folderMtime, {}, true);
    }

    for (int idx = 0; idx < customCount; ++idx) {
        const int menuNum = firstPageMenuNum + (idx / perPart);
        const QString folder = QStringLiteral("%1").arg(menuNum, 3, 10, QLatin1Char('0'));
        appendGameFiles(set, folder, *selectedCustom[idx]);
    }
    return set;
}

QString SyncTasks::resolveOriginalGamesSquashFsPath(const core::ConsoleInfo& info) {
    if (core::isMd(info.detectedConsole)) {
        return {};
    }
    auto isSafeAbsPath = [](const QString& p) {
        if (!p.startsWith(QLatin1Char('/'))) return false;
        if (p.contains(QLatin1Char('\n')) || p.contains(QLatin1Char('\r'))) return false;
        const QStringList parts = p.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (parts.isEmpty()) return false;
        for (const QString& part : parts) {
            if (part == QStringLiteral(".") || part == QStringLiteral("..")) return false;
        }
        return true;
    };
    auto stripTrailingSlashes = [](QString p) {
        while (p.size() > 1 && p.endsWith(QLatin1Char('/'))) {
            p.chop(1);
        }
        return p;
    };

    if (info.canInteract) {
        const QString sq = stripTrailingSlashes(info.squashFsPath.trimmed());
        const QString gp = stripTrailingSlashes(info.originalGamesPath.trimmed());
        if (isSafeAbsPath(sq) && isSafeAbsPath(gp)) {
            if (gp == sq || gp.startsWith(sq + QLatin1Char('/'))) {
                return gp;
            }
            return sq + gp;
        }
    }
    return core::gamesSquashFsPath(info.detectedConsole);
}

QString SyncTasks::buildOriginalGamesLinkScript(const QString& uploadPath,
                                                const QString& origBase,
                                                const games::GameLibrary& library,
                                                const SyncOptions& opts) {
    if (uploadPath.isEmpty()) {
        return {};
    }
    QString normalizedOrigBase = origBase.trimmed();
    while (normalizedOrigBase.size() > 1 && normalizedOrigBase.endsWith(QLatin1Char('/'))) {
        normalizedOrigBase.chop(1);
    }

    if (normalizedOrigBase.isEmpty() || normalizedOrigBase == QStringLiteral("/")) {
        return QStringLiteral("exit 1\n");
    }

    const QString escapedUploadPath = core::escapeShellArg(uploadPath);
    const QString escapedOrigBase = core::escapeShellArg(normalizedOrigBase);

    // 1. Remove stale/broken/ELOOP/misplaced top-level CLV-P-* symlinks (depth 1..2, no extension).
    // 2. Remove stale Hakchi/CloverKit CLV-P-* stub directories (depth 1..2) ONLY when they contain
    //    at least one symlink into origBase or /var/squashfs and ONLY symlinks or CLV-P-*.desktop
    //    files — never touching real PS1 CLV-P-* game dirs or following symlinks into squashfs.
    QString script = QStringLiteral(
        "set -e\n"
        "orig_base=%1\n"
        "find %2 -mindepth 1 -maxdepth 2 -type l -name 'CLV-P-*' ! -name '*.*' -exec rm -f {} +\n"
        "find %2 -mindepth 1 -maxdepth 2 -type d -name 'CLV-P-*' ! -name '*.*' | while IFS= read -r d; do\n"
        "    has_squash_link=0\n"
        "    safe=1\n"
        "    for e in \"$d\"/* \"$d\"/.*; do\n"
        "        base=\"${e##*/}\"\n"
        "        case \"$base\" in .|..) continue ;; esac\n"
        "        if [ ! -e \"$e\" ] && [ ! -L \"$e\" ]; then continue; fi\n"
        "        if [ -L \"$e\" ]; then\n"
        "            target=$(readlink \"$e\" 2>/dev/null) || target=\n"
        "            if [ -n \"$orig_base\" ]; then\n"
        "                case \"$target\" in \"$orig_base\"/*|/var/squashfs/*) has_squash_link=1 ;; esac\n"
        "            else\n"
        "                case \"$target\" in /var/squashfs/*) has_squash_link=1 ;; esac\n"
        "            fi\n"
        "        elif [ -f \"$e\" ] && [ ! -d \"$e\" ]; then\n"
        "            case \"$base\" in\n"
        "                CLV-P-*.desktop) ;;\n"
        "                *) safe=0; break ;;\n"
        "            esac\n"
        "        else\n"
        "            safe=0\n"
        "            break\n"
        "        fi\n"
        "    done\n"
        "    if [ \"$has_squash_link\" = 1 ] && [ \"$safe\" = 1 ]; then\n"
        "        find \"$d\" -mindepth 1 -maxdepth 1 \\( -type l -o -type f -name 'CLV-P-*.desktop' \\) -exec rm -f {} +\n"
        "        rmdir \"$d\"\n"
        "    fi\n"
        "done\n")
        .arg(escapedOrigBase, escapedUploadPath);

    QVector<const games::GameEntry*> selectedGames;
    for (const auto& g : library.games()) {
        if (g.selected && !library.isPendingDelete(g.code)) {
            selectedGames.push_back(&g);
        }
    }
    QHash<QString, QString> customMenuByCode;
    if (opts.customFolders.enabled) {
        int nextMenuNum = 1;
        mapCustomFolderMenusRecursive(opts.customFolders.root, QStringLiteral("000"),
                                      nextMenuNum, customMenuByCode);
    }

    QString checks;
    QString linkCalls;
    for (const auto* g : selectedGames) {
        if (!g->isOriginal || g->code.isEmpty()) continue;
        // In auto mode (Original_Auto), all selected originals stay directly in root 000/.
        const QString folder = opts.customFolders.enabled
            ? customMenuByCode.value(g->code, QStringLiteral("000"))
            : QStringLiteral("000");
        const QString targetDir = uploadPath + QLatin1Char('/') + folder;
        const QString source = core::escapeShellArg(normalizedOrigBase + QLatin1Char('/') + g->code);
        checks += QStringLiteral("check_orig %1\n").arg(source);
        linkCalls += QStringLiteral("link_orig %1 %2\n")
                         .arg(source, core::escapeShellArg(targetDir + QLatin1Char('/') + g->code));
    }

    if (!linkCalls.isEmpty()) {
        // Validate the entire selection before the first cleanup, including later pages.
        script.prepend(QStringLiteral(R"sh(set -e
check_orig() {
    dir="$1"
    launcher="$dir/${dir##*/}.desktop"
    if [ ! -d "$dir" ] || [ ! -r "$dir" ] || [ ! -x "$dir" ] ||
       [ ! -f "$launcher" ] || [ ! -s "$launcher" ] || [ ! -r "$launcher" ]; then
        echo "Missing or unreadable original game: $dir" >&2
        exit 1
    fi
    # Stock SNES, NES and Famicom Disk System payloads.
    payload_found=0
    for ext in sfrom nes qd; do
        rom="$dir/${dir##*/}.$ext"
        if [ -f "$rom" ] && [ -s "$rom" ] && [ -r "$rom" ]; then
            payload_found=1
            break
        fi
    done
    [ "$payload_found" = 1 ] || { echo "Missing original game data: $dir" >&2; exit 1; }
    for asset in "$dir"/*; do
        [ -r "$asset" ] || { echo "Unreadable original asset: $asset" >&2; exit 1; }
    done
}
)sh") + checks);

        // clover-mcp ignores top-level CLV-P-* symlinks (checks DT_DIR), so each original game
        // must be a real directory containing symlinks to squashfs assets and a copied .desktop file.
        script += QStringLiteral(
            "link_orig() {\n"
            "    src=\"$1\"\n"
            "    dst=\"$2\"\n"
            "    check_orig \"$src\"\n"
            "    if [ -L \"$dst\" ]; then rm -f \"$dst\"; fi\n"
            "    mkdir -p \"$dst\"\n"
            "    for entry in \"$src\"/*; do\n"
            "        if [ ! -e \"$entry\" ] && [ ! -L \"$entry\" ]; then continue; fi\n"
            "        name=\"${entry##*/}\"\n"
            "        case \"$name\" in\n"
            "            *.desktop)\n"
            "                if [ -f \"$entry\" ]; then\n"
            "                    rm -f \"$dst/$name\"\n"
            "                    cp -f \"$entry\" \"$dst/$name\"\n"
            "                    chmod 644 \"$dst/$name\" 2>/dev/null || true\n"
            "                else\n"
            "                    ln -sfn \"$entry\" \"$dst/$name\"\n"
            "                fi\n"
            "                ;;\n"
            "            *)\n"
            "                ln -sfn \"$entry\" \"$dst/$name\"\n"
            "                ;;\n"
            "        esac\n"
            "    done\n"
            "}\n");
        script += linkCalls;
    }
    return script;
}

QString SyncTasks::buildStaleFolderCleanupScript(const QString& uploadPath,
                                                 const QVector<SyncFileInfo>& localSet) {
    if (uploadPath.isEmpty()) {
        return {};
    }
    QStringList desiredFolders;
    QSet<QString> seen;
    for (const auto& lf : localSet) {
        const QStringList parts = lf.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (parts.size() >= 4 && parts[0] == QStringLiteral(".")
            && parts[2].startsWith(QStringLiteral("CLV-S-"))) {
            const QString key = parts[1] + QLatin1Char('/') + parts[2];
            if (!seen.contains(key)) {
                seen.insert(key);
                desiredFolders.push_back(key);
            }
        }
    }
    desiredFolders.sort();

    const QString escapedUploadPath = core::escapeShellArg(uploadPath);
    QStringList escapedPatterns;
    for (const QString& key : desiredFolders) {
        escapedPatterns.push_back(core::escapeShellArg(key));
    }
    const QString keepDesired = escapedPatterns.isEmpty() ? QString()
        : QStringLiteral("        case \"$path\" in %1) continue ;; esac\n")
              .arg(escapedPatterns.join(QLatin1Char('|')));

    // Never recurse or follow symlinks. Only remove a matching chmenu launcher
    // and its optional icons when the directory contains nothing else.
    return QStringLiteral(R"sh(set -e
cd %1
for page in [0-9][0-9][0-9]; do
    [ -d "$page" ] && [ ! -L "$page" ] || continue
    for path in "$page"/CLV-S-[0-9][0-9][0-9][0-9][0-9]; do
        [ -d "$path" ] && [ ! -L "$path" ] || continue
%2        code="${path##*/}"
        launcher="$path/$code.desktop"
        [ -f "$launcher" ] && [ ! -L "$launcher" ] || continue
        grep -qx "Code=$code" "$launcher" || continue
        grep -qx 'Exec=/bin/chmenu [0-9][0-9][0-9]' "$launcher" || continue
        for file in "$path"/* "$path"/.*; do
            [ ! -L "$file" ] || continue 2
            [ -e "$file" ] || continue
            case "${file##*/}" in
                .|..) continue ;;
                "$code.desktop"|"$code.png"|"${code}_small.png") [ -f "$file" ] || continue 2 ;;
                *) continue 2 ;;
            esac
        done
        rm -f "$launcher" "$path/$code.png" "$path/${code}_small.png"
        rmdir "$path"
    done
done
)sh").arg(escapedUploadPath, keepDesired);
}

QSet<QString> SyncTasks::listRemoteGameCodes(core::HakchiManager* mgr) {
    QSet<QString> codes;
    if (!mgr || !mgr->shell()->isOnline()) return codes;

    const QString remotePath = mgr->info().remoteGameSyncPath;
    const QString cmd = QStringLiteral(
        R"sh(find %1 -name 'CLV-*.desktop' -exec basename {} .desktop \; 2>/dev/null)sh")
        .arg(core::escapeShellArg(remotePath));

    try {
        const QString out = mgr->shell()->executeSimple(cmd, 4000, false);
        for (const QString& line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QString code = line.trimmed();
            if (code.startsWith(QStringLiteral("CLV-"))) {
                codes.insert(code);
            }
        }
    } catch (...) {
    }
    return codes;
}

RemoteGameFiles SyncTasks::listRemoteGameFiles(core::HakchiManager* mgr) {
    RemoteGameFiles files;
    if (!mgr || !mgr->shell()->isOnline()) return files;

    const QString basePath = mgr->info().remoteGameSyncPath;
    const QString sysCode = mgr->info().systemCode;
    QString cmd;
    if (!sysCode.isEmpty()) {
        const QString sysSub = basePath + QLatin1Char('/') + sysCode;
        cmd = QStringLiteral(
            R"sh(d=%1; [ -d %2 ] && d=%2; cd "$d" 2>/dev/null && find . -type f -exec stat -c '%n %s %y' {} +)sh")
            .arg(core::escapeShellArg(basePath), core::escapeShellArg(sysSub));
    } else {
        cmd = QStringLiteral(
            R"sh(cd %1 2>/dev/null && find . -type f -exec stat -c '%n %s %y' {} +)sh")
            .arg(core::escapeShellArg(basePath));
    }

    try {
        const QString raw = mgr->shell()->executeSimple(cmd, 15000, false);
        const QVector<SyncFileInfo> remoteSet = parseRemoteStatOutput(raw);
        for (const auto& rf : remoteSet) {
            const QStringList parts = rf.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            // Expected: [".", "000", "CLV-U-XXXXX", "file..."]
            if (parts.size() < 4 || parts[0] != QStringLiteral(".")) continue;
            const QString& code = parts[2];
            if (!code.startsWith(QStringLiteral("CLV-"))
                || code.startsWith(QStringLiteral("CLV-S-"))
                || code.startsWith(QStringLiteral("CLV-P-"))) {
                continue;
            }
            const QString relInside = parts.mid(3).join(QLatin1Char('/'));
            auto& gameMap = files[code];
            const auto existing = gameMap.constFind(relInside);
            if (existing == gameMap.constEnd() || rf.mtimeUnixSec >= existing->mtimeUnixSec) {
                gameMap.insert(relInside, rf);
            }
        }
    } catch (...) {
    }
    return files;
}

bool SyncTasks::isGameModifiedOnRemote(const games::GameEntry& game,
                                       const RemoteGameFiles& remoteFiles) {
    if (game.isOriginal || game.directory.isEmpty()) return false;
    const auto remIt = remoteFiles.constFind(game.code);
    if (remIt == remoteFiles.constEnd()) return false;
    const auto& remFiles = remIt.value();

    QVector<SyncFileInfo> expected;
    appendGameFiles(expected, QStringLiteral("000"), game);

    const QString prefix = QStringLiteral("./000/%1/").arg(game.code);
    for (const auto& ef : expected) {
        const QString relInside = ef.relativePath.startsWith(prefix)
            ? ef.relativePath.mid(prefix.size())
            : ef.relativePath;
        const auto rfIt = remFiles.constFind(relInside);
        if (rfIt == remFiles.constEnd()) return true;
        if (rfIt->fileSize != ef.fileSize) return true;
        if (std::abs(rfIt->mtimeUnixSec - ef.mtimeUnixSec) >= 3) return true;
    }
    return expected.size() != remFiles.size();
}

bool SyncTasks::cacheOriginalBoxArt(core::HakchiManager* mgr,
                                    games::GameLibrary* library,
                                    core::TaskContext& ctx) {
    if (!mgr->shell()->isOnline() || core::isMd(mgr->info().detectedConsole)) {
        return true;
    }

    QString gamesCloverPath = mgr->shell()->executeSimple(
        QStringLiteral(R"sh(hakchi eval 'echo "$squashfs$gamepath"')sh"), 2000, false);
    if (gamesCloverPath.isEmpty()
        || mgr->shell()->executeSimple(
               QStringLiteral(R"sh([ -d %1 ] && echo YES || echo NO)sh").arg(core::escapeShellArg(gamesCloverPath)),
               2000, false)
               != QStringLiteral("YES")) {
        gamesCloverPath = resolveOriginalGamesSquashFsPath(mgr->info());
    }
    if (gamesCloverPath.isEmpty()) {
        return false;
    }

    const QString cacheRoot = library->cacheDir();
    QDir().mkpath(cacheRoot);

    ctx.setStatus(QStringLiteral("Caching original box art..."));
    QTemporaryFile tmpTar;
    if (!tmpTar.open()) return false;

    int64_t bytesRead = 0;
    const QString cmd = QStringLiteral("cd %1 && tar -c CLV-P-*/*.png 2>/dev/null").arg(core::escapeShellArg(gamesCloverPath));
    int rc = mgr->shell()->executeStream(
        cmd,
        {},
        [&](const char* data, size_t len) -> bool {
            if (tmpTar.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) return false;
            bytesRead += static_cast<int64_t>(len);
            ctx.setProgress(bytesRead, 0);
            return true;
        },
        nullptr,
        0,
        false,
        nullptr,
        [&ctx]() { return ctx.isCancelled(); });

    tmpTar.flush();
    if (rc != 0 || bytesRead == 0) {
        return false;
    }

    QProcess tarProc;
    tarProc.start(QStringLiteral("tar"), {QStringLiteral("-xf"), tmpTar.fileName(), QStringLiteral("-C"), cacheRoot});
    if (!tarProc.waitForFinished(-1) || tarProc.exitStatus() != QProcess::NormalExit || tarProc.exitCode() != 0) {
        return false;
    }

    ctx.log(QStringLiteral("Cached original box art (%1 KB).").arg(bytesRead / 1024));
    return true;
}

bool SyncTasks::importGamesFromConsole(core::HakchiManager* mgr,
                                       games::GameLibrary* library,
                                       core::TaskContext& ctx,
                                       bool onlyMissing) {
    if (!library) return false;
    return importGamesFromConsole(mgr, library->libraryDir(), ctx, onlyMissing);
}

bool SyncTasks::importGamesFromConsole(core::HakchiManager* mgr,
                                       const QString& libraryDir,
                                       core::TaskContext& ctx,
                                       bool onlyMissing) {
    if (!mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    const QString basePath = mgr->info().remoteGameSyncPath;
    const QString sysCode = mgr->info().systemCode;

    // Prefer Linked Sync .storage directory when present (contains all real game folders without symlink clutter)
    QString sourcePath = basePath;
    const QStringList candidates = {
        sysCode.isEmpty() ? QString() : (basePath + QLatin1Char('/') + sysCode + QStringLiteral("/.storage")),
        basePath + QStringLiteral("/.storage"),
        sysCode.isEmpty() ? QString() : (basePath + QLatin1Char('/') + sysCode),
    };
    for (const QString& cand : candidates) {
        if (cand.isEmpty()) continue;
        // Skip empty leftover .storage directories (must contain at least one custom CLV-*.desktop)
        const QString checkCmd = QStringLiteral(
            R"sh(if [ -d %1 ] && find %1 -name 'CLV-*.desktop' 2>/dev/null | grep -vE '/CLV-[SP]-' | grep -q .; then echo YES; else echo NO; fi)sh")
            .arg(core::escapeShellArg(cand));
        if (mgr->shell()->executeSimple(checkCmd, 4000, false) == QStringLiteral("YES")) {
            sourcePath = cand;
            break;
        }
    }

    ctx.setStatus(QStringLiteral("Importing games from console..."));
    ctx.log(QStringLiteral("Reading games from %1...").arg(sourcePath));

    QTemporaryFile tmpTar;
    if (!tmpTar.open()) {
        ctx.log(QStringLiteral("Failed to create temporary archive."));
        return false;
    }

    int64_t bytesRead = 0;
    const QString cmd = QStringLiteral("tar -cC %1 .").arg(core::escapeShellArg(sourcePath));
    int rc = mgr->shell()->executeStream(
        cmd,
        {},
        [&](const char* data, size_t len) -> bool {
            if (tmpTar.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                return false;
            }
            bytesRead += static_cast<int64_t>(len);
            ctx.setProgress(bytesRead, 0);
            return true;
        },
        nullptr,
        0,
        true,
        nullptr,
        [&ctx]() { return ctx.isCancelled(); });

    tmpTar.flush();
    if (rc != 0 || bytesRead == 0) {
        ctx.log(QStringLiteral("No games found on console."));
        return false;
    }

    ctx.setStatus(QStringLiteral("Extracting games into local library..."));

    QString stagingDir = QDir::temp().filePath(QStringLiteral("hakchi-import-%1").arg(QDateTime::currentMSecsSinceEpoch()));
    QDir().mkpath(stagingDir);

    QProcess tarProc;
    tarProc.start(QStringLiteral("tar"), {QStringLiteral("-xf"), tmpTar.fileName(), QStringLiteral("-C"), stagingDir});
    if (!tarProc.waitForFinished(-1) || tarProc.exitStatus() != QProcess::NormalExit || tarProc.exitCode() != 0) {
        QDir(stagingDir).removeRecursively();
        ctx.log(QStringLiteral("Failed to extract games archive."));
        return false;
    }

    int importedCount = 0;
    // Include QDir::Hidden so `.storage/` subdirectories are never skipped!
    QDirIterator it(stagingDir, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QString dirPath = it.next();
        QFileInfo dirInfo(dirPath);
        if (dirInfo.isSymLink()) continue;

        QString dirName = dirInfo.fileName();
        // Skip folder entries (CLV-S-*) and stock built-in games (CLV-P-*)
        if (!dirName.startsWith(QStringLiteral("CLV-"))
            || dirName.startsWith(QStringLiteral("CLV-S-"))
            || dirName.startsWith(QStringLiteral("CLV-P-"))) {
            continue;
        }
        if (!QFile::exists(QDir(dirPath).filePath(dirName + QStringLiteral(".desktop")))) continue;

        QString destDir = QDir(libraryDir).filePath(dirName);
        if (onlyMissing && QDir(destDir).exists()) {
            continue;
        }
        QDir(destDir).removeRecursively();
        if (QDir().rename(dirPath, destDir)) {
            ++importedCount;
        } else {
            QDir().mkpath(destDir);
            QDirIterator copyIt(dirPath, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            while (copyIt.hasNext()) {
                QString srcFile = copyIt.next();
                QString rel = QDir(dirPath).relativeFilePath(srcFile);
                QString dstFile = QDir(destDir).filePath(rel);
                QDir().mkpath(QFileInfo(dstFile).absolutePath());
                QFile::copy(srcFile, dstFile);
            }
            ++importedCount;
        }
    }

    QDir(stagingDir).removeRecursively();
    ctx.log(QStringLiteral("Imported %1 custom game(s) from console.").arg(importedCount));
    return true;
}

bool SyncTasks::syncToConsole(core::HakchiManager* mgr,
                              const games::GameLibrary& library,
                              core::TaskContext& ctx,
                              const SyncOptions& opts) {
    if (!mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    const QVector<SyncFileInfo> localSet = buildLocalSyncSet(library, opts);
    int64_t totalLocalBytes = 0;
    for (const auto& f : localSet) {
        totalLocalBytes += f.fileSize;
    }

    QString uploadPath = mgr->info().remoteGameSyncPath;
    if (opts.separateGameStorage && !mgr->info().systemCode.isEmpty()) {
        uploadPath += QLatin1Char('/') + mgr->info().systemCode;
    }
    ctx.setStatus(QStringLiteral("Checking free space..."));
    mgr->refreshMemoryStats();
    const int64_t avail =
        mgr->info().memoryStats.availableForGames(mgr->info().detectedConsole, opts.separateGameStorage);
    if (avail >= 0 && totalLocalBytes > avail) {
        ctx.log(QStringLiteral("Not enough free space on console (need %1 MB, available %2 MB).")
                    .arg(totalLocalBytes / (1024.0 * 1024.0), 0, 'f', 1)
                    .arg(avail / (1024.0 * 1024.0), 0, 'f', 1));
        return false;
    }

    // Always restore UI & remount games even if an error occurs
    auto finishTransfer = [&]() {
        try {
            if (mgr->shell()->isOnline()) {
                mgr->shell()->executeSimple(QStringLiteral("hakchi overmount_games; uistart"), 4000, false);
                mgr->refreshMemoryStats();
            }
        } catch (...) {
        }
    };

    try {
        ctx.setStatus(QStringLiteral("Preparing console..."));
        mgr->showSplashScreen();
        mgr->shell()->executeSimple(QStringLiteral(R"sh(hakchi eval 'umount "$gamepath"')sh"), 3000, false);

        ctx.setStatus(QStringLiteral("Calculating differences..."));
        const QString escapedUploadPath = core::escapeShellArg(uploadPath);
        const QString statCmd = QStringLiteral(
            "mkdir -p %1 && cd %1 && find . -type f -exec stat -c '%n %s %y' {} +")
            .arg(escapedUploadPath);
        const QString remoteRaw = mgr->shell()->executeSimple(statCmd, 15000, true);
        const QVector<SyncFileInfo> remoteSet = parseRemoteStatOutput(remoteRaw);

        QHash<QString, SyncFileInfo> remoteByPath;
        for (const auto& f : remoteSet) remoteByPath.insert(f.relativePath, f);

        // 1. Remove ONLY custom games that are explicitly unchecked in the local library
        QStringList uncheckedCodes;
        for (const auto& g : library.games()) {
            if (!g.isOriginal && !g.selected) {
                uncheckedCodes << g.code;
            }
        }
        if (!uncheckedCodes.isEmpty()) {
            ctx.setStatus(QStringLiteral("Removing %1 unchecked game(s)...").arg(uncheckedCodes.size()));
            QStringList namePreds;
            namePreds.reserve(uncheckedCodes.size());
            for (const QString& code : uncheckedCodes) {
                namePreds << QStringLiteral("-name %1").arg(core::escapeShellArg(code));
            }
            const QString rmCmd = QStringLiteral(R"sh(find %1 \( %2 \) -exec rm -rf {} + 2>/dev/null || true)sh")
                                      .arg(escapedUploadPath, namePreds.join(QStringLiteral(" -o ")));
            const int rmRc = mgr->shell()->execute(rmCmd, {}, nullptr, nullptr, 15000, false);
            if (rmRc != 0) {
                ctx.log(QStringLiteral("Warning: failed to remove one or more unchecked games (exit %1).").arg(rmRc));
            }
        }

        // 1b. Move games on-console when only their folder index changed (avoids full ROM re-upload)
        // Map "<code >" -> "<folder>" from remoteSet (skipping CLV-S-* / CLV-P-* / unchecked games)
        const QSet<QString> uncheckedSet(uncheckedCodes.begin(), uncheckedCodes.end());
        QHash<QString, QString> remoteFolderByCode;
        QHash<QString, QHash<QString, SyncFileInfo>> remoteFilesByGame;
        for (const auto& rf : remoteSet) {
            const QStringList parts = rf.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            // Expected: [".", "000", "CLV-U-XXXXX", "file..."]
            if (parts.size() < 4 || parts[0] != QStringLiteral(".")) continue;
            const QString& folder = parts[1];
            const QString& code = parts[2];
            if (!code.startsWith(QStringLiteral("CLV-"))
                || code.startsWith(QStringLiteral("CLV-S-"))
                || code.startsWith(QStringLiteral("CLV-P-"))
                || uncheckedSet.contains(code)) {
                continue;
            }
            if (!remoteFolderByCode.contains(code)) {
                remoteFolderByCode.insert(code, folder);
            }
            if (remoteFolderByCode.value(code) == folder) {
                const QString relInside = parts.mid(3).join(QLatin1Char('/'));
                remoteFilesByGame[code].insert(relInside, rf);
            }
        }

        QHash<QString, QString> localFolderByCode;
        QHash<QString, QVector<SyncFileInfo>> localFilesByGame;
        for (const auto& lf : localSet) {
            const QStringList parts = lf.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            if (parts.size() < 4 || parts[0] != QStringLiteral(".")) continue;
            const QString& folder = parts[1];
            const QString& code = parts[2];
            if (!code.startsWith(QStringLiteral("CLV-"))
                || code.startsWith(QStringLiteral("CLV-S-"))
                || code.startsWith(QStringLiteral("CLV-P-"))) {
                continue;
            }
            localFolderByCode.insert(code, folder);
            localFilesByGame[code].push_back(lf);
        }

        QSet<QString> movedCodes;
        QString mvScript;
        QStringList mvCandidates;
        for (auto it = localFolderByCode.constBegin(); it != localFolderByCode.constEnd(); ++it) {
            const QString& code = it.key();
            const QString& dstFolder = it.value();
            const auto remIt = remoteFolderByCode.constFind(code);
            if (remIt == remoteFolderByCode.constEnd() || remIt.value() == dstFolder) {
                continue;
            }
            const QString& srcFolder = remIt.value();
            const auto& localFiles = localFilesByGame.value(code);
            const auto& remFiles = remoteFilesByGame.value(code);
            if (localFiles.isEmpty() || localFiles.size() != remFiles.size()) {
                continue;
            }
            bool allMatch = true;
            for (const auto& lf : localFiles) {
                const QStringList parts = lf.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
                const QString relInside = parts.mid(3).join(QLatin1Char('/'));
                const auto rfIt = remFiles.constFind(relInside);
                if (rfIt == remFiles.constEnd()
                    || rfIt->fileSize != lf.fileSize
                    || std::abs(rfIt->mtimeUnixSec - lf.mtimeUnixSec) >= 3) {
                    allMatch = false;
                    break;
                }
            }
            if (!allMatch) continue;

            const QString srcPath = QStringLiteral("./%1/%2").arg(srcFolder, code);
            const QString dstParent = QStringLiteral("./%1").arg(dstFolder);
            const QString dstPath = QStringLiteral("./%1/%2").arg(dstFolder, code);
            mvScript += QStringLiteral("mkdir -p %1 && [ ! -e %2 ] && mv %3 %2 && echo MOVED:%4\n")
                            .arg(core::escapeShellArg(dstParent),
                                 core::escapeShellArg(dstPath),
                                 core::escapeShellArg(srcPath),
                                 code);
            mvCandidates << code;
        }

        if (!mvCandidates.isEmpty()) {
            ctx.setStatus(QStringLiteral("Moving %1 shifted game(s)...").arg(mvCandidates.size()));
            const QString fullMv = QStringLiteral("cd %1 && {\n%2}\n").arg(escapedUploadPath, mvScript);
            QByteArray mvOut;
            mgr->shell()->execute(QStringLiteral("sh"), fullMv.toUtf8(), &mvOut, nullptr, 15000, false);
            const QSet<QString> candidateSet(mvCandidates.begin(), mvCandidates.end());
            for (const QByteArray& line : mvOut.split('\n')) {
                if (line.startsWith("MOVED:")) {
                    const QString code = QString::fromUtf8(line.mid(6)).trimmed();
                    if (candidateSet.contains(code)) {
                        movedCodes.insert(code);
                    }
                }
            }
            if (!movedCodes.isEmpty()) {
                ctx.log(QStringLiteral("Moved %1 game(s) between folders without re-uploading.").arg(movedCodes.size()));
            }
            if (movedCodes.size() < mvCandidates.size()) {
                ctx.log(QStringLiteral("Falling back to upload for %1 game(s) that could not be moved.")
                            .arg(mvCandidates.size() - movedCodes.size()));
            }
        }

        // 1c. Remove stale duplicate folders for checked custom games (e.g. old folder left behind by earlier syncs)
        QSet<QString> staleDupDirs;
        for (const auto& rf : remoteSet) {
            const QStringList parts = rf.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            if (parts.size() < 4 || parts[0] != QStringLiteral(".")) continue;
            const QString& folder = parts[1];
            const QString& code = parts[2];
            if (movedCodes.contains(code) && folder == remoteFolderByCode.value(code)) {
                continue;
            }
            const auto localIt = localFolderByCode.constFind(code);
            if (localIt != localFolderByCode.constEnd() && localIt.value() != folder) {
                staleDupDirs.insert(QStringLiteral("./%1/%2").arg(folder, code));
            }
        }
        if (!staleDupDirs.isEmpty()) {
            QStringList rmArgs;
            rmArgs.reserve(staleDupDirs.size());
            for (const QString& d : staleDupDirs) {
                rmArgs << core::escapeShellArg(d);
            }
            const QString dupCmd = QStringLiteral("cd %1 && rm -rf %2")
                                       .arg(escapedUploadPath, rmArgs.join(QLatin1Char(' ')));
            mgr->shell()->execute(dupCmd, {}, nullptr, nullptr, 15000, false);
            ctx.log(QStringLiteral("Cleaned up %1 stale duplicate game folder(s).").arg(staleDupDirs.size()));
        }

        // 1d. Remove stale CLV-S-* navigation folders not present in the current layout
        const QString staleFolderScript = buildStaleFolderCleanupScript(uploadPath, localSet);
        mgr->shell()->execute(QStringLiteral("sh"), staleFolderScript.toUtf8(), nullptr, nullptr, 10000, true);

        // 2. Upload new/modified files for checked games
        QVector<SyncFileInfo> toUpload;
        for (const auto& lf : localSet) {
            if (!movedCodes.isEmpty()) {
                const QStringList parts = lf.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
                if (parts.size() >= 4 && parts[0] == QStringLiteral(".") && movedCodes.contains(parts[2])) {
                    continue;
                }
            }
            auto it = remoteByPath.constFind(lf.relativePath);
            if (it == remoteByPath.constEnd() || !lf.matches(*it)) {
                toUpload.push_back(lf);
            }
        }

        if (toUpload.isEmpty()) {
            ctx.log(QStringLiteral("Console is already up to date (0 files to upload)."));
        } else {
            ctx.setStatus(QStringLiteral("Packing %1 file(s)...").arg(toUpload.size()));
            games::TarBuilder tar;
            for (const auto& f : toUpload) {
                if (ctx.isCancelled()) {
                    finishTransfer();
                    return false;
                }
                if (!f.inlineData.isEmpty()) {
                    tar.addFile(f.relativePath, f.inlineData, f.mtimeUnixSec);
                } else {
                    tar.addFileFromDisk(f.relativePath, f.localPath);
                }
            }
            QByteArray tarPayload = tar.finish();

            ctx.setStatus(QStringLiteral("Synchronizing games..."));
            ctx.log(QStringLiteral("Uploading %1 file(s) (%2 MB)...")
                        .arg(toUpload.size())
                        .arg(tarPayload.size() / (1024.0 * 1024.0), 0, 'f', 2));

            mgr->shell()->executeStream(
                QStringLiteral("tar -xC %1").arg(core::escapeShellArg(uploadPath)),
                tarPayload,
                nullptr,
                nullptr,
                0,
                true,
                [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
                [&ctx]() { return ctx.isCancelled(); });
        }

        // 3. Clean stale/broken/misplaced CLV-P-* symlinks & stub dirs, then populate real dirs for originals
        const QString origBase = resolveOriginalGamesSquashFsPath(mgr->info());
        if (!origBase.isEmpty()) {
            ctx.setStatus(QStringLiteral("Linking original games..."));
            const QString linkScript = buildOriginalGamesLinkScript(uploadPath, origBase, library, opts);
            mgr->shell()->execute(QStringLiteral("sh"), linkScript.toUtf8(), nullptr, nullptr, 20000, true);
        }

        // 4. Clean up empty game directories (BusyBox find lacks -empty / -delete)
        ctx.setStatus(QStringLiteral("Cleaning up..."));
        mgr->shell()->executeSimple(
            QStringLiteral(R"sh(find %1 -mindepth 1 -depth -type d -exec rmdir {} + 2>/dev/null || true)sh").arg(escapedUploadPath),
            5000, false);

        finishTransfer();
        ctx.log(QStringLiteral("Synchronization complete."));
        return true;
    } catch (...) {
        finishTransfer();
        throw;
    }
}

bool SyncTasks::removeGameFromConsole(core::HakchiManager* mgr,
                                      const QString& gameCode,
                                      core::TaskContext& ctx) {
    if (!mgr->shell()->isOnline() || gameCode.isEmpty() || !gameCode.startsWith(QStringLiteral("CLV-"))) {
        return false;
    }

    const QString basePath = mgr->info().remoteGameSyncPath;
    ctx.setStatus(QStringLiteral("Removing %1 from console...").arg(gameCode));
    mgr->shell()->executeSimple(QStringLiteral(R"sh(hakchi eval 'umount "$gamepath"')sh"), 3000, false);

    const QString rmCmd = QStringLiteral(
        R"sh(find %1 -name %2 -exec rm -rf {} + 2>/dev/null || true)sh")
        .arg(core::escapeShellArg(basePath), core::escapeShellArg(gameCode));
    mgr->shell()->executeSimple(rmCmd, 10000, false);

    mgr->shell()->executeSimple(QStringLiteral("hakchi overmount_games; uistart"), 4000, false);
    mgr->refreshMemoryStats();
    ctx.log(QStringLiteral("Removed %1 from console.").arg(gameCode));
    return true;
}

bool SyncTasks::exportToDirectory(const games::GameLibrary& library,
                                  const QString& exportRootDir,
                                  core::TaskContext& ctx,
                                  const SyncOptions& opts) {
    const QString gamesTarget = QDir(exportRootDir).filePath(QStringLiteral("hakchi/games"));
    QDir().mkpath(gamesTarget);

    const QVector<SyncFileInfo> localSet = buildLocalSyncSet(library, opts);
    int64_t totalBytes = 0;
    for (const auto& f : localSet) totalBytes += f.fileSize;

    ctx.setStatus(QStringLiteral("Exporting games..."));
    int64_t copiedBytes = 0;

    for (const auto& f : localSet) {
        if (ctx.isCancelled()) return false;
        QString rel = f.relativePath;
        if (rel.startsWith(QStringLiteral("./"))) rel.remove(0, 2);

        QString destPath = QDir(gamesTarget).filePath(rel);
        QFileInfo dstInfo(destPath);
        if (dstInfo.exists()
            && dstInfo.size() == f.fileSize
            && std::abs(dstInfo.lastModified().toSecsSinceEpoch() - f.mtimeUnixSec) < 3) {
            copiedBytes += f.fileSize;
            ctx.setProgress(copiedBytes, totalBytes);
            continue;
        }

        QDir().mkpath(dstInfo.absolutePath());
        QFile::remove(destPath);
        if (!f.inlineData.isEmpty()) {
            QFile out(destPath);
            if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
            out.write(f.inlineData);
        } else if (opts.linkedExport) {
            // Linked export: store single copy in hakchi/games/.storage/<code/file> and symlink into folder
            const int firstSlash = rel.indexOf(QLatin1Char('/'));
            const QString storageRel = (firstSlash > 0) ? rel.mid(firstSlash + 1) : rel;
            const QString storagePath = QDir(gamesTarget).filePath(QStringLiteral(".storage/") + storageRel);
            QFileInfo storageInfo(storagePath);
            if (!storageInfo.exists() || storageInfo.size() != f.fileSize) {
                QDir().mkpath(storageInfo.absolutePath());
                QFile::remove(storagePath);
                if (!QFile::copy(f.localPath, storagePath)) {
                    ctx.log(QStringLiteral("Failed to copy %1").arg(rel));
                    return false;
                }
            }
            const QString relTarget = QDir(QFileInfo(destPath).absolutePath()).relativeFilePath(storagePath);
            if (!QFile::link(relTarget, destPath)) {
                // Fallback to direct copy on filesystems without symlink support (e.g. FAT32),
                // removing the unused .storage copy so files are not duplicated twice.
                if (!QFile::copy(storagePath, destPath)) {
                    ctx.log(QStringLiteral("Failed to link/copy %1").arg(rel));
                    return false;
                }
                QFile::remove(storagePath);
            }
        } else if (!QFile::copy(f.localPath, destPath)) {
            ctx.log(QStringLiteral("Failed to copy %1").arg(rel));
            return false;
        }
        copiedBytes += f.fileSize;
        ctx.setProgress(copiedBytes, totalBytes);
    }

    ctx.log(QStringLiteral("Exported %1 file(s) to %2").arg(localSet.size()).arg(gamesTarget));
    return true;
}

} // namespace hakchi::tasks
