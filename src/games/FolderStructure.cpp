#include "games/FolderStructure.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

namespace hakchi::games {

QJsonObject FolderNode::toJson() const {
    QJsonObject obj;
    obj.insert(QStringLiteral("name"), name);
    if (!iconPath.isEmpty()) {
        obj.insert(QStringLiteral("iconPath"), iconPath);
    }
    QJsonArray codes;
    for (const QString& c : gameCodes) {
        codes.append(c);
    }
    obj.insert(QStringLiteral("gameCodes"), codes);

    QJsonArray subs;
    for (const auto& sub : subfolders) {
        subs.append(sub.toJson());
    }
    obj.insert(QStringLiteral("subfolders"), subs);
    return obj;
}

FolderNode FolderNode::fromJson(const QJsonObject& obj) {
    FolderNode node;
    node.name = obj.value(QStringLiteral("name")).toString(QStringLiteral("Folder"));
    node.iconPath = obj.value(QStringLiteral("iconPath")).toString();
    for (const auto& v : obj.value(QStringLiteral("gameCodes")).toArray()) {
        const QString c = v.toString().trimmed();
        if (!c.isEmpty()) node.gameCodes.append(c);
    }
    for (const auto& v : obj.value(QStringLiteral("subfolders")).toArray()) {
        if (v.isObject()) {
            node.subfolders.push_back(FolderNode::fromJson(v.toObject()));
        }
    }
    return node;
}

void FolderNode::collectCodes(QSet<QString>& out) const {
    for (const QString& c : gameCodes) {
        out.insert(c);
    }
    for (const auto& sub : subfolders) {
        sub.collectCodes(out);
    }
}

QString FolderStructure::pathForLibrary(const QString& libraryDir, core::ConsoleType type) {
    const QString sysCode = core::consoleTypeToSystemCode(type);
    if (sysCode.isEmpty()) {
        return {};
    }
    return QDir(libraryDir).filePath(QStringLiteral("folders_%1.json").arg(sysCode));
}

bool FolderStructure::load(const QString& jsonPath) {
    QFile f(jsonPath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        enabled = false;
        root = FolderNode{QStringLiteral("Home"), {}, {}, {}};
        return false;
    }
    const auto doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return false;
    }
    const QJsonObject obj = doc.object();
    enabled = obj.value(QStringLiteral("enabled")).toBool(false);
    if (obj.value(QStringLiteral("root")).isObject()) {
        root = FolderNode::fromJson(obj.value(QStringLiteral("root")).toObject());
        if (root.name.isEmpty()) root.name = QStringLiteral("Home");
    } else {
        root = FolderNode{QStringLiteral("Home"), {}, {}, {}};
    }
    return true;
}

bool FolderStructure::save(const QString& jsonPath) const {
    if (jsonPath.isEmpty()) {
        return false;
    }
    QDir().mkpath(QFileInfo(jsonPath).absolutePath());
    QJsonObject obj;
    obj.insert(QStringLiteral("enabled"), enabled);
    obj.insert(QStringLiteral("root"), root.toJson());

    QSaveFile f(jsonPath);
    const auto data = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit();
}

QSet<QString> FolderStructure::allAssignedCodes() const {
    QSet<QString> out;
    root.collectCodes(out);
    return out;
}

} // namespace hakchi::games
