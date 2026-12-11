#pragma once

#include <QFutureWatcher>
#include <QVariantMap>

// The offline picker lists a single verified local directory. Shell pickers
// can enumerate network favourites or restore a previously visited share.
class LocalFilePicker final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    Q_INVOKABLE void browse(const QString &input);
    Q_INVOKABLE void cancel();
signals:
    void result(const QVariantMap &listing);
private:
    QFutureWatcher<QVariantMap> *m_pending = nullptr;
};
