#include "PortablePackage.h"
#include "UpdatePolicy.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSet>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>

namespace {
const QString marker = QStringLiteral("frame-portable.ini");
const QString manifest = QStringLiteral("frame-portable.files.json");

bool withinTree(const QDir &root, const QString &name)
{
    if (name.isEmpty() || !QDir::isRelativePath(name) || name.contains(QLatin1Char('\\'))
        || name.contains(QLatin1Char(':')) || QDir::cleanPath(name) != name) return false;
    QString path = root.absolutePath();
    for (const auto &part : name.split(QLatin1Char('/'))) {
        if (part.isEmpty() || part == "." || part == ".." || part.endsWith(QLatin1Char(' '))
            || part.endsWith(QLatin1Char('.'))) return false;
        path += QLatin1Char('/') + part;
        const QFileInfo item(path);
        if (item.isSymLink() || item.isJunction()) return false;
    }
    return true;
}

bool readManifest(const QDir &root, QStringList &names)
{
    if (!withinTree(root, manifest))
        return false;
    QFile file(root.filePath(manifest));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) return false;
    const auto list = QJsonDocument::fromJson(file.readAll()).array();
    QSet<QString> seen;
    for (const auto &item : list) {
        const QString name = item.toString();
        if (!withinTree(root, name) || seen.contains(name.toCaseFolded())) return false;
        seen.insert(name.toCaseFolded());
        names.append(name);
    }
    return names.contains(QStringLiteral("frame.exe")) && names.contains(QStringLiteral("frame-portable-update.exe")) && names.contains(manifest);
}

bool ensureParent(const QString &path)
{
    return QDir().mkpath(QFileInfo(path).absolutePath());
}
void retirePayload(const QDir &payload)
{
    // The manifest is written before copying the first payload file. This also
    // recovers space after a killed helper. Foreign files stay where they are.
    QStringList names;
    if (!readManifest(payload, names)) return;
    names.removeAll(manifest);
    QSet<QString> directories;
    bool cleared = true;
    for (const auto &name : names) {
        const auto path = payload.filePath(name);
        if (QFileInfo::exists(path) && !QFile::remove(path)) cleared = false;
        auto parent = QFileInfo(name).path();
        while (parent != "." && !parent.isEmpty()) {
            directories.insert(parent);
            parent = QFileInfo(parent).path();
        }
    }
    auto ordered = directories.values();
    std::sort(ordered.begin(), ordered.end(), [](const QString &a, const QString &b) {
        return a.size() > b.size();
    });
    for (const auto &directory : ordered) payload.rmdir(directory);
    if (cleared) {
        QFile::remove(payload.filePath(manifest));
        QDir().rmdir(payload.absolutePath());
    }
}
} // namespace

bool applyPortablePackage(const QString &source, const QString &destination, QString &error)
{
    error.clear();
    const QDir incoming(source), target(destination);
    const QFileInfo root(target.absolutePath());
    if (!root.isDir() || root.isSymLink() || root.isJunction() || target.isRoot()
        || !QFileInfo(target.filePath(QStringLiteral("frame.exe"))).isFile()) {
        error = QStringLiteral("Invalid portable installation folder."); return false;
    }
    QLockFile lock(target.filePath(QStringLiteral(".frame-portable-update.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) { error = QStringLiteral("Another portable update is active."); return false; }
    const QString current = FrameUpdate::portablePayloadForRoot(target.absolutePath());
    QStringList files;
    if (current.isEmpty() || !readManifest(incoming, files)) {
        error = QStringLiteral("The portable file manifest or current version is invalid."); return false;
    }
    const QDir versions(target.filePath(QStringLiteral("frame-versions")));
    const QString incomingPath = incoming.canonicalPath();
    if (incomingPath == versions.canonicalPath() || incomingPath.startsWith(versions.canonicalPath() + QLatin1Char('/'))) {
        error = QStringLiteral("The portable update must be extracted separately."); return false;
    }
    const QString id = QUuid::createUuid().toString(QUuid::Id128);
    const QDir staged(versions.filePath(id));
    if (!versions.mkdir(id)) {
        error = QStringLiteral("Cannot create the new portable version. Check available disk space."); return false;
    }
    if (!QFile::copy(incoming.filePath(manifest), staged.filePath(manifest))) {
        QDir().rmdir(staged.absolutePath());
        error = QStringLiteral("Cannot save the new portable manifest. Check available disk space."); return false;
    }
    for (const auto &name : files) {
        if (name == manifest) continue;
        const auto path = staged.filePath(name);
        if (!QFileInfo(incoming.filePath(name)).isFile() || !ensureParent(path)
            || !QFile::copy(incoming.filePath(name), path)) {
            error = QStringLiteral("Cannot stage %1. Check disk space and package contents.").arg(name);
            retirePayload(staged);
            return false;
        }
    }
    QSaveFile pointer(target.filePath(marker));
    const QByteArray bytes = id.toLatin1();
    if (!pointer.open(QIODevice::WriteOnly) || pointer.write(bytes) != bytes.size() || !pointer.commit()) {
        error = QStringLiteral("Cannot switch to the new portable version. The previous version is available.");
        retirePayload(staged);
        return false;
    }
    // Retire older and interrupted generations only after the switch. A
    // failed update leaves both the current and previous players available.
    static const QRegularExpression generation(QStringLiteral("^[0-9a-f]{32}$"));
    for (const auto &entry : versions.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (entry.fileName() != id && entry.absoluteFilePath() != current
            && !entry.isSymLink() && !entry.isJunction() && generation.match(entry.fileName()).hasMatch())
            retirePayload(QDir(entry.filePath()));
    }
    return true;
}
