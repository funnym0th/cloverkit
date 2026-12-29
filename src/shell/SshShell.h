#pragma once

#include "shell/ISystemShell.h"
#include "shell/MdnsDiscovery.h"

#include <QMutex>
#include <QThread>
#include <QScopedValueRollback>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>

struct ssh_session_struct;

namespace hakchi::shell {

class SshShell : public ISystemShell {
    Q_OBJECT

public:
    explicit SshShell(QObject* parent = nullptr);
    ~SshShell() override;

    // A sync worker may issue many commands. Check the handshake's generation
    // under sessionMutex_ on every channel open, including cleanup commands.
    quint64 sessionId() const { return sessionId_.load(); }
    [[nodiscard]] QScopedValueRollback<quint64> pinSession(quint64 id) const {
        return QScopedValueRollback<quint64>(requiredSession_, requiredSession_ ? requiredSession_ : id);
    }

    bool isOnline() const override;
    QString ipAddress() const override;
    uint16_t port() const override;

    void setEnabled(bool enabled) override;
    bool isEnabled() const override { return enabled_.load(); }

    void setAutoReconnect(bool autoReconnect);
    bool autoReconnect() const { return autoReconnect_.load(); }

    bool connectToHost(const QString& host, uint16_t port = 22) override;
    void disconnectFromHost() override;

    QString executeSimple(const QString& command,
                          int timeoutMs = 2000,
                          bool throwOnNonZero = false) override;

    int execute(const QString& command,
                const QByteArray& stdinData = {},
                QByteArray* stdoutOut = nullptr,
                QByteArray* stderrOut = nullptr,
                int timeoutMs = 0,
                bool throwOnNonZero = false,
                ProgressCallback stdinProgress = nullptr) override;

    int executeStream(const QString& command,
                      const QByteArray& stdinData,
                      DataChunkCallback onStdout,
                      DataChunkCallback onStderr = nullptr,
                      int timeoutMs = 0,
                      bool throwOnNonZero = false,
                      ProgressCallback stdinProgress = nullptr,
                      CancelCheck isCancelled = nullptr) override;

private slots:
    void onWatchdogTick();

private:
    void closeSessionLocked();
    void startConnectThread(std::function<void()> task);
    void joinConnectThread();

    inline static thread_local quint64 requiredSession_ = 0;
    std::atomic<quint64> sessionId_{0};
    mutable QMutex sessionMutex_;
    ssh_session_struct* session_ = nullptr;
    std::atomic<bool> online_{false};
    std::atomic<bool> connecting_{false};
    std::atomic<bool> shuttingDown_{false};

    QString host_;
    uint16_t port_ = 22;
    QString username_ = QStringLiteral("root");
    QString password_ = QStringLiteral("");

    std::atomic<bool> enabled_{false};
    std::atomic<bool> autoReconnect_{true};

    MdnsDiscovery* discovery_ = nullptr;
    QTimer* watchdogTimer_ = nullptr;
    QThread* connectThread_ = nullptr;
};

} // namespace hakchi::shell
