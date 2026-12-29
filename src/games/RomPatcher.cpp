#include "games/RomPatcher.h"
#include "games/SfromHeader.h"

#include <QFile>
#include <QSaveFile>
#include <cstring>
#include <zlib.h>

namespace hakchi::games {

namespace {

inline uint32_t readBe24(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 16)
           | (static_cast<uint32_t>(p[1]) << 8)
           | static_cast<uint32_t>(p[2]);
}

inline uint16_t readBe16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
           | (static_cast<uint32_t>(p[1]) << 8)
           | (static_cast<uint32_t>(p[2]) << 16)
           | (static_cast<uint32_t>(p[3]) << 24);
}

inline void writeLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

uint32_t calcCrc32(const uint8_t* data, size_t len) {
    uLong crc = ::crc32(0L, Z_NULL, 0);
    crc = ::crc32(crc, data, static_cast<uInt>(len));
    return static_cast<uint32_t>(crc);
}

} // namespace

bool RomPatcher::applyIps(const QByteArray& source,
                          const QByteArray& patch,
                          QByteArray& outTarget,
                          QString* errorOut) {
    if (patch.size() < 8 || !patch.startsWith("PATCH")) {
        if (errorOut) *errorOut = QStringLiteral("Invalid IPS patch header.");
        return false;
    }

    outTarget = source;
    const auto* p = reinterpret_cast<const uint8_t*>(patch.constData());
    const qsizetype patchLen = patch.size();
    qsizetype pos = 5;

    while (pos + 3 <= patchLen) {
        const uint32_t offset = readBe24(p + pos);
        pos += 3;

        if (offset == 0x454F46u) { // "EOF"
            // Optional 3-byte truncation length after EOF
            if (pos + 3 == patchLen) {
                const qsizetype truncLen = static_cast<qsizetype>(readBe24(p + pos));
                if (truncLen > outTarget.size()) {
                    outTarget.append(truncLen - outTarget.size(), '\0');
                } else {
                    outTarget.resize(truncLen);
                }
            }
            return true;
        }

        if (pos + 2 > patchLen) {
            if (errorOut) *errorOut = QStringLiteral("Unexpected end of IPS patch.");
            return false;
        }
        const uint16_t size = readBe16(p + pos);
        pos += 2;

        if (size == 0) {
            // RLE record
            if (pos + 3 > patchLen) {
                if (errorOut) *errorOut = QStringLiteral("Truncated IPS RLE record.");
                return false;
            }
            const uint16_t rleLen = readBe16(p + pos);
            const char value = static_cast<char>(p[pos + 2]);
            pos += 3;

            const qsizetype endOff = static_cast<qsizetype>(offset) + rleLen;
            if (endOff > outTarget.size()) {
                outTarget.append(endOff - outTarget.size(), '\0');
            }
            std::memset(outTarget.data() + offset, static_cast<unsigned char>(value), rleLen);
        } else {
            if (pos + size > patchLen) {
                if (errorOut) *errorOut = QStringLiteral("Truncated IPS data record.");
                return false;
            }
            const qsizetype endOff = static_cast<qsizetype>(offset) + size;
            if (endOff > outTarget.size()) {
                outTarget.append(endOff - outTarget.size(), '\0');
            }
            std::memcpy(outTarget.data() + offset, p + pos, size);
            pos += size;
        }
    }

    if (errorOut) *errorOut = QStringLiteral("Missing EOF marker in IPS patch.");
    return false;
}

bool RomPatcher::applyBps(const QByteArray& source,
                          const QByteArray& patch,
                          QByteArray& outTarget,
                          QString* errorOut) {
    if (patch.size() < 16 || !patch.startsWith("BPS1")) {
        if (errorOut) *errorOut = QStringLiteral("Invalid BPS patch header.");
        return false;
    }

    const auto* p = reinterpret_cast<const uint8_t*>(patch.constData());
    const qsizetype patchLen = patch.size();
    const qsizetype footerPos = patchLen - 12;

    const uint32_t expectedSourceCrc = readLe32(p + footerPos);
    const uint32_t expectedTargetCrc = readLe32(p + footerPos + 4);
    const uint32_t expectedPatchCrc = readLe32(p + footerPos + 8);

    const uint32_t actualPatchCrc = calcCrc32(p, static_cast<size_t>(patchLen - 4));
    if (actualPatchCrc != expectedPatchCrc) {
        if (errorOut) *errorOut = QStringLiteral("BPS patch file checksum mismatch.");
        return false;
    }

    const uint32_t actualSourceCrc = calcCrc32(
        reinterpret_cast<const uint8_t*>(source.constData()), static_cast<size_t>(source.size()));
    if (actualSourceCrc != expectedSourceCrc) {
        if (errorOut) {
            *errorOut = QStringLiteral("Source ROM CRC32 (%1) does not match patch requirement (%2).")
                            .arg(actualSourceCrc, 8, 16, QLatin1Char('0'))
                            .arg(expectedSourceCrc, 8, 16, QLatin1Char('0'));
        }
        return false;
    }

    qsizetype pos = 4;
    auto decodeVarInt = [&](uint64_t& val) -> bool {
        val = 0;
        uint64_t shift = 1;
        int iterations = 0;
        while (pos < footerPos) {
            if (iterations >= 10) return false;
            const uint8_t x = p[pos++];
            const uint64_t low = static_cast<uint64_t>(x & 0x7Fu);
            if (shift > UINT64_MAX / 128u && low > (UINT64_MAX - val) / shift) {
                return false;
            }
            const uint64_t add = low * shift;
            if (val > UINT64_MAX - add) return false;
            val += add;
            if (x & 0x80u) return true;
            if (iterations == 9) return false;
            shift <<= 7;
            if (val > UINT64_MAX - shift) return false;
            val += shift;
            ++iterations;
        }
        return false;
    };

    constexpr uint64_t kMaxBpsTargetSize = 512ULL * 1024 * 1024; // 512 MiB sanity cap
    uint64_t sourceSize = 0, targetSize = 0, metadataSize = 0;
    if (!decodeVarInt(sourceSize) || !decodeVarInt(targetSize) || !decodeVarInt(metadataSize)) {
        if (errorOut) *errorOut = QStringLiteral("Corrupt BPS header.");
        return false;
    }
    if (sourceSize != static_cast<uint64_t>(source.size())) {
        if (errorOut) *errorOut = QStringLiteral("Source ROM size does not match BPS patch.");
        return false;
    }
    if (targetSize > kMaxBpsTargetSize) {
        if (errorOut) *errorOut = QStringLiteral("BPS target size exceeds maximum allowed limit.");
        return false;
    }
    if (metadataSize > static_cast<uint64_t>(footerPos - pos)) {
        if (errorOut) *errorOut = QStringLiteral("Invalid BPS metadata size.");
        return false;
    }
    pos += static_cast<qsizetype>(metadataSize);

    outTarget.fill('\0', static_cast<qsizetype>(targetSize));
    auto* dst = reinterpret_cast<uint8_t*>(outTarget.data());
    const auto* src = reinterpret_cast<const uint8_t*>(source.constData());

    int64_t outputOffset = 0;
    int64_t sourceRelOffset = 0;
    int64_t targetRelOffset = 0;

    auto applyRelOffset = [](int64_t& offset, uint64_t rel, int64_t maxVal) -> bool {
        const uint64_t delta = rel >> 1;
        if (rel & 1u) {
            if (delta > static_cast<uint64_t>(offset)) return false;
            offset -= static_cast<int64_t>(delta);
        } else {
            if (delta > static_cast<uint64_t>(maxVal - offset)) return false;
            offset += static_cast<int64_t>(delta);
        }
        return true;
    };

    while (pos < footerPos) {
        uint64_t data = 0;
        if (!decodeVarInt(data)) {
            if (errorOut) *errorOut = QStringLiteral("Corrupt BPS command stream.");
            return false;
        }
        const uint64_t command = data & 3u;
        const uint64_t rawLen = (data >> 2) + 1u;
        if (rawLen == 0 || rawLen > targetSize - static_cast<uint64_t>(outputOffset)) {
            if (errorOut) *errorOut = QStringLiteral("BPS output overflow.");
            return false;
        }
        const int64_t length = static_cast<int64_t>(rawLen);

        switch (command) {
            case 0: // SourceRead
                if (outputOffset + length > source.size()) {
                    if (errorOut) *errorOut = QStringLiteral("BPS SourceRead out of bounds.");
                    return false;
                }
                std::memcpy(dst + outputOffset, src + outputOffset, static_cast<size_t>(length));
                outputOffset += length;
                break;

            case 1: // TargetRead
                if (length > footerPos - pos) {
                    if (errorOut) *errorOut = QStringLiteral("BPS TargetRead out of bounds.");
                    return false;
                }
                std::memcpy(dst + outputOffset, p + pos, static_cast<size_t>(length));
                pos += length;
                outputOffset += length;
                break;

            case 2: { // SourceCopy
                uint64_t rel = 0;
                if (!decodeVarInt(rel)) {
                    if (errorOut) *errorOut = QStringLiteral("Corrupt BPS SourceCopy offset.");
                    return false;
                }
                if (!applyRelOffset(sourceRelOffset, rel, static_cast<int64_t>(source.size()))
                    || length > source.size() - sourceRelOffset) {
                    if (errorOut) *errorOut = QStringLiteral("BPS SourceCopy out of bounds.");
                    return false;
                }
                std::memcpy(dst + outputOffset, src + sourceRelOffset, static_cast<size_t>(length));
                sourceRelOffset += length;
                outputOffset += length;
                break;
            }

            case 3: { // TargetCopy
                uint64_t rel = 0;
                if (!decodeVarInt(rel)) {
                    if (errorOut) *errorOut = QStringLiteral("Corrupt BPS TargetCopy offset.");
                    return false;
                }
                if (!applyRelOffset(targetRelOffset, rel, static_cast<int64_t>(targetSize))
                    || targetRelOffset >= outputOffset
                    || targetRelOffset + length > static_cast<int64_t>(targetSize)) {
                    if (errorOut) *errorOut = QStringLiteral("BPS TargetCopy out of bounds.");
                    return false;
                }
                for (int64_t i = 0; i < length; ++i) {
                    dst[outputOffset++] = dst[targetRelOffset++];
                }
                break;
            }
        }
    }

    if (outputOffset != static_cast<int64_t>(targetSize)) {
        if (errorOut) *errorOut = QStringLiteral("Incomplete BPS output.");
        return false;
    }

    const uint32_t actualTargetCrc = calcCrc32(dst, static_cast<size_t>(targetSize));
    if (actualTargetCrc != expectedTargetCrc) {
        if (errorOut) *errorOut = QStringLiteral("Patched ROM CRC32 verification failed.");
        return false;
    }
    return true;
}

bool RomPatcher::applyPatchBytes(const QByteArray& source,
                                 const QByteArray& patch,
                                 QByteArray& outTarget,
                                 QString* errorOut) {
    if (patch.startsWith("PATCH")) {
        return applyIps(source, patch, outTarget, errorOut);
    }
    if (patch.startsWith("BPS1")) {
        return applyBps(source, patch, outTarget, errorOut);
    }
    if (errorOut) *errorOut = QStringLiteral("Unsupported patch format (expected .ips or .bps).");
    return false;
}

bool RomPatcher::patchRomFile(const QString& romPath,
                              const QString& patchPath,
                              QString* errorOut) {
    QFile romFile(romPath);
    if (!romFile.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Cannot open ROM: %1").arg(romPath);
        return false;
    }
    const QByteArray romBytes = romFile.readAll();
    romFile.close();

    QFile patchFile(patchPath);
    if (!patchFile.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Cannot open patch: %1").arg(patchPath);
        return false;
    }
    const QByteArray patchBytes = patchFile.readAll();
    patchFile.close();

    QByteArray finalBytes;
    if (romPath.endsWith(QStringLiteral(".sfrom"), Qt::CaseInsensitive)) {
        auto h2 = SfromHeader::readFromBytes(romBytes, errorOut);
        if (!h2.has_value()) return false;

        const auto* origH1 = reinterpret_cast<const uint8_t*>(romBytes.constData());
        const uint32_t romStart = readLe32(origH1 + 0x08);
        if (romStart < SfromHeader::kHeader1Size || romStart >= h2->header2Offset) {
            if (errorOut) *errorOut = QStringLiteral("Invalid SFROM ROM start offset.");
            return false;
        }
        uint32_t pcmStart = readLe32(origH1 + 0x0C);
        if (pcmStart < romStart || pcmStart > h2->header2Offset) {
            pcmStart = h2->header2Offset;
        }

        const QByteArray prefix = romBytes.left(static_cast<qsizetype>(romStart));
        const QByteArray rawSnes = romBytes.mid(static_cast<qsizetype>(romStart),
                                                static_cast<qsizetype>(pcmStart - romStart));
        QByteArray pcmAndTail = romBytes.mid(static_cast<qsizetype>(pcmStart));

        QByteArray patchedSnes;
        if (!applyPatchBytes(rawSnes, patchBytes, patchedSnes, errorOut)) {
            return false;
        }

        const int64_t delta = static_cast<int64_t>(patchedSnes.size()) - static_cast<int64_t>(rawSnes.size());
        const int64_t newFileSize64 = static_cast<int64_t>(romBytes.size()) + delta;
        if (newFileSize64 < 0 || newFileSize64 > static_cast<int64_t>(UINT32_MAX)) {
            if (errorOut) *errorOut = QStringLiteral("Patched SFROM size out of range.");
            return false;
        }

        QByteArray h1 = prefix;
        auto* h1Ptr = reinterpret_cast<uint8_t*>(h1.data());
        auto shiftField = [&](size_t fieldOff) -> bool {
            const uint32_t oldVal = readLe32(h1Ptr + fieldOff);
            if (oldVal < pcmStart) return true;
            const int64_t shifted = static_cast<int64_t>(oldVal) + delta;
            if (shifted < 0 || shifted > static_cast<int64_t>(UINT32_MAX)) return false;
            writeLe32(h1Ptr + fieldOff, static_cast<uint32_t>(shifted));
            return true;
        };

        writeLe32(h1Ptr + 0x04, static_cast<uint32_t>(newFileSize64));
        if (!shiftField(0x0C) || !shiftField(0x10) || !shiftField(0x14)
            || !shiftField(0x18) || !shiftField(0x20)) {
            if (errorOut) *errorOut = QStringLiteral("SFROM header offset overflow after patching.");
            return false;
        }

        const qsizetype h2InTail = static_cast<qsizetype>(h2->header2Offset - pcmStart);
        if (h2InTail + 5 > pcmAndTail.size()) {
            if (errorOut) *errorOut = QStringLiteral("SFROM Header2 out of bounds.");
            return false;
        }
        auto* h2Ptr = reinterpret_cast<uint8_t*>(pcmAndTail.data() + h2InTail);
        writeLe32(h2Ptr + 0x01, static_cast<uint32_t>(patchedSnes.size()));

        finalBytes.reserve(static_cast<qsizetype>(newFileSize64));
        finalBytes.append(h1);
        finalBytes.append(patchedSnes);
        finalBytes.append(pcmAndTail);
    } else {
        if (!applyPatchBytes(romBytes, patchBytes, finalBytes, errorOut)) {
            return false;
        }
    }

    QSaveFile outFile(romPath);
    if (!outFile.open(QIODevice::WriteOnly)
        || outFile.write(finalBytes) != finalBytes.size()
        || !outFile.commit()) {
        if (errorOut) *errorOut = QStringLiteral("Cannot write patched ROM: %1").arg(romPath);
        return false;
    }
    return true;
}

} // namespace hakchi::games
