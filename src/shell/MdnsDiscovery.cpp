#include "shell/MdnsDiscovery.h"

#include <QHostInfo>
#include <QNetworkInterface>
#include <QTcpSocket>

namespace hakchi::shell {

namespace {
const QHostAddress kMdnsGroup(QStringLiteral("224.0.0.251"));
constexpr uint16_t kMdnsPort = 5353;
constexpr const char* kRndisDefaultIp = "169.254.13.37";
} // namespace

MdnsDiscovery::MdnsDiscovery(QObject* parent)
    : QObject(parent),
      udpSocket_(new QUdpSocket(this)),
      pollTimer_(new QTimer(this)) {
    connect(udpSocket_, &QUdpSocket::readyRead, this, &MdnsDiscovery::onUdpReadyRead);
    connect(pollTimer_, &QTimer::timeout, this, [this]() {
        sendMdnsQuery();
        pollDnsAndRndis();
    });
}

MdnsDiscovery::~MdnsDiscovery() {
    stop();
}

void MdnsDiscovery::start() {
    if (running_) return;
    running_ = true;

    if (udpSocket_->bind(QHostAddress::AnyIPv4, kMdnsPort,
                         QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        udpSocket_->joinMulticastGroup(kMdnsGroup);
    } else {
        // Fallback: bind ephemeral port so we can still send mDNS queries and receive unicast replies
        udpSocket_->bind(QHostAddress::AnyIPv4, 0);
    }

    pollTimer_->start(3000);
    sendMdnsQuery();
    pollDnsAndRndis();
}

void MdnsDiscovery::stop() {
    if (!running_) return;
    running_ = false;
    pollTimer_->stop();
    udpSocket_->close();
    devices_.clear();
}

QVector<DiscoveredDevice> MdnsDiscovery::candidates() const {
    return devices_;
}

void MdnsDiscovery::addOrUpdateCandidate(const DiscoveredDevice& dev) {
    for (auto& existing : devices_) {
        if (existing.host == dev.host && existing.port == dev.port) {
            if (!dev.uniqueId.isEmpty()) existing.uniqueId = dev.uniqueId;
            if (!dev.consoleType.isEmpty()) existing.consoleType = dev.consoleType;
            if (!dev.consoleRegion.isEmpty()) existing.consoleRegion = dev.consoleRegion;
            return;
        }
    }
    devices_.push_back(dev);
    emit deviceDiscovered(dev);
}

void MdnsDiscovery::sendMdnsQuery() {
    // Standard DNS query for PTR _ssh._tcp.local
    QByteArray q;
    q.append("\x00\x00", 2); // Transaction ID 0
    q.append("\x00\x00", 2); // Standard query
    q.append("\x00\x01", 2); // QDCOUNT = 1
    q.append("\x00\x00\x00\x00\x00\x00", 6);

    auto appendLabel = [&](const char* label) {
        auto len = static_cast<char>(std::strlen(label));
        q.append(len);
        q.append(label, len);
    };
    appendLabel("_ssh");
    appendLabel("_tcp");
    appendLabel("local");
    q.append('\0');

    q.append("\x00\x0c", 2); // QTYPE = PTR (12)
    q.append("\x00\x01", 2); // QCLASS = IN (1)

    udpSocket_->writeDatagram(q, kMdnsGroup, kMdnsPort);
}

void MdnsDiscovery::onUdpReadyRead() {
    while (udpSocket_->hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(static_cast<int>(udpSocket_->pendingDatagramSize()));
        QHostAddress sender;
        udpSocket_->readDatagram(datagram.data(), datagram.size(), &sender);
        parseMdnsPacket(datagram, sender);
    }
}

QString MdnsDiscovery::readDnsName(const QByteArray& pkt, int& offset) {
    QStringList labels;
    int jumpedOffset = -1;
    int safety = 0;

    while (offset < pkt.size() && safety++ < 64) {
        auto len = static_cast<uint8_t>(pkt[offset]);
        if (len == 0) {
            offset += 1;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (offset + 1 >= pkt.size()) break;
            int ptr = ((len & 0x3F) << 8) | static_cast<uint8_t>(pkt[offset + 1]);
            if (jumpedOffset < 0) jumpedOffset = offset + 2;
            offset = ptr;
            continue;
        }
        offset += 1;
        if (offset + len > pkt.size()) break;
        labels << QString::fromUtf8(pkt.mid(offset, len));
        offset += len;
    }

    if (jumpedOffset >= 0) {
        offset = jumpedOffset;
    }
    return labels.join(QLatin1Char('.'));
}

void MdnsDiscovery::parseMdnsPacket(const QByteArray& pkt, const QHostAddress& sender) {
    if (pkt.size() < 12) return;
    auto u16 = [&](int off) -> uint16_t {
        return (static_cast<uint16_t>(static_cast<uint8_t>(pkt[off])) << 8)
             | static_cast<uint16_t>(static_cast<uint8_t>(pkt[off + 1]));
    };

    const uint16_t flags = u16(2);
    if ((flags & 0x8000u) == 0) return; // Ignore queries

    const uint16_t qdCount = u16(4);
    const uint16_t anCount = u16(6);
    const uint16_t nsCount = u16(8);
    const uint16_t arCount = u16(10);

    int offset = 12;
    for (uint16_t i = 0; i < qdCount && offset < pkt.size(); ++i) {
        readDnsName(pkt, offset);
        offset += 4;
    }

    bool sawHakchiService = false;
    DiscoveredDevice dev;
    dev.source = QStringLiteral("mdns");

    const uint32_t totalRecords = static_cast<uint32_t>(anCount) + nsCount + arCount;
    for (uint32_t i = 0; i < totalRecords && offset + 10 <= pkt.size(); ++i) {
        QString name = readDnsName(pkt, offset);
        if (offset + 10 > pkt.size()) break;
        const uint16_t rtype = u16(offset);
        const uint16_t rdlen = u16(offset + 8);
        offset += 10;
        if (offset + rdlen > pkt.size()) break;

        if (rtype == 12) { // PTR
            int tmp = offset;
            QString target = readDnsName(pkt, tmp);
            if (target.startsWith(QStringLiteral("hakchi._ssh._tcp"), Qt::CaseInsensitive)) {
                sawHakchiService = true;
            }
        } else if (rtype == 33 && name.startsWith(QStringLiteral("hakchi._ssh._tcp"), Qt::CaseInsensitive)) { // SRV
            if (rdlen >= 6) {
                sawHakchiService = true;
                dev.port = u16(offset + 4);
            }
        } else if (rtype == 16 && name.startsWith(QStringLiteral("hakchi._ssh._tcp"), Qt::CaseInsensitive)) { // TXT
            sawHakchiService = true;
            int p = offset;
            while (p < offset + rdlen) {
                auto l = static_cast<uint8_t>(pkt[p++]);
                if (p + l > offset + rdlen) break;
                QString kv = QString::fromUtf8(pkt.mid(p, l));
                p += l;
                int eq = kv.indexOf(QLatin1Char('='));
                if (eq > 0) {
                    QString k = kv.left(eq);
                    QString v = kv.mid(eq + 1);
                    if (k == QStringLiteral("hwid")) dev.uniqueId = v.remove(QLatin1Char(' ')).toUpper();
                    else if (k == QStringLiteral("type")) dev.consoleType = v;
                    else if (k == QStringLiteral("region")) dev.consoleRegion = v;
                }
            }
        } else if (rtype == 1 && rdlen == 4) { // A record
            if (name.startsWith(QStringLiteral("hakchi"), Qt::CaseInsensitive)) {
                uint32_t ipv4 = (static_cast<uint32_t>(static_cast<uint8_t>(pkt[offset])) << 24)
                              | (static_cast<uint32_t>(static_cast<uint8_t>(pkt[offset + 1])) << 16)
                              | (static_cast<uint32_t>(static_cast<uint8_t>(pkt[offset + 2])) << 8)
                              | static_cast<uint32_t>(static_cast<uint8_t>(pkt[offset + 3]));
                dev.host = QHostAddress(ipv4).toString();
            }
        }
        offset += rdlen;
    }

    if (sawHakchiService) {
        if (dev.host.isEmpty() && sender.protocol() == QAbstractSocket::IPv4Protocol) {
            dev.host = sender.toString();
        }
        if (!dev.host.isEmpty()) {
            addOrUpdateCandidate(dev);
        }
    }
}

void MdnsDiscovery::pollDnsAndRndis() {
    // 1. Check standard Hakchi RNDIS link-local IP if any 169.254.x.x interface exists
    bool hasLinkLocal = false;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) || (iface.flags() & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const auto& entry : iface.addressEntries()) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol
                && entry.ip().toString().startsWith(QStringLiteral("169.254."))) {
                hasLinkLocal = true;
                break;
            }
        }
    }
    if (hasLinkLocal) {
        DiscoveredDevice rndisDev;
        rndisDev.host = QString::fromLatin1(kRndisDefaultIp);
        rndisDev.port = 22;
        rndisDev.source = QStringLiteral("rndis");
        addOrUpdateCandidate(rndisDev);
    }

    // 2. Async DNS lookup for "hakchi" and "hakchi.local"
    for (const QString& name : {QStringLiteral("hakchi"), QStringLiteral("hakchi.local")}) {
        QHostInfo::lookupHost(name, this, [this](const QHostInfo& info) {
            if (info.error() != QHostInfo::NoError) return;
            for (const auto& addr : info.addresses()) {
                if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
                    DiscoveredDevice dev;
                    dev.host = addr.toString();
                    dev.port = 22;
                    dev.source = QStringLiteral("dns");
                    addOrUpdateCandidate(dev);
                }
            }
        });
    }
}

} // namespace hakchi::shell
