#pragma once

#include "core/ConsoleTypes.h"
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

class GameLibrary : public QObject {
    Q_OBJECT

public:
    explicit GameLibrary(QString libraryDir = {}, QObject* parent = nullptr);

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
    bool removeGame(const QString& code);
    int removeGames(const QStringList& codes);
    void setSelected(const QString& code, bool selected, bool persist = true);
    void saveSelectionState() const;

    bool isPendingDelete(const QString& code) const;
    QStringList pendingDeleteCodes() const;
    bool pendingDeletePreviousSelection(const QString& code, bool fallback = true) const;
    void setPendingDelete(const QString& code, bool pending, bool prevSelected = true);
    bool cancelPendingDelete(const QString& code);
    void clearPendingDeletes(const QStringList& codes);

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
    void loadOriginalGames();
    void loadSelectionState();
    void loadPendingDeletes();
    void savePendingDeletes() const;

    QString libraryDir_;
    QString customPatchesDir_;
    core::ConsoleType consoleType_ = core::ConsoleType::SNES_USA;
    QSet<QString> remoteBinaries_;
    QMap<QString, bool> pendingDeletes_;
    bool includeOriginalGames_ = true;
    bool autoPatchOnImport_ = true;
    CoverOptions coverOptions_;
    QVector<GameEntry> games_;
};

} // namespace hakchi::games
