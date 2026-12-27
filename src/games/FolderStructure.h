#pragma once

#include "core/ConsoleTypes.h"

#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace hakchi::games {

struct FolderNode {
    QString name;
    QString iconPath; // Optional local PNG/image path for custom folder art
    QStringList gameCodes;
    QVector<FolderNode> subfolders;

    QJsonObject toJson() const;
    static FolderNode fromJson(const QJsonObject& obj);
    void collectCodes(QSet<QString>& out) const;
};

class FolderStructure {
public:
    bool enabled = false;
    FolderNode root{QStringLiteral("Home"), {}, {}, {}};

    static QString pathForLibrary(const QString& libraryDir, core::ConsoleType type);

    bool load(const QString& jsonPath);
    bool save(const QString& jsonPath) const;

    QSet<QString> allAssignedCodes() const;
};

} // namespace hakchi::games
