#include "SyncHttpStub.h"
#include "src/core/SyncView.h"
#include "src/ui/ThemeManager.h"
#include "src/widgets/CenterPage.h"
#include "src/widgets/SyncDialog.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QTranslator>
#include <QTreeWidget>
#include <QtTest>

namespace {

// Go through the page action, including its modal ownership and close behavior.
struct Editor {
    SyncDialog* dialog;
    QTabWidget* tabs;
    QSpinBox *stPort, *rcPort;
    QPlainTextEdit* folders;
    QLineEdit *device, *key, *user, *password;
    QPushButton *save, *forget, *cancel;
    QLabel* status;

    bool open(CenterPage& page) {
        auto* configure = page.findChild<QPushButton*>("syncConfigure");
        if (!configure || !configure->isVisible() || !configure->isEnabled())
            return false;
        QTest::mouseClick(configure, Qt::LeftButton);
        dialog = qobject_cast<SyncDialog*>(QApplication::activeModalWidget());
        if (!dialog || !dialog->isVisible())
            return false;
        tabs = dialog->findChild<QTabWidget*>("syncTabs");
        stPort = dialog->findChild<QSpinBox*>("syncthingPort");
        rcPort = dialog->findChild<QSpinBox*>("rclonePort");
        folders = dialog->findChild<QPlainTextEdit*>("syncthingFolders");
        device = dialog->findChild<QLineEdit*>("syncthingDevice");
        key = dialog->findChild<QLineEdit*>("syncthingKey");
        user = dialog->findChild<QLineEdit*>("rcloneUser");
        password = dialog->findChild<QLineEdit*>("rclonePassword");
        save = dialog->findChild<QPushButton*>("syncSave");
        forget = dialog->findChild<QPushButton*>("syncForget");
        cancel = dialog->findChild<QPushButton*>("syncCancel");
        status = dialog->findChild<QLabel*>("syncStatus");
        return tabs && stPort && rcPort && folders && device && key && user && password && save && forget && cancel && status;
    }

    bool answerForget(QMessageBox::StandardButton answer) {
        bool confirmed = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box)
                return;
            confirmed = box->defaultButton() == box->button(QMessageBox::Cancel) && box->button(answer);
            if (confirmed)
                box->button(answer)->click();
            else
                box->reject();
        });
        timer.start(0);
        forget->click();
        return confirmed;
    }
};

} // namespace

class SyncUiTests : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        QSettings settings;
        settings.clear();
        for (const auto& module : centerModules())
            settings.setValue("modules/" + module.id, module.id == "sync");
    }

    void entryPoint_data() {
        QTest::addColumn<QString>("theme");
        QTest::addColumn<bool>("polish");
        for (const QString theme : {"System", "Light", "Dark", "OLED"})
            for (const bool polish : {false, true})
                QTest::newRow(qPrintable((polish ? "pl-" : "en-") + theme)) << theme << polish;
    }

    void entryPoint() {
        QFETCH(QString, theme);
        QFETCH(bool, polish);
        QLocale::setDefault(polish ? QLocale::Polish : QLocale::English);
        QTranslator translator;
        if (polish) {
            QVERIFY(translator.load(QStringLiteral(LSD_TEST_QM_PATH)));
            QVERIFY(qApp->installTranslator(&translator));
        }
        static const auto original = qApp->palette();
        ThemeManager::applyToApplication(theme, original);
        SyncHttpStub server;
        SystemCenter center;
        CenterPage page("sync", &center);
        page.resize(460, 440);
        page.show();
        QApplication::processEvents();
        QVERIFY(page.width() <= 460);
        Editor editor;
        QVERIFY(editor.open(page));
        QCOMPARE(editor.dialog->windowTitle() != "Synchronization monitoring", polish);
        QCOMPARE(editor.save->text() != "Save", polish);
        QCOMPARE(editor.key->echoMode(), QLineEdit::Password);
        QCOMPARE(editor.password->echoMode(), QLineEdit::Password);
        QVERIFY(!editor.forget->isEnabled());
        const auto* warning = editor.dialog->findChild<QLabel*>("syncWarning");
        QVERIFY(warning && warning->text().contains("127.0.0.1"));
        for (auto* field : {editor.key, editor.password}) {
            const auto label = field == editor.key ? SyncDialog::tr("API key") : SyncDialog::tr("RC password");
            QCOMPARE(label != (field == editor.key ? "API key" : "RC password"), polish);
            bool found = false;
            for (auto* text : editor.dialog->findChildren<QLabel*>())
                found |= text->buddy() == field && text->text() == label;
            QVERIFY(found);
        }
        editor.dialog->resize(390, 385);
        QApplication::processEvents();
        QVERIFY(editor.dialog->width() <= 390);
        for (int i : {1, 0}) {
            editor.tabs->setCurrentIndex(i);
            QApplication::processEvents();
            auto* scroll = qobject_cast<QScrollArea*>(editor.tabs->currentWidget());
            QVERIFY(scroll);
            auto* field = i ? editor.password : editor.key;
            scroll->ensureWidgetVisible(field);
            QTRY_VERIFY(!field->visibleRegion().isEmpty());
            QVERIFY(editor.dialog->rect().contains(editor.save->mapTo(editor.dialog, editor.save->rect().center())));
        }

        editor.stPort->setValue(server.serverPort());
        editor.folders->setPlainText("folder\nfolder");
        editor.key->setText("test-api-key");
        QVERIFY(!editor.tabs->isTabEnabled(1));
        editor.save->click();
        QVERIFY(editor.dialog->isVisible() && !editor.status->text().isEmpty());
        editor.folders->setPlainText("folder");
        editor.device->setText("invalid-id");
        editor.save->click();
        QVERIFY(editor.dialog->isVisible());
        editor.device->clear();
        editor.key->setText("invalid key");
        editor.save->click();
        QVERIFY(editor.dialog->isVisible());
        editor.cancel->click();
        QCOMPARE(center.sync.syncthing().port, 0);

        QVERIFY(editor.open(page));
        editor.tabs->setCurrentIndex(1);
        editor.rcPort->setValue(server.serverPort());
        editor.user->setText("invalid:name");
        editor.password->setText("test-password");
        editor.save->click();
        QVERIFY(editor.dialog->isVisible() && !editor.tabs->isTabEnabled(0));
        editor.user->setText("test-user");
        editor.cancel->click();
        QCOMPARE(center.sync.rclone().port, 0);
        QVERIFY(!center.sync.busy());
        QVERIFY(server.requests.isEmpty());
        if (polish)
            qApp->removeTranslator(&translator);
    }

    void credentialsPinsAndRestart() {
        SyncHttpStub st, rc;
        const QString key = "test-api-key-only-in-memory", user = "test-rc-user", password = "test-rc-password";
        const auto basic = (user + ":" + password).toUtf8().toBase64();
        const QString folder = "private-folder-id", device = "AAAAAAA-BBBBBBB-CCCCCCC-DDDDDDD-EEEEEEE-FFFFFFF-GGGGGGG-HHHHHHH";
        QString id;
        {
            SystemCenter center;
            CenterPage page("sync", &center);
            page.resize(460, 440);
            page.show();
            Editor editor;
            QVERIFY(editor.open(page));
            editor.stPort->setValue(st.serverPort());
            editor.folders->setPlainText(folder);
            editor.device->setText(device);
            editor.key->setText(key);
            editor.save->click();
            QCOMPARE(center.sync.syncthing().port, st.serverPort());
            QVERIFY(editor.open(page));
            QVERIFY(editor.key->text().isEmpty());
            editor.tabs->setCurrentIndex(1);
            editor.rcPort->setValue(rc.serverPort());
            editor.user->setText(user);
            editor.password->setText(password);
            editor.save->click();
            QCOMPARE(center.sync.rclone().port, rc.serverPort());
            QCOMPARE(center.sync.syncthing().folders, QStringList{folder});

            // Leave both reads in flight. No real services are needed, even for shutdown.
            QTRY_VERIFY(!st.requests.isEmpty() && !rc.requests.isEmpty());
            QVERIFY(st.requests.first().contains(key.toUtf8()));
            QVERIFY(rc.requests.first().contains(basic));
            for (const auto& sample : center.sync.samples())
                if (sample.source == Sync::Source::Peer)
                    id = sample.id();
            QVERIFY(!id.isEmpty());
            page.selectRecord(id);
            for (auto* button : page.findChildren<QPushButton*>())
                if (button->text() == CenterPage::tr("Pin / unpin"))
                    button->click();
            QVERIFY(center.isFavorite("sync", id));
            QSettings settings;
            settings.sync();
            const auto pins = settings.value("favorites/ids").toStringList().join('\n');
            QVERIFY(pins.contains(id) && !pins.contains(folder) && !pins.contains(device));
            QFile file(settings.fileName());
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto persisted = file.readAll();
            const auto report = center.diagnosticReport().toJson();
            QVERIFY(!report.contains(folder.toUtf8()) && !report.contains(device.toUtf8()));
            for (const auto& secret : {key.toUtf8(), user.toUtf8(), password.toUtf8(), basic}) {
                QVERIFY(!persisted.contains(secret));
                QVERIFY(!report.contains(secret));
            }
        }

        SystemCenter restarted;
        QVERIFY(!restarted.sync.busy());
        QVERIFY(restarted.isFavorite("sync", id));
        for (const auto& sample : restarted.sync.samples())
            QVERIFY(sample.read == Sync::Read::Locked);
        CenterPage page("sync", &restarted);
        page.show();
        Editor editor;
        QVERIFY(editor.open(page));
        QCOMPARE(editor.device->text(), device);
        QCOMPARE(editor.folders->toPlainText(), folder);
        QCOMPARE(editor.stPort->value(), st.serverPort());
        QCOMPARE(editor.rcPort->value(), rc.serverPort());
        QVERIFY(editor.key->text().isEmpty() && editor.user->text().isEmpty() && editor.password->text().isEmpty());
        QVERIFY(editor.answerForget(QMessageBox::Cancel));
        QCOMPARE(restarted.sync.syncthing().port, st.serverPort());
        QVERIFY(editor.answerForget(QMessageBox::Yes));
        QCOMPARE(restarted.sync.syncthing().port, 0);
        QCOMPARE(restarted.sync.rclone().port, rc.serverPort());
        QVERIFY(editor.open(page));
        editor.tabs->setCurrentIndex(1);
        QVERIFY(editor.answerForget(QMessageBox::Yes));
        QCOMPARE(restarted.sync.rclone().port, 0);
        SyncProvider empty;
        QCOMPARE(empty.syncthing().port, 0);
        QCOMPARE(empty.rclone().port, 0);
    }

    void numericSortAndNavigation_data() {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("theme");
        for (const QString theme : {"System", "Light", "Dark", "OLED"})
            for (const QString language : {"en", "pl"})
                QTest::newRow(qPrintable(language + "-" + theme)) << language << theme;
    }

    void numericSortAndNavigation() {
        QFETCH(QString, language);
        QTranslator translator;
        if (language == "pl") {
            QVERIFY(translator.load(QStringLiteral(LSD_TEST_QM_PATH)));
            QVERIFY(qApp->installTranslator(&translator));
        }
        QLocale::setDefault(language == "pl" ? QLocale::Polish : QLocale::English);
        QFETCH(QString, theme);
        static const auto original = qApp->palette();
        ThemeManager::applyToApplication(theme, original);
        SyncHttpStub st, rc;
        st.response = [&st](int i) {
            const auto request = st.requests.at(i);
            if (request.contains("folder=Projects"))
                return SyncHttpStub::http(R"({"state":"syncing","globalBytes":100000000,"inSyncBytes":9000000,"needBytes":91000000})");
            if (request.contains("folder=Camera"))
                return SyncHttpStub::http(R"({"state":"idle","globalBytes":512000,"inSyncBytes":512000,"needBytes":0,"needTotalItems":0})");
            if (request.contains("folder=Scans"))
                return SyncHttpStub::http(R"({"state":"sync-waiting","globalBytes":12345,"inSyncBytes":0,"needBytes":12345})");
            return SyncHttpStub::http(R"({"state":"scanning","globalBytes":0,"inSyncBytes":0,"needBytes":0})");
        };
        rc.response = [](int i) {
            if (i == 0)
                return SyncHttpStub::http(R"({"bytes":102400,"errors":0,"transferring":[{"name":"sample"}],"checking":["example"]})");
            return SyncHttpStub::http(R"({"runningIds":[1,2],"jobids":[1,2]})", 200, "x-rclone-jobid: 2\r\n");
        };
        SystemCenter center;
        const Sync::SyncthingConfig config{st.serverPort(), {"Projects", "Camera", "Archive", "Scans"}, {}};
        QVERIFY(center.sync.configureSyncthing(config, "test-key"));
        QVERIFY(center.sync.configureRclone({rc.serverPort()}, "test-user", "test-password"));
        QTRY_VERIFY(center.snapshot("sync").lastSuccess.isValid());
        QCOMPARE(st.requests.size(), 4);
        QCOMPARE(rc.requests.size(), 2);

        CenterPage page("sync", &center);
        page.resize(460, 440);
        page.show();
        auto* tree = page.findChild<QTreeWidget*>("centerTable_sync");
        auto* filter = page.findChild<QLineEdit*>();
        QVERIFY(tree && filter);
        const auto projects = tree->findItems("Projects", Qt::MatchRecursive | Qt::MatchStartsWith);
        QCOMPARE(projects.size(), 1);
        auto* group = projects.first()->parent();
        QVERIFY(group);
        QCOMPARE(group->childCount(), 4);
        const auto values = [group] {
            QStringList result;
            for (int i = 0; i < group->childCount(); ++i)
                result.append(group->child(i)->text(2));
            return result;
        };
        tree->sortItems(2, Qt::AscendingOrder);
        QCOMPARE(values(), QStringList({"0%", "9%", "100%", "—"}));
        tree->sortItems(2, Qt::DescendingOrder);
        QCOMPARE(values(), QStringList({"100%", "9%", "0%", "—"}));
        QCOMPARE(group->child(1), projects.first());
        tree->setCurrentItem(group->child(1));
        for (auto* button : page.findChildren<QPushButton*>())
            if (button->text() == CenterPage::tr("Pin / unpin"))
                button->click();
        const auto id = Sync::Sample{Sync::Source::Local, st.serverPort(), "Projects"}.id();
        QVERIFY(center.isFavorite("sync", id));
        const auto pinned = center.overview();
        QCOMPARE(pinned.rows.size(), 1);
        QCOMPARE(pinned.rows.first().id, id);
        QCOMPARE(pinned.rows.first().meta.value("module").toString(), "sync");
        const auto match = center.search("Projects");
        QCOMPARE(match.rows.size(), 1);
        QCOMPARE(match.rows.first().id, id);
        QVERIFY(match.rows.first().cells.last().contains("9%"));
        filter->setText("Camera");
        QVERIFY(projects.first()->isHidden());
        page.selectRecord(match.rows.first().id);
        QVERIFY(filter->text().isEmpty());
        QCOMPARE(tree->currentItem(), projects.first());
        QVERIFY(!tree->currentItem()->isHidden());
        tree->sortItems(2, Qt::AscendingOrder);
        QCOMPARE(values(), QStringList({"0%", "9%", "100%", "—"}));
        QCOMPARE(tree->currentItem(), projects.first());
        QApplication::processEvents();
        QVERIFY(!center.sync.busy());
        QCOMPARE(st.requests.size(), 4);
        QCOMPARE(rc.requests.size(), 2);

        auto* details = page.findChild<QScrollArea*>("syncDetails");
        QVERIFY(details && details->isVisible());
        QVERIFY(!details->geometry().intersects(tree->geometry()));
        QVERIFY(page.rect().contains(details->geometry()));
        const auto capture = qEnvironmentVariable("LSD_CAPTURE_DIR");
        if (!capture.isEmpty()) {
            QVERIFY(QDir().mkpath(capture));
            QVERIFY(page.grab().save(capture + "/sync-compact-" + language + "-" + theme + ".png"));
            page.resize(1460, 670);
            QApplication::processEvents();
            QVERIFY(page.grab().save(capture + "/sync-wide-" + language + "-" + theme + ".png"));
        }

        // Disable while the same identity has another request in flight.
        st.response = {};
        QVERIFY(center.sync.configureSyncthing(config, "replacement-key"));
        QTRY_COMPARE(st.requests.size(), 5);
        QVERIFY(center.sync.busy());
        QSettings().setValue("modules/sync", false);
        center.refresh("sync");
        QVERIFY(!center.sync.busy());
        QVERIFY(center.snapshot("sync").rows.isEmpty());
        QVERIFY(center.search("Projects").rows.isEmpty());
        QVERIFY(center.overview().rows.isEmpty());
        QCOMPARE(tree->topLevelItemCount(), 0);
        QSettings().setValue("modules/sync", true);
        center.refresh("sync");
        QApplication::processEvents();
        QVERIFY(!center.sync.samples().isEmpty());
        for (const auto& sample : center.sync.samples())
            QVERIFY(sample.read == Sync::Read::Locked && !sample.measuredAt.isValid());
        QCOMPARE(st.requests.size(), 5);
        QCOMPARE(rc.requests.size(), 2);
        if (language == "pl")
            qApp->removeTranslator(&translator);
    }

    void mixedInventoryFailure() {
        QSettings settings;
        settings.setValue("modules/systemd", true);
        settings.setValue("modules/mounts", true);
        SyncHttpStub st;
        st.response = [](int) { return SyncHttpStub::http(R"({"state":"syncing","globalBytes":100,"inSyncBytes":9,"needBytes":91})"); };
        SystemCenter center;
        const CenterRecord service{"user:syncthing.service", {"syncthing.service", "active"}, {}, {{"scope", "user"}}};
        const CenterRecord mount{"/synthetic", {"/synthetic", "Mounted", "fuse.rclone"}, {}, {{"path", "/synthetic"}}};
        center.publish("systemd", {"Unit", "State"}, {service});
        center.publish("mounts", {"Path", "State", "Type"}, {mount});
        QVERIFY(center.sync.configureSyncthing({st.serverPort(), {"Projects"}, {}}, "test-key"));
        QTRY_VERIFY(!center.sync.busy() && center.snapshot("sync").lastSuccess.isValid());
        const auto fresh = center.snapshot("sync");
        const auto lookup = [](const CenterSnapshot& snapshot, const QString& id) {
            for (const auto& row : snapshot.rows)
                if (row.id == id)
                    return row;
            return CenterRecord{};
        };
        const auto native = lookup(fresh, center.sync.samples().first().id());
        QCOMPARE(native.cells.value(2), "9%");
        QVERIFY(native.cells.value(4).contains("/db/status"));
        QVERIFY(QDateTime::fromString(native.cells.value(3), Qt::ISODate).isValid());
        QVERIFY(fresh.error.isEmpty());
        center.publish("systemd", {}, {}, "synthetic service failure");
        center.publish("mounts", {}, {}, "synthetic mount failure");
        const auto partial = center.snapshot("sync");
        QVERIFY(partial.error.contains(centerTitle("systemd")) && partial.error.contains(centerTitle("mounts")));
        QCOMPARE(partial.lastSuccess, fresh.lastSuccess);
        QCOMPARE(lookup(partial, native.id).cells, native.cells);
        for (const auto& id : {service.id, mount.id}) {
            const auto before = lookup(fresh, id);
            const auto stale = lookup(partial, id);
            QCOMPARE(stale.cells.value(1), SyncView::tr("Stale · %1").arg(before.cells.value(1)));
            QCOMPARE(stale.cells.value(2), QStringLiteral("—"));
            QCOMPARE(stale.cells.value(3), before.cells.value(3));
            QCOMPARE(stale.cells.value(4), before.cells.value(4));
            QVERIFY(!stale.meta.contains("bytePercent"));
        }
        settings.setValue("modules/systemd", false);
        settings.setValue("modules/mounts", false);
        center.refresh("sync");
        const auto onlyNative = center.snapshot("sync");
        QVERIFY(onlyNative.error.isEmpty());
        QVERIFY(lookup(onlyNative, service.id).id.isEmpty() && lookup(onlyNative, mount.id).id.isEmpty());
        QCOMPARE(lookup(onlyNative, native.id).cells, native.cells);
        QCOMPARE(st.requests.size(), 1);
    }

    void staleValueHasNoCurrentMeter() {
        Sync::Sample sample{Sync::Source::Local, 43210, "Projects"};
        sample.read = Sync::Read::Fresh;
        sample.measuredAt = QDateTime::fromString("2026-02-01T04:05:06Z", Qt::ISODate);
        sample.evidence.state = Sync::State::Active;
        sample.evidence.percent = 9;
        const auto current = SyncView::compose({sample}, {}, {}, {}, {});
        sample.read = Sync::Read::Timeout;
        const auto stale = SyncView::compose({sample}, {}, {}, {}, current.lastSuccess);
        QVERIFY(current.error.isEmpty());
        QCOMPARE(stale.error, SyncView::tr("Incomplete readings from %1").arg("Syncthing"));
        QCOMPARE(stale.lastSuccess, sample.measuredAt);
        QCOMPARE(current.rows.size(), 1);
        QCOMPARE(stale.rows.size(), 1);
        const auto& now = current.rows.first();
        const auto& old = stale.rows.first();
        QCOMPARE(now.cells.value(1), SyncView::tr("Syncing"));
        QCOMPARE(old.cells.value(1), SyncView::tr("Stale · %1").arg(SyncView::tr("Timed out")));
        QCOMPARE(now.cells.value(2), "9%");
        QCOMPARE(now.meta.value("bytePercent").toDouble(), 9.0);
        QCOMPARE(old.cells.value(2), QStringLiteral("—"));
        QVERIFY(!old.meta.contains("bytePercent"));
        QVERIFY(old.cells.value(5).contains(SyncView::tr("Previous byte match: %1").arg("9%")));
        QCOMPARE(old.cells.value(3), "2026-02-01T04:05:06Z");
        QCOMPARE(old.cells.value(4), QStringLiteral("Syncthing /db/status · 127.0.0.1:43210"));
        QCOMPARE(old.cells.mid(3, 2), now.cells.mid(3, 2));
    }
};

int main(int argc, char** argv) {
    QTemporaryDir directory;
    if (!directory.isValid())
        return 1;
    qputenv("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    qputenv("XDG_CONFIG_DIRS", (directory.path() + "/defaults").toUtf8());
    qputenv("XDG_DATA_HOME", (directory.path() + "/data").toUtf8());
    qputenv("XDG_CACHE_HOME", (directory.path() + "/cache").toUtf8());
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    app.setOrganizationName("LocalToolsTests");
    app.setApplicationName("SyncUiTests");
    SyncUiTests test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_sync_ui.moc"
