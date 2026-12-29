#include "StoragePage.h"

#include "../core/SystemCenter.h"
#include "StorageIoPanel.h"

#include <QCheckBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr int Numeric = Qt::UserRole + 1;
class MountItem : public QTreeWidgetItem {
  public:
    bool operator<(const QTreeWidgetItem& other) const override {
        const int c = treeWidget()->sortColumn();
        auto a = data(c, Numeric);
        auto b = other.data(c, Numeric);
        if (!a.isValid() && !b.isValid())
            return QTreeWidgetItem::operator<(other);
        if (!a.isValid() || !b.isValid())
            return b.isValid();
        return a == b ? text(0) < other.text(0) : a.toDouble() < b.toDouble();
    }
};

QLabel* label() {
    auto* out = new QLabel;
    out->setTextFormat(Qt::PlainText);
    out->setWordWrap(true);
    out->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return out;
}

QTreeWidget* table(const QString& name, const QString& accessible, const QStringList& headers) {
    auto* out = new QTreeWidget;
    out->setObjectName(name);
    out->setAccessibleName(accessible);
    out->setSelectionBehavior(QAbstractItemView::SelectRows);
    out->setSelectionMode(QAbstractItemView::SingleSelection);
    out->setRootIsDecorated(false);
    out->setAlternatingRowColors(true);
    out->setUniformRowHeights(true);
    out->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    out->setMinimumHeight(58);
    if (!headers.isEmpty())
        out->setHeaderLabels(headers);
    return out;
}

QString bytes(qint64 value) {
    return QLocale().formattedDataSize(value, 2);
}
} // namespace

StoragePage::StoragePage(SystemCenter* center, QWidget* parent) : QWidget(parent), m_center(center) {
    using namespace Storage;
    setProperty("centerModule", "storage");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);
    auto* header = new QHBoxLayout;
    auto* title = label();
    title->setObjectName("pageTitle");
    title->setText(centerTitle("storage"));
    header->addWidget(title, 1);
    auto* help = new QPushButton(tr("Limits"));
    auto* refresh = new QPushButton(tr("Refresh"));
    header->addWidget(help);
    header->addWidget(refresh);
    layout->addLayout(header);
    auto* actions = new QHBoxLayout;
    m_filter = new QLineEdit;
    m_filter->setObjectName("storageFilter");
    m_filter->setPlaceholderText(tr("Filter mounts or devices"));
    m_filter->setAccessibleName(m_filter->placeholderText());
    m_watch = new QPushButton(tr("&Watch"));
    m_watch->setObjectName("storageWatch");
    m_pin = new QPushButton(tr("&Pin"));
    m_pin->setObjectName("storagePin");
    actions->addWidget(m_filter, 1);
    actions->addWidget(m_watch);
    actions->addWidget(m_pin);
    layout->addLayout(actions);
    m_mounts = table("storageMounts", tr("Filesystems"), {});
    m_mounts->setMinimumHeight(110);
    m_mounts->header()->setSortIndicator(0, Qt::AscendingOrder);
    m_mounts->setSortingEnabled(true);
    layout->addWidget(m_mounts, 2);
    m_status = label();
    layout->addWidget(m_status);

    m_tabs = new QTabWidget;
    m_tabs->setObjectName("storageTabs");
    // Give the mount list room even when another tab has a large size hint.
    m_tabs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    m_tabs->setMinimumHeight(216);
    auto* growth = new QWidget;
    auto* box = new QVBoxLayout(growth);
    box->setContentsMargins(6, 4, 6, 4);
    box->setSpacing(4);
    m_summary = label();
    m_summary->setObjectName("storageTrend");
    box->addWidget(m_summary);
    m_points = table("storagePoints", tr("Capacity history"), {tr("Sample"), tr("Available"), tr("Capacity")});
    m_points->setColumnWidth(0, 170);
    m_points->setColumnWidth(1, 150);
    box->addWidget(m_points, 1);
    auto* history = new QHBoxLayout;
    m_keep = new QCheckBox(tr("Keep private history"));
    m_keep->setChecked(QSettings().value("storage/keepHistory", false).toBool());
    m_clear = new QPushButton(tr("Clear history…"));
    history->addWidget(m_keep);
    history->addStretch();
    history->addWidget(m_clear);
    box->addLayout(history);
    m_tabs->addTab(growth, tr("&Growth"));
    m_io = new StorageIoPanel;
    m_tabs->addTab(m_io, tr("Block &I/O"));
    auto* inspect = new QWidget;
    box = new QVBoxLayout(inspect);
    box->setContentsMargins(6, 4, 6, 4);
    box->setSpacing(4);
    auto* pathRow = new QHBoxLayout;
    m_path = new QLineEdit;
    m_path->setObjectName("storagePath");
    m_path->setMaxLength(4095);
    m_path->setPlaceholderText(tr("Relative folder, e.g. var/cache or . for mount root"));
    m_path->setAccessibleName(m_path->placeholderText());
    m_scan = new QPushButton(tr("&Scan"));
    m_scan->setObjectName("storageScan");
    m_cancel = new QPushButton(tr("&Cancel"));
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(m_scan);
    pathRow->addWidget(m_cancel);
    box->addLayout(pathRow);
    m_deleted = new QCheckBox(tr("Include deleted open files on this mount (best effort)"));
    box->addWidget(m_deleted);
    m_scanStatus = label();
    m_scanStatus->setObjectName("storageScanStatus");
    box->addWidget(m_scanStatus);
    m_results = table("storageChildren", tr("Allocated space"), {tr("Immediate folder"), tr("Allocated"), tr("Change")});
    m_results->setColumnWidth(0, 210);
    m_results->setColumnWidth(1, 135);
    m_results->headerItem()->setToolTip(2, tr("Difference for the same folder in two complete scans of this path."));
    box->addWidget(m_results, 1);
    m_tabs->addTab(inspect, tr("In&vestigate"));
    layout->addWidget(m_tabs, 3);

    auto& provider = center->storage;
    connect(refresh, &QPushButton::clicked, &provider, &Provider::refresh);
    connect(help, &QPushButton::clicked, this, [this] {
        QMessageBox::information(
            this, tr("What the measurements mean"),
            tr("Watch samples one selected local filesystem every 5 seconds while visible. Available excludes space withheld from ordinary "
               "users. Low means 5% or less available space or free ext inodes on a writable mount. Aliases share a device. Unsupported "
               "mounts are never probed.\n\n"
               "Growth is the net drop in available space over up to 2 minutes. Estimates require consistent growth for at least 30 "
               "seconds. History is kept in memory unless enabled here. The private file holds up to 180 readings for each of 16 mounts, "
               "pruned after 24 hours on the next write. Turning it off leaves saved history intact.\n\n"
               "A scan ranks up to 20 folders by allocated blocks, counting hard links once. Shared blocks may be counted twice. Links and "
               "nested mounts are skipped. A single scan cannot identify the writer or prove growth. Deleted files are checked separately "
               "for accessible descriptors of your user across the mount."));
    });
    connect(m_filter, &QLineEdit::textChanged, this, &StoragePage::filter);
    connect(m_mounts, &QTreeWidget::itemSelectionChanged, this, &StoragePage::selectionChanged);
    connect(m_pin, &QPushButton::clicked, this, [this] {
        if (!m_selected.isEmpty())
            m_center->toggleFavorite("storage", m_selected);
    });
    connect(m_watch, &QPushButton::clicked, this, [this] {
        auto& p = m_center->storage;
        p.watch(p.watching() == m_selected ? QString() : m_selected);
    });
    connect(m_keep, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("storage/keepHistory", on);
        m_center->storage.watch({});
    });
    connect(m_clear, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("Clear history"), tr("Remove all saved and in-memory capacity history and stop watching?"),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
            m_center->storage.clearHistory();
    });
    connect(&provider, &Provider::cleared, this, [this](bool ok) {
        if (isVisible() && !ok)
            QMessageBox::warning(this, tr("Clear history"), tr("Could not confirm removal of saved history."));
    });
    connect(m_scan, &QPushButton::clicked, this, &StoragePage::startScan);
    connect(m_path, &QLineEdit::textChanged, this, &StoragePage::details);
    connect(m_cancel, &QPushButton::clicked, &provider, &Provider::cancel);
    connect(m_tabs, &QTabWidget::currentChanged, this, &StoragePage::details);
    connect(&provider, &Provider::detailsChanged, this, &StoragePage::details);
    connect(center, &SystemCenter::changed, this, [this](const QString& id) {
        if (isVisible() && (id == "storage" || id == "favorites"))
            render();
    });
}

void StoragePage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    m_center->storage.setActive(true);
    render();
}

void StoragePage::hideEvent(QHideEvent* event) {
    if (m_center)
        m_center->storage.setActive(false);
    QWidget::hideEvent(event);
}

void StoragePage::selectRecord(const QString& id) {
    m_filter->clear();
    m_pending = id;
    render();
}

void StoragePage::render() {
    const auto data = m_center->snapshot("storage");
    const auto wanted = m_pending.isEmpty() ? m_selected : m_pending;
    {
        const QSignalBlocker block(m_mounts);
        m_mounts->setSortingEnabled(false);
        QHash<QString, QTreeWidgetItem*> previous;
        for (int i = 0; i < m_mounts->topLevelItemCount(); ++i) {
            auto* row = m_mounts->topLevelItem(i);
            previous.insert(row->data(0, Qt::UserRole).toString(), row);
        }
        QTreeWidgetItem* selected = nullptr;
        if (!data.headers.isEmpty()) {
            bool first = m_mounts->columnCount() == 1;
            m_mounts->setHeaderLabels(data.headers);
            if (first)
                for (int c = 0; c < data.headers.size(); ++c)
                    m_mounts->setColumnWidth(c, qMax(c == 0 ? 160 : 122, fontMetrics().horizontalAdvance(data.headers[c]) + 36));
        }
        for (const auto& r : data.rows) {
            auto* item = previous.take(r.id);
            if (!item) {
                item = new MountItem;
                item->setData(0, Qt::UserRole, r.id);
                m_mounts->addTopLevelItem(item);
            }
            for (int c = 0; c < r.cells.size(); ++c)
                item->setText(c, r.cells[c]);
            item->setToolTip(0, r.cells.first().toHtmlEscaped());
            const auto v = m_center->storage.reading(r.id).capacity;
            for (int column : {2, 3, 4, 7, 8, 9})
                item->setData(column, Numeric, QVariant());
            if (v.total) {
                item->setData(2, Numeric, v.available);
                item->setData(3, Numeric, double(v.available) / v.total);
                if (v.inodes)
                    item->setData(4, Numeric, double(v.availableInodes) / v.inodes);
                item->setData(7, Numeric, v.total);
                item->setData(8, Numeric, v.free);
                item->setData(9, Numeric, v.free - v.available);
            }
            item->setData(10, Numeric, r.cells.value(10).toInt());
            item->setData(11, Numeric, m_center->storage.reading(r.id).measured.toMSecsSinceEpoch());
            if (r.id == wanted)
                selected = item;
        }
        qDeleteAll(previous);
        m_mounts->setSortingEnabled(true);
        m_mounts->setCurrentItem(selected);
        if (selected) {
            if (!m_pending.isEmpty())
                m_mounts->scrollToItem(selected);
            m_pending.clear();
        }
    }
    filter();
    details();
}

void StoragePage::filter() {
    QSignalBlocker block(m_mounts);
    const auto query = m_filter->text().trimmed();
    for (int i = 0; i < m_mounts->topLevelItemCount(); ++i) {
        auto* item = m_mounts->topLevelItem(i);
        bool show = false;
        for (int c = 0; c < item->columnCount(); ++c)
            show |= item->text(c).contains(query, Qt::CaseInsensitive);
        item->setHidden(!show);
    }
    if (m_mounts->currentItem() && m_mounts->currentItem()->isHidden())
        m_mounts->setCurrentItem(nullptr);
    block.unblock();
    selectionChanged();
}

void StoragePage::selectionChanged() {
    auto* item = m_mounts->currentItem();
    const auto id = item && item->isSelected() && !item->isHidden() ? item->data(0, Qt::UserRole).toString() : QString();
    if (id == m_selected)
        return;
    m_selected = id;
    m_pending.clear();
    m_path->clear();
    m_deleted->setChecked(false);
    auto& p = m_center->storage;
    if (p.scanning())
        p.cancel();
    if (!p.watching().isEmpty())
        p.watch({});
    details();
}

void StoragePage::details() {
    if (!isVisible())
        return;
    auto& p = m_center->storage;
    const auto m = p.mount(m_selected);
    const bool watching = !p.watching().isEmpty();
    m_watch->setEnabled(m.local && (!p.busy() || watching));
    m_watch->setText(watching ? tr("S&top") : tr("&Watch"));
    m_pin->setEnabled(!m.id.isEmpty());
    m_pin->setText(m_center->isFavorite("storage", m_selected) ? tr("&Unpin") : tr("&Pin"));
    m_clear->setEnabled(!p.busy());
    m_keep->setEnabled(!p.busy());
    m_cancel->setEnabled(p.scanning());
    m_scan->setEnabled(m.local && !p.busy() && !m_path->text().isEmpty());
    m_path->setEnabled(!p.scanning());
    m_deleted->setEnabled(!p.scanning());
    const auto r = p.reading(m_selected);
    const auto c = r.capacity;
    QString status;
    if (!p.valid())
        status = m_center->snapshot("storage").error.isEmpty() ? tr("Reading mount list…")
                                                               : tr("Mount list unavailable · cached rows are stale");
    else if (m.id.isEmpty())
        status = tr("Select a local mount to watch or investigate. Remote and automatic mounts are skipped.");
    else if (!m.local)
        status = tr("No safe local probe for this mount.");
    else if (r.state == Storage::ReadingState::Failed || r.state == Storage::ReadingState::TimedOut)
        status = tr("Watch stopped. Mount changed, inaccessible or timed out. Previous values are stale.");
    else if (r.state == Storage::ReadingState::Current) {
        status = tr("%1 available · %2 free · %3 withheld").arg(bytes(c.available), bytes(c.free), bytes(c.free - c.available));
        if (c.inodes)
            status += tr(" · %1 of %2 inodes free").arg(locale().toString(c.availableInodes), locale().toString(c.inodes));
    } else
        status = tr("Watch to sample every 5 s while visible. Other rows show last readings only.");
    if (!m.id.isEmpty()) {
        const auto target = fontMetrics().elidedText(QString::fromUtf8(m.target).simplified(), Qt::ElideMiddle, qMax(120, width() / 3));
        if (m_tabs->currentIndex() == 2 && m.local)
            status = target + " · " + QString::fromLatin1(m.type) + " · " + QString::fromLatin1(m.device);
        else
            status.prepend(target + " · ");
    }
    m_status->setText(status);
    if (m_tabs->currentIndex() == 0)
        showTrend();
    else if (m_tabs->currentIndex() == 1)
        m_io->render(p.io(), QString::fromLatin1(m.device));
    else
        showScan();
}

void StoragePage::showTrend() {
    using namespace Storage;
    const auto& t = m_center->storage.trend();
    QString summary = tr("Watch a filesystem to measure how fast available space changes.");
    if (t.storageError)
        summary = tr("Private history unavailable. Check storage and permissions.");
    else if (t.state == TrendState::Insufficient || t.state == TrendState::Stale)
        summary = t.state == TrendState::Stale ? tr("Samples are no longer comparable. Starting a new trend.")
                                               : tr("Waiting for another sample…");
    else if (t.state == TrendState::Measured || t.state == TrendState::Sustained) {
        summary = tr("Net growth %1 in %2 s · %3/s")
                      .arg(bytes(t.growthBytes), locale().toString(t.seconds, 'f', 1), bytes(qRound64(t.bytesPerSecond)));
        if (t.state == TrendState::Sustained && t.secondsToFull < 60)
            summary += tr(" · If sustained, space may run out in under a minute.");
        else if (t.state == TrendState::Sustained)
            summary +=
                tr(" · If sustained, space may run out in about %1 min.").arg(locale().toString(qMax(1, qRound(t.secondsToFull / 60))));
        else
            summary += tr(" · No reliable estimate");
    }
    m_summary->setText(summary);
    // Keep keyboard selection and the user's place when the newest reading arrives.
    const auto previous = m_points->verticalScrollBar()->value();
    const auto first = m_points->topLevelItem(0);
    if (first && !t.points.isEmpty() && first->data(0, Qt::UserRole).toLongLong() == t.points.last().wallMs)
        return;
    const auto selected = m_points->currentItem() ? m_points->currentItem()->data(0, Qt::UserRole) : QVariant();
    m_points->clear();
    for (auto it = t.points.crbegin(); it != t.points.crend(); ++it) {
        auto* row = new QTreeWidgetItem(
            m_points, {QDateTime::fromMSecsSinceEpoch(it->wallMs).toString("yyyy-MM-dd HH:mm:ss"), bytes(it->available), bytes(it->total)});
        row->setData(0, Qt::UserRole, it->wallMs);
        if (it->wallMs == selected.toLongLong())
            m_points->setCurrentItem(row);
    }
    if (previous > 0)
        m_points->verticalScrollBar()->setValue(previous + 1);
}

void StoragePage::startScan() {
    if (m_path->text() == "." &&
        QMessageBox::question(this, tr("Scan mount root"), tr("Scan from the root of this filesystem within the stated limits?"),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    m_center->storage.investigate(m_selected, m_path->text().toUtf8(), m_deleted->isChecked());
}

void StoragePage::showScan() {
    using namespace Storage;
    const auto& p = m_center->storage;
    m_results->clear();
    if (m_selected.isEmpty() || p.scanId() != m_selected || p.scanPath() != m_path->text()) {
        m_scanStatus->setText(tr("Read-only · 8 levels · 50,000 entries · 5 s. Use a relative directory without links or parent steps."));
        return;
    }
    const auto& r = p.result();
    QString state = tr("Scanning…");
    if (!p.scanning()) {
        switch (r.state) {
        case ScanState::Complete:
            state = tr("Complete");
            break;
        case ScanState::Partial:
            state = tr("Partial");
            break;
        case ScanState::Cancelled:
            state = tr("Cancelled");
            break;
        case ScanState::Unavailable:
            state = tr("Unavailable · check access, path and mount");
            break;
        }
    }
    if (r.timedOut)
        state += tr(" · time limit");
    if (r.entryLimited)
        state += tr(" · entry limit");
    if (r.depthLimited)
        state += tr(" · depth limit");
    if (r.entries || r.state == ScanState::Complete)
        state += tr(" · %1 entries · %2 errors · %3 skipped · direct files %4")
                     .arg(r.entries)
                     .arg(r.errors)
                     .arg(r.skipped)
                     .arg(bytes(r.directBytes));
    if (r.deletedChecked || r.deletedPartial) {
        if (r.deletedFiles)
            state += tr(" · deleted open ≥ %1 (%2 files)").arg(bytes(r.deletedBytes)).arg(r.deletedFiles);
        else
            state += tr(" · no deleted files confirmed");
        if (r.deletedPartial)
            state += tr(" · incomplete access");
    }
    m_scanStatus->setText(state + " · " + p.scanPath().left(160));
    for (const auto& row : r.rows) {
        QString delta = "—";
        if (row.change)
            delta = (*row.change > 0 ? "+" : "") + bytes(*row.change);
        new QTreeWidgetItem(m_results, {QString::fromUtf8(row.name), bytes(row.bytes), delta});
    }
}
