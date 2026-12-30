#pragma once

#include "IncidentTimeline.h"

namespace Incidents {
// Immutable projection. Saving uses exactly the bytes that were reviewed.
class Report {
  public:
    Report(const Timeline& timeline, bool partial);
    const QByteArray& json() const { return m_json; }
    bool save(const QString& path) const;

  private:
    QByteArray m_json;
};
} // namespace Incidents
