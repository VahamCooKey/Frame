#include "UpdateHandoff.h"

#include "ReleaseChecker.h"
#include "SingleInstance.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QLockFile>
#include <QSettings>
#include <QStandardPaths>
#include <QVersionNumber>
#include <QUuid>
#include <utility>

namespace {
QString handoffKey()
{
    QString executable = QCoreApplication::applicationFilePath();
#ifdef Q_OS_WIN
    const auto root = FrameUpdate::portableRootForExecutable(QCoreApplication::applicationDirPath());
    if (!root.isEmpty()) executable = QDir(root).filePath(QStringLiteral("frame.exe"));
    executable = QDir::cleanPath(executable).toCaseFolded();
#endif
    const auto path = executable.toUtf8();
    return QStringLiteral("update-handoff/") + QString::fromLatin1(
        QCryptographicHash::hash(path, QCryptographicHash::Sha256).toHex());
}

QString originLockPath(const QSettings &settings, const QString &ticket)
{
    return settings.fileName() + QStringLiteral(".update-origin-") + ticket + QStringLiteral(".lock");
}

// Only reconstruct player requests. Options such as selftest, or arbitrary
// future command-line actions, must never be loaded from the preferences.
bool isMediaRequest(const QStringList &args)
{
    const auto separator = args.indexOf(QStringLiteral("--"));
    if (separator < 0 || separator + 1 >= args.size()) return false;
    for (qsizetype i = 0; i < separator; ++i) {
        const auto &arg = args[i];
        if (arg == "--start" || arg == "--start-frame") {
            if (++i >= separator) return false;
        } else if (arg != "--resume" && arg != "--paused" && arg != "--no-enqueue"
                   && arg != "--new-window") {
            return false;
        }
    }
    return true;
}
}

UpdateHandoff::UpdateHandoff(ReleaseChecker &checker, SingleInstance &windows)
    : m_checker(checker), m_windows(windows)
{
    m_checker.setInstallGuard([&checker, &windows] {
        if (windows.hasOtherMedia())
            return tr("Finish playback in the other Frame window before installing.");
        if (checker.isPortable() && windows.hasOtherWindows())
            return tr("Close the other Frame windows before updating this portable copy.");
        return QString();
    });
    m_checker.setPrepareHandoff([this] { return saveForRestart(); });
    connect(&m_checker, &ReleaseChecker::installFinished, this, [this](bool launched, bool) {
        if (!launched && !m_ticket.isEmpty()) {
            QSettings settings(QSettings::IniFormat, QSettings::UserScope, "Frame", "Frame");
            QLockFile lock(settings.fileName() + ".update-handoff.lock");
            const auto key = handoffKey();
            if (lock.tryLock(100) && settings.value(key + "/ticket").toString() == m_ticket) {
                settings.remove(key);
                settings.sync();
            }
            m_origin.reset();
        }
        m_request.clear();
        m_ticket.clear();
    });
}

UpdateHandoff::~UpdateHandoff() { m_checker.setPrepareHandoff({}); }

QString UpdateHandoff::install(const QStringList &pendingArguments, const QString &expectedPackage)
{
    if (m_checker.mode() == "offline") return tr("Frame is fully offline.");
    // Refusals also go to the checker's status: the HUD can sit under the
    // About panel, and Settings → Updates shows the status as well.
    const auto refuse = [this](const QString &problem) { m_checker.report(problem); return problem; };
    if (m_windows.hasOtherMedia()) return refuse(tr("Finish playback in the other Frame window before installing."));
    // Already preparing: the status shows that progress; keep it.
    if (m_checker.installing()) return tr("Frame is already preparing the installer.");
    if (!m_checker.readyToInstall()) return refuse(tr("The update is not ready to install."));
    m_request = pendingArguments;
    if (m_checker.installNow(expectedPackage)) return {};
    m_request.clear();
    return m_checker.status().isEmpty() ? tr("The installer could not be opened.") : m_checker.status();
}

QString UpdateHandoff::saveForRestart()
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope, "Frame", "Frame");
    QLockFile handoff(settings.fileName() + ".update-handoff.lock");
    if (!handoff.tryLock(100)) return tr("Another Frame window is preparing the update.");
    const auto key = handoffKey();
    const bool portable = m_checker.isPortable();
    QString ticket;
    std::unique_ptr<QLockFile> origin;
    if (isMediaRequest(m_request)) {
        ticket = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!portable) {
            origin = std::make_unique<QLockFile>(originLockPath(settings, ticket));
            origin->setStaleLockTime(0);
            if (!origin->tryLock()) return tr("Could not track the system installer handoff.");
        }
    }
    settings.remove(key);
    if (!ticket.isEmpty()) {
        const auto now = QDateTime::currentDateTimeUtc();
        settings.setValue(key + "/ticket", ticket);
        settings.setValue(key + "/arguments", m_request);
        settings.setValue(key + "/target", m_checker.latestVersion());
        settings.setValue(key + "/portable", portable);
        // Native installers don't report cancellation through the system's
        // open-file API. Bound the time they can leave a restart request.
        settings.setValue(key + "/expires", portable ? now.addDays(2) : now.addSecs(3600));
    }
    settings.sync();
    if (settings.status() != QSettings::NoError)
        return tr("Could not save the video to reopen after installation.");
    m_ticket = ticket;
    m_origin = std::move(origin);
    return {};
}

QStringList UpdateHandoff::recover(const QStringList &arguments)
{
    if (arguments.isEmpty() || QStandardPaths::isTestModeEnabled()) return arguments;
    const bool portableRestart = arguments.size() == 2 && arguments[1] == "--resume-update-open";
    const auto launch = portableRestart ? arguments.mid(0, 1) : arguments;
    QSettings settings(QSettings::IniFormat, QSettings::UserScope, "Frame", "Frame");
    const auto key = handoffKey();
    if (!settings.contains(key + "/arguments")) return launch;
    QLockFile consume(settings.fileName() + ".update-handoff.lock");
    if (!consume.tryLock(100)) return launch;
    settings.sync();
    const auto pending = settings.value(key + "/arguments").toStringList();
    const auto target = QVersionNumber::fromString(settings.value(key + "/target").toString());
    const auto expires = settings.value(key + "/expires").toDateTime();
    const auto running = QVersionNumber::fromString(QCoreApplication::applicationVersion());
    const bool valid = !target.isNull() && expires > QDateTime::currentDateTimeUtc() && isMediaRequest(pending);
    const bool portable = settings.value(key + "/portable").toBool();
    if (valid && launch.size() == 1 && !portableRestart && running < target) {
        if (portable) return launch;
        // A second window can start while the first is waiting for the system
        // installer. A cold launch of the old version abandons that request.
        const auto ticket = settings.value(key + "/ticket").toString();
        const auto owner = QUuid::fromString(ticket);
        if (!owner.isNull() && owner.toString(QUuid::WithoutBraces) == ticket) {
            QLockFile origin(originLockPath(settings, ticket));
            origin.setStaleLockTime(0);
            if (!origin.tryLock() && origin.error() == QLockFile::LockFailedError) return launch;
        }
    }
    settings.remove(key);
    settings.sync();
    // An explicit file selection at restart takes precedence over saved media.
    return valid && launch.size() == 1 && settings.status() == QSettings::NoError
        && (running == target || (portable && portableRestart))
        ? launch + pending : launch;
}
