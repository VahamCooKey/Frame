#include "UpdatePolicy.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QThread>
#include <QVersionNumber>

namespace FrameUpdate {
bool validPreferences(const QString &mode, const QString &frequency)
{
    return (mode == "automatic" || mode == "notify" || mode == "offline" || mode == "keep")
        && (frequency == "daily" || frequency == "weekly" || frequency == "monthly" || frequency == "keep");
}

bool writePreferences(const QString &settingsFile, const QString &mode, const QString &frequency)
{
    if (!validPreferences(mode, frequency)) return false;
    // A Windows reader can temporarily prevent QSettings from replacing the
    // INI file. Each attempt needs a fresh instance because status() retains
    // the first error even if a later sync succeeds.
#ifdef Q_OS_WIN
    constexpr int delaysMs[] = {0, 10, 25, 50, 100};
#else
    constexpr int delaysMs[] = {0};
#endif
    for (int delay : delaysMs) {
        if (delay) QThread::msleep(delay);
        QSettings settings(settingsFile, QSettings::IniFormat);
        if (mode != "keep") {
            settings.setValue("settings/updates/mode", mode);
            if (mode != "automatic") settings.setValue("settings/updates/lastOffMode", mode);
        }
        if (frequency != "keep") settings.setValue("settings/updates/frequency", frequency);
        settings.sync();
        if (settings.status() == QSettings::NoError) return true;
        if (settings.status() != QSettings::AccessError) return false;
    }
    return false;
}

namespace {
bool validVersion(const QString &version)
{
    static const QRegularExpression pattern(QStringLiteral(R"(^(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})$)"));
    return pattern.match(version).hasMatch();
}
}

QString portablePayloadForRoot(const QString &root)
{
    const QDir directory(root);
    const QFileInfo pointer(directory.filePath(QStringLiteral("frame-portable.ini")));
    QFile file(pointer.filePath());
    if (pointer.isSymLink() || !file.open(QIODevice::ReadOnly) || file.size() != 32) return {};
    const QString generation = QString::fromLatin1(file.readAll());
    static const QRegularExpression id(QStringLiteral("^[0-9a-f]{32}$"));
    if (!id.match(generation).hasMatch()) return {};
    const QFileInfo versions(directory.filePath(QStringLiteral("frame-versions")));
    const QFileInfo payload(QDir(versions.filePath()).filePath(generation));
    const QFileInfo executable(QDir(payload.filePath()).filePath(QStringLiteral("frame.exe")));
    if (versions.isSymLink() || versions.isJunction() || payload.isSymLink() || payload.isJunction()
        || !executable.isFile() || executable.isSymLink()) return {};
    return payload.absoluteFilePath();
}

QString portableRootForExecutable(const QString &applicationDir)
{
    QDir payload(applicationDir);
    static const QRegularExpression id(QStringLiteral("^[0-9a-f]{32}$"));
    if (!id.match(payload.dirName()).hasMatch() || !payload.cdUp()
        || payload.dirName() != QStringLiteral("frame-versions") || !payload.cdUp()
        || portablePayloadForRoot(payload.absolutePath()).isEmpty()) return {};
    return payload.absolutePath();
}

QString platformPackage()
{
    const QString architecture = QSysInfo::buildCpuArchitecture();
#if defined(Q_OS_WIN)
    if (architecture == QStringLiteral("x86_64")) {
        const bool portable = !portableRootForExecutable(QCoreApplication::applicationDirPath()).isEmpty();
        return portable ? QStringLiteral("win-portable") : QStringLiteral("win-setup");
    }
#elif defined(Q_OS_MACOS)
    if (architecture == QStringLiteral("arm64"))
        return QStringLiteral("mac-arm64");
#elif defined(Q_OS_LINUX)
    if (architecture == QStringLiteral("x86_64") && QSysInfo::productType() == QStringLiteral("ubuntu")
        && QVersionNumber::fromString(QSysInfo::productVersion()) >= QVersionNumber(26, 4))
        return QStringLiteral("ubuntu-amd64");
#endif
    return QStringLiteral("unsupported");
}

QString packageName(const QString &format, const QString &version)
{
    if (!validVersion(version)) return {};
    if (format == QStringLiteral("win-setup")) return QStringLiteral("Frame-Setup-%1.exe").arg(version);
    if (format == QStringLiteral("win-portable")) return QStringLiteral("Frame-%1-win-x64.zip").arg(version);
    if (format == QStringLiteral("mac-arm64")) return QStringLiteral("Frame-%1-macOS-arm64.pkg").arg(version);
    if (format == QStringLiteral("ubuntu-amd64")) return QStringLiteral("frame_%1_amd64.deb").arg(version);
    return {};
}

std::optional<Release> parseRelease(const QJsonObject &object, const QString &format)
{
    if (object.value("draft").toBool(true) || object.value("prerelease").toBool(true))
        return {};
    const QString tag = object.value("tag_name").toString();
    const QString version = tag.mid(1);
    const qint64 releaseId = object.value("id").toInteger();
    if (!tag.startsWith(QLatin1Char('v')) || !validVersion(version) || releaseId <= 0
        || !object.value("assets").isArray()) return {};
    Release release{releaseId, version, {}};
    const QString filename = packageName(format, version);
    if (filename.isEmpty()) return release;
    const QUrl expected(QStringLiteral("https://github.com/VahamCooKey/Frame/releases/download/%1/%2")
                        .arg(tag, filename));
    static const QRegularExpression hashPattern(QStringLiteral("^sha256:([a-fA-F0-9]{64})$"));
    for (const auto &value : object.value("assets").toArray()) {
        const auto item = value.toObject();
        if (item.value("name").toString() != filename) continue;
        const auto hash = hashPattern.match(item.value("digest").toString());
        const QUrl url(item.value("browser_download_url").toString(), QUrl::StrictMode);
        const qint64 id = item.value("id").toInteger();
        const qint64 size = item.value("size").toInteger();
        if (id <= 0 || size <= 0 || size > (qint64(2) << 30) || url != expected || !hash.hasMatch()
            || item.value("state").toString() != QStringLiteral("uploaded")) continue;
        release.asset = Asset{id, filename, size, hash.captured(1).toLatin1().toLower(), url};
        break;
    }
    return release;
}

QJsonObject encodeRelease(const Release &release)
{
    QJsonArray assets;
    if (release.asset) {
        const auto &asset = *release.asset;
        assets.append(QJsonObject{{"id", asset.id}, {"name", asset.name}, {"size", asset.size},
            {"digest", QStringLiteral("sha256:") + QString::fromLatin1(asset.sha256)},
            {"browser_download_url", asset.url.toString()}, {"state", QStringLiteral("uploaded")}});
    }
    return {{"id", release.id}, {"tag_name", QStringLiteral("v") + release.version},
            {"prerelease", false}, {"draft", false}, {"assets", assets}};
}

QString assetKey(const Asset &asset)
{
    return QString::number(asset.id) + QLatin1Char('-') + QString::fromLatin1(asset.sha256);
}

bool newer(const QString &candidate, const QString &installed)
{
    return validVersion(candidate) && validVersion(installed)
        && QVersionNumber::fromString(candidate) > QVersionNumber::fromString(installed);
}

bool allowAssetRedirect(const QUrl &url, const Asset &asset)
{
    if (!url.isValid() || url.scheme() != QStringLiteral("https") || !url.userInfo().isEmpty()
        || url.port(443) != 443 || url.hasFragment()) return false;
    return url == asset.url || url.host() == QStringLiteral("release-assets.githubusercontent.com")
        || url.host() == QStringLiteral("objects.githubusercontent.com")
        || url.host() == QStringLiteral("github-releases.githubusercontent.com");
}

QDateTime nextCheck(const QDateTime &lastSuccess, const QString &frequency)
{
    if (!lastSuccess.isValid()) return {};
    const QDateTime last = lastSuccess.toUTC();
    if (frequency == QStringLiteral("monthly")) return last.addMonths(1);
    return last.addDays(frequency == QStringLiteral("weekly") ? 7 : 1);
}

QString eligibleOffer(const QJsonObject &state, const Release &release, const QString &currentVersion,
                      const QString &mode, const QString &session, bool ready, const QDateTime &now)
{
    if (session.isEmpty() || mode == QStringLiteral("offline") || !release.asset
        || !newer(release.version, currentVersion) || state.value("snooze").toInteger() > now.toSecsSinceEpoch())
        return {};
    if (mode == QStringLiteral("notify") && state.value("silentVersion").toString() == release.version)
        return {};
    if (ready) {
        if (state.value("stageSession").toString() == session) return {};
        // Automatic installation is only offered on a fresh viewing session.
        if (mode == QStringLiteral("automatic") && state.value("offerSession").toString() == session)
            return {};
        return QStringLiteral("install");
    }
    if (mode == QStringLiteral("notify") && state.value("foundSession").toString() != session)
        return QStringLiteral("download");
    return {};
}

} // namespace FrameUpdate
