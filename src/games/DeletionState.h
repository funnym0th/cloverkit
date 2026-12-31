#pragma once

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

namespace hakchi::games {

struct GameEntry;

enum class LibraryRole {
    PcLibrary,
    UsbLibrary
};

enum class DeleteAction {
    Ignore,      // original game, folder code (CLV-S-*), stock code (CLV-P-*), or invalid
    DeleteNow,   // never seen on any console (with readable seen-codes history)
    MarkPending  // seen on a console, currently on console, or seen-codes history unreadable
};

struct StateFileStatus {
    bool damaged = false;
    bool busy = false;
    QString error;

    bool isUnavailable() const { return damaged || busy; }
};

struct DeletePlan {
    QStringList deleteNowCodes;
    QStringList markPendingCodes;
};

struct PendingFinalizationPlan {
    QStringList confirmedAbsentCodes;
    QStringList unconfirmedCodes;
};

struct FreshDeletionSnapshot {
    QSet<QString> tombstones;
    StateFileStatus tombstonesStatus;
    QMap<QString, bool> pendingDeletes;
    StateFileStatus pendingDeletesStatus;

    bool isUnavailable() const {
        return tombstonesStatus.isUnavailable() || pendingDeletesStatus.isUnavailable();
    }
};

// Validate that a staged or recovered game directory contains a regular non-symlink
// <code>.desktop file and that any local payload referenced by Exec= under /var/games/<code>/
// or <code>/ exists inside dirPath as a regular non-symlink file.
// Legitimate launcher-only entries (no local payload referenced) pass.
bool validateStagedGameDirectory(const QString& dirPath,
                                 const QString& code,
                                 QString* errorOut = nullptr,
                                 const QSet<QString>* plannedFiles = nullptr);

// Recover or retire any interrupted atomic import swap journals (.import-tx-*.json) in libraryDir.
// Call only for PcLibrary before scanning games or pruning pending deletes.
// Returns the number of journals resolved (restored or retired); ambiguous journals are preserved and logged in warningsOut.
int recoverInterruptedImports(const QString& libraryDir, QStringList* warningsOut = nullptr);

// Pure decision helpers (no I/O, no console dependency)

bool isDeletionTrackableCode(const QString& code, bool isOriginal = false);

DeleteAction decideDeleteAction(const QString& code,
                                bool isOriginal,
                                const QSet<QString>& seenCodes,
                                bool seenCodesDamaged,
                                const QSet<QString>& currentlyOnConsole = {});

DeletePlan planDeletions(const QVector<GameEntry>& games,
                         const QStringList& requestedCodes,
                         const QSet<QString>& seenCodes,
                         bool seenCodesDamaged,
                         const QSet<QString>& currentlyOnConsole = {});

// Explicit removal list for SyncTasks::syncToConsole():
// unchecked custom games + pending deletions + tombstoned codes (all excluded from folder-move).
QStringList computeConsoleRemovalCodes(const QVector<GameEntry>& games,
                                       const QSet<QString>& pendingDeletes,
                                       const QSet<QString>& tombstones);

// Codes that automatic console imports must skip (tombstoned + pending deletion).
QSet<QString> computeAutoImportSkipCodes(const QSet<QString>& tombstones,
                                         const QSet<QString>& pendingDeletes);

// Damaged tombstones/pending deletes or busy state fail closed: skip automatic imports so deleted games cannot return.
bool canRunAutomaticImport(bool tombstonesDamaged,
                           bool deletionStateBusy = false,
                           bool pendingDeletesDamaged = false);

// Partition pending deletions into those confirmed absent on the console after a successful sync
// versus those that remain unconfirmed and must keep their local files + cancellable pending state.
PendingFinalizationPlan computeConfirmedPendingFinalizations(
    const QStringList& pendingDeletes,
    bool syncSucceeded,
    bool postSyncListingOk,
    const QSet<QString>& postSyncRemoteCodes);

// Filter a remote code listing to trackable custom games (excludes CLV-S-*, CLV-P-*, originals).
QSet<QString> filterSeenCodes(const QSet<QString>& remoteCodes,
                              const QSet<QString>& originalCodes = {});

// Invariant: a code present in the library and not pending deletion cannot stay tombstoned.
QSet<QString> computeTombstonesToClearForInvariant(const QVector<GameEntry>& games,
                                                   const QSet<QString>& pendingDeletes,
                                                   const QSet<QString>& tombstones);

// Count tombstoned games present on a console that are not already in the local library.
int countTombstonedGamesOnConsole(const QSet<QString>& remoteCodes,
                                  const QSet<QString>& tombstones,
                                  const QSet<QString>& libraryCodes);

// Tombstoned custom codes present on a console that a manual import would restore.
QSet<QString> computeRestorableDeletedCodes(const QSet<QString>& remoteCodes,
                                            const QSet<QString>& tombstones);

// Locked persistence for PC library state files (.deleted.json, .seen_codes.json,
// .pending_delete.json, .selection.json) using one QLockFile per library directory,
// QSaveFile atomic writes, .bak backups of the last valid copy, and fail-closed damaged handling.
class DeletionStateStore {
public:
    static QString lockFilePath(const QString& libraryDir);
    static QString tombstonesFilePath(const QString& libraryDir);
    static QString tombstonesBackupPath(const QString& libraryDir);
    static QString seenCodesFilePath(const QString& libraryDir);
    static QString seenCodesBackupPath(const QString& libraryDir);
    static QString pendingDeletesFilePath(const QString& libraryDir);
    static QString pendingDeletesBackupPath(const QString& libraryDir);
    static QString selectionFilePath(const QString& libraryDir);

    // Override QLockFile acquisition timeout (defaults to 5000 ms; useful for deterministic tests).
    static int lockTimeoutMs();
    static void setLockTimeoutMs(int timeoutMs);

    // Optional deterministic write-failure injection hook for unit tests (empty in production).
    // When set, returning false simulates a write/remove failure for targetPath.
    using WriteHook = std::function<bool(const QString& targetPath)>;
    static void setWriteHookForTesting(WriteHook hook);

    // Non-recursive short transaction: acquires .state.lock ONCE, parses .deleted.json and
    // .pending_delete.json directly without nested locking, and invokes action(snapshot).
    // Returns false and sets *outBusy = true if the lock cannot be acquired (action is not called).
    static bool withStateLockAndFreshDeletionState(
        const QString& libraryDir,
        const std::function<bool(const FreshDeletionSnapshot&)>& action,
        bool* outBusy = nullptr);

    // Called only with the store lock held. Cleanup of returned paths happens after unlock.
    static bool publishRestoreAlreadyLocked(const QString& libraryDir, const QString& code,
                                            const QString& stage, const FreshDeletionSnapshot& state,
                                            QString& retired, QString& cleanupJournal, QString& error);
    static bool cancelPending(const QString& libraryDir, const QString& code, bool forceSelected, bool& selected);
    // Explicit USB restore keeps the existing PC files, including local edits.
    static bool restoreExistingAlreadyLocked(const QString& libraryDir, const QString& code,
                                             const FreshDeletionSnapshot& state);
    static QStringList retireGames(const QString& libraryDir, const QStringList& codes,
                                   bool pendingOnly, StateFileStatus& status);
    static void reconcileExisting(const QString& libraryDir, const QSet<QString>& candidates,
                                  QSet<QString>& tombstones, StateFileStatus& status);

    // Write a durable QSaveFile swap journal (.import-tx-<id>.json) before moving destDir -> backupDir.
    static bool writeImportSwapJournal(const QString& journalPath,
                                       const QString& code,
                                       const QString& backupDirName,
                                       const QString& destDirName);

    // Acquire .state.lock and prune only candidateOrphans whose directory is confirmed absent after recovery.
    static bool prunePendingDeletesIfDirectoryMissing(const QString& libraryDir,
                                                    const QSet<QString>& candidateOrphans,
                                                    QMap<QString, bool>* outMap,
                                                    StateFileStatus* outStatus);

    static bool readTombstones(const QString& libraryDir,
                               QSet<QString>* outCodes,
                               StateFileStatus* outStatus);
    static bool mutateTombstonesAlreadyLocked(const QString& libraryDir,
                                          const QSet<QString>& addCodes,
                                          const QSet<QString>& removeCodes,
                                          QSet<QString>* outCodes,
                                          StateFileStatus* outStatus);
    static bool mutateTombstones(const QString& libraryDir,
                                 const QSet<QString>& addCodes,
                                 const QSet<QString>& removeCodes,
                                 QSet<QString>* outCodes,
                                 StateFileStatus* outStatus);
    static bool hasValidTombstonesBackup(const QString& libraryDir);
    static bool restoreTombstonesBackup(const QString& libraryDir,
                                        QSet<QString>* outCodes,
                                        StateFileStatus* outStatus);
    static bool resetTombstones(const QString& libraryDir,
                                QSet<QString>* outCodes,
                                StateFileStatus* outStatus);

    static bool readSeenCodes(const QString& libraryDir,
                              QSet<QString>* outCodes,
                              StateFileStatus* outStatus);
    static bool mutateSeenCodes(const QString& libraryDir,
                                const QSet<QString>& addCodes,
                                QSet<QString>* outCodes,
                                StateFileStatus* outStatus);
    static bool hasValidSeenCodesBackup(const QString& libraryDir);
    static bool restoreSeenCodesBackup(const QString& libraryDir,
                                       QSet<QString>* outCodes,
                                       StateFileStatus* outStatus);
    static bool resetSeenCodes(const QString& libraryDir,
                               QSet<QString>* outCodes,
                               StateFileStatus* outStatus);

    static bool readPendingDeletes(const QString& libraryDir,
                                   QMap<QString, bool>* outMap,
                                   StateFileStatus* outStatus);
    static bool mutatePendingDeletesAlreadyLocked(const QString& libraryDir,
                                              const QMap<QString, bool>& addIfMissing,
                                              const QSet<QString>& removeCodes,
                                              QMap<QString, bool>* outMap,
                                              StateFileStatus* outStatus);
    static bool mutatePendingDeletes(const QString& libraryDir,
                                     const QMap<QString, bool>& addIfMissing,
                                     const QSet<QString>& removeCodes,
                                     QMap<QString, bool>* outMap,
                                     StateFileStatus* outStatus);
    static bool hasValidPendingDeletesBackup(const QString& libraryDir);
    static bool restorePendingDeletesBackup(const QString& libraryDir,
                                            QMap<QString, bool>* outMap,
                                            StateFileStatus* outStatus);
    static bool resetPendingDeletes(const QString& libraryDir,
                                    QMap<QString, bool>* outMap,
                                    StateFileStatus* outStatus);

    static bool readUnselectedCodes(const QString& libraryDir,
                                    QSet<QString>* outUnselected);
    static bool mutateUnselectedCodes(const QString& libraryDir,
                                      const QSet<QString>& addUnselected,
                                      const QSet<QString>& removeUnselected);
};

} // namespace hakchi::games
