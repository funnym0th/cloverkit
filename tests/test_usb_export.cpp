#include "tasks/UsbExport.h"
#include "tasks/UsbExportError_p.h"
#include "tasks/UsbLayout.h"
#include "tasks/UsbVolume.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest/QtTest>
#include <csignal>
#include <sys/resource.h>

using namespace hakchi::core;
using namespace hakchi::tasks;

namespace {
constexpr auto target = ConsoleType::SNES_USA;
const QString rom = "001/CLV-U-ABCDE/game.sfc";
const QString meta = ".cloverkit-export.json";
const QString journal = ".cloverkit-progress.json";

SyncFileInfo entry(const QString& path = rom, const QByteArray& contents = "data") {
    return {"./" + path, contents.size(), 1700000000, {}, contents};
}

void put(const QString& path, const QByteArray& data) {
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(data), data.size());
}

QByteArray get(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

template<class F> bool rejected(F run) {
    try { run(); } catch (const std::runtime_error&) { return true; }
    return false;
}

struct ScopedPath {
    QByteArray old = qgetenv("PATH");
    ~ScopedPath() {
        if (old.isNull()) qunsetenv("PATH");
        else qputenv("PATH", old);
    }
};

struct Drive {
    QTemporaryDir dir;
    TaskRunner runner;
    TaskContext ctx{&runner};
    QString path(const QString& rel) const { return QDir(usbExportBase(dir.path(), target)).filePath(rel); }
    UsbExportPlan preview(const QVector<SyncFileInfo>& files = {entry()}) {
        return previewUsbExport(dir.path(), target, files, ctx);
    }
    void seed() { applyUsbExport(preview(), false, ctx); }
};
}

class TestUsbExport : public QObject {
    Q_OBJECT
    QTemporaryDir profile;
private slots:
    void initTestCase() {
        QVERIFY(profile.isValid());
        qputenv("XDG_DATA_HOME", profile.path().toUtf8());
    }

    void filesystemSupport_data() {
        QTest::addColumn<QString>("filesystem");
        QTest::addColumn<bool>("blocked");
        QTest::addColumn<QString>("warning");
        for (const char* fs : {"vfat", "fat32", "ext2", "ext3"})
            QTest::newRow(fs) << QString::fromLatin1(fs) << false << QString();
        for (const char* fs : {"ntfs", "ntfs3", "ntfs-3g"})
            QTest::newRow(fs) << QString::fromLatin1(fs) << false << QStringLiteral("NTFS-3G");
        QTest::newRow("exFAT") << QStringLiteral("exFAT") << false << QStringLiteral("exFAT driver");
        QTest::newRow("ext4") << QStringLiteral("ext4") << false << QStringLiteral("older kernel");
        for (const char* fs : {"btrfs", "xfs", "fuseblk", "iso9660", "msdos"})
            QTest::newRow(fs) << QString::fromLatin1(fs) << true << QString();
        QTest::newRow("unknown") << QString() << true << QString();
    }

    void filesystemSupport() {
        QFETCH(QString, filesystem);
        QFETCH(bool, blocked);
        QFETCH(QString, warning);
        UsbVolume volume;
        volume.filesystem = filesystem;
        const auto result = checkUsbVolume(volume);
        QCOMPARE(!result.error.isEmpty(), blocked);
        if (warning.isEmpty()) QVERIFY(result.warning.isEmpty());
        else QVERIFY(result.warning.contains(warning));
    }

    void protectEfiEvenWhenRenamed() {
        UsbVolume volume;
        volume.filesystem = "vfat";
        volume.label = "Games";
        for (const auto& type : {"0xef", "EF", "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"}) {
            volume.partitionType = type;
            QVERIFY(checkUsbVolume(volume).error.contains("EFI"));
        }
        volume.partitionType = "0x7";
        volume.label = "vtoyefi";
        QVERIFY(checkUsbVolume(volume).error.contains("EFI"));
        volume.label = "Ventoy";
        volume.filesystem = "exfat";
        QVERIFY(checkUsbVolume(volume).error.isEmpty());
        volume.partitionLabel = "EFI System Partition";
        QVERIFY(checkUsbVolume(volume).error.contains("EFI"));
    }

    void partitionProbeUsesPath() {
        QTemporaryDir bin;
        QVERIFY(bin.isValid());
        const auto tool = bin.filePath("lsblk");
        put(tool, R"(#!/bin/sh
printf '%s\n' '{"blockdevices":[{"fstype":"ntfs","parttype":"0x7","label":"ProbeFixture"}]}'
)");
        QVERIFY(QFile::setPermissions(tool, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        ScopedPath env;
        qputenv("PATH", bin.path().toUtf8());
        UsbVolume volume;
        volume.filesystem = "fuseblk";
        const auto error = probeUsbPartition("/dev/cloverkit-fixture", volume);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(volume.label, QStringLiteral("ProbeFixture"));
        QCOMPARE(volume.filesystem, QStringLiteral("ntfs"));
    }

    void missingPartitionProbeFailsClosed() {
        QTemporaryDir bin;
        QVERIFY(bin.isValid());
        ScopedPath env;
        qputenv("PATH", bin.path().toUtf8());
        UsbVolume volume;
        const auto error = probeUsbPartition("/dev/cloverkit-fixture", volume);
        QVERIFY2(error.contains("lsblk") && error.contains("PATH"), qPrintable(error));
    }

    void fatLimitUsesLargestPlannedSource() {
        UsbVolume fat;
        fat.filesystem = "vfat";
        UsbExportPlan plan;
        QCOMPARE(plan.largestFileSize(), 0LL);
        plan.sources["a"].fileSize = 42;
        plan.sources["b"].fileSize = 0xffffffffLL;
        plan.sources["c"].fileSize = 1;
        QVERIFY(checkUsbVolume(fat, plan.largestFileSize()).error.isEmpty());
        // A reused file still counts even when no bytes need copying.
        plan.sources["b"].fileSize++;
        QCOMPARE(plan.largestFileSize(), 0x100000000LL);
        QVERIFY(checkUsbVolume(fat, plan.largestFileSize()).error.contains("4 GiB"));
    }

    void fatSingleFileLimit() {
        UsbVolume volume;
        volume.filesystem = "vfat";
        QVERIFY(checkUsbVolume(volume, 0xffffffffLL).error.isEmpty());
        QVERIFY(checkUsbVolume(volume, 0x100000000LL).error.contains("4 GiB"));
        volume.filesystem = "exfat";
        QVERIFY(checkUsbVolume(volume, 0x100000000LL).error.isEmpty());
    }

    void refuseReadOnlyOrMissingFolders() {
        UsbVolume volume;
        volume.filesystem = "ext3";
        volume.readOnly = true;
        QVERIFY(checkUsbVolume(volume).error.contains("read-only"));
        volume.staging = true;
        QVERIFY(!checkUsbVolume(volume).error.isEmpty());
        Drive drive;
        QVERIFY(!inspectUsbVolume(drive.dir.filePath("missing")).error.isEmpty());
    }

    void recheckFilesystemBeforeWriting() {
        Drive drive;
        auto plan = drive.preview();
        QVERIFY(!plan.filesystem.isEmpty());
        plan.filesystem = "changed";
        QVERIFY(rejected([&]{ applyUsbExport(plan, true, drive.ctx); }));
        QVERIFY(QDir(drive.dir.path()).isEmpty());
    }

    void checkedGameCannotLoseItsLaunchTarget() {
        Drive d;
        QTemporaryDir pc;
        QVERIFY(pc.isValid() && d.dir.isValid());
        const QString code = "CLV-U-CHECK";
        const QString folder = pc.filePath(code + "/");
        auto launcher = [&](const QString& name) {
            put(folder + code + ".desktop",
                QString("[Desktop Entry]\nExec=/bin/test /var/games/%1/%2\n").arg(code, name).toUtf8());
        };
        auto preview = [&] {
            return previewLibraryExport(d.dir.path(), target, pc.path(), {code}, {}, d.ctx);
        };
        launcher("game.sfc");
        put(folder + "game.sfc", "working");
        const auto original = preview();
        applyUsbExport(original, false, d.ctx);
        const auto usbRom = d.path("001/" + code + "/game.sfc");
        const auto manifest = get(d.path(meta));
        QCOMPARE(get(usbRom), QByteArray("working"));
        QVERIFY(QFile::remove(folder + "game.sfc"));
        QVERIFY(rejected(preview));
        put(folder + "game.sfc", {});
        QVERIFY(rejected(preview));
        // The source exists, but hidden subdirectories are excluded from transfers.
        launcher(".hidden/game.sfc");
        put(folder + ".hidden/game.sfc", "hidden");
        QVERIFY(rejected(preview));
        QCOMPARE(get(usbRom), QByteArray("working"));
        QCOMPARE(get(d.path(meta)), manifest);
        QVERIFY(!QFileInfo::exists(d.path(journal)));
        QVERIFY(QFile::remove(folder + "game.sfc"));
        launcher("sub/game.sfc.7z");
        put(folder + "sub/game.sfc.7z", "compressed");
        const auto replacement = preview();
        QVERIFY(replacement.removals.contains("001/" + code + "/game.sfc"));
        applyUsbExport(replacement, false, d.ctx);
        QCOMPARE(get(d.path("001/" + code + "/sub/game.sfc.7z")), QByteArray("compressed"));
        const auto deselected = previewLibraryExport(d.dir.path(), target, pc.path(), {}, {}, d.ctx);
        QVERIFY(deselected.removals.contains("001/" + code + "/sub/game.sfc.7z"));
    }

    void exportFollowsCheckedGamesAndOriginalPages() {
        Drive d;
        QTemporaryDir pc;
        const QString library = pc.filePath("games");
        hakchi::games::GameLibrary lib(hakchi::games::LibraryRole::PcLibrary, library);
        lib.setConsoleType(target);
        put(pc.filePath("one.sfc"), QByteArray(65536, 'A'));
        put(pc.filePath("two.sfc"), QByteArray(65536, 'B'));
        const auto first = lib.importRom(pc.filePath("one.sfc"), false).code;
        const auto other = lib.importRom(pc.filePath("two.sfc"), false).code;
        QVERIFY(first != other);
        const auto plan = previewLibraryExport(d.dir.path(), target, library, {first}, {}, d.ctx);
        QVERIFY(plan.sources.contains("000/CLV-S-00001/CLV-S-00001.desktop"));
        QVERIFY(plan.sources.contains("001/" + first + "/" + first + ".desktop"));
        for (const auto& path : plan.sources.keys()) {
            QVERIFY(!path.contains(other));
            QVERIFY(!path.contains("/CLV-P-"));
        }
        applyUsbExport(plan, false, d.ctx);
        const auto repeat = previewLibraryExport(d.dir.path(), target, library, {first}, {}, d.ctx);
        QCOMPARE(repeat.bytesToCopy, 0);
        QVERIFY(repeat.removals.isEmpty());
        QVERIFY(rejected([&]{ previewLibraryExport(d.dir.path(), target, library, {"CLV-U-MISSING"}, {}, d.ctx); }));
    }

    void previewIsReadOnlyAndTargetSpecific() {
        Drive d;
        const auto plan = d.preview();
        QCOMPARE(plan.base, d.dir.filePath("hakchi/games/snes-usa"));
        QCOMPARE(plan.bytesToCopy, 4);
        QCOMPARE(plan.additions, QStringList{rom});
        QVERIFY(!QFileInfo::exists(d.dir.filePath("hakchi")));
        d.seed();
        QCOMPARE(resolveUsbGamesBaseDir(d.dir.path()), plan.base);
        QCOMPARE(usbExportBase(d.dir.path(), ConsoleType::NES), d.dir.filePath("hakchi/games/nes-usa"));
        QVERIFY(rejected([&]{previewUsbExport(d.dir.path(), ConsoleType::Unknown, {}, d.ctx);}));
    }

    void existingNumberedLayoutStaysPut() {
        Drive d;
        const auto base = d.dir.filePath("hakchi/games");
        QVERIFY(QDir().mkpath(base + "/000"));
        QCOMPARE(d.preview().base, base);
        d.seed();
        QVERIFY(rejected([&]{previewUsbExport(d.dir.path(), ConsoleType::NES, {}, d.ctx);}));
        QCOMPARE(get(base + "/" + rom), QByteArray("data"));
    }

    void noOpAndTimestamp() {
        Drive d;
        auto source = entry();
        source.inlineData.clear();
        source.localPath = d.dir.filePath("source");
        put(source.localPath, "data");
        applyUsbExport(d.preview({source}), false, d.ctx);
        QCOMPARE(QFileInfo(d.path(rom)).lastModified().toSecsSinceEpoch(), source.mtimeUnixSec);
        const auto second = d.preview({source});
        QCOMPARE(second.bytesToCopy, 0);
        QVERIFY(second.removals.isEmpty());
        const auto before = get(d.path(meta));
        applyUsbExport(second, false, d.ctx);
        QCOMPARE(get(d.path(meta)), before);
        QVERIFY(!QFileInfo::exists(d.path(journal)));
    }

    void unlistedFilesAndRepagination() {
        Drive d;
        put(d.path(rom), "data");
        put(d.path("001/CLV-U-ABCDE/keep"), "mine");
        const auto plan = d.preview();
        QCOMPARE(plan.adopted, QStringList{rom});
        applyUsbExport(plan, false, d.ctx);
        const QString moved = "002/CLV-U-ABCDE/game.sfc";
        const auto next = d.preview({entry(moved)});
        QCOMPARE(next.removals, QStringList{rom});
        applyUsbExport(next, false, d.ctx);
        QVERIFY(!QFileInfo::exists(d.path(rom)));
        QCOMPARE(get(d.path(moved)), QByteArray("data"));
        QCOMPARE(get(d.path("001/CLV-U-ABCDE/keep")), QByteArray("mine"));
        applyUsbExport(d.preview({}), false, d.ctx);
        QVERIFY(!QFileInfo::exists(d.path("002")));
    }

    void unlistedCollisionNeedsConsent() {
        Drive d;
        put(d.path(rom), "user");
        const auto plan = d.preview();
        QCOMPARE(plan.conflicts, QStringList{rom});
        QVERIFY(rejected([&]{ applyUsbExport(plan, false, d.ctx); }));
        QCOMPARE(get(d.path(rom)), QByteArray("user"));
        applyUsbExport(plan, true, d.ctx);
        QCOMPARE(get(d.path(rom)), QByteArray("data"));
    }

    void modifiedManagedFileNeedsConsent() {
        Drive d;
        d.seed();
        put(d.path(rom), "user");
        QCOMPARE(d.preview().conflicts, QStringList{rom});
        const auto remove = d.preview({});
        QCOMPARE(remove.conflicts, QStringList{rom});
        QVERIFY(rejected([&]{ applyUsbExport(remove, false, d.ctx); }));
        QCOMPARE(get(d.path(rom)), QByteArray("user"));
    }

    void staleDriveOrMetadataBlocksApply() {
        Drive d;
        d.seed();
        const auto plan = d.preview({});
        put(d.path(meta), "changed");
        QVERIFY(rejected([&]{ applyUsbExport(plan, true, d.ctx); }));
        QCOMPARE(get(d.path(rom)), QByteArray("data"));
        put(d.path(meta), plan.previous);
        const auto old = d.dir.path() + "-old";
        QVERIFY(QDir().rename(d.dir.path(), old));
        QVERIFY(QDir().mkpath(d.dir.path()));
        QVERIFY(rejected([&]{ applyUsbExport(plan, true, d.ctx); }));
        QVERIFY(QDir(d.dir.path()).isEmpty());
        QVERIFY(QDir().rmdir(d.dir.path()));
        QVERIFY(QDir().rename(old, d.dir.path()));
    }

    void rejectDuplicateCaseAliasesAndStockFiles() {
        Drive d;
        QVERIFY(rejected([&]{ d.preview({entry(), entry("001/CLV-U-ABCDE/GAME.SFC")}); }));
        QVERIFY(rejected([&]{ d.preview({entry("001/CLV-P-ABCDE/stock.sfc")}); }));
        QVERIFY(QDir(d.dir.path()).isEmpty());
    }

    void staleApprovalCannotOverwrite() {
        Drive d;
        d.seed();
        auto plan = d.preview({entry(rom, "next")});
        put(d.path(rom), "user");
        QVERIFY(rejected([&]{ applyUsbExport(plan, true, d.ctx); }));
        QCOMPARE(get(d.path(rom)), QByteArray("user"));
    }

    void invalidManifestFailsClosed() {
        Drive d;
        d.seed();
        const auto valid = QJsonDocument::fromJson(get(d.path(meta))).object();
        auto broken = valid;
        broken["version"] = 2;
        for (const auto& bytes : {QByteArray("{"), QByteArray(), QJsonDocument(broken).toJson()}) {
            put(d.path(meta), bytes);
            QVERIFY(rejected([&]{ d.preview({}); }));
            QCOMPARE(get(d.path(rom)), QByteArray("data"));
        }
        for (const QString& path : QStringList{"../outside", "/tmp/other", "001/CLV-U-X/../../outside",
                                               "001/CLV-U-X/..\\outside"}) {
            auto item = valid["files"].toArray().first().toObject();
            item["path"] = path;
            broken = valid;
            broken["files"] = QJsonArray{valid["files"].toArray().first(), item};
            put(d.path(meta), QJsonDocument(broken).toJson());
            QVERIFY(rejected([&]{ d.preview({}); }));
            QCOMPARE(get(d.path(rom)), QByteArray("data"));
        }
    }

    void missingManifestNeverDeletes() {
        Drive d;
        d.seed();
        QVERIFY(QFile::remove(d.path(meta)));
        applyUsbExport(d.preview({}), false, d.ctx);
        QCOMPARE(get(d.path(rom)), QByteArray("data"));
    }

    void symlinkEscapeRejectedEvenAfterPreview() {
        Drive d;
        QTemporaryDir outside;
        const auto plan = d.preview();
        QVERIFY(QDir().mkpath(plan.base));
        QVERIFY(QFile::link(outside.path(), plan.base + "/001"));
        QVERIFY(rejected([&]{ applyUsbExport(plan, true, d.ctx); }));
        QVERIFY(rejected([&]{ d.preview(); }));
        QVERIFY(QDir(outside.path()).isEmpty());
    }

    void cancelAndResumeNeverDeletesFromJournal() {
        Drive d;
        const QString extra = "002/CLV-U-OTHER/game.sfc";
        const auto plan = d.preview({entry(), entry(extra)});
        connect(&d.runner, &TaskRunner::progressChanged, &d.runner, &TaskRunner::cancel);
        QVERIFY(rejected([&]{ applyUsbExport(plan, false, d.ctx); }));
        QVERIFY(!QFileInfo::exists(d.path(meta)));
        QVERIFY(QFileInfo::exists(d.path(journal)));
        TaskRunner retry;
        TaskContext ctx(&retry);
        const auto resume = previewUsbExport(d.dir.path(), target, {entry(extra)}, ctx);
        QVERIFY(resume.removals.isEmpty());
        applyUsbExport(resume, false, ctx);
        QCOMPARE(get(d.path(rom)), QByteArray("data"));
        QCOMPARE(get(d.path(extra)), QByteArray("data"));
        QVERIFY(!QFileInfo::exists(d.path(journal)));
    }

    void lowSpaceDiagnostics() {
        // FAT32 returned a short write with no useful Qt error. Only the
        // unwritten portion of the 256 KiB chunk still needs free space.
        const auto missing = 262144 - 114688;
        for (auto available : {0, missing - 1}) {
            const auto message = detail::usbExportError(rom, 0, available, "Unknown error", missing);
            QVERIFY(message.contains("Insufficient space"));
            QVERIFY(message.contains(rom));
            QVERIFY(message.contains("retry"));
            QVERIFY(!message.contains("Unknown error"));
        }
        for (int error : {ENOSPC, EDQUOT})
            QVERIFY(detail::usbExportError(meta, error, -1, {}).contains("Insufficient space"));
        for (int available : {-1, missing}) {
            const auto message = detail::usbExportError(rom, EIO, available, "I/O error", missing);
            QVERIFY(message.contains("I/O error"));
            QVERIFY(!message.contains("Insufficient space"));
        }
    }

    void interruptedWritePreservesPreviousExport_data() {
        QTest::addColumn<bool>("streamed");
        QTest::newRow("inline") << false;
        QTest::newRow("streamed") << true;
    }

    void interruptedWritePreservesPreviousExport() {
        QFETCH(bool, streamed);
        Drive d;
        d.seed();
        const auto original = get(d.path(meta));
        const QByteArray payload(512 * 1024, 'x');
        auto source = entry(rom, payload);
        if (streamed) {
            source.localPath = d.dir.filePath("source");
            put(source.localPath, payload);
            source.inlineData.clear();
        }
        const auto plan = d.preview({source});
        QString message;
        {
            // Force a real partial write without exhausting the host filesystem.
            // The small progress journal fits, the replacement game does not.
            struct rlimit previous{};
            QVERIFY(getrlimit(RLIMIT_FSIZE, &previous) == 0);
            const auto handler = std::signal(SIGXFSZ, SIG_IGN);
            QVERIFY(handler != SIG_ERR);
            const auto restore = qScopeGuard([&] {
                setrlimit(RLIMIT_FSIZE, &previous);
                std::signal(SIGXFSZ, handler);
            });
            const struct rlimit limit{64 * 1024, previous.rlim_max};
            QVERIFY(setrlimit(RLIMIT_FSIZE, &limit) == 0);
            try {
                applyUsbExport(plan, false, d.ctx);
            } catch (const std::runtime_error& error) {
                message = QString::fromUtf8(error.what());
            }
        }
        QVERIFY2(message.contains(rom), qPrintable(message));
        QVERIFY(!message.contains("Unknown error"));
        QVERIFY(!message.contains("Insufficient space"));
        QCOMPARE(get(d.path(rom)), QByteArray("data"));
        QCOMPARE(get(d.path(meta)), original);
        QVERIFY(QFileInfo::exists(d.path(journal)));
        applyUsbExport(d.preview({source}), false, d.ctx);
        QCOMPARE(get(d.path(rom)), payload);
        QVERIFY(!QFileInfo::exists(d.path(journal)));
    }

    void changedSourcePreservesOldGame() {
        Drive d;
        d.seed();
        const auto before = get(d.path(meta));
        auto source = entry();
        source.inlineData.clear();
        source.localPath = d.dir.filePath("source");
        put(source.localPath, "next");
        auto plan = d.preview({source});
        put(source.localPath, "oops");
        QVERIFY(rejected([&]{ applyUsbExport(plan, false, d.ctx); }));
        QCOMPARE(get(d.path(rom)), QByteArray("data"));
        QCOMPARE(get(d.path(meta)), before);
    }
};

QTEST_GUILESS_MAIN(TestUsbExport)
#include "test_usb_export.moc"
