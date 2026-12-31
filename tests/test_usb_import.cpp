#include "tasks/UsbImport.h"
#include "games/DeletionState.h"
#include "games/GameLibrary.h"
#include "games/DefaultCover.h"
#include <QCryptographicHash>
#include <QDirIterator>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace hakchi::tasks;
using namespace hakchi::core;
using Store = hakchi::games::DeletionStateStore;

namespace {
constexpr auto target = ConsoleType::SNES_USA;

void writeGame(const QString& path) {
    QVERIFY(QDir().mkpath(path));
    const auto code = QFileInfo(path).fileName();
    QFile launcher(path + "/" + code + ".desktop");
    QVERIFY(launcher.open(QIODevice::WriteOnly));
    QVERIFY(launcher.write(QStringLiteral("[Desktop Entry]\nName=Test\nExec=/bin/test /var/games/%1/game.sfc\n"
                                         "[X-CLOVER Game]\nCode=%1\n").arg(code).toUtf8()) > 0);
    QFile rom(path + "/game.sfc");
    QVERIFY(rom.open(QIODevice::WriteOnly));
    QCOMPARE(rom.write("sample"), 6);
}

QMap<QString, QByteArray> snapshot(const QString& path) {
    QMap<QString, QByteArray> result;
    QDirIterator it(path, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString name = it.next();
        if (it.fileInfo().isSymLink()) result[name] = it.fileInfo().symLinkTarget().toUtf8();
        else if (it.fileInfo().isDir()) result[name] = "dir";
        else {
            QFile file(name);
            if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Unreadable fixture");
            result[name] = QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
        }
    }
    return result;
}
}

class TestUsbImport : public QObject {
    Q_OBJECT
private slots:
    void importedPlaceholderRemainsEligibleForArtSearch() {
        using namespace hakchi::games;
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        GameEntry game;
        game.code = "CLV-U-FIRST";
        const QString source = drive.filePath("hakchi/games/snes-usa/001/" + game.code);
        writeGame(source);
        const auto png = defaultCover(game).mainPng;
        QVERIFY(!png.isEmpty());
        QFile cover(source + "/" + game.code + ".png");
        QVERIFY(cover.open(QIODevice::WriteOnly));
        QCOMPARE(cover.write(png), png.size());
        cover.close();
        TaskRunner runner;
        TaskContext ctx(&runner);
        QVERIFY(importUsbGames(drive.path(), target, pc.path(), ctx).ok());
        GameLibrary lib(LibraryRole::PcLibrary, pc.path());
        lib.setConsoleType(target);
        lib.setIncludeOriginalGames(false);
        lib.reload();
        QVERIFY(lib.findByCode(game.code));
        QVERIFY(lib.findByCode(game.code)->coverPath.isEmpty());
        QFile local(pc.filePath(game.code + "/" + game.code + ".png"));
        QVERIFY(local.open(QIODevice::ReadOnly));
        QCOMPARE(local.readAll(), png);
        local.close();
        QVERIFY(local.open(QIODevice::WriteOnly));
        QCOMPARE(local.write(QByteArray(png.size(), 'x')), png.size());
        local.close();
        lib.reload();
        QVERIFY(lib.findByCode(game.code));
        QCOMPARE(lib.findByCode(game.code)->coverPath, local.fileName());
    }

    void importAndRepeatKeepPcEdits() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        const QString base = drive.filePath("hakchi/games");
        const QString code = "CLV-U-FIRST";
        writeGame(base + "/snes-usa/001/" + code);
        writeGame(base + "/" + code);
        writeGame(base + "/002/CLV-U-OTHER");
        writeGame(base + "/CLV-U-FLATT");
        writeGame(base + "/000/CLV-S-00001");
        writeGame(base + "/000/CLV-P-STOCK");
        writeGame(base + "/nes-usa/000/CLV-H-WRONG");
        const QString source = base + "/snes-usa/001/" + code;
        QVERIFY(QDir().mkpath(source + "/extra"));
        QVERIFY(QFile::copy(source + "/game.sfc", source + "/extra/data"));
        QVERIFY(QFile::link(source + "/game.sfc", source + "/extra/link"));
        const auto before = snapshot(drive.path());
        TaskRunner runner;
        TaskContext ctx(&runner);
        auto result = importUsbGames(drive.path(), target, pc.path(), ctx);
        QVERIFY(result.ok());
        QCOMPARE(result.added.size(), 3);
        QCOMPARE(result.duplicates, 1);
        QVERIFY(QFileInfo::exists(pc.filePath(code + "/extra/data")));
        QVERIFY(!QFileInfo(pc.filePath(code + "/extra/link")).isSymLink());
        QVERIFY(!QFileInfo::exists(pc.filePath(code + "/extra/link")));
        QFile rom(pc.filePath(code + "/game.sfc"));
        QVERIFY(rom.open(QIODevice::WriteOnly));
        QCOMPARE(rom.write("edited"), 6);
        rom.close();
        QVERIFY(Store::mutateUnselectedCodes(pc.path(), {code}, {}));
        const auto edited = snapshot(pc.path());
        result = importUsbGames(drive.path(), target, pc.path(), ctx);
        QCOMPARE(result.kept.size(), 3);
        QVERIFY(result.added.isEmpty());
        QCOMPARE(snapshot(pc.path()), edited);
        QCOMPARE(snapshot(drive.path()), before);
    }

    void emptyPayloadCannotRestoreDeletedGame() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        const QString code = "CLV-U-EMPTY";
        const auto source = drive.filePath("hakchi/games/000/" + code);
        writeGame(source);
        QVERIFY(QFile::resize(source + "/game.sfc", 0));
        QVERIFY(Store::mutateTombstones(pc.path(), {code}, {}, nullptr, nullptr));
        const auto before = snapshot(pc.path());
        TaskRunner runner;
        TaskContext ctx(&runner);
        const auto result = importUsbGames(drive.path(), target, pc.path(), ctx);
        QCOMPARE(result.failed, QStringList{code});
        QCOMPARE(snapshot(pc.path()), before);
    }

    void restoreTombstoneAndPendingWithoutLosingPcCopy() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        const QString deleted = "CLV-U-FIRST", pending = "CLV-U-OTHER";
        for (const auto& code : {deleted, pending}) writeGame(drive.filePath("hakchi/games/000/" + code));
        writeGame(pc.filePath(pending));
        QFile extra(pc.filePath(pending + "/local.txt"));
        QVERIFY(extra.open(QIODevice::WriteOnly));
        extra.close();
        QVERIFY(Store::mutateTombstones(pc.path(), {deleted}, {}, nullptr, nullptr));
        QVERIFY(Store::mutatePendingDeletes(pc.path(), {{pending, false}}, {}, nullptr, nullptr));
        QVERIFY(Store::mutateUnselectedCodes(pc.path(), {pending, deleted}, {}));
        TaskRunner runner;
        TaskContext ctx(&runner);
        const auto result = importUsbGames(drive.path(), target, pc.path(), ctx);
        QCOMPARE(result.restored, QStringList({deleted, pending}));
        QVERIFY(QFileInfo::exists(extra.fileName()));
        QVERIFY(QFileInfo::exists(pc.filePath(deleted + "/game.sfc")));
        QSet<QString> unchecked, tombstones;
        QMap<QString, bool> pendingMap;
        QVERIFY(Store::readUnselectedCodes(pc.path(), &unchecked));
        QVERIFY(Store::readPendingDeletes(pc.path(), &pendingMap, nullptr));
        QVERIFY(Store::readTombstones(pc.path(), &tombstones, nullptr));
        QVERIFY(unchecked.isEmpty() && pendingMap.isEmpty() && tombstones.isEmpty());
    }

    void failedPendingRestorePreservesSelection() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        const QString code = "CLV-U-FIRST";
        writeGame(drive.filePath("hakchi/games/" + code));
        writeGame(pc.filePath(code));
        QVERIFY(Store::mutatePendingDeletes(pc.path(), {{code, false}}, {}, nullptr, nullptr));
        QVERIFY(Store::mutateUnselectedCodes(pc.path(), {code}, {}));
        struct Guard { ~Guard() { Store::setWriteHookForTesting({}); } } guard;
        Store::setWriteHookForTesting([&](const QString& path) {
            return path != Store::pendingDeletesFilePath(pc.path());
        });
        TaskRunner runner;
        TaskContext ctx(&runner);
        QCOMPARE(importUsbGames(drive.path(), target, pc.path(), ctx).failed, QStringList{code});
        QMap<QString, bool> pending;
        QSet<QString> unchecked;
        QVERIFY(Store::readPendingDeletes(pc.path(), &pending, nullptr));
        QVERIFY(Store::readUnselectedCodes(pc.path(), &unchecked));
        QVERIFY(pending.contains(code) && unchecked.contains(code));
    }

    void partialFailureCleansStaging() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        const QString broken = "CLV-U-BROKE";
        writeGame(drive.filePath("hakchi/games/" + broken));
        writeGame(drive.filePath("hakchi/games/CLV-U-OTHER"));
        const auto before = snapshot(drive.path());
        struct Guard { ~Guard() { Store::setWriteHookForTesting({}); } } guard;
        Store::setWriteHookForTesting([&](const QString& path) {
            return !path.endsWith(".import-tx-" + broken + ".json");
        });
        TaskRunner runner;
        TaskContext ctx(&runner);
        const auto result = importUsbGames(drive.path(), target, pc.path(), ctx);
        QCOMPARE(result.failed, QStringList{broken});
        QCOMPARE(result.added, QStringList{"CLV-U-OTHER"});
        QVERIFY(!QFileInfo::exists(pc.filePath(broken)));
        QVERIFY(QDir(pc.path()).entryList({".usb-import-*"}, QDir::Hidden | QDir::Dirs).isEmpty());
        QCOMPARE(snapshot(drive.path()), before);
    }

    void cancelDuringCopyCleansPartialFiles() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        const auto source = drive.filePath("hakchi/games/CLV-U-FIRST");
        writeGame(source);
        QFile file(source + "/game.sfc");
        QVERIFY(file.resize(1048576));
        const auto before = snapshot(drive.path());
        TaskRunner runner;
        TaskContext ctx(&runner);
        connect(&runner, &TaskRunner::progressChanged, &runner, [&](qint64 done, qint64 total) {
            if (done > 0 && done < total) runner.cancel();
        });
        QVERIFY(importUsbGames(drive.path(), target, pc.path(), ctx).cancelled);
        QVERIFY(QDir(pc.path()).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
        QCOMPARE(snapshot(drive.path()), before);
    }

    void damagedStateBlocksPublication() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        writeGame(drive.filePath("hakchi/games/CLV-U-FIRST"));
        QFile state(Store::tombstonesFilePath(pc.path()));
        QVERIFY(state.open(QIODevice::WriteOnly));
        QCOMPARE(state.write("{"), 1);
        state.close();
        const auto before = snapshot(pc.path());
        TaskRunner runner;
        TaskContext ctx(&runner);
        QCOMPARE(importUsbGames(drive.path(), target, pc.path(), ctx).failed, QStringList{"CLV-U-FIRST"});
        QCOMPARE(snapshot(pc.path()), before);
    }

    void cancelledBatchKeepsCompletedGame() {
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        writeGame(drive.filePath("hakchi/games/CLV-U-FIRST"));
        writeGame(drive.filePath("hakchi/games/CLV-U-OTHER"));
        const auto before = snapshot(drive.path());
        TaskRunner runner;
        TaskContext ctx(&runner);
        connect(&runner, &TaskRunner::logMessage, &runner, &TaskRunner::cancel);
        const auto result = importUsbGames(drive.path(), target, pc.path(), ctx);
        QVERIFY(result.cancelled);
        QCOMPARE(result.added, QStringList{"CLV-U-FIRST"});
        QVERIFY(!QFileInfo::exists(pc.filePath("CLV-U-OTHER")));
        QCOMPARE(snapshot(drive.path()), before);
    }

    void rejectsOverlappingLibraryAndLinkedDestinations() {
        QTemporaryDir drive, pc, outside;
        QVERIFY(drive.isValid() && pc.isValid() && outside.isValid());
        const QString code = "CLV-U-FIRST";
        writeGame(drive.filePath("hakchi/games/" + code));
        TaskRunner runner;
        TaskContext ctx(&runner);
        const auto before = snapshot(drive.path());
        QVERIFY_EXCEPTION_THROWN(importUsbGames(drive.path(), target, drive.filePath("hakchi"), ctx), std::runtime_error);
        QVERIFY(QFile::link(outside.path(), pc.filePath(code)));
        QCOMPARE(importUsbGames(drive.path(), target, pc.path(), ctx).failed, QStringList{code});
        QVERIFY(QDir(outside.path()).isEmpty());
        QCOMPARE(snapshot(drive.path()), before);
    }

    void combinedLayoutsStayUnchanged() {
        QTemporaryDir drive;
        QVERIFY(drive.isValid());
        const auto base = drive.filePath("hakchi/games");
        writeGame(base + "/snes-usa/001/CLV-U-FIRST");
        writeGame(base + "/snes-usa/010/CLV-U-OTHER");
        writeGame(base + "/000/CLV-U-OLDER");
        writeGame(base + "/CLV-U-FLATT");
        writeGame(base + "/nes-usa/001/CLV-H-WRONG");
        writeGame(base + "/000/CLV-P-STOCK");
        writeGame(base + "/000/CLV-S-00001");
        const auto before = snapshot(drive.path());
        const auto scan = scanUsbGames(drive.path(), target);
        QCOMPARE(scan.directories.keys(), QStringList({"CLV-U-FIRST","CLV-U-FLATT","CLV-U-OLDER","CLV-U-OTHER"}));
        QCOMPARE(snapshot(drive.path()), before);
    }

    void duplicateKeepsFirstNumberedCopy() {
        QTemporaryDir drive;
        QVERIFY(drive.isValid());
        const auto base = drive.filePath("hakchi/games");
        writeGame(base + "/snes-usa/002/CLV-U-DUPES");
        writeGame(base + "/snes-usa/010/CLV-U-DUPES");
        writeGame(base + "/CLV-U-DUPES");
        const auto scan = scanUsbGames(drive.path(), target);
        QCOMPARE(scan.directories.value("CLV-U-DUPES"), base + "/snes-usa/002/CLV-U-DUPES");
        QCOMPARE(scan.duplicates.size(), 2);
    }

    void skipsLinksAndMissingPayload() {
        QTemporaryDir drive, outside;
        QVERIFY(drive.isValid() && outside.isValid());
        const auto base = drive.filePath("hakchi/games");
        writeGame(outside.filePath("CLV-U-LINKS"));
        writeGame(base + "/000/CLV-U-BROKE");
        QVERIFY(QFile::remove(base + "/000/CLV-U-BROKE/game.sfc"));
        QVERIFY(QFile::link(outside.path(), base + "/001"));
        QVERIFY(QFile::link(outside.filePath("CLV-U-LINKS"), base + "/CLV-U-LINKS"));
        const auto before = snapshot(drive.path());
        const auto scan = scanUsbGames(drive.path(), target);
        QVERIFY(scan.directories.isEmpty());
        QCOMPARE(scan.invalid.size(), 1);
        QCOMPARE(snapshot(drive.path()), before);
    }

    void refusesSymlinkedLayoutAndMissingRoot() {
        QTemporaryDir drive, outside;
        QVERIFY(drive.isValid() && outside.isValid());
        QVERIFY_EXCEPTION_THROWN(scanUsbGames(drive.path(), target), std::runtime_error);
        QVERIFY(QDir(drive.path()).isEmpty());
        QVERIFY(QFile::link(outside.path(), drive.filePath("hakchi")));
        QVERIFY_EXCEPTION_THROWN(scanUsbGames(drive.path(), target), std::runtime_error);
        QVERIFY(QDir(outside.path()).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestUsbImport)
#include "test_usb_import.moc"
