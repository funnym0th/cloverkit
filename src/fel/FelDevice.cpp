#include "fel/FelDevice.h"

#include <libusb-1.0/libusb.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <sstream>
#include <iomanip>
#include <thread>

namespace hakchi::fel {

FelDevice::FelDevice() {
    libusb_init(&ctx_);
}

FelDevice::~FelDevice() {
    close();
    if (ctx_) {
        libusb_exit(ctx_);
        ctx_ = nullptr;
    }
}

void FelDevice::log(const std::string& msg) const {
    if (logCb_) {
        logCb_(msg);
    }
}

void FelDevice::setUBootBin(std::vector<uint8_t> data) {
    uBootBin_ = std::move(data);
    cmdOffset_ = -1;
    const std::string prefix = "bootcmd=";
    if (uBootBin_.size() >= prefix.size()) {
        for (size_t i = 0; i <= uBootBin_.size() - prefix.size(); ++i) {
            if (std::memcmp(uBootBin_.data() + i, prefix.data(), prefix.size()) == 0) {
                cmdOffset_ = static_cast<int>(i + prefix.size());
                break;
            }
        }
    }
}

bool FelDevice::deviceExists(uint16_t vid, uint16_t pid) {
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) {
        return false;
    }

    bool found = false;
    libusb_device** list = nullptr;
    ssize_t count = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(list[i], &desc) == 0) {
            if (desc.idVendor == vid && desc.idProduct == pid) {
                found = true;
                break;
            }
        }
    }
    if (list) {
        libusb_free_device_list(list, 1);
    }
    libusb_exit(ctx);
    return found;
}

bool FelDevice::open(uint16_t vid, uint16_t pid, bool isFel) {
    vid_ = vid;
    pid_ = pid;
    close();

    if (!ctx_) {
        if (libusb_init(&ctx_) != 0) {
            log("Failed to initialize libusb");
            return false;
        }
    }

    handle_ = libusb_open_device_with_vid_pid(ctx_, vid, pid);
    if (!handle_) {
        return false;
    }

    // Detach kernel driver if one is attached to interface 0
    if (libusb_kernel_driver_active(handle_, 0) == 1) {
        libusb_detach_kernel_driver(handle_, 0);
    }

    // Select configuration 1 if needed, then claim interface 0
    int currentConfig = 0;
    if (libusb_get_configuration(handle_, &currentConfig) == 0 && currentConfig != 1) {
        libusb_set_configuration(handle_, 1);
    }

    int claimErr = libusb_claim_interface(handle_, 0);
    if (claimErr != 0) {
        log(std::string("Failed to claim USB interface 0: ") + libusb_strerror(static_cast<libusb_error>(claimErr)));
        close();
        return false;
    }
    interfaceClaimed_ = true;

    // Discover IN and OUT endpoints on active configuration
    uint8_t inEp = 0;
    uint8_t outEp = 0;
    libusb_device* dev = libusb_get_device(handle_);
    libusb_config_descriptor* config = nullptr;
    if (libusb_get_active_config_descriptor(dev, &config) == 0 && config) {
        for (uint8_t i = 0; i < config->bNumInterfaces; ++i) {
            const libusb_interface& iface = config->interface[i];
            for (int a = 0; a < iface.num_altsetting; ++a) {
                const libusb_interface_descriptor& alt = iface.altsetting[a];
                for (uint8_t e = 0; e < alt.bNumEndpoints; ++e) {
                    const uint8_t addr = alt.endpoint[e].bEndpointAddress;
                    if ((addr & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_IN) {
                        inEp = addr;
                    } else {
                        outEp = addr;
                    }
                }
            }
        }
        libusb_free_config_descriptor(config);
    }

    isFel_ = isFel;
    bool ok = isFel ? openFel(inEp, outEp) : openBurn(inEp, outEp);
    if (!ok) {
        close();
    }
    return ok;
}

bool FelDevice::openFel(uint8_t inEp, uint8_t outEp) {
    if (inEp != kFelEpIn || outEp != kFelEpOut) {
        log("Incorrect FEL device/mode endpoints");
        return false;
    }
    epIn_ = inEp;
    epOut_ = outEp;

    try {
        auto info = verifyDevice();
        if (info.board != kExpectedBoardId) {
            std::ostringstream oss;
            oss << "Invalid board ID: 0x" << std::hex << info.board;
            log(oss.str());
            return false;
        }
    } catch (const std::exception& ex) {
        log(std::string("FEL verifyDevice failed: ") + ex.what());
        return false;
    }
    return true;
}

bool FelDevice::openBurn(uint8_t inEp, uint8_t outEp) {
    if (inEp != kBurnEpIn || outEp != kBurnEpOut) {
        log("Device not in burn mode");
        return false;
    }
    epIn_ = inEp;
    epOut_ = outEp;
    return true;
}

void FelDevice::close() {
    if (handle_) {
        if (interfaceClaimed_) {
            libusb_release_interface(handle_, 0);
            interfaceClaimed_ = false;
        }
        libusb_close(handle_);
        handle_ = nullptr;
    }
    epIn_ = 0;
    epOut_ = 0;
}

void FelDevice::writeToUsb(const uint8_t* data, size_t len) {
    if (!handle_) {
        throw FelException("USB device not open");
    }
    size_t pos = 0;
    while (pos < len) {
        int transferred = 0;
        int chunk = static_cast<int>(std::min<size_t>(len - pos, kMaxBulkSize));
        int rc = libusb_bulk_transfer(
            handle_, epOut_,
            const_cast<uint8_t*>(data + pos),
            chunk, &transferred, kWriteTimeoutMs);
        if (rc != 0 || transferred <= 0) {
            throw FelException(std::string("USB write error: ") + libusb_strerror(static_cast<libusb_error>(rc)));
        }
        pos += static_cast<size_t>(transferred);
    }
}

std::vector<uint8_t> FelDevice::readFromUsb(size_t len) {
    if (!handle_) {
        throw FelException("USB device not open");
    }
    std::vector<uint8_t> result(len);
    size_t pos = 0;
    while (pos < len) {
        int transferred = 0;
        int chunk = static_cast<int>(std::min<size_t>(len - pos, kMaxBulkSize));
        int rc = libusb_bulk_transfer(
            handle_, epIn_,
            result.data() + pos,
            chunk, &transferred, kReadTimeoutMs);
        if (rc != 0 || transferred <= 0) {
            throw FelException(rc != 0
                ? (std::string("USB read error: ") + libusb_strerror(static_cast<libusb_error>(rc)))
                : std::string("USB read error: zero-length transfer"));
        }
        pos += static_cast<size_t>(transferred);
    }
    return result;
}

void FelDevice::felWrite(const uint8_t* data, size_t len) {
    if (!isFel_) {
        throw FelException("Not operating in FEL mode");
    }
    AwUsbRequest req;
    req.cmd = AwUsbRequest::Type::Write;
    req.len = static_cast<uint32_t>(len);
    auto reqBytes = req.serialize();
    writeToUsb(reqBytes.data(), reqBytes.size());
    writeToUsb(data, len);

    auto respBytes = readFromUsb(13);
    auto resp = AwUsbResponse::parse(respBytes.data(), respBytes.size());
    if (resp.cswStatus != 0) {
        throw FelException("FEL write error (non-zero CSW status)");
    }
}

std::vector<uint8_t> FelDevice::felRead(uint32_t len) {
    if (!isFel_) {
        throw FelException("Not operating in FEL mode");
    }
    AwUsbRequest req;
    req.cmd = AwUsbRequest::Type::Read;
    req.len = len;
    auto reqBytes = req.serialize();
    writeToUsb(reqBytes.data(), reqBytes.size());

    auto result = readFromUsb(len);
    auto respBytes = readFromUsb(13);
    auto resp = AwUsbResponse::parse(respBytes.data(), respBytes.size());
    if (resp.cswStatus != 0) {
        throw FelException("FEL read error (non-zero CSW status)");
    }
    return result;
}

void FelDevice::felRequest(FelRequestType cmd) {
    AwFelStandardRequest req;
    req.cmd = cmd;
    auto bytes = req.serialize();
    felWrite(bytes.data(), bytes.size());
}

void FelDevice::felRequest(FelRequestType cmd, uint32_t address, uint32_t length) {
    AwFelMessage req;
    req.cmd = cmd;
    req.address = address;
    req.len = length;
    auto bytes = req.serialize();
    felWrite(bytes.data(), bytes.size());
}

AwFelVerifyDeviceResponse FelDevice::verifyDevice() {
    felRequest(FelRequestType::VerifyDevice);
    std::vector<uint8_t> resp;
    try {
        resp = felRead(32);
    } catch (...) {
        resp.assign(32, 0);
    }
    auto statusBytes = felRead(8);
    (void)AwFelStatusResponse::parse(statusBytes.data(), statusBytes.size());
    return AwFelVerifyDeviceResponse::parse(resp.data(), resp.size());
}

void FelDevice::writeMemory(uint32_t address, const std::vector<uint8_t>& buffer, ProgressCallback cb) {
    if (address >= kDramBase) {
        initDram();
    }

    // Pad to 4-byte boundary (matching FelLib)
    std::vector<uint8_t> padded = buffer;
    uint32_t alignedLen = (static_cast<uint32_t>(padded.size()) + 3u) & ~3u;
    if (padded.size() != alignedLen) {
        padded.resize(alignedLen, 0);
    }

    size_t pos = 0;
    while (pos < padded.size()) {
        if (cb) {
            cb(Action::WritingMemory, {});
        }
        uint32_t chunkLen = static_cast<uint32_t>(std::min<size_t>(padded.size() - pos, kMaxBulkSize));
        felRequest(FelRequestType::Download, address + static_cast<uint32_t>(pos), chunkLen);
        felWrite(padded.data() + pos, chunkLen);
        auto statusBytes = felRead(8);
        auto status = AwFelStatusResponse::parse(statusBytes.data(), statusBytes.size());
        if (status.state != 0) {
            throw FelException("FEL write memory error");
        }
        pos += chunkLen;
    }
}

std::vector<uint8_t> FelDevice::readMemory(uint32_t address, uint32_t length, ProgressCallback cb) {
    if (address >= kDramBase) {
        initDram();
    }

    length = (length + 3u) & ~3u;
    std::vector<uint8_t> result;
    result.reserve(length);

    while (length > 0) {
        if (cb) {
            cb(Action::ReadingMemory, {});
        }
        uint32_t chunkLen = std::min<uint32_t>(length, kMaxBulkSize);
        felRequest(FelRequestType::Upload, address, chunkLen);
        auto chunk = felRead(chunkLen);
        result.insert(result.end(), chunk.begin(), chunk.end());
        auto statusBytes = felRead(8);
        auto status = AwFelStatusResponse::parse(statusBytes.data(), statusBytes.size());
        if (status.state != 0) {
            throw FelException("FEL read memory error");
        }
        length -= chunkLen;
        address += chunkLen;
    }
    return result;
}

bool FelDevice::initDram(bool force) {
    if (dramInitDone_ && !force) {
        return true;
    }

    constexpr uint32_t kTestSize = 0x80;
    if (fes1Bin_.size() < kTestSize) {
        throw FelException("Can't init DRAM: invalid fes1.bin");
    }

    const uint32_t tailAddr = kFes1BaseM + static_cast<uint32_t>(fes1Bin_.size()) - kTestSize;
    auto currentTail = readMemory(tailAddr, kTestSize);
    if (std::memcmp(currentTail.data(), fes1Bin_.data() + fes1Bin_.size() - kTestSize, kTestSize) == 0) {
        dramInitDone_ = true;
        return true;
    }

    writeMemory(kFes1BaseM, fes1Bin_);
    exec(kFes1BaseM);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    dramInitDone_ = true;
    return true;
}

void FelDevice::exec(uint32_t address) {
    felRequest(FelRequestType::Run, address, 0);
    auto statusBytes = felRead(8);
    auto status = AwFelStatusResponse::parse(statusBytes.data(), statusBytes.size());
    if (status.state != 0) {
        throw FelException("FEL exec error");
    }
}

void FelDevice::runUbootCmd(const std::string& command, bool noreturn, ProgressCallback cb) {
    if (cb) {
        cb(Action::RunningCommand, command);
    }
    if (cmdOffset_ < 0) {
        throw FelException("Invalid U-Boot binary: bootcmd= not found");
    }

    constexpr uint32_t kTestSize = 0x20;
    if (uBootBin_.size() < kTestSize) {
        throw FelException("Can't init U-Boot: invalid uboot.bin");
    }

    auto existing = readMemory(kUbootBaseM, kTestSize);
    if (std::memcmp(existing.data(), uBootBin_.data(), kTestSize) != 0) {
        writeMemory(kUbootBaseM, uBootBin_);
    }

    std::vector<uint8_t> cmdBuf(command.begin(), command.end());
    cmdBuf.push_back('\0');
    writeMemory(kUbootBaseM + static_cast<uint32_t>(cmdOffset_), cmdBuf);
    exec(kUbootBaseM);

    if (noreturn) {
        return;
    }

    close();
    for (int i = 0; i < 10; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (cb) {
            cb(Action::RunningCommand, command);
        }
    }

    int errorCount = 0;
    while (!open(vid_, pid_, true)) {
        if (++errorCount >= 10) {
            close();
            throw FelException("No answer from device after U-Boot command");
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}

std::vector<uint8_t> FelDevice::readFlash(uint32_t address, uint32_t length, ProgressCallback cb) {
    if ((address % kSectorSize) != 0) {
        throw FelException("Invalid flash address (must be sector-aligned)");
    }
    if ((length % kSectorSize) != 0) {
        throw FelException("Invalid flash length (must be sector-aligned)");
    }

    std::vector<uint8_t> result;
    result.reserve(length);
    while (length > 0) {
        uint32_t reqLen = std::min<uint32_t>(length, kTransferMaxSize);
        std::ostringstream cmd;
        cmd << "sunxi_flash phy_read "
            << std::hex << kTransferBaseM << ' '
            << (address / kSectorSize) << ' '
            << (reqLen / kSectorSize) << ';' << kFastbootCmd;
        runUbootCmd(cmd.str(), false, cb);

        auto buf = readMemory(kTransferBaseM + (address % kSectorSize), reqLen, cb);
        result.insert(result.end(), buf.begin(), buf.end());
        address += static_cast<uint32_t>(buf.size());
        length -= static_cast<uint32_t>(buf.size());
    }
    return result;
}

void FelDevice::writeFlash(uint32_t address, const std::vector<uint8_t>& buffer, ProgressCallback cb) {
    uint32_t length = static_cast<uint32_t>(buffer.size());
    if ((address % kSectorSize) != 0) {
        throw FelException("Invalid flash address (must be sector-aligned)");
    }
    if ((length % kSectorSize) != 0) {
        throw FelException("Invalid flash length (must be sector-aligned)");
    }

    uint32_t pos = 0;
    while (length > 0) {
        uint32_t wrLen = std::min<uint32_t>(length, kTransferMaxSize / 8u);
        std::vector<uint8_t> chunk(buffer.begin() + pos, buffer.begin() + pos + wrLen);
        writeMemory(kTransferBaseM, chunk, cb);

        std::ostringstream cmd;
        cmd << "sunxi_flash phy_write "
            << std::hex << kTransferBaseM << ' '
            << (address / kSectorSize) << ' '
            << (wrLen / kSectorSize) << ';' << kFastbootCmd;
        runUbootCmd(cmd.str(), false, cb);

        pos += wrLen;
        address += wrLen;
        length -= wrLen;
    }
}

std::string FelDevice::sendBurnHandshake(uint8_t op) {
    if (!handle_ || isFel_) {
        throw FelException("Not operating in burn mode");
    }

    // USB Mass Storage Bulk-Only Transport CBW (31 bytes)
    std::array<uint8_t, 31> cbw{};
    writeLe32(&cbw[0], 0x43425355u); // "USBC"
    const uint32_t tag = 0x4b485348u + op;
    writeLe32(&cbw[4], tag);
    writeLe32(&cbw[8], 32u); // dCBWDataTransferLength
    cbw[12] = 0x80;          // bmCBWFlags: IN
    cbw[13] = 0;             // bCBWLUN
    cbw[14] = 2;             // bCBWCBLength
    cbw[15] = 0xF8;
    cbw[16] = op;

    writeToUsb(cbw.data(), cbw.size());
    auto resp = readFromUsb(32);
    auto csw = readFromUsb(13);

    if (readLe32(&csw[0]) != 0x53425355u) return {}; // "USBS"
    if (readLe32(&csw[4]) != tag) return {};
    if (csw[12] != 0) return {};

    auto endIt = std::find(resp.begin(), resp.end(), 0);
    return std::string(resp.begin(), endIt);
}

bool FelDevice::usbUpdateProbe() {
    return sendBurnHandshake(0) == "usb_update_probe_ok";
}

bool FelDevice::usbUpdateExit() {
    return sendBurnHandshake(1) == "usb_update_exit";
}

bool FelDevice::usbUpdateEnterFel() {
    return sendBurnHandshake(2) == "usb_update_efex";
}

} // namespace hakchi::fel
