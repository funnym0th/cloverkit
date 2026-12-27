#include "tasks/ControllerBridge.h"
#include "core/ConsoleTypes.h"
#include "shell/SshShell.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace hakchi::tasks {

namespace {

inline uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
           | (static_cast<uint32_t>(p[1]) << 8)
           | (static_cast<uint32_t>(p[2]) << 16)
           | (static_cast<uint32_t>(p[3]) << 24);
}

const uint16_t kSupportedKeys[] = {
    BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST,
    BTN_TL, BTN_TR,
    BTN_SELECT, BTN_START,
    BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT,
};

bool isValidEventPath(const QString& path) {
    static const QRegularExpression re(QStringLiteral("^/dev/input/event[0-9]+$"));
    return re.match(path).hasMatch();
}

void writeUinputEvent(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev {};
    ev.type = type;
    ev.code = code;
    ev.value = value;
    (void)::write(fd, &ev, sizeof(ev));
}

} // namespace

void ArmEvdevParser::feed(const char* data, size_t len, std::vector<ArmInputEvent>& outEvents) {
    if (!data || len == 0) return;
    buffer_.insert(buffer_.end(),
                   reinterpret_cast<const uint8_t*>(data),
                   reinterpret_cast<const uint8_t*>(data) + len);

    size_t offset = 0;
    while (buffer_.size() - offset >= kEventSize) {
        const uint8_t* p = buffer_.data() + offset;
        ArmInputEvent ev;
        ev.tvSec = readLe32(p + 0);
        ev.tvUsec = readLe32(p + 4);
        ev.type = readLe16(p + 8);
        ev.code = readLe16(p + 10);
        ev.value = static_cast<int32_t>(readLe32(p + 12));
        outEvents.push_back(ev);
        offset += kEventSize;
    }

    if (offset > 0) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<ptrdiff_t>(offset));
    }
}

ControllerBridge::ControllerBridge(QObject* parent) : QObject(parent) {}

ControllerBridge::~ControllerBridge() {
    stop();
}

bool ControllerBridge::isUinputAvailable(QString* errorOut) {
    const int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        if (errorOut) {
            if (errno == ENOENT) {
                *errorOut = QStringLiteral("/dev/uinput is missing (run: sudo modprobe uinput).");
            } else if (errno == EACCES || errno == EPERM) {
                *errorOut = QStringLiteral("No write permission for /dev/uinput (%1).").arg(QString::fromLocal8Bit(std::strerror(errno)));
            } else {
                *errorOut = QStringLiteral("Cannot open /dev/uinput: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
            }
        }
        return false;
    }
    ::close(fd);
    return true;
}

QVector<RemoteInputDevice> ControllerBridge::parseRemoteDevicesOutput(const QString& output) {
    QVector<RemoteInputDevice> found;
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        const int sep = line.indexOf(QLatin1Char('|'));
        if (sep <= 0) continue;
        const QString path = line.left(sep).trimmed();
        const QString name = line.mid(sep + 1).trimmed();
        if (!isValidEventPath(path)) continue;

        // Hide internal Allwinner SoC / console board input devices (PMIC, thermal sensor, reset button, keypad)
        const QString lower = name.toLower();
        if (lower.contains(QStringLiteral("axp22"))
            || lower.contains(QStringLiteral("sunxi-ths"))
            || lower.contains(QStringLiteral("sunxi-keyboard"))
            || lower.contains(QStringLiteral("gpio-keys"))) {
            continue;
        }

        RemoteInputDevice dev;
        dev.path = path;
        dev.name = name.isEmpty() ? QFileInfo(path).fileName() : name;
        found.push_back(std::move(dev));
    }

    std::sort(found.begin(), found.end(), [](const RemoteInputDevice& a, const RemoteInputDevice& b) {
        // Prioritize clovercon / Nintendo controllers first, then numeric event index
        auto score = [](const RemoteInputDevice& d) {
            const QString n = d.name.toLower();
            if (n.contains(QStringLiteral("clovercon")) || n.contains(QStringLiteral("nintendo"))) return 0;
            if (n.contains(QStringLiteral("gamepad")) || n.contains(QStringLiteral("joy"))) return 1;
            return 2;
        };
        const int sa = score(a), sb = score(b);
        if (sa != sb) return sa < sb;
        constexpr int kEventPrefixLen = 16; // strlen("/dev/input/event")
        const int na = a.path.mid(kEventPrefixLen).toInt();
        const int nb = b.path.mid(kEventPrefixLen).toInt();
        if (na != nb) return na < nb;
        return a.path < b.path;
    });

    for (int i = 0; i < found.size(); ++i) {
        found[i].player = i + 1;
    }
    return found;
}

QVector<RemoteInputDevice> ControllerBridge::listRemoteDevices(core::HakchiManager* mgr,
                                                               QString* errorOut) {
    if (!mgr || !mgr->shell() || !mgr->shell()->isOnline()) {
        if (errorOut) *errorOut = QStringLiteral("Console is not connected.");
        return {};
    }

    const QString script = QStringLiteral(R"sh(
for d in /sys/class/input/event*; do
  [ -e "$d" ] || continue
  ev=$(basename "$d")
  [ -e "/dev/input/$ev" ] || continue
  name=$(cat "$d/device/name" 2>/dev/null || echo "$ev")
  echo "/dev/input/$ev|$name"
done
)sh");

    try {
        QByteArray out;
        QByteArray err;
        int rc = mgr->shell()->execute(script, {}, &out, &err, 5000, false);
        if (rc != 0 && out.isEmpty()) {
            if (errorOut) {
                *errorOut = QStringLiteral("Failed to list console input devices: %1")
                                .arg(QString::fromUtf8(err).trimmed());
            }
            return {};
        }
        return parseRemoteDevicesOutput(QString::fromUtf8(out));
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = QString::fromUtf8(ex.what());
        return {};
    }
}

int32_t ControllerBridge::normalizeAxisValue(int32_t rawValue, bool& detectedUnsigned) {
    if (rawValue > 1 || rawValue < -1) {
        detectedUnsigned = true;
    }
    if (detectedUnsigned) {
        if (rawValue < 64) return -1;
        if (rawValue > 192) return 1;
        return 0;
    }
    return std::clamp<int32_t>(rawValue, -1, 1);
}

uint16_t ControllerBridge::mapFaceButton(uint16_t code, bool positionalLayout) {
    if (!positionalLayout) return code;
    // Verified live on SNES Classic Clovercon:
    //   SNES A (right)  = 0x130 (BTN_SOUTH) -> remap to BTN_EAST  (0x131)
    //   SNES B (bottom) = 0x131 (BTN_EAST)  -> remap to BTN_SOUTH (0x130)
    //   SNES X (top)    = 0x133 (BTN_NORTH) -> already top (BTN_NORTH)
    //   SNES Y (left)   = 0x134 (BTN_WEST)  -> already left (BTN_WEST)
    switch (code) {
        case BTN_SOUTH: return BTN_EAST;
        case BTN_EAST:  return BTN_SOUTH;
        default:        return code;
    }
}

uint16_t ControllerBridge::mapTriggerHappyToDpad(uint16_t code) {
    // Verified against Nintendo Clovercon driver on Linux 3.4.113:
    //   BTN_TRIGGER_HAPPY1 (0x2c0) = LEFT
    //   BTN_TRIGGER_HAPPY2 (0x2c1) = RIGHT
    //   BTN_TRIGGER_HAPPY3 (0x2c2) = UP
    //   BTN_TRIGGER_HAPPY4 (0x2c3) = DOWN
    switch (code) {
        case BTN_TRIGGER_HAPPY1: return BTN_DPAD_LEFT;
        case BTN_TRIGGER_HAPPY2: return BTN_DPAD_RIGHT;
        case BTN_TRIGGER_HAPPY3: return BTN_DPAD_UP;
        case BTN_TRIGGER_HAPPY4: return BTN_DPAD_DOWN;
        default:                 return 0;
    }
}

QString ControllerBridge::buttonLabel(uint16_t type, uint16_t code, int32_t value) {
    if (type == EV_KEY) {
        if (value == 0) return {};
        switch (code) {
            case BTN_A: return QStringLiteral("A");
            case BTN_B: return QStringLiteral("B");
            case BTN_X: return QStringLiteral("X");
            case BTN_Y: return QStringLiteral("Y");
            case BTN_TL: return QStringLiteral("L");
            case BTN_TR: return QStringLiteral("R");
            case BTN_SELECT: return QStringLiteral("Select");
            case BTN_START: return QStringLiteral("Start");
            case BTN_MODE: return QStringLiteral("Home");
            case BTN_DPAD_UP:
            case KEY_UP: return QStringLiteral("Up");
            case BTN_DPAD_DOWN:
            case KEY_DOWN: return QStringLiteral("Down");
            case BTN_DPAD_LEFT:
            case KEY_LEFT: return QStringLiteral("Left");
            case BTN_DPAD_RIGHT:
            case KEY_RIGHT: return QStringLiteral("Right");
            default: return QStringLiteral("K%1").arg(code);
        }
    }
    if (type == EV_ABS) {
        if (code == ABS_X || code == ABS_HAT0X) {
            if (value < 0) return QStringLiteral("Left");
            if (value > 0) return QStringLiteral("Right");
        } else if (code == ABS_Y || code == ABS_HAT0Y) {
            if (value < 0) return QStringLiteral("Up");
            if (value > 0) return QStringLiteral("Down");
        }
    }
    return {};
}

int ControllerBridge::createVirtualGamepad(int player, QString* errorOut) {
    const int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("Cannot open /dev/uinput: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        return -1;
    }

    ::ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ::ioctl(fd, UI_SET_EVBIT, EV_SYN);

    for (uint16_t k : kSupportedKeys) {
        ::ioctl(fd, UI_SET_KEYBIT, k);
    }

    struct uinput_user_dev uidev {};
    const QByteArray name = QStringLiteral("SNES Classic Controller P%1").arg(player).toUtf8();
    std::strncpy(uidev.name, name.constData(), UINPUT_MAX_NAME_SIZE - 1);
    uidev.id.bustype = BUS_USB;
    uidev.id.vendor = 0x057E;  // Nintendo
    uidev.id.product = 0x2017; // SNES Classic
    uidev.id.version = 1;

    if (::write(fd, &uidev, sizeof(uidev)) != sizeof(uidev)
        || ::ioctl(fd, UI_DEV_CREATE) < 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to create virtual gamepad: %1")
                            .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        ::close(fd);
        return -1;
    }
    return fd;
}

void ControllerBridge::destroyVirtualGamepad(int fd) {
    if (fd >= 0) {
        ::ioctl(fd, UI_DEV_DESTROY);
        ::close(fd);
    }
}

bool ControllerBridge::start(const QString& host,
                             uint16_t port,
                             const QVector<RemoteInputDevice>& devices,
                             bool pauseConsoleUi,
                             bool positionalFaceButtons,
                             core::HakchiManager* mgr,
                             QString* errorOut) {
    if (running_.load()) return true;
    if (!workers_.isEmpty() || pausedConsoleUi_) {
        stop();
    }
    if (host.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("Console is not connected.");
        return false;
    }
    if (devices.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No controllers selected.");
        return false;
    }

    QString uerr;
    if (!isUinputAvailable(&uerr)) {
        if (errorOut) *errorOut = uerr;
        return false;
    }

    // Create virtual gamepads up front so failures are reported cleanly before starting threads
    QVector<WorkerSlot> slotsToStart;
    for (const auto& dev : devices) {
        if (!isValidEventPath(dev.path)) continue;
        const int fd = createVirtualGamepad(dev.player, &uerr);
        if (fd < 0) {
            for (const auto& s : slotsToStart) destroyVirtualGamepad(s.uinputFd);
            if (errorOut) *errorOut = uerr;
            return false;
        }
        slotsToStart.push_back({nullptr, fd, dev.player});
    }
    if (slotsToStart.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No valid input devices selected.");
        return false;
    }

    manager_ = mgr;
    pausedConsoleUi_ = false;
    if (pauseConsoleUi && manager_ && manager_->shell() && manager_->shell()->isOnline()) {
        pausedConsoleUi_ = true;
        try {
            manager_->shell()->executeSimple(QStringLiteral("hakchi uipause"), 2000, false);
        } catch (...) {
        }
    }

    stopRequested_.store(false);
    running_.store(true);
    activeWorkers_.store(slotsToStart.size());
    workers_.clear();

    int devIdx = 0;
    for (const auto& dev : devices) {
        if (!isValidEventPath(dev.path)) continue;
        WorkerSlot slot = slotsToStart[devIdx++];
        auto* thread = QThread::create([this, host, port, dev, fd = slot.uinputFd, positionalFaceButtons]() {
            runDeviceWorker(host, port, dev, fd, positionalFaceButtons);
        });
        slot.thread = thread;
        workers_.push_back(slot);
        thread->start();
    }

    emit statusChanged(QStringLiteral("Active (%1 controller%2)")
                           .arg(workers_.size())
                           .arg(workers_.size() == 1 ? QString() : QStringLiteral("s")));
    return true;
}

void ControllerBridge::runDeviceWorker(const QString& host,
                                       uint16_t port,
                                       RemoteInputDevice dev,
                                       int uinputFd,
                                       bool positionalFaceButtons) {
    shell::SshShell ssh;
    ssh.setAutoReconnect(false);
    ssh.setEnabled(false);

    if (!ssh.connectToHost(host, port)) {
        emit errorOccurred(QStringLiteral("Player %1: SSH connection failed for %2.").arg(dev.player).arg(dev.path));
    } else {
        ArmEvdevParser parser;
        std::vector<ArmInputEvent> events;
        QSet<QString> activeKeys;
        qint64 count = 0;

        const QString pidFile = QStringLiteral("/tmp/hakchi_cb_p%1.pid").arg(dev.player);
        const QString cmd = QStringLiteral("echo $$ > %1; exec cat %2")
                                .arg(core::escapeShellArg(pidFile), core::escapeShellArg(dev.path));
        try {
            ssh.executeStream(
                cmd,
                {},
                [&](const char* data, size_t len) -> bool {
                    if (stopRequested_.load()) return false;
                    events.clear();
                    parser.feed(data, len, events);
                    if (events.empty()) return true;

                    bool uiChanged = false;
                    for (const auto& ev : events) {
                        if (ev.type == EV_KEY) {
                            const uint16_t dpadCode = mapTriggerHappyToDpad(ev.code);
                            const uint16_t outCode = dpadCode ? dpadCode : mapFaceButton(ev.code, positionalFaceButtons);
                            const bool pressed = (ev.value != 0);

                            writeUinputEvent(uinputFd, EV_KEY, outCode, ev.value);

                            const QString lbl = buttonLabel(EV_KEY, dpadCode ? dpadCode : ev.code, 1);
                            if (!lbl.isEmpty()) {
                                if (pressed) {
                                    activeKeys.insert(lbl);
                                } else {
                                    activeKeys.remove(lbl);
                                }
                                uiChanged = true;
                            }
                            if (pressed) ++count;
                        } else if (ev.type == EV_ABS && ev.code <= ABS_MAX) {
                            // Ignore unused analog axes on digital SNES Classic controllers
                        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                            writeUinputEvent(uinputFd, EV_SYN, SYN_REPORT, 0);
                        }
                    }

                    if (uiChanged) {
                        QStringList list = activeKeys.values();
                        list.sort();
                        emit eventCountChanged(dev.player, count);
                        emit buttonStateChanged(dev.player, list);
                    }
                    return !stopRequested_.load();
                },
                nullptr,
                0,
                false,
                nullptr,
                [this]() { return stopRequested_.load(); });
        } catch (const std::exception& ex) {
            if (!stopRequested_.load()) {
                emit errorOccurred(QStringLiteral("Player %1 stream ended: %2")
                                       .arg(dev.player)
                                       .arg(QString::fromUtf8(ex.what())));
            }
        }
    }

    ssh.disconnectFromHost();
    if (activeWorkers_.fetch_sub(1) == 1 && !stopRequested_.load()) {
        running_.store(false);
        QMetaObject::invokeMethod(this, &ControllerBridge::stop, Qt::QueuedConnection);
    }
}

void ControllerBridge::stop() {
    const bool hadWork = running_.load() || !workers_.isEmpty() || pausedConsoleUi_;
    QVector<int> activePlayers;
    for (const auto& s : workers_) activePlayers.push_back(s.player);
    stopRequested_.store(true);

    // Kill the remote `cat /dev/input/eventX` PIDs so SSH closes cleanly without leaving orphans
    if (!activePlayers.isEmpty() && manager_ && manager_->shell() && manager_->shell()->isOnline()) {
        QString killCmd;
        for (int p : activePlayers) {
            const QString pf = QStringLiteral("/tmp/hakchi_cb_p%1.pid").arg(p);
            killCmd += QStringLiteral(
                "if [ -f %1 ]; then "
                "pid=$(cat %1 2>/dev/null); "
                "if [ -n \"$pid\" ] && tr '\\0' ' ' < \"/proc/$pid/cmdline\" 2>/dev/null | grep -q '/dev/input/event'; then "
                "kill \"$pid\" 2>/dev/null || true; "
                "fi; rm -f %1; fi; ")
                .arg(core::escapeShellArg(pf));
        }
        try {
            manager_->shell()->executeSimple(killCmd, 2000, false);
        } catch (...) {
        }
    }

    for (auto& s : workers_) {
        if (s.thread) {
            s.thread->wait();
            delete s.thread;
            s.thread = nullptr;
        }
        destroyVirtualGamepad(s.uinputFd);
        s.uinputFd = -1;
    }
    workers_.clear();
    activeWorkers_.store(0);
    running_.store(false);

    if (pausedConsoleUi_ && manager_ && manager_->shell() && manager_->shell()->isOnline()) {
        try {
            manager_->shell()->executeSimple(QStringLiteral("hakchi uiresume"), 2000, false);
        } catch (...) {
        }
    }
    pausedConsoleUi_ = false;
    manager_ = nullptr;

    if (hadWork) {
        emit statusChanged(QStringLiteral("Stopped"));
        emit stopped();
    }
}

} // namespace hakchi::tasks
