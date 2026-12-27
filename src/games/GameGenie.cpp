#include "games/GameGenie.h"
#include "games/SfromHeader.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <cstring>

namespace hakchi::games {

namespace {

int scoreSnesHeaderGg(const QByteArray& rom, int offset) {
    if (rom.size() < offset + 32) return -1;
    const auto* h = reinterpret_cast<const uint8_t*>(rom.constData() + offset);
    int score = 0;
    const uint16_t comp = static_cast<uint16_t>(h[28] | (h[29] << 8));
    const uint16_t csum = static_cast<uint16_t>(h[30] | (h[31] << 8));
    if ((comp ^ csum) == 0xFFFFu) score += 4;
    int printable = 0;
    for (int i = 0; i < 21; ++i) {
        if (h[i] >= 0x20 && h[i] <= 0x7E) ++printable;
    }
    if (printable >= 16) score += 2;
    if (offset == 0x7FC0 && (h[21] & 0x01u) == 0) score += 1;
    if (offset == 0xFFC0 && (h[21] & 0x01u) == 1) score += 1;
    return score;
}

} // namespace

bool GameGenie::patchSnes(const QByteArray& romData,
                          const QString& rawCode,
                          QByteArray& outPatched,
                          QString* errorOut) {
    QString code = rawCode.toUpper().trimmed();
    if (code.isEmpty()) {
        outPatched = romData;
        return true;
    }
    if (code.size() != 9 || code[4] != QLatin1Char('-')) {
        if (errorOut) *errorOut = QStringLiteral("Invalid SNES Game Genie code format (expected XXXX-XXXX): %1").arg(rawCode);
        return false;
    }
    code.remove(QRegularExpression(QStringLiteral("[^0-9A-F]")));
    if (code.size() != 8) {
        if (errorOut) *errorOut = QStringLiteral("Invalid SNES Game Genie code: %1").arg(rawCode);
        return false;
    }

    static const QMap<QChar, QString> kSnesBits = {
        {'D', QStringLiteral("0000")}, {'F', QStringLiteral("0001")},
        {'4', QStringLiteral("0010")}, {'7', QStringLiteral("0011")},
        {'0', QStringLiteral("0100")}, {'9', QStringLiteral("0101")},
        {'1', QStringLiteral("0110")}, {'5', QStringLiteral("0111")},
        {'6', QStringLiteral("1000")}, {'B', QStringLiteral("1001")},
        {'C', QStringLiteral("1010")}, {'8', QStringLiteral("1011")},
        {'A', QStringLiteral("1100")}, {'2', QStringLiteral("1101")},
        {'3', QStringLiteral("1110")}, {'E', QStringLiteral("1111")},
    };

    bool okVal = false;
    const uint8_t value = static_cast<uint8_t>(code.left(2).toUInt(&okVal, 16));
    if (!okVal) {
        if (errorOut) *errorOut = QStringLiteral("Invalid SNES Game Genie value byte: %1").arg(rawCode);
        return false;
    }

    const QString addrCode = code.mid(2);
    QString bin;
    bin.reserve(24);
    for (QChar ch : addrCode) {
        if (!kSnesBits.contains(ch)) {
            if (errorOut) *errorOut = QStringLiteral("Invalid character in SNES Game Genie code: %1").arg(rawCode);
            return false;
        }
        bin.append(kSnesBits.value(ch));
    }

    static const QString kCodeSeq = QStringLiteral("ijklqrstopabcduvwxefghmn");
    static const QString kClearSeq = QStringLiteral("abcdefghijklmnopqrstuvwx");
    QString decoded(24, QLatin1Char('0'));
    for (int i = 0; i < 24; ++i) {
        const int pos = kClearSeq.indexOf(kCodeSeq[i]);
        decoded[pos] = bin[i];
    }

    bool okAddr = false;
    uint32_t address = decoded.toUInt(&okAddr, 2) & 0x3FFFFFu;
    if (!okAddr) return false;

    const bool isHiRom = scoreSnesHeaderGg(romData, 0xFFC0) > scoreSnesHeaderGg(romData, 0x7FC0);
    if (!isHiRom) {
        address &= 0x3FFFFu;
    }

    if (static_cast<qsizetype>(address) >= romData.size()) {
        if (errorOut) *errorOut = QStringLiteral("Game Genie address out of ROM bounds: %1").arg(rawCode);
        return false;
    }

    outPatched = romData;
    outPatched[static_cast<qsizetype>(address)] = static_cast<char>(value);
    return true;
}

bool GameGenie::patchNes(const QByteArray& prgData,
                         const QString& rawCode,
                         QByteArray& outPatched,
                         QString* errorOut) {
    const QString code = rawCode.toUpper().trimmed();
    if (code.isEmpty()) {
        outPatched = prgData;
        return true;
    }
    if (prgData.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("NES PRG ROM data is empty.");
        return false;
    }

    static const QMap<QChar, QString> kNesBits = {
        {'A', QStringLiteral("0000")}, {'P', QStringLiteral("0001")},
        {'Z', QStringLiteral("0010")}, {'L', QStringLiteral("0011")},
        {'G', QStringLiteral("0100")}, {'I', QStringLiteral("0101")},
        {'T', QStringLiteral("0110")}, {'Y', QStringLiteral("0111")},
        {'E', QStringLiteral("1000")}, {'O', QStringLiteral("1001")},
        {'X', QStringLiteral("1010")}, {'U', QStringLiteral("1011")},
        {'K', QStringLiteral("1100")}, {'S', QStringLiteral("1101")},
        {'V', QStringLiteral("1110")}, {'N', QStringLiteral("1111")},
    };

    QString bin;
    for (QChar ch : code) {
        if (!kNesBits.contains(ch)) {
            if (errorOut) *errorOut = QStringLiteral("Invalid character in NES Game Genie code: %1").arg(rawCode);
            return false;
        }
        bin.append(kNesBits.value(ch));
    }

    auto bitsToUInt = [&](std::initializer_list<int> idx) -> uint32_t {
        uint32_t v = 0;
        for (int i : idx) {
            v = (v << 1) | (bin[i] == QLatin1Char('1') ? 1u : 0u);
        }
        return v;
    };

    outPatched = prgData;
    if (bin.size() == 24) {
        if (bin[8] != QLatin1Char('0')) {
            if (errorOut) *errorOut = QStringLiteral("Invalid 6-letter NES Game Genie code: %1").arg(rawCode);
            return false;
        }
        const uint8_t value = static_cast<uint8_t>(bitsToUInt({0, 5, 6, 7, 20, 1, 2, 3}));
        const uint16_t address = static_cast<uint16_t>(bitsToUInt({13, 14, 15, 16, 21, 22, 23, 4, 9, 10, 11, 12, 17, 18, 19}));

        if (outPatched.size() <= 0x8000) {
            outPatched[address % outPatched.size()] = static_cast<char>(value);
        } else {
            qsizetype pos = address % 0x2000;
            while (pos < outPatched.size()) {
                outPatched[pos] = static_cast<char>(value);
                pos += 0x2000;
            }
        }
        return true;
    }

    if (bin.size() == 32) {
        if (bin[8] != QLatin1Char('1')) {
            if (errorOut) *errorOut = QStringLiteral("Invalid 8-letter NES Game Genie code: %1").arg(rawCode);
            return false;
        }
        const uint8_t value = static_cast<uint8_t>(bitsToUInt({0, 5, 6, 7, 28, 1, 2, 3}));
        const uint16_t address = static_cast<uint16_t>(bitsToUInt({13, 14, 15, 16, 21, 22, 23, 4, 9, 10, 11, 12, 17, 18, 19}));
        const uint8_t compare = static_cast<uint8_t>(bitsToUInt({24, 29, 30, 31, 20, 25, 26, 27}));

        bool replaced = false;
        qsizetype pos = address % 0x2000;
        while (pos < outPatched.size()) {
            if (static_cast<uint8_t>(outPatched[pos]) == compare) {
                outPatched[pos] = static_cast<char>(value);
                replaced = true;
            }
            pos += 0x2000;
        }
        if (!replaced) {
            if (errorOut) *errorOut = QStringLiteral("NES Game Genie compare byte not found in ROM: %1").arg(rawCode);
            return false;
        }
        return true;
    }

    if (errorOut) *errorOut = QStringLiteral("Invalid NES Game Genie code length: %1").arg(rawCode);
    return false;
}

QStringList GameGenie::loadCodesFile(const QString& gameDir) {
    QFile f(QDir(gameDir).filePath(QStringLiteral("gamegenie.txt")));
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QString text = QString::fromUtf8(f.readAll());
    QStringList codes;
    for (const QString& part : text.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts)) {
        codes.append(part.toUpper().trimmed());
    }
    return codes;
}

bool GameGenie::saveCodesFile(const QString& gameDir, const QStringList& codes) {
    const QString path = QDir(gameDir).filePath(QStringLiteral("gamegenie.txt"));
    if (codes.isEmpty()) {
        QFile::remove(path);
        return true;
    }
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(codes.join(QLatin1Char(',')).toUtf8());
    return true;
}

bool GameGenie::applyCodesToGameDir(const QString& gameDir,
                                    const QStringList& codes,
                                    QString* errorOut) {
    QDir dir(gameDir);
    QString romPath;
    for (const QFileInfo& fi : dir.entryInfoList(QDir::Files)) {
        const QString ext = fi.suffix().toLower();
        if (ext == QStringLiteral("sfrom") || ext == QStringLiteral("sfc")
            || ext == QStringLiteral("smc") || ext == QStringLiteral("nes")) {
            romPath = fi.absoluteFilePath();
            break;
        }
    }
    if (romPath.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No uncompressed SNES or NES ROM found in game folder.");
        return false;
    }

    QFile f(romPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Cannot open ROM: %1").arg(romPath);
        return false;
    }
    QByteArray romBytes = f.readAll();
    f.close();

    const QString ext = QFileInfo(romPath).suffix().toLower();
    if (ext == QStringLiteral("sfrom")) {
        auto h2 = SfromHeader::readFromBytes(romBytes, errorOut);
        if (!h2.has_value()) return false;
        QByteArray rawSnes = romBytes.mid(SfromHeader::kHeader1Size,
                                          static_cast<qsizetype>(h2->header2Offset - SfromHeader::kHeader1Size));
        for (const QString& c : codes) {
            QByteArray next;
            if (!patchSnes(rawSnes, c, next, errorOut)) return false;
            rawSnes = std::move(next);
        }
        romBytes.replace(SfromHeader::kHeader1Size, rawSnes.size(), rawSnes);
    } else if (ext == QStringLiteral("sfc") || ext == QStringLiteral("smc")) {
        const qsizetype smcHdr = (romBytes.size() % 1024 == 512) ? 512 : 0;
        QByteArray rawSnes = romBytes.mid(smcHdr);
        for (const QString& c : codes) {
            QByteArray next;
            if (!patchSnes(rawSnes, c, next, errorOut)) return false;
            rawSnes = std::move(next);
        }
        romBytes.replace(smcHdr, rawSnes.size(), rawSnes);
    } else if (ext == QStringLiteral("nes")) {
        // iNES 16-byte header + PRG ROM
        const qsizetype hdrLen = romBytes.startsWith("NES\x1a") ? 16 : 0;
        const qsizetype prgLen = (hdrLen == 16 && romBytes.size() >= 16)
            ? static_cast<qsizetype>(static_cast<uint8_t>(romBytes[4])) * 16384
            : romBytes.size() - hdrLen;
        QByteArray prg = romBytes.mid(hdrLen, prgLen);
        for (const QString& c : codes) {
            QByteArray next;
            if (!patchNes(prg, c, next, errorOut)) return false;
            prg = std::move(next);
        }
        romBytes.replace(hdrLen, prg.size(), prg);
    }

    QSaveFile outFile(romPath);
    if (!outFile.open(QIODevice::WriteOnly)
        || outFile.write(romBytes) != romBytes.size()
        || !outFile.commit()) {
        if (errorOut) *errorOut = QStringLiteral("Cannot write patched ROM: %1").arg(romPath);
        return false;
    }
    saveCodesFile(gameDir, codes);
    return true;
}

namespace {
QHash<QString, QVector<GameGenieDbEntry>> parseFullDatabaseXml(const QString& xmlPath) {
    QHash<QString, QVector<GameGenieDbEntry>> db;
    QFile f(xmlPath);
    if (!f.open(QIODevice::ReadOnly)) return db;

    QXmlStreamReader xml(&f);
    QString currentGameCode;
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto tag = xml.name();
            if (tag == QStringLiteral("game")) {
                currentGameCode = xml.attributes().value(QStringLiteral("code")).toString().trimmed().toUpper();
            } else if (tag == QStringLiteral("gamegenie") && !currentGameCode.isEmpty()) {
                const auto attrs = xml.attributes();
                const QString code = attrs.value(QStringLiteral("code")).toString().trimmed().toUpper();
                const QString desc = attrs.value(QStringLiteral("description")).toString().trimmed();
                if (!code.isEmpty()) {
                    db[currentGameCode].push_back({code, desc});
                }
            }
        } else if (token == QXmlStreamReader::EndElement && xml.name() == QStringLiteral("game")) {
            currentGameCode.clear();
        }
    }
    return db;
}

QString resolveGameGenieDbPath() {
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
        const QString p = QDir(root).filePath(QStringLiteral("GameGenieDB.xml"));
        if (QFile::exists(p)) return p;
    }
    return {};
}
} // namespace

QVector<GameGenieDbEntry> GameGenie::parseDatabaseXml(const QString& xmlPath, const QString& gameCode) {
    const QString needle = gameCode.trimmed().toUpper();
    if (needle.isEmpty()) return {};
    return parseFullDatabaseXml(xmlPath).value(needle);
}

QVector<GameGenieDbEntry> GameGenie::lookupDatabase(const QString& gameCode) {
    const QString needle = gameCode.trimmed().toUpper();
    if (needle.isEmpty()) return {};

    static QMutex dbMutex;
    static bool loaded = false;
    static QHash<QString, QVector<GameGenieDbEntry>> cache;

    QMutexLocker locker(&dbMutex);
    if (!loaded) {
        const QString path = resolveGameGenieDbPath();
        if (!path.isEmpty()) {
            cache = parseFullDatabaseXml(path);
        }
        loaded = true;
    }
    return cache.value(needle);
}

} // namespace hakchi::games
