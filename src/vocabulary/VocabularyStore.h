#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

struct VocabularyContext {
  std::string_view title;
  std::string_view author;
  std::string_view series;
  std::optional<float> seriesIndex;
  std::string_view chapter;
  uint16_t page = 0;
  uint16_t spine = 0;
  uint32_t startOffset = UINT32_MAX;
};

class VocabularyStore {
 public:
  static constexpr const char* FILE_PATH = "/vocabulary.jsonl";

  // A failed export must never prevent a successful dictionary lookup.
  static bool append(const VocabularyContext& context, std::string_view word, std::string_view headword,
                     std::string_view definition, bool htmlDefinition);
};
