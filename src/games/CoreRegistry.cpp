#include "games/CoreRegistry.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace hakchi::games {

const QVector<CoreInfo>& CoreRegistry::allCores() {
    static const QVector<CoreInfo> cores = {
        // SNES
        {QStringLiteral("canoe"), QStringLiteral("SNES — Canoe (Built-in)"),
         QStringLiteral("/bin/clover-canoe-shvc-wr -rom"),
         QStringLiteral("--volume 100 -rollback-snapshot-period 600"),
         QStringLiteral("SNES"), 'U', {QStringLiteral("sfrom"), QStringLiteral("sfc"), QStringLiteral("smc")}, true},
        {QStringLiteral("snes9x2010"), QStringLiteral("SNES — Snes9x 2010 (RetroArch)"),
         QStringLiteral("/bin/snes9x2010"), QString(),
         QStringLiteral("SNES"), 'U', {QStringLiteral("sfc"), QStringLiteral("smc"), QStringLiteral("sfrom")}},
        {QStringLiteral("snes9x2018"), QStringLiteral("SNES — Snes9x 2018 (RetroArch)"),
         QStringLiteral("/bin/snes9x2018"), QString(),
         QStringLiteral("SNES"), 'U', {QStringLiteral("sfc"), QStringLiteral("smc"), QStringLiteral("sfrom")}},
        {QStringLiteral("snes9x"), QStringLiteral("SNES — Snes9x (RetroArch)"),
         QStringLiteral("/bin/snes9x"), QString(),
         QStringLiteral("SNES"), 'U', {QStringLiteral("sfc"), QStringLiteral("smc"), QStringLiteral("sfrom")}},
        {QStringLiteral("faust"), QStringLiteral("SNES — Mednafen Faust Xtreme (RetroArch)"),
         QStringLiteral("/bin/faust"), QString(),
         QStringLiteral("SNES"), 'U', {QStringLiteral("sfc"), QStringLiteral("smc"), QStringLiteral("sfrom")}},

        // NES / FDS
        {QStringLiteral("kachikachi"), QStringLiteral("NES — Kachikachi (Built-in)"),
         QStringLiteral("/bin/clover-kachikachi-wr"),
         QStringLiteral("--guest-overscan-dimensions 0,0,9,3 --initial-fadein-durations 10,2 --volume 75 --enable-armet"),
         QStringLiteral("NES"), 'H', {QStringLiteral("nes"), QStringLiteral("fds")}, true},
        {QStringLiteral("fceumm"), QStringLiteral("NES — FCEUmm (RetroArch)"),
         QStringLiteral("/bin/fceumm"), QString(),
         QStringLiteral("NES"), 'H', {QStringLiteral("nes"), QStringLiteral("fds")}},
        {QStringLiteral("nestopia"), QStringLiteral("NES — Nestopia (RetroArch)"),
         QStringLiteral("/bin/nestopia"), QString(),
         QStringLiteral("NES"), 'H', {QStringLiteral("nes"), QStringLiteral("fds")}},

        // Game Boy Advance
        {QStringLiteral("mgba"), QStringLiteral("GBA — mGBA (RetroArch)"),
         QStringLiteral("/bin/mgba"), QString(),
         QStringLiteral("GBA"), 'A', {QStringLiteral("gba")}},
        {QStringLiteral("gpsp"), QStringLiteral("GBA — gpSP (RetroArch)"),
         QStringLiteral("/bin/gpsp"), QString(),
         QStringLiteral("GBA"), 'A', {QStringLiteral("gba")}},

        // Game Boy / Game Boy Color
        {QStringLiteral("gambatte"), QStringLiteral("GB/GBC — Gambatte (RetroArch)"),
         QStringLiteral("/bin/gambatte"), QString(),
         QStringLiteral("GB/GBC"), 'C', {QStringLiteral("gbc"), QStringLiteral("gb")}},
        {QStringLiteral("sameboy"), QStringLiteral("GB/GBC — SameBoy (RetroArch)"),
         QStringLiteral("/bin/sameboy"), QString(),
         QStringLiteral("GB/GBC"), 'C', {QStringLiteral("gbc"), QStringLiteral("gb")}},

        // Sega Genesis / Mega Drive
        {QStringLiteral("genesis-plus-gx"), QStringLiteral("Genesis / MD — Genesis Plus GX (RetroArch)"),
         QStringLiteral("/bin/genesis-plus-gx"), QString(),
         QStringLiteral("Genesis"), 'G', {QStringLiteral("md"), QStringLiteral("gen"), QStringLiteral("smd")}},
        {QStringLiteral("picodrive"), QStringLiteral("Genesis / MD — PicoDrive (RetroArch)"),
         QStringLiteral("/bin/picodrive"), QString(),
         QStringLiteral("Genesis"), 'G', {QStringLiteral("md"), QStringLiteral("gen"), QStringLiteral("smd"), QStringLiteral("32x")}},

        // Nintendo 64
        {QStringLiteral("ludicrousn64"), QStringLiteral("N64 — LudicrousN64 (RetroArch)"),
         QStringLiteral("/bin/ludicrousn64"), QString(),
         QStringLiteral("N64"), '6', {QStringLiteral("z64"), QStringLiteral("n64"), QStringLiteral("v64")}},
        {QStringLiteral("glupen64"), QStringLiteral("N64 — GlupeN64 (RetroArch)"),
         QStringLiteral("/bin/glupen64"), QString(),
         QStringLiteral("N64"), '6', {QStringLiteral("z64"), QStringLiteral("n64"), QStringLiteral("v64")}},

        // PlayStation 1
        {QStringLiteral("pcsx"), QStringLiteral("PS1 — PCSX ReARMed (RetroArch)"),
         QStringLiteral("/bin/pcsx"), QString(),
         QStringLiteral("PS1"), 'P', {QStringLiteral("pbp"), QStringLiteral("chd"), QStringLiteral("cue")}},
    };
    return cores;
}

bool CoreRegistry::isCoreAvailableForConsole(const CoreInfo& core,
                                             core::ConsoleType consoleType,
                                             const QSet<QString>& remoteBinaries) {
    if (!core.isBuiltIn || consoleType == core::ConsoleType::Unknown) {
        return true;
    }
    if (core.id == QStringLiteral("canoe")) {
        return core::isSnes(consoleType) || remoteBinaries.contains(QStringLiteral("clover-canoe-shvc-wr"));
    }
    if (core.id == QStringLiteral("kachikachi")) {
        return core::isNes(consoleType) || remoteBinaries.contains(QStringLiteral("clover-kachikachi-wr"));
    }
    return true;
}

QVector<CoreInfo> CoreRegistry::coresForExtension(const QString& extLower) {
    QVector<CoreInfo> out;
    for (const auto& c : allCores()) {
        if (c.extensions.contains(extLower)) {
            out.push_back(c);
        }
    }
    return out;
}

QVector<CoreInfo> CoreRegistry::compatibleCoresForGame(const QString& code,
                                                       const QString& directory,
                                                       const QString& execLine,
                                                       core::ConsoleType consoleType,
                                                       const QSet<QString>& remoteBinaries) {
    Q_UNUSED(execLine);

    auto filterForConsole = [&](const QVector<CoreInfo>& cores) {
        if (consoleType == core::ConsoleType::Unknown) return cores;
        QVector<CoreInfo> filtered;
        filtered.reserve(cores.size());
        for (const auto& c : cores) {
            if (isCoreAvailableForConsole(c, consoleType, remoteBinaries)) {
                filtered.push_back(c);
            }
        }
        return filtered;
    };

    if (!directory.isEmpty()) {
        const QDir dir(directory);
        for (const QFileInfo& fi : dir.entryInfoList(QDir::Files)) {
            const QString fileName = fi.fileName();
            if (fileName.startsWith(QLatin1Char('.'))) continue;
            QString ext = fi.suffix().toLower();
            if (ext == QStringLiteral("desktop") || ext == QStringLiteral("png")
                || ext == QStringLiteral("jpg") || ext == QStringLiteral("jpeg")
                || ext == QStringLiteral("txt")) {
                continue;
            }
            if (ext == QStringLiteral("7z") || ext == QStringLiteral("zip")) {
                const QString innerName = fi.completeBaseName();
                const int lastDot = innerName.lastIndexOf(QLatin1Char('.'));
                if (lastDot > 0 && lastDot + 1 < innerName.size()) {
                    ext = innerName.mid(lastDot + 1).toLower();
                } else {
                    ext.clear();
                }
            }
            if (!ext.isEmpty()) {
                const auto matches = filterForConsole(coresForExtension(ext));
                if (!matches.isEmpty()) {
                    return matches;
                }
            }
        }
    }

    QString sys;
    if (code.startsWith(QStringLiteral("CLV-U-"))) {
        sys = QStringLiteral("SNES");
    } else if (code.startsWith(QStringLiteral("CLV-H-"))) {
        sys = QStringLiteral("NES");
    } else if (code.startsWith(QStringLiteral("CLV-A-"))) {
        sys = QStringLiteral("GBA");
    } else if (code.startsWith(QStringLiteral("CLV-C-"))) {
        sys = QStringLiteral("GB/GBC");
    } else if (code.startsWith(QStringLiteral("CLV-G-"))) {
        sys = QStringLiteral("Genesis");
    } else if (code.startsWith(QStringLiteral("CLV-6-"))) {
        sys = QStringLiteral("N64");
    } else if (code.startsWith(QStringLiteral("CLV-P-"))
               && !code.startsWith(QStringLiteral("CLV-P-S"))
               && !code.startsWith(QStringLiteral("CLV-P-N"))
               && !code.startsWith(QStringLiteral("CLV-P-H"))) {
        sys = QStringLiteral("PS1");
    }

    if (!sys.isEmpty()) {
        QVector<CoreInfo> out;
        for (const auto& c : allCores()) {
            if (c.systemName == sys && isCoreAvailableForConsole(c, consoleType, remoteBinaries)) {
                out.push_back(c);
            }
        }
        if (!out.isEmpty()) {
            return out;
        }
    }

    return filterForConsole(allCores());
}

std::optional<CoreInfo> CoreRegistry::defaultCoreForExtension(const QString& extLower,
                                                              core::ConsoleType consoleType,
                                                              const QSet<QString>& remoteBinaries) {
    const auto list = coresForExtension(extLower);
    for (const auto& c : list) {
        if (isCoreAvailableForConsole(c, consoleType, remoteBinaries)) {
            return c;
        }
    }
    return std::nullopt;
}

std::optional<CoreInfo> CoreRegistry::matchCoreFromExec(const QString& execLine) {
    const QString trimmed = execLine.trimmed();
    for (const auto& c : allCores()) {
        if (trimmed.startsWith(c.binCommand + QLatin1Char(' ')) || trimmed == c.binCommand) {
            return c;
        }
    }
    return std::nullopt;
}

QString CoreRegistry::buildExec(const CoreInfo& core, const QString& code, const QString& romFileName) {
    QString cmd = QStringLiteral("%1 /var/games/%2/%3").arg(core.binCommand, code, romFileName);
    if (!core.defaultArgs.isEmpty()) {
        cmd += QLatin1Char(' ') + core.defaultArgs;
    }
    return cmd;
}

QString CoreRegistry::applyCoreToExec(const QString& currentExec, const CoreInfo& core) {
    // Extract the /var/games/CLV-*/filename token from the existing Exec= line
    static const QRegularExpression romPathRe(QStringLiteral(R"((/[^\s]+/CLV-[A-Z0-9-]+/[^\s]+))"));
    auto m = romPathRe.match(currentExec);
    if (!m.hasMatch()) {
        return core.binCommand;
    }
    QString cmd = core.binCommand + QLatin1Char(' ') + m.captured(1);
    if (!core.defaultArgs.isEmpty()) {
        cmd += QLatin1Char(' ') + core.defaultArgs;
    }
    return cmd;
}

bool CoreRegistry::isSupportedExtension(const QString& extLower) {
    return defaultCoreForExtension(extLower).has_value();
}

QString CoreRegistry::fileDialogFilter() {
    return QStringLiteral(
        "All Supported ROMs & Archives (*.sfc *.smc *.sfrom *.nes *.fds *.gba *.gbc *.gb *.md *.gen *.smd *.z64 *.n64 *.v64 *.pbp *.chd *.zip *.7z);;"
        "SNES ROMs (*.sfc *.smc *.sfrom);;"
        "NES / FDS ROMs (*.nes *.fds);;"
        "Game Boy / GBA (*.gba *.gbc *.gb);;"
        "Genesis / Mega Drive (*.md *.gen *.smd);;"
        "N64 / PS1 (*.z64 *.n64 *.v64 *.pbp *.chd);;"
        "Archives (*.zip *.7z);;"
        "All Files (*)");
}

QString CoreRegistry::libretroSystemForGame(const QString& code,
                                            const QString& execLine,
                                            core::ConsoleType fallbackConsole) {
    auto mapSystem = [&](const QString& sys) -> QString {
        if (sys == QStringLiteral("SNES")) {
            return QStringLiteral("Nintendo - Super Nintendo Entertainment System");
        }
        if (sys == QStringLiteral("NES")) {
            return QStringLiteral("Nintendo - Nintendo Entertainment System");
        }
        if (sys == QStringLiteral("GBA")) {
            return QStringLiteral("Nintendo - Game Boy Advance");
        }
        if (sys == QStringLiteral("GB/GBC")) {
            static const QRegularExpression gbOnlyRe(QStringLiteral(R"(\.gb(?:\.7z)?(?:$|\s|["']))"),
                                                     QRegularExpression::CaseInsensitiveOption);
            return gbOnlyRe.match(execLine).hasMatch()
                ? QStringLiteral("Nintendo - Game Boy")
                : QStringLiteral("Nintendo - Game Boy Color");
        }
        if (sys == QStringLiteral("Genesis")) {
            return QStringLiteral("Sega - Mega Drive - Genesis");
        }
        if (sys == QStringLiteral("N64")) {
            return QStringLiteral("Nintendo - Nintendo 64");
        }
        if (sys == QStringLiteral("PS1")) {
            return QStringLiteral("Sony - PlayStation");
        }
        return {};
    };

    if (auto matched = matchCoreFromExec(execLine); matched.has_value()) {
        QString mapped = mapSystem(matched->systemName);
        if (!mapped.isEmpty()) return mapped;
    }

    if (code.startsWith(QStringLiteral("CLV-U-"))) {
        return QStringLiteral("Nintendo - Super Nintendo Entertainment System");
    }
    if (code.startsWith(QStringLiteral("CLV-H-"))) {
        return QStringLiteral("Nintendo - Nintendo Entertainment System");
    }
    if (code.startsWith(QStringLiteral("CLV-A-"))) {
        return QStringLiteral("Nintendo - Game Boy Advance");
    }
    if (code.startsWith(QStringLiteral("CLV-C-"))) {
        return mapSystem(QStringLiteral("GB/GBC"));
    }
    if (code.startsWith(QStringLiteral("CLV-G-"))) {
        return QStringLiteral("Sega - Mega Drive - Genesis");
    }
    if (code.startsWith(QStringLiteral("CLV-6-"))) {
        return QStringLiteral("Nintendo - Nintendo 64");
    }
    if (code.startsWith(QStringLiteral("CLV-P-"))
        && !code.startsWith(QStringLiteral("CLV-P-S"))
        && !code.startsWith(QStringLiteral("CLV-P-N"))
        && !code.startsWith(QStringLiteral("CLV-P-H"))) {
        return QStringLiteral("Sony - PlayStation");
    }

    if (core::isNes(fallbackConsole)) {
        return QStringLiteral("Nintendo - Nintendo Entertainment System");
    }
    if (core::isMd(fallbackConsole)) {
        return QStringLiteral("Sega - Mega Drive - Genesis");
    }
    return QStringLiteral("Nintendo - Super Nintendo Entertainment System");
}

QString CoreRegistry::missingCoreModuleReminder(const QString& execLine,
                                                const QSet<QString>& remoteBinaries,
                                                const QStringList& installedHmods,
                                                core::ConsoleType consoleType) {
    const auto matched = matchCoreFromExec(execLine);
    if (!matched.has_value()) {
        return {};
    }
    if (matched->isBuiltIn) {
        if (consoleType != core::ConsoleType::Unknown
            && !isCoreAvailableForConsole(*matched, consoleType, remoteBinaries)) {
            if (matched->id == QStringLiteral("kachikachi")) {
                return QStringLiteral("Kachikachi is not available on this console; select a RetroArch NES core instead.");
            }
            if (matched->id == QStringLiteral("canoe")) {
                return QStringLiteral("Canoe is not available on this console; select a RetroArch SNES core instead.");
            }
        }
        return {};
    }

    auto normalize = [](QString s) {
        s = s.toLower();
        s.remove(QLatin1Char('-'));
        s.remove(QLatin1Char('_'));
        return s;
    };

    bool hasRetroArch = remoteBinaries.contains(QStringLiteral("retroarch"))
                        || remoteBinaries.contains(QStringLiteral("retroarch-clover"));
    if (!hasRetroArch) {
        for (const QString& hmod : installedHmods) {
            if (hmod.contains(QStringLiteral("retroarch"), Qt::CaseInsensitive)) {
                hasRetroArch = true;
                break;
            }
        }
    }

    const QString binToken = matched->binCommand.split(QLatin1Char(' '), Qt::SkipEmptyParts).value(0);
    const QString binName = binToken.section(QLatin1Char('/'), -1);
    const QString normBin = normalize(binName);

    bool hasCore = !binName.isEmpty() && remoteBinaries.contains(binName);
    if (!hasCore && !normBin.isEmpty()) {
        for (const QString& hmod : installedHmods) {
            const QString normHmod = normalize(hmod);
            qsizetype pos = 0;
            while ((pos = normHmod.indexOf(normBin, pos)) >= 0) {
                const qsizetype end = pos + normBin.size();
                if (end >= normHmod.size() || !normHmod.at(end).isDigit()) {
                    hasCore = true;
                    break;
                }
                pos += 1;
            }
            if (hasCore) break;
        }
    }

    if (hasRetroArch && hasCore) return {};
    if (!hasRetroArch && !hasCore) {
        return QStringLiteral("Requires RetroArch and this core's module from the Mod Hub.");
    }
    if (!hasCore) {
        return QStringLiteral("Requires this core's module from the Mod Hub.");
    }
    return QStringLiteral("Requires RetroArch from the Mod Hub.");
}

} // namespace hakchi::games
