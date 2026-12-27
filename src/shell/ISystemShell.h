#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <cstdint>
#include <functional>
#include <stdexcept>

namespace hakchi::shell {

class ShellException : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

using DataChunkCallback = std::function<bool(const char* data, size_t len)>;
using ProgressCallback = std::function<void(int64_t bytesDone, int64_t bytesTotal)>;
using CancelCheck = std::function<bool()>;

class ISystemShell : public QObject {
    Q_OBJECT

public:
    explicit ISystemShell(QObject* parent = nullptr) : QObject(parent) {}
    ~ISystemShell() override = default;

    virtual bool isOnline() const = 0;
    virtual QString ipAddress() const = 0;
    virtual uint16_t port() const = 0;

    virtual void setEnabled(bool enabled) = 0;
    virtual bool isEnabled() const = 0;

    virtual bool connectToHost(const QString& host, uint16_t port = 22) = 0;
    virtual void disconnectFromHost() = 0;

    // 1:1 with ISystemShell.ExecuteSimple / Execute in Hakchi2-CE
    virtual QString executeSimple(const QString& command,
                                  int timeoutMs = 2000,
                                  bool throwOnNonZero = false) = 0;

    virtual int execute(const QString& command,
                        const QByteArray& stdinData = {},
                        QByteArray* stdoutOut = nullptr,
                        QByteArray* stderrOut = nullptr,
                        int timeoutMs = 0,
                        bool throwOnNonZero = false,
                        ProgressCallback stdinProgress = nullptr) = 0;

    // Streaming stdout execution (e.g. 512 MB NAND dump directly to disk without RAM buffering)
    virtual int executeStream(const QString& command,
                              const QByteArray& stdinData,
                              DataChunkCallback onStdout,
                              DataChunkCallback onStderr = nullptr,
                              int timeoutMs = 0,
                              bool throwOnNonZero = false,
                              ProgressCallback stdinProgress = nullptr,
                              CancelCheck isCancelled = nullptr) = 0;

signals:
    void connected();
    void disconnected();
    void logMessage(const QString& msg);
};

} // namespace hakchi::shell
