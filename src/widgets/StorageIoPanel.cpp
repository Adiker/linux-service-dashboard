#include "StorageIoPanel.h"

#include "../services/StorageIo.h"

#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum Column { Device, Layer, Read, Write, Busy, Queue, ReadOps, WriteOps };
constexpr int SortValue = Qt::UserRole + 1;

class DeviceItem final : public QTreeWidgetItem {
  public:
    bool operator<(const QTreeWidgetItem& other) const override {
        const auto column = treeWidget()->sortColumn();
        if (column < Read)
            return QTreeWidgetItem::operator<(other);
        const auto left = data(column, SortValue).toDouble();
        const auto right = other.data(column, SortValue).toDouble();
        return left == right ? text(Device) < other.text(Device) : left < right;
    }
};

} // namespace

StorageIoPanel::StorageIoPanel(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    auto* line = new QHBoxLayout;
    m_pressure = new QLabel;
    m_pressure->setObjectName("storagePsi");
    m_pressure->setTextFormat(Qt::PlainText);
    m_pressure->setWordWrap(true);
    line->addWidget(m_pressure, 1);
    auto* help = new QPushButton(tr("Metrics"));
    line->addWidget(help);
    layout->addLayout(line);
    connect(help, &QPushButton::clicked, this, [this] {
        const auto text =
            QStringList{tr("System PSI shows the percentage of time spent waiting for I/O over the last 10 seconds. Some means at least "
                           "one task stalled. Full means all non-idle tasks stalled together."),
                        tr("Rows show completed reads and writes in bytes and operations per second. A partition, a mapped device and its "
                           "backing disk may count the same work. Do not add rows together."),
                        tr("Busy estimates the share of the interval with I/O in progress. Kernel timing can miss activity. Queue is "
                           "weighted I/O time divided by elapsed time, an estimate of average outstanding requests."),
                        tr("A busy device alone does not establish a bottleneck or identify a process. The selected filesystem matches by "
                           "major and minor device number only. A dash means no reliable measurement.")}
                .join("\n\n");
        QMessageBox::information(this, tr("Reading I/O metrics"), text);
    });

    m_status = new QLabel;
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    m_table = new QTreeWidget;
    m_table->setObjectName("storageIoTable");
    m_table->setAccessibleName(tr("Block device activity"));
    m_table->setHeaderLabels(
        {tr("Device"), tr("Layer"), tr("Read"), tr("Write"), tr("Busy"), tr("Queue"), tr("Read ops/s"), tr("Write ops/s")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setRootIsDecorated(false);
    m_table->setAlternatingRowColors(true);
    m_table->setUniformRowHeights(true);
    m_table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_table->header()->setStretchLastSection(false);
    m_table->header()->setSectionsMovable(true);
    for (int i = 0; i < m_table->columnCount(); ++i) {
        const auto metrics = m_table->fontMetrics();
        const auto width = metrics.horizontalAdvance(i <= Write ? "999.99 MiB/s" : "99.99 %") + 16;
        m_table->setColumnWidth(i, qMax(width, metrics.horizontalAdvance(m_table->headerItem()->text(i)) + 34));
    }
    m_table->header()->setSortIndicator(Write, Qt::DescendingOrder);
    m_table->setSortingEnabled(true);
    layout->addWidget(m_table, 1);
}

void StorageIoPanel::render(const Storage::IoReport& report, const QString& selectedDevice) {
    const auto number = [this](double value) { return locale().toString(value, value > 0 && value < 0.01 ? 'g' : 'f', 2); };
    const auto percent = [&](std::optional<double> value) { return value ? tr("%1 %").arg(number(*value)) : tr("—"); };
    const auto rate = [&](double value) {
        if (value >= 1024 * 1024)
            return tr("%1 MiB/s").arg(number(value / (1024 * 1024)));
        if (value >= 1024)
            return tr("%1 KiB/s").arg(number(value / 1024));
        return tr("%1 B/s").arg(number(value));
    };
    m_pressure->setText(tr("System PSI · 10 s    Some %1    Full %2").arg(percent(report.some10), percent(report.full10)));

    // Keep item pointers stable as rates change. Follow the filesystem once, then
    // leave keyboard selection and scrolling under the user's control.
    QHash<QString, QTreeWidgetItem*> previous;
    for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
        auto* item = m_table->topLevelItem(i);
        previous.insert(item->data(Device, Qt::UserRole).toString(), item);
    }
    QTreeWidgetItem* match = nullptr;
    m_table->setSortingEnabled(false);
    for (const auto& row : report.rows) {
        auto* item = previous.take(row.device);
        if (item && item->text(Device) != row.name) {
            delete item;
            item = nullptr;
        }
        if (!item) {
            item = new DeviceItem;
            item->setData(Device, Qt::UserRole, row.device);
            item->setText(Device, row.name);
            item->setToolTip(Device, row.device.toHtmlEscaped());
            for (int i = Read; i <= WriteOps; ++i)
                item->setTextAlignment(i, Qt::AlignRight | Qt::AlignVCenter);
            m_table->addTopLevelItem(item);
        }
        auto font = m_table->font();
        font.setBold(row.device == selectedDevice);
        item->setFont(Device, font);
        if (row.device == selectedDevice)
            match = item;
        using Storage::IoKind;
        switch (row.kind) {
        case IoKind::Disk:
            item->setText(Layer, tr("Disk"));
            break;
        case IoKind::Partition:
            item->setText(Layer, tr("Partition"));
            break;
        case IoKind::Mapper:
            item->setText(Layer, tr("Mapped"));
            break;
        case IoKind::Zram:
            item->setText(Layer, tr("zram"));
            break;
        case IoKind::Virtual:
            item->setText(Layer, tr("Virtual"));
            break;
        case IoKind::Unknown:
            item->setText(Layer, tr("Unknown"));
            break;
        }
        auto metric = [&](int column, std::optional<double> value) {
            item->setData(column, SortValue, value.value_or(-1));
            if (!value)
                item->setText(column, tr("—"));
            else if (column == Busy)
                item->setText(column, percent(value));
            else
                item->setText(column, column == Read || column == Write ? rate(*value) : number(*value));
        };
        metric(Read, row.readBps);
        metric(Write, row.writeBps);
        metric(Busy, row.busyPercent);
        metric(Queue, row.queueDepth);
        metric(ReadOps, row.readOps);
        metric(WriteOps, row.writeOps);
        using Storage::IoState;
        switch (row.state) {
        case IoState::WarmingUp:
            item->setText(Read, tr("Sampling…"));
            break;
        case IoState::Reset:
            item->setText(Read, tr("Reset"));
            break;
        case IoState::Unavailable:
            item->setText(Read, tr("Unavailable"));
            break;
        case IoState::Ready:
            break;
        }
    }
    qDeleteAll(previous);
    m_table->setSortingEnabled(true);
    if (match && selectedDevice != m_followed) {
        m_table->setCurrentItem(match);
        m_table->scrollToItem(match);
    }
    m_followed = match ? selectedDevice : QString();
    QStringList status;
    if (report.rows.isEmpty())
        status << tr("Block statistics unavailable");
    else if (report.partial)
        status << tr("Partial data");
    if (match)
        status << tr("Selected filesystem · %1 · %2").arg(selectedDevice, match->text(Device));
    else if (!selectedDevice.isEmpty())
        status << tr("No device match for %1").arg(selectedDevice);
    m_status->setText(status.join("   ·   "));
    m_status->setVisible(!status.isEmpty());
}
