#include "games/RomArchive.h"
#include "games/CoreRegistry.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <stdexcept>

namespace hakchi::games::archive {

QString sevenZipBinary() {
    for (const auto* name : {"7z", "7za", "7zz"}) {
        const auto path = QStandardPaths::findExecutable(QString::fromLatin1(name));
        if (!path.isEmpty()) return path;
    }
    return {};
}

void checkCancelled(const CancelCheck& cancel) {
    if (cancel && cancel()) throw std::runtime_error("Archive operation cancelled.");
}

namespace {
QByteArray run(const QString& program, const QStringList& args, const CancelCheck& cancel,
               const QString& directory = {}, const QString& output = {}) {
    checkCancelled(cancel);
    QProcess process;
    if (!directory.isEmpty()) process.setWorkingDirectory(directory);
    if (!output.isEmpty()) process.setStandardOutputFile(output);
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(program, args);
    if (!process.waitForStarted()) throw std::runtime_error("Could not start archive tool.");
    while (process.state() != QProcess::NotRunning) {
        if (cancel && cancel()) {
            process.terminate();
            if (!process.waitForFinished(500)) {
                process.kill();
                process.waitForFinished();
            }
            throw std::runtime_error("Archive operation cancelled.");
        }
        process.waitForFinished(100);
    }
    checkCancelled(cancel);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        throw std::runtime_error("Archive tool failed. Check the archive and available disk space.");
    }
    return output.isEmpty() ? process.readAllStandardOutput() : QByteArray{};
}

struct Member {
    QString path;
    qint64 size;
};

QVector<Member> listMembers(const QString& tool, const QString& source, const CancelCheck& cancel) {
    QVector<Member> members;
    if (tool.isEmpty()) {
        // Info-ZIP's long listing includes the Unix file type and uncompressed size.
        const auto listing = QString::fromUtf8(run("unzip", {"-Z", "-l", source}, cancel));
        static const QRegularExpression fileLine(
            R"(^[-?]\S+\s+\S+\s+\S+\s+(\d+)\s+\S+\s+\d+\s+\S+\s+\S+\s+\S+ (.+)$)");
        for (const auto& line : listing.split('\n')) {
            const auto match = fileLine.match(line);
            if (match.hasMatch()) members.append(Member{match.captured(2), match.captured(1).toLongLong()});
        }
        return members;
    }

    auto listing = QString::fromUtf8(run(tool, {"l", "-slt", "-ba", "-sccUTF-8", "--", source}, cancel));
    listing.replace("\r\n", "\n");
    static const QRegularExpression specialType(R"((?:^|\s)[ldbcps][rwxStTs-]{9})");
    for (const auto& block : listing.split("\n\n", Qt::SkipEmptyParts)) {
        Member member{{}, -1};
        bool skip = false;
        for (const auto& line : block.split('\n')) {
            if (line.startsWith("Path = ")) member.path = line.mid(7);
            if (line.startsWith("Size = ")) {
                bool ok = false;
                member.size = line.mid(7).toLongLong(&ok);
                if (!ok) skip = true;
            }
            if (line == "Folder = +" || line.startsWith("Symbolic Link = ")
                || line.startsWith("Hard Link = ") || line.startsWith("Attributes = D")
                || (line.startsWith("Attributes = ") && specialType.match(line).hasMatch())) skip = true;
        }
        if (!skip && member.size >= 0) members.append(member);
    }
    return members;
}
} // namespace

QStringList extract(const QString& source, const QString& tempRoot, const CancelCheck& cancel,
                    const QString& requiredName) {
    const auto tool = sevenZipBinary();
    if (tool.isEmpty() && !source.endsWith(".zip", Qt::CaseInsensitive))
        throw std::runtime_error("7z binary not found on system.");
    const QString absolute = QFileInfo(source).absoluteFilePath();
    const QString root = QDir(tempRoot).canonicalPath();
    if (root.isEmpty()) throw std::runtime_error("Invalid extraction directory.");
    QStringList files;
    QSet<QString> seen;
    for (const auto& member : listMembers(tool, absolute, cancel)) {
        checkCancelled(cancel);
        const QString name = QFileInfo(member.path).fileName();
        if (requiredName.isEmpty() ? !CoreRegistry::isSupportedExtension(QFileInfo(name).suffix().toLower())
                                   : name != requiredName) continue;
        if (member.path.startsWith('/') || member.path.contains('\\') || member.path.split('/').contains("..")
            || member.path.startsWith('@') || name.isEmpty() || name == "." || name == "..") continue;
        if (seen.contains(member.path) || (!requiredName.isEmpty() && !files.isEmpty()))
            throw std::runtime_error("Ambiguous ROM name in archive.");
        seen.insert(member.path);

        // The extractor only writes to stdout. Never let archive paths or links
        // choose a destination. Separate directories preserve duplicate basenames.
        const QString subdir = QDir(root).filePath(QString::number(files.size()));
        if (!QDir().mkdir(subdir)) throw std::runtime_error("Cannot create ROM staging directory.");
        const QString path = QDir(subdir).filePath(name);
        if (tool.isEmpty()) {
            QString literal = member.path;
            literal.replace("[", "[[]").replace("*", "[*]").replace("?", "[?]");
            // Info-ZIP still parses options after the archive name, even with --.
            // Escape the leading dash after quoting the member's own glob characters.
            if (literal.startsWith('-')) literal.replace(0, 1, "[-]");
            run("unzip", {"-p", absolute, literal}, cancel, subdir, path);
        } else {
            run(tool, {"x", "-so", "-spd", "-y", "--", absolute, member.path}, cancel, subdir, path);
        }
        const QFileInfo result(path);
        if (!result.isFile() || result.isSymLink() || !result.canonicalFilePath().startsWith(root + '/')
            || member.size == 0 || result.size() != member.size)
            throw std::runtime_error("Invalid or incomplete ROM extracted from archive.");
        files.append(path);
    }
    if (files.isEmpty()) throw std::runtime_error("No matching regular ROM file in archive.");
    return files;
}

void compress(const QString& source, const QString& output, const CancelCheck& cancel) {
    const auto tool = sevenZipBinary();
    if (tool.isEmpty()) throw std::runtime_error("7z binary not found on system.");
    const QFileInfo input(source);
    if (!input.isFile() || input.isSymLink() || input.fileName().startsWith('@'))
        throw std::runtime_error("Invalid ROM for compression.");
    run(tool, {"a", "-t7z", "-mx=9", "-spd", "--", QFileInfo(output).absoluteFilePath(), input.fileName()},
        cancel, input.absolutePath(), QProcess::nullDevice());
    const QFileInfo result(output);
    if (!result.isFile() || result.isSymLink() || result.size() <= 0)
        throw std::runtime_error("7z did not create an archive.");
    // Verify the staged archive before retiring the only uncompressed copy.
    run(tool, {"t", "--", result.absoluteFilePath()}, cancel, {}, QProcess::nullDevice());
}
} // namespace hakchi::games::archive
