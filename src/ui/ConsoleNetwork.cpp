#include "ui/ConsoleNetwork.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QNetworkInterface>
#include <utility>
#include <QFile>
#include <QFileInfo>

namespace hakchi::ui::network {
namespace {
constexpr int maxAttempts = 3;

QByteArray attribute(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(256).trimmed() : QByteArray{};
}

QDBusMessage request(const QString& method) {
    return QDBusMessage::createMethodCall("org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager", "org.freedesktop.NetworkManager", method);
}
} // namespace

ConsoleLink identify(const QString& name, const QString& netRoot) {
    const QString base = netRoot + "/" + name;
    const int index = attribute(base + "/ifindex").toInt();
    if (index <= 0) return {};
    // Resolve the USB interface symlink before walking to the physical device.
    // Neither an RNDIS driver nor a USB vendor/product ID alone identifies Hakchi.
    const QString device = QFileInfo(base + "/device").canonicalFilePath();
    if (device.isEmpty() || attribute(device + "/../manufacturer").toLower() != "hakchi"
        || attribute(device + "/../product").toLower() != "classic"
        || attribute(base + "/ifindex").toInt() != index) return {};
    return {name, index};
}

QDBusMessage lookup(const ConsoleLink& link) {
    auto message = request("GetDeviceByIpIface");
    message << link.name;
    return message;
}

QDBusMessage activation(const ConsoleLink& selected, const ConsoleLink& current,
                        const QDBusObjectPath& device) {
    if (selected.index <= 0 || selected != current ||
        !device.path().startsWith("/org/freedesktop/NetworkManager/Devices/")) return {};

    qDBusRegisterMetaType<Settings>();
    const Settings settings{
        {"connection", {{"id", "CloverKit USB"}, {"type", "802-3-ethernet"},
                        {"interface-name", selected.name}, {"autoconnect", false}}},
        {"802-3-ethernet", {}},
        {"ipv4", {{"method", "link-local"}, {"never-default", true}}},
        {"ipv6", {{"method", "disabled"}}}
    };
    auto message = request("AddAndActivateConnection2");
    message << QVariant::fromValue(settings) << QVariant::fromValue(device)
            << QVariant::fromValue(QDBusObjectPath("/")) << QVariantMap{{"persist", "volatile"}};
    return message;
}
NetworkStatus detect() {
    NetworkStatus result;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        const auto link = identify(iface.name());
        if (link.index <= 0 || link.index != iface.index()) continue;
        if (result.link.index) return {{}, true};
        result.link = link;
        for (const auto& entry : iface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol) continue;
            if (entry.ip().isLinkLocal()) result.active = iface.flags().testFlag(QNetworkInterface::IsUp);
            else if (entry.ip().toIPv4Address()) result.otherIPv4 = true;
        }
    }
    return result;
}

ConsoleNetwork& ConsoleNetwork::instance() {
    // Both troubleshooting dialogs and automatic discovery share one request.
    static auto* monitor = new ConsoleNetwork(detect, [](const QDBusMessage& message) {
        return QDBusConnection::systemBus().asyncCall(message, 8000);
    }, QCoreApplication::instance());
    return *monitor;
}

ConsoleNetwork::ConsoleNetwork(Scan scan, Send send, QObject* parent)
    : QObject(parent), scan_(std::move(scan)), send_(std::move(send)) {
    timer_.setInterval(2000);
    connect(&timer_, &QTimer::timeout, this, &ConsoleNetwork::poll);
}

void ConsoleNetwork::start() {
    if (timer_.isActive()) return;
    timer_.start();
    poll();
}

void ConsoleNetwork::poll() {
    if (pending_) return;
    const auto current = scan_();
    const bool updated = status_ != current;
    if (status_.link != current.link) {
        attempts_ = 0;
        waiting_ = 0;
    }
    status_ = current;
    if (status_.active) {
        if (waiting_) emit logMessage("Console USB network ready on " + status_.link.name);
        waiting_ = 0;
        // Do not fight a manual disconnect on this attachment.
        attempts_ = maxAttempts;
    } else if (waiting_) {
        if (--waiting_ == 0) fail("No link-local IPv4 address was assigned.", false);
        return;
    } else if (status_.link.index > 0 && !status_.multiple && !status_.otherIPv4 && attempts_ < maxAttempts) {
        configure(false);
        return;
    }
    if (updated) emit changed();
}

void ConsoleNetwork::retry(const ConsoleLink& expected) {
    if (busy()) return;
    const auto current = scan_();
    if (expected.index <= 0 || current.link != expected || current.multiple || current.active) {
        emit changed();
        return;
    }
    status_ = current;
    configure(true);
}

void ConsoleNetwork::fail(const QString& reason, bool transient) {
    pending_ = false;
    waiting_ = 0;
    if (!transient) attempts_ = maxAttempts;
    if (attempts_ >= maxAttempts)
        emit logMessage("USB network setup failed. " + reason + " Open Tools → Connection Troubleshooting to retry.");
    emit changed();
}

void ConsoleNetwork::configure(bool manual) {
    // NetworkManager may not know the interface yet when sysfs first exposes it.
    const auto link = status_.link;
    attempts_ = manual ? maxAttempts : attempts_ + 1;
    pending_ = true;
    emit changed();
    auto* lookupCall = new QDBusPendingCallWatcher(send_(lookup(link)), this);
    connect(lookupCall, &QDBusPendingCallWatcher::finished, this, [this, link, manual](QDBusPendingCallWatcher* watcher) {
        watcher->deleteLater();
        if (watcher->isError()) return fail(watcher->error().message(), true);
        const auto args = watcher->reply().arguments();
        if (args.size() != 1 || args.first().metaType() != QMetaType::fromType<QDBusObjectPath>())
            return fail("NetworkManager returned an invalid device.", false);
        const auto now = scan_();
        const auto message = activation(link, now.link, args.first().value<QDBusObjectPath>());
        if (message.type() == QDBusMessage::InvalidMessage || now.multiple || now.active ||
            (!manual && now.otherIPv4)) {
            pending_ = false;
            emit changed();
            return;
        }
        auto* activationCall = new QDBusPendingCallWatcher(send_(message), this);
        connect(activationCall, &QDBusPendingCallWatcher::finished, this, [this](auto* result) {
            result->deleteLater();
            if (result->isError()) return fail(result->error().message(), false);
            pending_ = false;
            // Activation is acknowledged before IPv4 configuration completes.
            waiting_ = 6;
            emit logMessage("Starting temporary console USB network on " + status_.link.name);
            emit changed();
        });
    });
}

} // namespace hakchi::ui::network
