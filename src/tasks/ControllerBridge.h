#pragma once

#include "core/HakchiManager.h"

#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVector>
#include <atomic>
#include <cstdint>
#include <vector>

namespace hakchi::tasks {

struct RemoteInputDevice {
    QString path;    // e.g. "/dev/input/event0"
    QString name;    // e.g. "clovercon"
    int player = 1;  // 1-based virtual controller slot
};

// 32-bit little-endian Linux `struct input_event` as emitted by Allwinner R16 ARMv7
struct ArmInputEvent {
    uint32_t tvSec = 0;
    uint32_t tvUsec = 0;
    uint16_t type = 0;
    uint16_t code = 0;
    int32_t value = 0;
};

class ArmEvdevParser {
public:
    static constexpr size_t kEventSize = 16;

    // Feed arbitrary SSH chunk bytes; appends every complete 16-byte event to outEvents.
    void feed(const char* data, size_t len, std::vector<ArmInputEvent>& outEvents);
    void clear() { buffer_.clear(); }

private:
    std::vector<uint8_t> buffer_;
};

class ControllerBridge : public QObject {
    Q_OBJECT

public:
    explicit ControllerBridge(QObject* parent = nullptr);
    ~ControllerBridge() override;

    static bool isUinputAvailable(QString* errorOut = nullptr);
    static QVector<RemoteInputDevice> parseRemoteDevicesOutput(const QString& output);
    static QVector<RemoteInputDevice> listRemoteDevices(core::HakchiManager* mgr,
                                                        QString* errorOut = nullptr);
    static int32_t normalizeAxisValue(int32_t rawValue, bool& detectedUnsigned);
    static uint16_t mapFaceButton(uint16_t code, bool positionalLayout);
    static uint16_t mapTriggerHappyToDpad(uint16_t code);
    static QString buttonLabel(uint16_t type, uint16_t code, int32_t value);

    bool start(const QString& host,
               uint16_t port,
               const QVector<RemoteInputDevice>& devices,
               bool pauseConsoleUi,
               bool positionalFaceButtons,
               core::HakchiManager* mgr,
               QString* errorOut = nullptr);
    void stop();
    bool isRunning() const { return running_.load(); }

signals:
    void statusChanged(const QString& status);
    void errorOccurred(const QString& error);
    void eventCountChanged(int player, qint64 count);
    void buttonStateChanged(int player, const QStringList& activeButtons);
    void stopped();

private:
    int createVirtualGamepad(int player, QString* errorOut);
    void destroyVirtualGamepad(int fd);
    void runDeviceWorker(const QString& host, uint16_t port, RemoteInputDevice dev, int uinputFd, bool positionalFaceButtons);

    struct WorkerSlot {
        QThread* thread = nullptr;
        int uinputFd = -1;
        int player = 0;
    };

    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<int> activeWorkers_{0};
    bool pausedConsoleUi_ = false;
    core::HakchiManager* manager_ = nullptr;
    QVector<WorkerSlot> workers_;
};

} // namespace hakchi::tasks
