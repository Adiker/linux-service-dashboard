#include "IncidentPage.h"

#include "../core/SystemCenter.h"
#include "../services/IncidentReport.h"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QTableView>
#include <QVBoxLayout>
#include <algorithm>

using Incidents::Kind;

namespace {
QString label(Kind kind) {
    switch (kind) {
    case Kind::KernelOom:
        return IncidentPage::tr("Kernel OOM");
    case Kind::Oomd:
        return IncidentPage::tr("systemd-oomd");
    case Kind::GpuHang:
        return IncidentPage::tr("GPU hang / timeout");
    case Kind::GpuReset:
        return IncidentPage::tr("GPU reset");
    case Kind::GpuLost:
        return IncidentPage::tr("GPU device lost");
    case Kind::IoError:
        return IncidentPage::tr("I/O error");
    case Kind::Nvme:
        return IncidentPage::tr("NVMe controller / device");
    case Kind::Ata:
        return IncidentPage::tr("ATA link / device");
    case Kind::UsbReset:
        return IncidentPage::tr("USB reset");
    case Kind::UsbDisconnect:
        return IncidentPage::tr("USB disconnect");
    case Kind::NoSpace:
        return IncidentPage::tr("ENOSPC reported");
    case Kind::MountFailure:
        return IncidentPage::tr("Mount failed");
    case Kind::ServiceFailure:
        return IncidentPage::tr("Service failed");
    case Kind::ServiceRestart:
        return IncidentPage::tr("Restart scheduled");
    case Kind::ServiceExit:
        return IncidentPage::tr("Process exit / signal");
    case Kind::Segfault:
        return IncidentPage::tr("Segmentation fault");
    case Kind::Boot:
        return IncidentPage::tr("Boot marker");
    case Kind::UncleanShutdown:
        return IncidentPage::tr("Journal corruption or unclean close");
    case Kind::KernelStall:
        return IncidentPage::tr("Kernel lockup / blocked task");
    case Kind::KernelPanic:
        return IncidentPage::tr("Kernel panic");
    case Kind::Count:
        break;
    }
    return {};
}

struct FollowUp {
    QString module, guidance;
};

FollowUp followUp(Kind kind) {
    switch (kind) {
    case Kind::KernelOom:
        return {"metrics", IncidentPage::tr("Check the victim and cgroup limits. A local limit can trigger kernel OOM.")};
    case Kind::Oomd:
        return {"systemd", IncidentPage::tr("Check the affected cgroup and pressure policy. systemd-oomd acts in userspace.")};
    case Kind::GpuHang:
    case Kind::GpuReset:
    case Kind::GpuLost:
        return {"metrics", IncidentPage::tr(
                               "Compare driver, firmware and surrounding DRM messages. A reset alone cannot establish hardware failure.")};
    case Kind::UsbReset:
    case Kind::UsbDisconnect:
        return {"usb", IncidentPage::tr("Check port, power and physical removal. Disconnects can be intentional.")};
    case Kind::IoError:
    case Kind::Nvme:
    case Kind::Ata:
        return {"smart",
                IncidentPage::tr("Confirm device identity and check SMART manually. Link errors can also involve cabling or power.")};
    case Kind::MountFailure:
        return {"mounts", IncidentPage::tr("Check source availability and mount configuration.")};
    case Kind::NoSpace:
        return {"storage", IncidentPage::tr("Check free blocks, inodes and resource limits. ENOSPC can also refer to inotify watches.")};
    case Kind::KernelStall:
    case Kind::KernelPanic:
        return {"events", IncidentPage::tr("Check the surrounding kernel stack trace, watchdog reports and any saved crash dump.")};
    case Kind::Boot:
    case Kind::UncleanShutdown:
        return {"events",
                IncidentPage::tr(
                    "Compare the previous boot's final entries with shutdown records. Gaps or journal damage cannot prove a crash.")};
    default:
        return {"systemd", IncidentPage::tr("Check the service scope, exit status, restart policy and any core dump.")};
    }
}

QString localTime(qint64 us) {
    return QDateTime::fromMSecsSinceEpoch(us / 1000).toString("yyyy-MM-dd HH:mm:ss.zzz t");
}
} // namespace

// Keep the full set in monotonic order. Only visible cells need formatted dates.
class IncidentModel final : public QAbstractTableModel {
  public:
    using QAbstractTableModel::QAbstractTableModel;
    Incidents::Timeline timeline;
    void replace(const Incidents::Timeline& next) {
        beginResetModel();
        timeline = next;
        endResetModel();
    }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(timeline.groups.size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 5; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
            return {};
        return QStringList{IncidentPage::tr("First (local time)"), IncidentPage::tr("Type"), IncidentPage::tr("Count"),
                           IncidentPage::tr("Source"), IncidentPage::tr("Last (local time)")}
            .value(section);
    }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::UserRole && role != Qt::UserRole + 1))
            return {};
        const auto& group = timeline.groups.at(index.row());
        if (role == Qt::UserRole + 1)
            return int(group.kind);
        switch (index.column()) {
        case 0:
            return role == Qt::UserRole ? QVariant(group.firstMonoUs) : QVariant(localTime(group.firstUs));
        case 1:
            return label(group.kind);
        case 2:
            return group.count;
        case 3:
            return group.source;
        case 4:
            return role == Qt::UserRole ? QVariant(group.lastMonoUs) : QVariant(localTime(group.lastUs));
        }
        return {};
    }
};

IncidentPage::IncidentPage(SystemCenter* center, QWidget* parent) : QScrollArea(parent), m_provider(&center->incidents) {
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    auto* header = new QHBoxLayout;
    auto* title = new QLabel(centerTitle("incidents"));
    title->setObjectName("pageTitle");
    title->setWordWrap(true);
    header->addWidget(title, 1);
    m_export = new QPushButton(tr("Preview JSON…"));
    m_export->setObjectName("incidentExport");
    header->addWidget(m_export);
    layout->addLayout(header);

    auto* bootRow = new QHBoxLayout;
    m_boot = new QComboBox;
    m_boot->setObjectName("incidentBoot");
    m_boot->setAccessibleName(tr("Boot"));
    m_boot->addItem(tr("Current boot"));
    m_boot->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_boot->setMinimumContentsLength(12);
    m_list = new QPushButton(tr("List boots"));
    m_list->setObjectName("incidentList");
    bootRow->addWidget(m_boot, 1);
    bootRow->addWidget(m_list);
    layout->addLayout(bootRow);

    auto* rangeRow = new QHBoxLayout;
    m_range = new QComboBox;
    m_range->setObjectName("incidentRange");
    m_range->setAccessibleName(tr("Time range"));
    m_range->addItem(tr("Last 15 minutes"), 900);
    m_range->addItem(tr("Last hour"), 3600);
    m_range->addItem(tr("Last 24 hours"), 86400);
    m_range->addItem(tr("Custom (local time)"), 0);
    m_range->setCurrentIndex(1);
    m_read = new QPushButton(tr("&Read journal"));
    m_read->setObjectName("incidentRead");
    m_cancel = new QPushButton(tr("Cancel"));
    m_cancel->setObjectName("incidentCancel");
    rangeRow->addWidget(m_range, 1);
    rangeRow->addWidget(m_read);
    rangeRow->addWidget(m_cancel);
    layout->addLayout(rangeRow);
    m_custom = new QWidget;
    auto* times = new QHBoxLayout(m_custom);
    times->setContentsMargins(0, 0, 0, 0);
    const auto now = QDateTime::currentDateTime();
    m_from = new QDateTimeEdit(now.addSecs(-3600));
    m_to = new QDateTimeEdit(now);
    m_from->setObjectName("incidentFrom");
    m_to->setObjectName("incidentTo");
    m_from->setAccessibleName(tr("From (local time)"));
    m_to->setAccessibleName(tr("Until (local time)"));
    for (auto* editor : {m_from, m_to}) {
        editor->setCalendarPopup(true);
        editor->setDisplayFormat("yyyy-MM-dd HH:mm:ss");
        times->addWidget(editor, 1);
    }
    layout->addWidget(m_custom);
    m_summary = new QLabel;
    m_summary->setObjectName("incidentSummary");
    m_summary->setTextFormat(Qt::PlainText);
    m_summary->setWordWrap(true);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(m_summary);

    auto* filterRow = new QHBoxLayout;
    m_kind = new QComboBox;
    m_kind->setObjectName("incidentKind");
    m_kind->setAccessibleName(tr("Filter by type"));
    m_kind->addItem(tr("All types"), -1);
    for (int i = 0; i < int(Kind::Count); ++i)
        m_kind->addItem(label(Kind(i)), i);
    m_kind->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_kind->setMinimumContentsLength(10);
    filterRow->addWidget(m_kind, 1);
    m_evidence = new QPushButton(tr("&Evidence"));
    m_evidence->setObjectName("incidentEvidence");
    filterRow->addWidget(m_evidence);
    m_open = new QPushButton(tr("Open module"));
    m_open->setObjectName("incidentOpen");
    filterRow->addWidget(m_open);
    layout->addLayout(filterRow);

    auto* split = new QSplitter(Qt::Vertical);
    split->setChildrenCollapsible(false);
    m_model = new IncidentModel(this);
    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setSortRole(Qt::UserRole);
    m_proxy->setFilterRole(Qt::UserRole + 1);
    m_table = new QTableView;
    m_table->setObjectName("incidentTable");
    m_table->setAccessibleName(tr("Timeline (Ctrl+Up / Ctrl+Down for boot order)"));
    m_table->setModel(m_proxy);
    m_table->horizontalHeader()->setToolTip(m_table->accessibleName());
    m_table->verticalHeader()->hide();
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setAlternatingRowColors(true);
    m_table->setWordWrap(false);
    m_table->setMinimumHeight(115);
    m_table->setSortingEnabled(true);
    m_table->sortByColumn(0, Qt::DescendingOrder);
    const int unit = fontMetrics().horizontalAdvance("0");
    m_table->setColumnWidth(0, unit * 27);
    m_table->setColumnWidth(1, unit * 23);
    m_table->setColumnWidth(2, unit * 10);
    m_table->setColumnWidth(3, unit * 24);
    m_table->setColumnWidth(4, unit * 27);
    for (const auto order : {Qt::AscendingOrder, Qt::DescendingOrder}) {
        auto* shortcut = new QShortcut(order == Qt::AscendingOrder ? QKeySequence("Ctrl+Up") : QKeySequence("Ctrl+Down"), m_table);
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, order] { m_table->sortByColumn(0, order); });
    }
    m_details = new QPlainTextEdit;
    m_details->setObjectName("incidentDetails");
    m_details->setAccessibleName(tr("Evidence and next checks"));
    m_details->setReadOnly(true);
    m_details->setTabChangesFocus(true);
    m_details->setMinimumHeight(115);
    split->addWidget(m_table);
    split->addWidget(m_details);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 2);
    layout->addWidget(split, 1);
    setWidget(body);

    connect(m_list, &QPushButton::clicked, this, [this] {
        if (!centerModuleEnabled("incidents") || !isVisible())
            return;
        resetQuery();
        setBusy(true);
        m_provider->listBoots();
    });
    connect(m_read, &QPushButton::clicked, this, &IncidentPage::read);
    connect(m_cancel, &QPushButton::clicked, this, &IncidentPage::resetQuery);
    connect(m_range, &QComboBox::currentIndexChanged, this, &IncidentPage::prepareRange);
    connect(m_boot, &QComboBox::currentIndexChanged, this, &IncidentPage::prepareRange);
    for (auto* editor : {m_from, m_to})
        connect(editor, &QDateTimeEdit::dateTimeChanged, this, &IncidentPage::resetQuery);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &IncidentPage::filter);
    connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this, &IncidentPage::select);
    const auto showEvidence = [this] {
        m_details->setFocus();
        ensureWidgetVisible(m_details);
    };
    connect(m_table, &QTableView::activated, this, showEvidence);
    connect(m_evidence, &QPushButton::clicked, this, showEvidence);
    connect(m_export, &QPushButton::clicked, this, &IncidentPage::preview);
    connect(m_open, &QPushButton::clicked, this, [this] {
        if (!m_target.isEmpty() && centerModuleEnabled(m_target))
            emit navigate(m_target, {});
    });
    connect(m_provider, &IncidentProvider::bootsReady, this, &IncidentPage::displayBoots);
    connect(m_provider, &IncidentProvider::timelineReady, this, &IncidentPage::displayTimeline);
    resetQuery();
}

void IncidentPage::showEvent(QShowEvent* event) {
    QScrollArea::showEvent(event);
    // The target may have been toggled in Settings while this evidence was hidden.
    m_open->setEnabled(!m_target.isEmpty() && centerModuleEnabled(m_target));
}

void IncidentPage::hideEvent(QHideEvent* event) {
    if (m_provider && m_provider->busy())
        resetQuery();
    QScrollArea::hideEvent(event);
}

void IncidentPage::setBusy(bool busy) {
    m_cancel->setEnabled(busy);
    m_list->setEnabled(!busy);
    m_read->setEnabled(!busy);
    m_export->setEnabled(!busy && !m_model->timeline.groups.isEmpty());
    if (busy)
        m_summary->setText(tr("Reading the local journal…"));
}

void IncidentPage::resetQuery() {
    m_provider->cancel();
    m_model->replace({});
    m_custom->setVisible(m_range->currentData().toInt() == 0);
    setBusy(false);
    select();
    m_summary->setText(m_boot->currentIndex() == 0 ? tr("Read on demand. List boots to investigate an earlier session.")
                                                   : tr("Presets end at the last available entry of this boot."));
}

QDateTime IncidentPage::presetEnd() const {
    if (m_boot->currentIndex() == 0)
        return QDateTime::currentDateTime();
    return m_boot->currentData(Qt::UserRole + 1).toDateTime().toLocalTime();
}

void IncidentPage::prepareRange() {
    // When investigating another boot, start the editors at its last visible hour.
    if (m_range->currentData().toInt() == 0) {
        const QSignalBlocker from(m_from), to(m_to);
        const auto end = presetEnd();
        m_from->setDateTime(end.addSecs(-3600));
        m_to->setDateTime(end);
    }
    resetQuery();
}

void IncidentPage::read() {
    if (!centerModuleEnabled("incidents") || !isVisible())
        return;
    resetQuery();
    const auto seconds = m_range->currentData().toInt();
    const auto end = presetEnd();
    const auto since = seconds ? end.addSecs(-seconds) : m_from->dateTime();
    const auto until = seconds ? end : m_to->dateTime();
    if (!since.isValid() || !until.isValid() || since > until || since.toSecsSinceEpoch() < 0) {
        m_summary->setText(tr("Check the time range. Start must precede end."));
        return;
    }
    setBusy(true);
    m_provider->read(m_boot->currentData().toString(), since, until);
}

void IncidentPage::displayBoots(const QVector<Incidents::Boot>& boots, const QString& warning) {
    const QSignalBlocker block(m_boot);
    const auto previous = m_boot->currentData();
    m_boot->clear();
    m_boot->addItem(tr("Current boot"));
    for (const auto& boot : boots) {
        if (boot.index == 0)
            continue; // Current boot uses a live end time, not the timestamp cached at listing.
        const auto text =
            tr("Boot %1 · %2 · %3").arg(boot.index).arg(boot.end.toLocalTime().toString("yyyy-MM-dd HH:mm:ss t"), boot.id.left(8));
        m_boot->addItem(text, boot.id);
        m_boot->setItemData(m_boot->count() - 1, boot.end, Qt::UserRole + 1);
        m_boot->setItemData(m_boot->count() - 1, boot.id, Qt::ToolTipRole);
    }
    m_boot->setCurrentIndex(qMax(0, m_boot->findData(previous)));
    if (previous != m_boot->currentData())
        prepareRange();
    setBusy(false);
    m_summary->setText(warning.isEmpty() ? (m_boot->count() == 1 ? tr("No earlier boot is visible. Check access and journal retention.")
                                                                 : tr("Choose a boot. Dates show the last visible entry in local time."))
                                         : warning);
}

void IncidentPage::displayTimeline(const Incidents::Timeline& timeline, const QString& warning) {
    if (!isVisible() || !centerModuleEnabled("incidents")) {
        resetQuery();
        return;
    }
    m_partial = !warning.isEmpty();
    m_model->replace(timeline);
    setBusy(false);
    QStringList lines;
    if (m_partial)
        lines << warning;
    lines << tr("Read %1 · records %2 · groups %3")
                 .arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss t"))
                 .arg(timeline.records)
                 .arg(timeline.groups.size());
    if (timeline.skipped || timeline.clipped || timeline.duplicates)
        lines << tr("Skipped %1 · shortened %2 · duplicates %3").arg(timeline.skipped).arg(timeline.clipped).arg(timeline.duplicates);
    QMap<Kind, int> counts;
    for (const auto& group : timeline.groups)
        counts[group.kind] += group.count;
    auto kinds = counts.keys();
    std::stable_sort(kinds.begin(), kinds.end(), [&](Kind a, Kind b) { return counts.value(a) > counts.value(b); });
    QStringList frequent;
    for (const auto kind : kinds.first(qMin<qsizetype>(kinds.size(), 3)))
        frequent << tr("%1 × %2").arg(label(kind)).arg(counts.value(kind));
    if (frequent.isEmpty())
        lines << (timeline.records ? tr("No matching markers. Try another range or boot.") : tr("No readable records in this range."));
    else
        lines << tr("Most frequent: %1").arg(frequent.join(" · "));
    lines << tr("Only readable entries are shown. Missing records cannot rule out a failure.");
    m_summary->setText(lines.join('\n'));
    filter();
}

void IncidentPage::filter() {
    const int kind = m_kind->currentData().toInt();
    m_proxy->setFilterRegularExpression(kind < 0 ? QString() : QString("^%1$").arg(kind));
    if (m_proxy->rowCount())
        m_table->setCurrentIndex(m_proxy->index(0, 0));
    select();
}

void IncidentPage::select() {
    const auto index = m_proxy->mapToSource(m_table->currentIndex());
    const auto& groups = m_model->timeline.groups;
    m_evidence->setEnabled(index.isValid());
    if (!index.isValid()) {
        m_details->setPlainText(groups.isEmpty() ? tr("Select an event to inspect the local evidence and nearby events.")
                                                 : tr("No events of this type. Clear the type filter."));
        m_open->setText(tr("Open module"));
        m_open->setEnabled(false);
        m_target.clear();
        return;
    }
    const auto& group = groups.at(index.row());
    const auto next = followUp(group.kind);
    m_target = next.module;
    m_open->setText(tr("Open %1").arg(centerTitle(m_target)));
    m_open->setEnabled(centerModuleEnabled(m_target));
    QStringList details;
    details << tr("%1 × %2 · %3").arg(label(group.kind)).arg(group.count).arg(group.source)
            << tr("First %1 · last %2").arg(localTime(group.firstUs), localTime(group.lastUs)) << next.guidance << tr("First journal entry")
            << group.firstMessage << QString() << tr("Nearby types (±3 min) show timing only, not causation.");
    const auto nearby = Incidents::neighbors(groups, index.row());
    if (nearby.isEmpty())
        details << tr("No other type in the available window.");
    for (const auto row : nearby) {
        const auto& other = groups.at(row);
        details << tr("%1 · %2 × %3 · %4").arg(localTime(other.firstUs), label(other.kind)).arg(other.count).arg(other.source);
    }
    details << QString() << tr("Boot ID %1 · monotonic %2–%3 µs").arg(group.bootId).arg(group.firstMonoUs).arg(group.lastMonoUs)
            << tr("Cursor %1").arg(group.firstCursor);
    if (group.count > 1)
        details << QString() << tr("Last journal entry") << group.lastMessage << tr("Cursor %1").arg(group.lastCursor);
    m_details->setPlainText(details.join('\n'));
    m_details->verticalScrollBar()->setValue(0);
}

void IncidentPage::preview() {
    if (m_model->timeline.groups.isEmpty())
        return;
    const Incidents::Report report(m_model->timeline, m_partial);
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Timeline export preview"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* note = new QLabel(tr("All types from this read. Exact timestamps are included. Review before sharing."));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* preview = new QPlainTextEdit;
    preview->setReadOnly(true);
    preview->setLineWrapMode(QPlainTextEdit::NoWrap);
    preview->setPlainText(QString::fromUtf8(report.json()));
    layout->addWidget(preview);
    auto* buttons = new QDialogButtonBox;
    buttons->addButton(tr("Save JSON…"), QDialogButtonBox::AcceptRole);
    buttons->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(640, 440);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const auto path = QFileDialog::getSaveFileName(this, tr("Save timeline"), "incidents.json", tr("JSON files (*.json)"));
    if (path.isEmpty())
        return;
    if (!report.save(path))
        QMessageBox::warning(this, tr("Save timeline"), tr("Could not save the private report."));
}
