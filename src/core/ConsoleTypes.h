#pragma once

#include <QMap>
#include <QString>
#include <QVersionNumber>
#include <cstdint>
#include <functional>
#include <vector>

namespace hakchi::core {

enum class ConsoleType : uint8_t {
    NES = 0,
    Famicom = 1,
    SNES_EUR = 2,
    SNES_USA = 3,
    SuperFamicom = 4,
    ShonenJump = 5,
    MD_JPN = 6,
    MD_USA = 7,
    MD_EUR = 8,
    MD_ASIA = 9,
    Unknown = 255
};

enum class UbootType {
    Normal,
    SD
};

// Minimum versions matching hakchi.cs
inline QVersionNumber minimumBootVersion() { return QVersionNumber(1, 0, 2); }
inline QVersionNumber minimumKernelVersion() { return QVersionNumber(3, 4, 113); }
inline QVersionNumber minimumScriptVersion() { return QVersionNumber({1, 0, 4, 118}); }

QString consoleTypeToSystemCode(ConsoleType type);
ConsoleType systemCodeToConsoleType(const QString& code);
QString consoleTypeDisplayName(ConsoleType type);

bool isNes(ConsoleType type);
bool isSnes(ConsoleType type);
bool isMd(ConsoleType type);

QString gamesSquashFsPath(ConsoleType type);

// Exact match to hakchi.ConvertVersion(string ver)
QVersionNumber convertVersion(const QString& ver);

// Exact match to Shared.CalcKernelSize(byte[] header)
uint32_t calcKernelSize(const std::vector<uint8_t>& header);

// Exact match to Shared.InPlaceStringEdit
void inPlaceStringEdit(std::vector<uint8_t>& buffer,
                       size_t startOffset,
                       size_t windowSize,
                       uint8_t fillByte,
                       const std::function<std::string(const std::string&)>& fn);

// Shell-safe single-quote escaping matching Shared.EscapeShellArgument
QString escapeShellArg(const QString& arg);

// Split an `nmcli -t` line on unescaped ':' and unescape '\:' and '\\'
QStringList splitNmcliFields(const QString& line);

} // namespace hakchi::core
