#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QUrl>
#include <optional>

class QSettings;

namespace FrameUpdate {
bool validPreferences(const QString &mode, const QString &frequency);
bool writePreferences(QSettings &settings, const QString &mode, const QString &frequency);

struct Asset {
    qint64 id = 0;
    QString name;
    qint64 size = 0;
    QByteArray sha256;
    QUrl url;
};

struct Release {
    qint64 id = 0;
    QString version;
    std::optional<Asset> asset;
};

QString platformPackage();
QString portablePayloadForRoot(const QString &root);
QString portableRootForExecutable(const QString &applicationDir);
QString packageName(const QString &format, const QString &version);
std::optional<Release> parseRelease(const QJsonObject &object, const QString &format);
QJsonObject encodeRelease(const Release &release);
bool newer(const QString &candidate, const QString &installed);
bool allowAssetRedirect(const QUrl &url, const Asset &asset);
QDateTime nextCheck(const QDateTime &lastSuccess, const QString &frequency);
QString eligibleOffer(const QJsonObject &state, const Release &release, const QString &currentVersion,
                      const QString &mode, const QString &session, bool ready, const QDateTime &now);
QString assetKey(const Asset &asset);

} // namespace FrameUpdate
