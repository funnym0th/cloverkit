#include "core/ConsoleTypes.h"

#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace hakchi::core {

QString consoleTypeToSystemCode(ConsoleType type) {
    switch (type) {
        case ConsoleType::NES: return QStringLiteral("nes-usa");
        case ConsoleType::Famicom: return QStringLiteral("nes-jpn");
        case ConsoleType::SNES_EUR: return QStringLiteral("snes-eur");
        case ConsoleType::SNES_USA: return QStringLiteral("snes-usa");
        case ConsoleType::SuperFamicom: return QStringLiteral("snes-jpn");
        case ConsoleType::ShonenJump: return QStringLiteral("hvcj-jpn");
        case ConsoleType::MD_JPN: return QStringLiteral("md-jpn");
        case ConsoleType::MD_USA: return QStringLiteral("md-usa");
        case ConsoleType::MD_EUR: return QStringLiteral("md-eur");
        case ConsoleType::MD_ASIA: return QStringLiteral("md-asia");
        default: return {};
    }
}

ConsoleType systemCodeToConsoleType(const QString& code) {
    static const QMap<QString, ConsoleType> map = {
        {QStringLiteral("nes-usa"), ConsoleType::NES},
        {QStringLiteral("nes-jpn"), ConsoleType::Famicom},
        {QStringLiteral("snes-eur"), ConsoleType::SNES_EUR},
        {QStringLiteral("snes-usa"), ConsoleType::SNES_USA},
        {QStringLiteral("snes-jpn"), ConsoleType::SuperFamicom},
        {QStringLiteral("hvcj-jpn"), ConsoleType::ShonenJump},
        {QStringLiteral("md-jpn"), ConsoleType::MD_JPN},
        {QStringLiteral("md-usa"), ConsoleType::MD_USA},
        {QStringLiteral("md-eur"), ConsoleType::MD_EUR},
        {QStringLiteral("md-asia"), ConsoleType::MD_ASIA},
    };
    return map.value(code.trimmed(), ConsoleType::Unknown);
}

QString consoleTypeDisplayName(ConsoleType type) {
    switch (type) {
        case ConsoleType::NES: return QStringLiteral("NES Classic (USA/EUR)");
        case ConsoleType::Famicom: return QStringLiteral("Famicom Mini (JPN)");
        case ConsoleType::SNES_EUR: return QStringLiteral("SNES Classic (EUR)");
        case ConsoleType::SNES_USA: return QStringLiteral("SNES Classic (USA)");
        case ConsoleType::SuperFamicom: return QStringLiteral("Super Famicom Mini (JPN)");
        case ConsoleType::ShonenJump: return QStringLiteral("Famicom Mini Shonen Jump");
        case ConsoleType::MD_JPN: return QStringLiteral("Mega Drive Mini (JPN)");
        case ConsoleType::MD_USA: return QStringLiteral("Genesis Mini (USA)");
        case ConsoleType::MD_EUR: return QStringLiteral("Mega Drive Mini (EUR)");
        case ConsoleType::MD_ASIA: return QStringLiteral("Mega Drive Mini (ASIA)");
        default: return QStringLiteral("Unknown");
    }
}

bool isNes(ConsoleType type) {
    return type == ConsoleType::NES || type == ConsoleType::Famicom || type == ConsoleType::ShonenJump;
}

bool isSnes(ConsoleType type) {
    return type == ConsoleType::SNES_EUR || type == ConsoleType::SNES_USA || type == ConsoleType::SuperFamicom;
}

bool isMd(ConsoleType type) {
    return type == ConsoleType::MD_JPN || type == ConsoleType::MD_USA
        || type == ConsoleType::MD_EUR || type == ConsoleType::MD_ASIA;
}

QString gamesSquashFsPath(ConsoleType type) {
    if (type == ConsoleType::NES || type == ConsoleType::Famicom) {
        return QStringLiteral("/var/squashfs/usr/share/games/nes/kachikachi");
    }
    if (isSnes(type) || type == ConsoleType::ShonenJump) {
        return QStringLiteral("/var/squashfs/usr/share/games");
    }
    return {};
}

QVersionNumber convertVersion(const QString& ver) {
    static const QRegularExpression re(QStringLiteral(R"((?:\d+[\.-]){2,3}(?:\d+)+)"));
    auto match = re.match(ver);
    if (match.hasMatch()) {
        QString normalized = match.captured(0).replace(QLatin1Char('-'), QLatin1Char('.'));
        return QVersionNumber::fromString(normalized);
    }
    return QVersionNumber({0, 0, 0, 0});
}

uint32_t calcKernelSize(const std::vector<uint8_t>& header) {
    if (header.size() < 44 || std::memcmp(header.data(), "ANDROID!", 8) != 0) {
        throw std::runtime_error("Invalid Android boot.img kernel header");
    }
    auto le32 = [&](size_t off) -> uint32_t {
        return static_cast<uint32_t>(header[off])
             | (static_cast<uint32_t>(header[off + 1]) << 8)
             | (static_cast<uint32_t>(header[off + 2]) << 16)
             | (static_cast<uint32_t>(header[off + 3]) << 24);
    };

    const uint32_t kernelSize = le32(8);
    const uint32_t ramdiskSize = le32(16);
    const uint32_t secondSize = le32(24);
    const uint32_t pageSize = le32(36);
    const uint32_t dtSize = le32(40);
    if (pageSize == 0) {
        throw std::runtime_error("Invalid boot.img page size (0)");
    }

    auto divRoundUp = [pageSize](uint32_t sz) -> uint64_t {
        return (static_cast<uint64_t>(sz) + pageSize - 1) / pageSize;
    };

    uint64_t pages = 1;
    pages += divRoundUp(kernelSize);
    pages += divRoundUp(ramdiskSize);
    pages += divRoundUp(secondSize);
    pages += divRoundUp(dtSize);

    const uint64_t totalBytes = pages * static_cast<uint64_t>(pageSize);
    if (totalBytes > UINT32_MAX) {
        throw std::runtime_error("boot.img kernel size overflows uint32_t");
    }
    return static_cast<uint32_t>(totalBytes);
}

void inPlaceStringEdit(std::vector<uint8_t>& buffer,
                       size_t startOffset,
                       size_t windowSize,
                       uint8_t fillByte,
                       const std::function<std::string(const std::string&)>& fn) {
    if (startOffset + windowSize > buffer.size()) {
        throw std::out_of_range("inPlaceStringEdit out of bounds");
    }
    std::string current(reinterpret_cast<const char*>(buffer.data() + startOffset), windowSize);
    while (!current.empty() && current.back() == '\0') {
        current.pop_back();
    }
    std::string updated = fn(current);
    std::fill_n(buffer.begin() + static_cast<std::ptrdiff_t>(startOffset), windowSize, fillByte);
    const size_t copyLen = std::min(updated.size(), windowSize);
    std::memcpy(buffer.data() + startOffset, updated.data(), copyLen);
}

QString escapeShellArg(const QString& arg) {
    QString escaped = arg;
    escaped.replace(QStringLiteral("'"), QStringLiteral("'\\''"));
    return QStringLiteral("'") + escaped + QStringLiteral("'");
}

QStringList splitNmcliFields(const QString& line) {
    QStringList fields;
    QString cur;
    cur.reserve(line.size());
    for (int i = 0; i < line.size(); ++i) {
        if (line[i] == QLatin1Char('\\') && i + 1 < line.size()) {
            cur.append(line[++i]);
        } else if (line[i] == QLatin1Char(':')) {
            fields.append(cur);
            cur.clear();
        } else {
            cur.append(line[i]);
        }
    }
    fields.append(cur);
    return fields;
}

} // namespace hakchi::core
