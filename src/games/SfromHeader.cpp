#include "games/SfromHeader.h"

#include <QFile>
#include <QSaveFile>

namespace hakchi::games {

namespace {
inline uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
           | (static_cast<uint32_t>(p[1]) << 8)
           | (static_cast<uint32_t>(p[2]) << 16)
           | (static_cast<uint32_t>(p[3]) << 24);
}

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
} // namespace

std::optional<SfromHeader2Data> SfromHeader::readFromBytes(const QByteArray& sfromBytes,
                                                           QString* errorOut) {
    if (sfromBytes.size() < static_cast<qsizetype>(kHeader1Size + kHeader2Size)) {
        if (errorOut) *errorOut = QStringLiteral("File is too small to be a valid .sfrom.");
        return std::nullopt;
    }

    const auto* base = reinterpret_cast<const uint8_t*>(sfromBytes.constData());
    const uint32_t magic = readLe32(base + 0x00);
    const uint32_t h2Off = readLe32(base + 0x14);
    if (magic != 0x00000100u || h2Off < kHeader1Size
        || static_cast<uint64_t>(h2Off) + kHeader2Size > static_cast<uint64_t>(sfromBytes.size())) {
        if (errorOut) *errorOut = QStringLiteral("Invalid .sfrom header.");
        return std::nullopt;
    }

    const uint8_t* h2 = base + h2Off;
    SfromHeader2Data out;
    out.header2Offset = h2Off;
    out.fps = h2[0x00];
    out.romSize = readLe32(h2 + 0x01);
    out.presetId = readLe16(h2 + 0x0D);
    out.maxControllers = h2[0x0F];
    out.volume = h2[0x10];
    out.romType = h2[0x11];
    out.chip = static_cast<uint8_t>(readLe32(h2 + 0x12) & 0xFFu);
    return out;
}

bool SfromHeader::writeToBytes(QByteArray& sfromBytes,
                               const SfromHeader2Data& data,
                               QString* errorOut) {
    auto existing = readFromBytes(sfromBytes, errorOut);
    if (!existing.has_value()) {
        return false;
    }

    auto* h2 = reinterpret_cast<uint8_t*>(sfromBytes.data()) + existing->header2Offset;
    h2[0x00] = data.fps;
    writeLe16(h2 + 0x0D, data.presetId);
    h2[0x0F] = data.maxControllers;
    h2[0x10] = data.volume;
    h2[0x11] = data.romType;
    writeLe32(h2 + 0x12, data.chip);
    return true;
}

std::optional<SfromHeader2Data> SfromHeader::readFromFile(const QString& sfromPath,
                                                          QString* errorOut) {
    QFile f(sfromPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Cannot open %1.").arg(sfromPath);
        return std::nullopt;
    }
    return readFromBytes(f.readAll(), errorOut);
}

bool SfromHeader::writeToFile(const QString& sfromPath,
                              const SfromHeader2Data& data,
                              QString* errorOut) {
    QFile f(sfromPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Cannot open %1.").arg(sfromPath);
        return false;
    }
    QByteArray bytes = f.readAll();
    f.close();

    if (!writeToBytes(bytes, data, errorOut)) {
        return false;
    }

    QSaveFile outFile(sfromPath);
    if (!outFile.open(QIODevice::WriteOnly)
        || outFile.write(bytes) != bytes.size()
        || !outFile.commit()) {
        if (errorOut) *errorOut = QStringLiteral("Cannot write %1.").arg(sfromPath);
        return false;
    }
    return true;
}

} // namespace hakchi::games
