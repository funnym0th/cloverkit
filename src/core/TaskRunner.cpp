#include "core/TaskRunner.h"

namespace hakchi::core {

TaskContext::TaskContext(TaskRunner* runner) : runner_(runner) {}

void TaskContext::setStatus(const QString& status) {
    emit runner_->statusChanged(status);
}

void TaskContext::setProgress(int64_t current, int64_t total) {
    emit runner_->progressChanged(current, total);
}

void TaskContext::log(const QString& message) {
    emit runner_->logMessage(message);
}

bool TaskContext::isCancelled() const {
    return runner_->isCancelled();
}

TaskRunner::TaskRunner(QObject* parent) : QObject(parent) {}

TaskRunner::~TaskRunner() {
    blockSignals(true);
    cancel();
    wait();
}

void TaskRunner::start(const QString& title, WorkFunc work) {
    if (running_.load()) return;

    if (workerThread_) {
        workerThread_->wait();
        delete workerThread_;
        workerThread_ = nullptr;
    }

    cancelled_.store(false);
    running_.store(true);
    const auto id = ++taskId_;
    emit started(title);

    workerThread_ = QThread::create([this, id, work = std::move(work)]() {
        TaskContext ctx(this);
        bool ok = false;
        QString summary;
        try {
            ok = work(ctx);
            summary = ok ? QStringLiteral("Completed successfully.")
                         : (cancelled_.load() ? QStringLiteral("Cancelled by user.")
                                              : QStringLiteral("Operation failed."));
        } catch (const std::exception& ex) {
            ok = false;
            summary = QString::fromUtf8(ex.what());
            emit logMessage(QStringLiteral("Error: %1").arg(summary));
        }
        running_.store(false);
        emit finished(ok, summary, id);
    });

    workerThread_->start();
}

void TaskRunner::cancel() {
    cancelled_.store(true);
}

void TaskRunner::wait() {
    if (workerThread_) {
        workerThread_->wait();
        delete workerThread_;
        workerThread_ = nullptr;
    }
}

} // namespace hakchi::core
