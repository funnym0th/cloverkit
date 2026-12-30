#pragma once

#include <QObject>
#include <QString>
#include <QThread>
#include <atomic>
#include <cstdint>
#include <functional>

namespace hakchi::core {

class TaskRunner;

class TaskContext {
public:
    explicit TaskContext(TaskRunner* runner);

    void setStatus(const QString& status);
    void setProgress(int64_t current, int64_t total);
    void log(const QString& message);
    bool isCancelled() const;

private:
    TaskRunner* runner_;
};

class TaskRunner : public QObject {
    Q_OBJECT

public:
    using WorkFunc = std::function<bool(TaskContext&)>;

    explicit TaskRunner(QObject* parent = nullptr);
    ~TaskRunner() override;

    void start(const QString& title, WorkFunc work);
    void cancel();
    void wait();
    // Owner-thread sequence number, also carried by queued completions.
    quint64 currentTaskId() const { return taskId_; }
    bool isRunning() const { return running_.load(); }
    bool isCancelled() const { return cancelled_.load(); }

signals:
    void started(const QString& title);
    void statusChanged(const QString& status);
    void progressChanged(qint64 current, qint64 total);
    void logMessage(const QString& msg);
    void finished(bool success, const QString& summary, quint64 taskId);

private:
    friend class TaskContext;

    quint64 taskId_ = 0;
    QThread* workerThread_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<bool> cancelled_{false};
};

} // namespace hakchi::core
