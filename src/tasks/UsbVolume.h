#pragma once

#include <QString>

namespace hakchi::tasks {

struct UsbVolume {
    QString filesystem;
    QString partitionType;
    QString label;
    QString partitionLabel;
    bool readOnly = false;
    bool staging = false;
};

struct UsbCompatibility {
    QString filesystem;
    QString error;
    QString warning;
};

// Augment mount information with partition metadata. Returns an error on failure.
QString probeUsbPartition(const QString& device, UsbVolume& volume);

// Inspect the mount containing the selected folder, including subdirectories.
UsbCompatibility inspectUsbVolume(const QString& path, qint64 largestFile = 0);
UsbCompatibility checkUsbVolume(const UsbVolume& volume, qint64 largestFile = 0);

} // namespace hakchi::tasks
