#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"
#include "games/FolderStructure.h"
#include "games/GameLibrary.h"

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>
#include <functional>

namespace hakchi::tasks {

struct SyncOptions {
    int maxGamesPerFolder = 30; // 0 = no folder splitting
    bool separateGameStorage = true;
    games::FolderStructure customFolders; // When customFolders.enabled == true, overrides automatic splitting
};

struct SyncFileInfo {
    QString relativePath; // Canonical "./000/CLV-U-ABCDE/..."
    int64_t fileSize = 0;
    int64_t mtimeUnixSec = 0;
    QString localPath;       // Full local file path (empty for generated/remote entries)
    QByteArray inlineData;   // Non-empty for generated folder .desktop files

    bool matches(const SyncFileInfo& other) const;
};

// Maps custom game code ("CLV-U-...") -> (relInsideGame -> SyncFileInfo)
using RemoteGameFiles = QHash<QString, QHash<QString, SyncFileInfo>>;

struct StagedImportResult {
    int importedCount = 0;
    int skippedCount = 0;
    int failedCount = 0;
    bool stateUnavailable = false;
    QStringList importedCodes;
    QSet<QString> publishedCodes;
    QStringList skippedCodes;
    QSet<QString> skippedExistingCodes;
    QSet<QString> skippedPolicyCodes;
    QSet<QString> skippedInvalidCodes;
    QStringList failedCodes;
    QString error;

    bool ok() const { return failedCount == 0 && !stateUnavailable; }
};

struct SyncApproval {
    explicit SyncApproval(const games::GameLibrary& library);
    bool matches(const games::GameLibrary& library) const;
private:
    QSet<QString> pending, tombstones;
    QHash<QString, bool> selection;
};

struct SyncConsoleResult {
    bool syncSucceeded = false;
    bool removalVerified = false;
    QString uploadPath;
    QStringList confirmedAbsentPendingCodes;
    QStringList unconfirmedPendingCodes;
};

struct StagedImportOptions {
    bool onlyMissing = false;
    QSet<QString> skipCodes;
    // When true, re-reads .deleted.json and .pending_delete.json under a single .state.lock
    // immediately before publishing each staged directory and skips any tombstoned/pending code
    // not explicitly listed in allowedRestoreCodes.
    bool recheckPcDeletionState = true;
    QSet<QString> allowedRestoreCodes;

    // Optional deterministic hooks for unit testing (empty in production).
    std::function<void(const QString& code)> beforePublishHook;
    std::function<bool(const QString& srcPath, const QString& dstPath)> renameDirHook;
    std::function<bool(const QString& srcFile, const QString& dstFile)> copyFileHook;
};

class SyncTasks {
public:
    // Exact parser for Hakchi2-CE's `find . -type f -exec sh -c "stat \"{}\" -c \"%n %s %y\"" \;`
    static QVector<SyncFileInfo> parseRemoteStatOutput(const QString& output);

    static QStringList removalActivity(const games::GameLibrary& library,
                                       const QSet<QString>& presentBeforeRemoval,
                                       bool verified, const QSet<QString>& remaining);
    static QStringList uploadActivity(const games::GameLibrary& library,
                                      const QVector<SyncFileInfo>& uploaded,
                                      const QHash<QString, QString>& previousFolders);

    // Resolve the exact remote uploadPath used by syncToConsole() (including separateGameStorage).
    static QString resolveUploadPath(const core::ConsoleInfo& info, const SyncOptions& opts = {});

    // Resolve the read-only squashfs directory holding stock CLV-P-* original games (e.g. /var/squashfs/usr/share/games).
    static QString resolveOriginalGamesSquashFsPath(const core::ConsoleInfo& info);

    // Build shell script that cleans stale/broken/misplaced CLV-P-* symlinks & stub dirs under uploadPath
    // and populates real CLV-P-* directories with symlinks into origBase (and copied .desktop files).
    static QString buildOriginalGamesLinkScript(const QString& uploadPath,
                                                const QString& origBase,
                                                const games::GameLibrary& library,
                                                const SyncOptions& opts = {});

    // Build shell script that removes stale CLV-S-* navigation folders under uploadPath not present in localSet.
    static QString buildStaleFolderCleanupScript(const QString& uploadPath,
                                                 const QVector<SyncFileInfo>& localSet);

    // Pure decision helper: abort sync if pre-sync import failed or was cancelled.
    static bool shouldProceedWithSyncAfterPreImport(bool hasMissingGames,
                                                    bool preImportSucceeded,
                                                    bool cancelled);

    // Pure decision helper: mark initial import complete for a console model only when no missing
    // games were skipped due to unreadable/incomplete entries or all-skipped archives.
    static bool shouldMarkInitialImportComplete(bool hasMissingGames,
                                                bool importOk,
                                                bool cancelled,
                                                const StagedImportResult& res);

    // Shell commands shared by sync and the offline command tests.
    static QString prepareStorage(const core::ConsoleInfo& info, const QString& uploadPath);
    static QString storageCheck(const core::ConsoleInfo& info, const QString& uploadPath,
                                bool prepare);
    static QString removalScript(const QString& escapedUploadPath, const QStringList& codes);
    static bool parseVerifiedListing(const QByteArray& output, QSet<QString>& codes);

    // Build pre-remount full-recursive verification script for pending-delete names under uploadPath.
    static QString buildPostRemovalVerificationScript(const QString& escapedUploadPath,
                                                      const QStringList& pendingCodes);

    // Parse output/exit status from a remote directory listing (distinguishes empty existing dir from missing/error).
    static QSet<QString> parseRemoteGameCodesListing(int exitCode,
                                                     bool shellOnline,
                                                     const QString& stdoutText,
                                                     bool* okOut = nullptr);

    // Build canonical "./000/..." (or "./001/...", "./002/..." when split) file list from selected games
    static QVector<SyncFileInfo> buildLocalSyncSet(const games::GameLibrary& library,
                                                   const SyncOptions& opts = {});

    // Validate before either transfer can modify or remove existing games.
    static QVector<SyncFileInfo> verifiedTransferFiles(const games::GameLibrary& library,
                                                       const SyncOptions& opts);

    // 100% read-only: list CLV-* game codes currently installed on the console (fast .desktop scan).
    // When okOut is non-null, sets *okOut = true only after a complete, successful remote listing.
    static QSet<QString> listRemoteGameCodes(core::HakchiManager* mgr, bool* okOut = nullptr);

    // 100% read-only: list CLV-* game codes inside a specific remote directory (e.g. exact uploadPath).
    // Returns okOut = false if remotePath does not exist or enumeration fails; distinguishes empty existing dir (okOut = true, {}).
    static QSet<QString> listRemoteGameCodesInPath(core::HakchiManager* mgr,
                                                   const QString& remotePath,
                                                   bool* okOut = nullptr);

    // 100% read-only: stat files for custom games currently installed on the console
    static RemoteGameFiles listRemoteGameFiles(core::HakchiManager* mgr);

    // Compare a local custom game's files against the connected console's stat snapshot
    static bool isGameModifiedOnRemote(const games::GameEntry& game,
                                       const RemoteGameFiles& remoteFiles);

    // 100% read-only: cache original game box art from console squashfs (1:1 with GameCacheTask.cs)
    static bool cacheOriginalBoxArt(core::HakchiManager* mgr,
                                    games::GameLibrary* library,
                                    core::TaskContext& ctx);

    // Import extracted CLV-* game folders from a staging directory into libraryDir safely via
    // sibling staging + single-lock fresh deletion state check + atomic sibling swap.
    static StagedImportResult importStagedGamesDirectoryDetailed(const QString& stagingDir,
                                                                 const QString& libraryDir,
                                                                 const StagedImportOptions& opts = {});

    // Convenience wrapper returning imported count (uses safe sibling swap + fresh state recheck).
    static int importStagedGamesDirectory(const QString& stagingDir,
                                          const QString& libraryDir,
                                          bool onlyMissing = false,
                                          const QSet<QString>& skipCodes = {});

    // 100% read-only: pull existing CLV-* games from the connected console into local library
    static bool importGamesFromConsole(core::HakchiManager* mgr,
                                       games::GameLibrary* library,
                                       core::TaskContext& ctx,
                                       bool onlyMissing = false,
                                       const QSet<QString>& skipCodes = {},
                                       const QSet<QString>& allowedRestoreCodes = {},
                                       StagedImportResult* resultOut = nullptr);
    static bool importGamesFromConsole(core::HakchiManager* mgr,
                                       const QString& libraryDir,
                                       core::TaskContext& ctx,
                                       bool onlyMissing = false,
                                       const QSet<QString>& skipCodes = {},
                                       const QSet<QString>& allowedRestoreCodes = {},
                                       StagedImportResult* resultOut = nullptr);

    // Non-destructive sync: uploads checked custom games & links checked originals (never deletes existing console games)
    static bool syncToConsole(core::HakchiManager* mgr,
                              const games::GameLibrary& library,
                              core::TaskContext& ctx,
                              const SyncOptions& opts = {},
                              SyncConsoleResult* resultOut = nullptr);

    // Explicitly removes a single game code from the console when requested by the user
    static bool removeGameFromConsole(core::HakchiManager* mgr,
                                      const QString& gameCode,
                                      core::TaskContext& ctx);
};

} // namespace hakchi::tasks
