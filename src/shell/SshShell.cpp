#include "shell/SshShell.h"

#include <libssh/libssh.h>
#include <poll.h>

#include <QMutexLocker>
#include <QNetworkInterface>
#include <QThread>
#include <algorithm>
#include <chrono>

namespace hakchi::shell {

SshShell::SshShell(QObject* parent)
    : ISystemShell(parent),
      discovery_(new MdnsDiscovery(this)),
      watchdogTimer_(new QTimer(this)) {
    connect(discovery_, &MdnsDiscovery::logMessage, this, &ISystemShell::logMessage);
    connect(discovery_, &MdnsDiscovery::deviceDiscovered, this, [this](const DiscoveredDevice& dev) {
        if (enabled_.load() && autoReconnect_.load() && !isOnline() && !connecting_.exchange(true)) {
            QString host = dev.host;
            uint16_t port = dev.port;
            startConnectThread([this, host, port]() {
                if (!shuttingDown_.load() && enabled_.load()) {
                    connectToHost(host, port);
                }
            });
        }
    });
    connect(watchdogTimer_, &QTimer::timeout, this, &SshShell::onWatchdogTick);
}

SshShell::~SshShell() {
    shuttingDown_.store(true);
    blockSignals(true);
    setEnabled(false);
    joinConnectThread();
    disconnectFromHost();
}

void SshShell::joinConnectThread() {
    if (connectThread_) {
        connectThread_->wait();
        delete connectThread_;
        connectThread_ = nullptr;
    }
}

void SshShell::startConnectThread(std::function<void()> task) {
    joinConnectThread();
    connectThread_ = QThread::create([this, task = std::move(task)]() {
        task();
        connecting_.store(false);
    });
    connectThread_->start();
}

bool SshShell::isOnline() const {
    return online_.load();
}

QString SshShell::ipAddress() const {
    QMutexLocker locker(&sessionMutex_);
    return host_;
}

uint16_t SshShell::port() const {
    QMutexLocker locker(&sessionMutex_);
    return port_;
}

void SshShell::setEnabled(bool enabled) {
    if (enabled_.exchange(enabled) == enabled) return;

    if (enabled) {
        if (autoReconnect_.load()) {
            discovery_->start();
        }
        watchdogTimer_->start(2000);
    } else {
        watchdogTimer_->stop();
        discovery_->stop();
        disconnectFromHost();
    }
}

void SshShell::setAutoReconnect(bool autoReconnect) {
    autoReconnect_.store(autoReconnect);
    if (enabled_.load()) {
        if (autoReconnect) {
            discovery_->start();
        } else {
            discovery_->stop();
        }
    }
}

void SshShell::closeSessionLocked() {
    if (session_) {
        if (ssh_is_connected(session_)) {
            ssh_disconnect(session_);
        }
        ssh_free(session_);
        session_ = nullptr;
    }
    online_.store(false);
}

bool SshShell::connectToHost(const QString& host, uint16_t port) {
    if (shuttingDown_.load() || host.isEmpty() || host == QStringLiteral("0.0.0.0")) {
        return false;
    }

    {
        QMutexLocker locker(&sessionMutex_);
        if (shuttingDown_.load()) {
            return false;
        }
        if (online_.load()) {
            return true;
        }
        closeSessionLocked();

        ssh_session s = ssh_new();
        if (!s) {
            return false;
        }

        const std::string hostStd = host.toStdString();
        const std::string userStd = username_.toStdString();
        unsigned int portOpt = port;
        long timeoutSec = 2;

        ssh_options_set(s, SSH_OPTIONS_HOST, hostStd.c_str());
        ssh_options_set(s, SSH_OPTIONS_PORT, &portOpt);
        ssh_options_set(s, SSH_OPTIONS_USER, userStd.c_str());
        ssh_options_set(s, SSH_OPTIONS_TIMEOUT, &timeoutSec);

        if (ssh_connect(s) != SSH_OK) {
            ssh_free(s);
            return false;
        }

        // Hakchi Dropbear accepts root with empty password or auth-none
        int auth = ssh_userauth_none(s, nullptr);
        if (auth != SSH_AUTH_SUCCESS) {
            const std::string passStd = password_.toStdString();
            auth = ssh_userauth_password(s, nullptr, passStd.c_str());
        }
        if (auth != SSH_AUTH_SUCCESS) {
            emit logMessage(QStringLiteral("SSH auth failed on %1:%2: %3")
                                .arg(host)
                                .arg(port)
                                .arg(QString::fromUtf8(ssh_get_error(s))));
            ssh_disconnect(s);
            ssh_free(s);
            return false;
        }

        if (shuttingDown_.load()) {
            ssh_disconnect(s);
            ssh_free(s);
            return false;
        }

        ++sessionId_;
        session_ = s;
        host_ = host;
        port_ = port;
        online_.store(true);
    }

    emit logMessage(QStringLiteral("SSH connected to %1:%2").arg(host).arg(port));
    emit connected();
    return true;
}

void SshShell::disconnectFromHost() {
    bool wasOnline = false;
    {
        QMutexLocker locker(&sessionMutex_);
        wasOnline = online_.load();
        closeSessionLocked();
        host_.clear();
    }
    if (wasOnline) {
        emit logMessage(QStringLiteral("SSH disconnected"));
        emit disconnected();
    }
}

void SshShell::onWatchdogTick() {
    if (!enabled_.load()) return;

    if (online_.load()) {
        // Non-blocking check: if sessionMutex_ is busy, an active transfer is running on a worker thread
        if (!sessionMutex_.tryLock()) {
            return;
        }
        bool alive = session_ && ssh_is_connected(session_);
        if (alive) {
            // Check socket health via poll + SSH_MSG_IGNORE keepalive so unplug/power-off is detected immediately
            socket_t fd = ssh_get_fd(session_);
            if (fd < 0) {
                alive = false;
            } else {
                struct pollfd pfd{};
                pfd.fd = fd;
                pfd.events = POLLIN | POLLERR | POLLHUP;
                if (poll(&pfd, 1, 0) > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                    alive = false;
                } else if (ssh_send_ignore(session_, "ka") != SSH_OK) {
                    alive = false;
                }
            }
        }
        // Also verify link-local interface is still up if connected to 169.254.x.x
        if (alive && host_.startsWith(QStringLiteral("169.254."))) {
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
                if (hasLinkLocal) break;
            }
            if (!hasLinkLocal) {
                alive = false;
            }
        }
        sessionMutex_.unlock();
        if (!alive) {
            disconnectFromHost();
        }
        return;
    }

    if (autoReconnect_.load() && !connecting_.exchange(true)) {
        auto candidates = discovery_->candidates();
        if (candidates.isEmpty()) {
            connecting_.store(false);
            return;
        }
        startConnectThread([this, candidates = std::move(candidates)]() {
            for (const auto& dev : candidates) {
                if (shuttingDown_.load() || !enabled_.load() || isOnline()) break;
                if (connectToHost(dev.host, dev.port)) {
                    break;
                }
            }
        });
    }
}

QString SshShell::executeSimple(const QString& command, int timeoutMs, bool throwOnNonZero) {
    QByteArray out;
    QByteArray err;
    int rc = execute(command, {}, &out, &err, timeoutMs, throwOnNonZero);
    Q_UNUSED(rc);
    return QString::fromUtf8(out).trimmed();
}

int SshShell::execute(const QString& command,
                      const QByteArray& stdinData,
                      QByteArray* stdoutOut,
                      QByteArray* stderrOut,
                      int timeoutMs,
                      bool throwOnNonZero,
                      ProgressCallback stdinProgress) {
    return executeStream(
        command,
        stdinData,
        stdoutOut ? DataChunkCallback([stdoutOut](const char* data, size_t len) {
            stdoutOut->append(data, static_cast<qsizetype>(len));
            return true;
        }) : DataChunkCallback{},
        stderrOut ? DataChunkCallback([stderrOut](const char* data, size_t len) {
            stderrOut->append(data, static_cast<qsizetype>(len));
            return true;
        }) : DataChunkCallback{},
        timeoutMs,
        throwOnNonZero,
        std::move(stdinProgress),
        nullptr);
}

int SshShell::executeStream(const QString& command,
                            const QByteArray& stdinData,
                            DataChunkCallback onStdout,
                            DataChunkCallback onStderr,
                            int timeoutMs,
                            bool throwOnNonZero,
                            ProgressCallback stdinProgress,
                            CancelCheck isCancelled) {
    QMutexLocker locker(&sessionMutex_);
    if (requiredSession_ && sessionId() != requiredSession_) {
        throw ShellException("Console reconnected during synchronization");
    }
    if (!session_ || !ssh_is_connected(session_)) {
        online_.store(false);
        throw ShellException("SSH shell is not connected");
    }

    ssh_channel channel = ssh_channel_new(session_);
    if (!channel) {
        throw ShellException("Failed to allocate SSH channel");
    }

    auto cleanup = [&]() {
        ssh_channel_close(channel);
        ssh_channel_free(channel);
    };

    if (ssh_channel_open_session(channel) != SSH_OK) {
        std::string err = ssh_get_error(session_);
        ssh_channel_free(channel);
        throw ShellException("Failed to open SSH session channel: " + err);
    }

    const std::string cmdStd = command.toStdString();
    if (ssh_channel_request_exec(channel, cmdStd.c_str()) != SSH_OK) {
        std::string err = ssh_get_error(session_);
        cleanup();
        throw ShellException("Failed to execute SSH command: " + err);
    }

    // Stream stdin if provided
    char buf[32768];
    QByteArray capturedStderr;
    const auto start = std::chrono::steady_clock::now();
    bool timedOut = false;

    if (!stdinData.isEmpty()) {
        int64_t total = stdinData.size();
        int64_t sent = 0;
        constexpr int64_t kChunkSize = 32768;
        while (sent < total) {
            if (isCancelled && isCancelled()) {
                cleanup();
                throw ShellException("Operation cancelled");
            }
            if (timeoutMs > 0) {
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - start)
                                   .count();
                if (elapsed >= timeoutMs) {
                    timedOut = true;
                    break;
                }
            }
            int toWrite = static_cast<int>(std::min<int64_t>(kChunkSize, total - sent));
            int written = ssh_channel_write(channel, stdinData.constData() + sent, static_cast<uint32_t>(toWrite));
            if (written < 0) {
                while (true) {
                    int nErr = ssh_channel_read_nonblocking(channel, buf, sizeof(buf), 1);
                    if (nErr <= 0) break;
                    capturedStderr.append(buf, nErr);
                    if (onStderr) onStderr(buf, static_cast<size_t>(nErr));
                }
                std::string err = ssh_get_error(session_);
                cleanup();
                std::string msg = "SSH stdin write error: " + err;
                if (!capturedStderr.isEmpty()) {
                    msg += " (" + capturedStderr.trimmed().toStdString() + ")";
                }
                throw ShellException(msg);
            }
            if (written == 0) {
                QThread::msleep(5);
            }
            sent += written;
            if (stdinProgress && written > 0) {
                stdinProgress(sent, total);
            }
            // Drain stdout/stderr non-blockingly while uploading so Dropbear cannot fill its window
            int nOut = ssh_channel_read_nonblocking(channel, buf, sizeof(buf), 0);
            if (nOut > 0 && onStdout && !onStdout(buf, static_cast<size_t>(nOut))) {
                cleanup();
                throw ShellException("Stdout consumer aborted transfer");
            }
            int nErr = ssh_channel_read_nonblocking(channel, buf, sizeof(buf), 1);
            if (nErr > 0) {
                capturedStderr.append(buf, nErr);
                if (onStderr) onStderr(buf, static_cast<size_t>(nErr));
            }
        }
        if (!timedOut) {
            ssh_channel_send_eof(channel);
        }
    }

    // Stream stdout and stderr until EOF, cancel, or timeout
    const int readTimeout = (timeoutMs > 0) ? std::min(timeoutMs, 250) : 250;

    while (!timedOut && !ssh_channel_is_eof(channel)) {
        if (isCancelled && isCancelled()) {
            cleanup();
            throw ShellException("Operation cancelled");
        }
        if (timeoutMs > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - start)
                               .count();
            if (elapsed >= timeoutMs) {
                timedOut = true;
                break;
            }
        }

        int nOut = ssh_channel_read_timeout(channel, buf, sizeof(buf), 0, readTimeout);
        if (nOut > 0) {
            if (onStdout && !onStdout(buf, static_cast<size_t>(nOut))) {
                cleanup();
                throw ShellException("Stdout consumer aborted transfer");
            }
        } else if (nOut == SSH_ERROR || nOut == SSH_EOF) {
            break;
        }

        int nErr = ssh_channel_read_nonblocking(channel, buf, sizeof(buf), 1);
        if (nErr > 0) {
            capturedStderr.append(buf, nErr);
            if (onStderr) {
                onStderr(buf, static_cast<size_t>(nErr));
            }
        }

        if (nOut == 0 && nErr == 0 && ssh_channel_is_closed(channel)) {
            break;
        }
    }

    // Drain any remaining stderr
    while (true) {
        int nErr = ssh_channel_read_nonblocking(channel, buf, sizeof(buf), 1);
        if (nErr <= 0) break;
        capturedStderr.append(buf, nErr);
        if (onStderr) onStderr(buf, static_cast<size_t>(nErr));
    }

    // Ensure EOF is sent and wait briefly for Dropbear's exit-status packet to arrive
    if (!timedOut && stdinData.isEmpty()) {
        ssh_channel_send_eof(channel);
    }

    uint32_t rawExitCode = static_cast<uint32_t>(-1);
    char* exitSignal = nullptr;
    int coreDumped = 0;

    const auto waitStart = std::chrono::steady_clock::now();
    while (!timedOut) {
#if LIBSSH_VERSION_INT >= SSH_VERSION_INT(0, 11, 0)
        int rcState = ssh_channel_get_exit_state(channel, &rawExitCode, &exitSignal, &coreDumped);
        bool gotSignal = false;
        if (exitSignal) {
            gotSignal = true;
            ssh_string_free_char(exitSignal);
            exitSignal = nullptr;
        }
        if (gotSignal || (rcState == SSH_OK && rawExitCode != static_cast<uint32_t>(-1))) {
            break;
        }
#else
        Q_UNUSED(exitSignal);
        Q_UNUSED(coreDumped);
        int st = ssh_channel_get_exit_status(channel);
        if (st != -1) {
            rawExitCode = static_cast<uint32_t>(st);
            break;
        }
#endif
        if (ssh_channel_is_closed(channel)) {
            break;
        }
        auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - waitStart)
                          .count();
        const int maxExitWaitMs = (timeoutMs > 0) ? std::min(timeoutMs, 5000) : 15000;
        if (waited >= maxExitWaitMs) {
            break;
        }
        if (isCancelled && isCancelled()) {
            break;
        }
        // Pump incoming SSH packets (exit-status / channel-close)
        int nExtra = ssh_channel_read_timeout(channel, buf, sizeof(buf), 0, 50);
        if (nExtra > 0 && onStdout && !onStdout(buf, static_cast<size_t>(nExtra))) {
            cleanup();
            throw ShellException("Stdout consumer aborted transfer");
        }
    }

    int exitCode = (rawExitCode == static_cast<uint32_t>(-1)) ? -1 : static_cast<int>(rawExitCode);
    cleanup();

    if (exitCode != 0 && throwOnNonZero) {
        QString errMsg = QString::fromUtf8(capturedStderr).trimmed();
        throw ShellException(
            QStringLiteral("Command \"%1\" exited with code %2: %3")
                .arg(command)
                .arg(exitCode)
                .arg(errMsg)
                .toStdString());
    }
    return exitCode;
}

} // namespace hakchi::shell
