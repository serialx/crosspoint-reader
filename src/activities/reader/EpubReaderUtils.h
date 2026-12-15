#pragma once

#include <Epub.h>
#include <Epub/PageLink.h>
#include <Logging.h>
#include <xp_ui_reader.h>

#include <algorithm>
#include <optional>
#include <span>

#include "ProgressFile.h"

namespace EpubReaderUtils {

// Persists reader progress for an EPUB to its cache directory. Returns true on success.
inline bool saveProgress(const Epub& epub, int spineIndex, int pageNumber, int pageCount,
                         std::optional<uint32_t> visibleTextOffset = std::nullopt) {
  uint8_t data[10];
  const uint32_t dataSize = xp_ui_reader_progress_encode(
      spineIndex, pageNumber, pageCount, visibleTextOffset.has_value(), visibleTextOffset.value_or(0), data);
  if (dataSize == 0) {
    LOG_ERR("ERS", "Progress values out of range: spine=%d page=%d count=%d", spineIndex, pageNumber, pageCount);
    return false;
  }
  if (!ProgressFile::writeAtomic(epub.getCachePath(), data, dataSize)) {
    return false;
  }
  LOG_DBG("ERS", "Progress saved: spine=%d offset=%u page=%d", spineIndex, visibleTextOffset.value_or(0), pageNumber);
  return true;
}

inline const PageLink* linkAtPoint(const std::span<const PageLink> links, const int x, const int y,
                                   const int marginLeft, const int marginTop) {
  // Finger slop, plus a floor on the target width: a note marker is often a single superscript
  // digit only a few pixels wide. The box is never grown vertically beyond its own line, so
  // taps on the lines above and below still reach the page-turn zones.
  constexpr int TOUCH_SLOP = 6;
  constexpr int MIN_TOUCH_WIDTH = 28;
  const int pageX = x - marginLeft;
  const int pageY = y - marginTop;
  const auto match = std::find_if(links.begin(), links.end(), [&](const PageLink& link) {
    return link.contains(pageX, pageY, TOUCH_SLOP, MIN_TOUCH_WIDTH);
  });
  return match == links.end() ? nullptr : &*match;
}

}  // namespace EpubReaderUtils
