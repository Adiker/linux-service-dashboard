#include "UnitDiagnostics.h"

#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDateTime>
#include <QRegularExpression>
#include <memory>

namespace {
constexpr int maxNeighbors = 16;
constexpr int callTimeout = 1500;
const QString destination = "org.freedesktop.systemd1";
const QStringList dependencies{"Requisite", "Requires", "BindsTo", "Conflicts", "PartOf", "Wants"};
const QStringList reverseRelations{"ConsistsOf", "BoundBy", "RequiredBy", "RequisiteOf", "ConflictedBy", "WantedBy"};
const QStringList triggers{"TriggeredBy", "Triggers"};
const QStringList ordering{"After", "Before"};
const QStringList relations = dependencies + reverseRelations + triggers + ordering;
const QStringList serviceFields{"Result", "ExecMainCode", "ExecMainStatus", "NRestarts"};

bool validName(const QString& name) {
    static const QRegularExpression pattern(R"(\A[a-zA-Z0-9_@.\\:-]+\.[a-z]+\z)");
    return name.size() <= 255 && pattern.match(name).hasMatch();
}
QString timestamp(quint64 usec) {
    return usec ? QDateTime::fromMSecsSinceEpoch(usec / 1000).toUTC().toString(Qt::ISODateWithMs) : QStringLiteral("—");
}
} // namespace

UnitDiagnostics::UnitDiagnostics(QDBusConnection bus, QString name, QObject* parent) : QObject(parent), m_bus(bus), m_root(name) {
    connect(&m_deadline, &QTimer::timeout, this, [this] { finish(true); });
    m_deadline.start(5000);
    QTimer::singleShot(0, this, [this] { resolve(m_root); });
}

void UnitDiagnostics::resolve(const QString& name) {
    auto& node = m_nodes[name];
    if (!validName(name) || name.endsWith("@.service")) {
        node.error = name.endsWith("@.service") ? tr("Template — select an instance.") : tr("Invalid unit name.");
        completeNode(name);
        return;
    }
    if (!m_bus.isConnected()) {
        node.error = QStringLiteral("org.freedesktop.DBus.Error.Disconnected");
        return completeNode(name);
    }
    auto msg = QDBusMessage::createMethodCall(destination, "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager", "GetUnit");
    msg.setAutoStartService(false);
    msg << name;
    auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(msg, callTimeout), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, name](auto* w) {
        w->deleteLater();
        if (m_done)
            return;
        QDBusPendingReply<QDBusObjectPath> reply = *w;
        if (reply.isError()) {
            m_nodes[name].error = reply.error().name();
            completeNode(name);
        } else
            readFields(name, reply.value().path());
    });
}

void UnitDiagnostics::readFields(const QString& name, const QString& path) {
    // GetAll on a Service could include Environment and command lines.
    QStringList fields{"ActiveState", "LoadState", "SubState"};
    if (name == m_root)
        fields +=
            QStringList{"Id",          "Transient", "StateChangeTimestamp", "ConditionTimestamp", "ConditionResult", "AssertTimestamp",
                        "AssertResult"} +
            serviceFields + relations;
    else if (name.endsWith(".service"))
        fields << "Result";
    auto remaining = std::make_shared<int>(fields.size());
    for (const auto& key : fields) {
        auto msg = QDBusMessage::createMethodCall(destination, path, "org.freedesktop.DBus.Properties", "Get");
        msg.setAutoStartService(false);
        msg << (serviceFields.contains(key) ? "org.freedesktop.systemd1.Service" : "org.freedesktop.systemd1.Unit") << key;
        auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(msg, callTimeout), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, name, key, remaining](auto* w) {
            w->deleteLater();
            if (m_done)
                return;
            QDBusPendingReply<QDBusVariant> reply = *w;
            auto& node = m_nodes[name];
            if (reply.isError())
                node.error = key + ": " + reply.error().name();
            else if (relations.contains(key)) {
                const auto names = reply.value().variant().toStringList();
                m_truncated |= names.size() > maxNeighbors;
                node.fields.insert(key, names.mid(0, maxNeighbors));
            } else
                node.fields.insert(key, reply.value().variant());
            if (--*remaining == 0)
                completeNode(name);
        });
    }
}

void UnitDiagnostics::completeNode(const QString& name) {
    if (name != m_root) {
        if (--m_remaining == 0)
            finish();
        return;
    }
    // A single hop bounds cycles. Retain multiple relation types for the same neighbor.
    const auto& root = m_nodes[m_root];
    QStringList neighbors;
    // Give each relation a turn even when a target has thousands of Wants.
    for (int i = 0; i < maxNeighbors; ++i) {
        for (const auto& key : relations) {
            const auto names = root.fields.value(key).toStringList();
            if (i >= names.size())
                continue;
            const auto& other = names.at(i);
            if (other == m_root || other == root.value("Id"))
                continue;
            if (!neighbors.contains(other)) {
                if (neighbors.size() == maxNeighbors || !validName(other)) {
                    m_truncated = true;
                    continue;
                }
                neighbors << other;
            }
            if (!m_edges[key].contains(other))
                m_edges[key] << other;
        }
    }
    m_remaining = neighbors.size();
    if (!m_remaining)
        return finish();
    for (const auto& other : neighbors)
        resolve(other);
}

void UnitDiagnostics::finish(bool timedOut) {
    m_done = true;
    m_deadline.stop();
    emit ready((timedOut ? tr("Timed out — incomplete snapshot.") + "\n" : QString()) + report());
}

QString UnitDiagnostics::report() const {
    const auto root = m_nodes.value(m_root);
    QStringList lines{tr("Snapshot %1 · direct relations only").arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs))};
    if (!root.error.isEmpty())
        lines << tr("Incomplete data · %1").arg(root.error);
    if (root.fields.isEmpty()) {
        lines << tr("No runtime data. The unit may be unloaded or inaccessible.");
        return lines.join('\n');
    }
    auto state = [](const Node& n) {
        QString s = n.value("LoadState") + " · " + n.value("ActiveState") + "/" + n.value("SubState");
        if (n.fields.contains("Result"))
            s += " · Result=" + n.value("Result");
        return s;
    };
    lines << root.value("Id") + " · " + state(root) << "Transient=" + root.value("Transient") + " · NRestarts=" + root.value("NRestarts")
          << tr("Last state change · %1").arg(timestamp(root.fields.value("StateChangeTimestamp").toULongLong()));
    const int code = root.fields.value("ExecMainCode").toInt();
    if (code == 1)
        lines << tr("Exit status · %1").arg(root.value("ExecMainStatus"));
    else if (code == 2 || code == 3)
        lines << tr("Termination signal · %1").arg(root.value("ExecMainStatus"));
    else
        lines << tr("Exit status unavailable");

    QStringList hints;
    if (root.value("LoadState") == "masked" || root.value("LoadState") == "error" || root.value("LoadState") == "not-found" ||
        root.value("LoadState") == "bad-setting")
        hints << tr("Check unit loading · LoadState=%1").arg(root.value("LoadState"));
    if (root.fields.contains("Result") && root.value("Result") != "success")
        hints << tr("Service result · Result=%1").arg(root.value("Result"));
    for (QString key : {QString("Condition"), QString("Assert")}) {
        auto time = root.fields.value(key + "Timestamp").toULongLong();
        auto result = root.fields.value(key + "Result");
        if (time && result.isValid() && !result.toBool())
            hints << tr("Start check failed · %1Result=false · %2").arg(key, timestamp(time));
    }
    QStringList details;
    auto group = [&](const QString& heading, const QStringList& keys) {
        QStringList rows;
        for (const auto& key : keys) {
            for (const auto& name : m_edges.value(key)) {
                const auto n = m_nodes.value(name);
                auto evidence = key + " · " + name + " · " + state(n);
                if (!n.error.isEmpty())
                    evidence += " · " + n.error;
                rows << evidence;
                const auto active = n.value("ActiveState");
                if ((key == "Requires" || key == "BindsTo" || key == "Requisite") &&
                    (active == "failed" || (key == "Requisite" && active == "inactive") || n.value("LoadState") == "masked" ||
                     n.value("LoadState") == "not-found"))
                    hints << tr("Check prerequisite · %1").arg(evidence);
                if ((key == "Conflicts" || key == "ConflictedBy") && active == "active")
                    hints << tr("Starting may stop a conflicting unit · %1").arg(evidence);
                if (key == "ConsistsOf" || key == "BoundBy" || key == "RequiredBy")
                    hints << tr("Stop or restart may affect · %1").arg(evidence);
            }
        }
        if (!rows.isEmpty())
            details << "" << heading << rows;
    };
    group(tr("Dependencies · Wants is optional. PartOf follows stops and restarts."), dependencies);
    group(tr("Reverse relations · units referring to this unit"), reverseRelations);
    group(tr("Activation · possible triggers, not proof of activation"), triggers);
    group(tr("Ordering only · no start requirement"), ordering);
    lines << "" << tr("What to check · this snapshot cannot establish cause");
    if (m_truncated)
        lines << tr("Some relations omitted · limit %1 neighbors.").arg(maxNeighbors);
    if (hints.isEmpty())
        lines << tr("No specific indication in the available data.");
    return (lines + hints + details).join('\n');
}
