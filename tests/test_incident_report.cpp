#include "src/services/IncidentReport.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using namespace Incidents;

class IncidentReportTest : public QObject {
    Q_OBJECT
  private slots:
    void explicitProjection() {
        const QString privateData = "secret /home/alice --password=test 192.0.2.1 workstation\nTOKEN=xyz";
        Group g;
        g.kind = Kind::KernelOom;
        g.bootId = g.source = g.firstMessage = g.lastMessage = g.firstCursor = g.lastCursor = privateData;
        g.count = 2;
        g.firstUs = 1723456789123456LL;
        g.lastUs = g.firstUs - 1000;
        g.firstMonoUs = 100;
        g.lastMonoUs = 200;
        Timeline data;
        data.records = 2;
        data.groups.append(g);
        const auto object = QJsonDocument::fromJson(Report(data, false).json()).object();
        const QJsonObject expectedGroup{{"type", "kernel-oom"},     {"count", 2},
                                        {"firstUnixUs", g.firstUs}, {"lastUnixUs", g.lastUs},
                                        {"firstMonotonicUs", 100},  {"lastMonotonicUs", 200}};
        const QJsonObject expected{
            {"schema", "incident-timeline-v1"},   {"partial", false}, {"records", 2}, {"skipped", 0}, {"duplicates", 0}, {"clipped", 0},
            {"groups", QJsonArray{expectedGroup}}};
        QCOMPARE(object, expected);
        QVERIFY(QJsonDocument::fromJson(Report(data, true).json()).object()["partial"].toBool());
        data.truncated = true;
        QVERIFY(QJsonDocument::fromJson(Report(data, false).json()).object()["partial"].toBool());
    }

    void saveReviewedBytes() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("private.json");
        Timeline data;
        Group group;
        group.kind = Kind::GpuReset;
        group.firstMessage = "secret";
        group.count = 1;
        data.groups.append(group);
        const Report preview(data, false);
        data.groups.clear();
        QVERIFY(!QFile::exists(path));
        QVERIFY(!preview.save(dir.filePath("missing/private.json")));
        QFile report(path);
        QVERIFY(report.open(QIODevice::WriteOnly));
        QVERIFY(report.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther));
        report.close();
        QVERIFY(preview.save(path));
        QVERIFY(report.open(QIODevice::ReadOnly));
        QCOMPARE(report.readAll(), preview.json());
        QVERIFY(preview.json().contains("gpu-reset"));
        QVERIFY(!preview.json().contains("secret"));
        QVERIFY(!(report.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
    }

    void finiteVocabulary() {
        QSet<QString> codes;
        for (int i = 0; i < int(Kind::Count); ++i) {
            const auto token = code(static_cast<Kind>(i));
            QVERIFY(!token.isEmpty());
            QVERIFY(!codes.contains(token));
            codes.insert(token);
        }
        Group bad;
        bad.kind = Kind::Count;
        Timeline data;
        data.groups.append(bad);
        const auto report = QJsonDocument::fromJson(Report(data, false).json()).object();
        QVERIFY(report["partial"].toBool());
        QVERIFY(report["groups"].toArray().isEmpty());
    }
};

QTEST_APPLESS_MAIN(IncidentReportTest)
#include "test_incident_report.moc"
