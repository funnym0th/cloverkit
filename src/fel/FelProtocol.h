#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace hakchi::fel {

// Exact constants from TeamShinkansen/FelLib (Fel.cs)
inline constexpr uint16_t kDefaultVid = 0x1F3A;
inline constexpr uint16_t kDefaultPid = 0xEFE8;
inline constexpr uint32_t kExpectedBoardId = 0x00166700;

inline constexpr uint8_t kFelEpIn = 0x82;
inline constexpr uint8_t kFelEpOut = 0x01;
inline constexpr uint8_t kBurnEpIn = 0x81;
inline constexpr uint8_t kBurnEpOut = 0x02;

inline constexpr int kReadTimeoutMs = 1000;
inline constexpr int kWriteTimeoutMs = 1000;
inline constexpr uint32_t kMaxBulkSize = 0x10000;

inline constexpr uint32_t kFes1BaseM = 0x00002000u;
inline constexpr uint32_t kDramBase = 0x40000000u;
inline constexpr uint32_t kUbootBaseM = kDramBase + 0x07000000u;
inline constexpr uint32_t kUbootBaseF = 0x00100000u;
inline constexpr uint32_t kSectorSize = 0x00020000u;
inline constexpr uint32_t kUbootMaxSizeF = kSectorSize * 0x10u;
inline constexpr uint32_t kKernelBaseF = kSectorSize * 0x30u;
inline constexpr uint32_t kKernelMaxSize = kSectorSize * 0x20u;
inline constexpr uint32_t kTransferBaseM = kDramBase + 0x07400000u;
inline constexpr uint32_t kTransferMaxSize = kSectorSize * 0x100u;
inline constexpr const char* kFastbootCmd = "efex_test";

class FelException : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class FelParseException : public FelException {
public:
    explicit FelParseException(const std::string& msg = "Failed to parse FEL packet")
        : FelException(msg) {}
};

// Little-endian helpers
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

// AWUSBRequest (32 bytes, magic "AWUC")
struct AwUsbRequest {
    enum class Type : uint8_t {
        Read = 0x11,
        Write = 0x12,
    };

    uint32_t tag = 0;
    uint32_t len = 0;
    Type cmd = Type::Read;
    uint8_t cmdLen = 0x0C;

    std::array<uint8_t, 32> serialize() const {
        std::array<uint8_t, 32> data{};
        data[0] = 'A';
        data[1] = 'W';
        data[2] = 'U';
        data[3] = 'C';
        writeLe32(&data[4], tag);
        writeLe32(&data[8], len);
        data[12] = 0;
        data[13] = 0;
        data[14] = 0;
        data[15] = cmdLen;
        data[16] = static_cast<uint8_t>(cmd);
        data[17] = 0;
        writeLe32(&data[18], len);
        return data;
    }

    static AwUsbRequest parse(const uint8_t* data, size_t size) {
        if (size < 32 || data[0] != 'A' || data[1] != 'W' || data[2] != 'U' || data[3] != 'C') {
            throw FelParseException("Invalid AWUC header");
        }
        AwUsbRequest req;
        req.tag = readLe32(&data[4]);
        req.len = readLe32(&data[8]);
        req.cmdLen = data[15];
        req.cmd = static_cast<Type>(data[16]);
        return req;
    }
};

// AWUSBResponse (13 bytes, magic "AWUS")
struct AwUsbResponse {
    uint32_t tag = 0;
    uint32_t residue = 0;
    uint8_t cswStatus = 0;

    std::array<uint8_t, 13> serialize() const {
        std::array<uint8_t, 13> data{};
        data[0] = 'A';
        data[1] = 'W';
        data[2] = 'U';
        data[3] = 'S';
        writeLe32(&data[4], tag);
        writeLe32(&data[8], residue);
        data[12] = cswStatus;
        return data;
    }

    static AwUsbResponse parse(const uint8_t* data, size_t size) {
        if (size < 13 || data[0] != 'A' || data[1] != 'W' || data[2] != 'U' || data[3] != 'S') {
            throw FelParseException("Invalid AWUS header");
        }
        AwUsbResponse resp;
        resp.tag = readLe32(&data[4]);
        resp.residue = readLe32(&data[8]);
        resp.cswStatus = data[12];
        return resp;
    }
};

// AWFELStandardRequest (16 bytes)
enum class FelRequestType : uint16_t {
    VerifyDevice = 0x0001,
    SwitchRole = 0x0002,
    IsReady = 0x0003,
    GetCmdSetVer = 0x0004,
    Disconnect = 0x0010,
    Download = 0x0101,
    Run = 0x0102,
    Upload = 0x0103,
};

struct AwFelStandardRequest {
    FelRequestType cmd = FelRequestType::VerifyDevice;
    uint16_t tag = 0;

    std::array<uint8_t, 16> serialize() const {
        std::array<uint8_t, 16> data{};
        writeLe16(&data[0], static_cast<uint16_t>(cmd));
        writeLe16(&data[2], tag);
        return data;
    }
};

// AWFELMessage (16 bytes)
struct AwFelMessage {
    FelRequestType cmd = FelRequestType::Download;
    uint16_t tag = 0;
    uint32_t address = 0;
    uint32_t len = 0;
    uint32_t flags = 0;

    std::array<uint8_t, 16> serialize() const {
        std::array<uint8_t, 16> data{};
        writeLe16(&data[0], static_cast<uint16_t>(cmd));
        writeLe16(&data[2], tag);
        writeLe32(&data[4], address);
        writeLe32(&data[8], len);
        writeLe32(&data[12], flags);
        return data;
    }
};

// AWFELStatusResponse (8 bytes)
struct AwFelStatusResponse {
    uint16_t mark = 0xFFFF;
    uint16_t tag = 0;
    uint8_t state = 0;

    static AwFelStatusResponse parse(const uint8_t* data, size_t size) {
        if (size < 8) {
            throw FelParseException("Short AWFELStatusResponse");
        }
        AwFelStatusResponse r;
        r.mark = readLe16(&data[0]);
        r.tag = readLe16(&data[2]);
        r.state = data[4];
        return r;
    }
};

// AWFELVerifyDeviceResponse (32 bytes, magic "AWUSBFEX")
struct AwFelVerifyDeviceResponse {
    uint32_t board = 0;
    uint32_t fw = 0;
    uint16_t mode = 0;
    uint8_t dataFlag = 0;
    uint8_t dataLength = 0;
    uint32_t dataStartAddress = 0;

    static AwFelVerifyDeviceResponse parse(const uint8_t* data, size_t size) {
        if (size < 32 || std::memcmp(data, "AWUSBFEX", 8) != 0) {
            throw FelParseException("Invalid AWUSBFEX header");
        }
        AwFelVerifyDeviceResponse r;
        r.board = readLe32(&data[8]);
        r.fw = readLe32(&data[12]);
        r.mode = readLe16(&data[16]);
        r.dataFlag = data[18];
        r.dataLength = data[19];
        r.dataStartAddress = readLe32(&data[20]);
        return r;
    }
};

} // namespace hakchi::fel
