#include "tasks/UsbImport.h"
#include "tasks/UsbLayout.h"
#include "core/TargetConsole.h"
#include "games/DeletionState.h"
#include "games/DesktopFile.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QStorageInfo>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hakchi::tasks {
namespace {
bool validGame(const QString& path, const QString& code) {
    if (!games::validateStagedGameDirectory(path, code)) return false;
    games::DesktopFile metadata;
    try {
        metadata = games::DesktopFile::loadFromFile(QDir(path).filePath(code + ".desktop"));
    } catch (const std::exception&) {
        return false;
    }
    return (metadata.code.isEmpty() || metadata.code == code) && !metadata.exec.trimmed().isEmpty()
        && !metadata.exec.trimmed().startsWith("/bin/chmenu");
}

void scanPage(const QDir& page, UsbImportScan& result, core::TaskContext* ctx) {
    if (!page.isReadable()) throw std::runtime_error("Unreadable USB game folder.");
    const auto entries = page.entryInfoList({"CLV-*"}, QDir::Dirs | QDir::NoDotAndDotDot
                                            | QDir::NoSymLinks | QDir::CaseSensitive, QDir::Name);
    for (const auto& entry : entries) {
        const QString code = entry.fileName();
        if (!games::isDeletionTrackableCode(code)) continue;
        const QString path = entry.absoluteFilePath();
        if (ctx && ctx->isCancelled()) return;
        if (!validGame(path, code)) {
            result.invalid.append(path);
            continue;
        }
        if (result.directories.contains(code)) result.duplicates.append(path);
        else result.directories.insert(code, path);
    }
}
} // namespace

UsbImportScan scanUsbGames(const QString& root, core::ConsoleType target, core::TaskContext* ctx) {
    if (!core::isTargetConsole(target) || root.isEmpty() || !QFileInfo(root).isDir())
        throw std::runtime_error("Choose a USB drive and a Nintendo target.");
    const QString canonical = QFileInfo(root).canonicalFilePath();
    if (canonical.isEmpty()) throw std::runtime_error("Cannot resolve the USB drive.");
    const QDir drive(canonical);
    const QDir games(drive.filePath("hakchi/games"));
    if (QFileInfo(drive.filePath("hakchi")).isSymLink() || QFileInfo(games.path()).isSymLink()
        || !games.exists() || !games.isReadable())
        throw std::runtime_error("Cannot read the USB hakchi/games directory safely.");

    // Prefer the selected system, then legacy shared games. Numbered pages
    // take precedence over flat copies. Never fall back to another system.
    UsbImportScan result;
    const QDir system(games.filePath(core::consoleTypeToSystemCode(target)));
    if (QFileInfo(system.path()).isSymLink())
        throw std::runtime_error("USB system directory is a symbolic link.");
    for (const auto& base : {system, games}) {
        if (!base.exists()) continue;
        for (const auto& page : listNumberedFoldersSorted(base.path())) {
            if (ctx && ctx->isCancelled()) return result;
            scanPage(QDir(base.filePath(page)), result, ctx);
        }
        scanPage(base, result, ctx);
    }
    return result;
}

namespace {
void check(bool ok, const QString& error) {
    if (!ok) throw std::runtime_error(error.toStdString());
}

void copyGame(const QString& source, const QString& stage, core::TaskContext& ctx) {
    namespace fs = std::filesystem;
    const fs::path base = QFile::encodeName(source).constData();
    check(QFileInfo(source).canonicalFilePath() == source, "USB source changed.");
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    for (const auto& item : fs::recursive_directory_iterator(base)) {
        if (ctx.isCancelled()) return;
        const auto status = item.symlink_status();
        if (fs::is_symlink(status)) continue;
        const QString path = QFile::decodeName(item.path().c_str());
        const QString relative = QFile::decodeName(item.path().lexically_relative(base).c_str());
        const QString dest = QDir(stage).filePath(relative);
        check(QFileInfo(path).canonicalFilePath() == path, "USB source changed.");
        if (fs::is_directory(status)) {
            check(QDir().mkdir(dest), "Cannot create a staging subdirectory.");
            continue;
        }
        check(fs::is_regular_file(status), "Unexpected special file on USB.");
        const int fd = ::open(item.path().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        check(fd >= 0, QStringLiteral("Cannot read %1").arg(relative));
        QFile input;
        if (!input.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
            ::close(fd);
            throw std::runtime_error("Cannot open USB input.");
        }
        struct stat st{};
        check(::fstat(fd, &st) == 0 && S_ISREG(st.st_mode), "Invalid USB source file.");
        QFile output(dest);
        check(output.open(QIODevice::WriteOnly | QIODevice::NewOnly), "Cannot stage game file.");
        while (!ctx.isCancelled()) {
            const auto n = input.read(buffer.data(), buffer.size());
            check(n >= 0, "USB read failed.");
            if (n == 0) break;
            check(output.write(buffer.constData(), n) == n, "PC library write failed.");
            ctx.setProgress(output.pos(), st.st_size);
        }
        if (ctx.isCancelled()) return;
        check(output.flush() && output.size() == st.st_size, "Incomplete USB copy.");
    }
}
} // namespace

QString UsbImportResult::summary() const {
    return QStringLiteral("USB import%1. Added %2, restored %3, kept %4 PC copies, duplicate entries %5, failed %6.")
        .arg(cancelled ? QStringLiteral(" cancelled") : QString())
        .arg(added.size()).arg(restored.size()).arg(kept.size()).arg(duplicates).arg(failed.size());
}

UsbImportResult importUsbGames(const QString& root, core::ConsoleType target,
                               const QString& libraryDir, core::TaskContext& ctx) {
    using Store = games::DeletionStateStore;
    const QString usb = QFileInfo(root).canonicalFilePath();
    const QString pc = QFileInfo(libraryDir).canonicalFilePath();
    check(!root.isEmpty() && !libraryDir.isEmpty() && !usb.isEmpty() && !pc.isEmpty()
          && QFileInfo(pc).isDir() && usb != "/" && pc != "/" && usb != pc
          && !pc.startsWith(usb + '/') && !usb.startsWith(pc + '/'),
          "Choose a USB source separate from the PC library.");
    // A picker can select a subfolder of a removable drive. Never stage
    // into another folder on that same drive, even via a symlink alias.
    const QStorageInfo sourceVolume(usb);
    const auto mount = sourceVolume.rootPath();
    if (mount.startsWith("/run/media/") || mount.startsWith("/media/") || mount.startsWith("/mnt/")) {
        check(sourceVolume.device() != QStorageInfo(pc).device(), "PC library is on the source drive.");
    }
    ctx.setStatus("Scanning USB games...");
    const auto scan = scanUsbGames(usb, target, &ctx);
    UsbImportResult result;
    result.duplicates = scan.duplicates.size();
    for (const auto& path : scan.duplicates) ctx.log("Skipped duplicate USB game " + path);
    for (const auto& path : scan.invalid) {
        result.failed.append(QFileInfo(path).fileName());
        ctx.log("Invalid or incomplete USB game " + path);
    }

    for (auto it = scan.directories.cbegin(); it != scan.directories.cend(); ++it) {
        if (ctx.isCancelled()) break;
        const QString code = it.key();
        const QString dest = QDir(pc).filePath(code);
        ctx.setStatus("Importing " + code);
        ctx.setProgress(0, 0);
        try {
            // A duplicate needs no space for a second ROM. Recheck existence
            // under the state lock in case another writer won the race.
            std::unique_ptr<QTemporaryDir> stage;
            QString stagedGame;
            if (!QFileInfo::exists(dest)) {
                stage = std::make_unique<QTemporaryDir>(QDir(pc).filePath(".usb-import-XXXXXX"));
                check(stage->isValid(), "Cannot create a staging directory in the PC library.");
                stagedGame = stage->filePath(code);
                check(QDir().mkdir(stagedGame), "Cannot stage the game directory.");
                copyGame(it.value(), stagedGame, ctx);
                if (ctx.isCancelled()) break;
                check(validGame(stagedGame, code), "Invalid staged game.");
            }
            QString error = "Library state unavailable or an import needs recovery.";
            bool busy = false;
            const bool ok = Store::withStateLockAndFreshDeletionState(pc, [&](const games::FreshDeletionSnapshot& state) {
                if (ctx.isCancelled() || state.isUnavailable()) return false;
                const QFileInfo journal(QDir(pc).filePath(".import-tx-" + code + ".json"));
                const QFileInfo existing(dest);
                if (journal.exists() || journal.isSymLink() || existing.isSymLink()) return false;
                const bool restore = state.pendingDeletes.contains(code) || state.tombstones.contains(code);
                if (existing.exists()) {
                    if (!existing.isDir() || !validGame(dest, code)) {
                        error = "The existing PC copy is incomplete. Resolve it before importing.";
                        return false;
                    }
                    if (!restore) {
                        result.kept.append(code);
                        return true;
                    }
                    if (!Store::restoreExistingAlreadyLocked(pc, code, state)) return false;
                } else {
                    if (!stage) return false;
                    QString retired, receipt;
                    if (!Store::publishRestoreAlreadyLocked(pc, code, stagedGame, state,
                                                          retired, receipt, error)) return false;
                }
                (restore ? result.restored : result.added).append(code);
                return true;
            }, &busy);
            if (!ok && ctx.isCancelled()) break;
            check(ok, busy ? QStringLiteral("Library busy.") : error);
            if (result.kept.contains(code)) ctx.log("Kept PC copy of " + code);
            else if (result.restored.contains(code)) ctx.log("Restored " + code);
            else ctx.log("Imported " + code);
        } catch (const std::exception& ex) {
            result.failed.append(code);
            ctx.log(QStringLiteral("Failed to import %1: %2").arg(code, QString::fromUtf8(ex.what())));
        }
    }
    result.cancelled = ctx.isCancelled();
    ctx.log(result.summary());
    return result;
}

} // namespace hakchi::tasks
