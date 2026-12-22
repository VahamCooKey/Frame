#include "ReleaseChecker.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QTimeZone>
#include <algorithm>
#include <utility>

#ifdef Q_OS_MACOS
#include <sys/xattr.h>
#endif

using namespace FrameUpdate;

namespace {
const QUrl repository(QStringLiteral("https://github.com/VahamCooKey/Frame"));
const QUrl metadataUrl(QStringLiteral("https://api.github.com/repos/VahamCooKey/Frame/releases/latest"));
constexpr qint64 day = 86400;
constexpr qint64 metadataLimit = 1024 * 1024;

#ifdef Q_OS_WIN
const QString extractionMarker = QStringLiteral(".frame-update-extraction");
void retirePortableExtractions(const QString &root)
{
    const QDir cache(root);
    const auto threshold = QDateTime::currentDateTimeUtc().addDays(-1);
    for (const auto &entry : cache.entryInfoList({QStringLiteral("extract-??????")}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (entry.isJunction() || entry.isSymLink() || entry.canonicalPath() != cache.canonicalPath()) continue;
        const QFileInfo marker(QDir(entry.filePath()).filePath(extractionMarker));
        if (!marker.isFile() || marker.isSymLink() || marker.lastModified() >= threshold) continue;
        QFile ownership(marker.filePath());
        if (!ownership.open(QIODevice::ReadOnly) || ownership.read(64) != "Frame portable update extraction") continue;
        ownership.close();
        QDir(entry.filePath()).removeRecursively();
    }
}
#endif

ReleaseChecker::Environment productionEnvironment()
{
    QSettings prefs(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("Frame"), QStringLiteral("Frame"));
    ReleaseChecker::Environment env{prefs.fileName(), QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
            + QStringLiteral("/updates/v1"), platformPackage(), nullptr, QDateTime::currentDateTimeUtc};
#ifdef Q_OS_LINUX
    env.installerDefaultsFile = QStringLiteral("/etc/frame/update-defaults.ini");
#elif defined(Q_OS_MACOS)
    env.installerDefaultsFile = QStringLiteral("/Library/Preferences/com.vahamcookey.frame.updates.ini");
#endif
    return env;
}

std::optional<QJsonObject> readState(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (!QFileInfo::exists(path)) return QJsonObject{};
        return std::nullopt;
    }
    if (file.size() > metadataLimit) return QJsonObject{};
    const auto bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) return std::nullopt;
    return QJsonDocument::fromJson(bytes).object();
}

bool writeState(const QString &path, const QJsonObject &state)
{
    const QByteArray bytes = QJsonDocument(state).toJson(QJsonDocument::Compact);
    // Windows readers can briefly deny rename. Keep the transaction lock
    // across a bounded retry so two windows cannot both claim a reminder.
#ifdef Q_OS_WIN
    constexpr int retryDelaysMs[] = {0, 4, 12, 24};
#else
    constexpr int retryDelaysMs[] = {0};
#endif
    for (int delay : retryDelaysMs) {
        if (delay) QThread::msleep(delay);
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
        if (file.commit()) return true;
        if (file.error() != QFileDevice::RenameError && file.error() != QFileDevice::PermissionsError) return false;
    }
    return false;
}

qint64 rateLimitDeadline(QNetworkReply *reply, qint64 now)
{
    bool ok = false;
    const QByteArray retry = reply->rawHeader("Retry-After");
    const qint64 seconds = retry.toLongLong(&ok);
    if (ok && seconds > 0) return now + std::min(seconds, day * 7);
    const auto date = QDateTime::fromString(QString::fromLatin1(retry), Qt::RFC2822Date);
    if (date.isValid() && date.toSecsSinceEpoch() > now) return date.toSecsSinceEpoch();
    if (reply->rawHeader("X-RateLimit-Remaining") == "0") {
        const auto reset = reply->rawHeader("X-RateLimit-Reset").toLongLong();
        if (reset > now) return reset;
    }
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 429 ? now + 60 : 0;
}

// Downloads go through the platform's usual trust checks when explicitly opened.
bool recordDownloadOrigin(const QString &path, const QUrl &source)
{
#ifdef Q_OS_WIN
    QFile zone(path + QStringLiteral(":Zone.Identifier"));
    const QByteArray data = "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=" + source.toEncoded() + "\r\n";
    return zone.open(QIODevice::WriteOnly | QIODevice::Truncate) && zone.write(data) == data.size()
        && zone.flush();
#elif defined(Q_OS_MACOS)
    const QByteArray quarantine = "0081;" + QByteArray::number(QDateTime::currentSecsSinceEpoch(), 16)
        + ";Frame;";
    return setxattr(QFile::encodeName(path).constData(), "com.apple.quarantine", quarantine.constData(),
                    quarantine.size(), 0, 0) == 0;
#else
    Q_UNUSED(path);
    Q_UNUSED(source);
    return true;
#endif
}
} // namespace

ReleaseChecker::ReleaseChecker(QString currentVersion, QObject *parent)
    : ReleaseChecker(std::move(currentVersion), productionEnvironment(), parent) {}

ReleaseChecker::ReleaseChecker(QString currentVersion, Environment environment, QObject *parent)
    : QObject(parent), m_currentVersion(std::move(currentVersion)), m_env(std::move(environment)),
      m_network(m_env.network)
{
    if (!m_env.clock) m_env.clock = QDateTime::currentDateTimeUtc;
    m_env.updateDirectory = QDir(m_env.updateDirectory).filePath(m_env.format);
    m_wake.setSingleShot(true);
    m_reload.setSingleShot(true);
    m_reload.setInterval(30);
    connect(&m_wake, &QTimer::timeout, this, &ReleaseChecker::tick);
    connect(&m_reload, &QTimer::timeout, this, [this] { refresh(); schedule(); });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_reload.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_reload.start(); });
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive) schedule();
        });
    }
    refresh();
}

ReleaseChecker::~ReleaseChecker()
{
    if (m_verifier) { m_verifier->requestInterruption(); m_verifier->wait(); }
    clearJob();
}

qint64 ReleaseChecker::now() const { return m_env.clock().toSecsSinceEpoch(); }
QString ReleaseChecker::statePath() const { return m_env.updateDirectory + QStringLiteral("/state.json"); }

QString ReleaseChecker::packagePath(const Asset &asset) const
{
    return m_env.updateDirectory + QStringLiteral("/packages/") + assetKey(asset)
        + QLatin1Char('/') + asset.name;
}

bool ReleaseChecker::staged(const QJsonObject &state, const Asset &asset) const
{
    if (state.value("stagedKey").toString() != assetKey(asset)) return false;
    const QFileInfo file(packagePath(asset));
    return file.isFile() && !file.isSymLink() && file.size() == asset.size;
}

QString ReleaseChecker::latestVersion() const { return m_release ? m_release->version : QString(); }
QString ReleaseChecker::packageKey() const { return m_release && m_release->asset ? assetKey(*m_release->asset) : QString(); }
bool ReleaseChecker::updateAvailable() const { return m_release && newer(m_release->version, m_currentVersion) && m_release->asset.has_value(); }
bool ReleaseChecker::readyToInstall() const { return updateAvailable() && staged(m_state, *m_release->asset); }
bool ReleaseChecker::packageUnavailable() const { return m_release && newer(m_release->version, m_currentVersion) && !m_release->asset; }
bool ReleaseChecker::installLaunchFailed() const
{
    return readyToInstall() && !m_launchFailedKey.isEmpty() && m_launchFailedKey == packageKey();
}
bool ReleaseChecker::checking() const { return m_job == Job::Metadata; }
bool ReleaseChecker::downloading() const { return m_job == Job::Package; }
double ReleaseChecker::downloadProgress() const { return downloading() && m_asset ? double(m_received) / double(m_asset->size) : -1; }

void ReleaseChecker::setStatus(const QString &message)
{
    m_status = message;
    emit statusChanged();
}

void ReleaseChecker::syncPreferences()
{
    QSettings prefs(m_env.settingsFile, QSettings::IniFormat);
    prefs.sync();
    QString defaultMode = QStringLiteral("automatic"), defaultFrequency = QStringLiteral("daily");
    if (!m_env.installerDefaultsFile.isEmpty()) {
        const QSettings installed(m_env.installerDefaultsFile, QSettings::IniFormat);
        defaultMode = installed.value("updates/mode", defaultMode).toString();
        defaultFrequency = installed.value("updates/frequency", defaultFrequency).toString();
        if (installed.status() != QSettings::NoError) defaultMode = QStringLiteral("offline");
    }
    QString mode = prefs.value("settings/updates/mode", defaultMode).toString();
    if (prefs.status() != QSettings::NoError || (mode != "notify" && mode != "automatic")) mode = "offline";
    QString frequency = prefs.value("settings/updates/frequency", defaultFrequency).toString();
    if (frequency != "weekly" && frequency != "monthly") frequency = "daily";
    const QString off = prefs.value("settings/updates/lastOffMode", mode).toString() == "offline" ? "offline" : "notify";
    if (mode == m_mode && frequency == m_frequency && off == m_lastOffMode) return;
    m_mode = mode;
    m_frequency = frequency;
    m_lastOffMode = off;
    if (m_mode == "offline" || (downloading() && !m_manual && m_mode != "automatic")) {
        clearJob();
        if (m_mode == "offline" && m_network) m_network->clearConnectionCache();
        m_status.clear();
        emit statusChanged();
    }
    emit modeChanged();
    if (m_mode == "offline") {
        // A cancelled install can release a held video synchronously. Apply
        // the new media policy in every modeChanged listener first.
        cancelInstall();
        m_waiting = Action::None;
    }
}

void ReleaseChecker::refresh()
{
    syncPreferences();
    const QString prefsDir = QFileInfo(m_env.settingsFile).absolutePath();
    if (!m_env.installerDefaultsFile.isEmpty()) {
        const auto directory = QFileInfo(m_env.installerDefaultsFile).absolutePath();
        if (QDir(directory).exists() && !m_watcher.directories().contains(directory))
            m_watcher.addPath(directory);
    }
    for (const auto &directory : {prefsDir, m_env.updateDirectory}) {
        if (QDir().mkpath(directory) && !m_watcher.directories().contains(directory))
            m_watcher.addPath(directory);
    }
    // Settings can also be edited in place. On Windows the directory watch
    // catches our atomic state replacements without opening the destination
    // during rename.
    QStringList watchedFiles{m_env.settingsFile};
#ifndef Q_OS_WIN
    watchedFiles.append(statePath());
#endif
    for (const auto &path : watchedFiles) {
        if (QFileInfo::exists(path) && !m_watcher.files().contains(path)) m_watcher.addPath(path);
    }
    const auto state = readState(statePath());
    if (state && *state != m_state) {
        m_state = *state;
        m_release = parseRelease(m_state.value("release").toObject(), m_env.format);
        emit statusChanged();
    }
}

bool ReleaseChecker::online()
{
    syncPreferences();
    return !m_session.isEmpty() && m_mode != "offline";
}

bool ReleaseChecker::editState(const std::function<bool(QJsonObject &)> &change)
{
    // Keep the transient locks in their own subdirectory so a failed lease
    // does not wake all directory watchers just by creating its lockfile.
    const QString dir = m_env.updateDirectory + QStringLiteral("/locks");
    if (!QDir().mkpath(dir)) { m_localRetry = now() + 60; return false; }
    QLockFile lock(dir + QStringLiteral("/state.lock"));
    if (!lock.tryLock(150)) { m_localRetry = now() + 2; return false; }
    auto state = readState(statePath());
    if (!state) { m_localRetry = now() + 2; return false; }
    if (!change(*state)) return false;
    if (!writeState(statePath(), *state)) {
        m_localRetry = now() + 60;
        return false;
    }
    lock.unlock();
    refresh();
    return true;
}

void ReleaseChecker::configure(const QString &mode, const QString &frequency)
{
    if (!writePreferences(m_env.settingsFile, mode, frequency)) {
        setStatus(tr("Frame could not save the update preference."));
        return;
    }
    refresh();
    schedule();
}

void ReleaseChecker::startSession(const QString &sessionId)
{
    if (!m_session.isEmpty() || sessionId.isEmpty()) return;
    m_session = sessionId;
#ifdef Q_OS_WIN
    // A detached helper cannot remove its mapped executable and Qt DLLs on
    // Windows. Retire its private extraction on a later launch off the UI thread.
    if (isPortable()) QThreadPool::globalInstance()->start([root = m_env.updateDirectory] { retirePortableExtractions(root); });
#endif
    refresh();
    schedule();
}

qint64 ReleaseChecker::nextMetadataTime() const
{
    const qint64 checked = m_state.value("checked").toInteger();
    const qint64 due = checked > 0
        ? nextCheck(QDateTime::fromSecsSinceEpoch(checked, QTimeZone::UTC), m_frequency).toSecsSinceEpoch() : 0;
    return std::max({due, m_state.value("checkRetry").toInteger(), m_state.value("serverRetry").toInteger()});
}

bool ReleaseChecker::autoDownloadDue() const
{
    return m_mode == "automatic" && updateAvailable() && !readyToInstall()
        && m_state.value("cancelledKey").toString() != assetKey(*m_release->asset);
}

void ReleaseChecker::schedule()
{
    m_wake.stop();
    if (m_session.isEmpty() || m_mode == "offline" || m_installing || m_job != Job::Idle) return;
    qint64 due = nextMetadataTime();
    if (m_waiting != Action::None) due = now();
    if (autoDownloadDue())
        due = std::min(due, std::max(m_state.value("packageRetry").toInteger(), m_state.value("serverRetry").toInteger()));
    due = std::max(due, m_localRetry);
    // Re-evaluate the wall clock after system sleep and on long monthly waits.
    const qint64 seconds = std::clamp<qint64>(due - now(), 0, 3600);
    m_wake.start(int(seconds ? seconds * 1000 : 250));
}

void ReleaseChecker::tick()
{
    refresh();
    if (!online() || m_installing || m_job != Job::Idle) return;
    if (m_localRetry <= now() && m_waiting != Action::None) {
        const Action action = std::exchange(m_waiting, Action::None);
        emit statusChanged(); // downloadQueued / installing
        // The user consented to the package shown, not a release that a
        // concurrent metadata check may have discovered in the meantime.
        if (!updateAvailable() || assetKey(*m_release->asset) != m_waitingAsset) {
            setStatus(tr("The available update changed. Check Updates for the latest package."));
            if (action == Action::Install) emit installFinished(false, false);
            schedule();
        } else if (action == Action::Install) {
            if (!installNow(m_waitingAsset)) {
                emit installFinished(false, false);
                schedule();
            }
        } else {
            downloadNow(m_waitingAsset);
            schedule();
        }
        return;
    }
    if (m_localRetry <= now() && nextMetadataTime() <= now()) { checkRelease(false); return; }
    if (m_localRetry <= now() && autoDownloadDue() && m_state.value("packageRetry").toInteger() <= now()
        && m_state.value("serverRetry").toInteger() <= now()) { fetchPackage(false); return; }
    schedule();
}

bool ReleaseChecker::takeWorkLease()
{
    const QString dir = m_env.updateDirectory + QStringLiteral("/locks");
    if (QDir().mkpath(dir)) {
        auto lock = std::make_unique<QLockFile>(dir + QStringLiteral("/transfer.lock"));
        lock->setStaleLockTime(0);
        if (lock->tryLock()) { m_work = std::move(lock); return true; }
    }
    m_localRetry = now() + 30;
    setStatus(tr("Another Frame window is checking or downloading an update."));
    schedule();
    return false;
}

void ReleaseChecker::waitForTransfer(Action action)
{
    m_waiting = action;
    m_waitingAsset = assetKey(*m_release->asset);
    m_localRetry = m_job == Job::Idle ? now() + 1 : 0;
    setStatus(tr("Waiting for the current update operation to finish…"));
    schedule();
}

void ReleaseChecker::check() { checkRelease(true); }

void ReleaseChecker::checkRelease(bool manual)
{
    refresh();
    if (!online() || m_installing || m_job != Job::Idle) return;
    // A manual check is the way back to "Install now" after a launch failure.
    if (manual) m_launchFailedKey.clear();
    if (m_state.value("serverRetry").toInteger() > now()) {
        if (manual) setStatus(tr("GitHub asked Frame to wait before checking again."));
        schedule();
        return;
    }
    if (!takeWorkLease()) return;
    refresh();
    if (!online() || (!manual && nextMetadataTime() > now())) { clearJob(); schedule(); return; }
    m_job = Job::Metadata;
    m_manual = manual;
    m_wake.stop();
    setStatus(tr("Checking GitHub Releases…"));
    request(metadataUrl);
}

void ReleaseChecker::downloadNow(const QString &expectedPackage) { fetchPackage(true, expectedPackage); }

void ReleaseChecker::fetchPackage(bool manual, const QString &expectedPackage)
{
    refresh();
    if (!online() || m_installing || !updateAvailable()) return;
    if (!expectedPackage.isEmpty() && packageKey() != expectedPackage) return;
    if (readyToInstall()) { setStatus(tr("The update is ready to install.")); return; }
    if (m_job != Job::Idle) {
        if (manual && checking()) waitForTransfer(Action::Download);
        return;
    }
    if (m_state.value("serverRetry").toInteger() > now()) {
        setStatus(tr("GitHub asked Frame to wait before downloading.")); schedule(); return;
    }
    if (!takeWorkLease()) {
        if (manual) waitForTransfer(Action::Download);
        return;
    }
    refresh();
    if (!online() || !updateAvailable() || readyToInstall()
        || (!expectedPackage.isEmpty() && packageKey() != expectedPackage)
        || (!manual && (!autoDownloadDue() || m_state.value("packageRetry").toInteger() > now()))) {
        clearJob(); schedule(); return;
    }
    m_job = Job::Package;
    m_manual = manual;
    m_asset = m_release->asset;
    const QString path = packagePath(*m_asset);
    m_wake.stop();
    m_file = std::make_unique<QSaveFile>(path);
    m_hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !m_file->open(QIODevice::WriteOnly)) {
        fail(tr("Frame could not create the update file. Check available disk space and permissions.")); return;
    }
    setStatus(tr("Downloading Frame %1…").arg(m_release->version));
    request(m_asset->url);
}

void ReleaseChecker::request(const QUrl &url)
{
    if (!online() || m_job == Job::Idle) { clearJob(); schedule(); return; }
    if (!m_network) m_network = new QNetworkAccessManager(this);
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Frame/%1").arg(m_currentVersion));
    req.setRawHeader("Accept", checking() ? "application/vnd.github+json" : "application/octet-stream");
    req.setTransferTimeout(checking() ? 10000 : 30000);
    if (checking() && m_state.contains("etag") && m_release)
        req.setRawHeader("If-None-Match", m_state.value("etag").toString().toLatin1());
    m_reply = m_network->get(req);
    m_reply->setReadBufferSize(256 * 1024);
    connect(m_reply, &QIODevice::readyRead, this, &ReleaseChecker::readReply);
    connect(m_reply, &QNetworkReply::finished, this, &ReleaseChecker::finishReply);
}

void ReleaseChecker::readReply()
{
    if (!m_reply) return;
    if (m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
        m_reply->readAll(); // Keep an error or redirect body from filling the bounded read buffer.
        return;
    }
    auto *reply = m_reply;
    while (m_reply == reply && reply->bytesAvailable() > 0) {
        const QByteArray bytes = m_reply->read(128 * 1024);
        if (bytes.isEmpty()) break;
        if (checking()) {
            if (m_metadata.size() + bytes.size() > metadataLimit) {
                fail(tr("GitHub returned too much release information.")); return;
            }
            m_metadata += bytes;
        } else if (downloading()) {
            m_received += bytes.size();
            if (m_received > m_asset->size || m_file->write(bytes) != bytes.size()) {
                fail(tr("The update exceeded its expected size or could not be saved.")); return;
            }
            m_hash->addData(bytes);
            const int percent = int(m_received * 100 / m_asset->size);
            if (percent != m_percent) { m_percent = percent; emit statusChanged(); }
        }
    }
}

void ReleaseChecker::finishReply()
{
    if (!online() || !m_reply) { clearJob(); schedule(); return; }
    auto *reply = m_reply;
    readReply();
    if (m_reply != reply) return;
    const int code = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (downloading() && (code == 301 || code == 302 || code == 303 || code == 307 || code == 308)) {
        const QUrl target = m_reply->url().resolved(m_reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
        if (++m_redirects > 5 || !allowAssetRedirect(target, *m_asset)) {
            fail(tr("GitHub returned an unexpected download location.")); return;
        }
        m_reply->deleteLater(); m_reply = nullptr;
        request(target);
        return;
    }
    if ((code != 200 && !(checking() && code == 304)) || m_reply->error() != QNetworkReply::NoError) {
        const qint64 retry = rateLimitDeadline(m_reply, now());
        if (code == 404) {
            // A withdrawn release or asset invalidates any cached offer.
            const bool noRelease = checking();
            const auto prior = m_release;
            editState([&](QJsonObject &s) {
                s.remove("release"); s.remove("etag"); s.remove("stagedKey");
                if (noRelease) {
                    s["checked"] = now();
                    s.remove("checkRetry");
                } else {
                    s.remove("checked"); s["checkRetry"] = now() + 900;
                }
                return true;
            });
            if (prior && prior->asset) QFile::remove(packagePath(*prior->asset));
            if (noRelease) {
                clearJob(); setStatus(tr("A public release is currently unavailable.")); schedule(); return;
            }
        }
        fail(retry ? tr("GitHub is limiting update requests. Frame will retry later.")
             : tr("The GitHub update request failed. You can try again in Settings."), retry);
        return;
    }
    if (checking()) finishMetadata(); else finishPackage();
}

void ReleaseChecker::finishMetadata()
{
    const bool unchanged = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 304;
    const auto result = unchanged ? m_release : parseRelease(QJsonDocument::fromJson(m_metadata).object(), m_env.format);
    if (!result) { fail(tr("GitHub returned an unreadable stable release.")); return; }
    const auto previous = m_release;
    const auto etag = QString::fromLatin1(m_reply->rawHeader("ETag"));
    const bool saved = editState([&](QJsonObject &s) {
        const auto next = encodeRelease(*result);
        if (s.value("release").toObject() != next) {
            s["foundSession"] = m_session;
            s.remove("stagedKey");
            s.remove("stageSession");
            s.remove("packageRetry");
            s.remove("cancelledKey");
            if (!previous || result->version != previous->version) {
                s.remove("snooze"); s.remove("offerSession"); s.remove("silentVersion");
            }
        }
        s["release"] = next;
        if (!etag.isEmpty() || !unchanged) s["etag"] = etag;
        s["checked"] = now();
        s.remove("checkRetry"); s.remove("serverRetry");
        return true;
    });
    if (saved && previous && previous->asset
        && (!result->asset || assetKey(*previous->asset) != assetKey(*result->asset)))
        QFile::remove(packagePath(*previous->asset));
    clearJob();
    if (!saved) setStatus(tr("Could not save update information."));
    else if (!newer(result->version, m_currentVersion)) setStatus(tr("You have the latest version (%1).").arg(m_currentVersion));
    else if (!result->asset) setStatus(tr("Version %1 has no verified package for this installation.").arg(result->version));
    else if (readyToInstall()) setStatus(tr("Version %1 is ready to install.").arg(result->version));
    else setStatus(tr("Version %1 is available.").arg(result->version));
    schedule();
}

void ReleaseChecker::finishPackage()
{
    if (m_received != m_asset->size || m_hash->result().toHex() != m_asset->sha256) {
        fail(tr("The downloaded update did not match GitHub’s size and SHA-256. Please retry.")); return;
    }
    if (!m_file->commit()) { fail(tr("Could not finish saving the update.")); return; }
    const QString path = packagePath(*m_asset);
    if (!recordDownloadOrigin(path, m_asset->url)) {
        QFile::remove(path);
        fail(tr("Could not record the origin of the downloaded update.")); return;
    }
    const QString key = assetKey(*m_asset);
    const bool saved = editState([&](QJsonObject &s) {
        const auto release = parseRelease(s.value("release").toObject(), m_env.format);
        if (!release || !release->asset || assetKey(*release->asset) != key) return false;
        s["stagedKey"] = key;
        s["stageSession"] = m_session;
        s.remove("cancelledKey"); s.remove("packageRetry");
        return true;
    });
    clearJob();
    setStatus(saved ? tr("The update is ready to install.") : tr("Could not save the verified update state."));
    schedule();
}

void ReleaseChecker::clearJob()
{
    if (m_reply) {
        disconnect(m_reply, nullptr, this, nullptr);
        if (m_reply->isRunning()) m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    m_file.reset();
    m_hash.reset();
    m_asset.reset();
    if (!m_installing) m_work.reset();
    m_metadata.clear();
    m_job = Job::Idle;
    m_manual = false;
    m_received = 0;
    m_percent = -1;
    m_redirects = 0;
}

void ReleaseChecker::fail(const QString &message, qint64 retryAt)
{
    const bool metadata = checking();
    editState([&](QJsonObject &s) {
        s[metadata ? "checkRetry" : "packageRetry"] = now() + 15 * 60;
        if (retryAt > now()) s["serverRetry"] = retryAt;
        return true;
    });
    clearJob();
    setStatus(message);
    schedule();
}

void ReleaseChecker::cancelDownload()
{
    if (!downloading() || !m_asset) return;
    const QString key = assetKey(*m_asset);
    editState([&](QJsonObject &s) { s["cancelledKey"] = key; return true; });
    clearJob();
    setStatus(tr("Update download cancelled."));
    schedule();
}

QString ReleaseChecker::considerOffer()
{
    if (!online()) return {};
    QString kind, version, key;
    const bool claimed = editState([&](QJsonObject &s) {
        const auto release = parseRelease(s.value("release").toObject(), m_env.format);
        if (!release || !release->asset) return false;
        kind = eligibleOffer(s, *release, m_currentVersion, m_mode, m_session, staged(s, *release->asset), m_env.clock());
        if (kind.isEmpty()) return false;
        version = release->version;
        key = assetKey(*release->asset);
        s["snooze"] = now() + day;
        s["offerSession"] = m_session;
        return true;
    });
    if (!claimed) return {};
    m_offeredVersion = version;
    m_offeredAsset = key;
    return kind;
}

void ReleaseChecker::markOffer(bool silent)
{
    if (m_offeredVersion.isEmpty()) return;
    editState([&](QJsonObject &s) {
        const auto release = parseRelease(s.value("release").toObject(), m_env.format);
        if (!release || !release->asset || release->version != m_offeredVersion
            || assetKey(*release->asset) != m_offeredAsset) return false;
        if (silent) s["silentVersion"] = m_offeredVersion;
        else s["snooze"] = now() + day;
        return true;
    });
    m_offeredVersion.clear();
    m_offeredAsset.clear();
}

void ReleaseChecker::remindLater() { markOffer(false); }
void ReleaseChecker::silenceVersion() { markOffer(true); }

void ReleaseChecker::openReleases()
{
    if (online()) QDesktopServices::openUrl(QUrl(repository.toString() + QStringLiteral("/releases/latest")));
}

void ReleaseChecker::openRepository()
{
    if (online()) QDesktopServices::openUrl(repository);
}

bool ReleaseChecker::installNow(const QString &expectedPackage)
{
    refresh();
    if (!online() || !readyToInstall() || m_installing) return false;
    if (!expectedPackage.isEmpty() && packageKey() != expectedPackage) {
        setStatus(tr("The available package changed. Check Updates for the latest download."));
        return false;
    }
    const auto blocked = m_installGuard ? m_installGuard() : QString();
    if (!blocked.isEmpty()) { setStatus(blocked); return false; }
    if (m_job != Job::Idle || !takeWorkLease()) {
        waitForTransfer(Action::Install);
        return true;
    }
    const auto asset = *m_release->asset;
    const QString file = packagePath(asset);
    auto verified = std::make_shared<bool>(false);
    m_installing = true;
    m_installCancelled = false;
    m_wake.stop();
    setStatus(tr("Verifying the saved update…"));
    m_verifier = QThread::create([file, asset, verified] {
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly) || input.size() != asset.size) return;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QByteArray chunk(256 * 1024, Qt::Uninitialized);
        while (!QThread::currentThread()->isInterruptionRequested()) {
            const qint64 count = input.read(chunk.data(), chunk.size());
            if (count < 0) return;
            if (!count) { *verified = hash.result().toHex() == asset.sha256; return; }
            hash.addData(QByteArrayView(chunk.constData(), count));
        }
    });
    m_verifier->setParent(this);
    connect(m_verifier, &QThread::finished, this, [this, verified, file, asset] {
        m_verifier->deleteLater();
        m_verifier = nullptr;
        refresh();
        if (!online() || m_installCancelled || !readyToInstall() || assetKey(*m_release->asset) != assetKey(asset)) {
            finishInstall(tr("Installation was cancelled.")); return;
        }
        if (!*verified) {
            QFile::remove(file);
            editState([](QJsonObject &s) { s.remove("stagedKey"); return true; });
            finishInstall(tr("The saved update changed. Download it again before installing.")); return;
        }
#ifdef Q_OS_WIN
        if (m_env.format == "win-portable") { installPortable(file, asset); return; }
#endif
        const auto blocked = prepareInstallLaunch();
        if (!blocked.isEmpty()) { finishInstall(blocked); return; }
        const QUrl localPackage = QUrl::fromLocalFile(file);
        const bool opened = m_env.launchLocalInstaller ? m_env.launchLocalInstaller(localPackage)
                                                       : QDesktopServices::openUrl(localPackage);
        m_launchFailedKey = opened ? QString() : assetKey(asset);
        finishInstall(opened ? tr("Opened the update in the system installer.")
                             : tr("Could not open the system installer. The verified package is still available."), opened);
    });
    m_verifier->start(QThread::LowPriority);
    return true;
}

QString ReleaseChecker::prepareInstallLaunch() const
{
    const auto blocked = m_installGuard ? m_installGuard() : QString();
    if (!blocked.isEmpty()) return blocked;
    return m_prepareHandoff ? m_prepareHandoff() : QString();
}

void ReleaseChecker::cancelInstall()
{
    m_installCancelled = true;
    if (m_verifier) m_verifier->requestInterruption();
    if (m_waiting == Action::Install) {
        m_waiting = Action::None;
        setStatus(tr("Installation was cancelled."));
        emit installFinished(false, false);
        schedule();
    }
}

void ReleaseChecker::finishInstall(const QString &message, bool launched)
{
    m_installing = false;
    m_work.reset();
    setStatus(message);
    emit installFinished(launched, launched && isPortable());
    schedule();
}

#ifdef Q_OS_WIN
void ReleaseChecker::installPortable(const QString &file, const Asset &asset)
{
    // Use the system extractor by absolute path. The source has already been
    // matched to this repo, package type, size, and GitHub release digest.
    const QString tar = QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/tar.exe"));
    if (!QFileInfo(tar).isFile()) {
        finishInstall(tr("The Windows archive tool is unavailable. The portable ZIP is still in the update cache."));
        return;
    }
    const auto stage = std::make_shared<QTemporaryDir>(m_env.updateDirectory + QStringLiteral("/extract-XXXXXX"));
    if (!stage->isValid()) { finishInstall(tr("Could not prepare the portable update folder.")); return; }
    auto *extract = new QProcess(this);
    m_installing = true;
    setStatus(tr("Preparing the portable update…"));
    connect(extract, &QProcess::errorOccurred, this, [this, extract](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        finishInstall(tr("Could not start the Windows archive tool."));
        extract->deleteLater();
    });
    connect(extract, &QProcess::finished, this, [this, extract, stage, asset](int code, QProcess::ExitStatus status) {
        extract->deleteLater();
        refresh();
        if (!online() || m_installCancelled || !readyToInstall() || assetKey(*m_release->asset) != assetKey(asset)) {
            finishInstall(tr("Installation was cancelled.")); return;
        }
        const QString payloadPath = portablePayloadForRoot(stage->path());
        const QDir payload(payloadPath);
        const QString helper = payload.filePath(QStringLiteral("frame-portable-update.exe"));
        if (code || status != QProcess::NormalExit || payloadPath.isEmpty() || !QFileInfo(helper).isFile()
            || !QFileInfo(payload.filePath(QStringLiteral("frame-portable.files.json"))).isFile()) {
            finishInstall(tr("The portable package could not be unpacked. The current copy is unchanged.")); return;
        }
        QFile marker(stage->filePath(extractionMarker));
        const QByteArray owner = "Frame portable update extraction";
        if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) || marker.write(owner) != owner.size() || !marker.flush()) {
            finishInstall(tr("Could not prepare the portable update folder.")); return;
        }
        marker.close();
        // Propagate download provenance to the executable that users open after
        // replacement. The helper keeps unrelated portable-folder files intact.
        if (!recordDownloadOrigin(payload.filePath(QStringLiteral("frame.exe")), asset.url)) {
            finishInstall(tr("Could not record the origin of the portable executable.")); return;
        }
        const auto blocked = prepareInstallLaunch();
        if (!blocked.isEmpty()) { finishInstall(blocked); return; }
        const auto target = portableRootForExecutable(QCoreApplication::applicationDirPath());
        const QStringList args{QString::number(QCoreApplication::applicationPid()), target};
        if (target.isEmpty() || !QProcess::startDetached(helper, args, payloadPath)) {
            finishInstall(tr("Could not start the portable update helper.")); return;
        }
        stage->setAutoRemove(false);
        finishInstall(tr("Restarting Frame to finish the portable update."), true);
        emit portableExitRequested();
    });
    extract->start(tar, {QStringLiteral("-xf"), file, QStringLiteral("-C"), stage->path()});
}
#endif
