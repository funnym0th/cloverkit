#include "core/TargetConsole.h"
#include "games/CoreRegistry.h"
#include "games/FolderStructure.h"
#include "games/GameLibrary.h"
#include "ui/SettingsDialog.h"
#include "ui/MainWindow.h"
#include "core/HakchiManager.h"

#include <QBuffer>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace hakchi::core;
using namespace hakchi::games;
using namespace hakchi::ui;

class TestTargetConsole : public QObject {
    Q_OBJECT
    QTemporaryDir temp;

private slots:
    void initTestCase() {
        QVERIFY(temp.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("CloverKitTests"));
        QCoreApplication::setApplicationName(QStringLiteral("TargetConsole"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(QSettings().fileName().startsWith(temp.path() + QLatin1Char('/')));
    }

    void init() { QSettings().clear(); }

    void retiredUsbNotePreferenceIsIgnored() {
        QSettings old;
        old.setValue("usb/builtInNoteMode", 3);
        old.setValue("sync/maxGamesPerFolder", 25);
        SettingsDialog dialog(AppSettings::load(), false, ConsoleType::Unknown, {});
        for (auto* label : dialog.findChildren<QLabel*>())
            QVERIFY(!label->text().contains("USB Drive Manager"));
        for (auto* combo : dialog.findChildren<QComboBox*>())
            QCOMPARE(combo->findText("Hide Canoe"), -1);
        QCOMPARE(dialog.settings().maxGamesPerFolder, 25);
        old.remove("usb/builtInNoteMode");
        dialog.settings().save();
        QVERIFY(!old.contains("usb/builtInNoteMode"));
        QCOMPARE(old.value("sync/maxGamesPerFolder").toInt(), 25);
    }

    void unsetAndInvalidTargets() {
        QCOMPARE(AppSettings::load().targetConsole, ConsoleType::Unknown);
        QSettings().setValue(QLatin1String(kTargetConsoleSettingsKey), QStringLiteral("invalid"));
        QVERIFY(!hasTargetConsole());
        QCOMPARE(effectiveWorkspaceConsole(false, ConsoleType::NES, loadTargetConsole()), ConsoleType::Unknown);
        GameLibrary lib(LibraryRole::PcLibrary, temp.filePath(QStringLiteral("library")));
        QCOMPARE(lib.consoleType(), ConsoleType::Unknown);
        const auto path = FolderStructure::pathForLibrary(temp.path(), ConsoleType::Unknown);
        QVERIFY(path.isEmpty());
        QVERIFY(!FolderStructure().save(path));
        QVERIFY(!QFile::exists(temp.filePath(QStringLiteral("folders_.json"))));
    }

    void rejectUnsupportedTargets() {
        for (const auto& code : QStringList{"md-usa", "md-eur", "md-jpn", "md-asia"}) {
            const auto type = systemCodeToConsoleType(code);
            QSettings().setValue(QLatin1String(kTargetConsoleSettingsKey), code);
            QCOMPARE(loadTargetConsole(), ConsoleType::Unknown);
            saveTargetConsole(ConsoleType::NES);
            saveTargetConsole(type);
            QCOMPARE(loadTargetConsole(), ConsoleType::NES);
            QCOMPARE(effectiveSyncConsole(type, ConsoleType::NES), ConsoleType::Unknown);
            QCOMPARE(effectiveWorkspaceConsole(true, type, ConsoleType::NES), ConsoleType::Unknown);
        }
    }

    void settingsAndDetection() {
        SettingsDialog offline(AppSettings::load(), false, ConsoleType::Unknown, {});
        auto* combo = offline.findChild<QComboBox*>(QStringLiteral("targetConsole"));
        QVERIFY(combo && combo->isEnabled());
        QCOMPARE(combo->count(), 7); // Unset plus the six supported Nintendo consoles.
        QCOMPARE(offline.settings().targetConsole, ConsoleType::Unknown);
        combo->setCurrentIndex(combo->findData(static_cast<int>(ConsoleType::Famicom)));
        offline.settings().save();
        QCOMPARE(AppSettings::load().targetConsole, ConsoleType::Famicom);
        QCOMPARE(effectiveWorkspaceConsole(false, ConsoleType::NES, loadTargetConsole()), ConsoleType::Famicom);
        QCOMPARE(effectiveWorkspaceConsole(true, ConsoleType::NES, loadTargetConsole()), ConsoleType::NES);
        QCOMPARE(effectiveSyncConsole(ConsoleType::NES, loadTargetConsole()), ConsoleType::NES);
        QCOMPARE(effectiveSyncConsole(ConsoleType::Unknown, loadTargetConsole()), ConsoleType::Famicom);
        saveTargetConsole(ConsoleType::NES);
        SettingsDialog online(AppSettings::load(), true, ConsoleType::SNES_USA, {});
        auto* detected = online.findChild<QComboBox*>(QStringLiteral("targetConsole"));
        QVERIFY(detected && !detected->isEnabled());
        QCOMPARE(online.settings().targetConsole, ConsoleType::SNES_USA);
        saveTargetConsole(ConsoleType::Unknown);
        QVERIFY(!hasTargetConsole());
    }

    void onlineAwaitingDetection() {
        saveTargetConsole(ConsoleType::NES);
        SettingsDialog dialog(AppSettings::load(), true, ConsoleType::Unknown, {});
        auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("targetConsole"));
        QVERIFY(combo && combo->isEnabled());
        QCOMPARE(dialog.settings().targetConsole, ConsoleType::NES);
        dialog.updateDetectedTarget(ConsoleType::SNES_USA);
        QVERIFY(!combo->isEnabled());
        QCOMPARE(dialog.settings().targetConsole, ConsoleType::SNES_USA);
    }

    void missingTargetItemKeepsSelection() {
        saveTargetConsole(ConsoleType::NES);
        SettingsDialog dialog(AppSettings::load(), false, ConsoleType::Unknown, {});
        auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("targetConsole"));
        QVERIFY(combo);
        const int index = combo->findData(static_cast<int>(ConsoleType::SNES_USA));
        QVERIFY(index >= 0);
        combo->removeItem(index);
        dialog.updateDetectedTarget(ConsoleType::SNES_USA);
        QVERIFY(combo->isEnabled());
        QCOMPARE(dialog.settings().targetConsole, ConsoleType::NES);
    }

    void detectionWhileSettingsOpen() {
        saveTargetConsole(ConsoleType::NES);
        SettingsDialog dialog(AppSettings::load(), false, ConsoleType::Unknown, {});
        auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("targetConsole"));
        QVERIFY(combo && combo->isEnabled());
        saveTargetConsole(ConsoleType::SNES_USA);
        dialog.updateDetectedTarget(ConsoleType::SNES_USA);
        QVERIFY(!combo->isEnabled());
        QCOMPARE(dialog.settings().targetConsole, ConsoleType::SNES_USA);
        dialog.updateDetectedTarget(ConsoleType::Unknown);
        QVERIFY(combo->isEnabled());
        dialog.settings().save();
        QCOMPARE(loadTargetConsole(), ConsoleType::SNES_USA);
        QVERIFY(!dialog.consoleConfigModified());

        // A deliberate change after disconnect must still stick.
        combo->setCurrentIndex(combo->findData(static_cast<int>(ConsoleType::SuperFamicom)));
        dialog.settings().save();
        QCOMPARE(loadTargetConsole(), ConsoleType::SuperFamicom);
    }

    void syncRequiresCompletedHandshake() {
        ConsoleInfo info;
        info.state = ConnectionState::Online;
        info.sshSessionId = 41;
        info.detectedConsole = ConsoleType::SNES_USA;
        info.systemCode = QStringLiteral("snes-usa");
        const ConsoleSession session{info.sshSessionId, info.detectedConsole};
        // The model may be known before storage and firmware checks finish.
        QVERIFY(!session.matches(info, 41));
        info.canInteract = true;
        QVERIFY(!session.matchesPreview(info, 41, info.detectedConsole));
        info.canSync = true;
        QVERIFY(session.matchesPreview(info, 41, info.detectedConsole));
        info.canInteract = false;
        QVERIFY(!session.matches(info, 41));
        info.canInteract = true;
        info.minimalMemboot = true;
        QVERIFY(!session.matches(info, 41));
    }

    void restorePromptRetainsScannedSessionAcrossModalLoop() {
        ConsoleInfo info;
        info.state = ConnectionState::Online;
        info.sshSessionId = 27;
        info.detectedConsole = ConsoleType::SNES_USA;
        info.systemCode = "snes-usa";
        info.canInteract = info.canSync = true;
        std::optional<PendingConsoleImportPrompt> pending = PendingConsoleImportPrompt{
            {info.sshSessionId, info.detectedConsole}, temp.path(), {"CLV-U-CHECK"}};
        const auto prompt = *pending;
        pending.reset(); // The timer already owns a copy when the disconnect arrives.
        QVERIFY(prompt.matches(info, 27, temp.path()));
        QVERIFY(!prompt.matches(info, 27, temp.filePath("other")));
        QVERIFY(!prompt.matches(info, 0, temp.path()));
        QVERIFY(!prompt.matches(info, 28, temp.path()));
        info.sshSessionId = 28;
        QVERIFY(!prompt.matches(info, 28, temp.path()));
        QVERIFY(!prompt.session.matches(info, 28)); // worker check after dispatch
    }

    void queuedSettingsRetainOriginalConnection() {
        ConsoleInfo info;
        info.state = ConnectionState::Online;
        info.sshSessionId = 17;
        info.detectedConsole = ConsoleType::NES;
        info.systemCode = QStringLiteral("nes-usa");
        info.canInteract = info.canSync = true;
        const RemoteConfigUpdate pending{{info.sshSessionId, info.detectedConsole},
                                         {{"disable_armet", "y"}}};
        QVERIFY(pending.session.matches(info, 17));
        const auto dispatched = pending;
        QVERIFY(!dispatched.session.matches(info, 18)); // Reconnect before the UI update.
        info.sshSessionId = 18;
        QVERIFY(!dispatched.session.matches(info, 18)); // Same model, new connection.
        info.sshSessionId = 17;
        info.detectedConsole = ConsoleType::SNES_USA;
        info.systemCode = QStringLiteral("snes-usa");
        QVERIFY(!dispatched.session.matches(info, 17));
        HakchiManager disconnected;
        QVERIFY_EXCEPTION_THROWN(disconnected.syncRemoteConfig(dispatched), hakchi::shell::ShellException);
    }

    void syncConfirmationRequiresOriginalSession() {
        ConsoleInfo info;
        info.state = ConnectionState::Online;
        info.sshSessionId = 41;
        info.detectedConsole = ConsoleType::SNES_USA;
        info.systemCode = QStringLiteral("snes-usa");
        info.canInteract = info.canSync = true;
        const ConsoleSession approval{info.sshSessionId, info.detectedConsole};
        QVERIFY(approval.matches(info, 41));
        QVERIFY(approval.matchesPreview(info, 41, ConsoleType::SNES_USA));
        QVERIFY(!approval.matchesPreview(info, 41, ConsoleType::NES));
        QVERIFY(!approval.matchesPreview(info, 41, ConsoleType::Unknown));
        QVERIFY(!approval.matches(info, 0));
        QVERIFY(!approval.matches(info, 42)); // SSH reconnected before the UI received the update.
        info.sshSessionId = 42;
        QVERIFY(!approval.matches(info, 42)); // Even the same model requires a new confirmation.
        QVERIFY(!approval.matches(info, 41));
        info.sshSessionId = 41;
        info.state = ConnectionState::Disconnected;
        QVERIFY(!approval.matches(info, 41));
        info.state = ConnectionState::Online;
        info.systemCode = QStringLiteral("nes-usa");
        QVERIFY(!approval.matches(info, 41));
        info.detectedConsole = ConsoleType::NES;
        QVERIFY(!approval.matches(info, 41));
        info.systemCode = QStringLiteral("snes-usa");
        QVERIFY(!approval.matches(info, 41));
        info.detectedConsole = ConsoleType::Unknown;
        QVERIFY(!approval.matches(info, 41));
    }

    void fullProfileUpgrade_data() {
        QTest::addColumn<bool>("withDeletionHistory");
        QTest::newRow("v0.1.3") << false;
        QTest::newRow("with-deletion-history") << true;
    }

    void fullProfileUpgrade() {
        QFETCH(bool, withDeletionHistory);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QSettings old;
        old.setValue("usb/builtInNoteMode", 2);
        old.setValue("sync/maxGamesPerFolder", 25);
        old.setValue("import/compressRoms", false);
        QMap<QString, QByteArray> files{
            {".selection.json", R"({"unselected":["CLV-U-BBBBB","CLV-U-CCCCC"]})"},
            {".pending_delete.json", R"({"CLV-U-CCCCC":true})"},
            {"folders.json", R"({"enabled":true,"root":{"name":"Unscoped"}})"},
            {"folders_snes-usa.json", R"({"enabled":true,"root":{"name":"Home","subfolders":[{"name":"Favorites","gameCodes":["CLV-U-AAAAA"]}]}})"}
        };
        // v0.1.3 did not write these two files. Also exercise a partially upgraded profile.
        if (withDeletionHistory) {
            files[".deleted.json"] = R"({"version":1,"deleted":["CLV-U-DDDDD"]})";
            files[".seen_codes.json"] = R"({"version":1,"seen":["CLV-U-AAAAA","CLV-U-DDDDD"]})";
        }
        for (const QString code : {"CLV-U-AAAAA", "CLV-U-BBBBB", "CLV-U-CCCCC"}) {
            QVERIFY(QDir(root.path()).mkdir(code));
            files[code + "/" + code + ".desktop"] =
                QString("[Desktop Entry]\nName=%1\nExec=/bin/test /var/games/%1/game.sfc\n").arg(code).toUtf8();
            files[code + "/game.sfc"] = QByteArray(1024, 'x');
        }
        QImage cover(20, 20, QImage::Format_RGB32);
        cover.fill(Qt::blue);
        QBuffer image;
        QVERIFY(image.open(QIODevice::WriteOnly));
        QVERIFY(cover.save(&image, "PNG"));
        files["CLV-U-AAAAA/CLV-U-AAAAA.png"] = image.data();
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            QFile file(root.filePath(it.key()));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(it.value()), it.value().size());
        }

        QCOMPARE(AppSettings::load().targetConsole, ConsoleType::Unknown);
        SettingsDialog dialog(AppSettings::load(), false, ConsoleType::Unknown, {});
        auto* target = dialog.findChild<QComboBox*>("targetConsole");
        QVERIFY(target);
        target->setCurrentIndex(target->findData(static_cast<int>(ConsoleType::SNES_USA)));
        dialog.settings().save();
        const auto settings = AppSettings::load();
        QCOMPARE(settings.targetConsole, ConsoleType::SNES_USA);
        QVERIFY(!settings.compressRomsOnImport);
        QCOMPARE(settings.maxGamesPerFolder, 25);
        for (auto type : {settings.targetConsole, ConsoleType::NES, settings.targetConsole}) {
            saveTargetConsole(type);
            GameLibrary lib(LibraryRole::PcLibrary, root.path());
            lib.setIncludeOriginalGames(false);
            lib.setConsoleType(loadTargetConsole());
            lib.reload();
            QVERIFY(!lib.isDeletionStateDamaged());
            QCOMPARE(lib.games().size(), 3);
            const auto* selected = lib.findByCode("CLV-U-AAAAA");
            QVERIFY(selected && selected->selected && !selected->coverPath.isEmpty());
            const auto* unselected = lib.findByCode("CLV-U-BBBBB");
            QVERIFY(unselected && !unselected->selected);
            const auto* pending = lib.findByCode("CLV-U-CCCCC");
            QVERIFY(pending && !pending->selected && lib.isPendingDelete(pending->code));
            QVERIFY(lib.pendingDeletePreviousSelection(pending->code, false));
            QCOMPARE(lib.isTombstoned("CLV-U-DDDDD"), withDeletionHistory);
            QCOMPARE(lib.isSeenCode(selected->code), withDeletionHistory);
            FolderStructure folders;
            QCOMPARE(folders.load(FolderStructure::pathForLibrary(root.path(), lib.consoleType())),
                     type == ConsoleType::SNES_USA);
            if (type == ConsoleType::SNES_USA) {
                QVERIFY(folders.enabled);
                QCOMPARE(folders.root.subfolders.size(), 1);
                QCOMPARE(folders.root.subfolders.first().name, "Favorites");
                QVERIFY(folders.allAssignedCodes().contains(selected->code));
            }
        }
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            QFile file(root.filePath(it.key()));
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(it.key()));
            QCOMPARE(file.readAll(), it.value());
        }
    }

    void perModelFolderLayouts() {
        const auto models = selectableTargetConsoles();
        const QVector<ConsoleType> expected{ConsoleType::NES, ConsoleType::Famicom, ConsoleType::ShonenJump,
                                            ConsoleType::SNES_USA, ConsoleType::SNES_EUR, ConsoleType::SuperFamicom};
        QCOMPARE(models, expected);
        for (auto type : models) {
            saveTargetConsole(type);
            QCOMPARE(AppSettings::load().targetConsole, type);
            const auto path = FolderStructure::pathForLibrary(temp.path(), loadTargetConsole());
            QCOMPARE(path, temp.filePath(QStringLiteral("folders_%1.json").arg(consoleTypeToSystemCode(type))));
            FolderStructure layout;
            layout.enabled = true;
            layout.root.name = consoleTypeDisplayName(type);
            QVERIFY(layout.save(path));
        }
        for (auto type : models) {
            FolderStructure layout;
            QVERIFY(layout.load(FolderStructure::pathForLibrary(temp.path(), type)));
            QVERIFY(layout.enabled);
            QCOMPARE(layout.root.name, consoleTypeDisplayName(type));
        }
    }

    void remoteProbeDistinguishesScriptsFromNativeExecutables() {
        QTemporaryDir bin;
        QVERIFY(bin.isValid());
        QVERIFY(QFile::link(QStringLiteral("/bin/sh"), bin.filePath("canoe-shvc")));
        QFile script(bin.filePath("kachikachi"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\ntouch \"$0.ran\"\n");
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::ExeOwner));
        QProcess probe;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("PATH", bin.path() + ":/usr/bin:/bin");
        probe.setProcessEnvironment(env);
        probe.start("/bin/sh", {"-c", remoteBinaryProbeCommand()});
        QVERIFY(probe.waitForFinished());
        QCOMPARE(probe.exitCode(), 0);
        const auto lines = probe.readAllStandardOutput().split('\n');
        QVERIFY(lines.contains("canoe-shvc"));
        QVERIFY(lines.contains("missing/kachikachi"));
        QVERIFY(!lines.contains("kachikachi"));
        QVERIFY(!QFile::exists(bin.filePath("kachikachi.ran")));
    }

    void builtInNotes() {
        const auto canoe = QStringLiteral("/bin/clover-canoe-shvc-wr -rom game.sfrom");
        const auto kachi = QStringLiteral("/bin/clover-kachikachi-wr game.nes");
        for (auto type : selectableTargetConsoles()) {
            QCOMPARE(CoreRegistry::builtInMismatchNote(canoe, type).isEmpty(), isSnes(type));
            QCOMPARE(CoreRegistry::builtInMismatchNote(kachi, type).isEmpty(), isNes(type));
            QVERIFY(CoreRegistry::builtInMismatchNote(QStringLiteral("/bin/snes9x game.sfc"), type).isEmpty());
            const QSet<QString> wrappers{"clover-canoe-shvc-wr", "clover-kachikachi-wr", "retroarch", "fceumm"};
            for (const auto& exec : {canoe, kachi}) {
                const auto core = CoreRegistry::matchCoreFromExec(exec);
                QVERIFY(core.has_value());
                const bool nativeFamily = exec == canoe ? isSnes(type) : isNes(type);
                const auto check = [&](const QSet<QString>& bins, bool available) {
                    QCOMPARE(CoreRegistry::isCoreAvailableForConsole(*core, type, bins), available);
                    QCOMPARE(CoreRegistry::builtInMismatchNote(exec, type, bins).isEmpty(), available);
                };
                check({}, nativeFamily);
                check(wrappers, nativeFamily);
                check({"canoe-shvc", "kachikachi"}, true);
                check({"missing/canoe-shvc", "missing/kachikachi"}, false);
            }
        }
        QVERIFY(CoreRegistry::builtInMismatchNote(canoe, ConsoleType::Unknown).isEmpty());
        QVERIFY(CoreRegistry::builtInMismatchNote(kachi, ConsoleType::Unknown).isEmpty());
    }
};

QTEST_MAIN(TestTargetConsole)
#include "test_target_console.moc"
