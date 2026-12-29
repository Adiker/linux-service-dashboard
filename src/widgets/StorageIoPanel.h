#pragma once

#include <QWidget>

namespace Storage {
struct IoReport;
}

class QLabel;
class QTreeWidget;

class StorageIoPanel : public QWidget {
    Q_OBJECT
  public:
    explicit StorageIoPanel(QWidget* parent = nullptr);
    void render(const Storage::IoReport& report, const QString& selectedDevice);

  private:
    QLabel* m_pressure;
    QLabel* m_status;
    QTreeWidget* m_table;
    QString m_followed;
};
