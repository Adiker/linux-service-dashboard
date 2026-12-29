#include "SyncProvider.h"

#include "SyncRequest.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <algorithm>
#include <utility>

namespace Sync {
bool validFolderId(const QString& id) {
    static const QRegularExpression folder(R"(\A[A-Za-z0-9._-]{1,64}\z)");
    return folder.match(id).hasMatch();
}
bool validDeviceId(const QString& id) {
    static const QRegularExpression device(R"(\A[A-Z2-7]{7}(?:-[A-Z2-7]{7}){7}\z)");
    return device.match(id).hasMatch();
}

namespace {
constexpr int minIntervalMs = 10000;
constexpr int cycleBudgetMs = 8000;
constexpr int requestBudgetMs = 2000;

bool valid(const SyncthingConfig& config) {
    if (!config.port || config.folders.isEmpty() || config.folders.size() > maxFolders ||
        (!config.device.isEmpty() && !validDeviceId(config.device)))
        return false;
    QSet<QString> seen;
    for (const auto& id : config.folders) {
        if (!validFolderId(id) || seen.contains(id))
            return false;
        seen.insert(id);
    }
    return true;
}

bool credential(const QByteArray& data, qsizetype limit) {
    return !data.isEmpty() && data.size() <= limit &&
           std::none_of(data.cbegin(), data.cend(), [](unsigned char ch) { return ch < 32 || ch == 127; });
}

quint16 portNumber(const QVariant& value) {
    const auto port = value.toUInt();
    return port <= 65535 ? quint16(port) : 0;
}

} // namespace

QString Sample::id() const {
    const auto key = QString::number(port) + "/" + folder + "/" + device;
    const auto hash = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex();
    const auto kind = source == Source::Local ? "local" : source == Source::Peer ? "peer" : source == Source::Transfers ? "stats" : "jobs";
    return QStringLiteral("sync:%1:%2").arg(kind, QString::fromLatin1(hash));
}

// One lifetime per configured endpoint. Replacing it drops both the transport and
// the pending batch, so even queued Qt callbacks cannot cross profile boundaries.
class Feed final : public QObject {
  public:
    Feed(SyncProvider* owner, QList<Sample> samples, const QByteArray& secret)
        : m_owner(owner), m_samples(std::move(samples)), m_secret(secret) {
        for (auto& sample : m_samples)
            if (sample.port)
                sample.read = secret.isEmpty() ? Read::Locked : Read::Pending;
    }

    const QList<Sample>& samples() const { return m_samples; }
    bool busy() const { return !m_batch.isEmpty(); }
    void refresh() {
        if (m_secret.isEmpty() || busy() || (m_lastStart.isValid() && m_lastStart.elapsed() < minIntervalMs))
            return;
        m_lastStart.start();
        m_batch = m_samples;
        m_index = 0;
        next();
    }

  private:
    SyncProvider* m_owner;
    QList<Sample> m_samples, m_batch;
    QByteArray m_secret;
    QElapsedTimer m_lastStart;
    qsizetype m_index = 0;

    void next(bool checkPaused = false) {
        const auto remaining = cycleBudgetMs - m_lastStart.elapsed();
        if (m_index == m_batch.size() || remaining <= 0) {
            finish(Read::Timeout);
            return;
        }
        request(this, m_batch.at(m_index), m_secret, checkPaused, qMin(requestBudgetMs, int(remaining)),
                [this, checkPaused](const Response& reply) { completed(checkPaused, reply); });
    }
    void completed(bool checkPaused, const Response& reply) {
        const auto status = reply.status;
        if (status == 401 || status == 403) {
            // Re-entry is required for the entire endpoint. Nothing else
            // in this batch will be refreshed until credentials change.
            m_secret.clear();
            m_index = 0;
            finish(Read::Denied);
            return;
        }
        if (status >= 300 && status < 400) {
            finish(Read::Redirect);
            return;
        }
        if (!status && reply.result == Read::Unavailable) {
            finish(Read::Unavailable);
            return;
        }
        auto& sample = m_batch[m_index];
        std::optional<Evidence> evidence;
        auto issue = reply.result;
        if (issue == Read::Fresh) {
            // A blank state also occurs during startup. Only this specific local
            // completion response distinguishes a paused folder on Syncthing 1.29.
            if (checkPaused && status == 404 && reply.body.trimmed() == "folder is paused")
                evidence = Evidence{State::Paused};
            else if (status == 404)
                issue = Read::Missing;
            else if (status != 200)
                issue = Read::Unavailable;
            else if (checkPaused) {
                // Even a well-formed local completion cannot establish the folder state.
                if (parse(Source::Peer, reply.body))
                    evidence = Evidence{};
                else
                    issue = Read::Invalid;
            } else {
                evidence = parse(sample.source, reply.body, reply.jobId);
                if (evidence && evidence->checkPaused) {
                    next(true);
                    return;
                }
                if (!evidence)
                    issue = Read::Invalid;
            }
        }
        sample.read = issue;
        if (evidence) {
            sample.evidence = *evidence;
            sample.evidence.checkPaused = checkPaused;
            sample.measuredAt = QDateTime::currentDateTime();
        }
        ++m_index;
        if (sample.source == Source::Local && evidence && evidence->state == State::Paused && m_index < m_batch.size() &&
            m_batch.at(m_index).source == Source::Peer)
            m_batch[m_index++].read = Read::LocalPaused;
        next();
    }
    void finish(Read remaining) {
        while (m_index < m_batch.size())
            m_batch[m_index++].read = remaining;
        m_samples = std::exchange(m_batch, {});
        QMetaObject::invokeMethod(this, [this]() { emit m_owner->changed(); }, Qt::QueuedConnection);
    }
};
} // namespace Sync

using namespace Sync;

SyncProvider::SyncProvider(QObject* parent) : QObject(parent) {
    QSettings settings;
    const SyncthingConfig saved{portNumber(settings.value("sync/syncthing/port")), settings.value("sync/syncthing/folders").toStringList(),
                                settings.value("sync/syncthing/device").toString()};
    if (valid(saved))
        m_syncthing = saved;
    m_rclone.port = portNumber(settings.value("sync/rclone/port"));
    resetSyncthing();
    resetRclone();
}
SyncProvider::~SyncProvider() = default;

bool SyncProvider::configureSyncthing(const SyncthingConfig& config, const QByteArray& key) {
    if (!m_enabled || !valid(config) || !credential(key, 256) ||
        std::any_of(key.cbegin(), key.cend(), [](unsigned char ch) { return ch <= 32 || ch > 126; }))
        return false;
    m_syncthing = config;
    QSettings settings;
    settings.setValue("sync/syncthing/port", config.port);
    settings.setValue("sync/syncthing/folders", config.folders);
    settings.setValue("sync/syncthing/device", config.device);
    resetSyncthing(key);
    emit changed();
    return true;
}
bool SyncProvider::configureRclone(const RcloneConfig& config, const QByteArray& user, const QByteArray& password) {
    if (!m_enabled || !config.port || !credential(user, 128) || user.contains(':') || !credential(password, 512))
        return false;
    m_rclone = config;
    QSettings().setValue("sync/rclone/port", config.port);
    resetRclone("Basic " + (user + ":" + password).toBase64());
    emit changed();
    return true;
}
void SyncProvider::forgetSyncthing() {
    QSettings().remove("sync/syncthing");
    m_syncthing = {};
    resetSyncthing();
    emit changed();
}
void SyncProvider::forgetRclone() {
    QSettings().remove("sync/rclone");
    m_rclone = {};
    resetRclone();
    emit changed();
}
void SyncProvider::resetSyncthing(const QByteArray& key) {
    QList<Sample> samples;
    for (const auto& folder : m_syncthing.folders) {
        samples.append({Source::Local, m_syncthing.port, folder});
        if (!m_syncthing.device.isEmpty())
            samples.append({Source::Peer, m_syncthing.port, folder, m_syncthing.device});
    }
    if (samples.isEmpty())
        samples.append(Sample{Source::Local});
    m_local = std::make_unique<Feed>(this, samples, key);
    m_local->refresh();
}
void SyncProvider::resetRclone(const QByteArray& authorization) {
    QList<Sample> samples{{Source::Transfers, m_rclone.port}};
    if (m_rclone.port)
        samples.append(Sample{Source::Jobs, m_rclone.port});
    m_rc = std::make_unique<Feed>(this, samples, authorization);
    m_rc->refresh();
}
void SyncProvider::setEnabled(bool enabled) {
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    if (!enabled) {
        resetSyncthing();
        resetRclone();
    }
    emit changed();
}
void SyncProvider::refresh() {
    if (!m_enabled)
        return;
    m_local->refresh();
    m_rc->refresh();
}
bool SyncProvider::busy() const {
    return m_local->busy() || m_rc->busy();
}
QList<Sample> SyncProvider::samples() const {
    return m_enabled ? m_local->samples() + m_rc->samples() : QList<Sample>{};
}
