#include "games/DesktopFile.h"

#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <stdexcept>

namespace hakchi::games {

namespace {
QString parentDirPosix(const QString& path) {
    int idx = path.lastIndexOf(QLatin1Char('/'));
    if (idx <= 0) return {};
    return path.left(idx);
}
} // namespace

DesktopFile DesktopFile::parse(const QString& text) {
    DesktopFile df;
    const QStringList lines = text.split(QLatin1Char('\n'));

    bool hitDescription = false;
    QStringList descLines;

    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines[i];
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }

        if (!hitDescription && line == QStringLiteral("[Description]")) {
            hitDescription = true;
            if (i + 1 < lines.size()) {
                QString next = lines[i + 1];
                if (next.endsWith(QLatin1Char('\r'))) next.chop(1);
                if (next == QStringLiteral("Text = ")) {
                    ++i;
                    continue;
                }
            }
            continue;
        }

        if (hitDescription) {
            descLines << line;
            continue;
        }

        int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;

        const QString key = line.left(eq).trimmed().toLower();
        const QString val = line.mid(eq + 1).trimmed();
        if (key.isEmpty()) continue;

        if (key == QStringLiteral("exec")) {
            df.exec = val;
        } else if (key == QStringLiteral("x-cloverkit-coverregion")) {
            if (val == "J" || val == "E") df.coverRegion = val;
        } else if (key == QStringLiteral("ceprefix")) {
            df.cePrefix = val;
        } else if (key == QStringLiteral("path")) {
            df.profilePath = val.isEmpty() ? QString() : parentDirPosix(val);
        } else if (key == QStringLiteral("name")) {
            df.name = val;
        } else if (key == QStringLiteral("icon")) {
            if (val.isEmpty()) {
                df.iconPath.clear();
                df.iconFilename.clear();
            } else {
                df.iconFilename = val.section(QLatin1Char('/'), -1);
                df.iconPath = parentDirPosix(parentDirPosix(val));
            }
        } else if (key == QStringLiteral("code")) {
            df.code = val;
        } else if (key == QStringLiteral("testid")) {
            df.testId = val.toInt();
        } else if (key == QStringLiteral("status")) {
            df.status = val;
        } else if (key == QStringLiteral("players")) {
            df.players = static_cast<uint8_t>(val.toUInt());
        } else if (key == QStringLiteral("simultaneous")) {
            df.simultaneous = (val.toInt() != 0);
        } else if (key == QStringLiteral("releasedate")) {
            df.releaseDate = val;
        } else if (key == QStringLiteral("savecount")) {
            df.saveCount = static_cast<uint8_t>(val.toUInt());
        } else if (key == QStringLiteral("sortrawtitle")) {
            df.sortName = val;
        } else if (key == QStringLiteral("sortrawpublisher")) {
            df.publisher = val;
        } else if (key == QStringLiteral("copyright")) {
            df.copyright = val;
        } else if (key == QStringLiteral("sortrawgenre")) {
            df.genre = val;
        } else if (key == QStringLiteral("index")) {
            df.index = val;
        } else if (key == QStringLiteral("demo_time")) {
            df.demoTime = val;
        } else if (key == QStringLiteral("country")) {
            df.country = val;
        } else if (key == QStringLiteral("regiontag")) {
            df.regionTag = val;
        }
    }

    df.description = descLines.join(QLatin1Char('\n')).trimmed();
    return df;
}

DesktopFile DesktopFile::loadFromFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Cannot open desktop file: " + path.toStdString());
    }
    return parse(QString::fromUtf8(f.readAll()));
}

QString DesktopFile::serialize(bool snesExtraFields, bool omitProfilePathCode) const {
    QString out;
    out += QStringLiteral("[Desktop Entry]\n");
    out += QStringLiteral("Type=%1\n").arg(type);
    out += QStringLiteral("Exec=%1\n").arg(exec);
    out += QStringLiteral("Path=%1%2\n").arg(profilePath, omitProfilePathCode ? QString() : (QLatin1Char('/') + code));
    out += QStringLiteral("Name=%1\n").arg(name.isEmpty() ? code : name);
    if (!coverRegion.isEmpty()) out += QStringLiteral("X-CloverKit-CoverRegion=%1\n").arg(coverRegion);
    out += QStringLiteral("CePrefix=%1\n").arg(cePrefix);
    out += QStringLiteral("Icon=%1/%2/%3\n").arg(iconPath, code, iconFilename);
    out += QStringLiteral("\n");

    out += QStringLiteral("[X-CLOVER Game]\n");
    out += QStringLiteral("Code=%1\n").arg(code);
    out += QStringLiteral("TestID=%1\n").arg(testId);
    if (snesExtraFields) {
        out += QStringLiteral("Status=%1\n").arg(status);
    }
    out += QStringLiteral("ID=0\n");
    out += QStringLiteral("Players=%1\n").arg(players);
    out += QStringLiteral("Simultaneous=%1\n").arg(simultaneous ? 1 : 0);
    out += QStringLiteral("ReleaseDate=%1\n").arg(releaseDate);
    out += QStringLiteral("SaveCount=%1\n").arg(saveCount);
    out += QStringLiteral("SortRawTitle=%1\n").arg(sortName.isEmpty() ? name.toLower() : sortName);
    out += QStringLiteral("SortRawPublisher=%1\n").arg(publisher.toUpper());
    out += QStringLiteral("Copyright=%1\n").arg(copyright);
    if (snesExtraFields) {
        out += QStringLiteral("MyPlayDemoTime=45\n");
    }
    out += QStringLiteral("\n");

    out += QStringLiteral("[m2engage]\n");
    out += QStringLiteral("regionTag=%1\n").arg(regionTag);
    out += QStringLiteral("sortRawGenre=%1\n").arg(genre);
    out += QStringLiteral("index=%1\n").arg(index);
    out += QStringLiteral("demo_time=%1\n").arg(demoTime);
    out += QStringLiteral("country=%1\n").arg(country);
    out += QStringLiteral("\n");

    QString cleanDesc = description;
    cleanDesc.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    out += QStringLiteral("[Description]\nText = \n") + cleanDesc.trimmed();
    return out;
}

bool DesktopFile::saveToFile(const QString& path, bool snesExtraFields, bool omitProfilePathCode) const {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    QByteArray bytes = serialize(snesExtraFields, omitProfilePathCode).toUtf8();
    return f.write(bytes) == bytes.size();
}

QString DesktopFile::generateClvCode(uint32_t crc32, char prefix) {
    QString code = QStringLiteral("CLV-");
    code += QLatin1Char(prefix);
    code += QLatin1Char('-');
    code += QLatin1Char(static_cast<char>('A' + (crc32 % 26u)));
    code += QLatin1Char(static_cast<char>('A' + ((crc32 >> 5) % 26u)));
    code += QLatin1Char(static_cast<char>('A' + ((crc32 >> 10) % 26u)));
    code += QLatin1Char(static_cast<char>('A' + ((crc32 >> 15) % 26u)));
    code += QLatin1Char(static_cast<char>('A' + ((crc32 >> 20) % 26u)));
    return code;
}

uint32_t DesktopFile::computeCrc32(const uint8_t* data, size_t len) {
    static uint32_t table[256] = {};
    static bool initialized = false;
    if (!initialized) {
        constexpr uint32_t poly = 0xEDB88320u;
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int j = 0; j < 8; ++j) {
                c = (c & 1u) ? ((c >> 1) ^ poly) : (c >> 1);
            }
            table[i] = c;
        }
        initialized = true;
    }

    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc = (crc >> 8) ^ table[(crc ^ data[i]) & 0xFFu];
    }
    return ~crc;
}

uint32_t DesktopFile::computeCrc32(const QByteArray& data) {
    return computeCrc32(reinterpret_cast<const uint8_t*>(data.constData()), static_cast<size_t>(data.size()));
}

} // namespace hakchi::games
