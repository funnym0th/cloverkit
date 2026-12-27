#include "games/CartDatabase.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QXmlStreamReader>

namespace hakchi::games {

CartDatabase& CartDatabase::instance() {
    static CartDatabase db;
    return db;
}

QString CartDatabase::resolveDataFile(const QString& fileName) {
    QStringList roots = {
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/data"),
    };
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        roots << QDir::cleanPath(appDir + QStringLiteral("/../data"))
              << QDir::cleanPath(appDir + QStringLiteral("/data"));
    }
    for (const QString& gen : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        roots << QDir(gen).filePath(QStringLiteral("cloverkit/data"));
    }
    roots << QStringLiteral("/usr/share/cloverkit/data");
    for (const QString& root : roots) {
        QString p = QDir(root).filePath(fileName);
        if (QFile::exists(p)) return p;
    }
    return {};
}

QString CartDatabase::normalizeDate(QString date) {
    date = date.trimmed();
    if (date.size() == 4) date += QStringLiteral("-01-01");
    else if (date.size() == 7) date += QStringLiteral("-01");
    return date;
}

void CartDatabase::ensureLoaded() {
    QMutexLocker locker(&mutex_);
    if (loaded_) return;

    QString snesPath = resolveDataFile(QStringLiteral("snescarts.xml"));
    if (!snesPath.isEmpty()) {
        loadSnesXmlLocked(snesPath);
    }
    QString nesPath = resolveDataFile(QStringLiteral("nescarts.xml"));
    if (!nesPath.isEmpty()) {
        loadNesXmlLocked(nesPath);
    }
    loaded_ = true;
}

int CartDatabase::snesCount() const {
    QMutexLocker locker(&mutex_);
    return snes_.size();
}

int CartDatabase::nesCount() const {
    QMutexLocker locker(&mutex_);
    return nes_.size();
}

void CartDatabase::loadSnesXml(const QString& xmlPath) {
    QMutexLocker locker(&mutex_);
    loadSnesXmlLocked(xmlPath);
}

void CartDatabase::loadSnesXmlLocked(const QString& xmlPath) {
    QFile f(xmlPath);
    if (!f.open(QIODevice::ReadOnly)) return;

    QXmlStreamReader xml(&f);
    CartInfo cur;
    uint32_t curCrc = 0;
    bool inGame = false;

    while (!xml.atEnd()) {
        auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto tag = xml.name();
            if (tag == QStringLiteral("Game")) {
                inGame = true;
                cur = CartInfo{};
                curCrc = 0;
            } else if (inGame) {
                const QString text = xml.readElementText().trimmed();
                if (tag == QStringLiteral("name")) cur.name = text;
                else if (tag == QStringLiteral("players")) cur.players = static_cast<uint8_t>(std::max(1, text.toInt()));
                else if (tag == QStringLiteral("simultaneous")) cur.simultaneous = (text.toInt() != 0);
                else if (tag == QStringLiteral("crc")) curCrc = text.toUInt(nullptr, 16);
                else if (tag == QStringLiteral("date")) cur.releaseDate = normalizeDate(text);
                else if (tag == QStringLiteral("publisher")) cur.publisher = text.toUpper();
                else if (tag == QStringLiteral("region")) cur.region = text;
                else if (tag == QStringLiteral("cover")) cur.coverUrl = text;
            }
        } else if (token == QXmlStreamReader::EndElement && xml.name() == QStringLiteral("Game")) {
            if (inGame && curCrc != 0) {
                snes_.insert(curCrc, cur);
            }
            inGame = false;
        }
    }
}

void CartDatabase::loadNesXml(const QString& xmlPath) {
    QMutexLocker locker(&mutex_);
    loadNesXmlLocked(xmlPath);
}

void CartDatabase::loadNesXmlLocked(const QString& xmlPath) {
    QFile f(xmlPath);
    if (!f.open(QIODevice::ReadOnly)) return;

    QXmlStreamReader xml(&f);
    CartInfo cur;
    bool inGame = false;

    while (!xml.atEnd()) {
        auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto tag = xml.name();
            if (tag == QStringLiteral("game")) {
                inGame = true;
                cur = CartInfo{};
                const auto attrs = xml.attributes();
                cur.name = attrs.value(QStringLiteral("name")).toString().trimmed();
                cur.publisher = attrs.value(QStringLiteral("publisher")).toString().trimmed().toUpper();
                cur.releaseDate = normalizeDate(attrs.value(QStringLiteral("date")).toString());
                cur.region = attrs.value(QStringLiteral("region")).toString().trimmed();
                cur.players = static_cast<uint8_t>(std::max(1, attrs.value(QStringLiteral("players")).toInt()));
            } else if (inGame && tag == QStringLiteral("cartridge")) {
                const QString crcStr = xml.attributes().value(QStringLiteral("crc")).toString().trimmed();
                bool ok = false;
                uint32_t crc = crcStr.toUInt(&ok, 16);
                if (ok && crc != 0) {
                    nes_.insert(crc, cur);
                }
            }
        } else if (token == QXmlStreamReader::EndElement && xml.name() == QStringLiteral("game")) {
            inGame = false;
        }
    }
}

std::optional<CartInfo> CartDatabase::lookupSnes(uint32_t crc32) const {
    QMutexLocker locker(&mutex_);
    auto it = snes_.constFind(crc32);
    if (it != snes_.constEnd()) return *it;
    return std::nullopt;
}

std::optional<CartInfo> CartDatabase::lookupNes(uint32_t crc32) const {
    QMutexLocker locker(&mutex_);
    auto it = nes_.constFind(crc32);
    if (it != nes_.constEnd()) return *it;
    return std::nullopt;
}

QStringList CartDatabase::findCoverUrlsByName(const QString& query) const {
    const QString needle = query.trimmed();
    if (needle.isEmpty()) return {};

    QMutexLocker locker(&mutex_);

    QStringList exact;
    QStringList partial;
    for (auto it = snes_.cbegin(); it != snes_.cend(); ++it) {
        if (it->coverUrl.isEmpty()) continue;
        if (it->name.compare(needle, Qt::CaseInsensitive) == 0) {
            if (!exact.contains(it->coverUrl)) exact << it->coverUrl;
        } else if (it->name.contains(needle, Qt::CaseInsensitive)) {
            if (!partial.contains(it->coverUrl) && partial.size() < 6) partial << it->coverUrl;
        }
    }
    exact.append(partial);
    return exact;
}

} // namespace hakchi::games
