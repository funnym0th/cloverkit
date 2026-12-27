#include "core/HakchiAssets.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace hakchi::core {

HakchiAssets::HakchiAssets(QString dataDir)
    : dataDir_(std::move(dataDir)) {}

QString HakchiAssets::writableDataDir() const {
    if (!dataDir_.isEmpty()) return dataDir_;
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/data");
}

QString HakchiAssets::resolveAssetPath(const QString& relativePath) const {
    QStringList searchRoots;
    if (!dataDir_.isEmpty()) {
        searchRoots << dataDir_;
    }
    searchRoots << QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/data");
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        searchRoots << QDir::cleanPath(appDir + QStringLiteral("/../data"))
                    << QDir::cleanPath(appDir + QStringLiteral("/data"));
    }
    for (const QString& gen : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        searchRoots << QDir(gen).filePath(QStringLiteral("cloverkit/data"));
    }
    searchRoots << QStringLiteral("/usr/share/cloverkit/data");

    for (const QString& root : searchRoots) {
        QString candidate = QDir(root).filePath(relativePath);
        if (QFile::exists(candidate)) {
            return candidate;
        }
    }
    return {};
}

std::vector<uint8_t> HakchiAssets::readFileBytes(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Unable to open asset file: " + path.toStdString());
    }
    QByteArray ba = f.readAll();
    return std::vector<uint8_t>(ba.begin(), ba.end());
}

std::vector<uint8_t> HakchiAssets::loadFes1() const {
    QString p = resolveAssetPath(QStringLiteral("fes1.bin"));
    if (p.isEmpty()) {
        throw std::runtime_error("fes1.bin not found in asset search paths");
    }
    return readFileBytes(p);
}

std::vector<uint8_t> HakchiAssets::loadSplashGz() const {
    QString p = resolveAssetPath(QStringLiteral("splash.gz"));
    if (p.isEmpty()) {
        throw std::runtime_error("splash.gz not found in asset search paths");
    }
    return readFileBytes(p);
}

QString HakchiAssets::cachedHakchiHmodPath() const {
    QString p = resolveAssetPath(QStringLiteral("hakchi-latest.hmod"));
    if (p.isEmpty()) {
        p = resolveAssetPath(QStringLiteral("hakchi.hmod"));
    }
    if (p.isEmpty()) {
        p = resolveAssetPath(QStringLiteral("mods/hmods/hakchi.hmod"));
    }
    return p;
}

std::vector<uint8_t> HakchiAssets::loadHakchiHmod() const {
    const QString p = cachedHakchiHmodPath();
    if (p.isEmpty()) {
        throw std::runtime_error("hakchi.hmod not found in asset search paths");
    }
    return readFileBytes(p);
}

std::vector<uint8_t> HakchiAssets::loadKexecStatic() const {
    QString p = resolveAssetPath(QStringLiteral("tools/arm/kexec.static"));
    if (p.isEmpty()) {
        p = resolveAssetPath(QStringLiteral("kexec.static"));
    }
    if (p.isEmpty()) {
        throw std::runtime_error("kexec.static not found in asset search paths");
    }
    return readFileBytes(p);
}

std::vector<uint8_t> HakchiAssets::loadDetachedFallback() const {
    QString p = resolveAssetPath(QStringLiteral("detached-fallback"));
    if (p.isEmpty()) {
        p = resolveAssetPath(QStringLiteral("tools/arm/detached-fallback"));
    }
    if (p.isEmpty()) {
        throw std::runtime_error("detached-fallback not found in asset search paths");
    }
    return readFileBytes(p);
}

bool HakchiAssets::hasHakchiHmod() const {
    return !cachedHakchiHmodPath().isEmpty();
}

bool HakchiAssets::hasDetachedFallback() const {
    return !resolveAssetPath(QStringLiteral("detached-fallback")).isEmpty()
        || !resolveAssetPath(QStringLiteral("tools/arm/detached-fallback")).isEmpty();
}

namespace {
QDateTime extractReplyLastModifiedUtc(QNetworkReply* reply) {
    const QVariant v = reply->header(QNetworkRequest::LastModifiedHeader);
    if (v.isValid()) {
        const QDateTime dt = v.toDateTime();
        if (dt.isValid()) return dt.toUTC();
    }
    const QByteArray raw = reply->rawHeader("Last-Modified").trimmed();
    if (!raw.isEmpty()) {
        const QDateTime dt = QDateTime::fromString(QString::fromLatin1(raw), Qt::RFC2822Date);
        if (dt.isValid()) return dt.toUTC();
    }
    return {};
}

bool downloadUrlToFile(const QString& url,
                       const QString& destPath,
                       const QString& label,
                       const std::function<void(const QString&)>& logCb,
                       const std::function<bool()>& isCancelled,
                       bool writeMeta) {
    if (isCancelled && isCancelled()) {
        if (logCb) logCb(QStringLiteral("Download cancelled."));
        return false;
    }
    if (logCb) logCb(QStringLiteral("Downloading %1...").arg(label));

    QNetworkAccessManager nam;
    QNetworkRequest req{QUrl(url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cloverkit/0.1"));

    QEventLoop loop;
    QNetworkReply* reply = nam.get(req);
    bool timedOut = false;
    bool cancelled = false;

    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    QObject::connect(&timeoutTimer, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        reply->abort();
        loop.quit();
    });
    timeoutTimer.start(30000);

    QTimer cancelTimer;
    if (isCancelled) {
        cancelTimer.setInterval(100);
        QObject::connect(&cancelTimer, &QTimer::timeout, &loop, [&]() {
            if (isCancelled()) {
                cancelled = true;
                reply->abort();
                loop.quit();
            }
        });
        cancelTimer.start();
    }

    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    timeoutTimer.stop();
    cancelTimer.stop();

    if (cancelled) {
        if (logCb) logCb(QStringLiteral("Download cancelled for %1.").arg(label));
        reply->deleteLater();
        return false;
    }
    if (timedOut) {
        if (logCb) logCb(QStringLiteral("Download timed out for %1.").arg(label));
        reply->deleteLater();
        return false;
    }
    if (reply->error() != QNetworkReply::NoError) {
        if (logCb) {
            logCb(QStringLiteral("Download failed for %1: %2").arg(label, reply->errorString()));
        }
        reply->deleteLater();
        return false;
    }

    const QDateTime remoteModUtc = extractReplyLastModifiedUtc(reply);
    const QString remoteEtag = QString::fromLatin1(reply->rawHeader("ETag")).trimmed();
    const QByteArray data = reply->readAll();
    reply->deleteLater();

    QSaveFile out(destPath);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) {
        if (logCb) logCb(QStringLiteral("Failed to write %1").arg(destPath));
        return false;
    }
    if (writeMeta) {
        HakchiAssets::writeHmodMetadata(destPath, remoteModUtc, remoteEtag, data.size());
    }
    if (logCb) logCb(QStringLiteral("Saved %1 (%2 bytes)").arg(destPath).arg(data.size()));
    return true;
}
} // namespace

bool HakchiAssets::writeHmodMetadata(const QString& hmodPath,
                                     const QDateTime& remoteModifiedUtc,
                                     const QString& remoteEtag,
                                     qint64 contentLength) {
    if (remoteModifiedUtc.isValid()) {
        QFile f(hmodPath);
        if (f.open(QIODevice::ReadWrite)) {
            f.setFileTime(remoteModifiedUtc.toUTC(), QFileDevice::FileModificationTime);
            f.close();
        }
    }
    QSaveFile mf(hmodPath + QStringLiteral(".meta"));
    if (!mf.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    QString text;
    if (remoteModifiedUtc.isValid()) {
        text += QStringLiteral("last_modified=%1\n").arg(remoteModifiedUtc.toUTC().toString(Qt::ISODate));
    }
    if (!remoteEtag.isEmpty()) {
        text += QStringLiteral("etag=%1\n").arg(remoteEtag);
    }
    if (contentLength >= 0) {
        text += QStringLiteral("content_length=%1\n").arg(contentLength);
    }
    const QByteArray bytes = text.toUtf8();
    return mf.write(bytes) == bytes.size() && mf.commit();
}

HmodUpdateCheck HakchiAssets::evaluateHmodUpdate(const QString& cachedPath,
                                                 const QDateTime& remoteModifiedUtc,
                                                 const QString& remoteEtag) {
    HmodUpdateCheck result;
    result.remoteModifiedUtc = remoteModifiedUtc.isValid() ? remoteModifiedUtc.toUTC() : QDateTime();
    if (cachedPath.isEmpty() || !QFile::exists(cachedPath)) {
        return result;
    }

    QString localEtag;
    QFile mf(cachedPath + QStringLiteral(".meta"));
    if (mf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&mf);
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (line.startsWith(QStringLiteral("last_modified="))) {
                const QDateTime dt = QDateTime::fromString(line.mid(14).trimmed(), Qt::ISODate);
                if (dt.isValid()) result.localModifiedUtc = dt.toUTC();
            } else if (line.startsWith(QStringLiteral("etag="))) {
                localEtag = line.mid(5).trimmed();
            }
        }
    }
    if (!result.localModifiedUtc.isValid()) {
        result.localModifiedUtc = QFileInfo(cachedPath).lastModified().toUTC();
    }

    if (result.remoteModifiedUtc.isValid() && result.localModifiedUtc.isValid()) {
        result.updateAvailable = (result.remoteModifiedUtc > result.localModifiedUtc);
    } else if (!remoteEtag.isEmpty() && !localEtag.isEmpty()) {
        result.updateAvailable = (remoteEtag != localEtag);
    }
    return result;
}

HmodUpdateCheck HakchiAssets::checkForHakchiHmodUpdate(const std::function<bool()>& isCancelled) const {
    const QString cachedPath = cachedHakchiHmodPath();
    if (cachedPath.isEmpty() || (isCancelled && isCancelled())) {
        return {};
    }

    QNetworkAccessManager nam;
    QNetworkRequest req{QUrl(QString::fromLatin1(kLatestHmodUrl))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cloverkit/0.1"));

    QEventLoop loop;
    QNetworkReply* reply = nam.head(req);
    bool aborted = false;

    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    QObject::connect(&timeoutTimer, &QTimer::timeout, &loop, [&]() {
        aborted = true;
        reply->abort();
        loop.quit();
    });
    timeoutTimer.start(5000);

    QTimer cancelTimer;
    if (isCancelled) {
        cancelTimer.setInterval(100);
        QObject::connect(&cancelTimer, &QTimer::timeout, &loop, [&]() {
            if (isCancelled()) {
                aborted = true;
                reply->abort();
                loop.quit();
            }
        });
        cancelTimer.start();
    }

    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    timeoutTimer.stop();
    cancelTimer.stop();

    if (aborted || reply->error() != QNetworkReply::NoError) {
        reply->deleteLater();
        return {};
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status < 200 || status >= 300) {
        reply->deleteLater();
        return {};
    }

    const QDateTime remoteModUtc = extractReplyLastModifiedUtc(reply);
    const QString remoteEtag = QString::fromLatin1(reply->rawHeader("ETag")).trimmed();
    reply->deleteLater();

    HmodUpdateCheck res = evaluateHmodUpdate(cachedPath, remoteModUtc, remoteEtag);
    res.reachable = true;
    return res;
}

bool HakchiAssets::downloadLatestHakchiHmod(const std::function<void(const QString&)>& logCb,
                                            const std::function<bool()>& isCancelled) const {
    QDir dir(writableDataDir());
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        if (logCb) logCb(QStringLiteral("Failed to create data directory: %1").arg(dir.absolutePath()));
        return false;
    }

    const QString destPath = dir.filePath(QStringLiteral("hakchi-latest.hmod"));
    bool ok = downloadUrlToFile(QString::fromLatin1(kLatestHmodUrl),
                                destPath,
                                QStringLiteral("hakchi-latest.hmod"),
                                logCb,
                                isCancelled,
                                true);
    if (!ok && !hasHakchiHmod() && !(isCancelled && isCancelled())) {
        if (logCb) logCb(QStringLiteral("Trying fallback Hakchi kernel package URL..."));
        ok = downloadUrlToFile(QString::fromLatin1(kFallbackHmodUrl),
                               destPath,
                               QStringLiteral("hakchi-latest.hmod"),
                               logCb,
                               isCancelled,
                               true);
    }
    if (ok && !hasDetachedFallback() && !(isCancelled && isCancelled())) {
        const bool dfOk = downloadUrlToFile(QString::fromLatin1(kDetachedFallbackUrl),
                                            dir.filePath(QStringLiteral("detached-fallback")),
                                            QStringLiteral("detached-fallback"),
                                            logCb,
                                            isCancelled,
                                            false);
        if (!dfOk && logCb) {
            logCb(QStringLiteral("Warning: could not prefetch detached-fallback (only needed for SSH recovery memboot)."));
        }
    }
    return ok;
}

bool HakchiAssets::downloadMissingSupplementalAssets(const std::function<void(const QString&)>& logCb,
                                                     const std::function<bool()>& isCancelled) const {
    QDir dir(writableDataDir());
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        if (logCb) logCb(QStringLiteral("Failed to create data directory: %1").arg(dir.absolutePath()));
        return false;
    }

    bool ok = true;
    if (!hasHakchiHmod()) {
        ok = downloadLatestHakchiHmod(logCb, isCancelled) && ok;
    }
    if (!hasDetachedFallback() && !(isCancelled && isCancelled())) {
        ok = downloadUrlToFile(QString::fromLatin1(kDetachedFallbackUrl),
                               dir.filePath(QStringLiteral("detached-fallback")),
                               QStringLiteral("detached-fallback"),
                               logCb,
                               isCancelled,
                               false)
             && ok;
    }
    return ok;
}

std::vector<uint8_t> HakchiAssets::gunzip(const std::vector<uint8_t>& gzData) {
    if (gzData.empty()) {
        return {};
    }

    z_stream strm{};
    strm.next_in = const_cast<Bytef*>(gzData.data());
    strm.avail_in = static_cast<uInt>(gzData.size());

    // 16 + MAX_WBITS enables gzip header decoding
    if (inflateInit2(&strm, 16 + MAX_WBITS) != Z_OK) {
        throw std::runtime_error("zlib inflateInit2 failed");
    }

    std::vector<uint8_t> out;
    uint8_t chunk[65536];
    int ret = Z_OK;
    while (ret == Z_OK) {
        strm.next_out = chunk;
        strm.avail_out = sizeof(chunk);
        ret = inflate(&strm, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&strm);
            throw std::runtime_error("zlib inflate failed");
        }
        size_t produced = sizeof(chunk) - strm.avail_out;
        out.insert(out.end(), chunk, chunk + produced);
    }

    inflateEnd(&strm);
    return out;
}

std::vector<uint8_t> HakchiAssets::extractFromTar(const std::vector<uint8_t>& tarData, const QString& entryPath) {
    auto normalize = [](QString p) {
        while (p.startsWith(QStringLiteral("./"))) {
            p.remove(0, 2);
        }
        return p;
    };
    const QString target = normalize(entryPath);

    size_t offset = 0;
    QString pendingLongName;
    while (offset + 512 <= tarData.size()) {
        const uint8_t* hdr = tarData.data() + offset;

        // End of archive is two 512-byte zero blocks
        bool allZero = true;
        for (size_t i = 0; i < 512; ++i) {
            if (hdr[i] != 0) {
                allZero = false;
                break;
            }
        }
        if (allZero) {
            break;
        }

        // Name (100 bytes) + USTAR prefix (155 bytes at offset 345)
        std::string name(reinterpret_cast<const char*>(hdr), strnlen(reinterpret_cast<const char*>(hdr), 100));
        std::string prefix(reinterpret_cast<const char*>(hdr + 345), strnlen(reinterpret_cast<const char*>(hdr + 345), 155));
        QString fullName;
        if (!pendingLongName.isEmpty()) {
            fullName = std::move(pendingLongName);
            pendingLongName.clear();
        } else {
            fullName = prefix.empty()
                ? QString::fromUtf8(name.c_str())
                : QString::fromUtf8(prefix.c_str()) + QLatin1Char('/') + QString::fromUtf8(name.c_str());
        }
        const uint8_t typeFlag = hdr[156];

        // File size is 12-byte octal field at offset 124
        std::string sizeStr(reinterpret_cast<const char*>(hdr + 124), strnlen(reinterpret_cast<const char*>(hdr + 124), 12));
        uint64_t fileSize = 0;
        for (char c : sizeStr) {
            if (c >= '0' && c <= '7') {
                fileSize = (fileSize << 3) | static_cast<uint64_t>(c - '0');
            }
        }

        offset += 512;
        if (fileSize > tarData.size() - offset) {
            throw std::runtime_error("Truncated tar archive");
        }

        if (typeFlag == 'L') {
            size_t linkLen = static_cast<size_t>(fileSize);
            while (linkLen > 0 && tarData[offset + linkLen - 1] == 0) {
                --linkLen;
            }
            pendingLongName = QString::fromUtf8(
                reinterpret_cast<const char*>(tarData.data() + offset),
                static_cast<qsizetype>(linkLen));
        } else if (normalize(fullName) == target) {
            return std::vector<uint8_t>(
                tarData.begin() + static_cast<std::ptrdiff_t>(offset),
                tarData.begin() + static_cast<std::ptrdiff_t>(offset + static_cast<size_t>(fileSize)));
        }

        // Advance to next 512-byte boundary without overflow
        const uint64_t padded = (fileSize + 511u) & ~511ull;
        if (padded > tarData.size() - offset) {
            break;
        }
        offset += static_cast<size_t>(padded);
    }

    throw std::runtime_error("Entry not found in tar: " + entryPath.toStdString());
}

void HakchiAssets::applySdUbootPatch(std::vector<uint8_t>& ubootBin) {
    if (ubootBin.size() < 8) {
        throw std::runtime_error("uboot.bin too small for SD marker swap");
    }
    const size_t base = ubootBin.size() - 8;
    uint8_t tmp[4];
    std::memcpy(tmp, ubootBin.data() + base, 4);
    std::memcpy(ubootBin.data() + base, ubootBin.data() + base + 4, 4);
    std::memcpy(ubootBin.data() + base + 4, tmp, 4);
}

std::vector<uint8_t> HakchiAssets::extractMembootImage(const std::vector<uint8_t>& hakchiHmodGz) {
    auto tar = gunzip(hakchiHmodGz);
    return extractFromTar(tar, QStringLiteral("boot/boot.img"));
}

std::vector<uint8_t> HakchiAssets::extractUboot(const std::vector<uint8_t>& hakchiHmodGz, UbootType type) {
    auto tar = gunzip(hakchiHmodGz);
    auto uboot = extractFromTar(tar, QStringLiteral("boot/uboot.bin"));
    if (type == UbootType::SD) {
        applySdUbootPatch(uboot);
    }
    return uboot;
}

QMap<QString, QString> HakchiAssets::extractVersionInfo(const std::vector<uint8_t>& hakchiHmodGz) {
    auto tar = gunzip(hakchiHmodGz);
    auto verBytes = extractFromTar(tar, QStringLiteral("var/version"));
    QString contents = QString::fromUtf8(reinterpret_cast<const char*>(verBytes.data()),
                                         static_cast<qsizetype>(verBytes.size()));

    QMap<QString, QString> result;
    static const QRegularExpression re(
        QStringLiteral(R"re(^([^=\s]+)=("((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)'))re"),
        QRegularExpression::MultilineOption);
    auto it = re.globalMatch(contents);
    while (it.hasNext()) {
        auto m = it.next();
        QString key = m.captured(1);
        QString val = !m.captured(3).isNull() ? m.captured(3) : m.captured(4);
        val.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        val.replace(QStringLiteral("\\'"), QStringLiteral("'"));
        result.insert(key, val);
    }
    return result;
}

} // namespace hakchi::core
