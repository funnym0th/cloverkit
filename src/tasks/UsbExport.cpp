#include "tasks/UsbExport.h"
#include "tasks/UsbExportError_p.h"
#include "tasks/UsbLayout.h"
#include "tasks/UsbVolume.h"
#include "core/TargetConsole.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStorageInfo>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

namespace hakchi::tasks {
namespace {
const QString committed = QStringLiteral(".cloverkit-export.json");
const QString progress = QStringLiteral(".cloverkit-progress.json");
constexpr qint64 maxStateBytes = 32 * 1024 * 1024;

void require(bool ok, const QString& message) {
    if (!ok) throw std::runtime_error(message.toStdString());
}

void checkpoint(core::TaskContext& ctx) {
    require(!ctx.isCancelled(), QStringLiteral("USB export cancelled."));
}

void checkRelative(const QString& rel) {
    static const QRegularExpression pattern(QStringLiteral(R"(\A[0-9]{3,}/CLV-[A-Za-z0-9_-]+/.+\z)"));
    const QString error = QStringLiteral("Unsafe USB game path: %1").arg(rel);
    require(pattern.match(rel).hasMatch() && !rel.contains('\\') && !rel.contains(QChar::Null), error);
    require(!rel.section('/', 1, 1).startsWith("CLV-P-", Qt::CaseInsensitive), error);
    for (const auto& part : rel.split('/')) {
        require(!part.isEmpty() && !part.endsWith('.') && !part.endsWith(' ')
                && !part.contains(':') && !part.contains('\r') && !part.contains('\n'), error);
    }
}

struct stat identity(const QString& path) {
    struct stat st{};
    require(::lstat(QFile::encodeName(path).constData(), &st) == 0 && S_ISDIR(st.st_mode),
            QStringLiteral("USB folder unavailable: %1").arg(path));
    return st;
}

// Check even dangling links. Refuse non-regular files and nested mounts.
void checkPath(const UsbExportPlan& plan, const QString& path, bool directory = false) {
    const auto root = identity(plan.root);
    require(root.st_dev == plan.device && root.st_ino == plan.inode,
            QStringLiteral("USB destination changed. Preview again."));
    const QString rel = QDir(plan.root).relativeFilePath(path);
    require(!QDir::isAbsolutePath(rel) && !rel.split('/').contains(".."), "Path outside USB root.");
    QString current = plan.root;
    for (const auto& part : rel.split('/')) {
        current = QDir(current).filePath(part);
        struct stat st{};
        if (::lstat(QFile::encodeName(current).constData(), &st) != 0) {
            if (errno == ENOENT) return;
            throw std::runtime_error(QStringLiteral("Cannot inspect %1").arg(current).toStdString());
        }
        require(st.st_dev == plan.device && (current != path || directory ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode)),
                QStringLiteral("Unsafe USB destination: %1").arg(current));
    }
}

// Inspect the volume only on failure, while the temporary file still occupies space.
[[noreturn]] void writeFailed(const QSaveFile& file, int error, qint64 missing = 1) {
    const auto path = file.fileName();
    const auto available = QStorageInfo(QFileInfo(path).absolutePath()).bytesAvailable();
    throw std::runtime_error(detail::usbExportError(path, error, available, file.errorString(), missing).toStdString());
}

void makeDirectory(const QString& root, const QString& path) {
    errno = 0;
    if (!QDir().mkpath(path)) {
        const int error = errno;
        throw std::runtime_error(detail::usbExportError(path, error, QStorageInfo(root).bytesAvailable(),
                                                       "Cannot create the USB directory.").toStdString());
    }
}

void openOutput(QSaveFile& file) {
    errno = 0;
    if (!file.open(QIODevice::WriteOnly)) writeFailed(file, errno);
}

void writeBytes(QSaveFile& file, const char* data, qint64 size) {
    errno = 0;
    const auto written = file.write(data, size);
    if (written != size) writeFailed(file, errno, written < 0 ? size : size - written);
}

void commitOutput(QSaveFile& file) {
    errno = 0;
    if (!file.commit()) writeFailed(file, errno);
}

QByteArray transfer(const QString& path, core::TaskContext& ctx, QSaveFile* output = nullptr) {
    QFile file(path);
    const auto error = QStringLiteral("Cannot read %1").arg(path);
    require(QFileInfo(path).isFile() && !QFileInfo(path).isSymLink() && file.open(QIODevice::ReadOnly), error);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    while (true) {
        checkpoint(ctx);
        const qint64 n = file.read(buffer.data(), buffer.size());
        require(n >= 0, error);
        if (!n) break;
#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
        hash.addData(buffer.constData(), n);
#else
        hash.addData(QByteArrayView(buffer.constData(), n));
#endif
        if (output) writeBytes(*output, buffer.constData(), n);
    }
    return hash.result().toHex();
}

QByteArray existing(const UsbExportPlan& plan, const QString& rel, core::TaskContext& ctx) {
    const QString path = QDir(plan.base).filePath(rel);
    checkPath(plan, path);
    return QFileInfo::exists(path) ? transfer(path, ctx) : QByteArray{};
}

QByteArray readState(const UsbExportPlan& plan, const QString& name) {
    QFile file(QDir(plan.base).filePath(name));
    checkPath(plan, file.fileName());
    if (!file.exists()) return {};
    const QString error = QStringLiteral("Unreadable or invalid USB metadata: %1").arg(file.fileName());
    require(file.open(QIODevice::ReadOnly) && file.size() > 0 && file.size() <= maxStateBytes, error);
    const auto bytes = file.read(maxStateBytes + 1);
    require(bytes.size() == file.size(), error);
    return bytes;
}

QMap<QString, QByteArray> parseState(const QByteArray& bytes, const QString& system, bool pending) {
    QMap<QString, QByteArray> hashes;
    if (bytes.isEmpty()) return hashes;
    const auto doc = QJsonDocument::fromJson(bytes).object();
    const QString error = QStringLiteral("Invalid, incompatible or wrong-system USB export metadata. No changes made.");
    require(doc["version"].toInt() == 1 && doc["system"].toString() == system
            && doc["pending"].isBool() && doc["pending"].toBool() == pending && doc["files"].isArray(), error);
    static const QRegularExpression digest(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    QSet<QString> names;
    for (const auto& item : doc["files"].toArray()) {
        const auto obj = item.toObject();
        const QString path = obj["path"].toString();
        const QString hash = obj["sha256"].toString();
        checkRelative(path);
        require(!names.contains(path.toCaseFolded()) && digest.match(hash).hasMatch()
                && obj["size"].toInteger(-1) >= 0 && obj["mtime"].toInteger(-1) >= 0, error);
        names.insert(path.toCaseFolded());
        hashes.insert(path, hash.toLatin1());
    }
    return hashes;
}

void saveState(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    openOutput(file);
    writeBytes(file, bytes.constData(), bytes.size());
    commitOutput(file);
}
template<class Files>
qint64 largestSourceSize(const Files& files) {
    qint64 largest = 0;
    for (const auto& file : files) largest = qMax<qint64>(largest, file.fileSize);
    return largest;
}
} // namespace

qint64 UsbExportPlan::largestFileSize() const {
    return largestSourceSize(sources);
}

UsbExportPlan previewLibraryExport(const QString& root, core::ConsoleType target, const QString& libDir,
                                   const QSet<QString>& checked, const SyncOptions& opts, core::TaskContext& ctx) {
    checkpoint(ctx);
    require(core::isTargetConsole(target) && !libDir.isEmpty() && QFileInfo(libDir).isDir()
            && QFileInfo(libDir).isReadable(), "Cannot read the PC library or target console.");
    games::GameLibrary worker(games::LibraryRole::PcLibrary, libDir);
    worker.setConsoleType(target);
    require(!worker.isDeletionStateBusy() && !worker.isPendingDeleteStateDamaged()
            && !worker.isTombstoneStateDamaged(), "Cannot verify library deletion state. Retry USB export.");
    auto missing = checked;
    for (const auto& game : worker.games()) {
        if (game.isOriginal) continue;
        const bool selected = checked.contains(game.code);
        worker.setSelected(game.code, selected, false);
        if (!selected) continue;
        require(!QFileInfo(game.directory).isSymLink() && QFileInfo(game.directory).isReadable()
                && !worker.isPendingDelete(game.code), "Selected game unavailable. Preview USB export again.");
    }
    const auto files = SyncTasks::buildLocalSyncSet(worker, opts);
    for (const auto& file : files) {
        if (file.localPath.isEmpty()) continue;
        const QString code = file.relativePath.section('/', 2, 2);
        if (file.relativePath.section('/', 3) == code + ".desktop") missing.remove(code);
    }
    require(missing.isEmpty(), "Library changed. Preview USB export again.");
    return previewUsbExport(root, target, files, ctx);
}

UsbExportPlan previewUsbExport(const QString& root, core::ConsoleType target,
                               const QVector<SyncFileInfo>& files, core::TaskContext& ctx) {
    checkpoint(ctx);
    UsbExportPlan plan;
    require(!root.isEmpty() && core::isTargetConsole(target), "Select a USB folder and Nintendo target.");
    plan.root = QFileInfo(root).canonicalFilePath();
    const auto st = identity(plan.root);
    plan.device = st.st_dev;
    plan.inode = st.st_ino;
    plan.target = target;
    const auto volume = inspectUsbVolume(plan.root, largestSourceSize(files));
    require(volume.error.isEmpty(), volume.error);
    plan.filesystem = volume.filesystem;
    plan.compatibilityWarning = volume.warning;
    checkPath(plan, QDir(plan.root).filePath("hakchi/games"), true);
    plan.base = usbExportBase(plan.root, target);
    checkPath(plan, plan.base, true);
    const QString system = core::consoleTypeToSystemCode(target);
    plan.previous = readState(plan, committed);
    plan.journal = readState(plan, progress);
    const auto managed = parseState(plan.previous, system, false);
    // An interrupted run is never authority to delete files.
    parseState(plan.journal, system, true);
    QMap<QString, QString> names;
    for (auto it = managed.cbegin(); it != managed.cend(); ++it)
        names.insert(it.key().toCaseFolded(), it.key());

    QJsonArray entries;
    for (const auto& file : files) {
        checkpoint(ctx);
        QString path = file.relativePath;
        if (path.startsWith("./")) path.remove(0, 2);
        checkRelative(path);
        const auto folded = path.toCaseFolded();
        require(!plan.sources.contains(path) && names.value(folded, path) == path,
                QStringLiteral("Ambiguous USB path: %1").arg(path));
        names.insert(folded, path);
        plan.sources.insert(path, file);
        require(file.mtimeUnixSec >= 0 && file.fileSize >= 0 && (file.inlineData.isEmpty() ? QFileInfo(file.localPath).size()
                : file.inlineData.size()) == file.fileSize, "Export source size changed.");
        const auto hash = file.inlineData.isEmpty() ? transfer(file.localPath, ctx)
            : QCryptographicHash::hash(file.inlineData, QCryptographicHash::Sha256).toHex();
        plan.desired.insert(path, hash);
        entries.append(QJsonObject{{"path", path}, {"size", qint64(file.fileSize)},
                                   {"mtime", qint64(file.mtimeUnixSec)}, {"sha256", QString::fromLatin1(hash)}});
        const auto current = existing(plan, path, ctx);
        plan.before.insert(path, current);
        if (current == hash) {
            if (!managed.contains(path)) plan.adopted.append(path);
            continue;
        }
        if (current.isEmpty()) plan.additions.append(path);
        else {
            plan.updates.append(path);
            if (current != managed.value(path)) plan.conflicts.append(path);
        }
        plan.bytesToCopy += file.fileSize;
    }
    for (auto it = managed.cbegin(); it != managed.cend(); ++it) {
        checkpoint(ctx);
        if (plan.sources.contains(it.key())) continue;
        const auto current = existing(plan, it.key(), ctx);
        if (current.isEmpty()) continue;
        plan.before.insert(it.key(), current);
        plan.removals.append(it.key());
        if (current != it.value()) plan.conflicts.append(it.key());
    }
    plan.manifest = QJsonDocument(QJsonObject{{"version", 1}, {"pending", false},
        {"system", system}, {"files", entries}}).toJson(QJsonDocument::Compact);
    require(plan.manifest.size() <= maxStateBytes, "USB export manifest too large.");
    plan.available = QStorageInfo(plan.root).bytesAvailable();
    return plan;
}

void applyUsbExport(const UsbExportPlan& plan, bool approveConflicts, core::TaskContext& ctx) {
    checkpoint(ctx);
    require(plan.conflicts.isEmpty() || approveConflicts, "USB conflicts need explicit confirmation.");
    const auto volume = inspectUsbVolume(plan.root, plan.largestFileSize());
    require(volume.error.isEmpty(), volume.error);
    require(volume.filesystem == plan.filesystem && volume.warning == plan.compatibilityWarning,
            "USB filesystem changed. Preview again.");
    // Serialize writers without creating or reclaiming lock files on the drive.
    const int fd = ::open(QFile::encodeName(plan.root).constData(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    require(fd >= 0, "USB destination unavailable.");
    struct DirectoryLock {
        int fd;
        ~DirectoryLock() { ::close(fd); }
    } lock{fd};
    require(::flock(fd, LOCK_EX | LOCK_NB) == 0, "Cannot lock USB destination. Another export may be active.");
    const QDir base(plan.base);
    const QString manifestPath = base.filePath(committed);
    const QString journalPath = base.filePath(progress);
    checkPath(plan, plan.base, true);
    require(usbExportBase(plan.root, plan.target) == plan.base
            && readState(plan, committed) == plan.previous && readState(plan, progress) == plan.journal,
            "USB layout or metadata changed. Preview again.");
    const QStringList copies = plan.additions + plan.updates;
    auto checkUnchanged = [&](const QString& rel) {
        checkpoint(ctx);
        require(existing(plan, rel, ctx) == plan.before.value(rel),
                QStringLiteral("USB file changed since preview: %1").arg(rel));
    };
    for (auto it = plan.before.cbegin(); it != plan.before.cend(); ++it) checkUnchanged(it.key());
    if (copies.isEmpty() && plan.removals.isEmpty() && plan.previous == plan.manifest && plan.journal.isEmpty()) {
        ctx.log("USB games are already up to date.");
        return;
    }
    const auto available = QStorageInfo(plan.root).bytesAvailable();
    require(available >= 0, "Cannot check free space on the USB destination.");
    const auto needed = plan.bytesToCopy + 2 * plan.manifest.size();
    if (available < needed)
        throw std::runtime_error(detail::usbExportError(plan.root, 0, available, {}, needed).toStdString());
    checkPath(plan, plan.base, true);
    makeDirectory(plan.root, plan.base);
    auto journal = QJsonDocument::fromJson(plan.manifest).object();
    journal.insert("pending", true);
    const auto pendingBytes = QJsonDocument(journal).toJson(QJsonDocument::Compact);
    require(readState(plan, progress) == plan.journal && readState(plan, committed) == plan.previous,
            "USB metadata changed since preview.");
    saveState(journalPath, pendingBytes);
    qint64 copied = 0;
    for (const auto& rel : copies) {
        checkpoint(ctx);
        const auto source = plan.sources.value(rel);
        const QString path = base.filePath(rel);
        checkPath(plan, path);
        makeDirectory(plan.root, QFileInfo(path).absolutePath());
        checkPath(plan, path);
        QSaveFile out(path);
        openOutput(out);
        if (!source.inlineData.isEmpty()) {
            writeBytes(out, source.inlineData.constData(), source.inlineData.size());
        } else {
            require(transfer(source.localPath, ctx, &out) == plan.desired.value(rel),
                    QStringLiteral("Source changed during export: %1").arg(rel));
        }
        errno = 0;
        if (!out.flush()) writeFailed(out, errno);
        if (!out.setFileTime(QDateTime::fromSecsSinceEpoch(source.mtimeUnixSec), QFileDevice::FileModificationTime))
            throw std::runtime_error(QStringLiteral("Cannot set the USB file timestamp for %1.").arg(path).toStdString());
        checkUnchanged(rel);
        commitOutput(out);
        copied += source.fileSize;
        ctx.setProgress(copied, plan.bytesToCopy);
        ctx.log(QStringLiteral("Exported %1").arg(rel));
    }
    // Only retire old pages after all their replacements are present.
    for (auto it = plan.desired.cbegin(); it != plan.desired.cend(); ++it) {
        checkpoint(ctx);
        require(existing(plan, it.key(), ctx) == it.value(), "USB content verification failed.");
    }
    require(readState(plan, committed) == plan.previous && readState(plan, progress) == pendingBytes,
            "USB metadata changed during export.");
    for (const auto& rel : plan.removals) {
        checkUnchanged(rel);
        const QString path = base.filePath(rel);
        require(QFile::remove(path), QStringLiteral("Cannot remove %1").arg(path));
        ctx.log(QStringLiteral("Removed %1").arg(rel));
        QString parent = QFileInfo(path).absolutePath();
        while (parent != plan.base && QDir().rmdir(parent)) parent = QFileInfo(parent).absolutePath();
    }
    checkpoint(ctx);
    require(readState(plan, committed) == plan.previous && readState(plan, progress) == pendingBytes,
            "USB metadata changed during export.");
    saveState(manifestPath, plan.manifest);
    if (readState(plan, progress) != pendingBytes || !QFile::remove(journalPath)) ctx.log("USB games saved. Could not clear the progress file.");
    ctx.log(QStringLiteral("USB export complete. Copied %1, removed %2, adopted %3.")
            .arg(copies.size()).arg(plan.removals.size()).arg(plan.adopted.size()));
}

} // namespace hakchi::tasks
