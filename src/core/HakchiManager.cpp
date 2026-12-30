#include "core/HakchiManager.h"
#include "core/TargetConsole.h"

#include <QMutexLocker>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <sstream>

namespace hakchi::core {

void MemoryStats::clear() {
    storageTotal = -1;
    storageUsed = -1;
    storageFree = -1;
    externalSaves = false;
    saveStatesSize = -1;
    allGamesSize = -1;
    nonMultibootGamesSize = -1;
    extraFilesSize = -1;
    collections.clear();
}

int64_t MemoryStats::availableForGames(ConsoleType currentConsole, bool separateGameStorage) const {
    if (storageFree < 0) return -1;
    if (separateGameStorage) {
        const int64_t currentCol = std::max<int64_t>(0, collections.value(currentConsole, 0));
        const int64_t nonMulti = std::max<int64_t>(0, nonMultibootGamesSize);
        const int64_t extra = std::max<int64_t>(0, extraFilesSize);
        return storageFree + currentCol + nonMulti + extra;
    }
    return storageFree + std::max<int64_t>(0, allGamesSize);
}

bool ConsoleSession::matches(const ConsoleInfo& current, quint64 onlineSessionId) const {
    return sessionId != 0 && sessionId == onlineSessionId && current.sshSessionId == sessionId
        && current.state == ConnectionState::Online && current.canInteract && current.canSync
        && !current.minimalMemboot && isTargetConsole(console)
        && current.detectedConsole == console && systemCodeToConsoleType(current.systemCode) == console;
}

bool ConsoleInfo::requiresReflash() const {
    return convertVersion(rawKernelVersion) < minimumKernelVersion()
        || convertVersion(rawBootVersion) < minimumBootVersion();
}

bool ConsoleInfo::requiresRootfsUpdate() const {
    return convertVersion(rawScriptVersion) < minimumScriptVersion();
}

HakchiManager::HakchiManager(QObject* parent)
    : QObject(parent),
      sshShell_(new shell::SshShell(this)),
      felPollTimer_(new QTimer(this)) {
    connect(sshShell_, &shell::ISystemShell::connected, this, &HakchiManager::onShellConnected);
    connect(sshShell_, &shell::ISystemShell::disconnected, this, &HakchiManager::onShellDisconnected);
    connect(sshShell_, &shell::ISystemShell::logMessage, this, &HakchiManager::logMessage);
    connect(felPollTimer_, &QTimer::timeout, this, &HakchiManager::onFelPollTick);
}

HakchiManager::~HakchiManager() {
    blockSignals(true);
    connectGen_.fetch_add(1);
    if (sshShell_) {
        sshShell_->blockSignals(true);
    }
    stopMonitoring();
    joinHandshakeThread();
}

void HakchiManager::joinHandshakeThread() {
    if (handshakeThread_) {
        handshakeThread_->wait();
        delete handshakeThread_;
        handshakeThread_ = nullptr;
    }
}

void HakchiManager::startMonitoring() {
    emit logMessage(QStringLiteral("Starting console discovery (USB FEL + mDNS/RNDIS SSH)..."));
    sshShell_->setAutoReconnect(true);
    sshShell_->setEnabled(true);
    felPollTimer_->start(1500);
    onFelPollTick();
}

void HakchiManager::stopMonitoring() {
    felPollTimer_->stop();
    sshShell_->setEnabled(false);
}

ConsoleInfo HakchiManager::info() const {
    QMutexLocker locker(&infoMutex_);
    return info_;
}

void HakchiManager::clearConsoleInfo() {
    QMutexLocker locker(&infoMutex_);
    info_ = ConsoleInfo{};
    info_.memoryStats.clear();
    info_.state = felPresent_ ? ConnectionState::FelDetected : ConnectionState::Disconnected;
}

void HakchiManager::onFelPollTick() {
    if (sshShell_->isOnline()) {
        return;
    }
    bool detected = fel::FelDevice::deviceExists();
    ConsoleInfo snap;
    bool changed = false;
    {
        QMutexLocker locker(&infoMutex_);
        if (detected != felPresent_) {
            felPresent_ = detected;
            info_.state = felPresent_ ? ConnectionState::FelDetected : ConnectionState::Disconnected;
            snap = info_;
            changed = true;
        }
    }
    if (changed) {
        emit logMessage(detected
                            ? QStringLiteral("Allwinner FEL device detected (1F3A:EFE8)")
                            : QStringLiteral("Allwinner FEL device disconnected"));
        emit stateChanged(snap.state);
        emit consoleInfoUpdated(snap);
    }
}

void HakchiManager::onShellConnected() {
    const uint64_t gen = connectGen_.fetch_add(1) + 1;
    clearConsoleInfo();
    joinHandshakeThread();

    handshakeThread_ = QThread::create([this, gen]() {
        ConsoleInfo next;
        next.memoryStats.clear();
        next.sshSessionId = sshShell_->sessionId();
        next.ipAddress = sshShell_->ipAddress();

        try {
            if (connectGen_.load() != gen || !sshShell_->isOnline()) {
                return;
            }

            // Exact handshake sequence from hakchi.cs Shell_OnConnected
            next.isMdPartitioning = (sshShell_->execute(QStringLiteral("hakchi ismdPartitioning")) == 0);
            next.minimalMemboot =
                (sshShell_->execute(QStringLiteral(R"(source /hakchi/config; [ "$cf_memboot" = "y" ])")) == 0);
            next.uniqueId = sshShell_->executeSimple(QStringLiteral("hakchi hwid")).remove(QLatin1Char(' '));
            emit logMessage(QStringLiteral("Detected device unique ID: %1").arg(next.uniqueId));

            if (!next.minimalMemboot) {
                QString versionExists =
                    sshShell_->executeSimple(QStringLiteral(R"([ -f /var/version ] && echo "yes")"), 2000, false);
                if (versionExists == QStringLiteral("yes")) {
                    QStringList versions = sshShell_->executeSimple(
                        QStringLiteral(R"(source /var/version && echo "$bootVersion $kernelVersion $hakchiVersion")"),
                        2000, true).split(QLatin1Char(' '), Qt::SkipEmptyParts);
                    if (versions.size() >= 3) {
                        next.rawBootVersion = versions[0];
                        next.rawKernelVersion = versions[1];
                        next.rawScriptVersion = versions[2];
                    }
                    emit logMessage(QStringLiteral("Detected versions: boot %1, kernel %2, script %3")
                                        .arg(next.rawBootVersion, next.rawKernelVersion, next.rawScriptVersion));
                    next.canInteract = !next.requiresReflash() && !next.requiresRootfsUpdate();
                } else {
                    next.rawBootVersion = QStringLiteral("1.0.0");
                    next.rawKernelVersion = QStringLiteral("3.4.112-00");
                    next.rawScriptVersion = QStringLiteral("v1.0.0-000");
                    next.canInteract = false;
                }

                if (next.canInteract) {
                    next.systemCode =
                        sshShell_->executeSimple(QStringLiteral(R"(hakchi eval 'echo "$sftype-$sfregion"')"), 2000, true);
                    next.detectedConsole = systemCodeToConsoleType(next.systemCode);
                    next.customFirmwareLoaded =
                        (sshShell_->executeSimple(QStringLiteral("hakchi currentFirmware"), 2000, true) != QStringLiteral("_nand_"));

                    next.remoteGameSyncPath =
                        sshShell_->executeSimple(QStringLiteral("hakchi findGameSyncStorage"), 2000, true);
                    next.originalGamesPath =
                        sshShell_->executeSimple(QStringLiteral("hakchi get gamepath"), 2000, true);
                    next.rootFsPath =
                        sshShell_->executeSimple(QStringLiteral("hakchi get rootfs"), 2000, true);
                    next.squashFsPath =
                        sshShell_->executeSimple(QStringLiteral("hakchi get squashfs"), 2000, true);

                    if (connectGen_.load() != gen || !sshShell_->isOnline()) {
                        return;
                    }
                    next.configValues = fetchRemoteConfig(next.configPath);
                    if (connectGen_.load() != gen || !sshShell_->isOnline()) {
                        return;
                    }
                    next.memoryStats = fetchMemoryStats(next.remoteGameSyncPath);
                    // Only publish sync readiness after the whole handshake succeeds.
                    next.canSync = isTargetConsole(next.detectedConsole);
                }
                next.state = ConnectionState::Online;
            } else {
                next.state = ConnectionState::RecoveryMemboot;
                emit logMessage(QStringLiteral("Console is online in Recovery / Minimal Memboot mode"));
            }
        } catch (const std::exception& ex) {
            if (connectGen_.load() != gen || !sshShell_->isOnline()) {
                return;
            }
            emit logMessage(QStringLiteral("Console handshake error: %1").arg(QString::fromUtf8(ex.what())));
            next.canInteract = false;
            next.state = ConnectionState::Online;
        }

        {
            QMutexLocker locker(&infoMutex_);
            if (connectGen_.load() != gen || !sshShell_->isOnline()) {
                return;
            }
            info_ = next;
        }

        QMetaObject::invokeMethod(this, [this, gen, snap = next]() {
            if (connectGen_.load() != gen) return;
            emit stateChanged(snap.state);
            emit consoleInfoUpdated(snap);
        }, Qt::QueuedConnection);
    });
    handshakeThread_->start();
}

void HakchiManager::onShellDisconnected() {
    connectGen_.fetch_add(1);
    clearConsoleInfo();
    const ConsoleInfo snap = info();
    emit stateChanged(snap.state);
    emit consoleInfoUpdated(snap);
}

bool HakchiManager::showSplashScreen() {
    if (!sshShell_->isOnline()) return false;
    try {
        auto splash = assets_.loadSplashGz();
        sshShell_->executeSimple(QStringLiteral("uistop"), 2000, false);
        QByteArray data(reinterpret_cast<const char*>(splash.data()), static_cast<qsizetype>(splash.size()));
        return sshShell_->execute(QStringLiteral("gunzip -c - > /dev/fb0"), data, nullptr, nullptr, 3000) == 0;
    } catch (const std::exception& ex) {
        emit logMessage(QStringLiteral("Failed to show splash screen: %1").arg(QString::fromUtf8(ex.what())));
        return false;
    }
}

MemoryStats HakchiManager::fetchMemoryStats(const QString& remoteGameSyncPath) {
    MemoryStats stats;
    stats.clear();
    if (!sshShell_->isOnline()) {
        return stats;
    }

    try {
        QString storageOut = sshShell_->executeSimple(
            QStringLiteral(R"sh(df "$(hakchi findGameSyncStorage)" | tail -n 1 | awk '{ print $2 " | " $3 " | " $4 }')sh"),
            4000, true);
        QStringList cols = storageOut.split(QLatin1Char('|'));
        if (cols.size() >= 3) {
            stats.storageTotal = cols[0].trimmed().toLongLong() * 1024;
            stats.storageUsed = cols[1].trimmed().toLongLong() * 1024;
            stats.storageFree = cols[2].trimmed().toLongLong() * 1024;
        }

        QString mountOut = sshShell_->executeSimple(QStringLiteral("mount | grep /var/lib/clover/profiles"), 2000, false);
        stats.externalSaves = !mountOut.isEmpty();

        QString saveOut = sshShell_->executeSimple(
            QStringLiteral(R"sh(du -s "$(readlink -f /var/saves)" 2>/dev/null | awk '{ print $1 }')sh"), 4000, false);
        stats.saveStatesSize = saveOut.trimmed().toLongLong() * 1024;

        stats.allGamesSize = 0;
        stats.nonMultibootGamesSize = 0;
        stats.extraFilesSize = 0;

        QString duOut = sshShell_->executeSimple(
            QStringLiteral(R"sh(du -d 1 %1 2>/dev/null | awk '{ print $2 " | " $1 }')sh")
                .arg(escapeShellArg(remoteGameSyncPath)),
            4000, false);
        const QString cleanSyncPath = remoteGameSyncPath.endsWith(QLatin1Char('/'))
                                          ? remoteGameSyncPath.chopped(1)
                                          : remoteGameSyncPath;
        static const QRegularExpression numericFolderRe(QStringLiteral(R"(^[0-9]{3}$)"));
        for (const QString& line : duOut.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            QStringList parts = line.split(QStringLiteral(" | "));
            if (parts.size() < 2) continue;
            QString fullDir = parts[0].trimmed();
            if (fullDir.endsWith(QLatin1Char('/'))) fullDir.chop(1);
            if (fullDir == cleanSyncPath) continue;
            QString dir = fullDir.section(QLatin1Char('/'), -1);
            int64_t bytes = parts[1].trimmed().toLongLong() * 1024;
            if (dir == QStringLiteral(".storage") || numericFolderRe.match(dir).hasMatch()) {
                stats.nonMultibootGamesSize += bytes;
            } else if (systemCodeToConsoleType(dir) != ConsoleType::Unknown) {
                stats.collections[systemCodeToConsoleType(dir)] = bytes;
            } else {
                stats.extraFilesSize += bytes;
            }
            stats.allGamesSize += bytes;
        }
    } catch (const std::exception& ex) {
        emit logMessage(QStringLiteral("MemoryStats refresh error: %1").arg(QString::fromUtf8(ex.what())));
        stats.clear();
    }
    return stats;
}

void HakchiManager::refreshMemoryStats() {
    const uint64_t gen = connectGen_.load();
    if (!sshShell_->isOnline()) {
        QMutexLocker locker(&infoMutex_);
        info_.memoryStats.clear();
        return;
    }

    const QString remoteGameSyncPath = info().remoteGameSyncPath;
    MemoryStats stats = fetchMemoryStats(remoteGameSyncPath);

    QMutexLocker locker(&infoMutex_);
    if (connectGen_.load() == gen && sshShell_->isOnline()) {
        info_.memoryStats = std::move(stats);
    }
}

QMap<QString, QString> HakchiManager::parseRemoteConfig(const QString& text) {
    QMap<QString, QString> cfg;
    static const QRegularExpression re(
        QStringLiteral(R"re((?:^|\n)[ \t]*cfg_([A-Za-z0-9_]+)=("((?:[^"\\]|\\.)*)"|(?:'[^']*'|\\')+))re"));
    auto it = re.globalMatch(text);
    while (it.hasNext()) {
        auto m = it.next();
        QString val;
        if (!m.captured(3).isNull()) {
            const QString raw = m.captured(3);
            for (int i = 0; i < raw.size(); ++i) {
                if (raw[i] == QLatin1Char('\\') && i + 1 < raw.size()) {
                    val.append(raw[++i]);
                } else {
                    val.append(raw[i]);
                }
            }
        } else {
            const QString rhs = m.captured(2);
            bool inSingle = false;
            for (int i = 0; i < rhs.size(); ++i) {
                if (inSingle) {
                    if (rhs[i] == QLatin1Char('\'')) {
                        inSingle = false;
                    } else {
                        val.append(rhs[i]);
                    }
                } else if (rhs[i] == QLatin1Char('\'')) {
                    inSingle = true;
                } else if (rhs[i] == QLatin1Char('\\') && i + 1 < rhs.size()) {
                    val.append(rhs[++i]);
                }
            }
        }
        cfg.insert(m.captured(1), val);
    }
    return cfg;
}

QByteArray HakchiManager::serializeRemoteConfig(const QMap<QString, QString>& config) {
    static const QRegularExpression validKeyRe(QStringLiteral("^[A-Za-z0-9_]+$"));
    QByteArray payload;
    for (auto it = config.cbegin(); it != config.cend(); ++it) {
        if (!validKeyRe.match(it.key()).hasMatch()) {
            continue;
        }
        payload.append(QStringLiteral("cfg_%1=%2\n")
                           .arg(it.key(), escapeShellArg(it.value()))
                           .toUtf8());
    }
    return payload;
}

QMap<QString, QString> HakchiManager::fetchRemoteConfig(const QString& cfgPath) {
    if (!sshShell_->isOnline()) return {};

    try {
        QByteArray out;
        sshShell_->execute(QStringLiteral("cat %1").arg(escapeShellArg(cfgPath)), {}, &out, nullptr, 2000, true);
        return parseRemoteConfig(QString::fromUtf8(out));
    } catch (const std::exception& ex) {
        emit logMessage(QStringLiteral("Failed to read remote config: %1").arg(QString::fromUtf8(ex.what())));
    }
    return {};
}

QMap<QString, QString> HakchiManager::loadRemoteConfig() {
    if (!sshShell_->isOnline()) return {};
    return fetchRemoteConfig(info().configPath);
}

void HakchiManager::syncRemoteConfig(const RemoteConfigUpdate& update, bool reboot) {
    if (!sshShell_->isOnline() || !update.session.matches(info(), sshShell_->sessionId())) {
        throw shell::ShellException("Console connection changed or is not ready. Reopen Settings and retry.");
    }
    const auto pin = sshShell_->pinSession(update.session.sessionId);
    const auto& config = update.values;
    const QByteArray payload = serializeRemoteConfig(config);
    sshShell_->execute(QStringLiteral("hakchi eval"), payload, nullptr, nullptr, 3000, true);
    {
        static const QRegularExpression validKeyRe(QStringLiteral("^[A-Za-z0-9_]+$"));
        QMutexLocker locker(&infoMutex_);
        // A disconnect after the write must not update the next console's cache.
        if (!update.session.matches(info_, sshShell_->sessionId())) return;
        for (auto it = config.cbegin(); it != config.cend(); ++it) {
            if (validKeyRe.match(it.key()).hasMatch()) {
                info_.configValues.insert(it.key(), it.value());
            }
        }
    }
    if (reboot) {
        try {
            sshShell_->executeSimple(QStringLiteral("reboot"), 100, false);
        } catch (...) {
        }
    }
}

QStringList HakchiManager::getInstalledHmods() {
    if (!sshShell_->isOnline()) return {};
    bool wasMounted = true;
    if (info().minimalMemboot) {
        if (sshShell_->execute(QStringLiteral(R"(hakchi eval 'mountpoint -q "$mountpoint/var/lib"')")) != 0) {
            wasMounted = false;
            sshShell_->executeSimple(QStringLiteral("hakchi mount_base"));
        }
    }
    QString raw;
    try {
        raw = sshShell_->executeSimple(QStringLiteral("hakchi pack_list"), 4000, true);
    } catch (...) {
        if (!wasMounted) {
            try {
                sshShell_->executeSimple(QStringLiteral("hakchi umount_base"), 4000, false);
            } catch (...) {
            }
        }
        throw;
    }
    if (!wasMounted) {
        sshShell_->executeSimple(QStringLiteral("hakchi umount_base"));
    }
    return raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

NandInfo HakchiManager::queryNandInfo() {
    if (!sshShell_->isOnline()) return {};
    QString partOut = sshShell_->executeSimple(QStringLiteral("sunxi-part"), 4000, false);
    QString nandOut = sshShell_->executeSimple(QStringLiteral("sunxi-flash nandinfo"), 4000, false);
    return NandInfo::parse(partOut, nandOut);
}

bool HakchiManager::membootViaFel(bool forceNetwork, bool forceClovershell) {
    try {
        auto fes1 = assets_.loadFes1();
        auto hmod = assets_.loadHakchiHmod();
        auto uboot = HakchiAssets::extractUboot(hmod, UbootType::SD);
        auto kernel = HakchiAssets::extractMembootImage(hmod);

        uint32_t size = calcKernelSize(kernel);
        if (size > kernel.size() || size > fel::kTransferMaxSize) {
            throw std::runtime_error("Invalid kernel size in boot.img");
        }
        size = ((size + fel::kSectorSize - 1) / fel::kSectorSize) * fel::kSectorSize;
        if (kernel.size() != size) {
            kernel.resize(size, 0);
        }

        if (forceClovershell || forceNetwork) {
            inPlaceStringEdit(kernel, 64, 512, 0, [&](std::string str) {
                auto eraseAll = [&](const std::string& token) {
                    size_t pos = 0;
                    while ((pos = str.find(token, pos)) != std::string::npos) {
                        str.erase(pos, token.size());
                    }
                };
                eraseAll("hakchi-shell");
                eraseAll("hakchi-clovershell");
                if (forceClovershell) str += " hakchi-clovershell";
                else if (forceNetwork) str += " hakchi-shell";
                return str;
            });
        }

        fel::FelDevice fel;
        fel.setLogCallback([this](const std::string& m) { emit logMessage(QString::fromStdString(m)); });
        fel.setFes1Bin(std::move(fes1));
        fel.setUBootBin(std::move(uboot));

        if (!fel.open()) {
            emit logMessage(QStringLiteral("Failed to open FEL device (check USB cable and udev rules)"));
            return false;
        }

        emit logMessage(QStringLiteral("Initializing DRAM via fes1.bin..."));
        fel.initDram(true);

        emit logMessage(QStringLiteral("Uploading boot.img (%1 bytes) to 0x%2...")
                            .arg(kernel.size())
                            .arg(fel::kTransferBaseM, 0, 16));
        fel.writeMemory(fel::kTransferBaseM, kernel);

        std::ostringstream cmd;
        cmd << "boota " << std::hex << fel::kTransferBaseM;
        emit logMessage(QStringLiteral("Executing U-Boot command: %1").arg(QString::fromStdString(cmd.str())));
        fel.runUbootCmd(cmd.str(), true);
        return true;
    } catch (const std::exception& ex) {
        emit logMessage(QStringLiteral("FEL memboot failed: %1").arg(QString::fromUtf8(ex.what())));
        return false;
    }
}

} // namespace hakchi::core
