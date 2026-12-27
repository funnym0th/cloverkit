#pragma once

#include <QByteArray>
#include <QString>
#include <cstdint>

namespace hakchi::games {

// Lightweight POSIX USTAR tar builder for streaming game syncs over SSH stdin (`tar -xvC`)
class TarBuilder {
public:
    void addFile(const QString& archivePath,
                 const QByteArray& content,
                 int64_t mtimeUnixSec,
                 uint32_t mode = 0644);

    void addFileFromDisk(const QString& archivePath, const QString& diskPath);

    // Appends the 1024-byte EOF marker and returns the completed tar archive
    QByteArray finish();

private:
    QByteArray buffer_;
};

} // namespace hakchi::games
