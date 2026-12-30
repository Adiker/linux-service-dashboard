#include "SyncHttpStub.h"
#include "core/SystemCenter.h"
#include "services/UnitDiagnostics.h"
#include "ui/ThemeManager.h"
#include "widgets/SystemdPage.h"

#include <QApplication>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QTableView>
#include <QTemporaryDir>
#include <QTranslator>
#include <QtTest>

class FakeManager final : public QDBusVirtualObject {
  public:
    QStringList names;
    int calls = 0;
    bool unexpected = false;
    bool hold = false;
    QVariantMap fields{{"Id", "demo@blue.service"},
                       {"Transient", true},
                       {"ActiveState", "failed"},
                       {"SubState", "failed"},
                       {"LoadState", "loaded"},
                       {"Result", "exit-code"},
                       {"ExecMainCode", 1},
                       {"ExecMainStatus", 23},
                       {"NRestarts", 4u},
                       {"StateChangeTimestamp", 1700000000000000ULL},
                       {"ConditionResult", false},
                       {"ConditionTimestamp", 1700000000000000ULL},
                       {"AssertTimestamp", 0ULL},
                       {"AssertResult", false},
                       {"Requires", QStringList{"db.service", "demo@blue.service", "alias.service", "db.service"}},
                       {"ConsistsOf", QStringList{"worker.service"}},
                       {"After", QStringList{"db.service", "order.service"}},
                       {"Wants", QStringList{"optional.service"}},
                       {"TriggeredBy", QStringList{"demo.timer", "demo.socket"}}};
    QString introspect(const QString&) const override { return {}; }
    bool handleMessage(const QDBusMessage& msg, const QDBusConnection& bus) override {
        ++calls;
        if (msg.member() == "GetUnit") {
            auto name = msg.arguments().first().toString();
            names << name;
            if (hold)
                return true;
            if (name == "missing.service")
                return bus.send(msg.createErrorReply("org.freedesktop.systemd1.NoSuchUnit", "private text"));
            return bus.send(msg.createReply(QVariant::fromValue(QDBusObjectPath(name == "alias.service" ? "/fake/root" : "/fake/other"))));
        }
        if (msg.member() == "Get" && msg.interface() == "org.freedesktop.DBus.Properties") {
            auto key = msg.arguments().last().toString();
            const QStringList more{"Before",     "Requisite",   "BindsTo",      "PartOf",   "Conflicts", "BoundBy",
                                   "RequiredBy", "RequisiteOf", "ConflictedBy", "WantedBy", "Triggers"};
            if (!fields.contains(key) && !more.contains(key))
                unexpected = true;
            const QStringList service{"Result", "ExecMainCode", "ExecMainStatus", "NRestarts"};
            if (msg.arguments().first().toString() !=
                (service.contains(key) ? "org.freedesktop.systemd1.Service" : "org.freedesktop.systemd1.Unit"))
                unexpected = true;
            auto value = fields.value(key, QStringList{});
            return bus.send(msg.createReply(QVariant::fromValue(QDBusVariant(value))));
        }
        unexpected = true;
        return false;
    }
};

class UnitDiagnosticsTests : public QObject {
    Q_OBJECT
    FakeManager fake;
    QDBusConnection server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "fixture");
  private slots:
    void initTestCase() {
        QVERIFY(server.registerVirtualObject("/", &fake, QDBusConnection::SubPath));
        QVERIFY(server.registerService("org.freedesktop.systemd1"));
    }
    void inspect_data() {
        QTest::addColumn<QString>("theme");
        QTest::addColumn<bool>("pl");
        for (QString style : QStringList{"System", "Light", "Dark", "OLED"})
            for (bool polish : {false, true})
                QTest::newRow(qPrintable(style + (polish ? "-pl" : "-en"))) << style << polish;
    }
    void inspect() {
        QFETCH(QString, theme);
        QFETCH(bool, pl);
        QTranslator translator;
        if (pl) {
            QVERIFY(translator.load(LSD_TEST_QM_PATH));
            qApp->installTranslator(&translator);
        }
        ThemeManager::applyToApplication(theme, qApp->style()->standardPalette());
        fake.names.clear();
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        SystemdServiceProvider provider;
        SystemdPage page(provider);
        page.show();
        emit provider.servicesReady({{"a.service"}, {"alias.service", "loaded", "failed", "failed", "", "", ServiceScope::User}}, {});
        auto* table = page.findChild<QTableView*>();
        table->sortByColumn(0, Qt::DescendingOrder);
        page.findChild<QLineEdit*>()->setText("alias");
        table->selectRow(0);
        auto* inspect = page.findChild<QPushButton*>("inspectUnit");
        QVERIFY(inspect);
        QVERIFY(fake.names.isEmpty());
        QTest::keyClick(inspect, Qt::Key_Space);
        auto* report = page.findChild<QPlainTextEdit*>("unitReport");
        QVERIFY(report);
        QVERIFY(report->isReadOnly());
        QVERIFY(report->accessibleName().contains(pl ? "Użytkownik" : "User"));
        QTRY_VERIFY(report->toPlainText().contains("NRestarts=4"));
        auto text = report->toPlainText();
        QVERIFY(text.contains(pl ? "Kod wyjścia · 23" : "Exit status · 23"));
        QVERIFY(text.contains("ConditionResult=false"));
        QVERIFY(!text.contains("AssertResult=false"));
        QVERIFY(text.contains("demo@blue.service"));
        QVERIFY(text.contains("TriggeredBy · demo.timer"));
        QVERIFY(text.contains("TriggeredBy · demo.socket"));
        QVERIFY(text.contains("ConsistsOf · worker.service"));
        QVERIFY(text.contains("After · order.service"));
        QVERIFY(text.contains("Wants · optional.service"));
        QCOMPARE(text.count(pl ? "Sprawdź wymaganie" : "Check prerequisite"), 1);
        QCOMPARE(fake.names.first(), "alias.service");
        QCOMPARE(fake.names.count("db.service"), 1);
        QCOMPARE(fake.names.size(), 7);
        QVERIFY(!fake.unexpected);
        auto* dialog = page.findChild<QDialog*>();
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        for (auto* b : buttons->buttons())
            if (buttons->buttonRole(b) == QDialogButtonBox::ActionRole)
                b->click();
        QVERIFY(!report->toPlainText().contains("NRestarts"));
        QTRY_COMPARE(fake.names.size(), 14);
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(!page.findChild<QDialog*>());
    }
    void inactiveAndPartial() {
        const auto original = fake.fields;
        fake.fields["ActiveState"] = "inactive";
        fake.fields["SubState"] = "dead";
        fake.fields["Result"] = "success";
        fake.fields["ExecMainCode"] = 0;
        fake.fields["ConditionTimestamp"] = 0ULL;
        fake.fields["Requisite"] = QStringList{"missing.service", "idle.service"};
        fake.fields["PartOf"] = QStringList{"parent.target"};
        fake.fields["BindsTo"] = QStringList{"bound.service"};
        fake.fields["RequiredBy"] = QStringList{"consumer.service"};
        fake.fields["Conflicts"] = QStringList{"other.service"};
        SystemdServiceProvider provider;
        auto* request = provider.inspectUnit({ServiceScope::User, "alias.service"}, this);
        QSignalSpy spy(request, &UnitDiagnostics::ready);
        const bool ok = spy.wait(6000);
        fake.fields = original;
        QVERIFY(ok);
        const auto text = spy.first().first().toString();
        QVERIFY(text.contains("inactive/dead"));
        QVERIFY(text.contains("NoSuchUnit"));
        QVERIFY(text.contains("Check prerequisite · Requisite · idle.service"));
        QVERIFY(text.contains("Stop or restart may affect · RequiredBy · consumer.service"));
        QVERIFY(text.contains("PartOf · parent.target"));
        QVERIFY(text.contains("BindsTo · bound.service"));
        QVERIFY(text.contains("Conflicts · other.service"));
        QVERIFY(!text.contains("Exit status · 23"));
        QVERIFY(!text.contains("ConditionResult=false"));
        QCOMPARE(text.count("Check prerequisite"), 1);
    }
    void bounded() {
        QStringList many;
        for (int i = 0; i < 10000; ++i)
            many << QString("task%1.service").arg(i);
        fake.fields["Before"] = many;
        fake.names.clear();
        fake.calls = 0;
        SystemdServiceProvider provider;
        auto* request = provider.inspectUnit({ServiceScope::User, "alias.service"}, this);
        QSignalSpy spy(request, &UnitDiagnostics::ready);
        QVERIFY(spy.wait(6000));
        QVERIFY(spy.first().first().toString().contains("limit 16"));
        QCOMPARE(fake.names.size(), 17);
        QVERIFY(fake.calls <= 111);
        QVERIFY(!fake.unexpected);
        fake.fields.remove("Before");
    }
    void scopedSelection() {
        QSettings().setValue("systemd/showAll", true);
        SystemdServiceProvider provider;
        SystemdPage page(provider);
        page.show();
        auto* inspect = page.findChild<QPushButton*>("inspectUnit");
        auto* table = page.findChild<QTableView*>();
        QVERIFY(inspect && table);
        fake.names.clear();
        emit provider.servicesReady({{""}}, {});
        table->selectRow(0);
        QVERIFY(!inspect->isEnabled());
        emit provider.servicesReady({{"missing.service"}, {"missing.service", "", "", "", "", "", ServiceScope::User}}, {});
        table->sortByColumn(6, Qt::AscendingOrder);
        for (int i = 0; i < 2; ++i) {
            table->selectRow(i);
            const bool user = table->currentIndex().data(Qt::UserRole).toString() == "user:missing.service";
            inspect->click();
            auto* report = page.findChild<QPlainTextEdit*>("unitReport");
            QVERIFY(report);
            QVERIFY(report->accessibleName().contains(user ? "User" : "System"));
            QTRY_VERIFY(report->toPlainText().contains(user ? "NoSuchUnit" : "Disconnected"));
            QVERIFY(!report->toPlainText().contains("private text"));
            page.findChild<QDialog*>()->reject();
            QTRY_VERIFY(!page.findChild<QDialog*>());
        }
        QCOMPARE(fake.names, QStringList{"missing.service"});
    }

    void concurrentShutdown() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto previous = qgetenv("PATH");
        const auto restore = qScopeGuard([&] {
            qputenv("PATH", previous);
            fake.hold = false;
        });
        for (const QString name : {"journalctl", "worker"}) {
            QFile file(temp.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("#!/bin/sh\necho started > \"$0.started\"\nexec /bin/sleep 10\n");
            QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        }
        qputenv("PATH", temp.path().toUtf8());
        QSettings().clear();
        const auto mounts = Storage::parseMounts("30 22 259:1 / / rw - ext4 /dev/fixture rw\n", "boot");
        QVERIFY(!mounts.rows.isEmpty());
        SyncHttpStub http;
        auto center = std::make_unique<SystemCenter>(nullptr, [mounts] { return Storage::Discovery{mounts, {}}; }, temp.filePath("worker"));
        center->storage.setActive(true);
        QTRY_VERIFY(center->storage.valid());
        center->storage.investigate(mounts.rows.first().id, "slow", false);
        const auto now = QDateTime::currentDateTime();
        center->incidents.read({}, now.addSecs(-60), now);
        QTRY_VERIFY(QFile::exists(temp.filePath("worker.started")) && QFile::exists(temp.filePath("journalctl.started")));
        QVERIFY(center->sync.configureSyncthing({http.serverPort(), {"fixture"}}, "fixture-key"));
        QTRY_COMPARE(http.requests.size(), 1);
        fake.hold = true;
        fake.names.clear();
        auto* request = center->systemd.inspectUnit({ServiceScope::User, "alias.service"}, center.get());
        QSignalSpy late(request, &UnitDiagnostics::ready);
        QTRY_COMPARE(fake.names.size(), 1);
        auto* missing = center->systemd.inspectUnit({ServiceScope::System, "alias.service"}, center.get());
        QSignalSpy ready(missing, &UnitDiagnostics::ready);
        QVERIFY(ready.wait(1000));
        QVERIFY(ready.first().first().toString().contains("Disconnected"));
        QVERIFY(center->storage.scanning() && center->sync.busy() && center->incidents.busy());
        QElapsedTimer elapsed;
        elapsed.start();
        center.reset();
        QVERIFY(elapsed.elapsed() < 1000);
        QTRY_VERIFY(http.findChildren<QTcpSocket*>().isEmpty());
        QCOMPARE(late.size(), 0);
    }
    void failures() {
        SystemdServiceProvider provider;
        fake.names.clear();
        auto inspect = [&](ServiceRef ref) {
            auto* request = provider.inspectUnit(ref, this);
            QSignalSpy spy(request, &UnitDiagnostics::ready);
            return spy.wait(6000) ? spy.first().first().toString() : QString();
        };
        QVERIFY(inspect({ServiceScope::User, {}}).contains("Invalid unit name"));
        QVERIFY(inspect({ServiceScope::User, "demo@.service"}).contains("Template"));
        QVERIFY(inspect({ServiceScope::System, "alias.service"}).contains("Incomplete"));
        QVERIFY(fake.names.isEmpty());
        auto missing = inspect({ServiceScope::User, "missing.service"});
        QVERIFY(missing.contains("NoSuchUnit"));
        QVERIFY(!missing.contains("private text"));
        fake.hold = true;
        auto* cancelled = provider.inspectUnit({ServiceScope::User, "alias.service"}, this);
        QSignalSpy spy(cancelled, &UnitDiagnostics::ready);
        QTRY_COMPARE(fake.names.size(), 2);
        delete cancelled;
        QVERIFY(inspect({ServiceScope::User, "alias.service"}).contains("NoReply"));
        QCOMPARE(spy.count(), 0);
    }
};
int main(int argc, char** argv) {
    // Refuse to claim the systemd name on a developer's normal session bus.
    if (!qEnvironmentVariableIsSet("LSD_PRIVATE_TEST_BUS"))
        return 1;
    qputenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/nonexistent");
    QApplication app(argc, argv);
    app.setOrganizationName("LocalToolsTests");
    UnitDiagnosticsTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "test_unit_diagnostics.moc"
