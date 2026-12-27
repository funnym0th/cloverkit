#pragma once

#include <QHash>
#include <QMutex>
#include <QString>
#include <cstdint>
#include <optional>

namespace hakchi::games {

struct CartInfo {
    QString name;
    QString publisher;
    QString releaseDate;
    QString region;
    QString coverUrl;
    uint8_t players = 1;
    bool simultaneous = false;
};

// Offline CRC32 lookup against Hakchi2-CE's snescarts.xml and nescarts.xml
class CartDatabase {
public:
    static CartDatabase& instance();

    void ensureLoaded();
    std::optional<CartInfo> lookupSnes(uint32_t crc32) const;
    std::optional<CartInfo> lookupNes(uint32_t crc32) const;
    QStringList findCoverUrlsByName(const QString& query) const;

    int snesCount() const;
    int nesCount() const;

    // Exposed for unit testing
    void loadSnesXml(const QString& xmlPath);
    void loadNesXml(const QString& xmlPath);

private:
    static QString resolveDataFile(const QString& fileName);
    static QString normalizeDate(QString date);
    void loadSnesXmlLocked(const QString& xmlPath);
    void loadNesXmlLocked(const QString& xmlPath);

    mutable QMutex mutex_;
    bool loaded_ = false;
    QHash<uint32_t, CartInfo> snes_;
    QHash<uint32_t, CartInfo> nes_;
};

} // namespace hakchi::games
