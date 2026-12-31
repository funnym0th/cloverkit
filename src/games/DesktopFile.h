#pragma once

#include <QByteArray>
#include <QString>
#include <cstdint>

namespace hakchi::games {

// 1:1 with Hakchi2-CE DesktopFile.cs
struct DesktopFile {
    QString type = QStringLiteral("Application");
    QString exec;
    QString profilePath = QStringLiteral("/var/saves");
    QString name;
    QString cePrefix;
    QString iconPath = QStringLiteral("/var/games");
    QString iconFilename;

    QString code;
    int testId = 0;
    QString status;
    uint8_t players = 1;
    bool simultaneous = false;
    QString releaseDate = QStringLiteral("1900-01-01");
    uint8_t saveCount = 0;
    QString sortName;
    QString publisher = QStringLiteral("UNKNOWN");
    QString copyright;

    QString coverRegion; // Original filename hint, retained after title cleanup and ROM conversion
    QString regionTag;
    QString genre;
    QString index;
    QString demoTime;
    QString country;
    QString description;

    static DesktopFile parse(const QString& text);
    static DesktopFile loadFromFile(const QString& path);

    QString serialize(bool snesExtraFields = false, bool omitProfilePathCode = false) const;
    bool saveToFile(const QString& path, bool snesExtraFields = false, bool omitProfilePathCode = false) const;

    // Exact 1:1 with NesApplication.GenerateCode(uint crc32, char prefixCode)
    static QString generateClvCode(uint32_t crc32, char prefix);

    // Standard IEEE 802.3 CRC32 (exact match to Shared.CRC32)
    static uint32_t computeCrc32(const uint8_t* data, size_t len);
    static uint32_t computeCrc32(const QByteArray& data);
};

} // namespace hakchi::games
