#pragma once

#include <cstdint>

#include "CrossPointPosition.h"

enum class ProgressComparison : uint8_t { LocalAhead, Synchronized, RemoteAhead, Unknown };

enum class RemoteRecordChoice : uint8_t { Primary, Alternate };

ProgressComparison compareProgress(const CrossPointPosition& local, float localPercentage,
                                   const CrossPointPosition& remote, float remotePercentage);

RemoteRecordChoice selectRemoteRecord(const CrossPointPosition& primary, float primaryPercentage,
                                      const CrossPointPosition& alternate, float alternatePercentage);

// Percentage scaling and alternate document IDs require an explicit Apply Remote.
inline ProgressComparison smartComparison(const CrossPointPosition& local, float localPercentage,
                                          const CrossPointPosition& remote, float remotePercentage, bool primary) {
  const auto comparison = compareProgress(local, localPercentage, remote, remotePercentage);
  if (comparison != ProgressComparison::RemoteAhead) return comparison;
  const auto mapped = [](const CrossPointPosition& p) {
    return p.hasResolvedSpineIndex && p.hasMappedPage && p.spineIndex >= 0 && p.pageNumber >= 0 &&
           p.pageNumber < p.totalPages;
  };
  if (!primary || !mapped(local) || !mapped(remote)) return ProgressComparison::Unknown;
  if (remote.spineIndex == local.spineIndex && remote.pageNumber <= local.pageNumber)
    return ProgressComparison::Unknown;
  return comparison;
}
