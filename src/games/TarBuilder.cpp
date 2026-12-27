#include "games/TarBuilder.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <cstring>
#include <stdexcept>

namespace hakchi::games {

namespace {
void writeOctal(char* dst, size_t width, uint64_t val) {
    QByteArray oct = QByteArray::number(static_cast<qulonglong>(val), 8);
    if (oct.size() >= static_cast<qsizetype>(width)) {
        oct = oct.right(static_cast<qsizetype>(width - 1));
    }
    oct = oct.rightJustified(static_cast<qsizetype>(width - 1), '0');
    std::memcpy(dst, oct.constData(), static_cast<size_t>(oct.size()));
    dst[width - 1] = '\0';
}
} // namespace

void TarBuilder::addFile(const QString& archivePath,
                         const QByteArray& content,
                         int64_t mtimeUnixSec,
                         uint32_t mode) {
    QString cleanPath = archivePath;
    while (cleanPath.startsWith(QLatin1Char('/'))) {
        cleanPath.remove(0, 1);
    }

    QByteArray pathUtf8 = cleanPath.toUtf8();
    if (pathUtf8.isEmpty()) {
        throw std::invalid_argument("Tar archive path cannot be empty");
    }

    auto appendBlock = [&](const QByteArray& nameF,
                           const QByteArray& prefixF,
                           char typeFlag,
                           uint32_t entryMode,
                           int64_t entryMtime,
                           const QByteArray& payload) {
        char header[512];
        std::memset(header, 0, sizeof(header));

        std::memcpy(header + 0, nameF.constData(), static_cast<size_t>(nameF.size()));
        writeOctal(header + 100, 8, entryMode);
        writeOctal(header + 108, 8, 0); // uid
        writeOctal(header + 116, 8, 0); // gid
        writeOctal(header + 124, 12, static_cast<uint64_t>(payload.size()));
        writeOctal(header + 136, 12, static_cast<uint64_t>(entryMtime > 0 ? entryMtime : 0));

        // Checksum field must be 8 spaces during checksum computation
        std::memset(header + 148, ' ', 8);
        header[156] = typeFlag;

        std::memcpy(header + 257, "ustar", 6);
        header[263] = '0';
        header[264] = '0';
        std::memcpy(header + 265, "root", 4);
        std::memcpy(header + 297, "root", 4);

        if (!prefixF.isEmpty()) {
            std::memcpy(header + 345, prefixF.constData(), static_cast<size_t>(prefixF.size()));
        }

        uint32_t chksum = 0;
        for (size_t i = 0; i < 512; ++i) {
            chksum += static_cast<uint8_t>(header[i]);
        }
        writeOctal(header + 148, 7, chksum);
        header[155] = ' ';

        buffer_.append(header, 512);
        buffer_.append(payload);

        size_t rem = static_cast<size_t>(payload.size()) % 512;
        if (rem != 0) {
            buffer_.append(static_cast<qsizetype>(512 - rem), '\0');
        }
    };

    QByteArray nameField;
    QByteArray prefixField;
    bool fitsUstar = false;
    if (pathUtf8.size() <= 100) {
        nameField = pathUtf8;
        fitsUstar = true;
    } else {
        // Find any '/' split that satisfies USTAR prefix (<=155) + name (<=100)
        for (int i = static_cast<int>(std::min<qsizetype>(155, pathUtf8.size() - 1)); i > 0; --i) {
            if (pathUtf8[i] == '/' && (pathUtf8.size() - i - 1) <= 100) {
                prefixField = pathUtf8.left(i);
                nameField = pathUtf8.mid(i + 1);
                fitsUstar = true;
                break;
            }
        }
    }

    if (!fitsUstar) {
        // Emit GNU LongLink ('L') header so paths >255 bytes (or filenames >100 bytes) are never truncated
        QByteArray longLinkPayload = pathUtf8;
        longLinkPayload.append('\0');
        appendBlock(QByteArrayLiteral("././@LongLink"), {}, 'L', 0, 0, longLinkPayload);
        nameField = pathUtf8.left(100);
    }

    appendBlock(nameField, prefixField, '0', mode, mtimeUnixSec, content);
}

void TarBuilder::addFileFromDisk(const QString& archivePath, const QString& diskPath) {
    QFile f(diskPath);
    if (!f.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Cannot open file for tar: " + diskPath.toStdString());
    }
    QFileInfo fi(diskPath);
    const bool isExec = (fi.permissions() & QFileDevice::ExeOwner) != 0;
    addFile(archivePath, f.readAll(), fi.lastModified().toSecsSinceEpoch(), isExec ? 0755 : 0644);
}

QByteArray TarBuilder::finish() {
    QByteArray out = buffer_;
    out.append(1024, '\0');
    return out;
}

} // namespace hakchi::games
