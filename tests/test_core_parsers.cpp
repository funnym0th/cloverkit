#include "core/ConsoleTypes.h"
#include "core/HakchiAssets.h"
#include "core/HakchiManager.h"
#include "core/NandInfo.h"
#include "core/TaskRunner.h"
#include "games/TarBuilder.h"
#include "shell/SshShell.h"
#include "tasks/ControllerBridge.h"
#include "tasks/KernelTasks.h"

#include <QThread>
#include <QtTest/QtTest>
#include <atomic>
#include <cstring>

using namespace hakchi::core;
using namespace hakchi::games;
using namespace hakchi::shell;

class TestCoreParsers : public QObject {
    Q_OBJECT

private slots:
    void testConsoleTypeMappings() {
        QCOMPARE(consoleTypeToSystemCode(ConsoleType::SNES_USA), QStringLiteral("snes-usa"));
        QCOMPARE(systemCodeToConsoleType(QStringLiteral("snes-eur")), ConsoleType::SNES_EUR);
        QCOMPARE(systemCodeToConsoleType(QStringLiteral("nes-usa")), ConsoleType::NES);
        QVERIFY(isSnes(ConsoleType::SuperFamicom));
        QVERIFY(isNes(ConsoleType::Famicom));
        QVERIFY(!isMd(ConsoleType::SNES_USA));
    }

    void testGamesSquashFsPathUsesReadOnlySquashFs() {
        // Must point to read-only /var/squashfs/... sources, never bare /usr/share/games bind-mount targets
        QCOMPARE(gamesSquashFsPath(ConsoleType::NES),
                 QStringLiteral("/var/squashfs/usr/share/games/nes/kachikachi"));
        QCOMPARE(gamesSquashFsPath(ConsoleType::Famicom),
                 QStringLiteral("/var/squashfs/usr/share/games/nes/kachikachi"));
        QCOMPARE(gamesSquashFsPath(ConsoleType::SNES_USA),
                 QStringLiteral("/var/squashfs/usr/share/games"));
        QCOMPARE(gamesSquashFsPath(ConsoleType::SNES_EUR),
                 QStringLiteral("/var/squashfs/usr/share/games"));
        QCOMPARE(gamesSquashFsPath(ConsoleType::SuperFamicom),
                 QStringLiteral("/var/squashfs/usr/share/games"));
        QCOMPARE(gamesSquashFsPath(ConsoleType::ShonenJump),
                 QStringLiteral("/var/squashfs/usr/share/games"));
        QVERIFY(gamesSquashFsPath(ConsoleType::MD_JPN).isEmpty());
        QVERIFY(gamesSquashFsPath(ConsoleType::MD_USA).isEmpty());
        QVERIFY(gamesSquashFsPath(ConsoleType::MD_EUR).isEmpty());
        QVERIFY(gamesSquashFsPath(ConsoleType::MD_ASIA).isEmpty());
        QVERIFY(gamesSquashFsPath(ConsoleType::Unknown).isEmpty());
    }

    void testVersionParsing() {
        QCOMPARE(convertVersion(QStringLiteral("v1.0.4-126")), QVersionNumber({1, 0, 4, 126}));
        QCOMPARE(convertVersion(QStringLiteral("3.4.113-madmonkey")), QVersionNumber(3, 4, 113));
        QVERIFY(convertVersion(QStringLiteral("v1.0.4-126")) >= minimumScriptVersion());
        QVERIFY(convertVersion(QStringLiteral("3.4.112-00")) < minimumKernelVersion());
    }

    void testNandInfoParse() {
        const QString partOut = QStringLiteral(
            "mbr:mbr:32\n"
            "nanda:bootloader:16384\n"
            "nandb:rootfs:614400\n"
            "nandc:data:409600\n");
        const QString nandOut = QStringLiteral("4096 64 2048");

        NandInfo info = NandInfo::parse(partOut, nandOut);
        QCOMPARE(info.nandPageSize, 4096);
        QCOMPARE(info.nandPagesPerBlock, 64);
        QCOMPARE(info.nandBlockCount, 2048);
        QCOMPARE(info.nandSize, 536870912LL);
        QVERIFY(info.rootfsPartition().has_value());
        QCOMPARE(info.rootfsPartition()->device, QStringLiteral("nandb"));
        QVERIFY(info.dataPartition().has_value());
        QCOMPARE(info.dataPartition()->device, QStringLiteral("nandc"));
    }

    void testTarExtraction() {
        // Construct a minimal 1024-byte POSIX tar containing var/version
        std::vector<uint8_t> tar(1536, 0);
        const char* name = "var/version";
        const char* payload = "bootVersion=\"1.0.2\"\nkernelVersion=\"3.4.113\"\nhakchiVersion=\"v1.0.4-126\"\n";
        const size_t payloadLen = std::strlen(payload);

        std::memcpy(tar.data(), name, std::strlen(name));
        QByteArray octalSize = QByteArray::number(static_cast<qulonglong>(payloadLen), 8).rightJustified(11, '0');
        std::memcpy(tar.data() + 124, octalSize.constData(), 11);
        std::memcpy(tar.data() + 512, payload, payloadLen);

        auto extracted = HakchiAssets::extractFromTar(tar, QStringLiteral("var/version"));
        QCOMPARE(QString::fromUtf8(reinterpret_cast<const char*>(extracted.data()), static_cast<qsizetype>(extracted.size())),
                 QString::fromLatin1(payload));
    }

    void testTarLongLinkAndBounds() {
        // 1. Path > 255 bytes must round-trip via GNU LongLink without truncation
        const QString longDir = QString(170, QLatin1Char('a')) + QLatin1Char('/') + QString(120, QLatin1Char('b'));
        const QString longPath = longDir + QLatin1Char('/') + QString(110, QLatin1Char('c')) + QStringLiteral(".rom");
        QVERIFY(longPath.toUtf8().size() > 255);

        TarBuilder tb;
        const QByteArray expected("long-link-payload-data");
        tb.addFile(longPath, expected, 1700000000);
        const QByteArray tarBytes = tb.finish();
        std::vector<uint8_t> vec(tarBytes.begin(), tarBytes.end());

        auto extracted = HakchiAssets::extractFromTar(vec, longPath);
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(extracted.data()), static_cast<qsizetype>(extracted.size())),
                 expected);

        // 2. Empty path rejected
        bool threwEmpty = false;
        try {
            tb.addFile(QStringLiteral("/"), expected, 1700000000);
        } catch (const std::invalid_argument&) {
            threwEmpty = true;
        }
        QVERIFY(threwEmpty);

        // 3. Truncated / huge octal size rejected cleanly
        std::vector<uint8_t> badTar(1024, 0);
        std::memcpy(badTar.data(), "test.bin", 8);
        std::memcpy(badTar.data() + 124, "77777777777", 11);
        bool threwBad = false;
        try {
            (void)HakchiAssets::extractFromTar(badTar, QStringLiteral("test.bin"));
        } catch (const std::runtime_error&) {
            threwBad = true;
        }
        QVERIFY(threwBad);
    }

    void testRemoteConfigEscapingRoundTrip() {
        QMap<QString, QString> cfg;
        cfg.insert(QStringLiteral("reset_combo"), QStringLiteral("0x000c"));
        cfg.insert(QStringLiteral("custom_args"), QStringLiteral("--title 'Mario's $(id) `uname`'"));
        cfg.insert(QStringLiteral("edge_quotes"), QStringLiteral("'leading and trailing'"));
        cfg.insert(QStringLiteral("bad;rm -rf /"), QStringLiteral("ignored"));

        const QByteArray serialized = HakchiManager::serializeRemoteConfig(cfg);
        const QString text = QString::fromUtf8(serialized);

        // Invalid shell identifier key must be stripped, and single quotes must use '\'' POSIX escaping
        QVERIFY(!text.contains(QStringLiteral("bad;rm")));
        QVERIFY(!text.contains(QStringLiteral("\\'Mario")));
        QVERIFY(text.contains(QStringLiteral("'\\''")));

        const auto parsed = HakchiManager::parseRemoteConfig(text);
        QCOMPARE(parsed.value(QStringLiteral("reset_combo")), QStringLiteral("0x000c"));
        QCOMPARE(parsed.value(QStringLiteral("custom_args")), QStringLiteral("--title 'Mario's $(id) `uname`'"));
        QCOMPARE(parsed.value(QStringLiteral("edge_quotes")), QStringLiteral("'leading and trailing'"));
        QVERIFY(!parsed.contains(QStringLiteral("bad;rm -rf /")));
    }

    void testMemoryStatsSentinelClamping() {
        MemoryStats stats;
        stats.clear();
        QCOMPARE(stats.availableForGames(ConsoleType::SNES_USA, true), -1LL);

        // Partially populated stats with -1 sentinels must clamp negative fields to 0
        stats.storageFree = 1048576;
        QCOMPARE(stats.availableForGames(ConsoleType::SNES_USA, false), 1048576LL);
        QCOMPARE(stats.availableForGames(ConsoleType::SNES_USA, true), 1048576LL);
    }

    void testSplitNmcliFields() {
        const QString line = QStringLiteral(R"(enp0s20f0u1:ethernet:connecting (getting IP):Wired\: USB\\1)");
        const QStringList parts = splitNmcliFields(line);
        QCOMPARE(parts.size(), 4);
        QCOMPARE(parts[0], QStringLiteral("enp0s20f0u1"));
        QCOMPARE(parts[1], QStringLiteral("ethernet"));
        QCOMPARE(parts[2], QStringLiteral("connecting (getting IP)"));
        QCOMPARE(parts[3], QStringLiteral("Wired: USB\\1"));
    }

    void testTaskRunnerAndSshShellSafeDestruction() {
        std::atomic<bool> workerFinished{false};
        {
            TaskRunner runner;
            runner.start(QStringLiteral("Cancelable work"), [&](TaskContext& ctx) {
                while (!ctx.isCancelled()) {
                    QThread::msleep(10);
                }
                QThread::msleep(30);
                workerFinished.store(true);
                return false;
            });
            QThread::msleep(20);
        }
        QVERIFY(workerFinished.load());

        {
            SshShell shell;
            shell.setAutoReconnect(false);
            shell.setEnabled(true);
            QVERIFY(shell.isEnabled());
        }
    }

    void testControllerBridgeParsing() {
        using namespace hakchi::tasks;
        // 1. Device list prioritization (clovercon before generic event devices, rejects invalid paths)
        const QString devOut = QStringLiteral(
            "/dev/input/event0|axp22-supplyer\n"
            "/dev/input/event1|sunxi-ths\n"
            "/dev/input/event2|gpio-keys\n"
            "/dev/input/event3|sunxi-keyboard\n"
            "/dev/input/event4|sunxi-gpadc\n"
            "/dev/input/event24|Nintendo Clovercon - controller2\n"
            "/dev/input/event25|Nintendo Clovercon - controller1\n"
            "/tmp/evil|clovercon\n");
        const auto devs = ControllerBridge::parseRemoteDevicesOutput(devOut);
        QCOMPARE(devs.size(), 3);
        QCOMPARE(devs[0].path, QStringLiteral("/dev/input/event24"));
        QCOMPARE(devs[0].player, 1);
        QCOMPARE(devs[1].path, QStringLiteral("/dev/input/event25"));
        QCOMPARE(devs[1].player, 2);
        QCOMPARE(devs[2].path, QStringLiteral("/dev/input/event4"));

        // 2. 32-bit ARM input_event streaming across split chunks
        uint8_t raw[32] = {};
        // Event 1: EV_KEY (1), BTN_A (0x130), value = 1
        raw[8] = 1; raw[9] = 0;
        raw[10] = 0x30; raw[11] = 0x01;
        raw[12] = 1;
        // Event 2: EV_ABS (3), ABS_X (0), value = -1 (0xFFFFFFFF)
        raw[16 + 8] = 3; raw[16 + 9] = 0;
        raw[16 + 10] = 0; raw[16 + 11] = 0;
        raw[16 + 12] = 0xFF; raw[16 + 13] = 0xFF; raw[16 + 14] = 0xFF; raw[16 + 15] = 0xFF;

        ArmEvdevParser parser;
        std::vector<ArmInputEvent> events;
        parser.feed(reinterpret_cast<const char*>(raw), 10, events);
        QCOMPARE(events.size(), size_t(0));
        parser.feed(reinterpret_cast<const char*>(raw + 10), 12, events);
        QCOMPARE(events.size(), size_t(1));
        QCOMPARE(events[0].type, uint16_t(1));
        QCOMPARE(events[0].code, uint16_t(0x130));
        QCOMPARE(events[0].value, int32_t(1));
        parser.feed(reinterpret_cast<const char*>(raw + 22), 10, events);
        QCOMPARE(events.size(), size_t(2));
        QCOMPARE(events[1].type, uint16_t(3));
        QCOMPARE(events[1].code, uint16_t(0));
        QCOMPARE(events[1].value, int32_t(-1));

        // 3. Axis normalization (signed -1..1 vs unsigned 0..255 auto-detect)
        bool isUnsigned = false;
        QCOMPARE(ControllerBridge::normalizeAxisValue(-1, isUnsigned), int32_t(-1));
        QCOMPARE(ControllerBridge::normalizeAxisValue(0, isUnsigned), int32_t(0));
        QVERIFY(!isUnsigned);
        QCOMPARE(ControllerBridge::normalizeAxisValue(255, isUnsigned), int32_t(1));
        QVERIFY(isUnsigned);
        QCOMPARE(ControllerBridge::normalizeAxisValue(127, isUnsigned), int32_t(0));
        QCOMPARE(ControllerBridge::normalizeAxisValue(0, isUnsigned), int32_t(-1));

        // 4. Clovercon D-pad (BTN_TRIGGER_HAPPY1..4) and face-button positional swap
        QCOMPARE(ControllerBridge::mapTriggerHappyToDpad(0x2c0), uint16_t(0x222)); // LEFT -> BTN_DPAD_LEFT
        QCOMPARE(ControllerBridge::mapTriggerHappyToDpad(0x2c1), uint16_t(0x223)); // RIGHT -> BTN_DPAD_RIGHT
        QCOMPARE(ControllerBridge::mapTriggerHappyToDpad(0x2c2), uint16_t(0x220)); // UP -> BTN_DPAD_UP
        QCOMPARE(ControllerBridge::mapTriggerHappyToDpad(0x2c3), uint16_t(0x221)); // DOWN -> BTN_DPAD_DOWN
        QCOMPARE(ControllerBridge::mapFaceButton(0x130, true), uint16_t(0x131));   // A -> EAST
        QCOMPARE(ControllerBridge::mapFaceButton(0x131, true), uint16_t(0x130));   // B -> SOUTH
        QCOMPARE(ControllerBridge::mapFaceButton(0x133, true), uint16_t(0x133));   // X -> NORTH (unchanged)
        QCOMPARE(ControllerBridge::mapFaceButton(0x134, true), uint16_t(0x134));   // Y -> WEST (unchanged)
        QCOMPARE(ControllerBridge::mapFaceButton(0x130, false), uint16_t(0x130));

        // 5. Numeric event sorting (event10 after event2) and start() validation errors
        const QString multiOut = QStringLiteral(
            "/dev/input/event10|clovercon\n"
            "/dev/input/event2|clovercon\n"
            "/dev/input/event1|clovercon\n");
        const auto sortedDevs = ControllerBridge::parseRemoteDevicesOutput(multiOut);
        QCOMPARE(sortedDevs.size(), 3);
        QCOMPARE(sortedDevs[0].path, QStringLiteral("/dev/input/event1"));
        QCOMPARE(sortedDevs[1].path, QStringLiteral("/dev/input/event2"));
        QCOMPARE(sortedDevs[2].path, QStringLiteral("/dev/input/event10"));

        ControllerBridge bridge;
        QString err;
        QVERIFY(!bridge.start(QString(), 22, sortedDevs, false, true, nullptr, &err));
        QCOMPARE(err, QStringLiteral("Console is not connected."));
        err.clear();
        QVERIFY(!bridge.start(QStringLiteral("127.0.0.1"), 22, {}, false, true, nullptr, &err));
        QCOMPARE(err, QStringLiteral("No controllers selected."));
    }

    void testValidateTarArchiveRejectsDirOnlyAndTruncated() {
        using namespace hakchi::tasks;
        // 1. Directory-only tar (typeflag '5') must be rejected
        QByteArray dirOnlyTar(1536, '\0');
        std::memcpy(dirOnlyTar.data(), "./", 2);
        std::memcpy(dirOnlyTar.data() + 124, "00000000000", 11);
        dirOnlyTar[156] = '5';
        QVERIFY(!KernelTasks::validateTarArchive(dirOnlyTar));

        // 2. Valid tar with a regular file passes
        TarBuilder tb;
        tb.addFile(QStringLiteral("hakchi/test.txt"), QByteArray("ok"), 1700000000);
        const QByteArray validTar = tb.finish();
        QVERIFY(KernelTasks::validateTarArchive(validTar));

        // 3. Truncated tar rejected
        QVERIFY(!KernelTasks::validateTarArchive(validTar.left(600)));
    }

    void testHakchiHmodMetadataAndUpdateComparison() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        // 1. Prefer hakchi-latest.hmod over hakchi.hmod
        const QString legacyPath = tmp.filePath(QStringLiteral("hakchi.hmod"));
        const QString latestPath = tmp.filePath(QStringLiteral("hakchi-latest.hmod"));
        {
            QFile f1(legacyPath);
            QVERIFY(f1.open(QIODevice::WriteOnly));
            f1.write("OLD_HMOD");
        }
        {
            QFile f2(latestPath);
            QVERIFY(f2.open(QIODevice::WriteOnly));
            f2.write("NEW_HMOD");
        }

        HakchiAssets assets(tmp.path());
        QVERIFY(assets.hasHakchiHmod());
        QCOMPARE(assets.cachedHakchiHmodPath(), latestPath);
        const auto loaded = assets.loadHakchiHmod();
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(loaded.data()), static_cast<qsizetype>(loaded.size())),
                 QByteArray("NEW_HMOD"));

        // 2. Write server Last-Modified + ETag metadata and test update evaluation
        const QDateTime cachedDt = QDateTime::fromString(QStringLiteral("2020-04-03T11:12:31Z"), Qt::ISODate);
        QVERIFY(cachedDt.isValid());
        QVERIFY(HakchiAssets::writeHmodMetadata(latestPath, cachedDt, QStringLiteral("\"5e871a1f-8e85de\""), 8));
        QVERIFY(QFile::exists(latestPath + QStringLiteral(".meta")));

        // Same timestamp -> no update
        const auto sameCheck = HakchiAssets::evaluateHmodUpdate(latestPath, cachedDt, QStringLiteral("\"5e871a1f-8e85de\""));
        QVERIFY(!sameCheck.updateAvailable);
        QVERIFY(!sameCheck.reachable);
        QCOMPARE(sameCheck.localModifiedUtc, cachedDt);

        // Older remote timestamp -> no update
        const auto olderCheck = HakchiAssets::evaluateHmodUpdate(latestPath, cachedDt.addSecs(-3600));
        QVERIFY(!olderCheck.updateAvailable);

        // Strictly newer remote timestamp -> update available
        const auto newerCheck = HakchiAssets::evaluateHmodUpdate(latestPath, cachedDt.addSecs(60));
        QVERIFY(newerCheck.updateAvailable);
        QCOMPARE(newerCheck.remoteModifiedUtc, cachedDt.addSecs(60));

        // Invalid remote Last-Modified falls back to ETag comparison
        QVERIFY(!HakchiAssets::evaluateHmodUpdate(latestPath, QDateTime(), QStringLiteral("\"5e871a1f-8e85de\"")).updateAvailable);
        QVERIFY(HakchiAssets::evaluateHmodUpdate(latestPath, QDateTime(), QStringLiteral("\"different-etag\"")).updateAvailable);
    }
};

QTEST_MAIN(TestCoreParsers)
#include "test_core_parsers.moc"
