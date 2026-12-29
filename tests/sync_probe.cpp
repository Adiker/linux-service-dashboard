// Test-only bridge for live_sync.py. No endpoint or secret in process arguments.
#include "src/services/SyncProvider.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

using namespace Sync;

int main(int argc, char** argv) {
    QTemporaryDir home;
    if (!home.isValid())
        return 1;
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    QCoreApplication app(argc, argv);
    app.setOrganizationName("DashboardTests");
    app.setApplicationName("SyncProbe");
    QFile input;
    input.open(stdin, QIODevice::ReadOnly);
    const auto config = QJsonDocument::fromJson(input.readLine(8192)).object();
    const auto text = [&](const char* key) { return config.value(key).toString().toUtf8(); };
    SyncProvider provider;
    const auto localPort = quint16(config["syncthingPort"].toInt());
    const auto rcPort = quint16(config["rclonePort"].toInt());
    if (!localPort || !rcPort ||
        !provider.configureSyncthing({localPort, config["folders"].toVariant().toStringList(), config["device"].toString()}, text("key")) ||
        !provider.configureRclone({rcPort}, text("username"), text("password")))
        return 2;
    QObject::connect(&provider, &SyncProvider::changed, &app, [&]() {
        if (!provider.busy())
            app.quit();
    });
    QTimer::singleShot(10000, &app, [&]() { app.exit(3); });
    if (app.exec())
        return 3;
    QJsonArray rows;
    const QStringList sources{"local", "peer", "transfers", "jobs"};
    const QStringList states{"unknown", "idle", "active", "scanning", "paused", "error", "notSharing", "waiting", "sharing"};
    for (const auto& sample : provider.samples()) {
        const auto& e = sample.evidence;
        QJsonObject row{{"source", sources.at(int(sample.source))},
                        {"folder", sample.folder},
                        {"state", sample.read == Read::Fresh ? states.at(int(e.state)) : QString("unavailable")}};
        if (e.percent)
            row["percent"] = *e.percent;
        if (e.transfers)
            row["transfers"] = *e.transfers;
        if (e.bytes)
            row["bytes"] = *e.bytes;
        if (e.jobs)
            row["jobs"] = *e.jobs;
        rows.append(row);
    }
    QFile output;
    output.open(stdout, QIODevice::WriteOnly);
    output.write(QJsonDocument(rows).toJson());
    return 0;
}
