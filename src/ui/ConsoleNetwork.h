#pragma once

#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QTimer>
#include <QVariantMap>
#include <functional>

namespace hakchi::ui::network {

struct ConsoleLink {
    QString name;
    int index = 0;
    bool operator==(const ConsoleLink&) const = default;
};

using Settings = QMap<QString, QVariantMap>;

ConsoleLink identify(const QString& name, const QString& netRoot = "/sys/class/net");
QDBusMessage lookup(const ConsoleLink& link);
QDBusMessage activation(const ConsoleLink& selected, const ConsoleLink& current,
                        const QDBusObjectPath& device);

struct NetworkStatus {
    ConsoleLink link;
    bool multiple = false;
    bool active = false;
    bool otherIPv4 = false;
    bool operator==(const NetworkStatus&) const = default;
};

NetworkStatus detect();

class ConsoleNetwork : public QObject {
    Q_OBJECT
public:
    using Scan = std::function<NetworkStatus()>;
    using Send = std::function<QDBusPendingCall(const QDBusMessage&)>;
    ConsoleNetwork(Scan scan, Send send, QObject* parent = nullptr);
    static ConsoleNetwork& instance();

    void start();
    void poll();
    void retry(const ConsoleLink& expected);
    bool busy() const { return pending_ || waiting_; }

signals:
    void changed();
    void logMessage(const QString& message);

private:
    void configure(bool manual);
    void fail(const QString& reason, bool transient);

    Scan scan_;
    Send send_;
    QTimer timer_;
    NetworkStatus status_;
    int attempts_ = 0;
    bool pending_ = false;
    int waiting_ = 0;
};

} // namespace hakchi::ui::network
