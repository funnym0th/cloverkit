#include "tasks/ModTasks.h"
#include "games/TarBuilder.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

namespace hakchi::tasks {

bool ModTasks::installHmods(core::HakchiManager* mgr,
                            const QStringList& hmodPaths,
                            core::TaskContext& ctx) {
    if (!mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }
    if (hmodPaths.isEmpty()) return true;

    const QString transferRoot = QStringLiteral("/tmp/hmods");
    mgr->shell()->executeSimple(QStringLiteral("rm -rf %1 && mkdir -p %1").arg(core::escapeShellArg(transferRoot)),
                                3000, true);

    for (const QString& localPath : hmodPaths) {
        if (ctx.isCancelled()) return false;

        QFileInfo fi(localPath);
        QString modFileName = fi.fileName();
        if (!modFileName.endsWith(QStringLiteral(".hmod"), Qt::CaseInsensitive)) {
            modFileName += QStringLiteral(".hmod");
        }
        const QString remoteDir = transferRoot + QLatin1Char('/') + modFileName;
        mgr->shell()->executeSimple(QStringLiteral("mkdir -p %1").arg(core::escapeShellArg(remoteDir)), 2000, true);

        ctx.setStatus(QStringLiteral("Transferring %1...").arg(modFileName));
        if (fi.isDir()) {
            games::TarBuilder tar;
            QDir baseDir(localPath);
            QDirIterator it(localPath, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                QString fPath = it.next();
                tar.addFileFromDisk(baseDir.relativeFilePath(fPath), fPath);
            }
            QByteArray payload = tar.finish();
            mgr->shell()->executeStream(
                QStringLiteral("tar -xC %1").arg(core::escapeShellArg(remoteDir)),
                payload,
                nullptr, nullptr, 0, true,
                [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
                [&ctx]() { return ctx.isCancelled(); });
        } else if (fi.isFile()) {
            QFile f(localPath);
            if (!f.open(QIODevice::ReadOnly)) {
                ctx.log(QStringLiteral("Cannot open %1").arg(localPath));
                return false;
            }
            QByteArray payload = f.readAll();
            mgr->shell()->executeStream(
                QStringLiteral("tar -xzC %1").arg(core::escapeShellArg(remoteDir)),
                payload,
                nullptr, nullptr, 0, true,
                [&ctx](int64_t done, int64_t total) { ctx.setProgress(done, total); },
                [&ctx]() { return ctx.isCancelled(); });
        }
    }

    ctx.setStatus(QStringLiteral("Installing modules..."));
    ctx.setProgress(0, 0);
    QByteArray out, err;
    int rc = mgr->shell()->execute(
        QStringLiteral("hakchi packs_install %1").arg(core::escapeShellArg(transferRoot)),
        {}, &out, &err, 0, false);

    if (!out.isEmpty()) ctx.log(QString::fromUtf8(out).trimmed());
    if (!err.isEmpty()) ctx.log(QString::fromUtf8(err).trimmed());
    mgr->shell()->executeSimple(QStringLiteral("rm -rf %1").arg(core::escapeShellArg(transferRoot)), 2000, false);

    if (rc != 0) {
        ctx.log(QStringLiteral("Module installation failed (exit code %1).").arg(rc));
        return false;
    }

    ctx.log(QStringLiteral("Installed %1 module(s).").arg(hmodPaths.size()));
    return true;
}

bool ModTasks::uninstallHmods(core::HakchiManager* mgr,
                              const QStringList& modNames,
                              core::TaskContext& ctx) {
    if (!mgr->shell()->isOnline()) {
        ctx.log(QStringLiteral("Console is not connected."));
        return false;
    }

    int count = 0;
    for (const QString& mod : modNames) {
        if (ctx.isCancelled()) return false;
        ctx.setStatus(QStringLiteral("Uninstalling %1...").arg(mod));
        QByteArray out, err;
        int rc = mgr->shell()->execute(
            QStringLiteral("hakchi pack_uninstall %1").arg(core::escapeShellArg(mod)),
            {}, &out, &err, 0, false);
        if (!out.isEmpty()) ctx.log(QString::fromUtf8(out).trimmed());
        if (!err.isEmpty()) ctx.log(QString::fromUtf8(err).trimmed());
        if (rc != 0) {
            ctx.log(QStringLiteral("Failed to uninstall %1 (exit code %2).").arg(mod).arg(rc));
            return false;
        }
        ++count;
    }

    ctx.log(QStringLiteral("Uninstalled %1 module(s).").arg(count));
    return true;
}

} // namespace hakchi::tasks
