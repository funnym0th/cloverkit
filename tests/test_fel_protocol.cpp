#include "core/ConsoleTypes.h"
#include "core/HakchiAssets.h"
#include "fel/FelDevice.h"
#include "fel/FelProtocol.h"

#include <QtTest/QtTest>

using namespace hakchi::fel;
using namespace hakchi::core;

class TestFelProtocol : public QObject {
    Q_OBJECT

private slots:
    void testAwUsbRequestRoundTrip() {
        AwUsbRequest req;
        req.tag = 0x11223344u;
        req.len = 0x00010000u;
        req.cmd = AwUsbRequest::Type::Write;

        auto bytes = req.serialize();
        QCOMPARE(bytes.size(), static_cast<size_t>(32));
        QCOMPARE(bytes[0], static_cast<uint8_t>('A'));
        QCOMPARE(bytes[1], static_cast<uint8_t>('W'));
        QCOMPARE(bytes[2], static_cast<uint8_t>('U'));
        QCOMPARE(bytes[3], static_cast<uint8_t>('C'));
        QCOMPARE(bytes[15], static_cast<uint8_t>(0x0C));
        QCOMPARE(bytes[16], static_cast<uint8_t>(0x12));
        QCOMPARE(readLe32(&bytes[18]), 0x00010000u);

        auto parsed = AwUsbRequest::parse(bytes.data(), bytes.size());
        QCOMPARE(parsed.tag, req.tag);
        QCOMPARE(parsed.len, req.len);
        QCOMPARE(parsed.cmd, req.cmd);
    }

    void testAwUsbResponseRoundTrip() {
        AwUsbResponse resp;
        resp.tag = 0xAABBCCDDu;
        resp.residue = 42u;
        resp.cswStatus = 0;

        auto bytes = resp.serialize();
        QCOMPARE(bytes.size(), static_cast<size_t>(13));
        auto parsed = AwUsbResponse::parse(bytes.data(), bytes.size());
        QCOMPARE(parsed.tag, resp.tag);
        QCOMPARE(parsed.residue, resp.residue);
        QCOMPARE(parsed.cswStatus, static_cast<uint8_t>(0));
    }

    void testAwFelVerifyDevice() {
        std::array<uint8_t, 32> raw{};
        std::memcpy(raw.data(), "AWUSBFEX", 8);
        writeLe32(&raw[8], kExpectedBoardId);
        writeLe32(&raw[12], 0x00000001u);
        writeLe16(&raw[16], 0x0001u);

        auto parsed = AwFelVerifyDeviceResponse::parse(raw.data(), raw.size());
        QCOMPARE(parsed.board, kExpectedBoardId);
        QCOMPARE(parsed.fw, 1u);
        QCOMPARE(parsed.mode, static_cast<uint16_t>(1));
    }

    void testUbootCmdOffsetAndSdPatch() {
        const char rawUboot[] = "xxxxbootcmd=run something\0tail1234ABCD";
        std::vector<uint8_t> bin(rawUboot, rawUboot + sizeof(rawUboot) - 1);

        FelDevice dev;
        dev.setUBootBin(bin);
        QCOMPARE(dev.uBootCmdOffset(), 12); // "xxxxbootcmd=" -> offset 12

        HakchiAssets::applySdUbootPatch(bin);
        std::string tail(bin.end() - 8, bin.end());
        QCOMPARE(QString::fromStdString(tail), QStringLiteral("ABCD1234"));
    }

    void testCalcKernelSizeAndCmdlineEdit() {
        std::vector<uint8_t> hdr(1024, 0);
        std::memcpy(hdr.data(), "ANDROID!", 8);
        writeLe32(&hdr[8], 4096);   // kernel_size (2 pages @ 2048)
        writeLe32(&hdr[16], 2049);  // ramdisk_size (2 pages @ 2048)
        writeLe32(&hdr[24], 0);     // second_size
        writeLe32(&hdr[36], 2048);  // page_size
        writeLe32(&hdr[40], 0);     // dt_size

        // 1 header page + 2 kernel + 2 ramdisk = 5 * 2048 = 10240
        QCOMPARE(calcKernelSize(hdr), 10240u);

        const std::string cmdline = "console=ttyS0 hakchi-shell";
        std::memcpy(hdr.data() + 64, cmdline.data(), cmdline.size());
        inPlaceStringEdit(hdr, 64, 512, 0, [](const std::string& s) {
            return s + " hakchi-clovershell";
        });
        QCOMPARE(QString::fromLatin1(reinterpret_cast<const char*>(hdr.data() + 64)),
                 QStringLiteral("console=ttyS0 hakchi-shell hakchi-clovershell"));
    }

    void testCalcKernelSizeOverflowRejected() {
        // 1. kernelSize = 0xFFFFFFFF would wrap `kernelSize + pageSize - 1` in uint32_t
        std::vector<uint8_t> hdr(64, 0);
        std::memcpy(hdr.data(), "ANDROID!", 8);
        writeLe32(&hdr[8], 0xFFFFFFFFu); // kernel_size
        writeLe32(&hdr[16], 0);
        writeLe32(&hdr[24], 0);
        writeLe32(&hdr[36], 2048);       // page_size
        writeLe32(&hdr[40], 0);
        bool threw1 = false;
        try {
            (void)calcKernelSize(hdr);
        } catch (const std::runtime_error&) {
            threw1 = true;
        }
        QVERIFY(threw1);

        // 2. Sum of sections overflowing uint32_t total bytes
        writeLe32(&hdr[8], 0x80000000u);
        writeLe32(&hdr[16], 0x80000000u);
        bool threw2 = false;
        try {
            (void)calcKernelSize(hdr);
        } catch (const std::runtime_error&) {
            threw2 = true;
        }
        QVERIFY(threw2);
    }
};

QTEST_MAIN(TestFelProtocol)
#include "test_fel_protocol.moc"
