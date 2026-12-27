#pragma once

#include <QByteArray>
#include <QString>
#include <cstdint>
#include <optional>

namespace hakchi::games {

struct SfromHeader2Data {
    uint8_t fps = 60;
    uint32_t romSize = 0;
    uint16_t presetId = 0;
    uint8_t maxControllers = 2;
    uint8_t volume = 0x5A;
    uint8_t romType = 0x14; // 0x14 = LoROM, 0x15 = HiROM
    uint8_t chip = 0;       // Extra byte / expansion chip
    uint32_t header2Offset = 0;
};

class SfromHeader {
public:
    static constexpr uint32_t kHeader1Size = 48;
    static constexpr uint32_t kHeader2Size = 48;

    static std::optional<SfromHeader2Data> readFromBytes(const QByteArray& sfromBytes,
                                                         QString* errorOut = nullptr);
    static bool writeToBytes(QByteArray& sfromBytes,
                             const SfromHeader2Data& data,
                             QString* errorOut = nullptr);

    static std::optional<SfromHeader2Data> readFromFile(const QString& sfromPath,
                                                        QString* errorOut = nullptr);
    static bool writeToFile(const QString& sfromPath,
                            const SfromHeader2Data& data,
                            QString* errorOut = nullptr);
};

} // namespace hakchi::games
