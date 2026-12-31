#include "games/GameLibrary.h"
#include "tasks/SyncTasks.h"
#include "ui/GamesPage.h"
#include "ui/MainWindow.h"
#include "core/TargetConsole.h"

#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QSemaphore>
#include <QStandardPaths>
#include <sys/stat.h>

#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QLabel>
#include <QMimeData>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QUrl>
#include <QtTest/QtTest>

using namespace hakchi::core;
using namespace hakchi::games;
using namespace hakchi::tasks;
using namespace hakchi::ui;

class TestOfflineWorkspace : public QObject {
    Q_OBJECT

private:
    static QString createDummyRom(const QTemporaryDir& dir, const QString& filename, char fill) {
        const QString path = dir.filePath(filename);
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(QByteArray(65536, fill));
        }
        return path;
    }

    static QMap<QString, QString> visibleGameStatuses(QTreeWidget* tree) {
        QMap<QString, QString> out;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            auto* group = tree->topLevelItem(i);
            for (int j = 0; j < group->childCount(); ++j) {
                auto* item = group->child(j);
                out.insert(item->data(0, Qt::UserRole).toString(), item->text(1));
            }
        }
        return out;
    }

    QTemporaryDir profile;

private slots:
    void initTestCase() {
        QVERIFY(profile.isValid());
        QCoreApplication::setApplicationName("OfflineWorkspaceTests");
        qputenv("XDG_DATA_HOME", profile.path().toUtf8());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile.path());
        QVERIFY(QSettings().fileName().startsWith(profile.path() + '/'));
        QVERIFY(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                    .startsWith(profile.path() + '/'));
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    }

    void offlineUsbActionsReplaceDriveManager() {
        saveTargetConsole(ConsoleType::SNES_USA);
        MainWindow window;
        QStringList usbActions;
        for (auto* action : window.findChildren<QAction*>()) {
            const auto text = action->text().remove('&');
            QVERIFY(!text.contains("USB Drive Manager"));
            if (action->isEnabled() && (text.startsWith("Import Games from USB") ||
                                        text.startsWith("Export to USB")))
                usbActions.append(text.section('.', 0, 0));
        }
        usbActions.sort();
        const QStringList expected{"Export to USB", "Import Games from USB"};
        QCOMPARE(usbActions, expected);
    }

    void offlineUsbExportPreviewsBeforeWriting_data() {
        QTest::addColumn<QString>("scenario");
        for (const char* name : {"apply", "previous-failure", "cancel-before-dialog",
                                 "superseded", "changed-during-dialog", "closed"}) {
            QTest::newRow(name) << QString::fromLatin1(name);
        }
    }

    void offlineUsbExportPreviewsBeforeWriting() {
        QFETCH(QString, scenario);
        saveTargetConsole(ConsoleType::SNES_USA);
        QTemporaryDir drive;
        QVERIFY(drive.isValid());
        MainWindow window;
        window.show();
        QAction* action = nullptr;
        for (auto* candidate : window.findChildren<QAction*>()) {
            if (candidate->text().contains("xport to USB")) action = candidate;
        }
        QVERIFY(action && action->isEnabled());
        auto* runner = window.findChild<TaskRunner*>();
        QVERIFY(runner);
        QSignalSpy finished(runner, &TaskRunner::finished);
        // Simulate another task that starts AND finishes before the queued
        // dialog runs. An isRunning() check alone cannot detect this.
        auto intervene = [runner] {
            runner->start("Other task", [](TaskContext&) { return true; });
            runner->wait();
        };
        bool completed = false;
        connect(runner, &TaskRunner::finished, &window, [&](bool ok, const QString&, quint64 id) {
            if (id != runner->currentTaskId()) return;
            if (completed) return;
            completed = true;
            QVERIFY(ok);
            if (scenario == "cancel-before-dialog") runner->cancel();
            if (scenario == "superseded") intervene();
            if (scenario == "closed") window.close();
        });
        bool previewed = false;
        QTimer modal;
        connect(&modal, &QTimer::timeout, &window, [&] {
            auto* widget = QApplication::activeModalWidget();
            if (auto* dialog = qobject_cast<QFileDialog*>(widget)) {
                dialog->setDirectory(drive.path());
                if (scenario == "previous-failure") {
                    // Leave the earlier failure queued until the preview has started.
                    runner->start("Earlier task", [](TaskContext&) { return false; });
                    runner->wait();
                }
                QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            } else if (auto* box = qobject_cast<QMessageBox*>(widget)) {
                previewed = box->informativeText().contains("Filesystem:")
                    && box->text().contains("SNES Classic (USA)")
                    && box->text().contains(drive.path()) && QDir(drive.path()).isEmpty();
                if (previewed && scenario == "changed-during-dialog") intervene();
                if (previewed && box->button(QMessageBox::Apply)) box->button(QMessageBox::Apply)->click();
                else box->reject();
            } else if (widget) {
                widget->close();
            }
        });
        modal.start(25);
        action->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(completed, 5000);
        if (scenario != "apply" && scenario != "previous-failure") {
            // Drain both the queued dialog and any follow-up task completions.
            QTest::qWait(100);
            runner->wait();
            QCoreApplication::processEvents();
            QCOMPARE(previewed, scenario == "changed-during-dialog");
            QCOMPARE(finished.size(), (scenario == "superseded" || scenario == "changed-during-dialog") ? 2 : 1);
            QVERIFY(QDir(drive.path()).isEmpty());
            return;
        }
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), scenario == "previous-failure" ? 3 : 2, 5000);
        if (scenario == "previous-failure") {
            QVERIFY(!finished.first().first().toBool());
            QVERIFY(finished.at(0).at(2).toULongLong() < finished.at(1).at(2).toULongLong());
        }
        QVERIFY(previewed);
        QVERIFY(finished.last().first().toBool());
        QVERIFY(QFileInfo::exists(drive.filePath("hakchi/games/snes-usa/.cloverkit-export.json")));
        QVERIFY(action->isEnabled());
    }

    void offlineUsbImport_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto* name : {"accept", "cancel", "superseded"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }

    void offlineUsbImport() {
        QFETCH(QString, scenario);
        saveTargetConsole(ConsoleType::SNES_USA);
        QTemporaryDir drive, pc;
        QVERIFY(drive.isValid() && pc.isValid());
        const QString code = "CLV-U-TESTX";
        const QString folder = drive.filePath("hakchi/games/001/" + code);
        QVERIFY(QDir().mkpath(folder));
        QFile desktop(folder + "/" + code + ".desktop");
        QVERIFY(desktop.open(QIODevice::WriteOnly));
        QVERIFY(desktop.write("[Desktop Entry]\nName=USB Test\nExec=/bin/test /var/games/CLV-U-TESTX/game.sfc\n"
                              "[X-CLOVER Game]\nCode=CLV-U-TESTX\n") > 0);
        desktop.close();
        QFile rom(folder + "/game.sfc");
        QVERIFY(rom.open(QIODevice::WriteOnly));
        QCOMPARE(rom.write("fixture"), 7);
        rom.close();

        MainWindow window;
        window.show();
        auto* library = window.findChild<GameLibrary*>();
        auto* runner = window.findChild<TaskRunner*>();
        QVERIFY(library && runner);
        library->setLibraryDir(pc.path());
        QAction* action = nullptr;
        for (auto* candidate : window.findChildren<QAction*>()) {
            if (candidate->text().contains("Import Games from USB")) action = candidate;
        }
        QVERIFY(action && action->isEnabled());
        QSignalSpy started(runner, &TaskRunner::started);
        bool confirmed = false;
        QTimer modal;
        connect(&modal, &QTimer::timeout, &window, [&] {
            auto* widget = QApplication::activeModalWidget();
            if (auto* dialog = qobject_cast<QFileDialog*>(widget)) {
                dialog->setDirectory(drive.path());
                QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            } else if (auto* box = qobject_cast<QMessageBox*>(widget)) {
                confirmed = box->text().contains("SNES Classic (USA)") && box->text().contains(drive.path())
                    && box->defaultButton() == box->button(QMessageBox::Cancel);
                if (scenario == "superseded" && confirmed) {
                    runner->start("Other task", [](TaskContext&) { return true; });
                    runner->wait();
                }
                if (confirmed && scenario != "cancel") box->button(QMessageBox::Yes)->click();
                else box->reject();
            } else if (widget) {
                widget->close();
            }
        });
        modal.start(25);
        action->trigger();
        QVERIFY(confirmed);
        QCOMPARE(started.size(), scenario == "cancel" ? 0 : 1);
        if (scenario == "accept") {
            QTRY_VERIFY_WITH_TIMEOUT(library->findByCode(code), 5000);
            QVERIFY(library->findByCode(code)->selected);
            QVERIFY(QFileInfo::exists(pc.filePath(code + "/game.sfc")));
        } else {
            QVERIFY(!QFileInfo::exists(pc.filePath(code)));
        }
        QVERIFY(rom.open(QIODevice::ReadOnly));
        QCOMPARE(rom.readAll(), QByteArray("fixture"));
        QTRY_VERIFY(action->isEnabled());
    }

    void recoveryDoesNotAdvertiseDisabledRefresh() {
        MainWindow window;
        auto* manager = window.findChild<HakchiManager*>();
        QVERIFY(manager);
        ConsoleInfo recovery;
        recovery.state = ConnectionState::RecoveryMemboot;
        emit manager->consoleInfoUpdated(recovery);
        bool found = false;
        for (const auto* label : window.findChildren<QLabel*>()) {
            QVERIFY(!label->text().contains("F5"));
            found |= label->text().contains("refresh the module list");
        }
        QVERIFY(found);
    }

    void importSurvivesTaskStartingInsidePicker() {
        saveTargetConsole(ConsoleType::SNES_USA);
        QSettings().setValue("import/compressRoms", false);
        const QString path = createDummyRom(profile, "Picker.sfc", 'X');
        QSemaphore finishLoad;
        MainWindow window;
        window.show();
        auto* runner = window.findChild<TaskRunner*>();
        auto* library = window.findChild<GameLibrary*>();
        QVERIFY(runner && library);
        QSignalSpy started(runner, &TaskRunner::started);
        QSignalSpy finished(runner, &TaskRunner::finished);
        // This slot runs after MainWindow's finished handler. The next task
        // must wait until the completion callbacks have returned.
        int startsAtLoadCompletion = -1;
        connect(runner, &TaskRunner::finished, &window, [&] {
            startsAtLoadCompletion = started.size();
        }, Qt::SingleShotConnection);
        bool selected = false;
        QTimer::singleShot(0, &window, [&] {
            auto* picker = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!picker) {
                if (auto* modal = QApplication::activeModalWidget()) modal->close();
                return;
            }
            auto* input = picker->findChild<QLineEdit*>("fileNameEdit");
            if (!input) {
                picker->reject();
                return;
            }
            picker->setDirectory(profile.path());
            input->setFocus();
            input->setText(QFileInfo(path).fileName());
            selected = picker->selectedFiles() == QStringList{path};
            if (!selected) qWarning() << "Picker selection" << picker->selectedFiles() << "expected" << path;
            // Hold a background load across the return from the modal file picker.
            runner->start("Loading games from console...", [&](TaskContext&) {
                return finishLoad.tryAcquire(1, 5000);
            });
            QMetaObject::invokeMethod(picker, "accept", Qt::DirectConnection);
        });
        const bool opened = QMetaObject::invokeMethod(&window, "onAddGamesClicked", Qt::DirectConnection);
        finishLoad.release();
        runner->wait(); // Queue both completion callbacks before processing GUI events.
        QVERIFY(opened && selected);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(startsAtLoadCompletion, 1);
        QCOMPARE(started.size(), 2);
        QCOMPARE(started.at(1).first().toString(), QStringLiteral("Importing games..."));
        QVERIFY(finished.at(1).first().toBool());
        // The worker can finish before the GUI processes the queued library reload.
        const auto customCount = [library] {
            int count = 0;
            for (const auto& game : library->games()) {
                if (!game.isOriginal) ++count;
            }
            return count;
        };
        QTRY_COMPARE(customCount(), 1);
        QVERIFY(QFileInfo(path).isFile());
    }

    void pendingCheckboxFailure_data() {
        QTest::addColumn<bool>("group");
        QTest::newRow("game") << false;
        QTest::newRow("group") << true;
    }

    void pendingCheckboxFailure() {
        QFETCH(bool, group);
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        GameLibrary library(LibraryRole::PcLibrary, tmp.path());
        const auto code = library.createCustomApp("Pending", "/bin/test").code;
        QCOMPARE(library.deleteGames({code}, {code}).markedPending, QStringList{code});
        GamesPage page(&library);
        page.show();
        auto* tree = page.findChild<QTreeWidget*>();
        QVERIFY(tree && tree->topLevelItemCount() == 1);
        auto row = [&] {
            auto* header = tree->topLevelItem(0);
            return group ? header : header->child(0);
        };
        QCOMPARE(row()->checkState(0), Qt::Unchecked);
        struct Guard { ~Guard() { DeletionStateStore::setWriteHookForTesting({}); } } guard;
        DeletionStateStore::setWriteHookForTesting([](const QString& path) {
            return !path.endsWith(".selection.json");
        });
        bool warned = false;
        QTimer modal;
        connect(&modal, &QTimer::timeout, &page, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                warned = box->windowTitle() == "Selection Not Saved";
                box->accept();
            }
        });
        modal.start(10);
        row()->setCheckState(0, Qt::Checked);
        QTRY_VERIFY(warned);
        modal.stop();
        QVERIFY(library.isPendingDelete(code));
        QCOMPARE(row()->checkState(0), Qt::Unchecked);
        DeletionStateStore::setWriteHookForTesting({});
        row()->setCheckState(0, Qt::Checked);
        library.reload();
        QVERIFY(!library.isPendingDelete(code));
        QVERIFY(library.findByCode(code)->selected);
    }

    void testOfflineWorkspaceHidesOriginalsAndPreservesPendingStatus() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath(QStringLiteral("lib")));
        lib.setConsoleType(ConsoleType::SNES_USA);
        lib.setIncludeOriginalGames(true);
        lib.reload();

        const GameEntry normal = lib.importRom(createDummyRom(tmp, QStringLiteral("Normal.sfc"), '\x11'), false);
        const GameEntry pending = lib.importRom(createDummyRom(tmp, QStringLiteral("Pending.sfc"), '\x22'), false);
        const GameEntry tombstoned = lib.importRom(createDummyRom(tmp, QStringLiteral("Gone.sfc"), '\x33'), false);

        // Mark pending as seen on console so deleting it creates Pending deletion, and delete tombstoned offline.
        QVERIFY(lib.recordSeenCodes({normal.code, pending.code}));
        lib.deleteGames({pending.code, tombstoned.code}, {});
        QVERIFY(lib.isPendingDelete(pending.code));
        QVERIFY(lib.isTombstoned(tombstoned.code));

        int totalOriginalsInLib = 0;
        for (const auto& g : lib.games()) {
            if (g.isOriginal) ++totalOriginalsInLib;
        }
        QCOMPARE(totalOriginalsInLib, 21);

        GamesPage page(&lib);
        page.show();
        QVERIFY(!page.isConsoleOnline());

        auto* tree = page.findChild<QTreeWidget*>();
        QVERIFY(tree != nullptr);
        QVERIFY(tree->isVisible());

        // Offline: only custom games are shown (21 originals hidden in view only, never deleted from library)
        const auto offlineStatuses = visibleGameStatuses(tree);
        QCOMPARE(offlineStatuses.size(), 2);
        QVERIFY(offlineStatuses.contains(normal.code));
        QVERIFY(offlineStatuses.contains(pending.code));
        for (auto it = offlineStatuses.constBegin(); it != offlineStatuses.constEnd(); ++it) {
            QVERIFY(!it.key().startsWith(QStringLiteral("CLV-P-")));
        }
        // Status column is blank offline except Pending deletion
        QCOMPARE(offlineStatuses.value(normal.code), QString());
        QCOMPARE(offlineStatuses.value(pending.code), QStringLiteral("Pending deletion"));

        // Underlying library data for original games was never modified or deleted
        int originalsAfterOffline = 0;
        for (const auto& g : lib.games()) {
            if (g.isOriginal) ++originalsAfterOffline;
        }
        QCOMPARE(originalsAfterOffline, 21);

        // Count label counts visible games (2 custom), not hidden originals
        bool foundCountLabel = false;
        for (auto* lbl : page.findChildren<QLabel*>()) {
            if (lbl->text().contains(QStringLiteral(" / ")) && lbl->text().contains(QStringLiteral("selected"))) {
                QVERIFY2(lbl->text().startsWith(QStringLiteral("1 / 2 selected")), qPrintable(lbl->text()));
                foundCountLabel = true;
                break;
            }
        }
        QVERIFY(foundCountLabel);

        // Connect SNES -> originals appear & remote status updates; disconnect -> observed remote state cleared,
        // while seen codes, tombstones, and pending deletions are preserved intact.
        RemoteGameFiles remFiles;
        SyncFileInfo staleFile;
        staleFile.relativePath = QStringLiteral("./000/%1/mismatch.bin").arg(normal.code);
        staleFile.fileSize = 1;
        remFiles[normal.code].insert(QStringLiteral("mismatch.bin"), staleFile);

        page.setRemoteSyncedCodes({normal.code, pending.code}, true);
        page.setRemoteGameFiles(remFiles);
        QVERIFY(page.isConsoleOnline());
        QVERIFY(page.isRemoteModified(normal.code));

        const auto onlineSnes = visibleGameStatuses(tree);
        QCOMPARE(onlineSnes.size(), 23); // 21 SNES originals + 2 custom
        QCOMPARE(onlineSnes.value(normal.code), QStringLiteral("Modified"));
        QCOMPARE(onlineSnes.value(pending.code), QStringLiteral("Pending deletion"));

        // Disconnect via setRemoteSyncedCodes(..., false) with non-empty codes: must still clear all observed remote state
        page.setRemoteSyncedCodes({normal.code}, false);
        QVERIFY(!page.isConsoleOnline());
        QVERIFY(page.remoteSyncedCodes().isEmpty());
        QVERIFY(!page.isRemoteModified(normal.code));

        const auto afterDisconnect = visibleGameStatuses(tree);
        QCOMPARE(afterDisconnect.size(), 2);
        QCOMPARE(afterDisconnect.value(normal.code), QString());
        QCOMPARE(afterDisconnect.value(pending.code), QStringLiteral("Pending deletion"));

        // Seen codes, tombstones, and pending deletions MUST survive disconnect
        QVERIFY(lib.isSeenCode(normal.code));
        QVERIFY(lib.isSeenCode(pending.code));
        QVERIFY(lib.isPendingDelete(pending.code));
        QVERIFY(lib.isTombstoned(tombstoned.code));

        // Switch to NES console model: no leaked SNES originals or old remote statuses
        page.setConsoleType(ConsoleType::NES);
        page.setConsoleOnline(true);
        const auto onlineNes = visibleGameStatuses(tree);
        QVERIFY(onlineNes.size() > 2);
        for (auto it = onlineNes.constBegin(); it != onlineNes.constEnd(); ++it) {
            QVERIFY(!it.key().startsWith(QStringLiteral("CLV-P-S")));
        }
        QCOMPARE(onlineNes.value(normal.code), QStringLiteral("Will be added"));
        QCOMPARE(onlineNes.value(pending.code), QStringLiteral("Pending deletion"));
    }

    void testDragAndDropAcceptsLocalFilesWhenIdleAndRejectsWhenBusy() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        GameLibrary lib(LibraryRole::PcLibrary, tmp.filePath(QStringLiteral("lib")));
        lib.setIncludeOriginalGames(false);
        lib.reload();

        GamesPage page(&lib);
        QVERIFY(page.acceptDrops());

        QSignalSpy spy(&page, &GamesPage::filesDropped);
        const QString fileA = createDummyRom(tmp, QStringLiteral("DropA.sfc"), '\x41');
        const QString fileB = createDummyRom(tmp, QStringLiteral("DropB.sfc"), '\x42');

        auto makeDragEnter = [](const QMimeData* mime, Qt::DropActions actions = Qt::CopyAction) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
            return QDragEnterEvent(QPointF(10, 10), actions, mime, Qt::LeftButton, Qt::NoModifier);
#else
            return QDragEnterEvent(QPoint(10, 10), actions, mime, Qt::LeftButton, Qt::NoModifier);
#endif
        };

        {
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(fileA)});
            for (const auto action : {Qt::MoveAction, Qt::LinkAction}) {
                auto enter = makeDragEnter(&mime, action);
                QApplication::sendEvent(&page, &enter);
                QVERIFY(!enter.isAccepted());
            }
            const auto actions = Qt::MoveAction | Qt::CopyAction;
            auto enter = makeDragEnter(&mime, actions);
            QApplication::sendEvent(&page, &enter);
            QVERIFY(enter.isAccepted());
            QCOMPARE(enter.dropAction(), Qt::CopyAction);
            QDropEvent drop(QPointF(10, 10), actions, &mime, Qt::LeftButton, Qt::ShiftModifier);
            QApplication::sendEvent(&page, &drop);
            QVERIFY(drop.isAccepted());
            QCOMPARE(drop.dropAction(), Qt::CopyAction);
            QCOMPARE(spy.count(), 1);
            spy.clear();
        }

        const auto pipe = tmp.filePath("pipe.nes");
        QCOMPARE(::mkfifo(QFile::encodeName(pipe).constData(), 0600), 0);
        {
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(pipe), QUrl::fromLocalFile(tmp.path()),
                          QUrl::fromLocalFile(tmp.filePath("missing.nes"))});
            auto enter = makeDragEnter(&mime);
            QApplication::sendEvent(&page, &enter);
            QVERIFY(!enter.isAccepted());
            QCOMPARE(spy.count(), 0);
        }

        // 1. Idle + local files (+ non-local URL filtered out) -> accepted and emits local paths only
        {
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(fileA),
                          QUrl(QStringLiteral("https://example.com/ignored.sfc")),
                          QUrl::fromLocalFile(pipe),
                          QUrl::fromLocalFile(fileB),
                          QUrl::fromLocalFile(fileA)});

            QDragEnterEvent enter = makeDragEnter(&mime);
            QApplication::sendEvent(&page, &enter);
            QVERIFY(enter.isAccepted());

            QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(&page, &drop);
            QVERIFY(drop.isAccepted());
            QCOMPARE(spy.count(), 1);
            QCOMPARE(spy.takeFirst().at(0).toStringList(), QStringList({fileA, fileB}));
        }

        // 2. Non-local URLs only -> rejected
        {
            QMimeData mime;
            mime.setUrls({QUrl(QStringLiteral("https://example.com/remote.sfc"))});

            QDragEnterEvent enter = makeDragEnter(&mime);
            QApplication::sendEvent(&page, &enter);
            QVERIFY(!enter.isAccepted());

            QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(&page, &drop);
            QVERIFY(!drop.isAccepted());
            QCOMPARE(spy.count(), 0);
        }

        // 3. Busy -> drag enter and drop both rejected, no signal emitted
        page.setBusy(true);
        {
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(fileA)});

            QDragEnterEvent enter = makeDragEnter(&mime);
            QApplication::sendEvent(&page, &enter);
            QVERIFY(!enter.isAccepted());

            QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(&page, &drop);
            QVERIFY(!drop.isAccepted());
            QCOMPARE(spy.count(), 0);
        }
    }
};

QTEST_MAIN(TestOfflineWorkspace)
#include "test_offline_workspace.moc"
