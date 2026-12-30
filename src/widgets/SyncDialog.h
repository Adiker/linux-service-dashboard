#pragma once

#include <QDialog>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class SystemCenter;

class SyncDialog : public QDialog {
    Q_OBJECT

  public:
    explicit SyncDialog(SystemCenter* center, QWidget* parent = nullptr);

  private:
    void updateActions();
    void save();
    void forget();
    void invalid(QWidget* field, const QString& message);

    SystemCenter* m_center;
    QTabWidget* m_tabs;
    QSpinBox* m_syncthingPort;
    QPlainTextEdit* m_folders;
    QLineEdit* m_device;
    QLineEdit* m_key;
    QSpinBox* m_rclonePort;
    QLineEdit* m_user;
    QLineEdit* m_password;
    QLabel* m_status;
    QPushButton* m_forget;
};
