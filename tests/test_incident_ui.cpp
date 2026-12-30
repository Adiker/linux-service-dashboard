#include "src/core/SystemCenter.h"
#include "src/ui/ThemeManager.h"
#include "src/widgets/IncidentPage.h"

#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTableView>
#include <QTemporaryDir>
#include <QTranslator>
#include <QtTest>

namespace {
const QByteArray fixture = R"SH(#!/bin/sh
set -eu
cd "$PATH"
echo "$*" >> called
if [ -f large ]; then exec /bin/cat large; fi
case "$*" in
  *--list-boots*)
    printf '%s\n' '[{"index":0,"boot_id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","last_entry":1701000000000000},{"index":-1,"boot_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","last_entry":1700000000001234}]'
    ;;
  *--boot=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb*--since=@1699996400*--until=@1700000000.999999*)
    printf '%s\n' '{"__REALTIME_TIMESTAMP":"1699999923000000","__MONOTONIC_TIMESTAMP":"5000000","__CURSOR":"secret1","_BOOT_ID":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","_TRANSPORT":"kernel","MESSAGE":"usb 1-3: USB disconnect, device number 2\n<private>"}'
    printf '%s\n' '{"__REALTIME_TIMESTAMP":"1699999965000000","__MONOTONIC_TIMESTAMP":"2000000","__CURSOR":"secret2","_BOOT_ID":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","_TRANSPORT":"kernel","MESSAGE":"Out of memory: Killed process 123 (fixture)"}'
    printf '%s\n' '{"__REALTIME_TIMESTAMP":"1699999964000000","__MONOTONIC_TIMESTAMP":"1000000","__CURSOR":"secret3","_BOOT_ID":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","_TRANSPORT":"kernel","MESSAGE":"Out of memory: Killed process 122 (fixture)"}'
    printf '%s\n' 'Permission denied: /secret' >&2
    ;;
  *) exec /bin/sleep 5 ;;
esac
)SH";
} // namespace

class IncidentUiTests : public QObject {
    Q_OBJECT
    QTemporaryDir m_bin;
    const QByteArray m_path = qgetenv("PATH");

  private slots:
    void initTestCase() {
        QVERIFY(m_bin.isValid());
        QFile script(m_bin.filePath("journalctl"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        QCOMPARE(script.write(fixture), fixture.size());
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        script.close();
        qputenv("PATH", m_bin.path().toUtf8());
    }

    void cleanupTestCase() { qputenv("PATH", m_path); }

    void init() {
        QSettings settings;
        settings.clear();
        for (const auto& module : centerModules())
            settings.setValue("modules/" + module.id, module.id == "incidents");
    }

    void onlyOnDemand() {
        SystemCenter center;
        IncidentPage page(&center);
        page.show();
        QSignalSpy refresh(&center, &SystemCenter::requestRefresh);
        center.refreshScheduled();
        center.refresh("incidents");
        auto* read = page.findChild<QPushButton*>("incidentRead");
        auto* range = page.findChild<QComboBox*>("incidentRange");
        auto* cancel = page.findChild<QPushButton*>("incidentCancel");
        QVERIFY(read && range && cancel);
        QSettings().setValue("modules/incidents", false);
        read->click();
        QVERIFY(!center.incidents.busy());
        QCOMPARE(refresh.size(), 0);
        QVERIFY(!QFile::exists(m_bin.filePath("called")));
        QCOMPARE(center.activeCollections(), 0);
        QSettings().setValue("modules/incidents", true);
        QSignalSpy ready(&center.incidents, &IncidentProvider::timelineReady);
        read->click();
        QVERIFY(center.incidents.busy());
        range->setCurrentIndex(0);
        QVERIFY(!center.incidents.busy());
        read->click();
        QVERIFY(cancel->isEnabled());
        cancel->click();
        QVERIFY(!center.incidents.busy());
        read->click();
        page.hide();
        QVERIFY(!center.incidents.busy());
        page.show();
        range->setCurrentIndex(3);
        auto* from = page.findChild<QDateTimeEdit*>("incidentFrom");
        auto* until = page.findChild<QDateTimeEdit*>("incidentTo");
        QVERIFY(from && until && from->isVisible());
        from->setDateTime(until->dateTime().addDays(1));
        read->click();
        QVERIFY(!center.incidents.busy());
        QTest::qWait(100);
        QCOMPARE(ready.size(), 0);
    }

    void manyGroups() {
        QFile records(m_bin.filePath("large"));
        QVERIFY(records.open(QIODevice::WriteOnly));
        for (int i = Incidents::RecordLimit; i > 0; --i) {
            QJsonObject record{{"_BOOT_ID", QString(32, 'a')},
                               {"_TRANSPORT", "kernel"},
                               {"__REALTIME_TIMESTAMP", QString::number(1700000000000000LL + i)},
                               {"__MONOTONIC_TIMESTAMP", QString::number(i)},
                               {"__CURSOR", QString::number(i)},
                               {"MESSAGE", QString("I/O error, dev test%1, sector 12\n").arg(i) + QString(600, 'x')}};
            records.write(QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n');
        }
        records.close();
        QVERIFY(records.size() < Incidents::ByteLimit);
        SystemCenter center;
        IncidentPage page(&center);
        page.resize(900, 680);
        page.show();
        auto* read = page.findChild<QPushButton*>("incidentRead");
        auto* table = page.findChild<QTableView*>("incidentTable");
        QVERIFY(read && table);
        QCoreApplication::processEvents();
        QSignalSpy ready(&center.incidents, &IncidentProvider::timelineReady);
        int ticks = 0;
        QTimer timer;
        connect(&timer, &QTimer::timeout, &timer, [&] {
            ++ticks;
            table->viewport()->update();
        });
        timer.start(5);
        QElapsedTimer elapsed;
        elapsed.start();
        read->click();
        QVERIFY(ready.wait(10000));
        timer.stop();
        qInfo() << records.size() << "bytes to" << table->model()->rowCount() << "visible rows in" << elapsed.elapsed() << "ms with"
                << ticks << "timer ticks";
        QVERIFY(ticks > 0);
        QCOMPARE(table->model()->rowCount(), Incidents::RecordLimit);
        QCOMPARE(table->model()->index(0, 3).data().toString(), "test4096");
        QVERIFY(records.remove());
    }

    void timeline_data() {
        QTest::addColumn<QString>("language");
        QTest::newRow("en") << QString("en");
        QTest::newRow("pl") << QString("pl");
    }

    void timeline() {
        QFETCH(QString, language);
        QTranslator translator;
        if (language == "pl") {
            QVERIFY(translator.load(QStringLiteral(LSD_TEST_QM_PATH)));
            qApp->installTranslator(&translator);
        }
        QCOMPARE(centerTitle("incidents"), language == "pl" ? QString("Centrum incydentów") : QString("Incident Center"));
        QSettings().setValue("modules/usb", true);
        SystemCenter center;
        const auto initial = center.snapshot("events").rows.size();
        IncidentPage page(&center);
        page.resize(510, 480);
        page.show();
        auto* list = page.findChild<QPushButton*>("incidentList");
        auto* read = page.findChild<QPushButton*>("incidentRead");
        auto* boot = page.findChild<QComboBox*>("incidentBoot");
        auto* type = page.findChild<QComboBox*>("incidentKind");
        auto* table = page.findChild<QTableView*>("incidentTable");
        auto* details = page.findChild<QPlainTextEdit*>("incidentDetails");
        auto* summary = page.findChild<QLabel*>("incidentSummary");
        auto* open = page.findChild<QPushButton*>("incidentOpen");
        auto* exportButton = page.findChild<QPushButton*>("incidentExport");
        QVERIFY(list && read && boot && type && table && details && summary && open && exportButton);
        QVERIFY(!exportButton->isEnabled());
        list->click();
        QTRY_COMPARE_WITH_TIMEOUT(boot->count(), 2, 3000);
        boot->setCurrentIndex(1);
        auto* range = page.findChild<QComboBox*>("incidentRange");
        auto* from = page.findChild<QDateTimeEdit*>("incidentFrom");
        auto* until = page.findChild<QDateTimeEdit*>("incidentTo");
        QVERIFY(range && from && until);
        range->setCurrentIndex(3);
        QCOMPARE(from->dateTime().toSecsSinceEpoch(), 1699996400);
        QCOMPARE(until->dateTime().toSecsSinceEpoch(), 1700000000);
        range->setCurrentIndex(1);
        for (int i = 0; i < 2; ++i) {
            QTest::keyClick(read, Qt::Key_Space);
            QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 2, 3000);
            QVERIFY(summary->text().contains(language == "pl" ? "uprawnienia" : "permissions"));
            QVERIFY(!summary->text().contains("/secret"));
            QVERIFY(details->toPlainText().contains("<private>"));
            QVERIFY(details->toPlainText().contains("±3 min"));
            QVERIFY(details->toPlainText().contains(language == "pl" ? "OOM jądra" : "Kernel OOM"));
        }
        auto* evidence = page.findChild<QPushButton*>("incidentEvidence");
        QVERIFY(evidence && evidence->isEnabled());
        evidence->click();
        QCOMPARE(page.focusWidget(), details);
        table->setFocus();
        QTest::keyClick(table, Qt::Key_Return);
        QCOMPARE(page.focusWidget(), details);
        QSignalSpy navigate(&page, &IncidentPage::navigate);
        open->click();
        QCOMPARE(navigate.size(), 1);
        QCOMPARE(navigate.first().first().toString(), "usb");
        table->sortByColumn(2, Qt::DescendingOrder);
        table->setCurrentIndex(table->model()->index(0, 0));
        QVERIFY(details->toPlainText().contains("secret2"));
        QVERIFY(details->toPlainText().contains("secret3"));
        QVERIFY(!open->isEnabled());
        type->setCurrentIndex(type->findData(int(Incidents::Kind::UsbDisconnect)));
        QCOMPARE(table->model()->rowCount(), 1);
        QVERIFY(details->toPlainText().contains("secret1"));
        QVERIFY(!details->toPlainText().contains("secret2"));
        QVERIFY(exportButton->isEnabled());
        QString preview;
        QTimer::singleShot(0, &page, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto* edit = dialog->findChild<QPlainTextEdit*>())
                preview = edit->toPlainText();
            dialog->reject();
        });
        exportButton->click();
        QVERIFY(preview.contains("kernel-oom") && preview.contains("usb-disconnect"));
        QVERIFY(!preview.contains("secret") && !preview.contains("<private>") && !preview.contains("bbbbbbbb"));
        QVERIFY(QJsonDocument::fromJson(preview.toUtf8()).object()["partial"].toBool());
        QCOMPARE(initial, center.snapshot("events").rows.size());
        QVERIFY(!center.diagnosticReport().toJson().contains("secret"));
        QVERIFY(!center.snapshot("incidents").rows.size());
        for (const auto& key : QSettings().allKeys())
            QVERIFY(!QSettings().value(key).toString().contains("secret"));

        type->setCurrentIndex(0);
        page.verticalScrollBar()->setValue(0);
        const auto palette = qApp->palette();
        for (const QString theme : {"System", "Light", "Dark", "OLED"}) {
            ThemeManager::applyToApplication(theme, palette);
            QCoreApplication::processEvents();
            QVERIFY(table->isVisible() && details->isVisible());
            const auto directory = qEnvironmentVariable("LSD_CAPTURE_DIR");
            if (!directory.isEmpty()) {
                QDir().mkpath(directory);
                QVERIFY(page.grab().save(directory + "/incidents-" + language + "-" + theme + ".png"));
            }
        }
        ThemeManager::applyToApplication("System", palette);
        boot->setCurrentIndex(0);
        QCOMPARE(table->model()->rowCount(), 0);
        QVERIFY(!details->toPlainText().contains("secret1"));
        QVERIFY(!exportButton->isEnabled());
        qApp->removeTranslator(&translator);
    }
};

int main(int argc, char** argv) {
    QTemporaryDir root;
    if (!root.isValid())
        return 1;
    qputenv("XDG_CONFIG_HOME", root.path().toUtf8());
    qputenv("XDG_DATA_HOME", root.path().toUtf8());
    QApplication app(argc, argv);
    app.setOrganizationName("LocalTools");
    app.setApplicationName("Incident UI tests");
    IncidentUiTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "test_incident_ui.moc"
