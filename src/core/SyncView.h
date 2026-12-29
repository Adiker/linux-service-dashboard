#pragma once
#include "../services/SyncProvider.h"
#include "CenterTypes.h"

#include <QCoreApplication>

class SyncView {
    Q_DECLARE_TR_FUNCTIONS(SyncView)
  public:
    static CenterSnapshot compose(const QList<Sync::Sample>& samples, const QVector<CenterRecord>& inventory,
                                  const CenterSnapshot& services, const CenterSnapshot& mounts, QDateTime previousSuccess);

  private:
    static CenterRecord record(const Sync::Sample& sample);
    static QString state(const Sync::Sample& sample);
    static QString details(const Sync::Sample& sample);
};
