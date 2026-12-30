#pragma once
#include "SyncEvidence.h"

#include <QDateTime>
#include <QObject>
#include <QStringList>
#include <memory>

namespace Sync {
inline constexpr int maxFolders = 32;
bool validFolderId(const QString& id);
bool validDeviceId(const QString& id);

struct SyncthingConfig {
    quint16 port = 0;
    QStringList folders;
    QString device;
};
struct RcloneConfig {
    quint16 port = 0;
};

enum class Read { Unconfigured, Locked, Pending, Fresh, Denied, Unavailable, Timeout, Redirect, TooLarge, Invalid, Missing, LocalPaused };

struct Sample {
    Source source;
    quint16 port = 0;
    QString folder, device;
    Read read = Read::Unconfigured;
    QDateTime measuredAt;
    Evidence evidence;

    bool stale() const { return read != Read::Fresh && measuredAt.isValid(); }
    QString id() const;
};
class Feed;
} // namespace Sync

class SyncProvider : public QObject {
    Q_OBJECT
  public:
    explicit SyncProvider(QObject* parent = nullptr);
    ~SyncProvider() override;
    Sync::SyncthingConfig syncthing() const { return m_syncthing; }
    Sync::RcloneConfig rclone() const { return m_rclone; }
    bool configureSyncthing(const Sync::SyncthingConfig& config, const QByteArray& key);
    bool configureRclone(const Sync::RcloneConfig& config, const QByteArray& user, const QByteArray& password);
    void forgetSyncthing();
    void forgetRclone();
    void setEnabled(bool enabled);
    void refresh();
    bool busy() const;
    QList<Sync::Sample> samples() const;

  signals:
    void changed();

  private:
    Sync::SyncthingConfig m_syncthing;
    Sync::RcloneConfig m_rclone;
    std::unique_ptr<Sync::Feed> m_local, m_rc;
    bool m_enabled = true;
    void resetSyncthing(const QByteArray& key = {});
    void resetRclone(const QByteArray& authorization = {});
};
