#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace hakchi::games {

struct GameGenieDbEntry {
    QString code;
    QString description;
};

/**
 * 1:1 port of Hakchi2-CE's GameGeniePatcherSnes.cs, GameGeniePatcherNes.cs, and GameGenieDataBase.cs.
 * Also reads/writes per-game `gamegenie.txt` and applies codes directly to .sfrom / .sfc / .nes ROMs.
 */
class GameGenie {
public:
    static bool patchSnes(const QByteArray& romData,
                          const QString& code,
                          QByteArray& outPatched,
                          QString* errorOut = nullptr);

    static bool patchNes(const QByteArray& prgData,
                         const QString& code,
                         QByteArray& outPatched,
                         QString* errorOut = nullptr);

    static QStringList loadCodesFile(const QString& gameDir);
    static bool saveCodesFile(const QString& gameDir, const QStringList& codes);

    // Built-in GameGenieDB.xml lookup by CLV-* game code
    static QVector<GameGenieDbEntry> lookupDatabase(const QString& gameCode);
    static QVector<GameGenieDbEntry> parseDatabaseXml(const QString& xmlPath, const QString& gameCode);

    // Apply a list of Game Genie codes to a game's ROM (.sfrom, .sfc, .smc, or .nes)
    static bool applyCodesToGameDir(const QString& gameDir,
                                    const QStringList& codes,
                                    QString* errorOut = nullptr);
};

} // namespace hakchi::games
