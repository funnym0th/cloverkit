#include "core/HakchiAssets.h"
#include "games/CartDatabase.h"
#include "games/CoreRegistry.h"
#include "games/DefaultCover.h"
#include "games/DesktopFile.h"
#include "games/FolderStructure.h"
#include "games/GameGenie.h"
#include "games/GameLibrary.h"
#include "games/RomPatcher.h"
#include "games/SfromHeader.h"
#include "games/TarBuilder.h"
#include "tasks/ConsoleToolsTasks.h"
#include "tasks/SaveTasks.h"
#include "tasks/SyncTasks.h"

#include <QCryptographicHash>
#include <QProcess>
#include <QThread>
#include <QtTest/QtTest>
#include <unistd.h>
#include <zlib.h>

using namespace hakchi::games;
using namespace hakchi::tasks;
using namespace hakchi::core;

class TestGamesSync : public QObject {
    Q_OBJECT

private slots:
    void testClvCodeAndCrc32() {
        const QByteArray sample("123456789");
        QCOMPARE(DesktopFile::computeCrc32(sample), 0xCBF43926u);

        QString code = DesktopFile::generateClvCode(0xCBF43926u, 'U');
        QVERIFY(code.startsWith(QStringLiteral("CLV-U-")));
        QCOMPARE(code.size(), 11);
    }

    void testDesktopFileRoundTrip() {
        DesktopFile df;
        df.code = QStringLiteral("CLV-U-ABCDE");
        df.name = QStringLiteral("Super Metroid");
        df.sortName = QStringLiteral("super metroid");
        df.exec = QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/CLV-U-ABCDE/CLV-U-ABCDE.sfrom");
        df.profilePath = QStringLiteral("/var/saves");
        df.iconPath = QStringLiteral("/var/games");
        df.iconFilename = QStringLiteral("CLV-U-ABCDE.png");
        df.players = 1;
        df.simultaneous = false;
        df.releaseDate = QStringLiteral("1994-03-19");
        df.publisher = QStringLiteral("Nintendo");
        df.saveCount = 3;

        QString text = df.serialize(true, false);
        DesktopFile parsed = DesktopFile::parse(text);
        QCOMPARE(parsed.code, df.code);
        QCOMPARE(parsed.name, df.name);
        QCOMPARE(parsed.exec, df.exec);
        QCOMPARE(parsed.profilePath, df.profilePath);
        QCOMPARE(parsed.iconPath, df.iconPath);
        QCOMPARE(parsed.iconFilename, df.iconFilename);
        QCOMPARE(parsed.players, df.players);
        QCOMPARE(parsed.releaseDate, df.releaseDate);
        QCOMPARE(parsed.publisher, QStringLiteral("NINTENDO"));
        QCOMPARE(parsed.saveCount, static_cast<uint8_t>(3));
    }

    void testSfromConversion() {
        QByteArray fakeRom(65536, '\x00');
        // Put valid LoROM checksum pair at 0x7FC0 + 28..31
        fakeRom[0x7FC0 + 24] = 0x03; // SRAM present -> saveCount = 3
        fakeRom[0x7FC0 + 28] = static_cast<char>(0xAA);
        fakeRom[0x7FC0 + 29] = static_cast<char>(0x55);
        fakeRom[0x7FC0 + 30] = static_cast<char>(0x55);
        fakeRom[0x7FC0 + 31] = static_cast<char>(0xAA);

        uint8_t saveCount = 0;
        QByteArray sfrom = GameLibrary::convertSnesRomToSfrom(fakeRom, &saveCount);
        QCOMPARE(saveCount, static_cast<uint8_t>(3));
        QCOMPARE(sfrom.size(), fakeRom.size() + 96);
        QCOMPARE(sfrom.mid(0x24, 8), QByteArray("WUP-XXXX"));
    }

    void testTarBuilderRoundTrip() {
        TarBuilder tb;
        QByteArray payload("hello hakchi tar");
        tb.addFile(QStringLiteral("./000/CLV-U-ABCDE/test.txt"), payload, 1700000000);
        QByteArray tarBytes = tb.finish();

        std::vector<uint8_t> vec(tarBytes.begin(), tarBytes.end());
        auto extracted = HakchiAssets::extractFromTar(vec, QStringLiteral("000/CLV-U-ABCDE/test.txt"));
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(extracted.data()), static_cast<qsizetype>(extracted.size())),
                 payload);
    }

    void testRemoteStatParsingAndDiffTolerance() {
        const QString statOut = QStringLiteral(
            "./000/CLV-U-ABCDE/CLV-U-ABCDE.desktop 412 2020-04-03 11:12:31.000000000 +0000\n"
            "./000/CLV-U-ABCDE/CLV-U-ABCDE.sfrom 1048672 2020-04-03 11:12:35\n");
        auto files = SyncTasks::parseRemoteStatOutput(statOut);
        QCOMPARE(files.size(), 2);
        QCOMPARE(files[0].relativePath, QStringLiteral("./000/CLV-U-ABCDE/CLV-U-ABCDE.desktop"));
        QCOMPARE(files[0].fileSize, 412LL);

        SyncFileInfo localCopy = files[0];
        localCopy.mtimeUnixSec += 2; // Within 3-second FAT32 tolerance
        QVERIFY(localCopy.matches(files[0]));

        localCopy.mtimeUnixSec += 5; // Outside 3-second tolerance
        QVERIFY(!localCopy.matches(files[0]));
    }

    void testOriginalGamesLoad() {
        QTemporaryDir tmpLib;
        GameLibrary lib(tmpLib.path());
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.reload();
        // SNES Classic USA has 21 built-in original games in desktop_entries/snes-usa
        QCOMPARE(lib.games().size(), 21);
        QVERIFY(lib.games().first().isOriginal);
        QVERIFY(lib.games().first().code.startsWith(QStringLiteral("CLV-P-")));

        // Disabling original games (used by USB Drive Manager) shows 0 stock games
        lib.setIncludeOriginalGames(false);
        QCOMPARE(lib.games().size(), 0);
    }

    void testCartDatabaseLookup() {
        auto& db = CartDatabase::instance();
        db.ensureLoaded();
        QVERIFY(db.snesCount() > 100);
        QVERIFY(db.nesCount() > 100);

        // 2020 Super Baseball (CRC 0d77933e from snescarts.xml)
        auto snes = db.lookupSnes(0x0d77933eu);
        QVERIFY(snes.has_value());
        QCOMPARE(snes->name, QStringLiteral("2020 Super Baseball"));
        QCOMPARE(snes->publisher, QStringLiteral("SNK"));
    }

    void testFolderSplittingLayout() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        auto createCustomGame = [&](GameLibrary& lib, const QString& name, char fill) -> QString {
            const QString romPath = tmp.filePath(name + QStringLiteral(".sfc"));
            QFile f(romPath);
            if (!f.open(QIODevice::WriteOnly)) return {};
            f.write(QByteArray(65536, fill));
            f.close();
            return lib.importRom(romPath, false).code;
        };

        auto desktopEntriesOf = [](const QVector<SyncFileInfo>& set) {
            QMap<QString, QByteArray> out;
            for (const auto& entry : set) {
                if (entry.relativePath.endsWith(QStringLiteral(".desktop")) && !entry.inlineData.isEmpty()) {
                    out.insert(entry.relativePath, entry.inlineData);
                }
            }
            return out;
        };

        auto hasRelativePath = [](const QVector<SyncFileInfo>& set, const QString& rel) {
            for (const auto& entry : set) {
                if (entry.relativePath == rel) return true;
            }
            return false;
        };

        auto customGameFolder = [](const QVector<SyncFileInfo>& set, const QString& code) -> QString {
            const QString needle = QLatin1Char('/') + code + QLatin1Char('/');
            for (const auto& entry : set) {
                if (entry.relativePath.contains(needle)) {
                    const QStringList parts = entry.relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
                    if (parts.size() >= 3) return parts[1];
                }
            }
            return {};
        };

        // 1. Originals only (21 built-in SNES games, 0 custom): all originals stay in 000/, 0 CLV-S-* folders
        {
            GameLibrary lib(tmp.filePath(QStringLiteral("lib_orig_only")));
            lib.setConsoleType(ConsoleType::SNES_USA);
            lib.reload();
            QCOMPARE(lib.games().size(), 21);

            SyncOptions opts;
            opts.maxGamesPerFolder = 10;
            const auto syncSet = SyncTasks::buildLocalSyncSet(lib, opts);
            QVERIFY(syncSet.isEmpty());

            const QString linkScript = SyncTasks::buildOriginalGamesLinkScript(
                QStringLiteral("/var/lib/hakchi/games/snes-usa"),
                QStringLiteral("/var/squashfs/usr/share/games"), lib, opts);
            QVERIFY(linkScript.contains(QStringLiteral("/000/CLV-P-")));
            QVERIFY(!linkScript.contains(QStringLiteral("/001/CLV-P-")));
        }

        // 2. Originals + custom games (<= maxGamesPerFolder): originals stay in 000/, custom in 001/ ("More games...") with Back -> 000/
        {
            GameLibrary lib(tmp.filePath(QStringLiteral("lib_orig_plus_custom")));
            lib.setConsoleType(ConsoleType::SNES_USA);
            lib.reload();
            const QString c1 = createCustomGame(lib, QStringLiteral("CustomA"), '\x11');
            const QString c2 = createCustomGame(lib, QStringLiteral("CustomB"), '\x22');
            const QString c3 = createCustomGame(lib, QStringLiteral("CustomC"), '\x33');
            QVERIFY(!c1.isEmpty() && !c2.isEmpty() && !c3.isEmpty());

            SyncOptions opts;
            opts.maxGamesPerFolder = 30;
            const auto syncSet = SyncTasks::buildLocalSyncSet(lib, opts);
            const auto desktops = desktopEntriesOf(syncSet);
            QCOMPARE(desktops.size(), 2);

            QVERIFY(desktops.contains(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")));
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")).contains("Name=More games..."));
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")).contains("Exec=/bin/chmenu 001"));
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")).contains("Icon=/var/games/CLV-S-00001/CLV-S-00001.png"));
            QVERIFY(hasRelativePath(syncSet, QStringLiteral("./000/CLV-S-00001/CLV-S-00001.png")));
            QVERIFY(hasRelativePath(syncSet, QStringLiteral("./000/CLV-S-00001/CLV-S-00001_small.png")));

            QVERIFY(desktops.contains(QStringLiteral("./001/CLV-S-00000/CLV-S-00000.desktop")));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00000/CLV-S-00000.desktop")).contains("Name=Back"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00000/CLV-S-00000.desktop")).contains("Exec=/bin/chmenu 000"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00000/CLV-S-00000.desktop")).contains("Icon=/var/games/CLV-S-00000/CLV-S-00000.png"));
            QVERIFY(hasRelativePath(syncSet, QStringLiteral("./001/CLV-S-00000/CLV-S-00000.png")));
            QVERIFY(hasRelativePath(syncSet, QStringLiteral("./001/CLV-S-00000/CLV-S-00000_small.png")));

            for (const auto& desktopBytes : desktops) {
                QVERIFY(!desktopBytes.contains("/usr/share/games/nes/kachikachi/folder.png"));
            }

            // Custom games all live in 001/ (never mixed into 000/)
            QCOMPARE(customGameFolder(syncSet, c1), QStringLiteral("001"));
            QCOMPARE(customGameFolder(syncSet, c2), QStringLiteral("001"));
            QCOMPARE(customGameFolder(syncSet, c3), QStringLiteral("001"));

            // All originals stay in 000/
            const QString linkScript = SyncTasks::buildOriginalGamesLinkScript(
                QStringLiteral("/var/lib/hakchi/games/snes-usa"),
                QStringLiteral("/var/squashfs/usr/share/games"), lib, opts);
            QVERIFY(linkScript.contains(QStringLiteral("/000/CLV-P-")));
            QVERIFY(!linkScript.contains(QStringLiteral("/001/CLV-P-")));
        }

        // 3. Originals + custom games (> maxGamesPerFolder): More games... (001/) splits equally into Page 1..N (002..004/) with Back -> 001/
        {
            GameLibrary lib(tmp.filePath(QStringLiteral("lib_orig_plus_many_custom")));
            lib.setConsoleType(ConsoleType::SNES_USA);
            lib.reload();
            QStringList codes;
            for (int i = 0; i < 5; ++i) {
                codes << createCustomGame(lib, QStringLiteral("SplitGame_%1").arg(i), static_cast<char>(0x40 + i));
            }

            SyncOptions opts;
            opts.maxGamesPerFolder = 2; // 5 custom -> partsCount=3, perPart=2 -> pages 002 (2), 003 (2), 004 (1)
            const auto syncSet = SyncTasks::buildLocalSyncSet(lib, opts);
            const auto desktops = desktopEntriesOf(syncSet);
            // 000/More games..., 001/Back, 001/Page 1..3, 002..004/Back = 8 folder desktop files
            QCOMPARE(desktops.size(), 8);
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")).contains("Name=More games..."));
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")).contains("Exec=/bin/chmenu 001"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00000/CLV-S-00000.desktop")).contains("Exec=/bin/chmenu 000"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00002/CLV-S-00002.desktop")).contains("Name=Page 1"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00002/CLV-S-00002.desktop")).contains("Exec=/bin/chmenu 002"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00003/CLV-S-00003.desktop")).contains("Name=Page 2"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00003/CLV-S-00003.desktop")).contains("Exec=/bin/chmenu 003"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00004/CLV-S-00004.desktop")).contains("Name=Page 3"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00004/CLV-S-00004.desktop")).contains("Exec=/bin/chmenu 004"));
            QVERIFY(desktops.value(QStringLiteral("./002/CLV-S-00000/CLV-S-00000.desktop")).contains("Exec=/bin/chmenu 001"));
            QVERIFY(desktops.value(QStringLiteral("./003/CLV-S-00000/CLV-S-00000.desktop")).contains("Exec=/bin/chmenu 001"));
            QVERIFY(desktops.value(QStringLiteral("./004/CLV-S-00000/CLV-S-00000.desktop")).contains("Exec=/bin/chmenu 001"));

            QMap<QString, int> countPerPage;
            for (const QString& code : codes) {
                const QString folder = customGameFolder(syncSet, code);
                QVERIFY(folder == QStringLiteral("002") || folder == QStringLiteral("003") || folder == QStringLiteral("004"));
                countPerPage[folder]++;
            }
            QCOMPARE(countPerPage.value(QStringLiteral("002")), 2);
            QCOMPARE(countPerPage.value(QStringLiteral("003")), 2);
            QCOMPARE(countPerPage.value(QStringLiteral("004")), 1);
            for (const auto& desktopBytes : desktops) {
                QVERIFY(!desktopBytes.contains("/usr/share/games/nes/kachikachi/folder.png"));
            }
        }

        // 4. No originals selected: custom games stay directly in 000/ (and split into 001..00N only when > maxGamesPerFolder)
        {
            GameLibrary lib(tmp.filePath(QStringLiteral("lib_custom_only")));
            lib.setConsoleType(ConsoleType::SNES_USA);
            lib.setIncludeOriginalGames(false);
            lib.reload();
            QStringList codes;
            for (int i = 0; i < 4; ++i) {
                codes << createCustomGame(lib, QStringLiteral("OnlyCustom_%1").arg(i), static_cast<char>(0x60 + i));
            }

            SyncOptions unsplitOpts;
            unsplitOpts.maxGamesPerFolder = 30;
            const auto unsplitSet = SyncTasks::buildLocalSyncSet(lib, unsplitOpts);
            QVERIFY(desktopEntriesOf(unsplitSet).isEmpty());
            for (const QString& code : codes) {
                QCOMPARE(customGameFolder(unsplitSet, code), QStringLiteral("000"));
            }

            SyncOptions splitOpts;
            splitOpts.maxGamesPerFolder = 3; // 4 custom -> partsCount=2, perPart=2 -> 001 (2), 002 (2)
            const auto splitSet = SyncTasks::buildLocalSyncSet(lib, splitOpts);
            const auto desktops = desktopEntriesOf(splitSet);
            QCOMPARE(desktops.size(), 4);
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")).contains("Name=Page 1"));
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop")).contains("Exec=/bin/chmenu 001"));
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00002/CLV-S-00002.desktop")).contains("Name=Page 2"));
            QVERIFY(desktops.value(QStringLiteral("./000/CLV-S-00002/CLV-S-00002.desktop")).contains("Exec=/bin/chmenu 002"));
            QVERIFY(desktops.value(QStringLiteral("./001/CLV-S-00000/CLV-S-00000.desktop")).contains("Exec=/bin/chmenu 000"));
            QVERIFY(desktops.value(QStringLiteral("./002/CLV-S-00000/CLV-S-00000.desktop")).contains("Exec=/bin/chmenu 000"));

            QMap<QString, int> countPerPage;
            for (const QString& code : codes) {
                countPerPage[customGameFolder(splitSet, code)]++;
            }
            QCOMPARE(countPerPage.value(QStringLiteral("001")), 2);
            QCOMPARE(countPerPage.value(QStringLiteral("002")), 2);
            for (const auto& desktopBytes : desktops) {
                QVERIFY(!desktopBytes.contains("/usr/share/games/nes/kachikachi/folder.png"));
            }
        }
    }

    void testCoreRegistryAndExecRewrite() {
        auto gba = CoreRegistry::defaultCoreForExtension(QStringLiteral("gba"));
        QVERIFY(gba.has_value());
        QCOMPARE(gba->id, QStringLiteral("mgba"));
        QCOMPARE(gba->clvPrefix, 'A');

        const QString canoeExec =
            QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/CLV-U-ABCDE/CLV-U-ABCDE.sfrom --volume 100");
        auto matched = CoreRegistry::matchCoreFromExec(canoeExec);
        QVERIFY(matched.has_value());
        QCOMPARE(matched->id, QStringLiteral("canoe"));

        auto snes9x = CoreRegistry::coresForExtension(QStringLiteral("sfc"))[1];
        QString rewritten = CoreRegistry::applyCoreToExec(canoeExec, snes9x);
        QCOMPARE(rewritten, QStringLiteral("/bin/snes9x2010 /var/games/CLV-U-ABCDE/CLV-U-ABCDE.sfrom"));
    }

    void testSaveTasksParsingAndValidation() {
        QVERIFY(SaveTasks::isValidGameCode(QStringLiteral("CLV-P-SAAAE")));
        QVERIFY(SaveTasks::isValidGameCode(QStringLiteral("CLV-U-MOCK_1")));
        QVERIFY(!SaveTasks::isValidGameCode(QStringLiteral("../etc/passwd")));
        QVERIFY(!SaveTasks::isValidGameCode(QStringLiteral("CLV-P-SAAAE; rm -rf /")));

        QCOMPARE(SaveTasks::sanitizeFileName(QStringLiteral("Super Mario: World?")),
                 QStringLiteral("Super Mario World"));
        QCOMPARE(SaveTasks::sanitizeFileName(QStringLiteral("///")),
                 QStringLiteral("save"));

        const QString raw =
            "CLV-U-MOCKA 48 F-S-1 Chrono Trigger\n"
            "CLV-P-SAAAE 16 F-S UNKNOWN\n"
            "CLV-U-ORPHAN 128 F-2-4 UNKNOWN\n";
        QMap<QString, QString> names;
        names.insert(QStringLiteral("CLV-P-SAAAE"), QStringLiteral("Super Mario World"));

        const auto parsed = SaveTasks::parseSaveListOutput(raw, names);
        QCOMPARE(parsed.size(), 3);
        // Sorted alphabetically by resolved name: Chrono Trigger, Super Mario World, Unknown Game
        QCOMPARE(parsed[0].code, QStringLiteral("CLV-U-MOCKA"));
        QCOMPARE(parsed[0].name, QStringLiteral("Chrono Trigger"));
        QCOMPARE(parsed[0].sizeKb, 48);
        QCOMPARE(parsed[0].flags, QStringLiteral("S 1"));

        QCOMPARE(parsed[1].code, QStringLiteral("CLV-P-SAAAE"));
        QCOMPARE(parsed[1].name, QStringLiteral("Super Mario World"));
        QCOMPARE(parsed[1].sizeKb, 16);
        QCOMPARE(parsed[1].flags, QStringLiteral("S"));

        QCOMPARE(parsed[2].code, QStringLiteral("CLV-U-ORPHAN"));
        QCOMPARE(parsed[2].name, QStringLiteral("Unknown Game"));
        QCOMPARE(parsed[2].sizeKb, 128);
        QCOMPARE(parsed[2].flags, QStringLiteral("2 4"));
    }

    void testCustomFolderStructureAndSync() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        FolderStructure fs;
        fs.enabled = true;
        FolderNode rpgs{QStringLiteral("RPGs"), {}, {QStringLiteral("CLV-U-AAAA1")}, {}};
        FolderNode nested{QStringLiteral("Action RPGs"), {}, {}, {}};
        rpgs.subfolders.push_back(nested);
        fs.root.subfolders.push_back(rpgs);

        const QString jsonPath = tmp.filePath(QStringLiteral("folders_snes-usa.json"));
        QVERIFY(fs.save(jsonPath));

        FolderStructure loaded;
        QVERIFY(loaded.load(jsonPath));
        QVERIFY(loaded.enabled);
        QCOMPARE(loaded.root.subfolders.size(), 1);
        QCOMPARE(loaded.root.subfolders[0].name, QStringLiteral("RPGs"));
        QCOMPARE(loaded.root.subfolders[0].subfolders.size(), 1);
        QCOMPARE(loaded.root.subfolders[0].subfolders[0].name, QStringLiteral("Action RPGs"));

        // Verify SyncTasks::buildLocalSyncSet generates chmenu entries for custom folders
        GameLibrary lib(tmp.filePath(QStringLiteral("lib")));
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.reload();

        SyncOptions opts;
        opts.customFolders = loaded;
        const auto syncSet = SyncTasks::buildLocalSyncSet(lib, opts);

        // Expect: 000/CLV-S-00001 (RPGs -> 001), 001/CLV-S-00000 (Back -> 000),
        //         001/CLV-S-00002 (Action RPGs -> 002), 002/CLV-S-00000 (Back -> 001)
        // plus stock folder/back PNG + _small.png icons for each folder.
        QVector<SyncFileInfo> desktops;
        for (const auto& entry : syncSet) {
            if (entry.relativePath.endsWith(QStringLiteral(".desktop"))) {
                desktops.push_back(entry);
                QVERIFY(!entry.inlineData.contains("/usr/share/games/nes/kachikachi/folder.png"));
            }
        }
        QCOMPARE(desktops.size(), 4);
        QVERIFY(desktops[0].relativePath.contains(QStringLiteral("./000/CLV-S-00001/")));
        QVERIFY(desktops[0].inlineData.contains("Exec=/bin/chmenu 001"));
        QVERIFY(desktops[0].inlineData.contains("Name=RPGs"));
        QVERIFY(desktops[1].relativePath.contains(QStringLiteral("./001/CLV-S-00000/")));
        QVERIFY(desktops[1].inlineData.contains("Exec=/bin/chmenu 000"));
        QVERIFY(desktops[2].relativePath.contains(QStringLiteral("./001/CLV-S-00002/")));
        QVERIFY(desktops[2].inlineData.contains("Exec=/bin/chmenu 002"));
        QVERIFY(desktops[3].relativePath.contains(QStringLiteral("./002/CLV-S-00000/")));
        QVERIFY(desktops[3].inlineData.contains("Exec=/bin/chmenu 001"));
    }

    void testFramebufferDecodeAndBootSplash() {
        // 2x2 BGRX pixel buffer: pixel (0,0) = (B=10, G=20, R=30, X=255)
        QByteArray raw(2 * 2 * 4, '\x00');
        raw[0] = 10; raw[1] = 20; raw[2] = 30; raw[3] = static_cast<char>(0xFF);
        QImage img = ConsoleToolsTasks::decodeFramebuffer(raw, 2, 2);
        QVERIFY(!img.isNull());
        QCOMPARE(img.width(), 2);
        QCOMPARE(img.height(), 2);
        QCOMPARE(img.pixelColor(0, 0), QColor(30, 20, 10));

        // Boot splash always encodes to 1280x720 PNG
        QByteArray png = ConsoleToolsTasks::encodeBootSplashPng(img);
        QVERIFY(!png.isEmpty());
        QImage decoded;
        QVERIFY(decoded.loadFromData(png, "PNG"));
        QCOMPARE(decoded.width(), 1280);
        QCOMPARE(decoded.height(), 720);
    }

    void testSfromHeaderReadWrite() {
        QByteArray rawSnes(65536, '\x00');
        QByteArray sfrom = GameLibrary::convertSnesRomToSfrom(rawSnes);

        QString err;
        auto hdr = SfromHeader::readFromBytes(sfrom, &err);
        QVERIFY2(hdr.has_value(), qPrintable(err));
        QCOMPARE(hdr->fps, static_cast<uint8_t>(60));
        QCOMPARE(hdr->volume, static_cast<uint8_t>(0x5A));

        hdr->presetId = 0x10BD;
        hdr->chip = 0x0C;
        hdr->volume = 110;
        hdr->fps = 50;
        QVERIFY2(SfromHeader::writeToBytes(sfrom, *hdr, &err), qPrintable(err));

        auto hdr2 = SfromHeader::readFromBytes(sfrom, &err);
        QVERIFY(hdr2.has_value());
        QCOMPARE(hdr2->presetId, static_cast<uint16_t>(0x10BD));
        QCOMPARE(hdr2->chip, static_cast<uint8_t>(0x0C));
        QCOMPARE(hdr2->volume, static_cast<uint8_t>(110));
        QCOMPARE(hdr2->fps, static_cast<uint8_t>(50));
    }

    void testIpsAndBpsPatcher() {
        // 1. IPS test (standard write + RLE write)
        QByteArray src("ABCDEFGHIJ");
        QByteArray ips;
        ips.append("PATCH");
        // Write "XY" at offset 2
        ips.append("\x00\x00\x02", 3);
        ips.append("\x00\x02", 2);
        ips.append("XY");
        // RLE fill 3 bytes of 'Z' at offset 6
        ips.append("\x00\x00\x06", 3);
        ips.append("\x00\x00", 2);
        ips.append("\x00\x03", 2);
        ips.append('Z');
        ips.append("EOF");

        QByteArray outIps;
        QString err;
        QVERIFY2(RomPatcher::applyPatchBytes(src, ips, outIps, &err), qPrintable(err));
        QCOMPARE(outIps, QByteArray("ABXYEFZZZJ"));

        // 2. BPS test (SourceRead 2 bytes + TargetRead 2 bytes "!!" + SourceRead 2 bytes)
        QByteArray bpsSrc("ABCDEF");
        QByteArray bpsExpected("AB!!EF");
        QByteArray bps;
        bps.append("BPS1");
        auto encVar = [&](uint64_t v) {
            while (true) {
                uint8_t x = static_cast<uint8_t>(v & 0x7Fu);
                v >>= 7;
                if (v == 0) {
                    bps.append(static_cast<char>(0x80u | x));
                    break;
                }
                bps.append(static_cast<char>(x));
                v--;
            }
        };
        encVar(6); // sourceSize
        encVar(6); // targetSize
        encVar(0); // metadataSize
        encVar(((2 - 1) << 2) | 0); // SourceRead 2
        encVar(((2 - 1) << 2) | 1); // TargetRead 2
        bps.append("!!");
        encVar(((2 - 1) << 2) | 0); // SourceRead 2

        auto appendLe32 = [&](uint32_t v) {
            char b[4] = {
                static_cast<char>(v & 0xFFu),
                static_cast<char>((v >> 8) & 0xFFu),
                static_cast<char>((v >> 16) & 0xFFu),
                static_cast<char>((v >> 24) & 0xFFu),
            };
            bps.append(b, 4);
        };
        uint32_t srcCrc = static_cast<uint32_t>(::crc32(0, reinterpret_cast<const Bytef*>(bpsSrc.constData()), bpsSrc.size()));
        uint32_t tgtCrc = static_cast<uint32_t>(::crc32(0, reinterpret_cast<const Bytef*>(bpsExpected.constData()), bpsExpected.size()));
        appendLe32(srcCrc);
        appendLe32(tgtCrc);
        uint32_t patchCrc = static_cast<uint32_t>(::crc32(0, reinterpret_cast<const Bytef*>(bps.constData()), bps.size()));
        appendLe32(patchCrc);

        QByteArray outBps;
        QVERIFY2(RomPatcher::applyPatchBytes(bpsSrc, bps, outBps, &err), qPrintable(err));
        QCOMPARE(outBps, bpsExpected);
    }

    void testCustomAppAndRomCompression() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        GameLibrary lib(tmp.filePath(QStringLiteral("lib")));
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.reload();

        // 1. Custom app creation
        auto app = lib.createCustomApp(QStringLiteral("RetroArch Menu"), QStringLiteral("/bin/retroarch-clover"));
        QVERIFY(app.code.startsWith(QStringLiteral("CLV-Z-")));
        QCOMPARE(app.desktop.name, QStringLiteral("RetroArch Menu"));
        QCOMPARE(app.desktop.exec, QStringLiteral("/bin/retroarch-clover"));
        QVERIFY(QFile::exists(app.desktopPath));

        // 2. ROM compression & decompression round-trip (.7z)
        const QString fakeRomPath = tmp.filePath(QStringLiteral("TestGame.sfc"));
        QFile rf(fakeRomPath);
        QVERIFY(rf.open(QIODevice::WriteOnly));
        rf.write(QByteArray(131072, '\x55'));
        rf.close();

        auto game = lib.importRom(fakeRomPath, true);
        QVERIFY(!lib.isGameCompressed(game.code));
        const int64_t origSize = game.totalSize;

        QString err;
        QVERIFY2(lib.compressGame(game.code, &err), qPrintable(err));
        QVERIFY(lib.isGameCompressed(game.code));
        const auto* compEntry = lib.findByCode(game.code);
        QVERIFY(compEntry != nullptr);
        QVERIFY(compEntry->desktop.exec.contains(QStringLiteral(".sfrom.7z")));
        QVERIFY(compEntry->totalSize < origSize);

        QVERIFY2(lib.decompressGame(game.code, &err), qPrintable(err));
        QVERIFY(!lib.isGameCompressed(game.code));
        const auto* decompEntry = lib.findByCode(game.code);
        QVERIFY(decompEntry != nullptr);
        QVERIFY(!decompEntry->desktop.exec.contains(QStringLiteral(".7z")));
        QCOMPARE(decompEntry->totalSize, origSize);
    }

    void testGameGeniePatchers() {
        // SNES Game Genie (DD62-37A7 -> value 0xDD into LoROM)
        QByteArray snesRom(262144, '\x00');
        QByteArray patchedSnes;
        QString err;
        QVERIFY2(GameGenie::patchSnes(snesRom, QStringLiteral("DD62-37A7"), patchedSnes, &err), qPrintable(err));
        QVERIFY(patchedSnes != snesRom);
        QVERIFY(patchedSnes.contains(static_cast<char>(0xDD)));

        // Invalid format rejected
        QVERIFY(!GameGenie::patchSnes(snesRom, QStringLiteral("BADCODE"), patchedSnes, &err));

        // NES 6-letter Game Genie ("SXIOPO" — Super Mario Bros infinite lives)
        QByteArray nesPrg(32768, '\x00');
        QByteArray patchedNes;
        QVERIFY2(GameGenie::patchNes(nesPrg, QStringLiteral("SXIOPO"), patchedNes, &err), qPrintable(err));
        QVERIFY(patchedNes != nesPrg);

        // Empty NES PRG data must fail gracefully without divide-by-zero (SIGFPE)
        QByteArray emptyPrg;
        err.clear();
        QVERIFY(!GameGenie::patchNes(emptyPrg, QStringLiteral("SXIOPO"), patchedNes, &err));
        QVERIFY(!err.isEmpty());
    }

    void testSfromHeaderOverflowRejected() {
        QByteArray rawSnes(1024, '\x00');
        QByteArray sfrom = GameLibrary::convertSnesRomToSfrom(rawSnes);
        // Corrupt header2Offset at 0x14 to 0xFFFFFFF0 (wraps uint32_t when + 48)
        auto* p = reinterpret_cast<uint8_t*>(sfrom.data());
        p[0x14] = 0xF0;
        p[0x15] = 0xFF;
        p[0x16] = 0xFF;
        p[0x17] = 0xFF;

        QString err;
        QVERIFY(!SfromHeader::readFromBytes(sfrom, &err).has_value());
        SfromHeader2Data dummy{};
        QVERIFY(!SfromHeader::writeToBytes(sfrom, dummy, &err));
    }

    void testBpsOverflowAndErrorReporting() {
        QByteArray src("ABCDEF");
        const uint32_t srcCrc = static_cast<uint32_t>(
            ::crc32(0, reinterpret_cast<const Bytef*>(src.constData()), src.size()));

        auto finalizeBps = [&](QByteArray body) {
            auto appendLe32 = [&](uint32_t v) {
                char b[4] = {
                    static_cast<char>(v & 0xFFu),
                    static_cast<char>((v >> 8) & 0xFFu),
                    static_cast<char>((v >> 16) & 0xFFu),
                    static_cast<char>((v >> 24) & 0xFFu),
                };
                body.append(b, 4);
            };
            appendLe32(srcCrc);
            appendLe32(0u);
            const uint32_t patchCrc = static_cast<uint32_t>(
                ::crc32(0, reinterpret_cast<const Bytef*>(body.constData()), body.size()));
            appendLe32(patchCrc);
            return body;
        };

        // 1. Overlong varint (>10 continuation bytes) rejected without shift UB
        QByteArray badVarInt("BPS1");
        badVarInt.append(12, '\x00'); // 12 continuation bytes
        badVarInt.append('\x80');
        badVarInt = finalizeBps(badVarInt);

        QByteArray out;
        QString err;
        QVERIFY(!RomPatcher::applyBps(src, badVarInt, out, &err));
        QVERIFY(!err.isEmpty());

        // 2. Truncated SourceCopy relative offset populates errorOut
        QByteArray truncCopy("BPS1");
        truncCopy.append(static_cast<char>(0x80 | 6)); // sourceSize = 6
        truncCopy.append(static_cast<char>(0x80 | 6)); // targetSize = 6
        truncCopy.append(static_cast<char>(0x80 | 0)); // metadataSize = 0
        truncCopy.append(static_cast<char>(0x80 | 2)); // SourceCopy, length 1, missing rel varint
        truncCopy = finalizeBps(truncCopy);

        err.clear();
        QVERIFY(!RomPatcher::applyBps(src, truncCopy, out, &err));
        QVERIFY(!err.isEmpty());
    }

    void testNonDestructiveReimportAndOriginalGuards() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        GameLibrary lib(tmp.filePath(QStringLiteral("lib")));
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.reload();

        // Built-in original games must reject saveGame and setCoverImage
        QString origCode;
        for (const auto& g : lib.games()) {
            if (g.isOriginal) {
                origCode = g.code;
                break;
            }
        }
        QVERIFY(!origCode.isEmpty());
        DesktopFile fakeUpdate;
        fakeUpdate.code = origCode;
        fakeUpdate.name = QStringLiteral("Should Not Overwrite Stock");
        QVERIFY(!lib.saveGame(origCode, fakeUpdate, true));
        QImage redImg(32, 32, QImage::Format_ARGB32);
        redImg.fill(Qt::red);
        QVERIFY(!lib.setCoverImage(origCode, redImg));

        // Import custom ROM, attach cover + gamegenie.txt + custom title, then re-import same ROM
        const QString romPath = tmp.filePath(QStringLiteral("MyCustomRom.sfc"));
        QFile rf(romPath);
        QVERIFY(rf.open(QIODevice::WriteOnly));
        rf.write(QByteArray(65536, '\x33'));
        rf.close();

        auto imported = lib.importRom(romPath, true);
        QVERIFY(lib.setCoverImage(imported.code, redImg));
        QVERIFY(GameGenie::saveCodesFile(imported.directory, {QStringLiteral("DD62-37A7")}));

        DesktopFile edited = lib.findByCode(imported.code)->desktop;
        edited.name = QStringLiteral("Customized Title");
        edited.publisher = QStringLiteral("CUSTOM PUB");
        QVERIFY(lib.saveGame(imported.code, edited, true));

        // Re-import without SFROM conversion: Exec updates to .sfc, while cover, cheats & custom title survive
        auto reimported = lib.importRom(romPath, false);
        QCOMPARE(reimported.code, imported.code);
        QCOMPARE(reimported.desktop.name, QStringLiteral("Customized Title"));
        QCOMPARE(reimported.desktop.publisher, QStringLiteral("CUSTOM PUB"));
        QVERIFY(reimported.desktop.exec.contains(QStringLiteral(".sfc")));
        QVERIFY(!reimported.coverPath.isEmpty());
        QVERIFY(QFile::exists(reimported.coverPath));
        QCOMPARE(GameGenie::loadCodesFile(reimported.directory), QStringList{QStringLiteral("DD62-37A7")});

        // Compress with duplicate filename substring in args: only the ROM path token should get .7z
        const QString romName = reimported.code + QStringLiteral(".sfc");
        edited = reimported.desktop;
        edited.exec = QStringLiteral("/bin/snes9x2010 --tag=%1 /var/games/%2/%1").arg(romName, reimported.code);
        QVERIFY(lib.saveGame(reimported.code, edited, false));

        QString err;
        QVERIFY2(lib.compressGame(reimported.code, &err), qPrintable(err));
        const QString compExec = lib.findByCode(reimported.code)->desktop.exec;
        QVERIFY(compExec.contains(QStringLiteral("--tag=%1 ").arg(romName)));
        QVERIFY(compExec.endsWith(romName + QStringLiteral(".7z")));

        QVERIFY2(lib.decompressGame(reimported.code, &err), qPrintable(err));
        const QString decompExec = lib.findByCode(reimported.code)->desktop.exec;
        QCOMPARE(decompExec, edited.exec);

        // Batch removeGames
        auto app2 = lib.createCustomApp(QStringLiteral("Second App"), QStringLiteral("/bin/sh"));
        QCOMPARE(lib.removeGames({reimported.code, app2.code}), 2);
        QVERIFY(lib.findByCode(reimported.code) == nullptr);
        QVERIFY(lib.findByCode(app2.code) == nullptr);
    }

    void testLibretroSystemClassification() {
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-U-ABCDE"),
                     QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/CLV-U-ABCDE/CLV-U-ABCDE.sfrom")),
                 QStringLiteral("Nintendo - Super Nintendo Entertainment System"));
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-H-ABCDE"),
                     QStringLiteral("/bin/fceumm /var/games/CLV-H-ABCDE/CLV-H-ABCDE.nes")),
                 QStringLiteral("Nintendo - Nintendo Entertainment System"));
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-A-ABCDE"),
                     QStringLiteral("/bin/mgba /var/games/CLV-A-ABCDE/CLV-A-ABCDE.gba")),
                 QStringLiteral("Nintendo - Game Boy Advance"));
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-C-ABCDE"),
                     QStringLiteral("/bin/gambatte /var/games/CLV-C-ABCDE/CLV-C-ABCDE.gb")),
                 QStringLiteral("Nintendo - Game Boy"));
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-C-ABCDE"),
                     QStringLiteral("/bin/gambatte /var/games/CLV-C-ABCDE/CLV-C-ABCDE.gbc")),
                 QStringLiteral("Nintendo - Game Boy Color"));
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-G-ABCDE"),
                     QStringLiteral("/bin/genesis-plus-gx /var/games/CLV-G-ABCDE/CLV-G-ABCDE.md")),
                 QStringLiteral("Sega - Mega Drive - Genesis"));
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-6-ABCDE"),
                     QStringLiteral("/bin/glupen64 /var/games/CLV-6-ABCDE/CLV-6-ABCDE.z64")),
                 QStringLiteral("Nintendo - Nintendo 64"));
        QCOMPARE(CoreRegistry::libretroSystemForGame(
                     QStringLiteral("CLV-P-12345"),
                     QStringLiteral("/bin/pcsx /var/games/CLV-P-12345/CLV-P-12345.pbp")),
                 QStringLiteral("Sony - PlayStation"));
    }

    void testCartDatabaseConcurrentAccess() {
        QVector<QThread*> threads;
        std::atomic<int> successCount{0};
        for (int i = 0; i < 4; ++i) {
            auto* t = QThread::create([&]() {
                auto& db = CartDatabase::instance();
                db.ensureLoaded();
                auto hit = db.lookupSnes(0x0d77933eu);
                if (hit.has_value() && hit->name == QStringLiteral("2020 Super Baseball")) {
                    successCount.fetch_add(1);
                }
            });
            threads.push_back(t);
            t->start();
        }
        for (QThread* t : threads) {
            t->wait();
            delete t;
        }
        QCOMPARE(successCount.load(), 4);
    }

    void testAtomicFileWritesRoundTrip() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        // 1. SfromHeader::writeToFile atomic save round-trip
        const QString sfromPath = tmp.filePath(QStringLiteral("test.sfrom"));
        {
            QFile f(sfromPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QByteArray rawSnes(65536, '\x00');
            f.write(GameLibrary::convertSnesRomToSfrom(rawSnes));
            f.close();
        }
        QString err;
        auto hdr = SfromHeader::readFromFile(sfromPath, &err);
        QVERIFY2(hdr.has_value(), qPrintable(err));
        hdr->presetId = 0x109C;
        QVERIFY2(SfromHeader::writeToFile(sfromPath, *hdr, &err), qPrintable(err));
        auto hdr2 = SfromHeader::readFromFile(sfromPath, &err);
        QVERIFY(hdr2.has_value());
        QCOMPARE(hdr2->presetId, static_cast<uint16_t>(0x109C));

        // 2. RomPatcher::patchRomFile atomic save round-trip
        const QString romPath = tmp.filePath(QStringLiteral("patchme.bin"));
        const QString ipsPath = tmp.filePath(QStringLiteral("fix.ips"));
        {
            QFile rf(romPath);
            QVERIFY(rf.open(QIODevice::WriteOnly));
            rf.write("ABCDEF");
            rf.close();

            QFile pf(ipsPath);
            QVERIFY(pf.open(QIODevice::WriteOnly));
            QByteArray ips("PATCH");
            ips.append("\x00\x00\x01\x00\x02XYEOF", 10);
            pf.write(ips);
            pf.close();
        }
        QVERIFY2(RomPatcher::patchRomFile(romPath, ipsPath, &err), qPrintable(err));
        QFile rfCheck(romPath);
        QVERIFY(rfCheck.open(QIODevice::ReadOnly));
        QCOMPARE(rfCheck.readAll(), QByteArray("AXYDEF"));
    }

    void testGameGenieDatabaseAndFirmwareListAndDesktopFields() {
        // 1. GameGenie::parseDatabaseXml
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString xmlPath = tmp.filePath(QStringLiteral("GameGenieDB.xml"));
        {
            QFile xf(xmlPath);
            QVERIFY(xf.open(QIODevice::WriteOnly));
            xf.write(
                "<database>\n"
                "  <game code=\"CLV-H-TEST1\" name=\"Test Game\">\n"
                "    <gamegenie code=\"sxiopo\" description=\"Infinite lives\" />\n"
                "    <gamegenie code=\"AEUSGZAP\" description=\"Rapid fire\" />\n"
                "  </game>\n"
                "</database>\n");
            xf.close();
        }
        const auto entries = GameGenie::parseDatabaseXml(xmlPath, QStringLiteral("clv-h-test1"));
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries[0].code, QStringLiteral("SXIOPO"));
        QCOMPARE(entries[0].description, QStringLiteral("Infinite lives"));
        QCOMPARE(entries[1].code, QStringLiteral("AEUSGZAP"));
        QCOMPARE(entries[1].description, QStringLiteral("Rapid fire"));
        QVERIFY(GameGenie::parseDatabaseXml(xmlPath, QStringLiteral("CLV-H-MISSING")).isEmpty());

        // 2. ConsoleToolsTasks::parseFirmwareListOutput
        const QString findOut = QStringLiteral(
            "/media/hakchi/firmware/snes_eur.hsqs\n"
            "/var/lib/hakchi/firmware/nes_usa.hsqs\n"
            "/media/hakchi/firmware/snes_eur.hsqs\n"
            "/media/hakchi/not_a_firmware.txt\n");
        const auto fws = ConsoleToolsTasks::parseFirmwareListOutput(
            findOut, QStringLiteral("/var/lib/hakchi/firmware/nes_usa.hsqs"));
        QCOMPARE(fws.size(), 3);
        QCOMPARE(fws[0].path, QStringLiteral("_nand_"));
        QVERIFY(!fws[0].current);
        QCOMPARE(fws[1].path, QStringLiteral("/media/hakchi/firmware/snes_eur.hsqs"));
        QVERIFY(!fws[1].current);
        QCOMPARE(fws[2].path, QStringLiteral("/var/lib/hakchi/firmware/nes_usa.hsqs"));
        QVERIFY(fws[2].current);

        // 3. DesktopFile Copyright & Description round-trip
        DesktopFile df;
        df.code = QStringLiteral("CLV-U-TEST1");
        df.name = QStringLiteral("Chrono Trigger");
        df.copyright = QStringLiteral("1995 Square");
        df.description = QStringLiteral("A time-travel RPG.");
        const DesktopFile parsed = DesktopFile::parse(df.serialize(true, false));
        QCOMPARE(parsed.copyright, QStringLiteral("1995 Square"));
        QCOMPARE(parsed.description, QStringLiteral("A time-travel RPG."));
    }

    void testCoverOptionsAutoCompressAndTechInfo() {
        // 1. Centering produces exact 228x204 canvas; non-centered preserves scaled aspect ratio
        QImage wide(200, 100, QImage::Format_RGB32);
        wide.fill(Qt::blue);
        const QImage centered = GameLibrary::prepareCoverImage(wide, 228, 204, true, false);
        QCOMPARE(centered.size(), QSize(228, 204));
        QCOMPARE(centered.pixelColor(0, 0).alpha(), 0); // transparent top padding

        const QImage compressed = GameLibrary::prepareCoverImage(wide, 228, 204, false, true);
        QCOMPARE(compressed.format(), QImage::Format_Indexed8);
        QCOMPARE(compressed.width(), 228);

        // 2. Auto-compress on import compresses RetroArch (.gba) and Canoe (.sfrom)
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        GameLibrary lib(tmp.filePath(QStringLiteral("lib")));

        const QString gbaPath = tmp.filePath(QStringLiteral("TestGba.gba"));
        {
            QFile gf(gbaPath);
            QVERIFY(gf.open(QIODevice::WriteOnly));
            gf.write(QByteArray(65536, '\x22'));
            gf.close();
        }
        const auto gbaEntry = lib.importRom(gbaPath, true, true);
        QVERIFY(lib.isGameCompressed(gbaEntry.code));

        const QString snesPath = tmp.filePath(QStringLiteral("TestSnes.sfc"));
        {
            QFile sf(snesPath);
            QVERIFY(sf.open(QIODevice::WriteOnly));
            sf.write(QByteArray(65536, '\x44'));
            sf.close();
        }
        const auto snesEntry = lib.importRom(snesPath, true, true);
        QVERIFY(lib.isGameCompressed(snesEntry.code));
        const auto* compressedSnes = lib.findByCode(snesEntry.code);
        QVERIFY(compressedSnes != nullptr);
        QVERIFY(compressedSnes->desktop.exec.contains(QStringLiteral(".sfrom.7z")));

        // 3. Technical Info formatting
        ConsoleInfo ci;
        ci.state = ConnectionState::Online;
        ci.ipAddress = QStringLiteral("169.254.13.37");
        ci.detectedConsole = ConsoleType::SNES_USA;
        ci.systemCode = QStringLiteral("snes-usa");
        ci.uniqueId = QStringLiteral("ABC123");
        ci.rawBootVersion = QStringLiteral("1.0.3");
        ci.rawKernelVersion = QStringLiteral("3.4.113");
        ci.rawScriptVersion = QStringLiteral("v1.0.4-126");
        NandInfo nand = NandInfo::parse(QStringLiteral("nandb:rootfs:614400\nnandc:data:409600\n"),
                                        QStringLiteral("4096 64 2048"));
        const QString dump = ConsoleToolsTasks::formatTechnicalInfo(
            ci, nand, {QStringLiteral("clovercon"), QStringLiteral("retroarch")});
        QVERIFY(dump.contains(QStringLiteral("169.254.13.37")));
        QVERIFY(dump.contains(QStringLiteral("ABC123")));
        QVERIFY(dump.contains(QStringLiteral("/dev/nandb")));
        QVERIFY(dump.contains(QStringLiteral("Installed Modules (2)")));
    }

    void testCompressedRomCompatibilityWarnings() {
        auto makeSnesRom = [](const QByteArray& title21, uint8_t chipByte, bool hiRom = false, uint8_t country = 0x01) {
            QByteArray rom(hiRom ? 0x20000 : 0x10000, '\0');
            const int off = hiRom ? 0xFFC0 : 0x7FC0;
            QByteArray padded = title21.left(21);
            while (padded.size() < 21) padded.append(' ');
            std::memcpy(rom.data() + off, padded.constData(), 21);
            rom[off + 21] = static_cast<char>(hiRom ? 0x21 : 0x20);
            rom[off + 22] = static_cast<char>(chipByte);
            rom[off + 25] = static_cast<char>(country);
            rom[off + 28] = static_cast<char>(0xCB);
            rom[off + 29] = static_cast<char>(0xED);
            rom[off + 30] = static_cast<char>(0x34);
            rom[off + 31] = static_cast<char>(0x12);
            return rom;
        };
        auto makeNesRom = [](uint8_t mapper, bool fourScreen = false) {
            QByteArray rom(16 + 16384, '\0');
            rom[0] = 'N';
            rom[1] = 'E';
            rom[2] = 'S';
            rom[3] = 0x1A;
            rom[4] = 1;
            rom[5] = 0;
            rom[6] = static_cast<char>(((mapper & 0x0F) << 4) | (fourScreen ? 0x08 : 0x00));
            rom[7] = static_cast<char>(mapper & 0xF0);
            return rom;
        };
        auto writeFile = [](const QString& path, const QByteArray& data) {
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly)) return false;
            return f.write(data) == data.size();
        };

        const QString canoeChipWarning = QStringLiteral(
            "Canoe does not emulate one or more chips used by this file and it will probably not work without a patch or a RetroArch core.");
        const QString canoeProblemsWarning = QStringLiteral(
            "Canoe has known emulation issues with this file and it will probably not work without a patch or a RetroArch core.");
        const QString canoePalWarning = QStringLiteral(
            "Canoe only runs at 60 Hz and this 50 Hz PAL file will probably fail region checks or run too fast without a patch or a RetroArch core.");
        const QString kachikachiWarning = QStringLiteral(
            "Kachikachi does not emulate one or more mappers used by this file and it will probably not work without a patch or a RetroArch core.");

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        GameLibrary lib(tmp.filePath(QStringLiteral("lib")));

        // 1. Compressed Canoe SFROM (.sfrom.7z): unsupported chip warning survives compression
        const QString sdd1Path = tmp.filePath(QStringLiteral("CompressedSdd1.sfc"));
        QVERIFY(writeFile(sdd1Path, makeSnesRom("COMPRESSED SDD1", 0x45, true)));
        const auto sdd1Entry = lib.importRom(sdd1Path, true, true);
        QVERIFY(lib.isGameCompressed(sdd1Entry.code));
        const auto* sdd1Comp = lib.findByCode(sdd1Entry.code);
        QVERIFY(sdd1Comp != nullptr);
        QVERIFY(sdd1Comp->desktop.exec.contains(QStringLiteral(".sfrom.7z")));
        QCOMPARE(GameLibrary::compatibilityWarning(*sdd1Comp), canoeChipWarning);

        // Decompressing still reports the same warning from the uncompressed ROM.
        QString err;
        QVERIFY2(lib.decompressGame(sdd1Comp->code, &err), qPrintable(err));
        QCOMPARE(GameLibrary::compatibilityWarning(*lib.findByCode(sdd1Comp->code)), canoeChipWarning);

        // 2. Compressed problem game and PAL ROM (.sfrom.7z) keep their warnings
        const QString starPath = tmp.filePath(QStringLiteral("CompressedStarOcean.sfc"));
        QVERIFY(writeFile(starPath, makeSnesRom("Star Ocean", 0x02, true)));
        const auto starEntry = lib.importRom(starPath, true, true);
        QVERIFY(lib.isGameCompressed(starEntry.code));
        QCOMPARE(GameLibrary::compatibilityWarning(*lib.findByCode(starEntry.code)), canoeProblemsWarning);

        const QString palPath = tmp.filePath(QStringLiteral("CompressedPal.sfc"));
        QVERIFY(writeFile(palPath, makeSnesRom("COMPRESSED PAL", 0x02, false, 0x02)));
        const auto palEntry = lib.importRom(palPath, true, true);
        QVERIFY(lib.isGameCompressed(palEntry.code));
        QCOMPARE(GameLibrary::compatibilityWarning(*lib.findByCode(palEntry.code)), canoePalWarning);

        // 3. Compressed .sfc.7z and .smc.7z are inspected too when assigned to Canoe
        const QString sfcPath = tmp.filePath(QStringLiteral("CompressedSfc.sfc"));
        QVERIFY(writeFile(sfcPath, makeSnesRom("COMPRESSED SFC", 0x45, true)));
        const auto sfcEntry = lib.importRom(sfcPath, false, true);
        QVERIFY(lib.isGameCompressed(sfcEntry.code));
        const auto* sfcComp = lib.findByCode(sfcEntry.code);
        QVERIFY(sfcComp != nullptr);
        QVERIFY(sfcComp->desktop.exec.contains(QStringLiteral(".sfc.7z")));
        QCOMPARE(GameLibrary::compatibilityWarning(
                     *sfcComp, QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/%1/%1.sfc.7z").arg(sfcComp->code)),
                 canoeChipWarning);

        const QString smcPath = tmp.filePath(QStringLiteral("CompressedSmc.smc"));
        QVERIFY(writeFile(smcPath, makeSnesRom("COMPRESSED SMC", 0x45, true)));
        const auto smcEntry = lib.importRom(smcPath, false, true);
        QVERIFY(lib.isGameCompressed(smcEntry.code));
        const auto* smcComp = lib.findByCode(smcEntry.code);
        QVERIFY(smcComp != nullptr);
        QVERIFY(smcComp->desktop.exec.contains(QStringLiteral(".smc.7z")));
        QCOMPARE(GameLibrary::compatibilityWarning(
                     *smcComp, QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/%1/%1.smc.7z").arg(smcComp->code)),
                 canoeChipWarning);

        // 4. Compressed NES ROM (.nes.7z) on NES console: mapper warning survives compression
        lib.setConsoleType(ConsoleType::NES);
        const QString vrc6Path = tmp.filePath(QStringLiteral("CompressedVrc6.nes"));
        QVERIFY(writeFile(vrc6Path, makeNesRom(24)));
        const auto vrc6Entry = lib.importRom(vrc6Path, true, true);
        QVERIFY(lib.isGameCompressed(vrc6Entry.code));
        const auto* vrc6Comp = lib.findByCode(vrc6Entry.code);
        QVERIFY(vrc6Comp != nullptr);
        QVERIFY(vrc6Comp->desktop.exec.contains(QStringLiteral(".nes.7z")));
        QCOMPARE(GameLibrary::compatibilityWarning(*vrc6Comp), kachikachiWarning);
        lib.setConsoleType(ConsoleType::SNES_USA);

        // 5. Compressed S-DD1 SFROM with appended .sda payload stays compatible
        QByteArray sfa2Sfrom = GameLibrary::convertSnesRomToSfrom(
            makeSnesRom("STREET FIGHTER ALPHA2", 0x43, true, 0x01));
        const uint32_t sdaOffset = static_cast<uint32_t>(sfa2Sfrom.size());
        sfa2Sfrom.append(QByteArray(4096, '\x70'));
        auto putLe32 = [](char* p, uint32_t v) {
            p[0] = static_cast<char>(v & 0xFFu);
            p[1] = static_cast<char>((v >> 8) & 0xFFu);
            p[2] = static_cast<char>((v >> 16) & 0xFFu);
            p[3] = static_cast<char>((v >> 24) & 0xFFu);
        };
        putLe32(sfa2Sfrom.data() + 0x04, static_cast<uint32_t>(sfa2Sfrom.size()));
        putLe32(sfa2Sfrom.data() + 0x18, sdaOffset);
        const QString sdaPath = tmp.filePath(QStringLiteral("CompressedSda.sfrom"));
        QVERIFY(writeFile(sdaPath, sfa2Sfrom));
        const auto sdaEntry = lib.importRom(sdaPath, true, true);
        QVERIFY(lib.isGameCompressed(sdaEntry.code));
        QVERIFY(GameLibrary::compatibilityWarning(*lib.findByCode(sdaEntry.code)).isEmpty());
    }

    void testRomPresetsAndCompatibilityWarnings() {
        auto makeSnesRom = [](const QByteArray& title21, uint8_t chipByte, bool hiRom = false, uint8_t country = 0x01) {
            QByteArray rom(hiRom ? 0x20000 : 0x10000, '\0');
            const int off = hiRom ? 0xFFC0 : 0x7FC0;
            QByteArray padded = title21.left(21);
            while (padded.size() < 21) padded.append(' ');
            std::memcpy(rom.data() + off, padded.constData(), 21);
            rom[off + 21] = static_cast<char>(hiRom ? 0x21 : 0x20); // RomMakeup
            rom[off + 22] = static_cast<char>(chipByte);            // RomType / chip
            rom[off + 24] = 0x00;                                   // SramSize
            rom[off + 25] = static_cast<char>(country);             // Destination / Region
            // Valid checksum + complement (0x1234 ^ 0xFFFF = 0xEDCB)
            rom[off + 28] = static_cast<char>(0xCB);
            rom[off + 29] = static_cast<char>(0xED);
            rom[off + 30] = static_cast<char>(0x34);
            rom[off + 31] = static_cast<char>(0x12);
            return rom;
        };

        // 1. MEGAMAN X2 (CX4 0xF3) -> Preset ID 0x1117 and compatible on Canoe
        const QByteArray mmx2Rom = makeSnesRom("MEGAMAN X2", 0xF3, false);
        const QByteArray mmx2Sfrom = GameLibrary::convertSnesRomToSfrom(mmx2Rom);
        const auto hdr2 = SfromHeader::readFromBytes(mmx2Sfrom);
        QVERIFY(hdr2.has_value());
        QCOMPARE(hdr2->presetId, static_cast<uint16_t>(0x1117));

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        GameLibrary lib(tmp.filePath(QStringLiteral("lib")));

        const QString mmx2Path = tmp.filePath(QStringLiteral("MegaManX2.sfc"));
        {
            QFile f(mmx2Path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(mmx2Rom);
        }
        const auto mmx2Entry = lib.importRom(mmx2Path, true, false);
        QVERIFY(GameLibrary::compatibilityWarning(mmx2Entry).isEmpty());

        // 2. Unsupported SNES chip (S-DD1 0x45) -> Canoe chip warning, clears on Snes9x
        const QString sdd1Path = tmp.filePath(QStringLiteral("Sdd1Game.sfc"));
        {
            QFile f(sdd1Path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeSnesRom("CUSTOM SDD1 GAME", 0x45, true));
        }
        const auto sdd1Entry = lib.importRom(sdd1Path, true, false);
        QCOMPARE(
            GameLibrary::compatibilityWarning(sdd1Entry),
            QStringLiteral("Canoe does not emulate one or more chips used by this file and it will probably not work without a patch or a RetroArch core."));
        QVERIFY(GameLibrary::compatibilityWarning(
                    sdd1Entry, QStringLiteral("/bin/snes9x /var/games/%1/%1.sfrom").arg(sdd1Entry.code))
                    .isEmpty());

        // 3. SNES problemGames ("Star Ocean") -> Canoe known-issue warning, clears on Snes9x
        const QString starOceanPath = tmp.filePath(QStringLiteral("StarOcean.sfc"));
        {
            QFile f(starOceanPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeSnesRom("Star Ocean", 0x02, true));
        }
        const auto starOceanEntry = lib.importRom(starOceanPath, true, false);
        QCOMPARE(
            GameLibrary::compatibilityWarning(starOceanEntry),
            QStringLiteral("Canoe has known emulation issues with this file and it will probably not work without a patch or a RetroArch core."));
        QVERIFY(GameLibrary::compatibilityWarning(
                    starOceanEntry, QStringLiteral("/bin/snes9x /var/games/%1/%1.sfrom").arg(starOceanEntry.code))
                    .isEmpty());

        // 4. NES VRC6 (mapper 24) -> Kachikachi warning, clears on FCEUmm; MMC3 (mapper 4) -> clean
        auto makeNesRom = [](uint8_t mapper, bool fourScreen = false) {
            QByteArray rom(16 + 16384, '\0');
            rom[0] = 'N';
            rom[1] = 'E';
            rom[2] = 'S';
            rom[3] = 0x1A;
            rom[4] = 1; // 16KB PRG
            rom[5] = 0; // CHR RAM
            rom[6] = static_cast<char>(((mapper & 0x0F) << 4) | (fourScreen ? 0x08 : 0x00));
            rom[7] = static_cast<char>(mapper & 0xF0);
            return rom;
        };

        lib.setConsoleType(ConsoleType::NES);
        const QString vrc6Path = tmp.filePath(QStringLiteral("AkumajouDensetsu.nes"));
        {
            QFile f(vrc6Path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeNesRom(24));
        }
        const auto vrc6Entry = lib.importRom(vrc6Path, true, false);
        QCOMPARE(
            GameLibrary::compatibilityWarning(vrc6Entry),
            QStringLiteral("Kachikachi does not emulate one or more mappers used by this file and it will probably not work without a patch or a RetroArch core."));
        QVERIFY(GameLibrary::compatibilityWarning(
                    vrc6Entry, QStringLiteral("/bin/fceumm /var/games/%1/%1.nes").arg(vrc6Entry.code))
                    .isEmpty());

        const QString mmc3Path = tmp.filePath(QStringLiteral("SuperMarioBros3.nes"));
        {
            QFile f(mmc3Path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeNesRom(4, false));
        }
        const auto mmc3Entry = lib.importRom(mmc3Path, true, false);
        QVERIFY(GameLibrary::compatibilityWarning(mmc3Entry).isEmpty());

        const QString fourScreenPath = tmp.filePath(QStringLiteral("Gauntlet.nes"));
        {
            QFile f(fourScreenPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeNesRom(4, true));
        }
        const auto fourScreenEntry = lib.importRom(fourScreenPath, true, false);
        QCOMPARE(
            GameLibrary::compatibilityWarning(fourScreenEntry),
            QStringLiteral("Kachikachi does not emulate one or more mappers used by this file and it will probably not work without a patch or a RetroArch core."));
        lib.setConsoleType(ConsoleType::SNES_USA);

        // 5. 50 Hz PAL SNES ROM (country = 0x02 Europe) warns on Canoe; NTSC (0x00/0x01) is clean;
        //    switching to Snes9x or writing .patched clears the PAL warning.
        const QString palPath = tmp.filePath(QStringLiteral("PalGame.sfc"));
        {
            QFile f(palPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeSnesRom("PAL TEST GAME", 0x00, false, 0x02));
        }
        const auto palEntry = lib.importRom(palPath, true, false);
        QCOMPARE(
            GameLibrary::compatibilityWarning(palEntry),
            QStringLiteral("Canoe only runs at 60 Hz and this 50 Hz PAL file will probably fail region checks or run too fast without a patch or a RetroArch core."));
        QVERIFY(GameLibrary::compatibilityWarning(
                    palEntry, QStringLiteral("/bin/snes9x /var/games/%1/%1.sfrom").arg(palEntry.code))
                    .isEmpty());

        const QString jpnPath = tmp.filePath(QStringLiteral("JpnGame.sfc"));
        {
            QFile f(jpnPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(makeSnesRom("NTSC JPN GAME", 0x00, false, 0x00));
        }
        const auto jpnEntry = lib.importRom(jpnPath, true, false);
        QVERIFY(GameLibrary::compatibilityWarning(jpnEntry).isEmpty());

        {
            QFile pf(QDir(palEntry.directory).filePath(QStringLiteral(".patched")));
            QVERIFY(pf.open(QIODevice::WriteOnly));
            pf.write("ntsc-fix.ips\n");
        }
        QVERIFY(GameLibrary::compatibilityWarning(palEntry).isEmpty());

        // 6. Proper VC / SFROM Tool S-DD1 .sfrom (with appended .sda block & h1[0x18] < fileSize) -> no warning
        //    (whereas naive convertSnesRomToSfrom() on S-DD1 0x43/0x45 still warns!)
        QByteArray sfa2Sfrom = GameLibrary::convertSnesRomToSfrom(
            makeSnesRom("STREET FIGHTER ALPHA2", 0x43, true, 0x01));
        const uint32_t sdaOffset = static_cast<uint32_t>(sfa2Sfrom.size());
        sfa2Sfrom.append(QByteArray(4096, '\x70')); // appended pre-decompressed S-DD1 .sda table
        const uint32_t totalSize = static_cast<uint32_t>(sfa2Sfrom.size());
        auto putLe32 = [](char* p, uint32_t v) {
            p[0] = static_cast<char>(v & 0xFFu);
            p[1] = static_cast<char>((v >> 8) & 0xFFu);
            p[2] = static_cast<char>((v >> 16) & 0xFFu);
            p[3] = static_cast<char>((v >> 24) & 0xFFu);
        };
        putLe32(sfa2Sfrom.data() + 0x04, totalSize);
        putLe32(sfa2Sfrom.data() + 0x18, sdaOffset);

        const QString sfa2VcPath = tmp.filePath(QStringLiteral("Sfa2Vc.sfrom"));
        {
            QFile f(sfa2VcPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(sfa2Sfrom);
        }
        const auto sfa2VcEntry = lib.importRom(sfa2VcPath, true, false);
        QVERIFY(GameLibrary::compatibilityWarning(sfa2VcEntry).isEmpty());

        // 7. ExHiROM (> 4 MB) header detection at 0x40FFC0 takes precedence over stale 0x7FC0 header
        QByteArray exHiRom(0x420000, '\0');
        // Stale unsupported-chip header at LoROM 0x7FC0
        const QByteArray staleLo = makeSnesRom("STALE SDD1", 0x45, false, 0x01);
        std::memcpy(exHiRom.data() + 0x7FC0, staleLo.constData() + 0x7FC0, 32);
        // Valid ExHiROM header at 0x40FFC0 with mapMode=0x35 and supported chip=0x02
        const int exOff = 0x40FFC0;
        const QByteArray exTitle = QByteArray("DECOMPRESSED EXHIROM ").left(21);
        std::memcpy(exHiRom.data() + exOff, exTitle.constData(), 21);
        exHiRom[exOff + 21] = 0x35; // ExHiROM
        exHiRom[exOff + 22] = 0x02; // ROM + RAM + Battery (supported)
        exHiRom[exOff + 25] = 0x01; // USA
        exHiRom[exOff + 28] = static_cast<char>(0xCB);
        exHiRom[exOff + 29] = static_cast<char>(0xED);
        exHiRom[exOff + 30] = static_cast<char>(0x34);
        exHiRom[exOff + 31] = static_cast<char>(0x12);

        const QString exHiPath = tmp.filePath(QStringLiteral("ExHiDecompressed.sfc"));
        {
            QFile f(exHiPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(exHiRom);
        }
        const auto exHiEntry = lib.importRom(exHiPath, true, false);
        QVERIFY(GameLibrary::compatibilityWarning(exHiEntry).isEmpty());
    }

    void testAutoPatchOnImport() {
        auto makeSimpleIps = [](uint32_t offset, const QByteArray& bytes) {
            QByteArray ips("PATCH", 5);
            ips.append(static_cast<char>((offset >> 16) & 0xFF));
            ips.append(static_cast<char>((offset >> 8) & 0xFF));
            ips.append(static_cast<char>(offset & 0xFF));
            ips.append(static_cast<char>((bytes.size() >> 8) & 0xFF));
            ips.append(static_cast<char>(bytes.size() & 0xFF));
            ips.append(bytes);
            ips.append("EOF", 3);
            return ips;
        };

        auto makeSnesRom = [](const QByteArray& title21, uint8_t chipByte) {
            QByteArray rom(0x20000, '\0');
            const int off = 0xFFC0;
            QByteArray padded = title21.left(21);
            while (padded.size() < 21) padded.append(' ');
            std::memcpy(rom.data() + off, padded.constData(), 21);
            rom[off + 21] = 0x21;
            rom[off + 22] = static_cast<char>(chipByte);
            rom[off + 28] = static_cast<char>(0xCB);
            rom[off + 29] = static_cast<char>(0xED);
            rom[off + 30] = static_cast<char>(0x34);
            rom[off + 31] = static_cast<char>(0x12);
            return rom;
        };

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString patchesDir = tmp.filePath(QStringLiteral("patches"));
        QVERIFY(QDir().mkpath(patchesDir));

        GameLibrary lib(tmp.filePath(QStringLiteral("lib")));
        lib.setCustomPatchesDir(patchesDir);
        lib.setAutoPatchOnImport(true);

        // 1. problemGames SNES ROM ("Star Ocean", chip 0x02) patched by <crc32>-test.ips
        const QByteArray starRom = makeSnesRom("Star Ocean", 0x02);
        const uint32_t starCrc = DesktopFile::computeCrc32(starRom);
        const QString starExpectedCode = DesktopFile::generateClvCode(starCrc, 'U');
        const QString starPatchName =
            QStringLiteral("%1-test.ips").arg(starCrc, 8, 16, QLatin1Char('0'));
        {
            QFile pf(QDir(patchesDir).filePath(starPatchName));
            QVERIFY(pf.open(QIODevice::WriteOnly));
            pf.write(makeSimpleIps(0x0010, QByteArray("\xDE\xAD\xBE\xEF", 4)));
        }
        const QString starPath = tmp.filePath(QStringLiteral("StarOcean.sfc"));
        {
            QFile rf(starPath);
            QVERIFY(rf.open(QIODevice::WriteOnly));
            rf.write(starRom);
        }

        const auto starEntry = lib.importRom(starPath, true, false);
        QCOMPARE(starEntry.code, starExpectedCode);
        QVERIFY(QFile::exists(QDir(starEntry.directory).filePath(QStringLiteral(".patched"))));
        {
            QFile sf(QDir(starEntry.directory).filePath(starEntry.code + QStringLiteral(".sfrom")));
            QVERIFY(sf.open(QIODevice::ReadOnly));
            const QByteArray sfromBytes = sf.readAll();
            QCOMPARE(sfromBytes.mid(48 + 0x0010, 4), QByteArray("\xDE\xAD\xBE\xEF", 4));
        }
        // problemGames warning cleared because .patched exists
        QVERIFY(GameLibrary::compatibilityWarning(starEntry).isEmpty());

        // 2. Unsupported-chip SNES ROM (S-DD1 0x45) still warns even when patched
        const QByteArray sdd1Rom = makeSnesRom("SDD1 PATCHED", 0x45);
        const uint32_t sdd1Crc = DesktopFile::computeCrc32(sdd1Rom);
        {
            QFile pf(QDir(patchesDir).filePath(
                QStringLiteral("%1-sdd1.ips").arg(sdd1Crc, 8, 16, QLatin1Char('0'))));
            QVERIFY(pf.open(QIODevice::WriteOnly));
            pf.write(makeSimpleIps(0x0020, QByteArray("\x42", 1)));
        }
        const QString sdd1Path = tmp.filePath(QStringLiteral("Sdd1Patched.sfc"));
        {
            QFile rf(sdd1Path);
            QVERIFY(rf.open(QIODevice::WriteOnly));
            rf.write(sdd1Rom);
        }
        const auto sdd1Entry = lib.importRom(sdd1Path, true, false);
        QVERIFY(QFile::exists(QDir(sdd1Entry.directory).filePath(QStringLiteral(".patched"))));
        QCOMPARE(
            GameLibrary::compatibilityWarning(sdd1Entry),
            QStringLiteral("Canoe does not emulate one or more chips used by this file and it will probably not work without a patch or a RetroArch core."));

        // 3. NES ROM matched by inner PRG+CHR CRC32 (after 16-byte iNES header) patching mapper 24 -> mapper 4
        QByteArray nesRom(16 + 16384, '\x11');
        nesRom[0] = 'N';
        nesRom[1] = 'E';
        nesRom[2] = 'S';
        nesRom[3] = 0x1A;
        nesRom[4] = 1;
        nesRom[5] = 0;
        nesRom[6] = static_cast<char>((24 & 0x0F) << 4);
        nesRom[7] = static_cast<char>(24 & 0xF0);
        for (int i = 8; i < 16; ++i) nesRom[i] = 0;

        const uint32_t nesInnerCrc = DesktopFile::computeCrc32(nesRom.mid(16));
        {
            QFile pf(QDir(patchesDir).filePath(
                QStringLiteral("%1-mmc3.ips").arg(nesInnerCrc, 8, 16, QLatin1Char('0'))));
            QVERIFY(pf.open(QIODevice::WriteOnly));
            // Patch iNES flags6/flags7 at offset 6..7 from mapper 24 to mapper 4
            pf.write(makeSimpleIps(6, QByteArray("\x40\x00", 2)));
        }
        const QString nesPath = tmp.filePath(QStringLiteral("MapperFix.nes"));
        {
            QFile rf(nesPath);
            QVERIFY(rf.open(QIODevice::WriteOnly));
            rf.write(nesRom);
        }
        const auto nesEntry = lib.importRom(nesPath, true, false);
        QVERIFY(QFile::exists(QDir(nesEntry.directory).filePath(QStringLiteral(".patched"))));
        QVERIFY(GameLibrary::compatibilityWarning(nesEntry).isEmpty());

        // 4. NES ROM matched by inner PRG+CHR CRC32 with a BPS1 patch targeting headerless PRG+CHR
        auto encodeBpsNum = [](QByteArray& out, uint64_t data) {
            while (true) {
                uint8_t x = static_cast<uint8_t>(data & 0x7Fu);
                data >>= 7;
                if (data == 0) {
                    out.append(static_cast<char>(0x80u | x));
                    break;
                }
                out.append(static_cast<char>(x));
                --data;
            }
        };
        auto appendLe32 = [](QByteArray& out, uint32_t v) {
            out.append(static_cast<char>(v & 0xFFu));
            out.append(static_cast<char>((v >> 8) & 0xFFu));
            out.append(static_cast<char>((v >> 16) & 0xFFu));
            out.append(static_cast<char>((v >> 24) & 0xFFu));
        };

        QByteArray nesBpsRom(16 + 16384, '\x22');
        nesBpsRom[0] = 'N';
        nesBpsRom[1] = 'E';
        nesBpsRom[2] = 'S';
        nesBpsRom[3] = 0x1A;
        nesBpsRom[4] = 1;
        nesBpsRom[5] = 0;
        nesBpsRom[6] = 0x40; // mapper 4
        nesBpsRom[7] = 0x00;
        for (int i = 8; i < 16; ++i) nesBpsRom[i] = 0;

        const QByteArray innerSrc = nesBpsRom.mid(16);
        QByteArray innerDst = innerSrc;
        innerDst[0] = '\x77';
        innerDst[1] = '\x88';
        QByteArray bps("BPS1", 4);
        encodeBpsNum(bps, static_cast<uint64_t>(innerSrc.size()));
        encodeBpsNum(bps, static_cast<uint64_t>(innerDst.size()));
        encodeBpsNum(bps, 0); // metadata length
        // TargetRead 2 bytes ("\x77\x88"), then SourceRead remaining bytes
        encodeBpsNum(bps, ((2ull - 1ull) << 2) | 1ull);
        bps.append("\x77\x88", 2);
        encodeBpsNum(bps, ((static_cast<uint64_t>(innerSrc.size() - 2) - 1ull) << 2) | 0ull);
        appendLe32(bps, DesktopFile::computeCrc32(innerSrc));
        appendLe32(bps, DesktopFile::computeCrc32(innerDst));
        appendLe32(bps, DesktopFile::computeCrc32(bps));

        const uint32_t nesBpsInnerCrc = DesktopFile::computeCrc32(innerSrc);
        {
            QFile pf(QDir(patchesDir).filePath(
                QStringLiteral("%1-headerless.bps").arg(nesBpsInnerCrc, 8, 16, QLatin1Char('0'))));
            QVERIFY(pf.open(QIODevice::WriteOnly));
            pf.write(bps);
        }
        const QString nesBpsPath = tmp.filePath(QStringLiteral("HeaderlessBps.nes"));
        {
            QFile rf(nesBpsPath);
            QVERIFY(rf.open(QIODevice::WriteOnly));
            rf.write(nesBpsRom);
        }
        const auto nesBpsEntry = lib.importRom(nesBpsPath, true, false);
        QVERIFY(QFile::exists(QDir(nesBpsEntry.directory).filePath(QStringLiteral(".patched"))));
        {
            QFile outNes(QDir(nesBpsEntry.directory).filePath(nesBpsEntry.code + QStringLiteral(".nes")));
            QVERIFY(outNes.open(QIODevice::ReadOnly));
            const QByteArray bytes = outNes.readAll();
            QCOMPARE(bytes.left(4), QByteArray("NES\x1a", 4));
            QCOMPARE(bytes.mid(16, 2), QByteArray("\x77\x88", 2));
        }

        // 5. RomPatcher::patchRomFile on .sfrom with appended S-DD1 .sda payload preserves .sda & shifts offsets
        QByteArray sdaSfrom = GameLibrary::convertSnesRomToSfrom(makeSnesRom("STREET FIGHTER ALPHA2", 0x43));
        const uint32_t origRomSize = 0x20000;
        const uint32_t origSdaOff = static_cast<uint32_t>(sdaSfrom.size());
        const QByteArray sdaPayload = QByteArray("SDA_MAGIC_BLOCK", 15) + QByteArray(1009, '\x5A');
        sdaSfrom.append(sdaPayload);
        auto setLe32 = [](char* p, uint32_t v) {
            p[0] = static_cast<char>(v & 0xFFu);
            p[1] = static_cast<char>((v >> 8) & 0xFFu);
            p[2] = static_cast<char>((v >> 16) & 0xFFu);
            p[3] = static_cast<char>((v >> 24) & 0xFFu);
        };
        auto getLe32 = [](const char* p) -> uint32_t {
            const auto* u = reinterpret_cast<const uint8_t*>(p);
            return static_cast<uint32_t>(u[0]) | (static_cast<uint32_t>(u[1]) << 8)
                   | (static_cast<uint32_t>(u[2]) << 16) | (static_cast<uint32_t>(u[3]) << 24);
        };
        setLe32(sdaSfrom.data() + 0x04, static_cast<uint32_t>(sdaSfrom.size()));
        setLe32(sdaSfrom.data() + 0x18, origSdaOff);

        const QString sdaGameDir = tmp.filePath(QStringLiteral("sda_game"));
        QVERIFY(QDir().mkpath(sdaGameDir));
        const QString sdaSfromPath = QDir(sdaGameDir).filePath(QStringLiteral("CLV-U-SDAT1.sfrom"));
        {
            QFile sf(sdaSfromPath);
            QVERIFY(sf.open(QIODevice::WriteOnly));
            sf.write(sdaSfrom);
        }
        // Expanding IPS patch: writes 16 bytes at end of ROM (+16 bytes delta)
        const QString expandIpsPath = tmp.filePath(QStringLiteral("expand.ips"));
        {
            QFile pf(expandIpsPath);
            QVERIFY(pf.open(QIODevice::WriteOnly));
            pf.write(makeSimpleIps(origRomSize, QByteArray(16, '\xCC')));
        }
        QString patchErr;
        QVERIFY2(RomPatcher::patchRomFile(sdaSfromPath, expandIpsPath, &patchErr), qPrintable(patchErr));
        {
            QFile sf(sdaSfromPath);
            QVERIFY(sf.open(QIODevice::ReadOnly));
            const QByteArray patchedSfrom = sf.readAll();
            QCOMPARE(getLe32(patchedSfrom.constData() + 0x04), static_cast<uint32_t>(patchedSfrom.size()));
            QCOMPARE(getLe32(patchedSfrom.constData() + 0x0C), 48u + origRomSize + 16u);
            QCOMPARE(getLe32(patchedSfrom.constData() + 0x14), 48u + origRomSize + 16u);
            const uint32_t newSdaOff = getLe32(patchedSfrom.constData() + 0x18);
            QCOMPARE(newSdaOff, origSdaOff + 16u);
            QCOMPARE(patchedSfrom.mid(static_cast<qsizetype>(newSdaOff)), sdaPayload);
            auto h2 = SfromHeader::readFromBytes(patchedSfrom);
            QVERIFY(h2.has_value());
            QCOMPARE(h2->romSize, origRomSize + 16u);
        }
        GameEntry sdaEntry;
        sdaEntry.code = QStringLiteral("CLV-U-SDAT1");
        sdaEntry.directory = sdaGameDir;
        sdaEntry.desktop.exec = QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/CLV-U-SDAT1/CLV-U-SDAT1.sfrom");
        QVERIFY(GameLibrary::compatibilityWarning(sdaEntry).isEmpty());
    }

    void testMissingCoreModuleReminder() {
        const QString canoeExec = QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/CLV-U-12345/CLV-U-12345.sfrom");
        const QString kachiExec = QStringLiteral("/bin/clover-kachikachi-wr /var/games/CLV-H-12345/CLV-H-12345.nes");
        const QString snes9xExec = QStringLiteral("/bin/snes9x2010 /var/games/CLV-U-12345/CLV-U-12345.sfc");
        const QString genExec = QStringLiteral("/bin/genesis-plus-gx /var/games/CLV-G-12345/CLV-G-12345.md");
        const QString faustExec = QStringLiteral("/bin/faust /var/games/CLV-U-12345/CLV-U-12345.sfc");

        // Built-in cores never show a Mod Hub reminder
        QVERIFY(CoreRegistry::missingCoreModuleReminder(canoeExec, {}, {}).isEmpty());
        QVERIFY(CoreRegistry::missingCoreModuleReminder(kachiExec, {}, {}).isEmpty());

        // Missing both RetroArch and core
        QCOMPARE(CoreRegistry::missingCoreModuleReminder(snes9xExec, {}, {}),
                 QStringLiteral("Requires RetroArch and this core's module from the Mod Hub."));

        // RetroArch installed via /bin, core missing
        QCOMPARE(CoreRegistry::missingCoreModuleReminder(genExec, {QStringLiteral("retroarch-clover")}, {}),
                 QStringLiteral("Requires this core's module from the Mod Hub."));

        // Core installed via hmod, RetroArch missing
        QCOMPARE(CoreRegistry::missingCoreModuleReminder(genExec, {}, {QStringLiteral("km_genesis_plus_gx")}),
                 QStringLiteral("Requires RetroArch from the Mod Hub."));

        // Both installed via /bin -> empty reminder
        QVERIFY(CoreRegistry::missingCoreModuleReminder(
                    snes9xExec,
                    {QStringLiteral("retroarch"), QStringLiteral("snes9x2010")},
                    {})
                    .isEmpty());

        // Both installed via installedHmods (normalized -/_ matching) -> empty reminder
        QVERIFY(CoreRegistry::missingCoreModuleReminder(
                    genExec,
                    {},
                    {QStringLiteral("retroarch_184_ozone"), QStringLiteral("km_genesis_plus_gx")})
                    .isEmpty());
        QVERIFY(CoreRegistry::missingCoreModuleReminder(
                    faustExec,
                    {},
                    {QStringLiteral("retroarch_184_ozone"), QStringLiteral("km_mednafen_supafaust")})
                    .isEmpty());

        // snes9x must NOT falsely match snes9x2010 / snes9x2018, but MUST match km_snes9x / km_snes9x_xtreme
        const QString snes9xPlainExec = QStringLiteral("/bin/snes9x /var/games/CLV-U-12345/CLV-U-12345.sfc");
        QCOMPARE(CoreRegistry::missingCoreModuleReminder(
                     snes9xPlainExec,
                     {},
                     {QStringLiteral("retroarch"), QStringLiteral("snes9x2010")}),
                 QStringLiteral("Requires this core's module from the Mod Hub."));
        QVERIFY(CoreRegistry::missingCoreModuleReminder(
                    snes9xPlainExec,
                    {},
                    {QStringLiteral("retroarch"), QStringLiteral("km_snes9x")})
                    .isEmpty());
        QVERIFY(CoreRegistry::missingCoreModuleReminder(
                    snes9xPlainExec,
                    {},
                    {QStringLiteral("retroarch"), QStringLiteral("km_snes9x_xtreme")})
                    .isEmpty());
    }

    void testCompatibleCoresForGame() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        auto idsOf = [](const QVector<CoreInfo>& cores) {
            QStringList ids;
            for (const auto& c : cores) ids.append(c.id);
            return ids;
        };

        // 1. .sfrom -> only SNES cores (Canoe + 4 SNES RetroArch cores)
        const QString snesDir = tmp.filePath(QStringLiteral("CLV-U-SNES1"));
        QVERIFY(QDir().mkpath(snesDir));
        {
            QFile f(QDir(snesDir).filePath(QStringLiteral("CLV-U-SNES1.sfrom")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("sfrom");
        }
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(QStringLiteral("CLV-U-SNES1"), snesDir, {})),
                 (QStringList{QStringLiteral("canoe"), QStringLiteral("snes9x2010"),
                              QStringLiteral("snes9x2018"), QStringLiteral("snes9x"), QStringLiteral("faust")}));

        // 2. Compressed .sfrom.7z -> still only SNES cores
        const QString snes7zDir = tmp.filePath(QStringLiteral("CLV-U-SNES2"));
        QVERIFY(QDir().mkpath(snes7zDir));
        {
            QFile f(QDir(snes7zDir).filePath(QStringLiteral("CLV-U-SNES2.sfrom.7z")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("7z");
        }
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(QStringLiteral("CLV-U-SNES2"), snes7zDir, {})),
                 (QStringList{QStringLiteral("canoe"), QStringLiteral("snes9x2010"),
                              QStringLiteral("snes9x2018"), QStringLiteral("snes9x"), QStringLiteral("faust")}));

        // 3. .nes and .nes.7z -> only Kachikachi + FCEUmm + Nestopia
        const QString nesDir = tmp.filePath(QStringLiteral("CLV-H-NES01"));
        QVERIFY(QDir().mkpath(nesDir));
        {
            QFile f(QDir(nesDir).filePath(QStringLiteral("CLV-H-NES01.nes")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("nes");
        }
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(QStringLiteral("CLV-H-NES01"), nesDir, {})),
                 (QStringList{QStringLiteral("kachikachi"), QStringLiteral("fceumm"), QStringLiteral("nestopia")}));

        const QString nes7zDir = tmp.filePath(QStringLiteral("CLV-H-NES02"));
        QVERIFY(QDir().mkpath(nes7zDir));
        {
            QFile f(QDir(nes7zDir).filePath(QStringLiteral("CLV-H-NES02.nes.7z")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("7z");
        }
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(QStringLiteral("CLV-H-NES02"), nes7zDir, {})),
                 (QStringList{QStringLiteral("kachikachi"), QStringLiteral("fceumm"), QStringLiteral("nestopia")}));

        // 4. CLV-U- fallback when .7z has no inner extension
        const QString fallbackDir = tmp.filePath(QStringLiteral("CLV-U-FALL1"));
        QVERIFY(QDir().mkpath(fallbackDir));
        {
            QFile f(QDir(fallbackDir).filePath(QStringLiteral("CLV-U-FALL1.7z")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("7z");
        }
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(QStringLiteral("CLV-U-FALL1"), fallbackDir, {})),
                 (QStringList{QStringLiteral("canoe"), QStringLiteral("snes9x2010"),
                              QStringLiteral("snes9x2018"), QStringLiteral("snes9x"), QStringLiteral("faust")}));

        // 5. Custom app CLV-Z- with no ROM -> allCores()
        QCOMPARE(CoreRegistry::compatibleCoresForGame(QStringLiteral("CLV-Z-APP01"), {}, QStringLiteral("/bin/sh")).size(),
                 CoreRegistry::allCores().size());
    }

    void testConsoleAwareCoreSelection() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        auto idsOf = [](const QVector<CoreInfo>& cores) {
            QStringList ids;
            for (const auto& c : cores) ids.append(c.id);
            return ids;
        };

        // 1. Importing .nes on SNES_USA defaults to FCEUmm (not Kachikachi)
        QByteArray nesRom(16 + 16384, '\0');
        nesRom[0] = 'N';
        nesRom[1] = 'E';
        nesRom[2] = 'S';
        nesRom[3] = 0x1A;
        nesRom[4] = 1;
        const QString nesPath = tmp.filePath(QStringLiteral("CrossNes.nes"));
        {
            QFile f(nesPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(nesRom);
        }

        GameLibrary snesLib(tmp.filePath(QStringLiteral("snes_lib")));
        snesLib.setConsoleType(ConsoleType::SNES_USA);
        const auto nesOnSnes = snesLib.importRom(nesPath, true, false);
        QVERIFY(nesOnSnes.desktop.exec.startsWith(QStringLiteral("/bin/fceumm ")));
        QVERIFY(QFile::exists(QDir(nesOnSnes.directory).filePath(nesOnSnes.code + QStringLiteral(".nes"))));

        // 2. Importing .sfc on NES defaults to snes9x2010 and does NOT convert to .sfrom
        QByteArray snesRom(0x10000, '\0');
        std::memcpy(snesRom.data() + 0x7FC0, "CROSS SNES TEST      ", 21);
        snesRom[0x7FC0 + 21] = 0x20;
        snesRom[0x7FC0 + 25] = 0x01;
        snesRom[0x7FC0 + 28] = static_cast<char>(0xCB);
        snesRom[0x7FC0 + 29] = static_cast<char>(0xED);
        snesRom[0x7FC0 + 30] = static_cast<char>(0x34);
        snesRom[0x7FC0 + 31] = static_cast<char>(0x12);
        const QString sfcPath = tmp.filePath(QStringLiteral("CrossSnes.sfc"));
        {
            QFile f(sfcPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(snesRom);
        }

        GameLibrary nesLib(tmp.filePath(QStringLiteral("nes_lib")));
        nesLib.setConsoleType(ConsoleType::NES);
        const auto sfcOnNes = nesLib.importRom(sfcPath, true, false);
        QVERIFY(sfcOnNes.desktop.exec.startsWith(QStringLiteral("/bin/snes9x2010 ")));
        QVERIFY(QFile::exists(QDir(sfcOnNes.directory).filePath(sfcOnNes.code + QStringLiteral(".sfc"))));
        QVERIFY(!QFile::exists(QDir(sfcOnNes.directory).filePath(sfcOnNes.code + QStringLiteral(".sfrom"))));

        // 3. compatibleCoresForGame excludes unavailable built-ins unless dualboot binary is present
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(
                     nesOnSnes.code, nesOnSnes.directory, nesOnSnes.desktop.exec, ConsoleType::SNES_USA)),
                 (QStringList{QStringLiteral("fceumm"), QStringLiteral("nestopia")}));
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(
                     nesOnSnes.code, nesOnSnes.directory, nesOnSnes.desktop.exec,
                     ConsoleType::SNES_USA, {QStringLiteral("clover-kachikachi-wr")})),
                 (QStringList{QStringLiteral("kachikachi"), QStringLiteral("fceumm"), QStringLiteral("nestopia")}));

        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(
                     sfcOnNes.code, sfcOnNes.directory, sfcOnNes.desktop.exec, ConsoleType::NES)),
                 (QStringList{QStringLiteral("snes9x2010"), QStringLiteral("snes9x2018"),
                              QStringLiteral("snes9x"), QStringLiteral("faust")}));
        QCOMPARE(idsOf(CoreRegistry::compatibleCoresForGame(
                     sfcOnNes.code, sfcOnNes.directory, sfcOnNes.desktop.exec,
                     ConsoleType::NES, {QStringLiteral("clover-canoe-shvc-wr")})),
                 (QStringList{QStringLiteral("canoe"), QStringLiteral("snes9x2010"),
                              QStringLiteral("snes9x2018"), QStringLiteral("snes9x"), QStringLiteral("faust")}));

        // 4. ConsoleType::Unknown allows both built-ins
        QCOMPARE(CoreRegistry::defaultCoreForExtension(QStringLiteral("nes"), ConsoleType::Unknown)->id,
                 QStringLiteral("kachikachi"));
        QCOMPARE(CoreRegistry::defaultCoreForExtension(QStringLiteral("sfc"), ConsoleType::Unknown)->id,
                 QStringLiteral("canoe"));

        // 5. missingCoreModuleReminder warns when unavailable built-in is assigned, clears on dualboot
        const QString kachiExec = QStringLiteral("/bin/clover-kachikachi-wr /var/games/CLV-H-12345/CLV-H-12345.nes");
        const QString canoeExec = QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/CLV-U-12345/CLV-U-12345.sfrom");
        QCOMPARE(CoreRegistry::missingCoreModuleReminder(kachiExec, {}, {}, ConsoleType::SNES_USA),
                 QStringLiteral("Kachikachi is not available on this console; select a RetroArch NES core instead."));
        QVERIFY(CoreRegistry::missingCoreModuleReminder(
                    kachiExec, {QStringLiteral("clover-kachikachi-wr")}, {}, ConsoleType::SNES_USA)
                    .isEmpty());
        QCOMPARE(CoreRegistry::missingCoreModuleReminder(canoeExec, {}, {}, ConsoleType::NES),
                 QStringLiteral("Canoe is not available on this console; select a RetroArch SNES core instead."));
        QVERIFY(CoreRegistry::missingCoreModuleReminder(
                    canoeExec, {QStringLiteral("clover-canoe-shvc-wr")}, {}, ConsoleType::NES)
                    .isEmpty());

        // 6. Multi-file .7z archive: compatibilityWarning extracts only the target ROM entry
        //    (extra files inside the archive must not concatenate and fool S-DD1 payload detection)
        QProcess check7z;
        check7z.start(QStringLiteral("7z"), {QStringLiteral("--help")});
        if (check7z.waitForFinished(3000) && check7z.exitCode() == 0) {
            const QString multiDir = tmp.filePath(QStringLiteral("CLV-U-MLT7Z"));
            QVERIFY(QDir().mkpath(multiDir));
            const QString srcDir = tmp.filePath(QStringLiteral("multi_src"));
            QVERIFY(QDir().mkpath(srcDir));

            QByteArray sdd1Raw(0x20000, '\0');
            std::memcpy(sdd1Raw.data() + 0xFFC0, "MULTI SDD1 TEST      ", 21);
            sdd1Raw[0xFFC0 + 21] = 0x21;
            sdd1Raw[0xFFC0 + 22] = 0x45; // S-DD1 (unsupported without .sda)
            sdd1Raw[0xFFC0 + 25] = 0x01;
            sdd1Raw[0xFFC0 + 28] = static_cast<char>(0xCB);
            sdd1Raw[0xFFC0 + 29] = static_cast<char>(0xED);
            sdd1Raw[0xFFC0 + 30] = static_cast<char>(0x34);
            sdd1Raw[0xFFC0 + 31] = static_cast<char>(0x12);
            const QByteArray naiveSfrom = GameLibrary::convertSnesRomToSfrom(sdd1Raw);

            const QString innerSfrom = QDir(srcDir).filePath(QStringLiteral("CLV-U-MLT7Z.sfrom"));
            const QString extraTxt = QDir(srcDir).filePath(QStringLiteral("readme.txt"));
            {
                QFile f1(innerSfrom);
                QVERIFY(f1.open(QIODevice::WriteOnly));
                f1.write(naiveSfrom);
                QFile f2(extraTxt);
                QVERIFY(f2.open(QIODevice::WriteOnly));
                f2.write(QByteArray(4096, 'X'));
            }
            const QString archivePath = QDir(multiDir).filePath(QStringLiteral("CLV-U-MLT7Z.sfrom.7z"));
            QProcess pack;
            pack.start(QStringLiteral("7z"), {QStringLiteral("a"), QStringLiteral("-y"), archivePath, innerSfrom, extraTxt});
            QVERIFY(pack.waitForFinished(10000) && pack.exitCode() == 0);

            GameEntry multiEntry;
            multiEntry.code = QStringLiteral("CLV-U-MLT7Z");
            multiEntry.directory = multiDir;
            multiEntry.desktop.exec = QStringLiteral("/bin/clover-canoe-shvc-wr -rom /var/games/CLV-U-MLT7Z/CLV-U-MLT7Z.sfrom.7z");
            QCOMPARE(
                GameLibrary::compatibilityWarning(multiEntry),
                QStringLiteral("Canoe does not emulate one or more chips used by this file and it will probably not work without a patch or a RetroArch core."));
        }
    }

    void testPendingDeletesPersistenceAndPruning() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        GameLibrary lib(tmp.path());
        lib.setIncludeOriginalGames(false);
        const GameEntry app1 = lib.createCustomApp(QStringLiteral("Pending App 1"));
        const GameEntry app2 = lib.createCustomApp(QStringLiteral("Pending App 2"));
        const GameEntry app3 = lib.createCustomApp(QStringLiteral("Pending App 3"));

        // app1 is checked (true), app2 is unchecked (false), app3 is checked (true)
        lib.setSelected(app1.code, true);
        lib.setSelected(app2.code, false);
        lib.setSelected(app3.code, true);

        const QString jsonPath = QDir(tmp.path()).filePath(QStringLiteral(".pending_delete.json"));
        QVERIFY(!QFile::exists(jsonPath));
        QVERIFY(!lib.isPendingDelete(app1.code));
        QVERIFY(lib.pendingDeleteCodes().isEmpty());

        // Mark pending with their prior selection states (unchecking them as onRemoveClicked does)
        lib.setSelected(app1.code, false, false);
        lib.setPendingDelete(app1.code, true, true);
        // Second call must not overwrite already-saved prevSelected
        lib.setPendingDelete(app1.code, true, false);

        lib.setSelected(app2.code, false, false);
        lib.setPendingDelete(app2.code, true, false);

        lib.setSelected(app3.code, false, false);
        lib.setPendingDelete(app3.code, true, true);
        lib.saveSelectionState();

        QVERIFY(QFile::exists(jsonPath));
        QVERIFY(lib.isPendingDelete(app1.code));
        QVERIFY(lib.isPendingDelete(app2.code));
        QVERIFY(lib.isPendingDelete(app3.code));
        QCOMPARE(lib.pendingDeleteCodes().size(), 3);

        // Simulate app restart with a fresh GameLibrary instance
        GameLibrary reloaded(tmp.path());
        reloaded.setIncludeOriginalGames(false);
        reloaded.reload();
        QVERIFY(reloaded.isPendingDelete(app1.code));
        QVERIFY(reloaded.isPendingDelete(app2.code));
        QVERIFY(reloaded.isPendingDelete(app3.code));
        QCOMPARE(reloaded.pendingDeletePreviousSelection(app1.code), true);
        QCOMPARE(reloaded.pendingDeletePreviousSelection(app2.code), false);
        QCOMPARE(reloaded.pendingDeletePreviousSelection(app3.code), true);

        // Removing app3 prunes it from pendingDeletes_
        QVERIFY(reloaded.removeGame(app3.code));
        QVERIFY(!reloaded.isPendingDelete(app3.code));
        QCOMPARE(reloaded.pendingDeleteCodes().size(), 2);
        QVERIFY(QFile::exists(jsonPath));

        // Cancel pending delete on app1 (prevSelected == true) -> restores selected == true
        QVERIFY(reloaded.cancelPendingDelete(app1.code));
        QVERIFY(!reloaded.isPendingDelete(app1.code));
        QVERIFY(reloaded.findByCode(app1.code) && reloaded.findByCode(app1.code)->selected == true);
        QVERIFY(QFile::exists(jsonPath));

        // Cancel pending delete on app2 (prevSelected == false) -> restores selected == false and removes file
        QVERIFY(reloaded.cancelPendingDelete(app2.code));
        QVERIFY(!reloaded.isPendingDelete(app2.code));
        QVERIFY(reloaded.findByCode(app2.code) && reloaded.findByCode(app2.code)->selected == false);
        QVERIFY(reloaded.pendingDeleteCodes().isEmpty());
        QVERIFY(!QFile::exists(jsonPath));
    }

    void testBpsHardening() {
        QByteArray src("ABCDEF");
        const uint32_t srcCrc = static_cast<uint32_t>(
            ::crc32(0, reinterpret_cast<const Bytef*>(src.constData()), src.size()));

        auto encodeVarInt = [](uint64_t val) {
            QByteArray out;
            for (;;) {
                uint8_t x = static_cast<uint8_t>(val & 0x7Fu);
                val >>= 7;
                if (val == 0) {
                    out.append(static_cast<char>(0x80u | x));
                    break;
                }
                out.append(static_cast<char>(x));
                --val;
            }
            return out;
        };

        auto finalizeBps = [&](QByteArray body, uint32_t targetCrc) {
            auto appendLe32 = [&](uint32_t v) {
                char b[4] = {
                    static_cast<char>(v & 0xFFu),
                    static_cast<char>((v >> 8) & 0xFFu),
                    static_cast<char>((v >> 16) & 0xFFu),
                    static_cast<char>((v >> 24) & 0xFFu),
                };
                body.append(b, 4);
            };
            appendLe32(srcCrc);
            appendLe32(targetCrc);
            const uint32_t patchCrc = static_cast<uint32_t>(
                ::crc32(0, reinterpret_cast<const Bytef*>(body.constData()), body.size()));
            appendLe32(patchCrc);
            return body;
        };

        // 1. TargetCopy reading at/ahead of outputOffset must fail (even when within targetSize)
        {
            QByteArray body("BPS1");
            body += encodeVarInt(6); // sourceSize
            body += encodeVarInt(6); // targetSize
            body += encodeVarInt(0); // metadataSize
            // TargetCopy (cmd 3), length 1 -> ((1 - 1) << 2) | 3 = 3, rel = 0 (offset 0 == outputOffset 0)
            body += encodeVarInt(3);
            body += encodeVarInt(0);
            const QByteArray patch = finalizeBps(body, 0u);
            QByteArray out;
            QString err;
            QVERIFY(!RomPatcher::applyBps(src, patch, out, &err));
            QVERIFY(!err.isEmpty());
        }

        // 2. Incomplete output stream must fail before CRC32 even if target CRC matches zero-filled buffer
        {
            QByteArray expected("AB\0\0\0\0", 6);
            const uint32_t expectedCrc = static_cast<uint32_t>(
                ::crc32(0, reinterpret_cast<const Bytef*>(expected.constData()), expected.size()));
            QByteArray body("BPS1");
            body += encodeVarInt(6); // sourceSize
            body += encodeVarInt(6); // targetSize
            body += encodeVarInt(0); // metadataSize
            // SourceRead (cmd 0), length 2 -> ((2 - 1) << 2) | 0 = 4 (stops 4 bytes short)
            body += encodeVarInt(4);
            const QByteArray patch = finalizeBps(body, expectedCrc);
            QByteArray out;
            QString err;
            QVERIFY(!RomPatcher::applyBps(src, patch, out, &err));
            QVERIFY(!err.isEmpty());
        }

        // 3. Huge relative offset in SourceCopy/TargetCopy must fail cleanly without signed overflow
        {
            QByteArray body("BPS1");
            body += encodeVarInt(6);
            body += encodeVarInt(6);
            body += encodeVarInt(0);
            // SourceCopy (cmd 2), length 1 -> 2; rel = (INT64_MAX << 1) -> huge positive delta
            body += encodeVarInt(2);
            body += encodeVarInt(0xFFFFFFFFFFFFFFFEULL);
            const QByteArray patch = finalizeBps(body, 0u);
            QByteArray out;
            QString err;
            QVERIFY(!RomPatcher::applyBps(src, patch, out, &err));
            QVERIFY(!err.isEmpty());
        }

        // 4. Valid RLE TargetCopy (targetRelOffset < outputOffset) succeeds
        {
            QByteArray expected("AAAAAA");
            const uint32_t expectedCrc = static_cast<uint32_t>(
                ::crc32(0, reinterpret_cast<const Bytef*>(expected.constData()), expected.size()));
            QByteArray body("BPS1");
            body += encodeVarInt(6);
            body += encodeVarInt(6);
            body += encodeVarInt(0);
            // TargetRead (cmd 1), length 1 -> 1, literal 'A'
            body += encodeVarInt(1);
            body.append('A');
            // TargetCopy (cmd 3), length 5 -> ((5 - 1) << 2) | 3 = 19, rel = 0 (reads from 0 < outputOffset 1)
            body += encodeVarInt(19);
            body += encodeVarInt(0);
            const QByteArray patch = finalizeBps(body, expectedCrc);
            QByteArray out;
            QString err;
            QVERIFY(RomPatcher::applyBps(src, patch, out, &err));
            QCOMPARE(out, expected);
        }
    }

    void testIsGameModifiedOnRemoteIgnoresHiddenFiles() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString gameDir = tmp.filePath(QStringLiteral("CLV-U-PATCH"));
        QVERIFY(QDir().mkpath(gameDir));

        const QString romPath = QDir(gameDir).filePath(QStringLiteral("game.sfc"));
        {
            QFile f(romPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("ROMDATA12345");
        }
        const QString desktopPath = QDir(gameDir).filePath(QStringLiteral("CLV-U-PATCH.desktop"));
        {
            QFile f(desktopPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[Desktop Entry]\nName=Patched Game\n");
        }
        const QString mainPngPath = QDir(gameDir).filePath(QStringLiteral("CLV-U-PATCH.png"));
        const QString smallPngPath = QDir(gameDir).filePath(QStringLiteral("CLV-U-PATCH_small.png"));
        {
            QImage cover(64, 64, QImage::Format_RGB32);
            cover.fill(Qt::darkBlue);
            QVERIFY(cover.save(mainPngPath, "PNG"));
            QVERIFY(cover.scaled(40, 40).save(smallPngPath, "PNG"));
        }
        // Hidden marker file written by GamesPage::onPatchRomClicked()
        const QString patchedPath = QDir(gameDir).filePath(QStringLiteral(".patched"));
        {
            QFile f(patchedPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("fix.bps\n");
        }

        GameEntry game;
        game.code = QStringLiteral("CLV-U-PATCH");
        game.directory = gameDir;
        game.isOriginal = false;

        RemoteGameFiles remoteFiles;
        auto addRemote = [&](const QString& relName, const QString& absPath) {
            const QFileInfo fi(absPath);
            SyncFileInfo rf;
            rf.relativePath = QStringLiteral("./000/CLV-U-PATCH/%1").arg(relName);
            rf.fileSize = fi.size();
            rf.mtimeUnixSec = fi.lastModified().toSecsSinceEpoch();
            remoteFiles[game.code].insert(relName, rf);
        };
        addRemote(QStringLiteral("game.sfc"), romPath);
        addRemote(QStringLiteral("CLV-U-PATCH.desktop"), desktopPath);
        addRemote(QStringLiteral("CLV-U-PATCH.png"), mainPngPath);
        addRemote(QStringLiteral("CLV-U-PATCH_small.png"), smallPngPath);

        // Hidden .patched file is not uploaded, so game must not be flagged as Modified
        QVERIFY(!SyncTasks::isGameModifiedOnRemote(game, remoteFiles));

        // Adding a visible file (e.g. gamegenie.txt) must flag the game as Modified
        {
            QFile f(QDir(gameDir).filePath(QStringLiteral("gamegenie.txt")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("DD62-37A7\n");
        }
        QVERIFY(SyncTasks::isGameModifiedOnRemote(game, remoteFiles));
    }

    void testResolveOriginalGamesSquashFsPath() {
        // Online SNES Classic uses squashFsPath + originalGamesPath -> /var/squashfs/usr/share/games
        ConsoleInfo snes;
        snes.detectedConsole = ConsoleType::SNES_USA;
        snes.canInteract = true;
        snes.squashFsPath = QStringLiteral("/var/squashfs");
        snes.originalGamesPath = QStringLiteral("/usr/share/games");
        QCOMPARE(SyncTasks::resolveOriginalGamesSquashFsPath(snes),
                 QStringLiteral("/var/squashfs/usr/share/games"));

        // Online NES Classic -> /var/squashfs/usr/share/games/nes/kachikachi
        ConsoleInfo nes;
        nes.detectedConsole = ConsoleType::NES;
        nes.canInteract = true;
        nes.squashFsPath = QStringLiteral("/var/squashfs/");
        nes.originalGamesPath = QStringLiteral("/usr/share/games/nes/kachikachi/");
        QCOMPARE(SyncTasks::resolveOriginalGamesSquashFsPath(nes),
                 QStringLiteral("/var/squashfs/usr/share/games/nes/kachikachi"));

        // Custom squashfs mount point is honored cleanly
        ConsoleInfo custom = snes;
        custom.squashFsPath = QStringLiteral("/var/custom_squashfs");
        QCOMPARE(SyncTasks::resolveOriginalGamesSquashFsPath(custom),
                 QStringLiteral("/var/custom_squashfs/usr/share/games"));

        // Empty or bare "/" squashFsPath must NEVER produce bare "/usr/share/games" (ELOOP)
        ConsoleInfo bareRoot = snes;
        bareRoot.squashFsPath = QStringLiteral("/");
        QCOMPARE(SyncTasks::resolveOriginalGamesSquashFsPath(bareRoot),
                 QStringLiteral("/var/squashfs/usr/share/games"));

        ConsoleInfo emptySq = nes;
        emptySq.squashFsPath.clear();
        QCOMPARE(SyncTasks::resolveOriginalGamesSquashFsPath(emptySq),
                 QStringLiteral("/var/squashfs/usr/share/games/nes/kachikachi"));

        // Traversal segments fall back to canonical gamesSquashFsPath
        ConsoleInfo traversal = snes;
        traversal.originalGamesPath = QStringLiteral("/usr/share/../games");
        QCOMPARE(SyncTasks::resolveOriginalGamesSquashFsPath(traversal),
                 QStringLiteral("/var/squashfs/usr/share/games"));

        // Offline/default ConsoleInfo (canInteract == false) uses detectedConsole default, not stale SNES default
        ConsoleInfo offlineNes;
        offlineNes.detectedConsole = ConsoleType::NES;
        offlineNes.canInteract = false;
        QCOMPARE(SyncTasks::resolveOriginalGamesSquashFsPath(offlineNes),
                 QStringLiteral("/var/squashfs/usr/share/games/nes/kachikachi"));

        // Mega Drive consoles have no Clover CLV-P-* squashfs path
        ConsoleInfo md;
        md.detectedConsole = ConsoleType::MD_USA;
        md.canInteract = true;
        QVERIFY(SyncTasks::resolveOriginalGamesSquashFsPath(md).isEmpty());
    }

    void testOriginalGamesLinkScriptCleansStaleAndLinksSquashFs() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString libDir = tmp.filePath(QStringLiteral("lib"));
        const QString uploadDir = tmp.filePath(QStringLiteral("upload"));
        const QString squashDir = tmp.filePath(QStringLiteral("var_squashfs/usr/share/games"));

        GameLibrary lib(libDir);
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.setIncludeOriginalGames(true);
        lib.reload();

        QStringList origCodes;
        for (const auto& g : lib.games()) {
            if (g.isOriginal) origCodes.push_back(g.code);
        }
        QVERIFY(origCodes.size() >= 3);
        const QString keep1 = origCodes[0];
        const QString keep2 = origCodes[1];
        const QString uncheckedOrig = origCodes[2];

        // Select only keep1 and keep2; leave all other originals unchecked
        for (const auto& g : lib.games()) {
            if (g.isOriginal) {
                lib.setSelected(g.code, g.code == keep1 || g.code == keep2);
            }
        }

        // Populate mock read-only squashfs sources (with .desktop, .sfrom, .png, and autoplay/ dir)
        for (const QString& code : {keep1, keep2, uncheckedOrig}) {
            const QString srcGameDir = squashDir + QLatin1Char('/') + code;
            QVERIFY(QDir().mkpath(srcGameDir + QStringLiteral("/autoplay")));
            {
                QFile f(srcGameDir + QLatin1Char('/') + code + QStringLiteral(".desktop"));
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write("[Desktop Entry]\nName=Original-" + code.toUtf8() + "\n");
            }
            {
                QFile f(srcGameDir + QLatin1Char('/') + code + QStringLiteral(".sfrom"));
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write("SFROMDATA");
            }
            {
                QFile f(srcGameDir + QLatin1Char('/') + code + QStringLiteral(".png"));
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write("PNGDATA");
            }
            {
                QFile f(srcGameDir + QStringLiteral("/autoplay/demo.bin"));
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write("AUTOPLAY");
            }
        }

        // Populate mock console uploadDir with:
        // 1. Self-referencing ELOOP top-level symlink in 000/ for keep1
        // 2. Duplicate top-level symlink in 001/ for keep1
        // 3. Stale Hakchi symlink-only stub directory in 003/ for keep2
        // 4. Stale CloverKit stub directory (copied .desktop + symlinks) in 019/ for uncheckedOrig
        // 5. Real custom game directory CLV-U-KEEP1 (must survive)
        // 6. Real non-symlink PS1 directory CLV-P-12345 + nested symlink (must survive)
        // 7. Linked-export PS1 directory CLV-P-67890 pointing to ../.storage (must survive)
        // 8. Mixed CLV-P-99999 dir with squashfs symlink AND regular non-.desktop file (must survive)
        for (const QString& sub : {QStringLiteral("000"), QStringLiteral("001"),
                                   QStringLiteral("003"), QStringLiteral("019")}) {
            QVERIFY(QDir().mkpath(uploadDir + QLatin1Char('/') + sub));
        }
        const QString eloopPath = uploadDir + QStringLiteral("/000/") + keep1;
        QCOMPARE(::symlink(eloopPath.toUtf8().constData(), eloopPath.toUtf8().constData()), 0);
        const QString dupPath = uploadDir + QStringLiteral("/001/") + keep1;
        QCOMPARE(::symlink((squashDir + QLatin1Char('/') + keep1).toUtf8().constData(),
                           dupPath.toUtf8().constData()), 0);

        // Stale Hakchi symlink-only stub dir in 003/
        const QString staleHakchiStub = uploadDir + QStringLiteral("/003/") + keep2;
        QVERIFY(QDir().mkpath(staleHakchiStub));
        QCOMPARE(::symlink((squashDir + QLatin1Char('/') + keep2 + QStringLiteral("/autoplay")).toUtf8().constData(),
                           (staleHakchiStub + QStringLiteral("/autoplay")).toUtf8().constData()), 0);
        QCOMPARE(::symlink((squashDir + QLatin1Char('/') + keep2 + QLatin1Char('/') + keep2 + QStringLiteral(".desktop")).toUtf8().constData(),
                           (staleHakchiStub + QLatin1Char('/') + keep2 + QStringLiteral(".desktop")).toUtf8().constData()), 0);

        // Stale CloverKit stub dir (regular .desktop + symlinks) in 019/ for uncheckedOrig
        const QString staleCloverStub = uploadDir + QStringLiteral("/019/") + uncheckedOrig;
        QVERIFY(QDir().mkpath(staleCloverStub));
        {
            QFile f(staleCloverStub + QLatin1Char('/') + uncheckedOrig + QStringLiteral(".desktop"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[Desktop Entry]\nName=Stale\n");
        }
        QCOMPARE(::symlink((squashDir + QLatin1Char('/') + uncheckedOrig + QLatin1Char('/') + uncheckedOrig + QStringLiteral(".sfrom")).toUtf8().constData(),
                           (staleCloverStub + QLatin1Char('/') + uncheckedOrig + QStringLiteral(".sfrom")).toUtf8().constData()), 0);

        const QString customDir = uploadDir + QStringLiteral("/000/CLV-U-KEEP1");
        QVERIFY(QDir().mkpath(customDir));
        {
            QFile f(customDir + QStringLiteral("/CLV-U-KEEP1.desktop"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[Desktop Entry]\nName=Custom\n");
        }
        const QString ps1Dir = uploadDir + QStringLiteral("/000/CLV-P-12345");
        QVERIFY(QDir().mkpath(ps1Dir));
        {
            QFile f(ps1Dir + QStringLiteral("/CLV-P-12345.desktop"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[Desktop Entry]\nName=PS1\n");
        }
        {
            QFile f(ps1Dir + QStringLiteral("/CLV-P-12345.pbp"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("PBP");
        }
        const QString nestedPs1Link = ps1Dir + QStringLiteral("/CLV-P-12345.link.pbp");
        QCOMPARE(::symlink("CLV-P-12345.pbp", nestedPs1Link.toUtf8().constData()), 0);

        const QString linkedPs1Dir = uploadDir + QStringLiteral("/000/CLV-P-67890");
        QVERIFY(QDir().mkpath(linkedPs1Dir));
        {
            QFile f(linkedPs1Dir + QStringLiteral("/CLV-P-67890.desktop"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[Desktop Entry]\nName=LinkedPS1\n");
        }
        QCOMPARE(::symlink("../../.storage/CLV-P-67890/CLV-P-67890.pbp",
                           (linkedPs1Dir + QStringLiteral("/CLV-P-67890.pbp")).toUtf8().constData()), 0);

        const QString mixedDir = uploadDir + QStringLiteral("/000/CLV-P-99999");
        QVERIFY(QDir().mkpath(mixedDir));
        {
            QFile f(mixedDir + QStringLiteral("/custom.sfrom"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("USERMOD");
        }
        QCOMPARE(::symlink((squashDir + QLatin1Char('/') + keep1 + QStringLiteral("/autoplay")).toUtf8().constData(),
                           (mixedDir + QStringLiteral("/autoplay")).toUtf8().constData()), 0);

        const QString script = SyncTasks::buildOriginalGamesLinkScript(uploadDir, squashDir, lib, {});
        QVERIFY(!script.isEmpty());
        QVERIFY(script.contains(QStringLiteral("link_orig ") + escapeShellArg(squashDir + QLatin1Char('/') + keep1)));
        QVERIFY(script.contains(QStringLiteral("link_orig ") + escapeShellArg(squashDir + QLatin1Char('/') + keep2)));
        QVERIFY(!script.contains(QStringLiteral("link_orig ") + escapeShellArg(squashDir + QLatin1Char('/') + uncheckedOrig)));

        auto runSh = [](const QStringList& args, const QByteArray& input) -> int {
            QProcess proc;
            proc.start(QStringLiteral("sh"), args);
            if (!proc.waitForStarted(5000)) return -1;
            proc.write(input);
            proc.closeWriteChannel();
            if (!proc.waitForFinished(10000)) return -2;
            return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -3;
        };

        // Syntax check + execute link script + step 4 empty-dir cleanup
        // A missing later source must abort before even the first old entry is removed.
        const QString src = squashDir + QLatin1Char('/') + keep2;
        const QString base = src + QLatin1Char('/') + keep2;
        for (const QString& path : {src, base + QStringLiteral(".desktop"), base + QStringLiteral(".sfrom")}) {
            const QString hidden = path + QStringLiteral(".hidden");
            QVERIFY(QDir().rename(path, hidden));
            const int result = runSh({}, script.toUtf8());
            QVERIFY(QDir().rename(hidden, path));
            QVERIFY(result > 0);
            QVERIFY(QFileInfo(eloopPath).isSymLink());
            QVERIFY(QFileInfo(dupPath).isSymLink());
            QVERIFY(QFileInfo(staleHakchiStub + QStringLiteral("/autoplay")).isSymLink());
            QVERIFY(QDir(staleCloverStub).exists());
        }

        const QString rom = base + QStringLiteral(".sfrom");
        const QString backup = rom + QStringLiteral(".backup");
        QVERIFY(QFile::rename(rom, backup));
        QFile emptyRom(rom);
        QVERIFY(emptyRom.open(QIODevice::WriteOnly));
        emptyRom.close();
        QVERIFY(runSh({}, script.toUtf8()) > 0);
        QVERIFY(QFileInfo(eloopPath).isSymLink());
        QVERIFY(QFile::remove(rom));
        QVERIFY(QFile::rename(backup, rom));

        QCOMPARE(runSh({QStringLiteral("-n")}, script.toUtf8()), 0);
        const QString fullScript = script
            + QStringLiteral("find %1 -mindepth 1 -depth -type d -exec rmdir {} + 2>/dev/null || true\n")
                  .arg(escapeShellArg(uploadDir));
        QCOMPARE(runSh({}, fullScript.toUtf8()), 0);

        // Selected originals are REAL directories (NOT symlinks), with copied .desktop and symlinked assets
        for (const QString& code : {keep1, keep2}) {
            const QString dstDir = uploadDir + QStringLiteral("/000/") + code;
            const QString srcDir = squashDir + QLatin1Char('/') + code;
            QFileInfo dirFi(dstDir);
            QVERIFY(dirFi.exists());
            QVERIFY(dirFi.isDir());
            QVERIFY(!dirFi.isSymLink());

            const QString desktopPath = dstDir + QLatin1Char('/') + code + QStringLiteral(".desktop");
            QFileInfo desktopFi(desktopPath);
            QVERIFY(desktopFi.exists());
            QVERIFY(desktopFi.isFile());
            QVERIFY(!desktopFi.isSymLink());
            QFile df(desktopPath);
            QVERIFY(df.open(QIODevice::ReadOnly));
            QCOMPARE(df.readAll(), QByteArray("[Desktop Entry]\nName=Original-" + code.toUtf8() + "\n"));

            for (const QString& asset : {code + QStringLiteral(".sfrom"),
                                         code + QStringLiteral(".png"),
                                         QStringLiteral("autoplay")}) {
                QFileInfo assetFi(dstDir + QLatin1Char('/') + asset);
                QVERIFY(assetFi.isSymLink());
                QCOMPARE(assetFi.symLinkTarget(), srcDir + QLatin1Char('/') + asset);
            }
            QVERIFY(QFile::exists(dstDir + QStringLiteral("/autoplay/demo.bin")));
        }

        // Unchecked original and all stale top-level symlinks + stale stub dirs + emptied folders are gone
        QVERIFY(!QFileInfo(uploadDir + QStringLiteral("/000/") + uncheckedOrig).exists());
        QVERIFY(!QFileInfo(uploadDir + QStringLiteral("/000/") + uncheckedOrig).isSymLink());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/001")).exists());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/003")).exists());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/019")).exists());

        // Mock squashfs sources and all non-stub custom/PS1/mixed directories are untouched
        for (const QString& code : {keep1, keep2, uncheckedOrig}) {
            QVERIFY(QFile::exists(squashDir + QLatin1Char('/') + code + QLatin1Char('/') + code + QStringLiteral(".desktop")));
            QVERIFY(QFile::exists(squashDir + QLatin1Char('/') + code + QLatin1Char('/') + code + QStringLiteral(".sfrom")));
            QVERIFY(QFile::exists(squashDir + QLatin1Char('/') + code + QStringLiteral("/autoplay/demo.bin")));
        }
        QVERIFY(QFile::exists(customDir + QStringLiteral("/CLV-U-KEEP1.desktop")));
        QVERIFY(QFile::exists(ps1Dir + QStringLiteral("/CLV-P-12345.pbp")));
        QVERIFY(QFileInfo(nestedPs1Link).isSymLink());
        QVERIFY(QFile::exists(linkedPs1Dir + QStringLiteral("/CLV-P-67890.desktop")));
        QVERIFY(QFileInfo(linkedPs1Dir + QStringLiteral("/CLV-P-67890.pbp")).isSymLink());
        QVERIFY(QFile::exists(mixedDir + QStringLiteral("/custom.sfrom")));

        // Unchecking all originals removes CloverKit-generated stub dirs without touching custom/PS1 dirs or squashfs
        lib.setSelected(keep1, false);
        lib.setSelected(keep2, false);
        const QString clearScript = SyncTasks::buildOriginalGamesLinkScript(uploadDir, squashDir, lib, {});
        QCOMPARE(runSh({QStringLiteral("-n")}, clearScript.toUtf8()), 0);
        QCOMPARE(runSh({}, clearScript.toUtf8()), 0);
        QVERIFY(!QDir(uploadDir + QStringLiteral("/000/") + keep1).exists());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/000/") + keep2).exists());
        QVERIFY(QFile::exists(customDir + QStringLiteral("/CLV-U-KEEP1.desktop")));
        QVERIFY(QFile::exists(ps1Dir + QStringLiteral("/CLV-P-12345.pbp")));
        QVERIFY(QFile::exists(linkedPs1Dir + QStringLiteral("/CLV-P-67890.desktop")));
        QVERIFY(QFile::exists(mixedDir + QStringLiteral("/custom.sfrom")));
        QVERIFY(QFile::exists(squashDir + QLatin1Char('/') + keep1 + QLatin1Char('/') + keep1 + QStringLiteral(".desktop")));
        QVERIFY(QFile::exists(squashDir + QLatin1Char('/') + keep1 + QStringLiteral("/autoplay/demo.bin")));
    }

    void testStaleFolderCleanupScriptRemovesOnlyObsoleteClvSFolders() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString uploadDir = tmp.filePath(QStringLiteral("upload"));

        // Seed existing console folders: desired 000/CLV-S-00001 & 001/CLV-S-00000,
        // obsolete 000/CLV-S-00002 ("Page 2") & 002/CLV-S-00000 ("Back") & 003/CLV-S-00000,
        // plus real games 000/CLV-P-SAAAE & 001/CLV-U-KEEP1 (must survive).
        const QStringList dirs = {
            QStringLiteral("000/CLV-S-00001"),
            QStringLiteral("000/CLV-S-00002"),
            QStringLiteral("000/CLV-P-SAAAE"),
            QStringLiteral("001/CLV-S-00000"),
            QStringLiteral("001/CLV-U-KEEP1"),
            QStringLiteral("002/CLV-S-00000"),
            QStringLiteral("003/CLV-S-00000"),
        };
        for (const QString& rel : dirs) {
            QVERIFY(QDir().mkpath(uploadDir + QLatin1Char('/') + rel));
            const QString code = rel.section(QLatin1Char('/'), -1);
            const QString base = uploadDir + QLatin1Char('/') + rel + QLatin1Char('/') + code;
            QFile f(base + QStringLiteral(".desktop"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[Desktop Entry]\nExec=/bin/chmenu 001\nCode=" + code.toUtf8() + "\n");
            QFile icon(base + QStringLiteral(".png"));
            QVERIFY(icon.open(QIODevice::WriteOnly));
            icon.write("icon");
        }

        // Preserve unrelated names, mixed contents, foreign launchers and symlinked pages.
        const QStringList protectedDirs = {
            QStringLiteral("000/CLV-S-NOTES"), QStringLiteral("CLV-S-00003"),
            QStringLiteral("other/CLV-S-00004"), QStringLiteral("000/CLV-S-00005"),
            QStringLiteral("000/CLV-S-00006"), QStringLiteral("outside/CLV-S-00007")
        };
        QStringList protectedFiles;
        for (const auto& rel : protectedDirs) {
            const QString dir = uploadDir + QLatin1Char('/') + rel;
            QVERIFY(QDir().mkpath(dir));
            const QString code = rel.section(QLatin1Char('/'), -1);
            QFile launcher(dir + QLatin1Char('/') + code + QStringLiteral(".desktop"));
            QVERIFY(launcher.open(QIODevice::WriteOnly));
            launcher.write(rel.endsWith(QStringLiteral("00006")) ? "Exec=/bin/custom\n" : "Exec=/bin/chmenu 001\n");
            launcher.write("Code=" + code.toUtf8() + "\n");
            protectedFiles << launcher.fileName();
            if (rel.endsWith(QStringLiteral("00005"))) {
                QFile extra(dir + QStringLiteral("/.keep"));
                QVERIFY(extra.open(QIODevice::WriteOnly));
                protectedFiles << extra.fileName();
            }
        }
        QVERIFY(QFile::link(uploadDir + QStringLiteral("/outside"), uploadDir + QStringLiteral("/004")));

        QVector<SyncFileInfo> desired;
        SyncFileInfo f1;
        f1.relativePath = QStringLiteral("./000/CLV-S-00001/CLV-S-00001.desktop");
        desired.push_back(f1);
        SyncFileInfo f2;
        f2.relativePath = QStringLiteral("./001/CLV-S-00000/CLV-S-00000.desktop");
        desired.push_back(f2);

        auto runSh = [](const QStringList& args, const QByteArray& input) -> int {
            QProcess proc;
            proc.start(QStringLiteral("sh"), args);
            if (!proc.waitForStarted(5000)) return -1;
            proc.write(input);
            proc.closeWriteChannel();
            if (!proc.waitForFinished(10000)) return -2;
            return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -3;
        };

        const QString script = SyncTasks::buildStaleFolderCleanupScript(uploadDir, desired);
        QCOMPARE(runSh({QStringLiteral("-n")}, script.toUtf8()), 0);
        const QString fullScript = script
            + QStringLiteral("find %1 -mindepth 1 -depth -type d -exec rmdir {} + 2>/dev/null || true\n")
                  .arg(escapeShellArg(uploadDir));
        QCOMPARE(runSh({}, fullScript.toUtf8()), 0);

        QVERIFY(QDir(uploadDir + QStringLiteral("/000/CLV-S-00001")).exists());
        QVERIFY(QDir(uploadDir + QStringLiteral("/001/CLV-S-00000")).exists());
        QVERIFY(QDir(uploadDir + QStringLiteral("/000/CLV-P-SAAAE")).exists());
        QVERIFY(QDir(uploadDir + QStringLiteral("/001/CLV-U-KEEP1")).exists());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/000/CLV-S-00002")).exists());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/002")).exists());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/003")).exists());
        for (const auto& file : protectedFiles) QVERIFY2(QFile::exists(file), qPrintable(file));

        // Empty desired set removes all remaining CLV-S-* folders while leaving games untouched
        const QString clearAll = SyncTasks::buildStaleFolderCleanupScript(uploadDir, {});
        QCOMPARE(runSh({QStringLiteral("-n")}, clearAll.toUtf8()), 0);
        QCOMPARE(runSh({}, clearAll.toUtf8()), 0);
        for (const auto& file : protectedFiles) QVERIFY2(QFile::exists(file), qPrintable(file));
        QVERIFY(!QDir(uploadDir + QStringLiteral("/000/CLV-S-00001")).exists());
        QVERIFY(!QDir(uploadDir + QStringLiteral("/001/CLV-S-00000")).exists());
        QVERIFY(QDir(uploadDir + QStringLiteral("/000/CLV-P-SAAAE")).exists());
        QVERIFY(QDir(uploadDir + QStringLiteral("/001/CLV-U-KEEP1")).exists());
    }

    void testRegionalPlaceholderSurvivesLibraryReload() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        GameLibrary lib(tmp.filePath("lib"));
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.setIncludeOriginalGames(false);
        lib.reload();
        QFile rom(tmp.filePath("Sample (Europe).sfc"));
        QVERIFY(rom.open(QIODevice::WriteOnly));
        QCOMPARE(rom.write(QByteArray(65536, 'a')), 65536);
        rom.close();
        const auto code = lib.importRom(rom.fileName(), false).code;
        lib.reload();
        const auto* entry = lib.findByCode(code);
        QVERIFY(entry);
        QCOMPARE(entry->desktop.name, QString("Sample"));
        QCOMPARE(entry->desktop.coverRegion, QString("E"));
        QVERIFY(entry->coverPath.isEmpty());
        QCOMPARE(QCryptographicHash::hash(defaultCover(*entry).mainPng, QCryptographicHash::Sha256).toHex(),
                 QByteArray("7be45def04c14c32d5fc2f0bb0533f565f7c775e3ae9410badea90bca3c29149"));
    }

    void testDefaultCoverBySystem() {
        struct Case { QString code, region, exec, image; };
        const Case cases[] = {
            {"CLV-U-ABCDE", "J", "", "snes-eu-jp"},
            {"CLV-H-ABCDE", "", "", "nes"},
            {"CLV-H-ABCDE", "J", "", "jp"},
            {"CLV-H-ABCDE", "", "/bin/fceumm game.fds.7z", "fds"},
            {"CLV-C-ABCDE", "", "/bin/gambatte game.gb.7z", "gb"},
            {"CLV-C-ABCDE", "", "/bin/gambatte game.gbc", "gbc"},
            {"CLV-A-ABCDE", "", "", "gba"},
            {"CLV-6-ABCDE", "", "", "n64"},
            {"CLV-X-ABCDE", "", "", "app"},
        };
        for (const auto& item : cases) {
            GameEntry game;
            game.code = item.code;
            game.desktop.coverRegion = item.region;
            game.desktop.exec = item.exec;
            QFile expected(QFINDTESTDATA(QString("../data/default_covers/blank_%1.png").arg(item.image)));
            QVERIFY(expected.open(QIODevice::ReadOnly));
            const auto cover = defaultCover(game);
            QCOMPARE(cover.mainPng, expected.readAll());
            QCOMPARE(QImage::fromData(cover.smallPng).size(), QSize(28, 40));
        }
    }

    void testMissingGameCoverPngsEmitInlineFallbacksWithoutTouchingLibrary() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString libDir = tmp.filePath(QStringLiteral("lib"));
        GameLibrary lib(libDir);
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.setIncludeOriginalGames(false);
        lib.reload();

        auto makeRom = [&](const QString& name, char fill) {
            const QString p = tmp.filePath(name);
            QFile f(p);
            if (f.open(QIODevice::WriteOnly)) {
                f.write(QByteArray(65536, fill));
            }
            return p;
        };

        // 1. Game with NO .png and NO _small.png in PC library
        const GameEntry noArt = lib.importRom(makeRom(QStringLiteral("NoArt.sfc"), '\x31'), false);
        QVERIFY(!QFile::exists(QDir(noArt.directory).filePath(noArt.code + QStringLiteral(".png"))));
        QVERIFY(!QFile::exists(QDir(noArt.directory).filePath(noArt.code + QStringLiteral("_small.png"))));

        // 2. Game with custom .png ONLY (missing _small.png)
        const GameEntry mainOnly = lib.importRom(makeRom(QStringLiteral("MainOnly.sfc"), '\x32'), false);
        const QString mainOnlyPng = QDir(mainOnly.directory).filePath(mainOnly.code + QStringLiteral(".png"));
        {
            QImage img(120, 120, QImage::Format_RGB32);
            img.fill(QColor(0xCC, 0x22, 0x11));
            QVERIFY(img.save(mainOnlyPng, "PNG"));
        }

        // 3. Game with BOTH custom .png and _small.png
        const GameEntry fullArt = lib.importRom(makeRom(QStringLiteral("FullArt.sfc"), '\x33'), false);
        const QString fullArtPng = QDir(fullArt.directory).filePath(fullArt.code + QStringLiteral(".png"));
        const QString fullArtSmall = QDir(fullArt.directory).filePath(fullArt.code + QStringLiteral("_small.png"));
        {
            QImage img(100, 100, QImage::Format_RGB32);
            img.fill(QColor(0x11, 0x88, 0x33));
            QVERIFY(img.save(fullArtPng, "PNG"));
            QVERIFY(img.scaled(40, 40).save(fullArtSmall, "PNG"));
        }

        const QStringList noArtFilesBefore = QDir(noArt.directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
        const QStringList mainOnlyFilesBefore = QDir(mainOnly.directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);

        const auto syncSet = SyncTasks::buildLocalSyncSet(lib, {});
        auto findEntry = [&](const QString& rel) -> const SyncFileInfo* {
            for (const auto& e : syncSet) {
                if (e.relativePath == rel) return &e;
            }
            return nullptr;
        };

        // 1. noArt gets the Hakchi2 CE US SNES cartridge and thumbnail; PC dir is untouched
        const SyncFileInfo* noArtMain = findEntry(QStringLiteral("./000/%1/%1.png").arg(noArt.code));
        const SyncFileInfo* noArtSmall = findEntry(QStringLiteral("./000/%1/%1_small.png").arg(noArt.code));
        QVERIFY(noArtMain != nullptr);
        QVERIFY(noArtSmall != nullptr);
        QVERIFY(noArtMain->localPath.isEmpty() && !noArtMain->inlineData.isEmpty());
        QVERIFY(noArtSmall->localPath.isEmpty() && !noArtSmall->inlineData.isEmpty());
        QImage decMain;
        QImage decSmall;
        QVERIFY(decMain.loadFromData(noArtMain->inlineData, "PNG"));
        QVERIFY(decSmall.loadFromData(noArtSmall->inlineData, "PNG"));
        QCOMPARE(decMain.size(), QSize(140, 204));
        QCOMPARE(decSmall.size(), QSize(28, 40));
        QCOMPARE(QCryptographicHash::hash(noArtMain->inlineData, QCryptographicHash::Sha256).toHex(),
                 QByteArray("ec8ca8113c370b857d949d1fbc3f28e91c299784e7d438ced955050c9aae5e5e"));
        QCOMPARE(QDir(noArt.directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), noArtFilesBefore);

        // 2. mainOnly keeps its own disk .png and gets inline _small.png scaled from its own red cover; PC dir untouched
        const SyncFileInfo* mainOnlyDisk = findEntry(QStringLiteral("./000/%1/%1.png").arg(mainOnly.code));
        const SyncFileInfo* mainOnlySmall = findEntry(QStringLiteral("./000/%1/%1_small.png").arg(mainOnly.code));
        QVERIFY(mainOnlyDisk != nullptr && mainOnlySmall != nullptr);
        QCOMPARE(mainOnlyDisk->localPath, mainOnlyPng);
        QVERIFY(mainOnlyDisk->inlineData.isEmpty());
        QVERIFY(mainOnlySmall->localPath.isEmpty() && !mainOnlySmall->inlineData.isEmpty());
        QImage scaledFromRed;
        QVERIFY(scaledFromRed.loadFromData(mainOnlySmall->inlineData, "PNG"));
        QCOMPARE(scaledFromRed.size(), QSize(40, 40));
        QCOMPARE(scaledFromRed.pixelColor(20, 20), QColor(0xCC, 0x22, 0x11));
        QCOMPARE(QDir(mainOnly.directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), mainOnlyFilesBefore);

        // 3. fullArt keeps BOTH disk files untouched (no inline override)
        const SyncFileInfo* fullDiskMain = findEntry(QStringLiteral("./000/%1/%1.png").arg(fullArt.code));
        const SyncFileInfo* fullDiskSmall = findEntry(QStringLiteral("./000/%1/%1_small.png").arg(fullArt.code));
        QVERIFY(fullDiskMain != nullptr && fullDiskSmall != nullptr);
        QCOMPARE(fullDiskMain->localPath, fullArtPng);
        QVERIFY(fullDiskMain->inlineData.isEmpty());
        QCOMPARE(fullDiskSmall->localPath, fullArtSmall);
        QVERIFY(fullDiskSmall->inlineData.isEmpty());

        // 4. isGameModifiedOnRemote aligns with buildLocalSyncSet:
        //    - Missing fallback PNGs on console => Modified (true)
        //    - Once console has the synced files (including fallback PNGs) => Installed (false, not stuck in Modified)
        RemoteGameFiles remoteFiles;
        const QString noArtPrefix = QStringLiteral("./000/%1/").arg(noArt.code);
        for (const auto& e : syncSet) {
            if (!e.relativePath.startsWith(noArtPrefix)) continue;
            const QString relInside = e.relativePath.mid(noArtPrefix.size());
            if (relInside.endsWith(QStringLiteral(".png"))) continue;
            remoteFiles[noArt.code].insert(relInside, e);
        }
        QVERIFY(SyncTasks::isGameModifiedOnRemote(noArt, remoteFiles));

        remoteFiles[noArt.code].insert(noArt.code + QStringLiteral(".png"), *noArtMain);
        remoteFiles[noArt.code].insert(noArt.code + QStringLiteral("_small.png"), *noArtSmall);
        QVERIFY(!SyncTasks::isGameModifiedOnRemote(noArt, remoteFiles));
    }
};

QTEST_MAIN(TestGamesSync)
#include "test_games_sync.moc"
