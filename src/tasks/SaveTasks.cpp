#include "tasks/SaveTasks.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>

namespace hakchi::tasks {

bool SaveTasks::isValidGameCode(const QString& code) {
    static const QRegularExpression kCodeRe(QStringLiteral("^CLV-[A-Za-z0-9_-]+$"));
    return kCodeRe.match(code).hasMatch();
}

QString SaveTasks::sanitizeFileName(const QString& name) {
    static const QRegularExpression kInvalid(QStringLiteral(R"re([/\\:*?"<>|\x00-\x1f])re"));
    QString cleaned = name;
    cleaned.remove(kInvalid);
    cleaned = cleaned.trimmed();
    return cleaned.isEmpty() ? QStringLiteral("save") : cleaned;
}

QVector<SaveEntry> SaveTasks::parseSaveListOutput(const QString& output,
                                                  const QMap<QString, QString>& gameNames) {
    QVector<SaveEntry> result;
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty()) continue;

        const int s1 = line.indexOf(QLatin1Char(' '));
        if (s1 <= 0) continue;
        const QString code = line.left(s1);

        const int s2 = line.indexOf(QLatin1Char(' '), s1 + 1);
        if (s2 <= s1 + 1) continue;
        bool okSize = false;
        const int64_t sizeKb = line.mid(s1 + 1, s2 - s1 - 1).toLongLong(&okSize);
        if (!okSize) continue;

        const int s3 = line.indexOf(QLatin1Char(' '), s2 + 1);
        if (s3 <= s2 + 1) continue;
        QString flags = line.mid(s2 + 1, s3 - s2 - 1);
        flags.replace(QStringLiteral("F-"), QString());
        flags.replace(QLatin1Char('-'), QLatin1Char(' '));
        flags = flags.trimmed();

        QString name = line.mid(s3 + 1).trimmed();
        if (name.isEmpty() || name == QStringLiteral("UNKNOWN")) {
            name = gameNames.value(code, QStringLiteral("Unknown Game"));
        }

        SaveEntry entry;
        entry.code = code;
        entry.name = name;
        entry.sizeKb = sizeKb;
        entry.flags = flags;
        result.push_back(std::move(entry));
    }

    std::sort(result.begin(), result.end(), [](const SaveEntry& a, const SaveEntry& b) {
        int cmp = QString::compare(a.name, b.name, Qt::CaseInsensitive);
        return cmp != 0 ? (cmp < 0) : (a.code < b.code);
    });
    return result;
}

QVector<SaveEntry> SaveTasks::listSaves(core::HakchiManager* mgr,
                                        const QMap<QString, QString>& gameNames,
                                        QString* errorOut) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        if (errorOut) *errorOut = QStringLiteral("Console is not connected.");
        return {};
    }

    // 1:1 with Hakchi2-CE SaveStateManager.cs LoadSaveStatesList()
    const QString script = QStringLiteral(R"sh(
savespath=/var/saves
gamestorage=$(hakchi findGameSyncStorage 2>/dev/null)
find -L "$savespath" -mindepth 1 -maxdepth 1 -type d -name "CLV-*" 2>/dev/null | sed 's#.*/##' | while read code ; do
  flags=F
  [ -f "$savespath/$code/save.sram" ] && flags=${flags}-S
  [ -f "$savespath/$code/cartridge.sram" ] && [ $(wc -c <"$savespath/$code/cartridge.sram") -gt 20 ] && flags=${flags}-S
  [ -f "$savespath/$code/1.state" ] && flags=${flags}-1
  [ -d "$savespath/$code/suspendpoint1" ] && flags=${flags}-1
  [ -f "$savespath/$code/2.state" ] && flags=${flags}-2
  [ -d "$savespath/$code/suspendpoint2" ] && flags=${flags}-2
  [ -f "$savespath/$code/3.state" ] && flags=${flags}-3
  [ -d "$savespath/$code/suspendpoint3" ] && flags=${flags}-3
  [ -f "$savespath/$code/4.state" ] && flags=${flags}-4
  [ -d "$savespath/$code/suspendpoint4" ] && flags=${flags}-4
  if [ "$flags" != "F" ]; then
    size=$(du -d 0 "$savespath/$code" 2>/dev/null | awk '{ print $1 }')
    name=""
    if [ -n "$gamestorage" ]; then
      name=$(find -L "$gamestorage" -type f -name "$code.desktop" -exec cat {} + 2>/dev/null | sed -n 's/^Name=\(.*\)/\1/p' | head -n 1)
    fi
    [ -z "$name" ] && name=UNKNOWN
    echo "$code $size $flags $name"
  fi
done
)sh");

    try {
        QByteArray out;
        QByteArray err;
        int rc = mgr->shell()->execute(script, {}, &out, &err, 15000, false);
        if (rc != 0 && out.isEmpty()) {
            if (errorOut) {
                *errorOut = QStringLiteral("Failed to list saves (exit %1): %2")
                                .arg(rc)
                                .arg(QString::fromUtf8(err).trimmed());
            }
            return {};
        }
        return parseSaveListOutput(QString::fromUtf8(out), gameNames);
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = QString::fromUtf8(ex.what());
        return {};
    }
}

bool SaveTasks::exportSave(core::HakchiManager* mgr,
                           const QString& code,
                           const QString& destClvsPath,
                           core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }
    if (!isValidGameCode(code)) {
        ctx.log(QStringLiteral("Invalid game code: %1").arg(code));
        return false;
    }

    ctx.setStatus(QStringLiteral("Exporting save %1...").arg(code));
    ctx.setProgress(0, 0);

    QSaveFile outFile(destClvsPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        ctx.log(QStringLiteral("Cannot open %1 for writing.").arg(destClvsPath));
        return false;
    }

    int64_t totalBytes = 0;
    const QString cmd = QStringLiteral("cd /var/lib/clover/profiles/0 && tar -cz \"%1\"").arg(code);

    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            cmd,
            {},
            [&](const char* data, size_t len) -> bool {
                if (ctx.isCancelled()) return false;
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) return false;
                totalBytes += static_cast<int64_t>(len);
                ctx.setProgress(totalBytes, 0);
                return true;
            },
            nullptr,
            0,
            false,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.cancelWriting();
        if (ctx.isCancelled()) {
            ctx.log(QStringLiteral("Save export cancelled."));
            return false;
        }
        throw;
    }

    if (ctx.isCancelled()) {
        outFile.cancelWriting();
        ctx.log(QStringLiteral("Save export cancelled."));
        return false;
    }
    if (rc != 0 || totalBytes == 0) {
        outFile.cancelWriting();
        ctx.log(QStringLiteral("Failed to export save %1 (exit %2).").arg(code).arg(rc));
        return false;
    }
    if (!outFile.commit()) {
        ctx.log(QStringLiteral("Failed to finalize save file %1.").arg(destClvsPath));
        return false;
    }

    ctx.log(QStringLiteral("Exported save %1 to %2 (%3 bytes).")
                .arg(code, destClvsPath)
                .arg(totalBytes));
    return true;
}

bool SaveTasks::importSaves(core::HakchiManager* mgr,
                            const QStringList& clvsPaths,
                            core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }
    if (clvsPaths.isEmpty()) return true;

    const int totalFiles = clvsPaths.size();
    for (int i = 0; i < totalFiles; ++i) {
        if (ctx.isCancelled()) {
            ctx.log(QStringLiteral("Save import cancelled."));
            return false;
        }
        const QString& path = clvsPaths[i];
        QFile inFile(path);
        if (!inFile.open(QIODevice::ReadOnly)) {
            ctx.log(QStringLiteral("Cannot open %1 for reading.").arg(path));
            return false;
        }
        const QByteArray payload = inFile.readAll();
        inFile.close();

        const QString fileName = QFileInfo(path).fileName();
        ctx.setStatus(QStringLiteral("Importing %1 (%2/%3)...").arg(fileName).arg(i + 1).arg(totalFiles));

        int rc = mgr->shell()->execute(
            QStringLiteral("cd /var/lib/clover/profiles/0 && tar -xz"),
            payload,
            nullptr,
            nullptr,
            15000,
            false,
            [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); });

        if (rc != 0) {
            ctx.log(QStringLiteral("Failed to import %1 (exit %2).").arg(fileName).arg(rc));
            return false;
        }
        ctx.log(QStringLiteral("Imported save archive %1.").arg(fileName));
    }

    return true;
}

bool SaveTasks::deleteSaves(core::HakchiManager* mgr,
                            const QStringList& codes,
                            core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    const int total = codes.size();
    for (int i = 0; i < total; ++i) {
        if (ctx.isCancelled()) return false;
        const QString& code = codes[i];
        if (!isValidGameCode(code)) {
            ctx.log(QStringLiteral("Skipping invalid game code: %1").arg(code));
            continue;
        }
        ctx.setStatus(QStringLiteral("Deleting save %1 (%2/%3)...").arg(code).arg(i + 1).arg(total));
        ctx.setProgress(i, total);
        mgr->shell()->executeSimple(
            QStringLiteral("rm -rf /var/lib/clover/profiles/0/%1").arg(code), 5000, true);
        ctx.log(QStringLiteral("Deleted save folder for %1.").arg(code));
    }
    ctx.setProgress(total, total);
    return true;
}

bool SaveTasks::exportSaveItem(core::HakchiManager* mgr,
                               const QString& code,
                               int slot,
                               const QString& destPath,
                               core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }
    if (!isValidGameCode(code) || slot < 0 || slot > 4) {
        ctx.log(QStringLiteral("Invalid save item: %1 slot %2").arg(code).arg(slot));
        return false;
    }

    const QString label = (slot == 0) ? QStringLiteral("in-game save")
                                      : QStringLiteral("Slot %1").arg(slot);
    ctx.setStatus(QStringLiteral("Exporting %1 for %2...").arg(label, code));
    ctx.setProgress(0, 0);

    QSaveFile outFile(destPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        ctx.log(QStringLiteral("Cannot open %1 for writing.").arg(destPath));
        return false;
    }

    const QString cmd = (slot == 0)
        ? QStringLiteral(
              R"sh(d="/var/lib/clover/profiles/0/%1"; if [ -f "$d/cartridge.sram" ] && [ "$(wc -c < "$d/cartridge.sram")" -gt 20 ]; then cat "$d/cartridge.sram"; elif [ -f "$d/save.sram" ]; then cat "$d/save.sram"; elif [ -f "$d/cartridge.sram" ]; then cat "$d/cartridge.sram"; else exit 1; fi)sh")
              .arg(code)
        : QStringLiteral(
              R"sh(cd /var/lib/clover/profiles/0 && if [ -d "%1/suspendpoint%2" ]; then tar -cz "%1/suspendpoint%2"; else files=""; for f in "%1/%2.state" "%1/%2.png" "%1/%2.state.png"; do [ -e "$f" ] && files="$files $f"; done; [ -n "$files" ] && tar -cz $files; fi)sh")
              .arg(code)
              .arg(slot);

    int64_t totalBytes = 0;
    int rc = -1;
    try {
        rc = mgr->shell()->executeStream(
            cmd,
            {},
            [&](const char* data, size_t len) -> bool {
                if (ctx.isCancelled()) return false;
                if (outFile.write(data, static_cast<qint64>(len)) != static_cast<qint64>(len)) return false;
                totalBytes += static_cast<int64_t>(len);
                ctx.setProgress(totalBytes, 0);
                return true;
            },
            nullptr,
            0,
            false,
            nullptr,
            [&ctx]() { return ctx.isCancelled(); });
    } catch (...) {
        outFile.cancelWriting();
        if (ctx.isCancelled()) return false;
        throw;
    }

    if (ctx.isCancelled() || rc != 0 || totalBytes == 0) {
        outFile.cancelWriting();
        ctx.log(QStringLiteral("Failed to export %1 for %2 (exit %3).").arg(label, code).arg(rc));
        return false;
    }
    if (!outFile.commit()) {
        ctx.log(QStringLiteral("Failed to finalize %1.").arg(destPath));
        return false;
    }
    ctx.log(QStringLiteral("Exported %1 for %2 to %3 (%4 bytes).").arg(label, code, destPath).arg(totalBytes));
    return true;
}

bool SaveTasks::deleteSaveItem(core::HakchiManager* mgr,
                               const QString& code,
                               int slot,
                               core::TaskContext& ctx) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }
    if (!isValidGameCode(code) || slot < 0 || slot > 4) {
        ctx.log(QStringLiteral("Invalid save item: %1 slot %2").arg(code).arg(slot));
        return false;
    }

    const QString label = (slot == 0) ? QStringLiteral("in-game save")
                                      : QStringLiteral("Slot %1").arg(slot);
    ctx.setStatus(QStringLiteral("Deleting %1 for %2...").arg(label, code));
    const QString cmd = (slot == 0)
        ? QStringLiteral(
              R"sh(rm -f "/var/lib/clover/profiles/0/%1/cartridge.sram" "/var/lib/clover/profiles/0/%1/save.sram" && { rmdir "/var/lib/clover/profiles/0/%1" 2>/dev/null || true; })sh")
              .arg(code)
        : QStringLiteral(
              R"sh(rm -rf "/var/lib/clover/profiles/0/%1/suspendpoint%2" "/var/lib/clover/profiles/0/%1/%2.state" "/var/lib/clover/profiles/0/%1/%2.png" "/var/lib/clover/profiles/0/%1/%2.state.png" && { rmdir "/var/lib/clover/profiles/0/%1" 2>/dev/null || true; })sh")
              .arg(code)
              .arg(slot);

    const int rc = mgr->shell()->execute(cmd, {}, nullptr, nullptr, 5000, false);
    if (rc != 0) {
        ctx.log(QStringLiteral("Failed to delete %1 for %2 (exit %3).").arg(label, code).arg(rc));
        return false;
    }
    ctx.log(QStringLiteral("Deleted %1 for %2.").arg(label, code));
    return true;
}

QVector<QImage> SaveTasks::fetchSaveThumbnails(core::HakchiManager* mgr, const QString& code) {
    QVector<QImage> images;
    const auto thumbs = fetchSaveSlotThumbnails(mgr, code);
    images.reserve(thumbs.size());
    for (const auto& t : thumbs) {
        images.push_back(t.image);
    }
    return images;
}

QVector<SaveSlotThumb> SaveTasks::fetchSaveSlotThumbnails(core::HakchiManager* mgr, const QString& code) {
    QVector<SaveSlotThumb> result;
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline() || !isValidGameCode(code)) {
        return result;
    }

    // Stream only .png files from the game's save folder as a tar archive (fast, avoids downloading large SRAM/state blobs)
    // Guard against empty find output because BusyBox xargs has no implicit -r.
    const QString cmd = QStringLiteral(
        R"sh(cd /var/lib/clover/profiles/0 && files=$(find "%1" -maxdepth 3 -name "*.png" 2>/dev/null); [ -n "$files" ] && tar -c $files 2>/dev/null)sh")
        .arg(code);

    QByteArray tarBytes;
    try {
        mgr->shell()->execute(cmd, {}, &tarBytes, nullptr, 8000, false);
    } catch (...) {
        return result;
    }
    if (tarBytes.isEmpty()) {
        return result;
    }

    QTemporaryDir tmpDir;
    if (!tmpDir.isValid()) return result;

    const QString tarPath = tmpDir.filePath(QStringLiteral("thumbs.tar"));
    QFile tf(tarPath);
    if (!tf.open(QIODevice::WriteOnly)) return result;
    tf.write(tarBytes);
    tf.close();

    QProcess proc;
    proc.start(QStringLiteral("tar"), {QStringLiteral("-xf"), tarPath, QStringLiteral("-C"), tmpDir.path()});
    if (!proc.waitForFinished(5000) || proc.exitCode() != 0) {
        return result;
    }

    static const QRegularExpression kSnesSlotRe(QStringLiteral("suspendpoint([1-4])"));
    static const QRegularExpression kNesSlotRe(QStringLiteral("^([1-4])(?:\\.state)?\\.png$"));
    const QDir rootDir(tmpDir.path());
    QStringList pngPaths;
    QDirIterator it(tmpDir.path(), {QStringLiteral("*.png")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        pngPaths.append(it.next());
    }
    pngPaths.sort();
    QSet<int> seenSlots;
    for (const QString& p : pngPaths) {
        QImage img(p);
        if (img.isNull()) continue;
        int slot = 0;
        const QString relPath = rootDir.relativeFilePath(p);
        if (const auto m = kSnesSlotRe.match(relPath); m.hasMatch()) {
            slot = m.captured(1).toInt();
        } else if (const auto nm = kNesSlotRe.match(QFileInfo(p).fileName()); nm.hasMatch()) {
            slot = nm.captured(1).toInt();
        }
        if (slot >= 1 && slot <= 4 && !seenSlots.contains(slot)) {
            seenSlots.insert(slot);
            result.push_back({slot, std::move(img)});
        }
    }
    std::sort(result.begin(), result.end(), [](const SaveSlotThumb& a, const SaveSlotThumb& b) {
        return a.slot < b.slot;
    });
    return result;
}

} // namespace hakchi::tasks
