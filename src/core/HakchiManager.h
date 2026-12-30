#pragma once

#include "core/ConsoleTypes.h"
#include "core/HakchiAssets.h"
#include "core/NandInfo.h"
#include "fel/FelDevice.h"
#include "shell/SshShell.h"

#include <QMap>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <cstdint>

namespace hakchi::core {

enum class ConnectionState {
    Disconnected,
    FelDetected,
    RecoveryMemboot,
    Online
};

struct MemoryStats {
    int64_t storageTotal = -1;
    int64_t storageUsed = -1;
    int64_t storageFree = -1;
    bool externalSaves = false;
    int64_t saveStatesSize = -1;
    int64_t allGamesSize = -1;
    int64_t nonMultibootGamesSize = -1;
    int64_t extraFilesSize = -1;
    QMap<ConsoleType, int64_t> collections;

    void clear();
    int64_t availableForGames(ConsoleType currentConsole, bool separateGameStorage) const;
};

struct ConsoleInfo {
    ConnectionState state = ConnectionState::Disconnected;
    QString ipAddress;
    ConsoleType detectedConsole = ConsoleType::Unknown;
    quint64 sshSessionId = 0;
    QString systemCode;
    QString uniqueId;
    bool customFirmwareLoaded = false;
    bool isMdPartitioning = false;
    bool minimalMemboot = false;
    bool canInteract = false;
    bool canSync = false;

    QString rawBootVersion;
    QString rawKernelVersion;
    QString rawScriptVersion;

    QString configPath = QStringLiteral("/etc/preinit.d/p0000_config");
    QString remoteGameSyncPath = QStringLiteral("/var/lib/hakchi/games");
    QString originalGamesPath = QStringLiteral("/usr/share/games");
    QString rootFsPath = QStringLiteral("/var/lib/hakchi/rootfs");
    QString squashFsPath = QStringLiteral("/var/squashfs");

    QMap<QString, QString> configValues;
    MemoryStats memoryStats;

    bool requiresReflash() const;
    bool requiresRootfsUpdate() const;
};

// A write belongs to the exact SSH connection and model that the user approved.
struct ConsoleSession {
    quint64 sessionId;
    ConsoleType console;

    bool matches(const ConsoleInfo& current, quint64 onlineSessionId) const;
    bool matchesPreview(const ConsoleInfo& current, quint64 onlineSessionId,
                        ConsoleType libraryConsole) const {
        return libraryConsole == console && matches(current, onlineSessionId);
    }
};

struct RemoteConfigUpdate {
    ConsoleSession session;
    QMap<QString, QString> values;
};

class HakchiManager : public QObject {
    Q_OBJECT

public:
    explicit HakchiManager(QObject* parent = nullptr);
    ~HakchiManager() override;

    void startMonitoring();
    void stopMonitoring();

    ConsoleInfo info() const;
    const HakchiAssets& assets() const { return assets_; }
    HakchiAssets& assets() { return assets_; }
    shell::SshShell* shell() const { return sshShell_; }

    // Exposed for unit testing (p0000_config POSIX shell serialization & parsing)
    static QMap<QString, QString> parseRemoteConfig(const QString& text);
    static QByteArray serializeRemoteConfig(const QMap<QString, QString>& config);

    // 1:1 hardware helpers from hakchi.cs
    bool showSplashScreen();
    void refreshMemoryStats();
    QMap<QString, QString> loadRemoteConfig();
    void syncRemoteConfig(const RemoteConfigUpdate& update, bool reboot = false);
    QStringList getInstalledHmods();
    NandInfo queryNandInfo();

    // Direct FEL memboot (1:1 with MembootTasks.MembootFel)
    bool membootViaFel(bool forceNetwork = false, bool forceClovershell = false);

signals:
    void stateChanged(ConnectionState newState);
    void consoleInfoUpdated(const ConsoleInfo& info);
    void logMessage(const QString& msg);

private slots:
    void onShellConnected();
    void onShellDisconnected();
    void onFelPollTick();

private:
    void clearConsoleInfo();
    void joinHandshakeThread();
    MemoryStats fetchMemoryStats(const QString& remoteGameSyncPath);
    QMap<QString, QString> fetchRemoteConfig(const QString& cfgPath);

    HakchiAssets assets_;
    shell::SshShell* sshShell_ = nullptr;
    QTimer* felPollTimer_ = nullptr;
    QThread* handshakeThread_ = nullptr;
    std::atomic<uint64_t> connectGen_{0};
    mutable QMutex infoMutex_;
    ConsoleInfo info_;
    bool felPresent_ = false;
};

} // namespace hakchi::core
