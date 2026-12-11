#include "LocalFilePicker.h"
#include "OfflineMedia.h"

#include <QDir>
#include <QFileInfo>
#include <QPromise>
#include <QThreadPool>
#include <algorithm>
#include <filesystem>

namespace {
QVariantMap listPath(QString input, const QPromise<QVariantMap> &job)
{
    if (input.isEmpty()) {
        input = OfflineMedia::localPath(QDir::homePath());
        if (input.isEmpty()) input = QDir::rootPath();
    }
    const QString path = OfflineMedia::localPath(input);
    const QVariantMap unavailable{{"error", QObject::tr("Choose a file or folder stored on this device.")}};
    if (path.isEmpty()) return unavailable;
    const QFileInfo info(path);
    if (info.isFile()) return {{"file", path}};
    if (!info.isDir()) return unavailable;

    // Enumerate names before asking for attributes. Following a directory
    // entry to decide its type would already touch a mounted share or link.
    std::error_code error;
    std::filesystem::directory_iterator it(info.filesystemFilePath(), error), end;
    QVariantList entries;
    while (!error && it != end && !job.isCanceled()) {
        const QFileInfo entry(it->path());
        const QString resolved = OfflineMedia::localPath(entry.filePath());
        if (!resolved.isEmpty()) {
            const QFileInfo local(resolved);
            if (local.isDir() || local.isFile())
                entries.append(QVariantMap{{"name", entry.fileName()}, {"path", resolved}, {"folder", local.isDir()}});
        }
        it.increment(error);
    }
    if (error) return {{"error", QObject::tr("This folder could not be read.")}};
    if (job.isCanceled()) return {};
    std::sort(entries.begin(), entries.end(), [](const QVariant &a, const QVariant &b) {
        const auto left = a.toMap(), right = b.toMap();
        if (left.value("folder") != right.value("folder")) return left.value("folder").toBool();
        return QString::localeAwareCompare(left.value("name").toString(), right.value("name").toString()) < 0;
    });
    return {{"directory", path}, {"parent", info.dir().absolutePath()}, {"entries", entries}};
}
}

void LocalFilePicker::browse(const QString &input)
{
    cancel();
    auto *watcher = new QFutureWatcher<QVariantMap>(this);
    m_pending = watcher;
    connect(watcher, &QFutureWatcher<QVariantMap>::finished, this, [this, watcher] {
        if (m_pending == watcher) {
            m_pending = nullptr;
            if (!watcher->isCanceled()) emit result(watcher->result());
        }
        watcher->deleteLater();
    });
    QPromise<QVariantMap> job;
    watcher->setFuture(job.future());
    QThreadPool::globalInstance()->start([input, job = std::move(job)]() mutable {
        job.start();
        if (!job.isCanceled()) job.addResult(listPath(input, job));
        job.finish();
    });
}

void LocalFilePicker::cancel()
{
    if (m_pending) m_pending->cancel();
    m_pending = nullptr;
}
