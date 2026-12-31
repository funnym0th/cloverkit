#include "games/DeletionState.h"
#include "games/DesktopFile.h"
#include "games/GameLibrary.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>
#include <sys/stat.h>
#include <cerrno>
#include <atomic>
#include <algorithm>

namespace hakchi::games {

namespace {

std::atomic<int> gLockTimeoutMs{5000};
constexpr int kStaleLockMs = 30000;
QMutex gWriteHookMutex;
DeletionStateStore::WriteHook gWriteHook;

bool allowWriteForPath(const QString& path) {
    DeletionStateStore::WriteHook hook;
    {
        QMutexLocker lock(&gWriteHookMutex);
        hook = gWriteHook;
    }
    return !hook || hook(path);
}

bool acquireStateLock(QLockFile& lock, const QString& libraryDir) {
    QDir().mkpath(libraryDir);
    lock.setStaleLockTime(kStaleLockMs);
    return lock.tryLock(gLockTimeoutMs.load());
}

void setBusyStatus(StateFileStatus* outStatus) {
    if (outStatus) {
        outStatus->damaged = false;
        outStatus->busy = true;
        outStatus->error = QStringLiteral("Library state is busy (locked by another process).");
    }
}

bool writeAtomically(const QString& path, const QByteArray& data) {
    if (!allowWriteForPath(path)) {
        return false;
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    if (f.write(data) != data.size()) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

bool writeWithBackup(const QString& path, const QString& backupPath, const QByteArray& data) {
    if (!writeAtomically(path, data)) {
        return false;
    }
    // Best-effort mirror to backup so last valid copy is always available
    writeAtomically(backupPath, data);
    return true;
}

bool parseCodeSetFile(const QString& path,
                      const QString& arrayKey,
                      QSet<QString>* outCodes,
                      StateFileStatus* outStatus) {
    if (outCodes) outCodes->clear();
    if (outStatus) *outStatus = {};

    const QFileInfo fi(path);
    if (!fi.exists()) {
        return true;
    }

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Cannot open %1: %2").arg(fi.fileName(), f.errorString());
        }
        return false;
    }

    const QByteArray raw = f.readAll();
    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
    if (parseErr.error != QJsonParseError::NoError) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Invalid JSON in %1: %2").arg(fi.fileName(), parseErr.errorString());
        }
        return false;
    }

    QJsonArray arr;
    if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        if (obj.contains(QStringLiteral("version"))) {
            const QJsonValue verVal = obj.value(QStringLiteral("version"));
            if (!verVal.isDouble() || verVal.toInt(-1) != 1) {
                if (outStatus) {
                    outStatus->damaged = true;
                    outStatus->error = QStringLiteral("Unsupported schema version in %1.").arg(fi.fileName());
                }
                return false;
            }
        }
        const QJsonValue listVal = obj.value(arrayKey);
        if (!listVal.isArray()) {
            if (outStatus) {
                outStatus->damaged = true;
                outStatus->error = QStringLiteral("Missing '%1' array in %2.").arg(arrayKey, fi.fileName());
            }
            return false;
        }
        arr = listVal.toArray();
    } else if (doc.isArray()) {
        arr = doc.array();
    } else {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Unexpected JSON root in %1.").arg(fi.fileName());
        }
        return false;
    }

    QSet<QString> parsed;
    for (const QJsonValue& v : arr) {
        if (!v.isString()) {
            if (outStatus) {
                outStatus->damaged = true;
                outStatus->error = QStringLiteral("Invalid entry in %1.").arg(fi.fileName());
            }
            return false;
        }
        const QString code = v.toString();
        if (isDeletionTrackableCode(code)) {
            parsed.insert(code);
        }
    }

    if (outCodes) *outCodes = std::move(parsed);
    return true;
}

QByteArray serializeCodeSet(const QString& arrayKey, const QSet<QString>& codes) {
    QStringList sorted;
    sorted.reserve(codes.size());
    for (const QString& code : codes) {
        if (isDeletionTrackableCode(code)) {
            sorted.append(code);
        }
    }
    sorted.sort();

    QJsonArray arr;
    for (const QString& code : sorted) {
        arr.append(code);
    }

    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(arrayKey, arr);
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

bool parsePendingDeletesFile(const QString& path,
                             QMap<QString, bool>* outMap,
                             StateFileStatus* outStatus) {
    if (outMap) outMap->clear();
    if (outStatus) *outStatus = {};

    const QFileInfo fi(path);
    if (!fi.exists()) {
        return true;
    }

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Cannot open %1: %2").arg(fi.fileName(), f.errorString());
        }
        return false;
    }

    const QByteArray raw = f.readAll();
    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
    if (parseErr.error != QJsonParseError::NoError) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Invalid JSON in %1: %2").arg(fi.fileName(), parseErr.errorString());
        }
        return false;
    }

    QMap<QString, bool> parsed;
    if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        if (obj.size() == 1 && obj.value(QStringLiteral("pending_delete")).isArray()) {
            const QJsonArray arr = obj.value(QStringLiteral("pending_delete")).toArray();
            for (const QJsonValue& v : arr) {
                if (!v.isString()) {
                    if (outStatus) {
                        outStatus->damaged = true;
                        outStatus->error = QStringLiteral("Invalid legacy entry in %1.").arg(fi.fileName());
                    }
                    return false;
                }
                const QString code = v.toString();
                if (isDeletionTrackableCode(code)) {
                    parsed.insert(code, true);
                }
            }
        } else {
            for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
                if (!it.value().isBool()) {
                    if (outStatus) {
                        outStatus->damaged = true;
                        outStatus->error = QStringLiteral("Invalid value for %1 in %2.").arg(it.key(), fi.fileName());
                    }
                    return false;
                }
                if (isDeletionTrackableCode(it.key())) {
                    parsed.insert(it.key(), it.value().toBool());
                }
            }
        }
    } else if (doc.isArray()) {
        const QJsonArray arr = doc.array();
        for (const QJsonValue& v : arr) {
            if (!v.isString()) {
                if (outStatus) {
                    outStatus->damaged = true;
                    outStatus->error = QStringLiteral("Invalid entry in %1.").arg(fi.fileName());
                }
                return false;
            }
            const QString code = v.toString();
            if (isDeletionTrackableCode(code)) {
                parsed.insert(code, true);
            }
        }
    } else {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Unexpected JSON root in %1.").arg(fi.fileName());
        }
        return false;
    }

    if (outMap) *outMap = std::move(parsed);
    return true;
}

QByteArray serializePendingDeletes(const QMap<QString, bool>& map) {
    QJsonObject obj;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
        if (isDeletionTrackableCode(it.key())) {
            obj.insert(it.key(), it.value());
        }
    }
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

QStringList tokenizeExecCommand(const QString& exec) {
    QStringList tokens;
    QString cur;
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;
    for (int i = 0; i < exec.size(); ++i) {
        const QChar ch = exec.at(i);
        if (escaped) {
            cur.append(ch);
            escaped = false;
            continue;
        }
        if (ch == QLatin1Char('\\') && !inSingle) {
            escaped = true;
            continue;
        }
        if (ch == QLatin1Char('\'') && !inDouble) {
            inSingle = !inSingle;
            continue;
        }
        if (ch == QLatin1Char('"') && !inSingle) {
            inDouble = !inDouble;
            continue;
        }
        if (ch.isSpace() && !inSingle && !inDouble) {
            if (!cur.isEmpty()) {
                tokens.append(cur);
                cur.clear();
            }
            continue;
        }
        cur.append(ch);
    }
    if (!cur.isEmpty()) {
        tokens.append(cur);
    }
    return tokens;
}

bool isSafeRelativeChildDirName(const QString& name) {
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")) {
        return false;
    }
    return !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\'));
}

bool mutateUnselectedCodesUnlocked(const QString& libraryDir,
                                   const QSet<QString>& addUnselected,
                                   const QSet<QString>& removeUnselected) {
    QSet<QString> current;
    const QString path = DeletionStateStore::selectionFilePath(libraryDir);
    if (QFileInfo::exists(path)) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            const auto doc = QJsonDocument::fromJson(f.readAll());
            if (doc.isObject()) {
                for (const auto& v : doc.object().value(QStringLiteral("unselected")).toArray()) {
                    if (v.isString()) {
                        current.insert(v.toString());
                    }
                }
            }
        }
    }

    for (const QString& code : addUnselected) {
        current.insert(code);
    }
    for (const QString& code : removeUnselected) {
        current.remove(code);
    }

    QStringList sorted(current.begin(), current.end());
    sorted.sort();
    QJsonArray unselectedArr;
    for (const QString& code : sorted) {
        unselectedArr.append(code);
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("unselected"), unselectedArr);
    return writeAtomically(path, QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

} // namespace

bool validateStagedGameDirectory(const QString& dirPath,
                                 const QString& code,
                                 QString* errorOut, const QSet<QString>* plannedFiles) {
    if (!isDeletionTrackableCode(code)) {
        if (errorOut) *errorOut = QStringLiteral("Invalid game code %1.").arg(code);
        return false;
    }
    const QFileInfo dirFi(dirPath);
    if (!dirFi.exists() || !dirFi.isDir() || dirFi.isSymLink()) {
        if (errorOut) *errorOut = QStringLiteral("Staged directory for %1 is missing or a symlink.").arg(code);
        return false;
    }
    const QString desktopPath = QDir(dirPath).filePath(code + QStringLiteral(".desktop"));
    const QFileInfo desktopFi(desktopPath);
    if (!desktopFi.exists() || desktopFi.isSymLink() || !desktopFi.isFile()) {
        if (errorOut) *errorOut = QStringLiteral("Staged directory for %1 is missing a regular .desktop file.").arg(code);
        return false;
    }

    DesktopFile df;
    try {
        df = DesktopFile::loadFromFile(desktopPath);
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = QStringLiteral("Invalid .desktop file for %1: %2").arg(code, QString::fromUtf8(ex.what()));
        return false;
    }

    const auto tokens = tokenizeExecCommand(df.exec);
    if (tokens.isEmpty() || tokens.first().trimmed().isEmpty()
        || tokens.first().startsWith("/bin/chmenu")
        || (!df.code.isEmpty() && df.code != code)
        || (plannedFiles && !plannedFiles->contains(code + ".desktop"))) {
        if (errorOut) *errorOut = QStringLiteral("Missing or invalid launcher for %1.").arg(code);
        return false;
    }
    const QString canonicalRoot = QFileInfo(dirPath).canonicalFilePath();
    if (canonicalRoot.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("Cannot resolve canonical path for %1.").arg(code);
        return false;
    }
    const QString canonicalPrefix = canonicalRoot.endsWith(QLatin1Char('/'))
        ? canonicalRoot
        : (canonicalRoot + QLatin1Char('/'));

    const QString varGamesPrefix = QStringLiteral("/var/games/") + code + QLatin1Char('/');
    const QString relCodePrefix = code + QLatin1Char('/');
    const QString dotRelCodePrefix = QStringLiteral("./") + relCodePrefix;
    const QString slashCodePrefix = QLatin1Char('/') + relCodePrefix;

    for (const QString& tok : tokens) {
        QString relPayload;
        if (tok.startsWith(varGamesPrefix)) {
            relPayload = tok.mid(varGamesPrefix.size());
        } else if (tok.startsWith(relCodePrefix)) {
            relPayload = tok.mid(relCodePrefix.size());
        } else if (tok.startsWith(dotRelCodePrefix)) {
            relPayload = tok.mid(dotRelCodePrefix.size());
        } else if (const int idx = tok.indexOf(slashCodePrefix); idx >= 0) {
            // Only validate game-storage payload paths (containing "/games/" before "/<code>/"),
            // never save/profile paths such as /var/saves/<code>/... or /var/lib/clover/profiles/0/<code>/...
            const QString beforeCode = tok.left(idx + 1);
            if (beforeCode.contains(QStringLiteral("/games/"))) {
                relPayload = tok.mid(idx + slashCodePrefix.size());
            }
        }
        if (relPayload.isEmpty()) {
            continue;
        }
        if (QDir::isAbsolutePath(relPayload) || relPayload.contains(QStringLiteral(".."))) {
            if (errorOut) *errorOut = QStringLiteral("Invalid payload path '%1' in %2.desktop.").arg(relPayload, code);
            return false;
        }
        const QString payloadPath = QDir(dirPath).filePath(relPayload);
        const QFileInfo payloadFi(payloadPath);
        if (!payloadFi.exists() || payloadFi.isSymLink() || !payloadFi.isFile() || payloadFi.size() <= 0
            || (plannedFiles && !plannedFiles->contains(QDir::cleanPath(relPayload)))) {
            if (errorOut) {
                *errorOut = QStringLiteral("Referenced payload '%1' is missing, empty, linked or excluded for %2.")
                                .arg(relPayload, code);
            }
            return false;
        }
        const QString canonicalPayload = payloadFi.canonicalFilePath();
        if (!canonicalPayload.startsWith(canonicalPrefix)) {
            if (errorOut) {
                *errorOut = QStringLiteral("Referenced payload '%1' resolves outside %2.").arg(relPayload, code);
            }
            return false;
        }
    }
    return true;
}

namespace {
QString restorePath(const QDir& root, const QString& code) {
    return root.filePath(QStringLiteral(".import-tx-%1.json").arg(code));
}

QString directoryId(const QString& path) {
    struct stat st{};
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0 || !S_ISDIR(st.st_mode)) return {};
    return QStringLiteral("%1:%2").arg(qulonglong(st.st_dev)).arg(qulonglong(st.st_ino));
}

bool confirmedMissing(const QString& path) {
    struct stat st{};
    return ::lstat(QFile::encodeName(path).constData(), &st) != 0 && errno == ENOENT;
}

// Convert the live per-code journal to a unique cleanup receipt under the lock.
// A late cleanup can never remove a newer restore's journal for the same code.
QString cleanupPath(const QString& backup) {
    return QFileInfo(backup).dir().filePath(".import-tx-cleanup-" + QFileInfo(backup).fileName() + ".json");
}

bool selectionContains(const QString& root, const QString& code, bool& unchecked) {
    QFile file(DeletionStateStore::selectionFilePath(root));
    unchecked = false;
    if (confirmedMissing(file.fileName())) return true;
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto value = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("unselected"));
    if (!value.isArray()) return false;
    unchecked = value.toArray().contains(code);
    return true;
}

// A v2 journal belongs to one explicit restore. Directory identities survive same-filesystem
// renames. Never move an unrelated directory that another writer put at the same path.
bool rollbackRestore(const QDir& root, const QJsonObject& tx, const QString& stage = {}) {
    const auto code = tx.value("code").toString();
    const auto dest = root.filePath(code);
    const auto backup = root.filePath(tx.value("backupDir").toString());
    const auto oldId = tx.value("oldId").toString();
    const auto newId = tx.value("newId").toString();
    if (newId.isEmpty() || !tx.value("unchecked").isBool() || !tx.value("tombstone").isBool()
        || !tx.value("oldId").isString()) return false;
    if (!confirmedMissing(dest) && directoryId(dest) != oldId && directoryId(dest) != newId) return false;
    if (!oldId.isEmpty() && directoryId(backup) != oldId && directoryId(dest) != oldId) return false;
    if (directoryId(dest) == newId) {
        // Retain interrupted copies for inspection. Only the transaction's own copy can move.
        if (!QDir().rename(dest, stage.isEmpty() ? root.filePath(".interrupted-" + tx.value("backupDir").toString()) : stage)) return false;
    }
    if (confirmedMissing(dest) && !oldId.isEmpty()) {
        if (!QDir().rename(backup, dest)) return false;
    }
    if (oldId.isEmpty() ? !confirmedMissing(dest) : directoryId(dest) != oldId) return false;

    const auto dir = root.path();
    if (tx.value("tombstone").toBool()
        && !DeletionStateStore::mutateTombstonesAlreadyLocked(dir, {code}, {}, nullptr, nullptr)) return false;
    bool current = false;
    if (!selectionContains(dir, code, current)) return false;
    if (current != tx.value("unchecked").toBool()) {
        if (!(current ? mutateUnselectedCodesUnlocked(dir, {}, {code})
                      : mutateUnselectedCodesUnlocked(dir, {code}, {}))) return false;
    }
    // A pre-existing game beside a tombstone is a failed restore, not an implicit undelete.
    if (!oldId.isEmpty() && tx.value("tombstone").toBool()
        && !writeAtomically(root.filePath(".restore-hold-" + code), oldId.toUtf8())) return false;
    return QFile::remove(restorePath(root, code));
}
} // namespace

bool DeletionStateStore::cancelPending(const QString& libraryDir, const QString& code, bool forceSelected, bool& selected) {
    return withStateLockAndFreshDeletionState(libraryDir, [&](const FreshDeletionSnapshot& state) {
        bool unchecked = false;
        if (state.isUnavailable() || !state.pendingDeletes.contains(code)
            || !selectionContains(libraryDir, code, unchecked)) return false;
        selected = forceSelected || state.pendingDeletes.value(code);
        auto persist = [&](bool checked) {
            return checked ? mutateUnselectedCodesUnlocked(libraryDir, {}, {code})
                           : mutateUnselectedCodesUnlocked(libraryDir, {code}, {});
        };
        // Pending intent remains authoritative until the old selection is durable.
        const bool wasSelected = !unchecked;
        const bool changed = selected != wasSelected;
        if (changed && !persist(selected)) return false;
        if (mutatePendingDeletesAlreadyLocked(libraryDir, {}, {code}, nullptr, nullptr)) return true;
        if (changed) persist(wasSelected);
        return false;
    });
}

bool DeletionStateStore::restoreExistingAlreadyLocked(const QString& libraryDir, const QString& code,
                                                       const FreshDeletionSnapshot& state) {
    const QDir root(libraryDir);
    bool unchecked = false;
    if (state.isUnavailable() || !isDeletionTrackableCode(code)
        || !confirmedMissing(restorePath(root, code))
        || !validateStagedGameDirectory(root.filePath(code), code)
        || !selectionContains(libraryDir, code, unchecked)) return false;

    const bool tombstone = state.tombstones.contains(code);
    const bool pending = state.pendingDeletes.contains(code);
    if (unchecked && !mutateUnselectedCodesUnlocked(libraryDir, {}, {code})) return false;
    if (tombstone && !mutateTombstonesAlreadyLocked(libraryDir, {}, {code}, nullptr, nullptr)) {
        if (unchecked) mutateUnselectedCodesUnlocked(libraryDir, {code}, {});
        return false;
    }
    if (pending && !mutatePendingDeletesAlreadyLocked(libraryDir, {}, {code}, nullptr, nullptr)) {
        if (tombstone) mutateTombstonesAlreadyLocked(libraryDir, {code}, {}, nullptr, nullptr);
        if (unchecked) mutateUnselectedCodesUnlocked(libraryDir, {code}, {});
        return false;
    }
    QFile::remove(root.filePath(".restore-hold-" + code));
    return true;
}

bool DeletionStateStore::publishRestoreAlreadyLocked(const QString& libraryDir, const QString& code,
                                                     const QString& stage, const FreshDeletionSnapshot& state,
                                                     QString& retired, QString& cleanupJournal, QString& error) {
    const QDir root(libraryDir);
    const auto dest = root.filePath(code);
    const auto journal = restorePath(root, code);
    const auto backupName = "." + code + ".bak-" + QUuid::createUuid().toString(QUuid::Id128);
    const auto backup = root.filePath(backupName);
    const auto oldId = directoryId(dest);
    const auto newId = directoryId(stage);
    bool unchecked = false;
    error = QStringLiteral("Cannot safely restore %1. Check the library and recovery journal.").arg(code);
    if (!confirmedMissing(journal) || newId.isEmpty() || (oldId.isEmpty() && !confirmedMissing(dest))
        || !selectionContains(libraryDir, code, unchecked)) return false;

    const bool tombstone = state.tombstones.contains(code);
    const bool pending = state.pendingDeletes.contains(code);
    QJsonObject tx{{"version", 2}, {"code", code}, {"destDir", code}, {"backupDir", backupName},
                   {"oldId", oldId}, {"newId", newId}, {"unchecked", unchecked}, {"tombstone", tombstone}};
    if (!writeAtomically(journal, QJsonDocument(tx).toJson(QJsonDocument::Compact))) return false;
    // Clearing the last deletion record is the commit point. Until then recovery can
    // restore both the old directory and the prior selection from this journal.
    if ((!oldId.isEmpty() && !QDir().rename(dest, backup))
        || !QDir().rename(stage, dest)
        || !mutateUnselectedCodesUnlocked(libraryDir, {}, {code})
        || (tombstone && !mutateTombstonesAlreadyLocked(libraryDir, {}, {code}, nullptr, nullptr))
        || (pending && !mutatePendingDeletesAlreadyLocked(libraryDir, {}, {code}, nullptr, nullptr))) {
        if (rollbackRestore(root, tx, stage)) {
            error = QStringLiteral("Restore failed for %1. Previous state restored. Check write permissions and retry.").arg(code);
        }
        return false;
    }
    QFile::remove(root.filePath(".restore-hold-" + code));
    if (oldId.isEmpty()) {
        QFile::remove(journal);
    } else if (QFile::rename(journal, cleanupPath(backup))) {
        retired = backup;
        cleanupJournal = cleanupPath(backup);
    }
    return true;
}

int recoverInterruptedImports(const QString& libraryDir, QStringList* warningsOut) {
    QDir root(libraryDir);
    if (!root.exists()) return 0;

    const QStringList journalNames = root.entryList(
        {QStringLiteral(".import-tx-*.json")}, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name);
    if (journalNames.isEmpty()) {
        return 0;
    }

    int resolved = 0;
    QVector<QPair<QString, QString>> backupsToRetire; // (backupDir, journalPath)

    {
        QLockFile lock(DeletionStateStore::lockFilePath(libraryDir));
        if (!acquireStateLock(lock, libraryDir)) {
            if (warningsOut) {
                warningsOut->append(QStringLiteral("Library state is busy; skipped interrupted import recovery."));
            }
            return 0;
        }

        for (const QString& jName : journalNames) {
            const QString jPath = root.filePath(jName);
            QFile jf(jPath);
            if (!jf.open(QIODevice::ReadOnly)) {
                if (warningsOut) warningsOut->append(QStringLiteral("Could not open import journal %1.").arg(jName));
                continue;
            }
            QJsonParseError err{};
            const QJsonDocument doc = QJsonDocument::fromJson(jf.readAll(), &err);
            jf.close();
            if (err.error != QJsonParseError::NoError || !doc.isObject()) {
                if (warningsOut) warningsOut->append(QStringLiteral("Invalid import journal %1; preserved.").arg(jName));
                continue;
            }
            const QJsonObject obj = doc.object();
            const QString code = obj.value(QStringLiteral("code")).toString();
            const QString backupName = obj.value(QStringLiteral("backupDir")).toString();
            const QString destName = obj.value(QStringLiteral("destDir")).toString();
            if (!isDeletionTrackableCode(code)
                || destName != code
                || !backupName.startsWith("." + code + ".bak-")
                || !isSafeRelativeChildDirName(backupName)
                || !isSafeRelativeChildDirName(destName)) {
                if (warningsOut) warningsOut->append(QStringLiteral("Malformed import journal %1; preserved.").arg(jName));
                continue;
            }

            const QString fullDest = root.filePath(destName);
            const QString fullBackup = root.filePath(backupName);
            if (obj.value("version").toInt() == 2) {
                if (jPath == cleanupPath(fullBackup)) {
                    // The swap already committed. Only delete the specific original directory.
                    const QString oldId = obj.value("oldId").toString();
                    if (confirmedMissing(fullBackup)) {
                        if (QFile::remove(jPath)) ++resolved;
                    } else if (!oldId.isEmpty() && directoryId(fullBackup) == oldId
                               && !directoryId(fullDest).isEmpty() && directoryId(fullDest) == obj.value("newId").toString()
                               && validateStagedGameDirectory(fullDest, code)) {
                        backupsToRetire.push_back({fullBackup, jPath});
                    } else if (warningsOut) {
                        warningsOut->append(QStringLiteral("Cannot verify the replacement or backup for %1. Copy preserved.").arg(code));
                    }
                    continue;
                }
                QSet<QString> tombstones;
                QMap<QString, bool> pending;
                StateFileStatus status;
                bool unchecked = false;
                if (jPath == restorePath(root, code)
                    && parseCodeSetFile(DeletionStateStore::tombstonesFilePath(libraryDir),
                                        QStringLiteral("deleted"), &tombstones, &status)
                    && parsePendingDeletesFile(DeletionStateStore::pendingDeletesFilePath(libraryDir), &pending, &status)) {
                    if (pending.contains(code) || tombstones.contains(code)) {
                        if (rollbackRestore(root, obj)) {
                            ++resolved;
                            continue;
                        }
                    } else if (!directoryId(fullDest).isEmpty() && directoryId(fullDest) == obj.value("newId").toString()
                               && selectionContains(libraryDir, code, unchecked) && !unchecked
                               && validateStagedGameDirectory(fullDest, code)
                               && (confirmedMissing(fullBackup) || (!directoryId(fullBackup).isEmpty()
                                   && directoryId(fullBackup) == obj.value("oldId").toString()))) {
                        if (confirmedMissing(fullBackup)) {
                            if (QFile::remove(jPath)) ++resolved;
                            continue;
                        }
                        const auto receipt = cleanupPath(fullBackup);
                        if (QFile::rename(jPath, receipt)) {
                            backupsToRetire.push_back({fullBackup, receipt});
                            continue;
                        }
                    }
                }
                if (warningsOut) warningsOut->append(QStringLiteral("Unresolved restore for %1. Copies preserved.").arg(code));
                continue;
            }
            if (obj.value("version").toInt() != 1) continue;
            // Older replacements did not journal selection or intent. Never retire their
            // only backup while a deletion record still makes the result ambiguous.
            if (QDir(fullBackup).exists() && QDir(fullDest).exists()) {
                QSet<QString> tombstones;
                QMap<QString, bool> pending;
                StateFileStatus status;
                if (!parseCodeSetFile(DeletionStateStore::tombstonesFilePath(libraryDir),
                                      QStringLiteral("deleted"), &tombstones, &status)
                    || !parsePendingDeletesFile(DeletionStateStore::pendingDeletesFilePath(libraryDir), &pending, &status)
                    || tombstones.contains(code) || pending.contains(code)) {
                    if (warningsOut) warningsOut->append(QStringLiteral("Unresolved legacy replacement for %1.").arg(code));
                    continue;
                }
            }
            const bool destExists = QDir(fullDest).exists();
            const bool backupExists = QDir(fullBackup).exists();

            if (!destExists && backupExists) {
                if (validateStagedGameDirectory(fullBackup, code)) {
                    if (QDir().rename(fullBackup, fullDest)) {
                        QFile::remove(jPath);
                        ++resolved;
                    } else if (warningsOut) {
                        warningsOut->append(QStringLiteral("Failed to restore interrupted import backup for %1.").arg(code));
                    }
                } else if (warningsOut) {
                    warningsOut->append(QStringLiteral("Interrupted import backup for %1 is incomplete; preserved.").arg(code));
                }
            } else if (destExists && backupExists) {
                if (validateStagedGameDirectory(fullDest, code)) {
                    backupsToRetire.push_back({fullBackup, jPath});
                } else if (warningsOut) {
                    warningsOut->append(
                        QStringLiteral("Ambiguous interrupted import for %1 (destination incomplete while backup exists); preserved both.")
                            .arg(code));
                }
            } else if (destExists && !backupExists) {
                if (validateStagedGameDirectory(fullDest, code)) {
                    QFile::remove(jPath);
                    ++resolved;
                } else if (warningsOut) {
                    warningsOut->append(QStringLiteral("Incomplete destination for %1 in journal %2; preserved.").arg(code, jName));
                }
            } else {
                // Neither exists; retire stale journal
                QFile::remove(jPath);
                ++resolved;
            }
        }
    }

    // Retire obsolete backups OUTSIDE .state.lock
    for (const auto& pair : backupsToRetire) {
        if (QDir(pair.first).removeRecursively()) {
            if (!pair.second.isEmpty()) QFile::remove(pair.second);
            ++resolved;
        } else if (warningsOut) {
            warningsOut->append(QStringLiteral("Failed to remove obsolete import backup %1.").arg(pair.first));
        }
    }
    return resolved;
}

bool isDeletionTrackableCode(const QString& code, bool isOriginal) {
    if (isOriginal || code.isEmpty()) return false;
    static const QRegularExpression kValidCodeRe(QStringLiteral("^CLV-[A-Za-z0-9_-]+$"));
    if (!kValidCodeRe.match(code).hasMatch()) return false;
    if (code.startsWith(QStringLiteral("CLV-S-"))) return false;
    if (code.startsWith(QStringLiteral("CLV-P-"))) return false;
    return true;
}

DeleteAction decideDeleteAction(const QString& code,
                                bool isOriginal,
                                const QSet<QString>& seenCodes,
                                bool seenCodesDamaged,
                                const QSet<QString>& currentlyOnConsole) {
    if (!isDeletionTrackableCode(code, isOriginal)) {
        return DeleteAction::Ignore;
    }
    if (seenCodesDamaged) {
        return DeleteAction::MarkPending;
    }
    if (seenCodes.contains(code) || currentlyOnConsole.contains(code)) {
        return DeleteAction::MarkPending;
    }
    return DeleteAction::DeleteNow;
}

DeletePlan planDeletions(const QVector<GameEntry>& games,
                         const QStringList& requestedCodes,
                         const QSet<QString>& seenCodes,
                         bool seenCodesDamaged,
                         const QSet<QString>& currentlyOnConsole) {
    DeletePlan plan;
    QHash<QString, const GameEntry*> byCode;
    byCode.reserve(games.size());
    for (const auto& g : games) {
        byCode.insert(g.code, &g);
    }

    QSet<QString> visited;
    for (const QString& code : requestedCodes) {
        if (visited.contains(code)) continue;
        visited.insert(code);

        const auto* entry = byCode.value(code, nullptr);
        if (!entry) continue;

        const DeleteAction action = decideDeleteAction(
            entry->code, entry->isOriginal, seenCodes, seenCodesDamaged, currentlyOnConsole);
        if (action == DeleteAction::DeleteNow) {
            plan.deleteNowCodes.append(code);
        } else if (action == DeleteAction::MarkPending) {
            plan.markPendingCodes.append(code);
        }
    }
    return plan;
}

QStringList computeConsoleRemovalCodes(const QVector<GameEntry>& games,
                                       const QSet<QString>& pendingDeletes,
                                       const QSet<QString>& tombstones) {
    QSet<QString> removalSet;
    for (const auto& g : games) {
        if (!g.isOriginal && !g.selected && isDeletionTrackableCode(g.code, g.isOriginal)) {
            removalSet.insert(g.code);
        }
    }
    for (const QString& code : pendingDeletes) {
        if (isDeletionTrackableCode(code)) {
            removalSet.insert(code);
        }
    }
    for (const QString& code : tombstones) {
        if (isDeletionTrackableCode(code)) {
            removalSet.insert(code);
        }
    }

    QStringList result(removalSet.begin(), removalSet.end());
    result.sort();
    return result;
}

QSet<QString> computeAutoImportSkipCodes(const QSet<QString>& tombstones,
                                         const QSet<QString>& pendingDeletes) {
    QSet<QString> skip;
    for (const QString& code : tombstones) {
        if (isDeletionTrackableCode(code)) {
            skip.insert(code);
        }
    }
    for (const QString& code : pendingDeletes) {
        if (isDeletionTrackableCode(code)) {
            skip.insert(code);
        }
    }
    return skip;
}

bool canRunAutomaticImport(bool tombstonesDamaged,
                           bool deletionStateBusy,
                           bool pendingDeletesDamaged) {
    return !tombstonesDamaged && !deletionStateBusy && !pendingDeletesDamaged;
}

PendingFinalizationPlan computeConfirmedPendingFinalizations(
    const QStringList& pendingDeletes,
    bool syncSucceeded,
    bool postSyncListingOk,
    const QSet<QString>& postSyncRemoteCodes) {
    PendingFinalizationPlan plan;
    QSet<QString> seen;
    for (const QString& code : pendingDeletes) {
        if (!isDeletionTrackableCode(code) || seen.contains(code)) continue;
        seen.insert(code);
        if (syncSucceeded && postSyncListingOk && !postSyncRemoteCodes.contains(code)) {
            plan.confirmedAbsentCodes.append(code);
        } else {
            plan.unconfirmedCodes.append(code);
        }
    }
    return plan;
}

QSet<QString> filterSeenCodes(const QSet<QString>& remoteCodes,
                              const QSet<QString>& originalCodes) {
    QSet<QString> filtered;
    for (const QString& code : remoteCodes) {
        if (isDeletionTrackableCode(code, originalCodes.contains(code))) {
            filtered.insert(code);
        }
    }
    return filtered;
}

QSet<QString> computeTombstonesToClearForInvariant(const QVector<GameEntry>& games,
                                                   const QSet<QString>& pendingDeletes,
                                                   const QSet<QString>& tombstones) {
    QSet<QString> toClear;
    if (tombstones.isEmpty()) return toClear;
    for (const auto& g : games) {
        if (g.isOriginal) continue;
        if (!pendingDeletes.contains(g.code) && tombstones.contains(g.code)) {
            toClear.insert(g.code);
        }
    }
    return toClear;
}

int countTombstonedGamesOnConsole(const QSet<QString>& remoteCodes,
                                  const QSet<QString>& tombstones,
                                  const QSet<QString>& libraryCodes) {
    int count = 0;
    for (const QString& code : tombstones) {
        if (!isDeletionTrackableCode(code)) continue;
        if (libraryCodes.contains(code)) continue;
        if (remoteCodes.contains(code)) {
            ++count;
        }
    }
    return count;
}

QSet<QString> computeRestorableDeletedCodes(const QSet<QString>& remoteCodes,
                                            const QSet<QString>& tombstones) {
    QSet<QString> restorable;
    for (const QString& code : tombstones) {
        if (isDeletionTrackableCode(code) && remoteCodes.contains(code)) {
            restorable.insert(code);
        }
    }
    return restorable;
}

QString DeletionStateStore::lockFilePath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".state.lock"));
}

QString DeletionStateStore::tombstonesFilePath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".deleted.json"));
}

QString DeletionStateStore::tombstonesBackupPath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".deleted.json.bak"));
}

QString DeletionStateStore::seenCodesFilePath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".seen_codes.json"));
}

QString DeletionStateStore::seenCodesBackupPath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".seen_codes.json.bak"));
}

QString DeletionStateStore::pendingDeletesFilePath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".pending_delete.json"));
}

QString DeletionStateStore::pendingDeletesBackupPath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".pending_delete.json.bak"));
}

QString DeletionStateStore::selectionFilePath(const QString& libraryDir) {
    return QDir(libraryDir).filePath(QStringLiteral(".selection.json"));
}

int DeletionStateStore::lockTimeoutMs() {
    return gLockTimeoutMs.load();
}

void DeletionStateStore::setLockTimeoutMs(int timeoutMs) {
    gLockTimeoutMs.store(timeoutMs >= 0 ? timeoutMs : 5000);
}

void DeletionStateStore::setWriteHookForTesting(WriteHook hook) {
    QMutexLocker lock(&gWriteHookMutex);
    gWriteHook = std::move(hook);
}

bool DeletionStateStore::withStateLockAndFreshDeletionState(
    const QString& libraryDir,
    const std::function<bool(const FreshDeletionSnapshot&)>& action,
    bool* outBusy) {
    if (outBusy) *outBusy = false;
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        if (outBusy) *outBusy = true;
        return false;
    }

    FreshDeletionSnapshot snap;
    parseCodeSetFile(tombstonesFilePath(libraryDir),
                     QStringLiteral("deleted"),
                     &snap.tombstones,
                     &snap.tombstonesStatus);
    parsePendingDeletesFile(pendingDeletesFilePath(libraryDir),
                            &snap.pendingDeletes,
                            &snap.pendingDeletesStatus);
    return action ? action(snap) : !snap.isUnavailable();
}

bool DeletionStateStore::writeImportSwapJournal(const QString& journalPath,
                                                const QString& code,
                                                const QString& backupDirName,
                                                const QString& destDirName) {
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("code"), code);
    obj.insert(QStringLiteral("backupDir"), backupDirName);
    obj.insert(QStringLiteral("destDir"), destDirName);
    return writeAtomically(journalPath, QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

bool DeletionStateStore::prunePendingDeletesIfDirectoryMissing(const QString& libraryDir,
                                                             const QSet<QString>& candidateOrphans,
                                                             QMap<QString, bool>* outMap,
                                                             StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    QMap<QString, bool> current;
    StateFileStatus status;
    if (!parsePendingDeletesFile(pendingDeletesFilePath(libraryDir), &current, &status)) {
        if (outStatus) *outStatus = status;
        return false;
    }

    bool changed = false;
    const QDir root(libraryDir);
    for (const QString& code : candidateOrphans) {
        if (!current.contains(code)) continue;
        if (confirmedMissing(root.filePath(code)) && confirmedMissing(restorePath(root, code))
            && root.entryList({"." + code + ".bak-*"}, QDir::Hidden | QDir::Dirs).isEmpty()) {
            current.remove(code);
            changed = true;
        }
    }

    const QString path = pendingDeletesFilePath(libraryDir);
    const QString backupPath = pendingDeletesBackupPath(libraryDir);
    if (changed) {
        if (current.isEmpty()) {
            if (QFileInfo::exists(path)) {
                if (!allowWriteForPath(path) || !QFile::remove(path)) {
                    if (outStatus) {
                        outStatus->damaged = false;
                        outStatus->busy = false;
                        outStatus->error = QStringLiteral("Failed to remove .pending_delete.json.");
                    }
                    return false;
                }
            }
            if (QFileInfo::exists(backupPath)) {
                QFile::remove(backupPath);
            }
        } else {
            const QByteArray payload = serializePendingDeletes(current);
            if (!writeWithBackup(path, backupPath, payload)) {
                if (outStatus) {
                    outStatus->damaged = false;
                    outStatus->busy = false;
                    outStatus->error = QStringLiteral("Failed to write .pending_delete.json.");
                }
                return false;
            }
        }
    }

    if (outMap) *outMap = std::move(current);
    if (outStatus) *outStatus = {};
    return true;
}

QStringList DeletionStateStore::retireGames(const QString& libraryDir, const QStringList& codes,
                                           bool pendingOnly, StateFileStatus& status) {
    const QDir root(libraryDir);
    QStringList removed, retired;
    bool busy = false;
    withStateLockAndFreshDeletionState(libraryDir, [&](const FreshDeletionSnapshot& state) {
        if (state.isUnavailable()) {
            status = state.tombstonesStatus.isUnavailable() ? state.tombstonesStatus : state.pendingDeletesStatus;
            return false;
        }
        QSet<QString> seen;
        if (!pendingOnly && !parseCodeSetFile(seenCodesFilePath(libraryDir), QStringLiteral("seen"), &seen, &status))
            return false;
        QSet<QString> eligible;
        QSet<QString> uncheckedCodes;
        for (const auto& code : codes) {
            if (!isDeletionTrackableCode(code) || state.pendingDeletes.contains(code) != pendingOnly
                || seen.contains(code) || !confirmedMissing(restorePath(root, code))
                || !root.entryList({"." + code + ".bak-*"}, QDir::Hidden | QDir::Dirs).isEmpty()) continue;
            bool unchecked = false;
            if (!selectionContains(libraryDir, code, unchecked)) continue;
            const auto path = root.filePath(code);
            if (!confirmedMissing(path) && directoryId(path).isEmpty()) continue;
            if (unchecked) uncheckedCodes.insert(code);
            eligible.insert(code);
        }
        if (eligible.isEmpty() || !mutateTombstonesAlreadyLocked(libraryDir, eligible, {}, nullptr, &status))
            return false;
        QSet<QString> undoTombstones;
        for (const auto& code : eligible) {
            const auto path = root.filePath(code);
            const auto hidden = root.filePath(".deleted-" + code + "-" + QUuid::createUuid().toString(QUuid::Id128));
            const bool unchecked = uncheckedCodes.contains(code);
            const bool exists = !confirmedMissing(path);
            if (exists && (!allowWriteForPath(hidden) || !QDir().rename(path, hidden))) {
                if (!state.tombstones.contains(code)) undoTombstones.insert(code);
                continue;
            }
            if ((unchecked && !mutateUnselectedCodesUnlocked(libraryDir, {}, {code}))
                || (pendingOnly && !mutatePendingDeletesAlreadyLocked(libraryDir, {}, {code}, nullptr, &status))) {
                if (unchecked) mutateUnselectedCodesUnlocked(libraryDir, {code}, {});
                if (exists && !QDir().rename(hidden, path)) {
                    status.error = QStringLiteral("Recovery copy retained at %1").arg(hidden);
                } else if (!state.tombstones.contains(code)) {
                    undoTombstones.insert(code);
                }
                continue;
            }
            QFile::remove(root.filePath(".restore-hold-" + code));
            removed.append(code);
            if (exists) retired.append(hidden);
        }
        // Undo only this batch's newly written intent, before another reader sees it.
        return undoTombstones.isEmpty()
            || mutateTombstonesAlreadyLocked(libraryDir, {}, undoTombstones, nullptr, &status);
    }, &busy);
    if (busy) setBusyStatus(&status);
    for (const auto& path : retired) QDir(path).removeRecursively();
    return removed;
}

void DeletionStateStore::reconcileExisting(const QString& libraryDir, const QSet<QString>& candidates,
                                           QSet<QString>& tombstones, StateFileStatus& status) {
    const QDir root(libraryDir);
    bool busy = false;
    withStateLockAndFreshDeletionState(libraryDir, [&](const FreshDeletionSnapshot& state) {
        if (state.isUnavailable()) {
            status = state.tombstonesStatus.isUnavailable() ? state.tombstonesStatus : state.pendingDeletesStatus;
            return false;
        }
        QSet<QString> clear;
        for (const auto& code : candidates) {
            if (!state.tombstones.contains(code) || state.pendingDeletes.contains(code)
                || !confirmedMissing(restorePath(root, code))
                || !confirmedMissing(root.filePath(".restore-hold-" + code))
                || !root.entryList({"." + code + ".bak-*"}, QDir::Hidden | QDir::Dirs).isEmpty()) continue;
            const QFileInfo desktop(root.filePath(code + "/" + code + ".desktop"));
            if (desktop.isFile() && !desktop.isSymLink()) clear.insert(code);
        }
        return mutateTombstonesAlreadyLocked(libraryDir, {}, clear, &tombstones, &status);
    }, &busy);
    if (busy) setBusyStatus(&status);
}

bool DeletionStateStore::readTombstones(const QString& libraryDir,
                                        QSet<QString>* outCodes,
                                        StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }
    return parseCodeSetFile(tombstonesFilePath(libraryDir), QStringLiteral("deleted"), outCodes, outStatus);
}

bool DeletionStateStore::mutateTombstones(const QString& libraryDir,
                                          const QSet<QString>& addCodes,
                                          const QSet<QString>& removeCodes,
                                          QSet<QString>* outCodes,
                                          StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }
    return mutateTombstonesAlreadyLocked(libraryDir, addCodes, removeCodes, outCodes, outStatus);
}

bool DeletionStateStore::mutateTombstonesAlreadyLocked(const QString& libraryDir,
                                          const QSet<QString>& addCodes,
                                          const QSet<QString>& removeCodes,
                                          QSet<QString>* outCodes,
                                          StateFileStatus* outStatus) {

    QSet<QString> current;
    StateFileStatus status;
    if (!parseCodeSetFile(tombstonesFilePath(libraryDir), QStringLiteral("deleted"), &current, &status)) {
        if (outStatus) *outStatus = status;
        return false;
    }

    bool changed = false;
    for (const QString& code : addCodes) {
        if (isDeletionTrackableCode(code) && !current.contains(code)) {
            current.insert(code);
            changed = true;
        }
    }
    for (const QString& code : removeCodes) {
        if (current.remove(code)) {
            changed = true;
        }
    }

    const QString path = tombstonesFilePath(libraryDir);
    const bool needsFileWrite = changed || (!current.isEmpty() && !QFileInfo::exists(path));
    if (needsFileWrite) {
        const QByteArray payload = serializeCodeSet(QStringLiteral("deleted"), current);
        if (!writeWithBackup(path, tombstonesBackupPath(libraryDir), payload)) {
            if (outStatus) {
                outStatus->damaged = false;
                outStatus->busy = false;
                outStatus->error = QStringLiteral("Failed to write .deleted.json.");
            }
            return false;
        }
    }

    if (outCodes) *outCodes = std::move(current);
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::hasValidTombstonesBackup(const QString& libraryDir) {
    const QString backupPath = tombstonesBackupPath(libraryDir);
    if (!QFileInfo::exists(backupPath)) return false;
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) return false;
    QSet<QString> dummy;
    StateFileStatus status;
    return parseCodeSetFile(backupPath, QStringLiteral("deleted"), &dummy, &status);
}

bool DeletionStateStore::restoreTombstonesBackup(const QString& libraryDir,
                                                 QSet<QString>* outCodes,
                                                 StateFileStatus* outStatus) {
    const QString backupPath = tombstonesBackupPath(libraryDir);
    if (!QFileInfo::exists(backupPath)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("No tombstone backup file exists.");
        }
        return false;
    }

    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    QSet<QString> restored;
    StateFileStatus status;
    if (!parseCodeSetFile(backupPath, QStringLiteral("deleted"), &restored, &status)) {
        if (outStatus) *outStatus = status;
        return false;
    }

    const QByteArray payload = serializeCodeSet(QStringLiteral("deleted"), restored);
    if (!writeWithBackup(tombstonesFilePath(libraryDir), backupPath, payload)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Failed to restore .deleted.json from backup.");
        }
        return false;
    }

    if (outCodes) *outCodes = std::move(restored);
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::resetTombstones(const QString& libraryDir,
                                         QSet<QString>* outCodes,
                                         StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    const QSet<QString> empty;
    const QByteArray payload = serializeCodeSet(QStringLiteral("deleted"), empty);
    if (!writeWithBackup(tombstonesFilePath(libraryDir), tombstonesBackupPath(libraryDir), payload)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Failed to reset .deleted.json.");
        }
        return false;
    }

    if (outCodes) outCodes->clear();
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::readSeenCodes(const QString& libraryDir,
                                       QSet<QString>* outCodes,
                                       StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }
    return parseCodeSetFile(seenCodesFilePath(libraryDir), QStringLiteral("seen"), outCodes, outStatus);
}

bool DeletionStateStore::mutateSeenCodes(const QString& libraryDir,
                                         const QSet<QString>& addCodes,
                                         QSet<QString>* outCodes,
                                         StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    QSet<QString> current;
    StateFileStatus status;
    if (!parseCodeSetFile(seenCodesFilePath(libraryDir), QStringLiteral("seen"), &current, &status)) {
        if (outStatus) *outStatus = status;
        return false;
    }

    bool changed = false;
    for (const QString& code : addCodes) {
        if (isDeletionTrackableCode(code) && !current.contains(code)) {
            current.insert(code);
            changed = true;
        }
    }

    const QString path = seenCodesFilePath(libraryDir);
    const bool needsFileWrite = changed || (!current.isEmpty() && !QFileInfo::exists(path));
    if (needsFileWrite) {
        const QByteArray payload = serializeCodeSet(QStringLiteral("seen"), current);
        if (!writeWithBackup(path, seenCodesBackupPath(libraryDir), payload)) {
            if (outStatus) {
                outStatus->damaged = false;
                outStatus->busy = false;
                outStatus->error = QStringLiteral("Failed to write .seen_codes.json.");
            }
            return false;
        }
    }

    if (outCodes) *outCodes = std::move(current);
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::hasValidSeenCodesBackup(const QString& libraryDir) {
    const QString backupPath = seenCodesBackupPath(libraryDir);
    if (!QFileInfo::exists(backupPath)) return false;
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) return false;
    QSet<QString> dummy;
    StateFileStatus status;
    return parseCodeSetFile(backupPath, QStringLiteral("seen"), &dummy, &status);
}

bool DeletionStateStore::restoreSeenCodesBackup(const QString& libraryDir,
                                                QSet<QString>* outCodes,
                                                StateFileStatus* outStatus) {
    const QString backupPath = seenCodesBackupPath(libraryDir);
    if (!QFileInfo::exists(backupPath)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("No seen-codes backup file exists.");
        }
        return false;
    }

    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    QSet<QString> restored;
    StateFileStatus status;
    if (!parseCodeSetFile(backupPath, QStringLiteral("seen"), &restored, &status)) {
        if (outStatus) *outStatus = status;
        return false;
    }

    const QByteArray payload = serializeCodeSet(QStringLiteral("seen"), restored);
    if (!writeWithBackup(seenCodesFilePath(libraryDir), backupPath, payload)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Failed to restore .seen_codes.json from backup.");
        }
        return false;
    }

    if (outCodes) *outCodes = std::move(restored);
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::resetSeenCodes(const QString& libraryDir,
                                        QSet<QString>* outCodes,
                                        StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    const QSet<QString> empty;
    const QByteArray payload = serializeCodeSet(QStringLiteral("seen"), empty);
    if (!writeWithBackup(seenCodesFilePath(libraryDir), seenCodesBackupPath(libraryDir), payload)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Failed to reset .seen_codes.json.");
        }
        return false;
    }

    if (outCodes) outCodes->clear();
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::readPendingDeletes(const QString& libraryDir,
                                            QMap<QString, bool>* outMap,
                                            StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }
    return parsePendingDeletesFile(pendingDeletesFilePath(libraryDir), outMap, outStatus);
}

bool DeletionStateStore::mutatePendingDeletes(const QString& libraryDir,
                                              const QMap<QString, bool>& addIfMissing,
                                              const QSet<QString>& removeCodes,
                                              QMap<QString, bool>* outMap,
                                              StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }
    return mutatePendingDeletesAlreadyLocked(libraryDir, addIfMissing, removeCodes, outMap, outStatus);
}

bool DeletionStateStore::mutatePendingDeletesAlreadyLocked(const QString& libraryDir,
                                              const QMap<QString, bool>& addIfMissing,
                                              const QSet<QString>& removeCodes,
                                              QMap<QString, bool>* outMap,
                                              StateFileStatus* outStatus) {

    QMap<QString, bool> current;
    StateFileStatus status;
    if (!parsePendingDeletesFile(pendingDeletesFilePath(libraryDir), &current, &status)) {
        if (outStatus) *outStatus = status;
        return false;
    }

    bool changed = false;
    for (auto it = addIfMissing.constBegin(); it != addIfMissing.constEnd(); ++it) {
        if (isDeletionTrackableCode(it.key()) && !current.contains(it.key())) {
            current.insert(it.key(), it.value());
            changed = true;
        }
    }
    for (const QString& code : removeCodes) {
        if (current.remove(code) > 0) {
            changed = true;
        }
    }

    const QString path = pendingDeletesFilePath(libraryDir);
    const QString backupPath = pendingDeletesBackupPath(libraryDir);
    if (current.isEmpty()) {
        if (QFileInfo::exists(path)) {
            if (!allowWriteForPath(path) || !QFile::remove(path)) {
                if (outStatus) {
                    outStatus->damaged = false;
                    outStatus->busy = false;
                    outStatus->error = QStringLiteral("Failed to remove .pending_delete.json.");
                }
                return false;
            }
        }
        if (QFileInfo::exists(backupPath)) {
            QFile::remove(backupPath);
        }
    } else if (changed || !QFileInfo::exists(path)) {
        const QByteArray payload = serializePendingDeletes(current);
        if (!writeWithBackup(path, backupPath, payload)) {
            if (outStatus) {
                outStatus->damaged = false;
                outStatus->busy = false;
                outStatus->error = QStringLiteral("Failed to write .pending_delete.json.");
            }
            return false;
        }
    }

    if (outMap) *outMap = std::move(current);
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::hasValidPendingDeletesBackup(const QString& libraryDir) {
    const QString backupPath = pendingDeletesBackupPath(libraryDir);
    if (!QFileInfo::exists(backupPath)) return false;
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) return false;
    QMap<QString, bool> dummy;
    StateFileStatus status;
    return parsePendingDeletesFile(backupPath, &dummy, &status);
}

bool DeletionStateStore::restorePendingDeletesBackup(const QString& libraryDir,
                                                     QMap<QString, bool>* outMap,
                                                     StateFileStatus* outStatus) {
    const QString backupPath = pendingDeletesBackupPath(libraryDir);
    if (!QFileInfo::exists(backupPath)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("No pending-deletes backup file exists.");
        }
        return false;
    }

    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    QMap<QString, bool> restored;
    StateFileStatus status;
    if (!parsePendingDeletesFile(backupPath, &restored, &status)) {
        if (outStatus) *outStatus = status;
        return false;
    }

    const QByteArray payload = serializePendingDeletes(restored);
    if (!writeWithBackup(pendingDeletesFilePath(libraryDir), backupPath, payload)) {
        if (outStatus) {
            outStatus->damaged = true;
            outStatus->error = QStringLiteral("Failed to restore .pending_delete.json from backup.");
        }
        return false;
    }

    if (outMap) *outMap = std::move(restored);
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::resetPendingDeletes(const QString& libraryDir,
                                             QMap<QString, bool>* outMap,
                                             StateFileStatus* outStatus) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) {
        setBusyStatus(outStatus);
        return false;
    }

    QFile::remove(pendingDeletesFilePath(libraryDir));
    QFile::remove(pendingDeletesBackupPath(libraryDir));
    if (outMap) outMap->clear();
    if (outStatus) *outStatus = {};
    return true;
}

bool DeletionStateStore::readUnselectedCodes(const QString& libraryDir,
                                             QSet<QString>* outUnselected) {
    if (outUnselected) outUnselected->clear();
    const QString path = selectionFilePath(libraryDir);
    if (!QFileInfo::exists(path)) return true;

    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) return false;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const auto doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return false;

    QSet<QString> unselected;
    for (const auto& v : doc.object().value(QStringLiteral("unselected")).toArray()) {
        if (v.isString()) {
            unselected.insert(v.toString());
        }
    }
    if (outUnselected) *outUnselected = std::move(unselected);
    return true;
}

bool DeletionStateStore::mutateUnselectedCodes(const QString& libraryDir,
                                               const QSet<QString>& addUnselected,
                                               const QSet<QString>& removeUnselected) {
    QLockFile lock(lockFilePath(libraryDir));
    if (!acquireStateLock(lock, libraryDir)) return false;
    return mutateUnselectedCodesUnlocked(libraryDir, addUnselected, removeUnselected);
}

} // namespace hakchi::games
