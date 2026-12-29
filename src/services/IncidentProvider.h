#pragma once

#include "IncidentTimeline.h"

#include <QDateTime>
#include <QObject>
#include <atomic>
#include <memory>
#include <optional>

namespace Incidents {
struct Boot {
    int index;
    QString id;
    QDateTime end;
};
} // namespace Incidents

class IncidentProvider : public QObject {
    Q_OBJECT
  public:
    explicit IncidentProvider(QObject* parent = nullptr, int timeoutMs = 10000);
    ~IncidentProvider() override;
    bool busy() const;
    void listBoots();
    // An empty ID selects the current boot. Both endpoint seconds are included.
    void read(const QString& bootId, const QDateTime& since, const QDateTime& until);
    void cancel();

  signals:
    void bootsReady(const QVector<Incidents::Boot>& boots, const QString& warning);
    void timelineReady(const Incidents::Timeline& timeline, const QString& warning);

  private:
    struct Request {
        bool list;
        QString id;
        QDateTime since, until;
    };
    void submit(const Request& request);
    const int m_timeoutMs;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    std::optional<Request> m_pending;
};
