#pragma once

#include "core/ConsoleTypes.h"
#include "games/DeletionState.h"
#include "games/DesktopFile.h"

#include <QImage>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>

namespace hakchi::games {

struct GameEntry {
    QString code;         // e.g. CLV-U-ABCDE or CLV-P-SAAAE
    QString directory;    // Full local path to CLV-* directory (empty for built-in originals)
    QString desktopPath;  // Full local path to <code>.desktop
    QString coverPath;    // Full local path to <code>.png (if present)
    DesktopFile desktop;
    int64_t totalSize = 0;
    bool isOriginal = false;
    bool selected = true;
};

struct CoverOptions {
    bool compressPng = false;
    bool centerThumbnail = false;
};

struct DeleteGamesResult {
    QStringList deletedNow;
    QStringList markedPending;
    QStringList failed;
    bool tombstoneStateDamaged = false;
    bool stateBusy = false;
};

class GameLibrary : public QObject {
    Q_OBJECT

public:
    explicit GameLibrary(LibraryRole role, QString libraryDir = {}, QObject* parent = nullptr);

    LibraryRole role() const { return role_; }
    QString libraryDir() const { return libraryDir_; }
    QString cacheDir() const;
    void setLibraryDir(const QString& dir);

    core::ConsoleType consoleType() const { return consoleType_; }
    void setConsoleType(core::ConsoleType type);
    void setRemoteBinaries(const QSet<QString>& bins) { remoteBinaries_ = bins; }
    const QSet<QString>& remoteBinaries() const { return remoteBinaries_; }

    CoverOptions coverOptions() const { return coverOptions_; }
    void setCoverOptions(CoverOptions opts) { coverOptions_ = opts; }

    bool includeOriginalGames() const { return includeOriginalGames_; }
    void setIncludeOriginalGames(bool include);

    bool autoPatchOnImport() const { return autoPatchOnImport_; }
    void setAutoPatchOnImport(bool enabled) { autoPatchOnImport_ = enabled; }

    void setCustomPatchesDir(const QString& dir) { customPatchesDir_ = dir; }
    static QStringList findPatchesForCrc32(uint32_t crc32, const QStringList& extraDirs = {});

    void reload();
    void reloadWithoutTombstoneReconcile();
    const QVector<GameEntry>& games() const { return games_; }
    GameEntry* findByCode(const QString& code);
    const GameEntry* findByCode(const QString& code) const;

    // Import NES (.nes), SNES (.sfc, .smc, .sfrom), or archive (.zip, .7z) containing ROMs
    QVector<GameEntry> importRomOrArchive(const QString& filePath,
                                          bool convertSnesToSfrom = true,
                                          bool autoCompress = false);
    GameEntry importRom(const QString& romFilePath,
                        bool convertSnesToSfrom = true,
                        bool autoCompress = false);
    GameEntry createCustomApp(const QString& name, const QString& execCommand = {});

    static QImage prepareCoverImage(const QImage& source,
                                    int targetW,
                                    int targetH,
                                    bool centerThumbnail,
                                    bool compressPng);

    bool isGameCompressed(const QString& code) const;
    bool compressGame(const QString& code, QString* errorOut = nullptr);
    bool decompressGame(const QString& code, QString* errorOut = nullptr);

    bool saveGame(const QString& code, const DesktopFile& updated, bool snesExtraFields = true);
    bool setCoverImage(const QString& code, const QString& imagePath);
    bool setCoverImage(const QString& code, const QImage& image);
    bool clearCoverImage(const QString& code);

    // Explicit deletion intent:
    // - deleteGames(): user deletion (follows seen/unseen policy; writes tombstones for unseen)
    // - finalizePendingDeletes(): post-sync cleanup (writes tombstones before removing files)
    // - removeGame()/removeGames(): internal removal (never writes tombstones)
    DeleteGamesResult deleteGames(const QStringList& codes,
                                  const QSet<QString>& currentlyOnConsole = {});
    int finalizePendingDeletes(const QStringList& codes);
    bool removeGame(const QString& code);
    int removeGames(const QStringList& codes);

    bool setSelected(const QString& code, bool selected, bool persist = true);
    void saveSelectionState() const;

    bool isPendingDelete(const QString& code) const;
    QStringList pendingDeleteCodes() const;
    QSet<QString> pendingDeleteCodeSet() const;
    bool pendingDeletePreviousSelection(const QString& code, bool fallback = true) const;
    void setPendingDelete(const QString& code, bool pending, bool prevSelected = true);
    bool cancelPendingDelete(const QString& code);
    bool clearPendingDeletes(const QStringList& codes);
    bool isPendingDeleteStateDamaged() const { return pendingDeletesStatus_.damaged; }
    bool isPendingDeleteStateBusy() const { return pendingDeletesStatus_.busy; }
    bool hasPendingDeleteBackup() const;
    bool restorePendingDeleteBackup();
    bool resetPendingDeleteState();

    // Library-wide tombstones (.deleted.json)
    bool isTombstoned(const QString& code) const;
    const QSet<QString>& tombstonedCodes() const { return tombstones_; }
    bool clearTombstones(const QSet<QString>& codes);
    bool isTombstoneStateDamaged() const { return tombstonesStatus_.damaged; }
    bool isTombstoneStateBusy() const { return tombstonesStatus_.busy; }
    QString tombstoneStateError() const { return tombstonesStatus_.error; }
    bool hasTombstoneBackup() const;
    bool restoreTombstoneBackup();
    bool resetTombstoneState();

    // Seen-on-console code union (.seen_codes.json)
    bool isSeenCode(const QString& code) const;
    const QSet<QString>& seenCodes() const { return seenCodes_; }
    bool recordSeenCodes(const QSet<QString>& remoteCodes);
    bool isSeenCodesStateDamaged() const { return seenCodesStatus_.damaged; }
    bool isSeenCodesStateBusy() const { return seenCodesStatus_.busy; }
    QString seenCodesStateError() const { return seenCodesStatus_.error; }
    bool hasSeenCodesBackup() const;
    bool restoreSeenCodesBackup();
    bool resetSeenCodesState();

    bool isDeletionStateBusy() const {
        return tombstonesStatus_.busy || pendingDeletesStatus_.busy || seenCodesStatus_.busy;
    }
    bool isDeletionStateDamaged() const {
        return tombstonesStatus_.damaged || pendingDeletesStatus_.damaged || seenCodesStatus_.damaged;
    }

    // Finalize explicit manual console restoration ONLY for codes in (approvedRestoreCodes ∩ publishedCodes).
    // Persists selection before clearing pending/tombstone state and never reconciles tombstones prematurely.
    bool finalizeRestoredConsoleGames(const QSet<QString>& approvedRestoreCodes,
                                      const QSet<QString>& publishedCodes,
                                      QString* errorOut = nullptr);

    // 1:1 with Hakchi2-CE SnesGame.MakeSfrom
    static QByteArray convertSnesRomToSfrom(const QByteArray& rawRomNoHeader, uint8_t* outSaveCount = nullptr);

    // Check ROM compatibility with the currently assigned built-in emulator (Kachikachi / Canoe).
    // Returns empty string when compatible, original, compressed, or assigned to a RetroArch core.
    static QString compatibilityWarning(const GameEntry& entry, const QString& execOverride = {});

signals:
    void libraryChanged();

private:
    static int64_t directorySize(const QString& dirPath);
    static QString cleanGameTitleFromFilename(const QString& filePath);
    QString resolveDesktopEntriesDir() const;
    void reloadInternal(bool reconcileTombstones);
    void loadOriginalGames();
    void loadSelectionState();
    void loadPendingDeletes();
    void pruneOrphanedPendingDeletes();
    void loadTombstones();
    void loadSeenCodes();
    void reconcileTombstoneInvariant();

    LibraryRole role_ = LibraryRole::PcLibrary;
    QString libraryDir_;
    QString customPatchesDir_;
    core::ConsoleType consoleType_ = core::ConsoleType::SNES_USA;
    QSet<QString> remoteBinaries_;
    QMap<QString, bool> pendingDeletes_;
    StateFileStatus pendingDeletesStatus_;
    QSet<QString> tombstones_;
    StateFileStatus tombstonesStatus_;
    QSet<QString> seenCodes_;
    StateFileStatus seenCodesStatus_;
    bool includeOriginalGames_ = true;
    bool autoPatchOnImport_ = true;
    CoverOptions coverOptions_;
    QVector<GameEntry> games_;
};

} // namespace hakchi::games
