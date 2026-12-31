#include "ui/LinuxSetupDialog.h"
#ifndef Q_MOC_RUN
#include "LinuxRules.h"
#endif

#include <QDBusMetaType>
#include <QMessageBox>
#include <QScopeGuard>
#include <QtTest/QtTest>

using namespace hakchi::ui;

namespace {
struct NetworkFixture {
    network::NetworkStatus status;
    int lookups = 0;
    int activations = 0;
    int lookupFailures = 0;
    bool denied = false;
    network::ConsoleNetwork monitor{
        [this] { return status; },
        [this](const QDBusMessage& message) {
            if (message.member() == "GetDeviceByIpIface") {
                ++lookups;
                if (lookups <= lookupFailures)
                    return QDBusPendingCall::fromError(QDBusError(QDBusError::UnknownObject, "Not ready"));
                const QDBusObjectPath device("/org/freedesktop/NetworkManager/Devices/7");
                return QDBusPendingCall::fromCompletedCall(message.createReply(QVariant::fromValue(device)));
            }
            ++activations;
            if (denied)
                return QDBusPendingCall::fromError(QDBusError(QDBusError::AccessDenied, "Denied"));
            return QDBusPendingCall::fromCompletedCall(message.createReply());
        }};
};
}

class TestConsoleNetwork : public QObject {
    Q_OBJECT
private slots:
    void networkStartupAndReconnect() {
        NetworkFixture f;
        f.status.link = {"usb0", 8};
        f.monitor.start();
        f.monitor.start();
        f.monitor.retry(f.status.link);
        QCOMPARE(f.lookups, 1);
        QTRY_COMPARE(f.activations, 1);
        f.status.active = true;
        QTRY_VERIFY((f.monitor.poll(), !f.monitor.busy()));
        f.monitor.poll();
        QCOMPARE(f.lookups, 1);
        f.status = {};
        f.monitor.poll();
        f.status.link = {"usb0", 9};
        f.monitor.poll();
        QTRY_COMPARE(f.activations, 2);
    }

    void networkHotplugWithoutManualRefresh() {
        NetworkFixture f;
        f.monitor.start();
        QCOMPARE(f.lookups, 0);
        f.status.link = {"enp0s20f0u3", 12};
        QTRY_COMPARE(f.activations, 1);
        QCOMPARE(f.lookups, 1);
    }

    void networkSkipsAmbiguousOrConfiguredInterfaces() {
        NetworkFixture f;
        f.status.multiple = true;
        f.monitor.poll();
        f.status = {{"usb0", 1}, false, true};
        f.monitor.poll();
        f.status = {{"usb0", 2}, false, false, true};
        f.monitor.poll();
        QCOMPARE(f.lookups, 0);
        QCOMPARE(f.activations, 0);
    }

    void networkRevalidatesAfterLookup() {
        for (const auto& replacement : QList<network::NetworkStatus>{
                 {}, {{"usb0", 10}}, {{"usb0", 9}, false, true}, {{"usb0", 9}, false, false, true}, {{}, true}}) {
            NetworkFixture f;
            f.status.link = {"usb0", 9};
            f.monitor.poll();
            QCOMPARE(f.lookups, 1);
            f.status = replacement;
            QTRY_VERIFY(!f.monitor.busy());
            QCOMPARE(f.activations, 0);
        }
    }

    void networkRetriesLateDeviceAndLimitsFailures() {
        NetworkFixture f;
        f.lookupFailures = 2;
        f.status.link = {"usb0", 1};
        for (int i = 0; i < 2; ++i) {
            f.monitor.poll();
            QTRY_VERIFY(!f.monitor.busy());
        }
        f.monitor.poll();
        QTRY_COMPARE(f.activations, 1);
        QTRY_VERIFY((f.monitor.poll(), !f.monitor.busy()));
        for (int i = 0; i < 10; ++i) f.monitor.poll();
        QCOMPARE(f.lookups, 3);
        QCOMPARE(f.activations, 1);
        f.monitor.retry(f.status.link);
        QTRY_COMPARE(f.activations, 2);
    }

    void networkDenialDoesNotLoop() {
        NetworkFixture f;
        f.denied = true;
        f.status.link = {"usb0", 1};
        QSignalSpy log(&f.monitor, &network::ConsoleNetwork::logMessage);
        f.monitor.poll();
        QTRY_VERIFY(!f.monitor.busy());
        for (int i = 0; i < 10; ++i) f.monitor.poll();
        QCOMPARE(f.activations, 1);
        QCOMPARE(log.size(), 1);
        QVERIFY(log.first().first().toString().contains("Denied"));
    }

    void consoleNetworkRejectsPhoneOnSamePort() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString name = "enp0s20f0u4";
        const QString iface = root.filePath("net/" + name);
        const QString usb = root.filePath("devices/3-4");
        QVERIFY(QDir().mkpath(iface));
        QVERIFY(QDir().mkpath(usb + "/3-4:1.0"));
        QVERIFY(QFile::link(usb + "/3-4:1.0", iface + "/device"));
        auto write = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
        };
        auto identify = [&] { return network::identify(name, root.filePath("net")); };
        write(iface + "/ifindex", "12\n");
        QCOMPARE(identify().index, 0);
        write(usb + "/manufacturer", "hakchi\n");
        write(usb + "/product", "classic\n");
        const auto selected = identify();
        QCOMPARE(selected.index, 12);
        QCOMPARE(selected.name, name);
        const QDBusObjectPath device("/org/freedesktop/NetworkManager/Devices/7");
        // Replacement console, then a phone on the same USB port.
        write(iface + "/ifindex", "13\n");
        QCOMPARE(network::activation(selected, identify(), device).type(), QDBusMessage::InvalidMessage);
        write(iface + "/ifindex", "12\n");
        write(usb + "/manufacturer", "Android");
        QCOMPARE(identify().index, 0);
        write(usb + "/product", "WAIPIO-MTP");
        QCOMPARE(network::activation(selected, identify(), device).type(), QDBusMessage::InvalidMessage);
        write(usb + "/manufacturer", "hakchi");
        QCOMPARE(identify().index, 0);
    }

    void consoleNetworkUsesOnlyVolatileProfile() {
        const network::ConsoleLink link{"hakchi18", 18};
        const QDBusObjectPath device("/org/freedesktop/NetworkManager/Devices/42");
        const auto lookup = network::lookup(link);
        QCOMPARE(lookup.member(), "GetDeviceByIpIface");
        QCOMPARE(lookup.arguments().first().toString(), link.name);
        QCOMPARE(network::activation({}, {}, device).type(), QDBusMessage::InvalidMessage);
        QCOMPARE(network::activation(link, link, QDBusObjectPath("/")).type(), QDBusMessage::InvalidMessage);
        const auto message = network::activation(link, link, device);
        QCOMPARE(message.member(), "AddAndActivateConnection2");
        const auto args = message.arguments();
        QCOMPARE(args.size(), 4);
        QByteArray signature;
        for (const auto& arg : args) signature += QDBusMetaType::typeToSignature(arg.metaType());
        QCOMPARE(signature, "a{sa{sv}}ooa{sv}");
        const auto settings = args[0].value<network::Settings>();
        QCOMPARE(settings["connection"]["id"].toString(), "CloverKit USB");
        QCOMPARE(settings["connection"]["interface-name"].toString(), link.name);
        QCOMPARE(settings["connection"]["autoconnect"], QVariant(false));
        QCOMPARE(settings["ipv4"]["method"].toString(), "link-local");
        QCOMPARE(settings["ipv4"]["never-default"], QVariant(true));
        QCOMPARE(settings["ipv6"]["method"].toString(), "disabled");
        QCOMPARE(args[1].value<QDBusObjectPath>().path(), device.path());
        QCOMPARE(args[2].value<QDBusObjectPath>().path(), "/");
        QCOMPARE(args[3].toMap()["persist"].toString(), "volatile");
    }

    void ruleFilesRejectLinks() {
        using State = LinuxSetupDialog::RuleState;
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto state = [&] { return LinuxSetupDialog::networkRuleState(root.path()); };
        const auto config = root.filePath("NetworkManager/conf.d/90-cloverkit.conf");
        const auto rule = root.filePath("udev/rules.d/70-cloverkit-console-net.rules");
        QCOMPARE(state(), State::Missing);
        for (const auto& path : {config, rule}) {
            QVERIFY(QDir().mkpath(QFileInfo(path).path()));
            QVERIFY(QFile::link(path + ".missing", path));
            QCOMPARE(state(), State::Incomplete);
            QVERIFY(QFile::remove(path));
        }
        for (const auto& path : {config, rule}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QByteArray data = path == config ? rules::config : rules::rename;
            QCOMPARE(file.write(data), data.size());
        }
        QCOMPARE(state(), State::Installed);
        for (const auto& path : {config, rule}) {
            QVERIFY(QFile::rename(path, path + ".real"));
            QCOMPARE(state(), State::Incomplete);
            QVERIFY(QFile::link(path + ".real", path));
            QCOMPARE(state(), State::Incomplete);
            QVERIFY(QFile::remove(path));
            QVERIFY(QFile::rename(path + ".real", path));
        }
    }

    void setupProcess_data() {
        QTest::addColumn<int>("code");
        QTest::newRow("approved") << 0;
        QTest::newRow("cancelled") << 126;
        QTest::newRow("failed") << 1;
        QTest::newRow("missing-pkexec") << -1;
        QTest::newRow("crash") << -2;
    }

    void setupProcess() {
        QFETCH(int, code);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LinuxSetupDialog dialog;
        auto* button = dialog.findChild<QPushButton*>("installPermissions");
        auto* network = dialog.findChild<QPushButton*>("networkRules");
        QVERIFY(button && network);
        if (code != -1) {
            QFile stub(dir.filePath("pkexec"));
            QVERIFY(stub.open(QIODevice::WriteOnly));
            stub.write("#!/bin/sh\n/bin/sleep 0.15\n");
            if (code == -2) stub.write("kill -TERM $$\n");
            else stub.write("exit " + QByteArray::number(code) + "\n");
            stub.close();
            QVERIFY(stub.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        }
        const auto oldPath = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", oldPath); });
        QVERIFY(qputenv("PATH", dir.path().toUtf8()));
        button->click();
        if (code != -1) {
            QVERIFY(QMetaObject::invokeMethod(&dialog, "refreshStatus"));
            QVERIFY(!button->isEnabled());
            QVERIFY(!network->isEnabled());
            bool tick = false;
            QTimer::singleShot(0, &dialog, [&] { tick = true; });
            QTRY_VERIFY(tick);
        }
        QTRY_VERIFY(button->isEnabled());
        QVERIFY(network->isEnabled());
        auto results = dialog.findChildren<QMessageBox*>();
        QCOMPARE(results.size(), code == 126 ? 0 : 1);
        if (!results.isEmpty())
            QCOMPARE(results.first()->icon(), code == 0 ? QMessageBox::Information : QMessageBox::Warning);
    }
};

QTEST_MAIN(TestConsoleNetwork)
#include "test_console_network.moc"
