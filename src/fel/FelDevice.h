#pragma once

#include "fel/FelProtocol.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct libusb_context;
struct libusb_device_handle;

namespace hakchi::fel {

class FelDevice {
public:
    enum class Action {
        RunningCommand,
        ReadingMemory,
        WritingMemory,
    };

    using LogCallback = std::function<void(const std::string&)>;
    using ProgressCallback = std::function<void(Action, const std::string&)>;

    FelDevice();
    ~FelDevice();

    FelDevice(const FelDevice&) = delete;
    FelDevice& operator=(const FelDevice&) = delete;

    void setLogCallback(LogCallback cb) { logCb_ = std::move(cb); }

    void setFes1Bin(std::vector<uint8_t> data) { fes1Bin_ = std::move(data); }
    void setUBootBin(std::vector<uint8_t> data);

    const std::vector<uint8_t>& fes1Bin() const { return fes1Bin_; }
    const std::vector<uint8_t>& uBootBin() const { return uBootBin_; }
    int uBootCmdOffset() const { return cmdOffset_; }

    static bool deviceExists(uint16_t vid = kDefaultVid, uint16_t pid = kDefaultPid);

    bool open(uint16_t vid = kDefaultVid, uint16_t pid = kDefaultPid, bool isFel = true);
    void close();
    bool isOpen() const { return handle_ != nullptr; }

    AwFelVerifyDeviceResponse verifyDevice();
    bool initDram(bool force = false);

    void writeMemory(uint32_t address, const std::vector<uint8_t>& buffer, ProgressCallback cb = nullptr);
    std::vector<uint8_t> readMemory(uint32_t address, uint32_t length, ProgressCallback cb = nullptr);

    std::vector<uint8_t> readFlash(uint32_t address, uint32_t length, ProgressCallback cb = nullptr);
    void writeFlash(uint32_t address, const std::vector<uint8_t>& buffer, ProgressCallback cb = nullptr);

    void exec(uint32_t address);
    void runUbootCmd(const std::string& command, bool noreturn = false, ProgressCallback cb = nullptr);

    // Burn mode USB Mass Storage handshakes (matching FelLib)
    bool usbUpdateProbe();
    bool usbUpdateExit();
    bool usbUpdateEnterFel();

private:
    void log(const std::string& msg) const;
    bool openFel(uint8_t inEp, uint8_t outEp);
    bool openBurn(uint8_t inEp, uint8_t outEp);

    void writeToUsb(const uint8_t* data, size_t len);
    std::vector<uint8_t> readFromUsb(size_t len);

    void felWrite(const uint8_t* data, size_t len);
    std::vector<uint8_t> felRead(uint32_t len);
    void felRequest(FelRequestType cmd);
    void felRequest(FelRequestType cmd, uint32_t address, uint32_t length);

    std::string sendBurnHandshake(uint8_t op);

    libusb_context* ctx_ = nullptr;
    libusb_device_handle* handle_ = nullptr;
    bool interfaceClaimed_ = false;

    uint16_t vid_ = kDefaultVid;
    uint16_t pid_ = kDefaultPid;
    uint8_t epIn_ = 0;
    uint8_t epOut_ = 0;
    bool isFel_ = true;
    bool dramInitDone_ = false;

    std::vector<uint8_t> fes1Bin_;
    std::vector<uint8_t> uBootBin_;
    int cmdOffset_ = -1;

    LogCallback logCb_;
};

} // namespace hakchi::fel
