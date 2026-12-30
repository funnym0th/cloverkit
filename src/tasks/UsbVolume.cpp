#include "tasks/UsbVolume.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QStorageInfo>

namespace hakchi::tasks {
namespace {
bool efiLabel(const QString& label) {
    const QString name = label.trimmed().toUpper();
    return name == "VTOYEFI" || name == "EFI" || name == "ESP" || name == "EFI SYSTEM"
        || name == "EFI SYSTEM PARTITION";
}
} // namespace

UsbCompatibility checkUsbVolume(const UsbVolume& volume, qint64 largestFile) {
    const QString fs = volume.filesystem.trimmed().toLower();
    const QString type = volume.partitionType.trimmed().toLower();
    UsbCompatibility result{fs, {}, {}};
    if (type == "0xef" || type == "ef" || type == "c12a7328-f81f-11d2-ba4b-00a0c93ec93b"
        || efiLabel(volume.label) || efiLabel(volume.partitionLabel)) {
        result.error = "This is an EFI boot partition. Select the USB data partition.";
    } else if (volume.readOnly) {
        result.error = "The selected folder or volume is read-only.";
    } else if (fs == "vfat" || fs == "fat" || fs == "fat32" || fs == "fat16") {
        if (largestFile > 0xffffffffLL)
            result.error = "FAT cannot store a single file of 4 GiB or larger.";
    } else if (fs == "ntfs" || fs == "ntfs3" || fs == "ntfs-3g") {
        result.warning = "The console requires the NTFS-3G module to read this drive.";
    } else if (fs == "exfat") {
        result.warning = "The standard Hakchi kernel lacks an exFAT driver. Use FAT32 for console playback unless you have verified exFAT support.";
    } else if (fs == "ext4") {
        result.warning = "Newer ext4 features may prevent the console's older kernel from mounting this drive.";
    } else if (fs != "ext2" && fs != "ext3" && !volume.staging) {
        result.error = QStringLiteral("Cannot verify Hakchi support for %1. Choose a FAT32 data partition.")
                           .arg(fs.isEmpty() ? QStringLiteral("this filesystem") : fs);
    }
    if (volume.staging && result.error.isEmpty()) {
        result.warning = "Local staging folder. Copy the exported hakchi folder to a compatible USB drive for console playback.";
    }
    return result;
}

QString probeUsbPartition(const QString& device, UsbVolume& volume) {
    // FUSE reports "fuseblk" for several different formats. Ask for
    // the on-disk type and partition ID, even on renamed EFI partitions.
    const auto lsblk = QStandardPaths::findExecutable(QStringLiteral("lsblk"));
    if (lsblk.isEmpty()) return "Cannot inspect the partition. Install lsblk (util-linux) and check PATH.";
    QProcess probe;
    probe.start(lsblk, {"--nodeps", "--json", "--output",
                "PARTTYPE,FSTYPE,LABEL,PARTLABEL,RO", "--", device});
    if (!probe.waitForFinished(3000) || probe.exitStatus() != QProcess::NormalExit || probe.exitCode() != 0)
        return "Cannot inspect USB partition metadata with lsblk.";
    const auto devices = QJsonDocument::fromJson(probe.readAllStandardOutput()).object()["blockdevices"].toArray();
    if (devices.size() != 1 || !devices.first().isObject())
        return "Cannot identify the USB data partition.";
    const auto disk = devices.first().toObject();
    volume.partitionType = disk["parttype"].toString();
    volume.partitionLabel = disk["partlabel"].toString();
    volume.label = disk["label"].toString(volume.label);
    volume.readOnly = volume.readOnly || disk["ro"].toBool();
    if (volume.filesystem == "fuseblk" || volume.filesystem.startsWith("fuse."))
        volume.filesystem = disk["fstype"].toString();
    return {};
}

UsbCompatibility inspectUsbVolume(const QString& path, qint64 largestFile) {
    const QFileInfo folder(path);
    if (!folder.isDir()) return {{}, "USB folder unavailable.", {}};
    const QString canonical = folder.canonicalFilePath();
    const QStorageInfo storage(canonical);
    if (canonical.isEmpty() || !storage.isValid() || !storage.isReady())
        return {{}, "Cannot identify the mounted volume.", {}};
    const QString mount = storage.rootPath();
    if (canonical == "/" || canonical == "/boot" || canonical.startsWith("/boot/")
        || canonical == "/efi" || canonical.startsWith("/efi/"))
        return {{}, "Choose a data folder outside the system boot partitions.", {}};

    UsbVolume volume;
    volume.filesystem = QString::fromLatin1(storage.fileSystemType()).toLower();
    volume.readOnly = storage.isReadOnly() || !folder.isWritable();
    volume.label = storage.name();
    // Preserve folder exports for building a library on the PC, including
    // temporary test profiles. Never classify arbitrary USB subfolders as local.
    volume.staging = mount == "/" || mount == "/home" || mount == "/tmp" || mount == "/var/tmp";
    const QString device = QString::fromLocal8Bit(storage.device());
    if (device.startsWith("/dev/")) {
        const auto error = probeUsbPartition(device, volume);
        if (!error.isEmpty()) return {{}, error, {}};
    }
    auto result = checkUsbVolume(volume, largestFile);
    if (!volume.staging && result.error.isEmpty() && canonical != mount) {
        if (!result.warning.isEmpty()) result.warning += '\n';
        result.warning += "This is a subfolder. Hakchi looks for the hakchi folder at the drive root.";
    }
    return result;
}

} // namespace hakchi::tasks
