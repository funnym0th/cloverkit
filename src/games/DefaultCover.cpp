#include "games/DefaultCover.h"
#include "games/GameLibrary.h"

#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <QResource>

// Force the resource object to be linked from the static core library.
static void initDefaultCovers() {
    Q_INIT_RESOURCE(default_covers);
}

namespace hakchi::games {
namespace {
QString variant(const GameEntry& game) {
    const auto& code = game.code;
    const auto& df = game.desktop;
    const QString region = df.coverRegion.isEmpty() ? df.regionTag.toUpper() : df.coverRegion;
    const bool japan = region == "J" || region == "JP" || region == "JPN";
    if (code.startsWith("CLV-U-") || code.startsWith("CLV-P-S"))
        return japan || region == "E" || region == "EU" || region == "EUR" ? "snes-eu-jp" : "snes-us";
    if (code.startsWith("CLV-D-") || (code.startsWith("CLV-H-") && df.exec.contains(".fds", Qt::CaseInsensitive)))
        return "fds";
    if (code.startsWith("CLV-H-") || code.startsWith("CLV-P-H") || code.startsWith("CLV-P-N"))
        return japan ? "jp" : "nes";
    if (code.startsWith("CLV-B-")) return "gb";
    if (code.startsWith("CLV-C-")) {
        static const QRegularExpression gb(R"(\.gb\b)", QRegularExpression::CaseInsensitiveOption);
        return gb.match(df.exec).hasMatch() ? "gb" : "gbc";
    }
    if (code.startsWith("CLV-A-")) return "gba";
    if (code.startsWith("CLV-6-")) return "n64";
    return "app";
}

DefaultCover load(const QString& key) {
    QFile file(QStringLiteral(":/default_covers/blank_%1.png").arg(key));
    if (!file.open(QIODevice::ReadOnly)) return {};
    DefaultCover cover;
    cover.mainPng = file.readAll();
    // Hakchi2 CE rounds the width of a 140 x 204 cartridge to an even number.
    const auto image = QImage::fromData(cover.mainPng, "PNG");
    QBuffer buffer(&cover.smallPng);
    buffer.open(QIODevice::WriteOnly);
    image.scaled(28, 40, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).save(&buffer, "PNG");
    return cover;
}
} // namespace

DefaultCover defaultCover(const GameEntry& game) {
    static const auto covers = [] {
        initDefaultCovers();
        QMap<QString, DefaultCover> result;
        for (const auto& key : {"snes-us", "snes-eu-jp", "nes", "jp", "fds", "gb", "gbc", "gba", "n64", "app"})
            result.insert(key, load(key));
        return result;
    }();
    return covers.value(variant(game));
}
} // namespace hakchi::games
