#include "games/DeletionState.h"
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

} // namespace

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

    QSet<QString> current;
    const QString path = selectionFilePath(libraryDir);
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

} // namespace hakchi::games
