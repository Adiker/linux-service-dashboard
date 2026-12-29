#pragma once

#include "../services/IncidentProvider.h"

#include <QPointer>
#include <QScrollArea>

class IncidentModel;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSortFilterProxyModel;
class QTableView;
class SystemCenter;

class IncidentPage final : public QScrollArea {
    Q_OBJECT
  public:
    explicit IncidentPage(SystemCenter* center, QWidget* parent = nullptr);

  signals:
    void navigate(const QString& module, const QString& id);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    void resetQuery();
    QDateTime presetEnd() const;
    void prepareRange();
    void setBusy(bool busy);
    void read();
    void displayBoots(const QVector<Incidents::Boot>& boots, const QString& warning);
    void displayTimeline(const Incidents::Timeline& timeline, const QString& warning);
    void filter();
    void select();
    void preview();

    QPointer<IncidentProvider> m_provider;
    IncidentModel* m_model;
    QSortFilterProxyModel* m_proxy;
    QComboBox *m_boot, *m_range, *m_kind;
    QDateTimeEdit *m_from, *m_to;
    QWidget* m_custom;
    QPushButton *m_list, *m_read, *m_cancel, *m_export, *m_evidence, *m_open;
    QLabel* m_summary;
    QTableView* m_table;
    QPlainTextEdit* m_details;
    QString m_target;
    bool m_partial = false;
};
