#include "games/GameLibrary.h"

#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace hakchi::games;

namespace {
bool writeFile(const QString& path, const QByteArray& contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

struct ScopedPath {
    QByteArray old = qgetenv("PATH");
    ~ScopedPath() { qputenv("PATH", old); }
};
}

class TestRomArchives : public QObject {
    Q_OBJECT
private slots:
    void corruptArchiveLeavesLibraryEmpty() {
        QTemporaryDir tmp;
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        const QString path = tmp.filePath("bad.zip");
        QVERIFY(writeFile(path, "invalid"));
        QVERIFY_EXCEPTION_THROWN(lib.importRomOrArchive(path), std::runtime_error);
        QCOMPARE(readFile(path), QByteArray("invalid"));
        QVERIFY(QDir(lib.libraryDir()).entryList({"CLV-*"}, QDir::Dirs).isEmpty());
    }

    void skipLinksAndKeepNestedRegularFiles() {
        QTemporaryDir tmp;
        QVERIFY(QDir().mkpath(tmp.filePath("nested")));
        const QString link = tmp.filePath("nested/escape.nes");
        const QString outside = tmp.filePath("outside.nes");
        QVERIFY(writeFile(outside, "outside"));
        QVERIFY(QFile::link(outside, link));
        QVERIFY(writeFile(tmp.filePath("nested/Good Game.nes"), "regular"));
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        lib.setIncludeOriginalGames(false);
        QProcess pack;
        pack.setWorkingDirectory(tmp.path());
        pack.start("7z", {"a", "-snl", "mixed.7z", "nested"});
        QVERIFY(pack.waitForFinished());
        QCOMPARE(pack.exitCode(), 0);
        const auto entries = lib.importRomOrArchive(tmp.filePath("mixed.7z"));
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().desktop.name, QStringLiteral("Good Game"));
        QCOMPARE(readFile(outside), QByteArray("outside"));
    }

    void cancelRunningExtractor() {
        QTemporaryDir tmp;
        const QString tool = tmp.filePath("7z");
        QVERIFY(writeFile(tool, "#!/bin/sh\nif [ \"$1\" = l ]; then printf 'Path = test.nes\\nSize = 5\\n'; exit 0; fi\ntrap '' TERM\ntouch \"$0.started\"\nwhile :; do sleep 0.1; done\n"));
        QVERIFY(QFile::setPermissions(tool, QFile::ReadOwner | QFile::ExeOwner));
        ScopedPath env;
        qputenv("PATH", tmp.path().toUtf8() + ":" + env.old);
        const QString archive = tmp.filePath("input.7z");
        QVERIFY(writeFile(archive, "source"));
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        auto cancelled = [&] { return QFile::exists(tool + ".started"); };
        QElapsedTimer timer;
        timer.start();
        QVERIFY_EXCEPTION_THROWN(lib.importRomOrArchive(archive, false, false, cancelled), std::runtime_error);
        QVERIFY(cancelled());
        QVERIFY(timer.elapsed() < 5000);
        QCOMPARE(readFile(archive), QByteArray("source"));
        QVERIFY(QDir(lib.libraryDir()).entryList({"CLV-*"}, QDir::Dirs).isEmpty());
    }

    void failedAutoCompressionPublishesNothing() {
        QTemporaryDir tmp;
        const QString tool = tmp.filePath("7z");
        QVERIFY(writeFile(tool, "#!/bin/sh\nexit 2\n"));
        QVERIFY(QFile::setPermissions(tool, QFile::ReadOwner | QFile::ExeOwner));
        ScopedPath env;
        qputenv("PATH", tmp.path().toUtf8());
        const QString path = tmp.filePath("game.nes");
        QVERIFY(writeFile(path, "unchanged"));
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        QVERIFY_EXCEPTION_THROWN(lib.importRom(path, false, true), std::runtime_error);
        QCOMPARE(readFile(path), QByteArray("unchanged"));
        QVERIFY(QDir(lib.libraryDir()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
    }

    void invalidCompressorOutputDoesNotReplaceSource() {
        QTemporaryDir tmp;
        const QString tool = tmp.filePath("7z");
        QVERIFY(writeFile(tool, "#!/bin/sh\nif [ \"$1\" = a ]; then echo corrupt > \"$6\"; exit 0; fi\nexit 2\n"));
        QVERIFY(QFile::setPermissions(tool, QFile::ReadOwner | QFile::ExeOwner));
        ScopedPath env;
        qputenv("PATH", tmp.path().toUtf8());
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        const QString path = tmp.filePath("game.nes");
        QVERIFY(writeFile(path, "original"));
        const auto game = lib.importRom(path);
        const QString rom = QDir(game.directory).filePath(game.code + ".nes");
        const auto desktop = readFile(game.desktopPath);
        QString error;
        QVERIFY(!lib.compressGame(game.code, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(readFile(rom), QByteArray("original"));
        QCOMPARE(readFile(game.desktopPath), desktop);
        QVERIFY(!QFile::exists(rom + ".7z"));
    }

    void zipFallbackWithoutSevenZip() {
        QTemporaryDir tmp;
        const auto unzip = QStandardPaths::findExecutable("unzip");
        if (unzip.isEmpty()) QSKIP("unzip unavailable");
        QVERIFY(QFile::link(unzip, tmp.filePath("unzip")));
        QVERIFY(writeFile(tmp.filePath("Good Game.nes"), "regular"));
        QProcess pack;
        pack.setWorkingDirectory(tmp.path());
        pack.start("7z", {"a", "input.zip", "Good Game.nes"});
        QVERIFY(pack.waitForFinished());
        QCOMPARE(pack.exitCode(), 0);
        ScopedPath env;
        qputenv("PATH", tmp.path().toUtf8());
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        const auto entries = lib.importRomOrArchive(tmp.filePath("input.zip"));
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().desktop.name, QStringLiteral("Good Game"));
    }

    void zipFallbackTreatsLeadingDashAsLiteral() {
        QTemporaryDir tmp;
        const auto unzip = QStandardPaths::findExecutable("unzip");
        if (unzip.isEmpty()) QSKIP("unzip unavailable");
        QVERIFY(QFile::link(unzip, tmp.filePath("unzip")));
        QVERIFY(writeFile(tmp.filePath("-dash.sfc"), "expected"));
        QVERIFY(writeFile(tmp.filePath("other.txt"), "unrelated"));
        QProcess pack;
        pack.setWorkingDirectory(tmp.path());
        pack.start("7z", {"a", "--", "input.zip", "-dash.sfc", "other.txt"});
        QVERIFY(pack.waitForFinished());
        QCOMPARE(pack.exitCode(), 0);
        ScopedPath env;
        qputenv("PATH", tmp.path().toUtf8());
        QTemporaryDir output;
        QStringList paths;
        try {
            paths = archive::extract(tmp.filePath("input.zip"), output.path(), {});
        } catch (const std::exception& ex) {
            QFAIL(ex.what());
        }
        QCOMPARE(paths.size(), 1);
        QCOMPARE(QFileInfo(paths.first()).fileName(), QStringLiteral("-dash.sfc"));
        QCOMPARE(readFile(paths.first()), QByteArray("expected"));
    }

    void sevenZipCrLfListingSeparatesMembers() {
        QTemporaryDir tmp;
        const QString tool = tmp.filePath("7z");
        QVERIFY(writeFile(tool, R"sh(#!/bin/sh
case "$1" in
  l) printf 'Path = folder.nes\r\nFolder = +\r\nSize = 0\r\n\r\nPath = a.nes\r\nSize = 3\r\n\r\nPath = b.nes\r\nSize = 3\r\n' ;;
  x) case "$7" in a.nes) printf aaa ;; b.nes) printf bbb ;; *) exit 1 ;; esac ;;
  *) exit 1 ;;
esac
)sh"));
        QVERIFY(QFile::setPermissions(tool, QFile::ReadOwner | QFile::ExeOwner));
        ScopedPath env;
        qputenv("PATH", tmp.path().toUtf8());
        QTemporaryDir output;
        QStringList paths;
        try {
            paths = archive::extract(tmp.filePath("input.7z"), output.path(), {});
        } catch (const std::exception& ex) {
            QFAIL(ex.what());
        }
        QCOMPARE(paths.size(), 2);
        QCOMPARE(readFile(paths.at(0)), QByteArray("aaa"));
        QCOMPARE(readFile(paths.at(1)), QByteArray("bbb"));
    }

    void retroArchSnesMetadataSurvivesRoundTrip() {
        QTemporaryDir tmp;
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        lib.setConsoleType(hakchi::core::ConsoleType::NES);
        const QString path = tmp.filePath("retro.sfc");
        QVERIFY(writeFile(path, QByteArray(65536, 'R')));
        const auto game = lib.importRom(path, false);
        QVERIFY(game.desktop.exec.contains("snes9x"));
        auto desktop = game.desktop;
        desktop.status = QStringLiteral("reviewed");
        QVERIFY(lib.saveGame(game.code, desktop, true));
        for (bool compress : {true, false}) {
            QString error;
            const bool ok = compress ? lib.compressGame(game.code, &error)
                                     : lib.decompressGame(game.code, &error);
            QVERIFY2(ok, qPrintable(error));
            const auto saved = readFile(game.desktopPath);
            QVERIFY(saved.contains("Status=reviewed\n"));
            QVERIFY(saved.contains("MyPlayDemoTime=45\n"));
            lib.reload();
        }
    }

    void cancelBetweenMembersReportsCancellation() {
        QTemporaryDir tmp;
        QVERIFY(writeFile(tmp.filePath("a.nes"), "first"));
        QVERIFY(writeFile(tmp.filePath("b.nes"), "second"));
        QProcess pack;
        pack.setWorkingDirectory(tmp.path());
        pack.start("7z", {"a", "pair.7z", "a.nes", "b.nes"});
        QVERIFY(pack.waitForFinished());
        QCOMPARE(pack.exitCode(), 0);
        const auto path = tmp.filePath("pair.7z");
        const auto original = readFile(path);
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        lib.setIncludeOriginalGames(false);
        const auto cancel = [&] { return !lib.games().isEmpty(); };
        try {
            lib.importRomOrArchive(path, false, false, cancel);
            QFAIL("A partial import must report cancellation");
        } catch (const std::runtime_error& ex) {
            QCOMPARE(QByteArray(ex.what()), QByteArray("Archive operation cancelled."));
        }
        lib.reload();
        QCOMPARE(lib.games().size(), 1);
        QVERIFY(QFileInfo::exists(lib.games().first().desktopPath));
        QCOMPARE(readFile(path), original);
    }

    void decompressIgnoresUnrelatedMembers() {
        QTemporaryDir tmp;
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        const QString path = tmp.filePath("game.nes");
        QVERIFY(writeFile(path, "original"));
        const auto game = lib.importRom(path, false, true);
        const QDir dir(game.directory);
        const QString rom = dir.filePath(game.code + ".nes");
        const QString sidecar = dir.filePath("gamegenie.txt");
        QVERIFY(writeFile(sidecar, "keep"));
        QVERIFY(writeFile(tmp.filePath("gamegenie.txt"), "unwanted"));
        QProcess pack;
        pack.setWorkingDirectory(tmp.path());
        pack.start("7z", {"a", rom + ".7z", "gamegenie.txt"});
        QVERIFY(pack.waitForFinished());
        QCOMPARE(pack.exitCode(), 0);
        QString error;
        QVERIFY2(lib.decompressGame(game.code, &error), qPrintable(error));
        QCOMPARE(readFile(sidecar), QByteArray("keep"));
        QCOMPARE(readFile(rom), QByteArray("original"));
        QVERIFY(!QFile::exists(rom + ".7z"));
    }

    void usbReimportAndCompressionPreserveSidecars() {
        QTemporaryDir tmp;
        const QString folder = tmp.filePath("000");
        QVERIFY(QDir().mkdir(folder));
        GameLibrary lib(LibraryRole::UsbLibrary, folder);
        lib.setConsoleType(hakchi::core::ConsoleType::SNES_USA);
        const QString source = tmp.filePath("game.sfc");
        const QByteArray bytes(65536, 'B');
        QVERIFY(writeFile(source, bytes));
        const auto game = lib.importRom(source, false);
        const QDir dir(game.directory);
        const QString extra = dir.filePath("AAA.7z");
        QVERIFY(writeFile(extra, "unrelated"));
        const auto replacement = lib.importRom(source, true);
        QCOMPARE(replacement.code, game.code);
        QVERIFY(!dir.exists(game.code + ".sfc"));
        QVERIFY(dir.exists(game.code + ".sfrom"));
        QString error;
        QVERIFY2(lib.compressGame(game.code, &error), qPrintable(error));
        QVERIFY(dir.exists(game.code + ".sfrom.7z"));
        QVERIFY2(lib.decompressGame(game.code, &error), qPrintable(error));
        QCOMPARE(readFile(extra), QByteArray("unrelated"));
        QCOMPARE(readFile(source), bytes);
        QVERIFY(QDir(folder).entryList({".cloverkit-*"}, QDir::Dirs | QDir::Hidden).isEmpty());
    }

    void failedReimportPreservesOriginal() {
        QTemporaryDir tmp;
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        lib.setConsoleType(hakchi::core::ConsoleType::SNES_USA);
        const QString path = tmp.filePath("game.sfc");
        const QByteArray bytes(65536, 'A');
        QVERIFY(writeFile(path, bytes));
        const auto game = lib.importRom(path, false);
        const QDir dir(game.directory);
        const QString oldRom = dir.filePath(game.code + ".sfc");
        const QString replacement = dir.filePath(game.code + ".sfrom");
        QVERIFY(QFile::rename(game.desktopPath, game.desktopPath + ".bak"));
        QVERIFY(QDir().mkdir(game.desktopPath));
        QVERIFY_EXCEPTION_THROWN(lib.importRom(path, true), std::runtime_error);
        QCOMPARE(readFile(path), bytes);
        QCOMPARE(readFile(oldRom), bytes);
        QVERIFY(!QFile::exists(replacement));
    }

    void cancelledCompressionLeavesSourceAndMetadata() {
        QTemporaryDir tmp;
        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath("games"));
        const QString path = tmp.filePath("game.nes");
        QVERIFY(writeFile(path, "initial"));
        const auto game = lib.importRom(path);
        const auto desktop = readFile(game.desktopPath);
        const QString rom = QDir(game.directory).filePath(game.code + ".nes");
        QString error;
        QVERIFY(!lib.compressGame(game.code, &error, [] { return true; }));
        QCOMPARE(readFile(rom), QByteArray("initial"));
        QCOMPARE(readFile(game.desktopPath), desktop);
        QVERIFY(!QFile::exists(rom + ".7z"));
        QVERIFY2(lib.compressGame(game.code, &error), qPrintable(error));
        const auto compressedDesktop = readFile(game.desktopPath);
        const auto compressed = readFile(rom + ".7z");
        QVERIFY(!lib.decompressGame(game.code, &error, [] { return true; }));
        QCOMPARE(readFile(rom + ".7z"), compressed);
        QCOMPARE(readFile(game.desktopPath), compressedDesktop);
        QVERIFY(!QFile::exists(rom));
    }
};

QTEST_GUILESS_MAIN(TestRomArchives)
#include "test_rom_archives.moc"
