#include "games/GameLibrary.h"
#include "games/CartDatabase.h"
#include "games/CoreRegistry.h"
#include "games/RomPatcher.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace hakchi::games {

namespace {

inline void writeLe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void writeLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
           | (static_cast<uint32_t>(p[1]) << 8)
           | (static_cast<uint32_t>(p[2]) << 16)
           | (static_cast<uint32_t>(p[3]) << 24);
}

// 1:1 with Hakchi2-CE SnesGame.SnesRomHeader.GameTitle
QString parseSnesInternalTitle(const uint8_t* h) {
    for (int i = 0; i < 21; ++i) {
        if (h[i] == 0x00 || h[i] == 0xFF) return {};
    }
    if (h[0] == 0x20) return {};
    int len = 21;
    while (len > 0 && h[len - 1] == 0x20) --len;
    QString out;
    out.reserve(len);
    for (int i = 0; i < len; ++i) {
        out.append((h[i] < 0x80) ? QChar(h[i]) : QLatin1Char('?'));
    }
    return out;
}

// Score 32-byte SNES internal header slice
int scoreSnesHeaderSlice(const QByteArray& slice, bool isHiRom) {
    if (slice.size() < 32) return -1;
    const auto* h = reinterpret_cast<const uint8_t*>(slice.constData());
    int score = 0;

    const uint16_t complement = readLe16(h + 28);
    const uint16_t checksum = readLe16(h + 30);
    if ((complement ^ checksum) == 0xFFFFu && checksum != 0 && complement != 0) {
        score += 4;
    }

    int printable = 0;
    for (int i = 0; i < 21; ++i) {
        if (h[i] >= 0x20 && h[i] <= 0x7E) ++printable;
    }
    if (printable >= 16) score += 2;

    const uint8_t mapMode = h[21];
    if (!isHiRom && (mapMode & 0x01u) == 0) score += 1;
    if (isHiRom && (mapMode & 0x01u) == 1) score += 1;
    return score;
}

struct ParsedSnesHeader {
    bool valid = false;
    bool isHiRom = false;
    QString gameTitle;
    uint8_t romChipType = 0;
    uint8_t sramSize = 0;
    uint8_t country = 0;
};

// 1:1 with Hakchi2-CE SnesGame.GetCorrectHeader (with ExHiROM + score fallback)
ParsedSnesHeader detectSnesHeaderFromSlices(const QByteArray& lo32,
                                            const QByteArray& hi32,
                                            const QByteArray& exHi32 = {}) {
    if (exHi32.size() >= 32) {
        const auto* ex = reinterpret_cast<const uint8_t*>(exHi32.constData());
        const uint8_t exMap = ex[21];
        const uint16_t exComp = readLe16(ex + 28);
        const uint16_t exSum = readLe16(ex + 30);
        if ((exMap == 0x25 || exMap == 0x35)
            && ((exSum ^ 0xFFFFu) == exComp) && exSum != 0 && exComp != 0) {
            ParsedSnesHeader out;
            out.valid = true;
            out.isHiRom = true;
            out.gameTitle = parseSnesInternalTitle(ex);
            out.romChipType = ex[22];
            out.sramSize = ex[24];
            out.country = ex[25];
            return out;
        }
    }

    const bool hasLo = (lo32.size() >= 32);
    const bool hasHi = (hi32.size() >= 32);
    if (!hasLo && !hasHi) return {};

    bool chooseHi = false;
    if (hasLo && !hasHi) {
        chooseHi = false;
    } else if (!hasLo && hasHi) {
        chooseHi = true;
    } else {
        const auto* lo = reinterpret_cast<const uint8_t*>(lo32.constData());
        const auto* hi = reinterpret_cast<const uint8_t*>(hi32.constData());
        const uint16_t loComp = readLe16(lo + 28);
        const uint16_t loSum = readLe16(lo + 30);
        const uint16_t hiComp = readLe16(hi + 28);
        const uint16_t hiSum = readLe16(hi + 30);

        const bool loChkOk = ((loSum ^ 0xFFFFu) == loComp) && loSum != 0 && loComp != 0;
        const bool hiChkOk = ((hiSum ^ 0xFFFFu) == hiComp) && hiSum != 0 && hiComp != 0;
        const QString titleLo = parseSnesInternalTitle(lo);
        const QString titleHi = parseSnesInternalTitle(hi);

        if (loChkOk && !hiChkOk) {
            chooseHi = false;
        } else if (!loChkOk && hiChkOk) {
            chooseHi = true;
        } else if (!titleLo.isEmpty() && titleHi.isEmpty()) {
            chooseHi = false;
        } else if (titleLo.isEmpty() && !titleHi.isEmpty()) {
            chooseHi = true;
        } else if (titleLo == titleHi && ((lo[21] & 1u) == 0)) {
            chooseHi = false;
        } else if (titleLo == titleHi && ((hi[21] & 1u) == 1)) {
            chooseHi = true;
        } else {
            chooseHi = (scoreSnesHeaderSlice(hi32, true) > scoreSnesHeaderSlice(lo32, false));
        }
    }

    const QByteArray& chosen = chooseHi ? hi32 : lo32;
    const auto* h = reinterpret_cast<const uint8_t*>(chosen.constData());
    ParsedSnesHeader out;
    out.valid = true;
    out.isHiRom = chooseHi;
    out.gameTitle = parseSnesInternalTitle(h);
    out.romChipType = h[22];
    out.sramSize = h[24];
    out.country = h[25];
    return out;
}

// 1:1 with Hakchi2-CE SnesGame.knownPresets
const QHash<QString, uint16_t>& snesKnownPresets() {
    static const QHash<QString, uint16_t> presets = {
        {QStringLiteral("SUPER MARIOWORLD"), 0x1011},
        {QStringLiteral("F-ZERO"), 0x1018},
        {QStringLiteral("SUPER MARIO KART"), 0x10BD},
        {QStringLiteral("Super Metroid"), 0x1040},
        {QStringLiteral("EARTH BOUND"), 0x1070},
        {QStringLiteral("Kirby's Dream Course"), 0x1058},
        {QStringLiteral("DONKEY KONG COUNTRY"), 0x1077},
        {QStringLiteral("KIRBY SUPER DELUXE"), 0x109F},
        {QStringLiteral("Super Punch-Out!!"), 0x10A9},
        {QStringLiteral("MEGAMAN X"), 0x1109},
        {QStringLiteral("SUPER GHOULS'N GHOST"), 0x1003},
        {QStringLiteral("Street Fighter2 Turb"), 0x1065},
        {QStringLiteral("SUPER MARIO RPG"), 0x109E},
        {QStringLiteral("FINAL FANTASY 3"), 0x10DC},
        {QStringLiteral("SUPER CASTLEVANIA 4"), 0x1030},
        {QStringLiteral("CONTRA3 THE ALIEN WA"), 0x1036},
        {QStringLiteral("STAR FOX"), 0x1242},
        {QStringLiteral("STARFOX2"), 0x123C},
        {QStringLiteral("SHVC FIREEMBLEM"), 0x102B},
        {QStringLiteral("SUPER DONKEY KONG"), 0x1023},
        {QStringLiteral("ROCKMAN X"), 0x110A},
        {QStringLiteral("CHOHMAKAIMURA"), 0x1004},
        {QStringLiteral("SeikenDensetsu 2"), 0x10B2},
        {QStringLiteral("FINAL FANTASY 6"), 0x10DD},
        {QStringLiteral("CONTRA SPIRITS"), 0x1037},
        {QStringLiteral("ganbare goemon"), 0x1048},
        {QStringLiteral("SUPER FORMATION SOCC"), 0x1240},
        {QStringLiteral("YOSSY'S ISLAND"), 0x1243},
        {QStringLiteral("FINAL FIGHT"), 0x100E},
        {QStringLiteral("DIDDY'S KONG QUEST"), 0x105D},
        {QStringLiteral("BREATH OF FIRE 2"), 0x1068},
        {QStringLiteral("FINAL FIGHT 2"), 0x10E1},
        {QStringLiteral("MEGAMAN X2"), 0x1117},
        {QStringLiteral("FINAL FIGHT 3"), 0x10E3},
        {QStringLiteral("GENGHIS KHAN 2"), 0x10C4},
        {QStringLiteral("CASTLEVANIA DRACULA"), 0x1131},
        {QStringLiteral("STREET FIGHTER ALPHA"), 0x10DF},
        {QStringLiteral("MEGAMAN 7"), 0x113A},
        {QStringLiteral("MEGAMAN X3"), 0x113D},
        {QStringLiteral("Breath of Fire"), 0x1144},
    };
    return presets;
}

// 1:1 with Hakchi2-CE SnesGame.problemGames
const QSet<QString>& snesProblemGames() {
    static const QSet<QString> problems = {
        QStringLiteral("ActRaiser-2 USA"),
        QStringLiteral("ALIEN vs. PREDATOR"),
        QStringLiteral("ASTERIX"),
        QStringLiteral("BATMAN--REVENGE JOKER"),
        QStringLiteral("???????S???????????"),
        QStringLiteral("CHAMPIONSHIP POOL"),
        QStringLiteral("ClayFighter 2"),
        QStringLiteral("CLOCK TOWER SFX"),
        QStringLiteral("COOL WORLD"),
        QStringLiteral("CRYSTAL BEANS"),
        QStringLiteral("CYBER KNIGHT 2"),
        QStringLiteral("ASCII DARK LAW"),
        QStringLiteral("DIRT TRAX FX"),
        QStringLiteral("DBZ HYPER DIMENSION"),
        QStringLiteral("DRAGON BALL Z HD"),
        QStringLiteral("DRAGONBALL Z 2"),
        QStringLiteral("SFX DRAGONBALLZ2"),
        QStringLiteral("SFX SUPERBUTOUDEN2"),
        QStringLiteral("DUNGEON MASTER"),
        QStringLiteral("EARTHWORM JIM 2"),
        QStringLiteral("F1 WORLD CHAMP EDTION"),
        QStringLiteral("FACEBALL 2000"),
        QStringLiteral("THE FIREMEN     PAL"),
        QStringLiteral("HAMMERIN' HARRY (JPN)"),
        QStringLiteral("HARMELUNNOBAIOLINHIKI"),
        QStringLiteral("HOME ALONE"),
        QStringLiteral("HUMAN GRANDPRIX"),
        QStringLiteral("HUMAN GRANDPRIX 3"),
        QStringLiteral("ILLUSION OF GAIA USA"),
        QStringLiteral("ILLUSION OF TIME ENG"),
        QStringLiteral("JumpinDerby"),
        QStringLiteral("KRUSTYS SUPERFUNHOUSE"),
        QStringLiteral("Mario's Time Machine"),
        QStringLiteral("MARKOS MAGIC FOOTBALL"),
        QStringLiteral("POWER RANGERS FIGHT"),
        QStringLiteral("MOMOTETSU HAPPY"),
        QStringLiteral("NHL HOCKEY 1998"),
        QStringLiteral("RENDERING RANGER R2"),
        QStringLiteral("ROBOTREK 1 USA"),
        QStringLiteral("ROMANCING SAGA3"),
        QStringLiteral("SD??????GX"),
        QStringLiteral("SECRET OF EVERMORE"),
        QStringLiteral("SIM CITY 2000"),
        QStringLiteral("SMASH TENNIS"),
        QStringLiteral("Star Ocean"),
        QStringLiteral("STREET FIGHTER ALPHA2"),
        QStringLiteral("SUPER BASES LOADED 2"),
        QStringLiteral("PANIC BOMBER WORLD"),
        QStringLiteral("TALES OF PHANTASIA"),
        QStringLiteral("TERRANIGMA P"),
        QStringLiteral("TOP GEAR 3000"),
        QStringLiteral("UNIRACERS"),
        QStringLiteral("WARIO'S WOODS"),
        QStringLiteral("WORLD CLASS RUGBY"),
        QStringLiteral("WORLD CUP STRIKER"),
        QStringLiteral("WORLD MASTERS GOLF"),
        QStringLiteral("WWF SUPER WRESTLEMANI"),
        QStringLiteral("WRESTLEMANIA"),
        QStringLiteral("SENSIBLE SOCCER"),
    };
    return problems;
}

bool isCanoeSupportedChip(uint8_t romChipType) {
    switch (romChipType) {
        case 0x00: // ROM only
        case 0x01: // ROM + RAM
        case 0x02: // ROM + RAM + Battery
        case 0x03: // DSP-1
        case 0x04: // DSP-1 + RAM
        case 0x05: // DSP-1 + RAM + Battery
        case 0x13: // Super FX
        case 0x14: // Super FX + RAM
        case 0x15: // Super FX + RAM + Battery
        case 0x1A: // Super FX 2
        case 0x32: // SA-1
        case 0x34: // SA-1 + RAM
        case 0x35: // SA-1 + RAM + Battery
        case 0xF3: // CX4 (Mega Man X2 / X3)
            return true;
        default:
            return false;
    }
}

bool isSnesPalRegion(uint8_t country) {
    return (country >= 0x02 && country <= 0x0C) || country == 0x0E || country == 0x11;
}

bool isKachikachiSupportedMapper(uint8_t mapper) {
    switch (mapper) {
        case 0:
        case 1:
        case 2:
        case 3:
        case 4:
        case 5:
        case 7:
        case 9:
        case 10:
            return true;
        default:
            return false;
    }
}

struct CachedCompatEntry {
    qint64 mtimeMs = 0;
    qint64 size = 0;
    QString warning;
};

QMutex gCompatCacheMutex;
QHash<QString, CachedCompatEntry> gCompatCache;

QString find7zBinary();

} // namespace

GameLibrary::GameLibrary(LibraryRole role, QString libraryDir, QObject* parent)
    : QObject(parent),
      role_(role),
      libraryDir_(std::move(libraryDir)) {
    if (libraryDir_.isEmpty()) {
        libraryDir_ = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/games");
    }
    if (role_ == LibraryRole::PcLibrary) {
        QDir().mkpath(libraryDir_);
        QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/patches"));
    }
}

QString GameLibrary::cacheDir() const {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/games_cache");
}

void GameLibrary::setLibraryDir(const QString& dir) {
    if (dir.isEmpty() || dir == libraryDir_) return;
    libraryDir_ = dir;
    if (role_ == LibraryRole::PcLibrary) {
        QDir().mkpath(libraryDir_);
    }
    reload();
}

void GameLibrary::setConsoleType(core::ConsoleType type) {
    if (type == consoleType_) return;
    consoleType_ = type;
    reload();
}

void GameLibrary::setIncludeOriginalGames(bool include) {
    if (includeOriginalGames_ == include) return;
    includeOriginalGames_ = include;
    reload();
}

QString GameLibrary::resolveDesktopEntriesDir() const {
    const QString sysCode = core::consoleTypeToSystemCode(consoleType_);
    if (sysCode.isEmpty()) return {};

    QStringList searchRoots = {
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/data/desktop_entries"),
    };
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        searchRoots << QDir::cleanPath(appDir + QStringLiteral("/../data/desktop_entries"))
                    << QDir::cleanPath(appDir + QStringLiteral("/data/desktop_entries"));
    }
    for (const QString& gen : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        searchRoots << QDir(gen).filePath(QStringLiteral("cloverkit/data/desktop_entries"));
    }
    searchRoots << QStringLiteral("/usr/share/cloverkit/data/desktop_entries");
    for (const QString& root : searchRoots) {
        QString candidate = QDir(root).filePath(sysCode);
        if (QDir(candidate).exists()) {
            return candidate;
        }
    }
    return {};
}

void GameLibrary::loadOriginalGames() {
    const QString entriesDir = resolveDesktopEntriesDir();
    if (entriesDir.isEmpty()) return;

    QDir dir(entriesDir);
    const QStringList files = dir.entryList({QStringLiteral("*.desktop")}, QDir::Files, QDir::Name);
    for (const QString& fileName : files) {
        const QString fullPath = dir.filePath(fileName);
        try {
            DesktopFile df = DesktopFile::loadFromFile(fullPath);
            QString code = df.code.isEmpty() ? QFileInfo(fileName).completeBaseName() : df.code;
            if (findByCode(code)) {
                continue; // Custom override already loaded from libraryDir_
            }

            GameEntry entry;
            entry.code = code;
            entry.desktopPath = fullPath;
            entry.desktop = std::move(df);
            entry.desktop.code = code;
            entry.isOriginal = true;
            entry.totalSize = 0;

            // Load cached original box art pulled from the user's own console (1:1 with GameCacheTask.cs)
            QString cachedCover = QDir(cacheDir()).filePath(code + QLatin1Char('/') + code + QStringLiteral(".png"));
            if (QFile::exists(cachedCover)) {
                entry.coverPath = cachedCover;
            }
            games_.push_back(std::move(entry));
        } catch (...) {
        }
    }
}

int64_t GameLibrary::directorySize(const QString& dirPath) {
    int64_t total = 0;
    QDirIterator it(dirPath, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

QString GameLibrary::cleanGameTitleFromFilename(const QString& filePath) {
    QString base = QFileInfo(filePath).completeBaseName();
    // Strip common GoodTools / No-Intro region & dump tags like (USA), [!], (Rev 1)
    static const QRegularExpression tagsRe(QStringLiteral(R"(\s*[\(\[][^\)\]]*[\)\]])"));
    base.remove(tagsRe);
    base.replace(QLatin1Char('_'), QLatin1Char(' '));
    return base.trimmed();
}

void GameLibrary::reload() {
    reloadInternal(true);
}

void GameLibrary::reloadWithoutTombstoneReconcile() {
    reloadInternal(false);
}

void GameLibrary::reloadInternal(bool reconcileTombstones) {
    games_.clear();
    QDir root(libraryDir_);
    if (!root.exists()) {
        pendingDeletes_.clear();
        pendingDeletesStatus_ = {};
        tombstones_.clear();
        tombstonesStatus_ = {};
        seenCodes_.clear();
        seenCodesStatus_ = {};
        emit libraryChanged();
        return;
    }

    // Recover any interrupted atomic import swap journals before scanning games or pruning pending deletes
    if (role_ == LibraryRole::PcLibrary) {
        recoverInterruptedImports(libraryDir_);
    }

    const QStringList subdirs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& code : subdirs) {
        QString dirPath = root.filePath(code);
        QString desktopPath = QDir(dirPath).filePath(code + QStringLiteral(".desktop"));
        if (!QFile::exists(desktopPath)) {
            continue;
        }
        try {
            GameEntry entry;
            entry.code = code;
            entry.directory = dirPath;
            entry.desktopPath = desktopPath;
            entry.desktop = DesktopFile::loadFromFile(desktopPath);
            if (entry.desktop.code.isEmpty()) {
                entry.desktop.code = code;
            }
            QString cover = QDir(dirPath).filePath(code + QStringLiteral(".png"));
            if (QFile::exists(cover)) {
                entry.coverPath = cover;
            }
            entry.totalSize = directorySize(dirPath);
            games_.push_back(std::move(entry));
        } catch (...) {
            // Skip malformed entries
        }
    }

    // Load built-in original games from desktop_entries/<systemCode>/ when enabled
    if (includeOriginalGames_) {
        loadOriginalGames();
    }

    std::sort(games_.begin(), games_.end(), [](const GameEntry& a, const GameEntry& b) {
        if (a.isOriginal != b.isOriginal) {
            return a.isOriginal; // Original games grouped at the top (matching Hakchi2-CE default)
        }
        return a.desktop.name.compare(b.desktop.name, Qt::CaseInsensitive) < 0;
    });

    if (role_ == LibraryRole::PcLibrary) {
        loadSelectionState();
        loadPendingDeletes();
        pruneOrphanedPendingDeletes();
        loadTombstones();
        loadSeenCodes();
        if (reconcileTombstones) {
            reconcileTombstoneInvariant();
        }
    } else {
        pendingDeletes_.clear();
        pendingDeletesStatus_ = {};
        tombstones_.clear();
        tombstonesStatus_ = {};
        seenCodes_.clear();
        seenCodesStatus_ = {};
    }
    emit libraryChanged();
}

GameEntry* GameLibrary::findByCode(const QString& code) {
    for (auto& g : games_) {
        if (g.code == code) return &g;
    }
    return nullptr;
}

const GameEntry* GameLibrary::findByCode(const QString& code) const {
    for (const auto& g : games_) {
        if (g.code == code) return &g;
    }
    return nullptr;
}

QByteArray GameLibrary::convertSnesRomToSfrom(const QByteArray& rawRomNoHeader, uint8_t* outSaveCount) {
    const QByteArray lo32 = (rawRomNoHeader.size() >= 0x7FC0 + 32) ? rawRomNoHeader.mid(0x7FC0, 32) : QByteArray();
    const QByteArray hi32 = (rawRomNoHeader.size() >= 0xFFC0 + 32) ? rawRomNoHeader.mid(0xFFC0, 32) : QByteArray();
    const QByteArray exHi32 = (rawRomNoHeader.size() >= 0x40FFC0 + 32) ? rawRomNoHeader.mid(0x40FFC0, 32) : QByteArray();
    const ParsedSnesHeader hdr = detectSnesHeaderFromSlices(lo32, hi32, exHi32);
    const bool isHiRom = hdr.isHiRom;
    const uint8_t romChipType = hdr.romChipType;
    const uint8_t sramSize = hdr.sramSize;

    if (outSaveCount) {
        *outSaveCount = (sramSize > 0) ? 3 : 0;
    }

    uint16_t presetId = 0;
    uint8_t chip = 0;
    if (romChipType == 0x13 || romChipType == 0x14 || romChipType == 0x15 || romChipType == 0x1A) {
        chip = 0x0C; // Super FX
    }
    const auto& presets = snesKnownPresets();
    if (auto it = presets.constFind(hdr.gameTitle); it != presets.constEnd()) {
        presetId = it.value();
    } else if (romChipType == 0x03 || romChipType == 0x05) {
        presetId = 0x10BD; // DSP-1 (Mario Kart)
    } else if (romChipType == 0x34 || romChipType == 0x35) {
        presetId = 0x109C; // SA-1 (Super Mario RPG)
    }

    const uint32_t romSize = static_cast<uint32_t>(rawRomNoHeader.size());
    constexpr uint32_t kHeader1Size = 48;
    constexpr uint32_t kHeader2Size = 48;
    const uint32_t fileSize = romSize + kHeader1Size + kHeader2Size;
    const uint32_t romEnd = kHeader1Size + romSize;

    // SfromHeader1 (48 bytes, exact match to SnesGame.cs)
    uint8_t h1[kHeader1Size] = {};
    writeLe32(h1 + 0x00, 0x00000100u);
    writeLe32(h1 + 0x04, fileSize);
    writeLe32(h1 + 0x08, 0x00000030u);
    writeLe32(h1 + 0x0C, romEnd);
    writeLe32(h1 + 0x10, fileSize);
    writeLe32(h1 + 0x14, romEnd);
    writeLe32(h1 + 0x18, fileSize);
    writeLe32(h1 + 0x1C, 0u);
    writeLe32(h1 + 0x20, romEnd + 27u);
    std::memcpy(h1 + 0x24, "WUP-XXXX", 8);
    writeLe32(h1 + 0x2C, 0u);

    // SfromHeader2 (48 bytes, exact match to SnesGame.cs)
    uint8_t h2[kHeader2Size] = {};
    h2[0x00] = 60; // FPS
    writeLe32(h2 + 0x01, romSize);
    writeLe32(h2 + 0x05, 0u); // PcmSize
    writeLe32(h2 + 0x09, 0u); // FooterSize
    writeLe16(h2 + 0x0D, presetId);
    h2[0x0F] = 2;    // MaxControllers
    h2[0x10] = 0x5A; // Volume
    h2[0x11] = isHiRom ? 0x15 : 0x14;
    writeLe32(h2 + 0x12, chip);
    writeLe32(h2 + 0x1B, 1u);
    writeLe32(h2 + 0x1F, 1u);

    QByteArray out;
    out.reserve(static_cast<qsizetype>(fileSize));
    out.append(reinterpret_cast<const char*>(h1), kHeader1Size);
    out.append(rawRomNoHeader);
    out.append(reinterpret_cast<const char*>(h2), kHeader2Size);
    return out;
}

QString GameLibrary::compatibilityWarning(const GameEntry& entry, const QString& execOverride) {
    if (entry.isOriginal || entry.directory.isEmpty()) return {};

    const QString exec = execOverride.isEmpty() ? entry.desktop.exec : execOverride;
    const bool isKachikachi = exec.contains(QStringLiteral("clover-kachikachi-wr"));
    const bool isCanoe = exec.contains(QStringLiteral("clover-canoe-shvc-wr"));
    if (!isKachikachi && !isCanoe) return {};

    const QDir dir(entry.directory);
    const QStringList wantedExts = isKachikachi
        ? QStringList{QStringLiteral("nes")}
        : QStringList{QStringLiteral("sfrom"), QStringLiteral("sfc"), QStringLiteral("smc")};
    QString romPath;
    QString romExt;
    QString compressedRomPath;
    QString compressedRomExt;
    for (const QFileInfo& fi : dir.entryInfoList(QDir::Files)) {
        const QString ext = fi.suffix().toLower();
        if (wantedExts.contains(ext)) {
            romPath = fi.absoluteFilePath();
            romExt = ext;
            break;
        }
        if (ext == QStringLiteral("7z") && compressedRomPath.isEmpty()) {
            const QString innerExt = QFileInfo(fi.completeBaseName()).suffix().toLower();
            if (wantedExts.contains(innerExt)) {
                compressedRomPath = fi.absoluteFilePath();
                compressedRomExt = innerExt;
            }
        }
    }
    if (romPath.isEmpty() && !compressedRomPath.isEmpty()) {
        romPath = compressedRomPath;
        romExt = compressedRomExt;
    }
    if (romPath.isEmpty()) return {};

    const QFileInfo romInfo(romPath);
    const qint64 mtimeMs = romInfo.lastModified().toMSecsSinceEpoch();
    const qint64 fileSize = romInfo.size();
    const bool isPatched = QFile::exists(dir.filePath(QStringLiteral(".patched")));
    const QString cacheKey = (isKachikachi ? QStringLiteral("K:") : QStringLiteral("C:"))
                             + (isPatched ? QStringLiteral("P:") : QStringLiteral("U:"))
                             + romPath;

    {
        QMutexLocker lock(&gCompatCacheMutex);
        if (auto it = gCompatCache.constFind(cacheKey);
            it != gCompatCache.constEnd() && it->mtimeMs == mtimeMs && it->size == fileSize) {
            return it->warning;
        }
    }

    QByteArray romData;
    bool extractedOk = false;
    if (romInfo.suffix().compare(QStringLiteral("7z"), Qt::CaseInsensitive) == 0) {
        const QString sevenZip = find7zBinary();
        if (!sevenZip.isEmpty()) {
            QString targetEntry;
            const QString innerName = romInfo.completeBaseName();
            const int innerDot = innerName.lastIndexOf(QLatin1Char('.'));
            if (innerDot > 0 && innerDot + 1 < innerName.size()
                && wantedExts.contains(innerName.mid(innerDot + 1).toLower())) {
                targetEntry = innerName;
            } else {
                QProcess listProc;
                listProc.start(sevenZip, {QStringLiteral("l"), QStringLiteral("-slt"), romPath});
                if (listProc.waitForFinished(5000) && listProc.exitCode() == 0) {
                    const QString listOut = QString::fromUtf8(listProc.readAllStandardOutput());
                    for (const QString& line : listOut.split(QLatin1Char('\n'))) {
                        if (!line.startsWith(QStringLiteral("Path = "))) continue;
                        const QString candidate = line.mid(7).trimmed();
                        if (candidate == romPath) continue;
                        const QString ext = QFileInfo(candidate).suffix().toLower();
                        if (wantedExts.contains(ext)) {
                            targetEntry = candidate;
                            romExt = ext;
                            break;
                        }
                    }
                }
            }

            if (!targetEntry.isEmpty()) {
                constexpr qsizetype kMaxExtractBytes = 32 * 1024 * 1024;
                constexpr qint64 kExtractTimeoutMs = 10000;
                QProcess proc;
                proc.start(sevenZip, {QStringLiteral("x"), QStringLiteral("-so"),
                                      QStringLiteral("-y"), romPath, targetEntry});
                if (proc.waitForStarted(2000)) {
                    QElapsedTimer timer;
                    timer.start();
                    bool exceeded = false;
                    while (proc.state() == QProcess::Running) {
                        const qint64 remaining = kExtractTimeoutMs - timer.elapsed();
                        if (remaining <= 0) {
                            exceeded = true;
                            proc.kill();
                            proc.waitForFinished(1000);
                            break;
                        }
                        proc.waitForReadyRead(static_cast<int>(std::min<qint64>(remaining, 200)));
                        romData.append(proc.readAllStandardOutput());
                        if (romData.size() > kMaxExtractBytes) {
                            exceeded = true;
                            proc.kill();
                            proc.waitForFinished(1000);
                            break;
                        }
                    }
                    if (!exceeded) {
                        romData.append(proc.readAllStandardOutput());
                        if (romData.size() <= kMaxExtractBytes && proc.exitCode() == 0 && !romData.isEmpty()) {
                            extractedOk = true;
                        } else {
                            romData.clear();
                        }
                    } else {
                        romData.clear();
                    }
                }
            }
        }
    } else {
        QFile f(romPath);
        if (f.open(QIODevice::ReadOnly)) {
            romData = f.readAll();
            extractedOk = !romData.isEmpty();
        }
    }

    if (!extractedOk) {
        return {};
    }

    QString warning;
    if (!romData.isEmpty()) {
        if (isKachikachi) {
            if (romData.size() >= 16) {
                const auto* hdr = reinterpret_cast<const uint8_t*>(romData.constData());
                if (hdr[0] == 'N' && hdr[1] == 'E' && hdr[2] == 'S' && hdr[3] == 0x1A) {
                    const uint8_t flags6 = hdr[6];
                    const uint8_t flags7 = hdr[7];
                    const bool nes2 = ((flags7 & 0x0Cu) == 0x08u);
                    const bool cleanTail = (hdr[12] == 0 && hdr[13] == 0 && hdr[14] == 0 && hdr[15] == 0);
                    const uint8_t mapper = (nes2 || cleanTail)
                        ? static_cast<uint8_t>((flags6 >> 4) | (flags7 & 0xF0u))
                        : static_cast<uint8_t>(flags6 >> 4);
                    const bool fourScreen = (flags6 & 0x08u) != 0;
                    if (!isKachikachiSupportedMapper(mapper) || fourScreen) {
                        warning = QStringLiteral(
                            "Kachikachi does not emulate one or more mappers used by this file and it will probably not work without a patch or a RetroArch core.");
                    }
                }
            }
        } else if (isCanoe) {
            const qint64 uncompressedSize = romData.size();
            qint64 romBase = 0;
            qint64 romEnd = uncompressedSize;
            bool hasSdd1Payload = false;
            if (romExt == QStringLiteral("sfrom")) {
                const QByteArray h1 = romData.left(48);
                if (h1.size() == 48) {
                    const auto* p = reinterpret_cast<const uint8_t*>(h1.constData());
                    const bool validH1 = (readLe32(p + 0x00) == 0x00000100u);
                    const uint32_t off = readLe32(p + 0x08);
                    const uint32_t pcmStart = readLe32(p + 0x0C);
                    const uint32_t footerOff = readLe32(p + 0x14);
                    const uint32_t sdd1Off = readLe32(p + 0x18);
                    romBase = (validH1 && off > 0 && static_cast<qint64>(off) < uncompressedSize)
                        ? static_cast<qint64>(off)
                        : 48;
                    if (validH1 && static_cast<qint64>(pcmStart) > romBase && static_cast<qint64>(pcmStart) <= uncompressedSize) {
                        romEnd = static_cast<qint64>(pcmStart);
                    }
                    hasSdd1Payload = validH1
                        && ((sdd1Off > 0 && static_cast<qint64>(sdd1Off) < uncompressedSize)
                            || (footerOff > 0 && static_cast<qint64>(footerOff) + 48 < uncompressedSize));
                } else {
                    romBase = 48;
                }
            } else if ((uncompressedSize % 1024) != 0 && uncompressedSize > 512) {
                romBase = 512;
            }

            QByteArray lo32;
            if (romBase + 0x7FC0 + 32 <= romEnd) {
                lo32 = romData.mid(static_cast<qsizetype>(romBase + 0x7FC0), 32);
            }
            QByteArray hi32;
            if (romBase + 0xFFC0 + 32 <= romEnd) {
                hi32 = romData.mid(static_cast<qsizetype>(romBase + 0xFFC0), 32);
            }
            QByteArray exHi32;
            if (romBase + 0x40FFC0 + 32 <= romEnd) {
                exHi32 = romData.mid(static_cast<qsizetype>(romBase + 0x40FFC0), 32);
            }

            const ParsedSnesHeader hdr = detectSnesHeaderFromSlices(lo32, hi32, exHi32);
            if (hdr.valid) {
                const bool isSdd1Chip = (hdr.romChipType == 0x43 || hdr.romChipType == 0x44 || hdr.romChipType == 0x45);
                const bool sdd1Ready = isSdd1Chip && hasSdd1Payload;
                if (!isCanoeSupportedChip(hdr.romChipType) && !sdd1Ready) {
                    warning = QStringLiteral(
                        "Canoe does not emulate one or more chips used by this file and it will probably not work without a patch or a RetroArch core.");
                } else if (!isPatched && !sdd1Ready && snesProblemGames().contains(hdr.gameTitle)) {
                    warning = QStringLiteral(
                        "Canoe has known emulation issues with this file and it will probably not work without a patch or a RetroArch core.");
                } else if (!isPatched && isSnesPalRegion(hdr.country)) {
                    warning = QStringLiteral(
                        "Canoe only runs at 60 Hz and this 50 Hz PAL file will probably fail region checks or run too fast without a patch or a RetroArch core.");
                }
            }
        }
    }

    {
        QMutexLocker lock(&gCompatCacheMutex);
        gCompatCache.insert(cacheKey, CachedCompatEntry{mtimeMs, fileSize, warning});
    }
    return warning;
}

QStringList GameLibrary::findPatchesForCrc32(uint32_t crc32, const QStringList& extraDirs) {
    if (crc32 == 0) return {};
    const QString prefix = QStringLiteral("%1").arg(crc32, 8, 16, QLatin1Char('0')).toLower();

    QStringList searchDirs = extraDirs;
    searchDirs << (QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/patches"));
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        searchDirs << QDir::cleanPath(appDir + QStringLiteral("/../data/patches"))
                   << QDir::cleanPath(appDir + QStringLiteral("/data/patches"));
    }
    for (const QString& gen : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        searchDirs << QDir(gen).filePath(QStringLiteral("cloverkit/data/patches"))
                   << QDir(gen).filePath(QStringLiteral("cloverkit/patches"));
    }
    searchDirs << QStringLiteral("/usr/share/cloverkit/data/patches")
               << QStringLiteral("/usr/share/cloverkit/patches");

    for (const QString& root : searchDirs) {
        if (root.isEmpty() || !QDir(root).exists()) continue;
        QStringList matches;
        QSet<QString> seenNames;
        QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const QString name = QFileInfo(path).fileName();
            const QString lower = name.toLower();
            if (!lower.startsWith(prefix)) continue;
            if (!lower.endsWith(QStringLiteral(".ips")) && !lower.endsWith(QStringLiteral(".bps"))) continue;
            if (seenNames.contains(lower)) continue;
            seenNames.insert(lower);
            matches.append(path);
        }
        if (!matches.isEmpty()) {
            std::sort(matches.begin(), matches.end(), [](const QString& a, const QString& b) {
                return a.compare(b, Qt::CaseInsensitive) < 0;
            });
            return matches;
        }
    }
    return {};
}

QVector<GameEntry> GameLibrary::importRomOrArchive(const QString& filePath,
                                                   bool convertSnesToSfrom,
                                                   bool autoCompress) {
    const QString ext = QFileInfo(filePath).suffix().toLower();
    if (ext != QStringLiteral("zip") && ext != QStringLiteral("7z")) {
        return {importRom(filePath, convertSnesToSfrom, autoCompress)};
    }

    QTemporaryDir tmpDir;
    if (!tmpDir.isValid()) {
        throw std::runtime_error("Failed to create temporary extraction directory");
    }

    // Use 7z (handles both .zip and .7z) with unzip fallback for .zip
    QProcess proc;
    bool ok = false;
    const QString sevenZip = find7zBinary();
    if (!sevenZip.isEmpty()) {
        proc.start(sevenZip,
                   {QStringLiteral("x"), QStringLiteral("-y"),
                    QStringLiteral("-o") + tmpDir.path(), filePath});
        ok = proc.waitForFinished(30000) && proc.exitCode() == 0;
    }
    if (!ok && ext == QStringLiteral("zip")) {
        proc.start(QStringLiteral("unzip"), {QStringLiteral("-o"), QStringLiteral("-q"),
                                             filePath, QStringLiteral("-d"), tmpDir.path()});
        ok = proc.waitForFinished(30000) && proc.exitCode() == 0;
    }
    if (!ok) {
        throw std::runtime_error("Failed to extract archive: " + filePath.toStdString());
    }

    QVector<GameEntry> imported;
    QDirIterator it(tmpDir.path(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QString candidate = it.next();
        if (CoreRegistry::isSupportedExtension(QFileInfo(candidate).suffix().toLower())) {
            imported.push_back(importRom(candidate, convertSnesToSfrom, autoCompress));
        }
    }
    if (imported.isEmpty()) {
        throw std::runtime_error("No supported ROM found inside archive");
    }
    return imported;
}

GameEntry GameLibrary::importRom(const QString& romFilePath,
                                 bool convertSnesToSfrom,
                                 bool autoCompress) {
    QFile inFile(romFilePath);
    if (!inFile.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Cannot open ROM file: " + romFilePath.toStdString());
    }

    QByteArray romData = inFile.readAll();
    inFile.close();
    if (romData.isEmpty()) {
        throw std::runtime_error("ROM file is empty");
    }

    const QFileInfo fi(romFilePath);
    const QString ext = fi.suffix().toLower();
    auto coreOpt = CoreRegistry::defaultCoreForExtension(ext, consoleType_, remoteBinaries_);
    if (!coreOpt.has_value()) {
        throw std::runtime_error("Unsupported ROM extension: ." + ext.toStdString());
    }

    const bool isSnesRom = (ext == QStringLiteral("sfc") || ext == QStringLiteral("smc") || ext == QStringLiteral("sfrom"));
    const bool isNesRom = (ext == QStringLiteral("nes") || ext == QStringLiteral("fds"));

    // Strip 512-byte copier header on SNES ROMs if present (matching SnesGame.cs)
    if ((ext == QStringLiteral("sfc") || ext == QStringLiteral("smc")) && (romData.size() % 1024) != 0 && romData.size() > 512) {
        romData = romData.mid(512);
    }

    const uint32_t crc32 = DesktopFile::computeCrc32(romData);
    const uint32_t nesInnerCrc32 = (ext == QStringLiteral("nes") && romData.size() > 16
                                    && romData[0] == 'N' && romData[1] == 'E'
                                    && romData[2] == 'S' && romData[3] == 0x1A)
        ? DesktopFile::computeCrc32(romData.mid(16))
        : 0u;
    const QString code = DesktopFile::generateClvCode(crc32, coreOpt->clvPrefix);

    QStringList appliedPatches;
    if (autoPatchOnImport_ && ext != QStringLiteral("sfrom")) {
        const QStringList extraDirs = customPatchesDir_.isEmpty() ? QStringList() : QStringList{customPatchesDir_};
        bool matchedViaInnerNes = false;
        QStringList patchPaths = findPatchesForCrc32(crc32, extraDirs);
        if (patchPaths.isEmpty() && nesInnerCrc32 != 0 && nesInnerCrc32 != crc32) {
            patchPaths = findPatchesForCrc32(nesInnerCrc32, extraDirs);
            matchedViaInnerNes = !patchPaths.isEmpty();
        }
        for (const QString& patchPath : patchPaths) {
            QFile pf(patchPath);
            if (!pf.open(QIODevice::ReadOnly)) continue;
            const QByteArray patchBytes = pf.readAll();
            QByteArray patched;
            bool ok = false;
            if (matchedViaInnerNes && patchBytes.startsWith("BPS1") && romData.size() > 16) {
                QByteArray patchedInner;
                if (RomPatcher::applyPatchBytes(romData.mid(16), patchBytes, patchedInner)) {
                    patched = romData.left(16) + patchedInner;
                    ok = true;
                }
            }
            if (!ok) {
                ok = RomPatcher::applyPatchBytes(romData, patchBytes, patched);
            }
            if (ok) {
                romData = std::move(patched);
                appliedPatches.append(QFileInfo(patchPath).fileName());
            }
        }
    }

    QString outFileName = code + QLatin1Char('.') + ext;
    QByteArray outBytes = romData;
    uint8_t saveCount = 0;
    QString execLine;

    if (isSnesRom) {
        if (ext == QStringLiteral("sfrom")) {
            outFileName = code + QStringLiteral(".sfrom");
            execLine = CoreRegistry::buildExec(*coreOpt, code, outFileName);
        } else if (convertSnesToSfrom && coreOpt->id == QStringLiteral("canoe")) {
            outBytes = convertSnesRomToSfrom(romData, &saveCount);
            outFileName = code + QStringLiteral(".sfrom");
            execLine = CoreRegistry::buildExec(*coreOpt, code, outFileName);
        } else if (coreOpt->id == QStringLiteral("canoe")) {
            // Use Snes9x 2010 RetroArch core when not converting to SFROM
            auto snes9x = CoreRegistry::coresForExtension(ext);
            const auto& chosen = (snes9x.size() > 1) ? snes9x[1] : *coreOpt;
            execLine = CoreRegistry::buildExec(chosen, code, outFileName);
        } else {
            // Non-SNES console (e.g. NES Classic): coreOpt is already a RetroArch SNES core
            execLine = CoreRegistry::buildExec(*coreOpt, code, outFileName);
        }
    } else {
        execLine = CoreRegistry::buildExec(*coreOpt, code, outFileName);
    }

    if (role_ == LibraryRole::PcLibrary) {
        loadPendingDeletes();
        loadTombstones();
        if (pendingDeletesStatus_.busy || tombstonesStatus_.busy) {
            throw std::runtime_error("Library state is busy (locked by another process)");
        }
        if (tombstonesStatus_.damaged) {
            throw std::runtime_error(
                "Deletion history (.deleted.json) is unreadable. Restore its backup or reset it before importing games.");
        }
        if (pendingDeletesStatus_.damaged) {
            throw std::runtime_error(
                "Pending deletions (.pending_delete.json) is unreadable. Restore its backup or reset it before importing games.");
        }
    }

    QDir root(libraryDir_);
    QString gameDir = root.filePath(code);
    const bool existedBefore = QDir(gameDir).exists();
    const QString desktopPath = QDir(gameDir).filePath(code + QStringLiteral(".desktop"));
    const QString outFilePath = QDir(gameDir).filePath(outFileName);

    bool hasExistingDesktop = false;
    DesktopFile existingDf;
    QStringList oldRomFiles;
    if (existedBefore) {
        if (QFile::exists(desktopPath)) {
            try {
                existingDf = DesktopFile::loadFromFile(desktopPath);
                hasExistingDesktop = true;
            } catch (...) {
            }
        }
        // Collect previous ROM files to remove only after the new ROM is written safely
        QDir existingDir(gameDir);
        for (const QFileInfo& oldFi : existingDir.entryInfoList(QDir::Files)) {
            const QString oldExt = oldFi.suffix().toLower();
            if (oldExt != QStringLiteral("desktop") && oldExt != QStringLiteral("png")
                && oldExt != QStringLiteral("jpg") && oldExt != QStringLiteral("jpeg")
                && oldExt != QStringLiteral("txt")
                && oldFi.absoluteFilePath() != outFilePath) {
                oldRomFiles.append(oldFi.absoluteFilePath());
            }
        }
    } else {
        QDir().mkpath(gameDir);
    }

    QSaveFile outRom(outFilePath);
    if (!outRom.open(QIODevice::WriteOnly)
        || outRom.write(outBytes) != outBytes.size()
        || !outRom.commit()) {
        throw std::runtime_error("Cannot write ROM to library directory");
    }

    for (const QString& oldPath : oldRomFiles) {
        QFile::remove(oldPath);
    }

    const QString patchedMarkerPath = QDir(gameDir).filePath(QStringLiteral(".patched"));
    if (!appliedPatches.isEmpty()) {
        QSaveFile mf(patchedMarkerPath);
        if (mf.open(QIODevice::WriteOnly)) {
            mf.write((appliedPatches.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
            mf.commit();
        }
    } else if (QFile::exists(patchedMarkerPath)) {
        QFile::remove(patchedMarkerPath);
    }

    DesktopFile df;
    if (hasExistingDesktop) {
        df = existingDf;
        df.code = code;
        df.exec = execLine;
        if (df.profilePath.isEmpty()) df.profilePath = QStringLiteral("/var/saves");
        if (df.iconPath.isEmpty()) df.iconPath = QStringLiteral("/var/games");
        if (df.iconFilename.isEmpty()) df.iconFilename = code + QStringLiteral(".png");
        if (df.saveCount == 0 && saveCount > 0) {
            df.saveCount = saveCount;
        }
    } else {
        df.code = code;
        df.name = cleanGameTitleFromFilename(romFilePath);
        df.sortName = df.name.toLower();
        df.exec = execLine;
        df.profilePath = QStringLiteral("/var/saves");
        df.iconPath = QStringLiteral("/var/games");
        df.iconFilename = code + QStringLiteral(".png");
        df.players = 1;
        df.simultaneous = false;
        df.saveCount = saveCount;

        // Auto-fill official metadata from offline snescarts.xml / nescarts.xml (1:1 with Hakchi2-CE)
        auto& db = CartDatabase::instance();
        db.ensureLoaded();
        auto match = isSnesRom
            ? db.lookupSnes(crc32)
            : (isNesRom ? (nesInnerCrc32 ? db.lookupNes(nesInnerCrc32) : db.lookupNes(crc32)) : std::nullopt);
        if (!match.has_value() && isNesRom && nesInnerCrc32 && nesInnerCrc32 != crc32) {
            match = db.lookupNes(crc32);
        }
        if (match.has_value()) {
            if (!match->name.isEmpty()) {
                df.name = match->name;
                df.sortName = df.name.toLower();
            }
            if (!match->publisher.isEmpty()) df.publisher = match->publisher;
            if (!match->releaseDate.isEmpty()) df.releaseDate = match->releaseDate;
            df.players = match->players;
            df.simultaneous = match->simultaneous;
        }
    }

    if (!df.saveToFile(desktopPath, isSnesRom, false)) {
        throw std::runtime_error("Failed to save .desktop file");
    }

    // Reload WITHOUT clearing tombstones first so a selection write failure cannot lose tombstones.
    reloadWithoutTombstoneReconcile();
    if (findByCode(code)) {
        if (role_ == LibraryRole::PcLibrary) {
            if (pendingDeletesStatus_.isUnavailable()) {
                throw std::runtime_error(
                    "Imported ROM files, but pending deletion state (.pending_delete.json) became unavailable. Retry import to finalize restoration.");
            }
            if (tombstonesStatus_.isUnavailable()) {
                throw std::runtime_error(
                    "Imported ROM files, but deletion history (.deleted.json) became unavailable. Retry import to finalize restoration.");
            }
            // Persist selection BEFORE clearing pending/tombstone so a selection write failure
            // keeps deletion state intact (and rolls back a brand-new tombstone-only dir) for clean retry.
            if (!setSelected(code, true, true)) {
                if (!existedBefore) {
                    QDir(gameDir).removeRecursively();
                    reloadWithoutTombstoneReconcile();
                }
                throw std::runtime_error(
                    "Imported ROM files, but failed to save selection state (.selection.json). Retry import after resolving the write error.");
            }
            bool stateCleared = false;
            if (isPendingDelete(code)) {
                if (!clearPendingDeletes({code})) {
                    throw std::runtime_error(
                        "Imported ROM files, but failed to update pending deletions (.pending_delete.json). Retry import after resolving the write error.");
                }
                stateCleared = true;
            }
            if (isTombstoned(code)) {
                if (!clearTombstones({code})) {
                    throw std::runtime_error(
                        "Imported ROM files, but failed to update deletion history (.deleted.json). Retry import after resolving the write error.");
                }
                stateCleared = true;
            }
            if (stateCleared) {
                emit libraryChanged();
            }
        } else {
            setSelected(code, true, false);
        }
    }
    if (autoCompress) {
        compressGame(code);
    }
    if (const auto* added = findByCode(code)) {
        compatibilityWarning(*added);
        return *added;
    }
    GameEntry fallback;
    fallback.code = code;
    fallback.directory = gameDir;
    fallback.desktopPath = desktopPath;
    fallback.desktop = df;
    return fallback;
}

bool GameLibrary::saveGame(const QString& code, const DesktopFile& updated, bool snesExtraFields) {
    auto* entry = findByCode(code);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return false;
    if (!updated.saveToFile(entry->desktopPath, snesExtraFields, false)) {
        return false;
    }
    entry->desktop = updated;
    entry->totalSize = directorySize(entry->directory);
    emit libraryChanged();
    return true;
}

bool GameLibrary::setCoverImage(const QString& code, const QString& imagePath) {
    QImage img(imagePath);
    if (img.isNull()) return false;
    return setCoverImage(code, img);
}

QImage GameLibrary::prepareCoverImage(const QImage& source,
                                      int targetW,
                                      int targetH,
                                      bool centerThumbnail,
                                      bool compressPng) {
    if (source.isNull() || targetW <= 0 || targetH <= 0) return {};

    QImage scaled = source.scaled(targetW, targetH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage out;
    if (centerThumbnail) {
        out = QImage(targetW, targetH, QImage::Format_ARGB32);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.drawImage((targetW - scaled.width()) / 2, (targetH - scaled.height()) / 2, scaled);
        p.end();
    } else {
        out = scaled;
    }

    if (compressPng && !out.hasAlphaChannel()) {
        out = out.convertToFormat(QImage::Format_Indexed8, Qt::DiffuseDither | Qt::PreferDither);
    }
    return out;
}

bool GameLibrary::setCoverImage(const QString& code, const QImage& img) {
    auto* entry = findByCode(code);
    if (!entry || entry->isOriginal || entry->directory.isEmpty() || img.isNull()) return false;

    // Exact Hakchi2-CE boxart dimensions: 228x204 main cover, 40x40 small thumbnail
    QImage mainCover = prepareCoverImage(img, 228, 204, coverOptions_.centerThumbnail, coverOptions_.compressPng);
    QImage smallCover = prepareCoverImage(img, 40, 40, coverOptions_.centerThumbnail, coverOptions_.compressPng);

    QString mainPath = QDir(entry->directory).filePath(code + QStringLiteral(".png"));
    QString smallPath = QDir(entry->directory).filePath(code + QStringLiteral("_small.png"));
    const int pngQuality = coverOptions_.compressPng ? 0 : -1;
    if (!mainCover.save(mainPath, "PNG", pngQuality) || !smallCover.save(smallPath, "PNG", pngQuality)) {
        return false;
    }

    entry->coverPath = mainPath;
    entry->desktop.iconFilename = code + QStringLiteral(".png");
    entry->desktop.saveToFile(entry->desktopPath, code.startsWith(QStringLiteral("CLV-U-")), false);
    entry->totalSize = directorySize(entry->directory);
    emit libraryChanged();
    return true;
}

bool GameLibrary::clearCoverImage(const QString& code) {
    auto* entry = findByCode(code);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return false;

    QFile::remove(QDir(entry->directory).filePath(code + QStringLiteral(".png")));
    QFile::remove(QDir(entry->directory).filePath(code + QStringLiteral("_small.png")));
    entry->coverPath.clear();
    entry->totalSize = directorySize(entry->directory);
    emit libraryChanged();
    return true;
}

DeleteGamesResult GameLibrary::deleteGames(const QStringList& codes,
                                           const QSet<QString>& currentlyOnConsole) {
    DeleteGamesResult result;
    if (role_ != LibraryRole::PcLibrary || codes.isEmpty()) {
        return result;
    }

    // Refresh deletion state from disk so decisions see the latest updates from any instance
    loadSeenCodes();
    loadTombstones();
    loadPendingDeletes();

    // Fail closed when any deletion state file is locked/busy: no deletion, no file modification
    if (isDeletionStateBusy()) {
        result.stateBusy = true;
        result.failed = codes;
        return result;
    }

    const DeletePlan plan = planDeletions(
        games_, codes, seenCodes_, seenCodesStatus_.damaged, currentlyOnConsole);

    // 1. Never-seen games: write tombstone BEFORE removing files (step 11)
    if (!plan.deleteNowCodes.isEmpty()) {
        if (tombstonesStatus_.damaged) {
            result.tombstoneStateDamaged = true;
            result.failed.append(plan.deleteNowCodes);
        } else {
            const QSet<QString> toTombstone(plan.deleteNowCodes.begin(), plan.deleteNowCodes.end());
            if (!DeletionStateStore::mutateTombstones(
                    libraryDir_, toTombstone, {}, &tombstones_, &tombstonesStatus_)) {
                result.tombstoneStateDamaged = tombstonesStatus_.damaged;
                result.stateBusy = result.stateBusy || tombstonesStatus_.busy;
                result.failed.append(plan.deleteNowCodes);
            } else {
                QSet<QString> removedSet;
                for (const QString& code : plan.deleteNowCodes) {
                    const auto* entry = findByCode(code);
                    if (!entry || entry->isOriginal || entry->directory.isEmpty()) {
                        continue;
                    }
                    if (QDir(entry->directory).removeRecursively()) {
                        result.deletedNow.append(code);
                        removedSet.insert(code);
                    } else {
                        result.failed.append(code);
                    }
                }
                if (!removedSet.isEmpty()) {
                    if (!pendingDeletesStatus_.isUnavailable()) {
                        DeletionStateStore::mutatePendingDeletes(
                            libraryDir_, {}, removedSet, &pendingDeletes_, &pendingDeletesStatus_);
                    }
                    DeletionStateStore::mutateUnselectedCodes(libraryDir_, {}, removedSet);
                }
            }
        }
    }

    // 2. Previously seen (or unknown-history) games: keep files, mark pending deletion, unselect
    if (!plan.markPendingCodes.isEmpty()) {
        if (pendingDeletesStatus_.isUnavailable()) {
            result.stateBusy = result.stateBusy || pendingDeletesStatus_.busy;
            result.failed.append(plan.markPendingCodes);
        } else {
            QMap<QString, bool> toMark;
            QSet<QString> toUnselect;
            for (const QString& code : plan.markPendingCodes) {
                const auto* entry = findByCode(code);
                if (!entry || entry->isOriginal) continue;
                toMark.insert(code, entry->selected);
                toUnselect.insert(code);
            }
            if (!toMark.isEmpty()) {
                if (DeletionStateStore::mutatePendingDeletes(
                        libraryDir_, toMark, {}, &pendingDeletes_, &pendingDeletesStatus_)) {
                    DeletionStateStore::mutateUnselectedCodes(libraryDir_, toUnselect, {});
                    for (const QString& code : plan.markPendingCodes) {
                        if (toMark.contains(code)) {
                            result.markedPending.append(code);
                        }
                    }
                } else {
                    result.stateBusy = result.stateBusy || pendingDeletesStatus_.busy;
                    result.failed.append(plan.markPendingCodes);
                }
            }
        }
    }

    reload();
    return result;
}

int GameLibrary::finalizePendingDeletes(const QStringList& codes) {
    if (role_ != LibraryRole::PcLibrary || codes.isEmpty()) {
        return 0;
    }

    loadTombstones();
    loadPendingDeletes();
    if (tombstonesStatus_.isUnavailable() || pendingDeletesStatus_.isUnavailable()) {
        return 0;
    }

    QStringList toFinalize;
    QSet<QString> toFinalizeSet;
    for (const QString& code : codes) {
        if (!isDeletionTrackableCode(code)) continue;
        if (!pendingDeletes_.contains(code)) continue;
        if (toFinalizeSet.contains(code)) continue;
        toFinalize.append(code);
        toFinalizeSet.insert(code);
    }
    if (toFinalize.isEmpty()) {
        return 0;
    }

    // Step 11: write tombstones BEFORE removing files
    if (!DeletionStateStore::mutateTombstones(
            libraryDir_, toFinalizeSet, {}, &tombstones_, &tombstonesStatus_)) {
        return 0;
    }

    int finalized = 0;
    QSet<QString> removedSet;
    const QDir root(libraryDir_);
    for (const QString& code : toFinalize) {
        QString dirPath;
        if (const auto* entry = findByCode(code); entry && !entry->isOriginal && !entry->directory.isEmpty()) {
            dirPath = entry->directory;
        } else {
            dirPath = root.filePath(code);
        }
        if (!QDir(dirPath).exists() || QDir(dirPath).removeRecursively()) {
            ++finalized;
            removedSet.insert(code);
        }
    }

    if (!removedSet.isEmpty()) {
        DeletionStateStore::mutatePendingDeletes(
            libraryDir_, {}, removedSet, &pendingDeletes_, &pendingDeletesStatus_);
        DeletionStateStore::mutateUnselectedCodes(libraryDir_, {}, removedSet);
    }

    reload();
    return finalized;
}

bool GameLibrary::removeGame(const QString& code) {
    return removeGames({code}) > 0;
}

int GameLibrary::removeGames(const QStringList& codes) {
    int removed = 0;
    QSet<QString> removedSet;
    for (const QString& code : codes) {
        auto* entry = findByCode(code);
        if (!entry || entry->isOriginal || entry->directory.isEmpty()) continue;
        if (QDir(entry->directory).removeRecursively()) {
            ++removed;
            removedSet.insert(code);
        }
    }
    if (removed > 0) {
        if (role_ == LibraryRole::PcLibrary) {
            if (!pendingDeletesStatus_.isUnavailable()) {
                DeletionStateStore::mutatePendingDeletes(
                    libraryDir_, {}, removedSet, &pendingDeletes_, &pendingDeletesStatus_);
            }
            DeletionStateStore::mutateUnselectedCodes(libraryDir_, {}, removedSet);
        }
        reload();
    }
    return removed;
}

GameEntry GameLibrary::createCustomApp(const QString& name, const QString& execCommand) {
    const QString cleanName = name.trimmed().isEmpty() ? QStringLiteral("Custom App") : name.trimmed();

    // Generate unique CLV-Z-XXXXX code (matching Hakchi2-CE NewCustomGameForm.cs)
    QByteArray seed = cleanName.toUtf8() + QByteArray::number(QDateTime::currentMSecsSinceEpoch());
    QString code = DesktopFile::generateClvCode(DesktopFile::computeCrc32(seed), 'Z');
    int suffix = 0;
    while (QDir(libraryDir_).exists(code) && suffix < 100) {
        seed.append('x');
        code = DesktopFile::generateClvCode(DesktopFile::computeCrc32(seed), 'Z');
        ++suffix;
    }

    const QString gameDir = QDir(libraryDir_).filePath(code);
    QDir().mkpath(gameDir);

    DesktopFile df;
    df.code = code;
    df.name = cleanName;
    df.sortName = cleanName.toLower();
    df.exec = execCommand.trimmed().isEmpty() ? QStringLiteral("/bin/sh") : execCommand.trimmed();
    df.profilePath = QStringLiteral("/var/saves");
    df.iconPath = QStringLiteral("/var/games");
    df.iconFilename = code + QStringLiteral(".png");
    df.players = 1;
    df.simultaneous = false;
    df.saveCount = 0;

    const QString desktopPath = QDir(gameDir).filePath(code + QStringLiteral(".desktop"));
    if (!df.saveToFile(desktopPath, false, false)) {
        throw std::runtime_error("Failed to create custom app .desktop file");
    }

    reload();
    setSelected(code, true);
    if (const auto* added = findByCode(code)) {
        return *added;
    }
    GameEntry fallback;
    fallback.code = code;
    fallback.directory = gameDir;
    fallback.desktopPath = desktopPath;
    fallback.desktop = df;
    return fallback;
}

namespace {
QString findMainRomFile(const QString& dirPath) {
    QDir dir(dirPath);
    for (const QFileInfo& fi : dir.entryInfoList(QDir::Files)) {
        const QString ext = fi.suffix().toLower();
        if (ext != QStringLiteral("desktop") && ext != QStringLiteral("png")
            && ext != QStringLiteral("jpg") && ext != QStringLiteral("jpeg")
            && ext != QStringLiteral("txt")) {
            return fi.absoluteFilePath();
        }
    }
    return {};
}

QString find7zBinary() {
    for (const QString& cand : {QStringLiteral("7z"), QStringLiteral("7za"), QStringLiteral("7zz")}) {
        if (!QStandardPaths::findExecutable(cand).isEmpty()) {
            return cand;
        }
    }
    return {};
}

QString replaceRomFilenameInExec(const QString& exec, const QString& oldName, const QString& newName) {
    if (oldName.isEmpty() || oldName == newName) return exec;
    auto isEndBoundary = [&](int afterIdx) {
        if (afterIdx >= exec.size()) return true;
        const QChar ch = exec[afterIdx];
        return ch.isSpace() || ch == QLatin1Char('"') || ch == QLatin1Char('\'');
    };

    // Prefer replacing `/<oldName>` at a token boundary from right to left
    const QString slashToken = QLatin1Char('/') + oldName;
    int searchFrom = exec.size();
    while (searchFrom > 0) {
        const int idx = exec.lastIndexOf(slashToken, searchFrom - 1);
        if (idx < 0) break;
        const int after = idx + slashToken.size();
        if (isEndBoundary(after)) {
            QString updated = exec;
            updated.replace(idx + 1, oldName.size(), newName);
            return updated;
        }
        searchFrom = idx;
    }

    // Fallback: standalone token `<oldName>` bounded by start/whitespace/quote and end/whitespace/quote
    searchFrom = exec.size();
    while (searchFrom > 0) {
        const int idx = exec.lastIndexOf(oldName, searchFrom - 1);
        if (idx < 0) break;
        const bool startOk = (idx == 0) || exec[idx - 1].isSpace()
                             || exec[idx - 1] == QLatin1Char('"') || exec[idx - 1] == QLatin1Char('\'');
        if (startOk && isEndBoundary(idx + oldName.size())) {
            QString updated = exec;
            updated.replace(idx, oldName.size(), newName);
            return updated;
        }
        searchFrom = idx;
    }
    return exec;
}
} // namespace

bool GameLibrary::isGameCompressed(const QString& code) const {
    const auto* entry = findByCode(code);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return false;
    const QString romPath = findMainRomFile(entry->directory);
    return romPath.endsWith(QStringLiteral(".7z"), Qt::CaseInsensitive);
}

bool GameLibrary::compressGame(const QString& code, QString* errorOut) {
    auto* entry = findByCode(code);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return false;

    const QString romPath = findMainRomFile(entry->directory);
    if (romPath.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No ROM file found to compress.");
        return false;
    }
    if (romPath.endsWith(QStringLiteral(".7z"), Qt::CaseInsensitive)) {
        return true; // Already compressed
    }

    const QString sevenZip = find7zBinary();
    if (sevenZip.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("7z binary not found on system.");
        return false;
    }

    const QString origName = QFileInfo(romPath).fileName();
    const QString archivePath = romPath + QStringLiteral(".7z");
    QFile::remove(archivePath);

    QProcess proc;
    proc.setWorkingDirectory(entry->directory);
    proc.start(sevenZip, {QStringLiteral("a"), QStringLiteral("-t7z"), QStringLiteral("-mx=9"),
                          archivePath, origName});
    if (!proc.waitForFinished(120000) || proc.exitCode() != 0 || !QFile::exists(archivePath)) {
        QFile::remove(archivePath);
        if (errorOut) *errorOut = QStringLiteral("7z compression failed.");
        return false;
    }

    DesktopFile updated = entry->desktop;
    const QString newName = origName + QStringLiteral(".7z");
    updated.exec = replaceRomFilenameInExec(updated.exec, origName, newName);
    if (!updated.saveToFile(entry->desktopPath, updated.exec.contains(QStringLiteral("canoe")), false)) {
        QFile::remove(archivePath);
        if (errorOut) *errorOut = QStringLiteral("Failed to update .desktop Exec line.");
        return false;
    }
    QFile::remove(romPath);
    entry->desktop = updated;
    entry->totalSize = directorySize(entry->directory);
    emit libraryChanged();
    return true;
}

bool GameLibrary::decompressGame(const QString& code, QString* errorOut) {
    auto* entry = findByCode(code);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return false;

    const QString archivePath = findMainRomFile(entry->directory);
    if (!archivePath.endsWith(QStringLiteral(".7z"), Qt::CaseInsensitive)) {
        return true; // Already uncompressed
    }

    const QString sevenZip = find7zBinary();
    if (sevenZip.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("7z binary not found on system.");
        return false;
    }

    const QString archiveName = QFileInfo(archivePath).fileName();
    const QString uncompressedName = archiveName.left(archiveName.size() - 3);
    const QString uncompressedPath = QDir(entry->directory).filePath(uncompressedName);

    QProcess proc;
    proc.setWorkingDirectory(entry->directory);
    proc.start(sevenZip, {QStringLiteral("e"), QStringLiteral("-y"), archivePath});
    if (!proc.waitForFinished(120000) || proc.exitCode() != 0 || !QFile::exists(uncompressedPath)) {
        if (errorOut) *errorOut = QStringLiteral("7z decompression failed.");
        return false;
    }

    DesktopFile updated = entry->desktop;
    updated.exec = replaceRomFilenameInExec(updated.exec, archiveName, uncompressedName);
    if (!updated.saveToFile(entry->desktopPath, updated.exec.contains(QStringLiteral("canoe")), false)) {
        QFile::remove(uncompressedPath);
        if (errorOut) *errorOut = QStringLiteral("Failed to update .desktop Exec line.");
        return false;
    }
    QFile::remove(archivePath);
    entry->desktop = updated;
    entry->totalSize = directorySize(entry->directory);
    emit libraryChanged();
    return true;
}

bool GameLibrary::setSelected(const QString& code, bool selected, bool persist) {
    auto* entry = findByCode(code);
    if (!entry) return false;
    entry->selected = selected;
    if (persist && role_ == LibraryRole::PcLibrary && !entry->isOriginal) {
        if (selected) {
            return DeletionStateStore::mutateUnselectedCodes(libraryDir_, {}, {code});
        }
        return DeletionStateStore::mutateUnselectedCodes(libraryDir_, {code}, {});
    }
    return true;
}

void GameLibrary::saveSelectionState() const {
    if (role_ != LibraryRole::PcLibrary) return;

    QSet<QString> addUnselected;
    QSet<QString> removeUnselected;
    for (const auto& g : games_) {
        if (g.isOriginal) continue;
        if (g.selected) {
            removeUnselected.insert(g.code);
        } else {
            addUnselected.insert(g.code);
        }
    }
    DeletionStateStore::mutateUnselectedCodes(libraryDir_, addUnselected, removeUnselected);
}

void GameLibrary::loadSelectionState() {
    if (role_ != LibraryRole::PcLibrary) return;

    QSet<QString> unselectedSet;
    if (!DeletionStateStore::readUnselectedCodes(libraryDir_, &unselectedSet)) {
        return;
    }
    for (auto& g : games_) {
        g.selected = g.isOriginal ? true : !unselectedSet.contains(g.code);
    }
}

bool GameLibrary::isPendingDelete(const QString& code) const {
    return pendingDeletes_.contains(code);
}

QStringList GameLibrary::pendingDeleteCodes() const {
    return pendingDeletes_.keys();
}

QSet<QString> GameLibrary::pendingDeleteCodeSet() const {
    QSet<QString> set;
    for (auto it = pendingDeletes_.constBegin(); it != pendingDeletes_.constEnd(); ++it) {
        set.insert(it.key());
    }
    return set;
}

bool GameLibrary::pendingDeletePreviousSelection(const QString& code, bool fallback) const {
    return pendingDeletes_.value(code, fallback);
}

void GameLibrary::setPendingDelete(const QString& code, bool pending, bool prevSelected) {
    if (role_ != LibraryRole::PcLibrary || code.isEmpty()) return;
    if (pending) {
        const auto* entry = findByCode(code);
        if (!entry || entry->isOriginal || !isDeletionTrackableCode(code, entry->isOriginal)) return;
        QMap<QString, bool> toAdd;
        toAdd.insert(code, prevSelected);
        DeletionStateStore::mutatePendingDeletes(
            libraryDir_, toAdd, {}, &pendingDeletes_, &pendingDeletesStatus_);
    } else {
        DeletionStateStore::mutatePendingDeletes(
            libraryDir_, {}, {code}, &pendingDeletes_, &pendingDeletesStatus_);
    }
}

bool GameLibrary::cancelPendingDelete(const QString& code) {
    if (role_ != LibraryRole::PcLibrary) return false;
    auto it = pendingDeletes_.constFind(code);
    if (it == pendingDeletes_.constEnd()) return false;
    const bool prevSelected = it.value();
    if (!DeletionStateStore::mutatePendingDeletes(
            libraryDir_, {}, {code}, &pendingDeletes_, &pendingDeletesStatus_)) {
        return false;
    }
    setSelected(code, prevSelected, true);
    return true;
}

bool GameLibrary::clearPendingDeletes(const QStringList& codes) {
    if (role_ != LibraryRole::PcLibrary) return false;
    if (codes.isEmpty()) return true;
    const QSet<QString> toRemove(codes.begin(), codes.end());
    return DeletionStateStore::mutatePendingDeletes(
        libraryDir_, {}, toRemove, &pendingDeletes_, &pendingDeletesStatus_);
}

bool GameLibrary::hasPendingDeleteBackup() const {
    return role_ == LibraryRole::PcLibrary
           && !pendingDeletesStatus_.busy
           && DeletionStateStore::hasValidPendingDeletesBackup(libraryDir_);
}

bool GameLibrary::restorePendingDeleteBackup() {
    if (role_ != LibraryRole::PcLibrary || (pendingDeletesStatus_.busy && !pendingDeletesStatus_.damaged)) {
        return false;
    }
    const bool ok = DeletionStateStore::restorePendingDeletesBackup(
        libraryDir_, &pendingDeletes_, &pendingDeletesStatus_);
    if (ok) reload();
    return ok;
}

bool GameLibrary::resetPendingDeleteState() {
    if (role_ != LibraryRole::PcLibrary || (pendingDeletesStatus_.busy && !pendingDeletesStatus_.damaged)) {
        return false;
    }
    const bool ok = DeletionStateStore::resetPendingDeletes(
        libraryDir_, &pendingDeletes_, &pendingDeletesStatus_);
    if (ok) reload();
    return ok;
}

bool GameLibrary::isTombstoned(const QString& code) const {
    return tombstones_.contains(code);
}

bool GameLibrary::clearTombstones(const QSet<QString>& codes) {
    if (role_ != LibraryRole::PcLibrary) return false;
    if (codes.isEmpty()) return true;
    return DeletionStateStore::mutateTombstones(
        libraryDir_, {}, codes, &tombstones_, &tombstonesStatus_);
}

bool GameLibrary::hasTombstoneBackup() const {
    return role_ == LibraryRole::PcLibrary
           && !tombstonesStatus_.busy
           && DeletionStateStore::hasValidTombstonesBackup(libraryDir_);
}

bool GameLibrary::restoreTombstoneBackup() {
    if (role_ != LibraryRole::PcLibrary || (tombstonesStatus_.busy && !tombstonesStatus_.damaged)) {
        return false;
    }
    const bool ok = DeletionStateStore::restoreTombstonesBackup(
        libraryDir_, &tombstones_, &tombstonesStatus_);
    if (ok) reload();
    return ok;
}

bool GameLibrary::resetTombstoneState() {
    if (role_ != LibraryRole::PcLibrary || (tombstonesStatus_.busy && !tombstonesStatus_.damaged)) {
        return false;
    }
    const bool ok = DeletionStateStore::resetTombstones(
        libraryDir_, &tombstones_, &tombstonesStatus_);
    if (ok) reload();
    return ok;
}

bool GameLibrary::isSeenCode(const QString& code) const {
    return seenCodes_.contains(code);
}

bool GameLibrary::recordSeenCodes(const QSet<QString>& remoteCodes) {
    if (role_ != LibraryRole::PcLibrary) return false;
    QSet<QString> originalCodes;
    for (const auto& g : games_) {
        if (g.isOriginal) {
            originalCodes.insert(g.code);
        }
    }
    const QSet<QString> filtered = filterSeenCodes(remoteCodes, originalCodes);
    if (filtered.isEmpty()) {
        return !seenCodesStatus_.isUnavailable();
    }
    return DeletionStateStore::mutateSeenCodes(
        libraryDir_, filtered, &seenCodes_, &seenCodesStatus_);
}

bool GameLibrary::hasSeenCodesBackup() const {
    return role_ == LibraryRole::PcLibrary
           && !seenCodesStatus_.busy
           && DeletionStateStore::hasValidSeenCodesBackup(libraryDir_);
}

bool GameLibrary::restoreSeenCodesBackup() {
    if (role_ != LibraryRole::PcLibrary || (seenCodesStatus_.busy && !seenCodesStatus_.damaged)) {
        return false;
    }
    const bool ok = DeletionStateStore::restoreSeenCodesBackup(
        libraryDir_, &seenCodes_, &seenCodesStatus_);
    if (ok) reload();
    return ok;
}

bool GameLibrary::resetSeenCodesState() {
    if (role_ != LibraryRole::PcLibrary || (seenCodesStatus_.busy && !seenCodesStatus_.damaged)) {
        return false;
    }
    const bool ok = DeletionStateStore::resetSeenCodes(
        libraryDir_, &seenCodes_, &seenCodesStatus_);
    if (ok) reload();
    return ok;
}

void GameLibrary::loadPendingDeletes() {
    if (role_ != LibraryRole::PcLibrary) {
        pendingDeletes_.clear();
        pendingDeletesStatus_ = {};
        return;
    }

    QMap<QString, bool> loaded;
    if (!DeletionStateStore::readPendingDeletes(libraryDir_, &loaded, &pendingDeletesStatus_)) {
        pendingDeletes_.clear();
        return;
    }
    pendingDeletes_ = std::move(loaded);
}

bool GameLibrary::finalizeRestoredConsoleGames(const QSet<QString>& approvedRestoreCodes,
                                               const QSet<QString>& publishedCodes,
                                               QString* errorOut) {
    if (errorOut) errorOut->clear();
    if (role_ != LibraryRole::PcLibrary) return false;

    reloadWithoutTombstoneReconcile();
    if (isDeletionStateBusy()) {
        if (errorOut) *errorOut = QStringLiteral("Library state is busy (locked by another process).");
        return false;
    }

    QStringList restoredPending;
    QSet<QString> restoredTombstones;
    bool selectionFailed = false;

    // Restore ONLY codes in (approvedRestoreCodes ∩ publishedCodes); never touch skipped games.
    for (const QString& code : approvedRestoreCodes) {
        if (!publishedCodes.contains(code)) continue;
        const auto* entry = findByCode(code);
        if (!entry) continue;
        if (!setSelected(code, true, true)) {
            selectionFailed = true;
            // Roll back a newly-published tombstone-only directory so a fresh GameLibrary::reload()
            // cannot reconcile away its surviving tombstone before a successful retry.
            if (isTombstoned(code) && !isPendingDelete(code) && !entry->directory.isEmpty()) {
                QDir(entry->directory).removeRecursively();
            }
            continue;
        }
        if (isPendingDelete(code)) {
            restoredPending.append(code);
        }
        if (isTombstoned(code)) {
            restoredTombstones.insert(code);
        }
    }

    QStringList stateErrors;
    if (selectionFailed) {
        stateErrors << QStringLiteral("selection state (.selection.json)");
    }
    if (!restoredPending.isEmpty() && !clearPendingDeletes(restoredPending)) {
        stateErrors << QStringLiteral("pending deletions (.pending_delete.json)");
    }
    if (!restoredTombstones.isEmpty() && !clearTombstones(restoredTombstones)) {
        stateErrors << QStringLiteral("deletion history (.deleted.json)");
    }

    if (stateErrors.isEmpty()) {
        reload();
        return true;
    }

    reloadWithoutTombstoneReconcile();
    if (errorOut) {
        *errorOut = QStringLiteral(
            "Imported game files, but failed to update %1. Retry the import after resolving the state file error.")
                        .arg(stateErrors.join(QStringLiteral(", ")));
    }
    return false;
}

void GameLibrary::pruneOrphanedPendingDeletes() {
    if (role_ != LibraryRole::PcLibrary
        || pendingDeletesStatus_.isUnavailable()
        || pendingDeletes_.isEmpty()) {
        return;
    }

    QSet<QString> orphaned;
    for (auto it = pendingDeletes_.constBegin(); it != pendingDeletes_.constEnd(); ++it) {
        const auto* entry = findByCode(it.key());
        if (!entry || entry->isOriginal) {
            orphaned.insert(it.key());
        }
    }

    if (!orphaned.isEmpty()) {
        DeletionStateStore::prunePendingDeletesIfDesktopMissing(
            libraryDir_, orphaned, &pendingDeletes_, &pendingDeletesStatus_);
    }
}

void GameLibrary::loadTombstones() {
    if (role_ != LibraryRole::PcLibrary) {
        tombstones_.clear();
        tombstonesStatus_ = {};
        return;
    }
    DeletionStateStore::readTombstones(libraryDir_, &tombstones_, &tombstonesStatus_);
}

void GameLibrary::loadSeenCodes() {
    if (role_ != LibraryRole::PcLibrary) {
        seenCodes_.clear();
        seenCodesStatus_ = {};
        return;
    }
    DeletionStateStore::readSeenCodes(libraryDir_, &seenCodes_, &seenCodesStatus_);
}

void GameLibrary::reconcileTombstoneInvariant() {
    if (role_ != LibraryRole::PcLibrary
        || tombstonesStatus_.isUnavailable()
        || pendingDeletesStatus_.isUnavailable()
        || tombstones_.isEmpty()) {
        return;
    }
    const QSet<QString> toClear = computeTombstonesToClearForInvariant(
        games_, pendingDeleteCodeSet(), tombstones_);
    if (!toClear.isEmpty()) {
        DeletionStateStore::mutateTombstones(
            libraryDir_, {}, toClear, &tombstones_, &tombstonesStatus_);
    }
}

} // namespace hakchi::games
