#pragma once

#include <QPointer>
#include <QWidget>

class SystemCenter;
class StorageIoPanel;
class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;

class StoragePage : public QWidget {
    Q_OBJECT
  public:
    explicit StoragePage(SystemCenter* center, QWidget* parent = nullptr);
    void selectRecord(const QString& id);

  protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;

  private:
    void render();
    void filter();
    void selectionChanged();
    void details();
    void showTrend();
    void showScan();
    void startScan();
    QPointer<SystemCenter> m_center;
    StorageIoPanel* m_io;
    QTabWidget* m_tabs;
    QTreeWidget *m_mounts, *m_points, *m_results;
    QLineEdit *m_filter, *m_path;
    QPushButton *m_watch, *m_pin, *m_clear, *m_scan, *m_cancel;
    QCheckBox *m_keep, *m_deleted;
    QLabel *m_summary, *m_status, *m_scanStatus;
    QString m_selected, m_pending;
};
