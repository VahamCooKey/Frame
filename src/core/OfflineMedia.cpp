#include "core/OfflineMedia.h"

#include <QDir>
#include <QFile>
#include <QUrl>
#include <QVector>
#include <mpv/client.h>
#include <cerrno>
#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#ifdef Q_OS_MACOS
#include <sys/mount.h>
#include <mutex>
#endif
#endif

namespace {
QString pathFromInput(QString path)
{
    if (path.isEmpty() || path.contains(QChar::Null)) return {};
    const QUrl url(path);
    const bool drive = path.size() >= 3 && path.at(0).isLetter() && path.at(1) == u':'
        && (path.at(2) == u'/' || path.at(2) == u'\\');
    if (!drive && !url.scheme().isEmpty()) {
        if (!url.isValid() || !url.isLocalFile() || !url.authority().isEmpty()
            || url.hasQuery() || url.hasFragment()) return {};
        path = url.toLocalFile();
    }
    path = QDir::fromNativeSeparators(path);
    if (path.isEmpty() || path.startsWith(QStringLiteral("//")) || path.startsWith(QStringLiteral("\\\\"))
        || path.contains(QChar::Null)) return {};
    // A relative path resolves in the caller's working directory.
    if (QDir::isRelativePath(path)) path = QDir::currentPath() + u'/' + path;
    return path;
}

#ifndef Q_OS_WIN
struct Mount {
    QByteArray path;
    bool local;
};

#ifdef Q_OS_LINUX
QByteArray mountPath(QByteArray path)
{
    // /proc/self/mountinfo escapes these bytes in its pathname fields.
    return path.replace("\\040", " ").replace("\\011", "\t").replace("\\012", "\n").replace("\\134", "\\");
}
#endif

QVector<Mount> readMounts()
{
    QVector<Mount> mounts;
#ifdef Q_OS_LINUX
    QFile file(QStringLiteral("/proc/self/mountinfo"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    // Reading the kernel's table does not stat or wake automounted volumes.
    const auto lines = file.readAll().split('\n');
    for (const QByteArray &line : lines) {
        const auto fields = line.split(' ');
        const auto split = fields.indexOf("-");
        if (split < 6 || split + 2 >= fields.size()) continue;
        const QByteArray &type = fields.at(split + 1);
        const QByteArray &source = fields.at(split + 2);
        // Network, automount and unknown userspace filesystems fail closed.
        const bool local = source.startsWith("/dev/") || type == "tmpfs" || type == "ramfs"
            || type == "overlay" || type == "rootfs" || type == "zfs";
        mounts.append({mountPath(fields.at(4)), local && type != "autofs"});
    }
#elif defined(Q_OS_MACOS)
    // getmntinfo returns process-owned storage; copy while holding the lock.
    static std::mutex mountTableMutex;
    std::lock_guard guard(mountTableMutex);
    struct statfs *list = nullptr;
    const int n = getmntinfo(&list, MNT_NOWAIT);
    for (int i = 0; i < n; ++i) {
        mounts.append({QByteArray(list[i].f_mntonname),
                       (list[i].f_flags & MNT_LOCAL) != 0 && QByteArray(list[i].f_fstypename) != "autofs"});
    }
#endif
    return mounts;
}

bool onLocalMount(const QByteArray &path, const QVector<Mount> &mounts)
{
    qsizetype longest = -1;
    bool allowed = false;
    for (const Mount &mount : mounts) {
        if (mount.path.size() >= longest && path.startsWith(mount.path)
            && (mount.path == "/" || path.size() == mount.path.size() || path.at(mount.path.size()) == '/')) {
            allowed = mount.local;
            longest = mount.path.size();
        }
    }
    return allowed;
}
#endif
}

QString OfflineMedia::localPath(const QString &input)
{
    const QString path = pathFromInput(input);
    if (path.isEmpty()) return {};
#ifdef Q_OS_WIN
    if (path.size() < 3 || !path.at(0).isLetter() || path.at(1) != u':' || path.at(2) != u'/'
        || path.mid(2).contains(u':')) return {};
    const QString root = path.left(3);
    const UINT type = GetDriveTypeW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(root).utf16()));
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_CDROM && type != DRIVE_RAMDISK)
        return {};
    QString current = root;
    // Check each component before inspecting children. A junction, remote
    // symlink or cloud placeholder may otherwise redirect the metadata probe.
    for (const QString &part : path.mid(3).split(u'/', Qt::SkipEmptyParts)) {
        if (part == QStringLiteral(".")) continue;
        if (part == QStringLiteral("..")) { current = QDir::cleanPath(current + QStringLiteral("/..")); continue; }
        if (!current.endsWith(u'/')) current += u'/';
        current += part;
        const DWORD attrs = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(current).utf16()));
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            const DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) return {};
        } else if (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE
                            | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) {
            return {};
        }
    }
    return current;
#else
    const auto mounts = readMounts();
    QString current = QStringLiteral("/");
    if (!onLocalMount("/", mounts)) return {};
    QStringList remaining = path.split(u'/', Qt::SkipEmptyParts);
    int links = 0;
    while (!remaining.isEmpty()) {
        const QString part = remaining.takeFirst();
        if (part == QStringLiteral(".")) continue;
        if (part == QStringLiteral("..")) { current = QDir::cleanPath(current + QStringLiteral("/..")); continue; }
        const QString next = QDir(current).filePath(part);
        const QByteArray name = QFile::encodeName(next);
        if (!onLocalMount(name, mounts)) return {};
        struct stat info{};
        if (::lstat(name.constData(), &info) != 0) {
            if (errno != ENOENT) return {};
        } else if (S_ISLNK(info.st_mode)) {
            if (++links > 40) return {};
            QByteArray target(4096, '\0');
            const ssize_t size = ::readlink(name.constData(), target.data(), target.size());
            if (size <= 0 || size >= target.size()) return {};
            target.resize(size);
            if (target.startsWith("//")) return {};
            if (target.startsWith('/')) current = QStringLiteral("/");
            remaining = QFile::decodeName(target).split(u'/', Qt::SkipEmptyParts) + remaining;
            continue;
#if defined(Q_OS_MACOS) && defined(SF_DATALESS)
        } else if (info.st_flags & SF_DATALESS) {
            return {};
#endif
        } else if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) {
            return {};
        }
        current = next;
    }
    return current;
#endif
}

bool OfflineMedia::restrictDecoder(mpv_handle *handle, bool fileLocal)
{
    // access-references controls mpv's own demuxers and lavf's nested I/O
    // callback. Restrict FFmpeg protocols too. Automatic companion scans
    // would open sibling symlinks without our mount/placeholder checks.
    const std::pair<const char *, const char *> options[] = {
        {"access-references", "no"}, {"demuxer-lavf-o", "protocol_whitelist=file"},
        {"sub-auto", "no"}, {"audio-file-auto", "no"}, {"cover-art-auto", "no"},
        {"ordered-chapters", "no"},
    };
    for (const auto &[key, value] : options) {
        const QByteArray name = fileLocal ? QByteArray("file-local-options/") + key : QByteArray(key);
        const int result = fileLocal ? mpv_set_property_string(handle, name.constData(), value)
                                     : mpv_set_option_string(handle, name.constData(), value);
        if (result < 0) return false;
    }
    return true;
}
