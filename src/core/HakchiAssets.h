#pragma once

#include "core/ConsoleTypes.h"

#include <QDateTime>
#include <QMap>
#include <QString>
#include <cstdint>
#include <functional>
#include <vector>

namespace hakchi::core {

struct HmodUpdateCheck {
    bool updateAvailable = false;
    bool reachable = false;
    QDateTime remoteModifiedUtc;
    QDateTime localModifiedUtc;
};

// Loads and extracts Hakchi2-CE binary assets (fes1.bin, splash.gz, hakchi.hmod)
class HakchiAssets {
public:
    static constexpr const char* kLatestHmodUrl =
        "https://hakchi.net/hakchi/hmods/hakchi-latest.hmod";
    static constexpr const char* kFallbackHmodUrl =
        "https://github.com/TeamShinkansen/Hakchi2-CE/releases/download/supplemental/hakchi-v1.0.4-126.Fri.03.Apr.2020.11_12_31.AM.GMT.hmod";
    static constexpr const char* kDetachedFallbackUrl =
        "https://hakchi.net/hakchi/detached-fallback";

    explicit HakchiAssets(QString dataDir = {});

    void setDataDir(const QString& dir) { dataDir_ = dir; }
    QString dataDir() const { return dataDir_; }
    QString writableDataDir() const;

    // Search order: configured dataDir, app data dir, app-relative dirs,
    // standard data dirs, /usr/share/cloverkit/data
    QString resolveAssetPath(const QString& relativePath) const;

    std::vector<uint8_t> loadFes1() const;
    std::vector<uint8_t> loadSplashGz() const;
    std::vector<uint8_t> loadHakchiHmod() const;
    std::vector<uint8_t> loadKexecStatic() const;
    std::vector<uint8_t> loadDetachedFallback() const;

    QString cachedHakchiHmodPath() const;
    bool hasHakchiHmod() const;
    bool hasDetachedFallback() const;

    HmodUpdateCheck checkForHakchiHmodUpdate(const std::function<bool()>& isCancelled = nullptr) const;
    bool downloadLatestHakchiHmod(const std::function<void(const QString&)>& logCb = nullptr,
                                  const std::function<bool()>& isCancelled = nullptr) const;
    bool downloadMissingSupplementalAssets(const std::function<void(const QString&)>& logCb = nullptr,
                                           const std::function<bool()>& isCancelled = nullptr) const;

    static HmodUpdateCheck evaluateHmodUpdate(const QString& cachedPath,
                                              const QDateTime& remoteModifiedUtc,
                                              const QString& remoteEtag = {});
    static bool writeHmodMetadata(const QString& hmodPath,
                                  const QDateTime& remoteModifiedUtc,
                                  const QString& remoteEtag,
                                  qint64 contentLength);

    // Extract entries from a gzip-compressed tar (.hmod)
    static std::vector<uint8_t> gunzip(const std::vector<uint8_t>& gzData);
    static std::vector<uint8_t> extractFromTar(const std::vector<uint8_t>& tarData, const QString& entryPath);

    // 1:1 with hakchi.Hmod methods in hakchi.cs
    static std::vector<uint8_t> extractMembootImage(const std::vector<uint8_t>& hakchiHmodGz);
    static std::vector<uint8_t> extractUboot(const std::vector<uint8_t>& hakchiHmodGz, UbootType type = UbootType::SD);
    static QMap<QString, QString> extractVersionInfo(const std::vector<uint8_t>& hakchiHmodGz);

    // Applies the 8-byte tail 4-byte swap for SD-enabled uboot.bin (1:1 with hakchi.cs)
    static void applySdUbootPatch(std::vector<uint8_t>& ubootBin);

private:
    static std::vector<uint8_t> readFileBytes(const QString& path);
    QString dataDir_;
};

} // namespace hakchi::core
