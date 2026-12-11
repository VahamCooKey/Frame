#pragma once

#include <QObject>
#include <QStringList>
#include <memory>

class QLockFile;
class ReleaseChecker;
class SingleInstance;

class UpdateHandoff final : public QObject {
    Q_OBJECT
public:
    UpdateHandoff(ReleaseChecker &checker, SingleInstance &windows);
    ~UpdateHandoff() override;
    // A nonempty result is the reason the installer could not be opened.
    Q_INVOKABLE QString install(const QStringList &pendingArguments, const QString &expectedPackage = {});
    static QStringList recover(const QStringList &arguments);

private:
    QString saveForRestart();
    ReleaseChecker &m_checker;
    SingleInstance &m_windows;
    QStringList m_request;
    QString m_ticket;
    std::unique_ptr<QLockFile> m_origin;
};
