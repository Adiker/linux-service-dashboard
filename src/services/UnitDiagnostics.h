#pragma once

#include <QDBusConnection>
#include <QMap>
#include <QTimer>
#include <QVariant>

// One live inspection. Destroying the request disconnects all outstanding replies.
class UnitDiagnostics final : public QObject {
    Q_OBJECT
  public:
    UnitDiagnostics(QDBusConnection bus, QString name, QObject* parent);

  signals:
    void ready(const QString& report);

  private:
    struct Node {
        QVariantMap fields;
        QString error;
        QString value(const QString& key) const { return fields.value(key, QStringLiteral("—")).toString(); }
    };
    void resolve(const QString& name);
    void readFields(const QString& name, const QString& path);
    void completeNode(const QString& name);
    void finish(bool timedOut = false);
    QString report() const;
    QDBusConnection m_bus;
    const QString m_root;
    QMap<QString, Node> m_nodes;
    QMap<QString, QStringList> m_edges;
    QTimer m_deadline;
    int m_remaining = 0;
    bool m_done = false;
    bool m_truncated = false;
};
