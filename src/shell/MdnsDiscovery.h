#pragma once

#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUdpSocket>
#include <QVector>
#include <cstdint>

namespace hakchi::shell {

struct DiscoveredDevice {
    QString host;
    uint16_t port = 22;
    QString uniqueId;
    QString consoleType;
    QString consoleRegion;
    QString source; // "mdns", "dns", "rndis"
};

class MdnsDiscovery : public QObject {
    Q_OBJECT

public:
    explicit MdnsDiscovery(QObject* parent = nullptr);
    ~MdnsDiscovery() override;

    void start();
    void stop();
    bool isRunning() const { return running_; }

    QVector<DiscoveredDevice> candidates() const;

signals:
    void deviceDiscovered(const DiscoveredDevice& device);
    void logMessage(const QString& msg);

private slots:
    void sendMdnsQuery();
    void onUdpReadyRead();
    void pollDnsAndRndis();

private:
    void parseMdnsPacket(const QByteArray& packet, const QHostAddress& sender);
    static QString readDnsName(const QByteArray& pkt, int& offset);
    void addOrUpdateCandidate(const DiscoveredDevice& dev);

    bool running_ = false;
    QUdpSocket* udpSocket_ = nullptr;
    QTimer* pollTimer_ = nullptr;
    QVector<DiscoveredDevice> devices_;
};

} // namespace hakchi::shell
