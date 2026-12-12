#include <Logging.h>
#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <vector>

#include "../legacy_book_policy.h"
#include "CssParser.h"
#include "test/ScopedTempDir.h"

namespace {
thread_local size_t failScratchSize = 0;
thread_local bool scratchFailureHit = false;

class FailScratchAllocation {
 public:
  explicit FailScratchAllocation(size_t size) {
    failScratchSize = size;
    scratchFailureHit = false;
  }
  ~FailScratchAllocation() { failScratchSize = 0; }
};
}  // namespace

// Only the facade's nothrow array allocation is injected; Rust has its own shim.
void* operator new[](size_t size, const std::nothrow_t&) noexcept {
  if (failScratchSize != 0 && size == failScratchSize) {
    failScratchSize = 0;
    scratchFailureHit = true;
    return nullptr;
  }
  try {
    return ::operator new[](size);
  } catch (...) {
    return nullptr;
  }
}

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxRules = 1500;
constexpr size_t kMaxUniqueStyles = 256;
constexpr size_t kCacheHeaderBytes = sizeof(uint8_t) * 2 + sizeof(uint16_t);
constexpr size_t kStyleEnumPrefixBytes = 5;
constexpr size_t kStyleLengthFieldCount = 12;
constexpr size_t kStyleLengthBytes = sizeof(decltype(CssLength::value)) + sizeof(uint8_t);

class CssParserTest : public ::testing::Test {
 protected:
  void SetUp() override {
    Storage.clearFailures();
    css_io_test::reset();
  }

  void TearDown() override {
    Storage.clearFailures();
    css_io_test::reset();
  }

  std::string cachePath() const { return directory_.string(); }
  fs::path cacheFile() const { return directory_ / "css_rules.cache"; }
  fs::path cacheTempFile() const { return directory_ / "css_rules.cache.tmp"; }
  fs::path cacheBackupFile() const { return directory_ / "css_rules.cache.bak"; }

  std::vector<uint8_t> readCache() const {
    std::ifstream input(cacheFile(), std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  }

  void writeCache(const std::vector<uint8_t>& bytes) const {
    std::ofstream output(cacheFile(), std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }

  CssParser::ParseResult loadCss(CssParser& parser, const std::string& css) const {
    const fs::path sourcePath = directory_ / "input.css";
    std::ofstream output(sourcePath, std::ios::binary);
    output.write(css.data(), static_cast<std::streamsize>(css.size()));
    output.close();

    HalFile source;
    EXPECT_TRUE(HalStorage::getInstance().openFileForRead("TST", sourcePath.string(), source));
    return parser.loadFromStream(source);
  }

  ScopedTempDir temporary;
  fs::path directory_ = temporary.path();
};

TEST_F(CssParserTest, SourceScratchFailureReturnsPartialAndCanRetry) {
  CssParser parser(cachePath());
  {
    FailScratchAllocation failure(512);
    EXPECT_EQ(loadCss(parser, ".a{font-weight:bold}"), CssParser::ParseResult::Partial);
    EXPECT_TRUE(scratchFailureHit);
    EXPECT_EQ(parser.ruleCount(), 0u);
  }
  parser.clear();
  EXPECT_EQ(loadCss(parser, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  EXPECT_EQ(parser.ruleCount(), 1u);
}

TEST_F(CssParserTest, CacheInputScratchFailureReturnsLowMemoryAndCanRetry) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  const auto previous = readCache();
  CssParser reader(cachePath());
  {
    FailScratchAllocation failure(512);
    EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::LowMemory);
    EXPECT_TRUE(scratchFailureHit);
    EXPECT_EQ(reader.ruleCount(), 0u);
  }
  EXPECT_EQ(readCache(), previous);
  reader.clear();
  EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(reader.resolveStyle("p", "a").fontWeight, CssFontWeight::Bold);
}

TEST_F(CssParserTest, CacheOutputScratchFailurePreservesPreviousCache) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  const auto previous = readCache();
  ASSERT_EQ(loadCss(writer, ".b{font-style:italic}"), CssParser::ParseResult::Complete);
  {
    FailScratchAllocation failure(352);
    EXPECT_FALSE(writer.saveToCache(true));
    EXPECT_TRUE(scratchFailureHit);
  }
  EXPECT_EQ(readCache(), previous);
  EXPECT_FALSE(fs::exists(cacheTempFile()));
  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(reader.ruleCount(), 1u);
  EXPECT_EQ(reader.resolveStyle("p", "a").fontWeight, CssFontWeight::Bold);
  EXPECT_TRUE(writer.saveToCache(true));
  EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(reader.ruleCount(), 2u);
}

TEST_F(CssParserTest, CacheOrderScratchFailurePreservesPreviousCache) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  const auto previous = readCache();
  std::string css;
  for (size_t i = 1; i < 1500; ++i) css += ".a" + std::to_string(i) + "{font-weight:bold}";
  ASSERT_EQ(loadCss(writer, css), CssParser::ParseResult::Complete);
  ASSERT_EQ(writer.ruleCount(), 1500u);
  {
    FailScratchAllocation failure(3000);
    EXPECT_FALSE(writer.saveToCache(true));
    EXPECT_TRUE(scratchFailureHit);
  }
  EXPECT_EQ(readCache(), previous);
  EXPECT_FALSE(fs::exists(cacheTempFile()));
  EXPECT_TRUE(writer.saveToCache(true));
  CssParser reader(cachePath());
  EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(reader.ruleCount(), 1500u);
}

TEST_F(CssParserTest, ResolvesCaseInsensitiveCascadeAndRepeatedSelectors) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser,
                    "P { text-align: center; }\n"
                    ".Note { font-weight: bold; text-align: right; }\n"
                    "p.note { font-style: italic; text-align: justify; }\n"
                    ".note { margin-top: 2em; }\n"),
            CssParser::ParseResult::Complete);

  EXPECT_EQ(parser.ruleCount(), 4u);
  const CssStyle style = parser.resolveStyle("p", "NOTE");
  EXPECT_EQ(style.textAlign, CssTextAlign::Justify);
  EXPECT_EQ(style.fontWeight, CssFontWeight::Bold);
  EXPECT_EQ(style.fontStyle, CssFontStyle::Italic);
  ASSERT_TRUE(style.hasMarginTop());
  EXPECT_FLOAT_EQ(style.marginTop.value, 2.0f);
  EXPECT_EQ(style.marginTop.unit, CssUnit::Em);
}

TEST_F(CssParserTest, DeduplicatedStylesReachTheBoundedRuleCap) {
  CssParser parser(cachePath());
  std::string css;
  for (size_t i = 0; i < kMaxRules + 20; ++i) {
    css += ".class-" + std::to_string(i) + " { font-weight: bold; text-indent: 1.5em; }\n";
  }

  EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Partial);
  EXPECT_EQ(parser.ruleCount(), kMaxRules);
  EXPECT_EQ(parser.resolveStyle("div", "class-1499").fontWeight, CssFontWeight::Bold);
  EXPECT_FALSE(parser.resolveStyle("div", "class-1500").hasFontWeight());
}

TEST_F(CssParserTest, CascadeUpdatesContinueAfterRuleCap) {
  CssParser parser(cachePath());
  std::string css;
  for (size_t i = 0; i < kMaxRules + 20; ++i) {
    css += ".class-" + std::to_string(i) + " { font-weight: bold; }\n";
  }
  css += ".class-1499 { font-style: italic; }\n";

  EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Partial);
  EXPECT_EQ(parser.ruleCount(), kMaxRules);
  const CssStyle style = parser.resolveStyle("div", "class-1499");
  EXPECT_EQ(style.fontWeight, CssFontWeight::Bold);
  EXPECT_EQ(style.fontStyle, CssFontStyle::Italic);
}

TEST_F(CssParserTest, UniqueStyleCapStopsWithoutCorruptingAcceptedRules) {
  CssParser parser(cachePath());
  std::string css;
  for (size_t i = 0; i < kMaxUniqueStyles + 20; ++i) {
    css += ".unique-" + std::to_string(i) + " { text-indent: " + std::to_string(i + 1) + "px; }\n";
  }

  EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Partial);
  EXPECT_EQ(parser.ruleCount(), kMaxUniqueStyles);
  EXPECT_FLOAT_EQ(parser.resolveStyle("p", "unique-255").textIndent.value, 256.0f);
  EXPECT_FALSE(parser.resolveStyle("p", "unique-256").hasTextIndent());
}

TEST_F(CssParserTest, RepeatedOverridesReuseAnUnsharedStyleSlot) {
  CssParser parser(cachePath());
  std::string css;
  for (size_t i = 0; i < kMaxUniqueStyles + 20; ++i) {
    css += ".same { text-indent: " + std::to_string(i + 1) + "px; }\n";
  }

  EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Complete);
  EXPECT_EQ(parser.ruleCount(), 1u);
  EXPECT_FLOAT_EQ(parser.resolveStyle("p", "same").textIndent.value, static_cast<float>(kMaxUniqueStyles + 20));
}

TEST_F(CssParserTest, OversizedSelectorGroupMarksParsePartialAndSkipsRule) {
  CssParser parser(cachePath());
  const std::string css = "." + std::string(1100, 'a') +
                          " { font-weight: bold; }\n"
                          ".valid { font-style: italic; }\n";

  EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Partial);
  EXPECT_EQ(parser.ruleCount(), 1u);
  EXPECT_EQ(parser.resolveStyle("span", "valid").fontStyle, CssFontStyle::Italic);
}

TEST_F(CssParserTest, OversizedDeclarationMarksParsePartialAndKeepsFollowingDeclarations) {
  CssParser parser(cachePath());
  const std::string css = ".long { font-weight: " + std::string(1100, 'x') + "; font-style: italic; }\n";

  EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Partial);
  EXPECT_EQ(parser.ruleCount(), 1u);
  const CssStyle style = parser.resolveStyle("span", "long");
  EXPECT_FALSE(style.hasFontWeight());
  EXPECT_EQ(style.fontStyle, CssFontStyle::Italic);
}

TEST_F(CssParserTest, IncompleteInputMarksParsePartial) {
  for (const char* css : {".a { font-weight: bold;", "@media screen {", "/* unfinished", ".unfinished"}) {
    CssParser parser(cachePath());
    EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Partial) << css;
  }
}

TEST_F(CssParserTest, CanonicalCacheRoundTripPreservesStyles) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer,
                    "p { text-align: justify; margin-top: 2em; }\n"
                    ".bold { font-weight: bolder; }\n"
                    ".hidden { display: none; }\n"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  EXPECT_EQ(writer.inspectCache(), CssParser::CacheStatus::Complete);

  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(reader.ruleCount(), writer.ruleCount());
  EXPECT_EQ(reader.resolveStyle("span", "bold").fontWeight, CssFontWeight::Bold);
  EXPECT_EQ(reader.resolveStyle("div", "hidden").display, CssDisplay::None);
  const CssStyle paragraph = reader.resolveStyle("p", "");
  EXPECT_EQ(paragraph.textAlign, CssTextAlign::Justify);
  EXPECT_FLOAT_EQ(paragraph.marginTop.value, 2.0f);
}

TEST_F(CssParserTest, FontInheritanceSurvivesCascadeAndCacheRoundTrip) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer,
                    "p { font-weight:bold; font-style:italic; }"
                    "#inherited { font-weight:inherit; font-style:INHERIT; }"
                    ".inherited { font-weight:normal; font-style:normal; }"
                    ".last { font-weight:bold; font-weight:inherit; font-style:italic; font-style:inherit; }"
                    ".normal { font-weight:inherit; font-weight:normal; font-style:inherit; font-style:normal; }"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  for (const auto* parser : {&writer, &reader}) {
    for (const auto style : {parser->resolveStyle("p", "inherited", "inherited"), parser->resolveStyle("p", "last")}) {
      EXPECT_TRUE(style.hasFontStyle());
      EXPECT_TRUE(style.hasFontWeight());
      EXPECT_EQ(style.fontStyle, CssFontStyle::Inherit);
      EXPECT_EQ(style.fontWeight, CssFontWeight::Inherit);
    }
    const auto normal = parser->resolveStyle("p", "normal");
    EXPECT_EQ(normal.fontStyle, CssFontStyle::Normal);
    EXPECT_EQ(normal.fontWeight, CssFontWeight::Normal);
  }
  const auto inlineStyle = CssParser::parseInlineStyle("font-weight:bold;font-weight:inherit;font-style:inherit");
  EXPECT_EQ(inlineStyle.fontWeight, CssFontWeight::Inherit);
  EXPECT_EQ(inlineStyle.fontStyle, CssFontStyle::Inherit);
}

TEST_F(CssParserTest, FontInheritanceCacheRejectsOldVersion) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, "p{font-weight:inherit;font-style:inherit}"), CssParser::ParseResult::Complete);
  for (const bool complete : {false, true}) {
    ASSERT_TRUE(writer.saveToCache(complete));
    auto bytes = readCache();
    ASSERT_FALSE(bytes.empty());
    bytes[0] = CssParser::CSS_CACHE_VERSION - 1;
    writeCache(bytes);
    CssParser reader(cachePath());
    EXPECT_EQ(reader.inspectCache(), CssParser::CacheStatus::Invalid);
    EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
  }
}

TEST_F(CssParserTest, PartialCacheIsValidatedDuringInspection) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a { font-weight: bold; }\n"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(false));
  ASSERT_EQ(writer.inspectCache(), CssParser::CacheStatus::Partial);

  const auto size = fs::file_size(cacheFile());
  fs::resize_file(cacheFile(), size - 1);
  EXPECT_EQ(writer.inspectCache(), CssParser::CacheStatus::Invalid);
}

TEST_F(CssParserTest, CompleteCacheDefersPayloadValidationToHydration) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a { font-weight: bold; }\n"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));

  const auto size = fs::file_size(cacheFile());
  fs::resize_file(cacheFile(), size - 1);
  EXPECT_EQ(writer.inspectCache(), CssParser::CacheStatus::Complete);

  CssParser reader(cachePath());
  EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
  EXPECT_TRUE(reader.empty());
}

TEST_F(CssParserTest, FailedPromotionRestoresTheOnlyBackupCache) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".original { font-weight: bold; }\n"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  fs::rename(cacheFile(), cacheBackupFile());
  ASSERT_FALSE(fs::exists(cacheFile()));
  ASSERT_EQ(loadCss(writer, ".replacement { font-style: italic; }\n"), CssParser::ParseResult::Complete);

  Storage.failNextRename(cacheTempFile().string(), cacheFile().string());
  EXPECT_FALSE(writer.saveToCache(true));
  EXPECT_TRUE(fs::exists(cacheFile()));
  EXPECT_FALSE(fs::exists(cacheTempFile()));
  EXPECT_FALSE(fs::exists(cacheBackupFile()));

  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(reader.ruleCount(), 1u);
  EXPECT_EQ(reader.resolveStyle("span", "original").fontWeight, CssFontWeight::Bold);
  EXPECT_FALSE(reader.resolveStyle("span", "replacement").hasFontStyle());
}

TEST_F(CssParserTest, CacheHydrationRejectsInvalidStyleEnumBytes) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a { font-weight: bold; margin-top: 2em; }\n"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));

  const std::vector<uint8_t> validCache = readCache();
  ASSERT_GE(validCache.size(), kCacheHeaderBytes + sizeof(uint16_t));
  uint16_t selectorLength = 0;
  memcpy(&selectorLength, validCache.data() + kCacheHeaderBytes, sizeof(selectorLength));
  const size_t styleOffset = kCacheHeaderBytes + sizeof(selectorLength) + selectorLength;

  std::vector<size_t> enumOffsets = {0, 1, 2, 3, 4};
  for (size_t i = 0; i < kStyleLengthFieldCount; ++i) {
    enumOffsets.push_back(kStyleEnumPrefixBytes + i * kStyleLengthBytes + sizeof(decltype(CssLength::value)));
  }
  enumOffsets.push_back(kStyleEnumPrefixBytes + kStyleLengthFieldCount * kStyleLengthBytes);
  enumOffsets.push_back(kStyleEnumPrefixBytes + kStyleLengthFieldCount * kStyleLengthBytes + 1);

  for (const size_t enumOffset : enumOffsets) {
    SCOPED_TRACE(enumOffset);
    std::vector<uint8_t> corruptedCache = validCache;
    ASSERT_LT(styleOffset + enumOffset, corruptedCache.size());
    corruptedCache[styleOffset + enumOffset] = 0xff;
    writeCache(corruptedCache);

    CssParser reader(cachePath());
    EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
    EXPECT_TRUE(reader.empty());
  }
}

TEST_F(CssParserTest, ParsesFontSizeUnitsAndKeywords) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser,
                    ".em { font-size: 1.5em; }\n"
                    ".pct { font-size: 80%; }\n"
                    ".px { font-size: 24px; }\n"
                    ".pt { font-size: 18pt; }\n"
                    ".kw { font-size: x-large; }\n"
                    ".rel { font-size: smaller; }\n"
                    ".bad { font-size: 2vw; }\n"),
            CssParser::ParseResult::Complete);

  const auto size = [&](const char* cls) { return parser.resolveStyle("p", cls).fontSize; };
  EXPECT_FLOAT_EQ(size("em").value, 1.5f);
  EXPECT_EQ(size("em").unit, CssUnit::Em);
  EXPECT_FLOAT_EQ(size("pct").value, 0.8f);
  EXPECT_EQ(size("pct").unit, CssUnit::Em);
  EXPECT_FLOAT_EQ(size("px").value, 1.5f);
  EXPECT_EQ(size("px").unit, CssUnit::Rem);
  EXPECT_FLOAT_EQ(size("pt").value, 1.5f);
  EXPECT_FLOAT_EQ(size("kw").value, 1.5f);
  EXPECT_EQ(size("kw").unit, CssUnit::Rem);
  EXPECT_FLOAT_EQ(size("rel").value, 0.83f);
  EXPECT_FALSE(parser.resolveStyle("p", "bad").hasFontSize());
}

TEST_F(CssParserTest, MatchesIdAndCompoundClassSelectors) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser,
                    "#title { text-align: center; }\n"
                    "h1#title { font-weight: bold; }\n"
                    ".first.noindent { text-indent: 0; }\n"
                    "p.b.a { font-style: italic; }\n"
                    "*.star { text-align: right; }\n"),
            CssParser::ParseResult::Complete);

  const CssStyle title = parser.resolveStyle("h1", "", "Title");
  EXPECT_EQ(title.textAlign, CssTextAlign::Center);
  EXPECT_EQ(title.fontWeight, CssFontWeight::Bold);
  EXPECT_FALSE(parser.resolveStyle("h2", "", "title").hasFontWeight());

  EXPECT_TRUE(parser.resolveStyle("p", "noindent other first").hasTextIndent());
  EXPECT_FALSE(parser.resolveStyle("p", "first").hasTextIndent());
  EXPECT_EQ(parser.resolveStyle("p", "a b").fontStyle, CssFontStyle::Italic);
  EXPECT_FALSE(parser.resolveStyle("div", "a b").hasFontStyle());
  EXPECT_EQ(parser.resolveStyle("div", "star").textAlign, CssTextAlign::Right);
}

TEST_F(CssParserTest, MatchesDescendantAndChildSelectorsAgainstAncestors) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser,
                    "p { text-align: justify; }\n"
                    ".poem p { text-align: left; }\n"
                    "blockquote > p { font-style: italic; }\n"
                    "p + p { font-weight: bold; }\n"
                    "a:hover { font-weight: bold; }\n"),
            CssParser::ParseResult::Complete);
  EXPECT_EQ(parser.ruleCount(), 3u);

  const CssAncestor body = CssParser::makeAncestor("body", "", "");
  const CssAncestor poem = CssParser::makeAncestor("div", "Poem stanza", "");
  const CssAncestor quote = CssParser::makeAncestor("blockquote", "", "");

  const CssAncestor inPoem[] = {body, poem, CssParser::makeAncestor("div", "", "")};
  EXPECT_EQ(parser.resolveStyle("p", "", "", inPoem, 3).textAlign, CssTextAlign::Left);

  const CssAncestor plain[] = {body};
  EXPECT_EQ(parser.resolveStyle("p", "", "", plain, 1).textAlign, CssTextAlign::Justify);
  EXPECT_EQ(parser.resolveStyle("p", "").textAlign, CssTextAlign::Justify);

  const CssAncestor directQuote[] = {body, quote};
  EXPECT_EQ(parser.resolveStyle("p", "", "", directQuote, 2).fontStyle, CssFontStyle::Italic);
  const CssAncestor nestedQuote[] = {body, quote, poem};
  EXPECT_FALSE(parser.resolveStyle("p", "", "", nestedQuote, 3).hasFontStyle());
  EXPECT_FALSE(parser.resolveStyle("p", "", "", nestedQuote, 3).hasFontWeight());
}

TEST_F(CssParserTest, AppliesRulesInSpecificityOrder) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser,
                    "#x { text-align: right; }\n"
                    ".c { text-align: center; }\n"
                    "div p { text-align: left; }\n"
                    "p { text-align: justify; }\n"),
            CssParser::ParseResult::Complete);
  const CssAncestor ancestors[] = {CssParser::makeAncestor("div", "", "")};
  EXPECT_EQ(parser.resolveStyle("p", "", "", ancestors, 1).textAlign, CssTextAlign::Left);
  EXPECT_EQ(parser.resolveStyle("p", "c", "", ancestors, 1).textAlign, CssTextAlign::Center);
  EXPECT_EQ(parser.resolveStyle("p", "c", "x", ancestors, 1).textAlign, CssTextAlign::Right);
}

TEST_F(CssParserTest, EqualSpecificityUsesSourceOrderAcrossStylesheetsAndCache) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".z { font-weight: bold; } .a { font-weight: normal; }"), CssParser::ParseResult::Complete);
  for (const char* classes : {"z a", "a z"}) {
    EXPECT_EQ(writer.resolveStyle("p", classes).fontWeight, CssFontWeight::Normal);
  }
  // A later rule for .z must not move its earlier font-weight declaration past .a.
  ASSERT_EQ(loadCss(writer, ".z { font-style: italic; } div p { text-align: right; } body p { text-align: left; }"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  const CssAncestor ancestors[] = {CssParser::makeAncestor("body", "", ""), CssParser::makeAncestor("div", "", "")};
  for (const CssParser* parser : {&writer, &reader}) {
    for (const char* classes : {"z a", "a z"}) {
      const auto style = parser->resolveStyle("p", classes, "", ancestors, 2);
      EXPECT_EQ(style.fontWeight, CssFontWeight::Normal);
      EXPECT_EQ(style.fontStyle, CssFontStyle::Italic);
      EXPECT_EQ(style.textAlign, CssTextAlign::Left);
    }
  }
  ASSERT_EQ(loadCss(reader, ".z { font-weight: bold; }"), CssParser::ParseResult::Complete);
  for (const char* classes : {"z a", "a z"}) {
    EXPECT_EQ(reader.resolveStyle("p", classes).fontWeight, CssFontWeight::Bold);
  }
}

TEST_F(CssParserTest, RepeatedRulesBeyondOneMatchBatchKeepEarlierProperties) {
  CssParser writer(cachePath());
  std::string css = ".z { font-style: italic; }";
  for (int i = 0; i < 20; ++i) {
    css += ".z { font-weight: bold; } .a { font-weight: normal; }";
  }
  ASSERT_EQ(loadCss(writer, css), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  for (const CssParser* parser : {&writer, &reader}) {
    for (const char* classes : {"z a", "a z"}) {
      const auto style = parser->resolveStyle("p", classes);
      EXPECT_EQ(style.fontWeight, CssFontWeight::Normal);
      EXPECT_EQ(style.fontStyle, CssFontStyle::Italic);
    }
  }
}

TEST_F(CssParserTest, CacheRoundTripsContextualAndFontSizeRules) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".poem p { font-size: 0.9em; }\n#t.a.b { font-weight: bold; }\n"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));

  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  const CssAncestor ancestors[] = {CssParser::makeAncestor("div", "poem", "")};
  const CssStyle style = reader.resolveStyle("p", "", "", ancestors, 1);
  EXPECT_TRUE(style.hasFontSize());
  EXPECT_FLOAT_EQ(style.fontSize.value, 0.9f);
  EXPECT_EQ(reader.resolveStyle("span", "b a", "t").fontWeight, CssFontWeight::Bold);
}

TEST_F(CssParserTest, ParsesSmallCapsAndForcedPageBreaks) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer,
                    ".sc { font-variant: small-caps; }\n"
                    ".asc { font-variant-caps: all-small-caps; }\n"
                    ".normal { font-variant: normal; }\n"
                    ".before { page-break-before: always; }\n"
                    ".after { break-after: right; }\n"
                    ".avoid { page-break-before: avoid; }\n"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));

  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_TRUE(reader.resolveStyle("span", "sc").smallCaps);
  EXPECT_TRUE(reader.resolveStyle("span", "asc").smallCaps);
  const CssStyle normal = reader.resolveStyle("span", "normal");
  EXPECT_TRUE(normal.hasSmallCaps());
  EXPECT_FALSE(normal.smallCaps);
  EXPECT_TRUE(reader.resolveStyle("div", "before").pageBreakBefore);
  EXPECT_TRUE(reader.resolveStyle("div", "after").pageBreakAfter);
  const CssStyle avoid = reader.resolveStyle("div", "avoid");
  EXPECT_TRUE(avoid.hasPageBreakBefore());
  EXPECT_FALSE(avoid.pageBreakBefore);
}

TEST_F(CssParserTest, ParsesBordersAndBackgroundShade) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer,
                    ".all { border: 1px solid #000; }\n"
                    ".top { border-top: thick double; }\n"
                    ".edges { border-width: 2px 0; border-style: solid; }\n"
                    ".nostyle { border-bottom: 1px; }\n"
                    ".long { border-left-width: 3pt; border-left-style: dashed; }\n"
                    ".gray { background-color: #eee; }\n"
                    ".white { background-color: #fff; }\n"
                    ".dark { background: black; }\n"
                    ".rgb { background: rgb(200, 200, 200) url(x.png) no-repeat; }\n"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));

  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  const CssStyle all = reader.resolveStyle("div", "all");
  EXPECT_TRUE(legacy_book_policy::visible(all.borderTop) && legacy_book_policy::visible(all.borderRight) &&
              legacy_book_policy::visible(all.borderBottom) && legacy_book_policy::visible(all.borderLeft));
  EXPECT_EQ(all.borderLeft.width, 1);
  EXPECT_EQ(all.borderLeft.style, CssBorderStyle::Solid);

  const CssStyle top = reader.resolveStyle("div", "top");
  EXPECT_EQ(top.borderTop.width, 3);
  EXPECT_EQ(top.borderTop.style, CssBorderStyle::Double);
  EXPECT_FALSE(legacy_book_policy::visible(top.borderBottom));

  const CssStyle edges = reader.resolveStyle("div", "edges");
  EXPECT_TRUE(legacy_book_policy::visible(edges.borderTop));
  EXPECT_TRUE(legacy_book_policy::visible(edges.borderBottom));
  EXPECT_FALSE(legacy_book_policy::visible(edges.borderLeft));

  EXPECT_FALSE(legacy_book_policy::hasVisibleBorder(reader.resolveStyle("div", "nostyle")));
  const CssStyle dashed = reader.resolveStyle("div", "long");
  EXPECT_EQ(dashed.borderLeft.width, 4);
  EXPECT_EQ(dashed.borderLeft.style, CssBorderStyle::Dashed);

  EXPECT_TRUE(reader.resolveStyle("div", "gray").shaded);
  EXPECT_FALSE(reader.resolveStyle("div", "white").shaded);
  EXPECT_FALSE(reader.resolveStyle("div", "dark").shaded);
  EXPECT_TRUE(reader.resolveStyle("div", "rgb").shaded);
}

TEST_F(CssParserTest, StoresFirstLetterRulesSeparately) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer,
                    "p::first-letter { font-size: 3em; float: left; }\n"
                    ".chapter p:first-letter { initial-letter: 4 3; }\n"
                    "p { text-indent: 1em; }\n"
                    "p::before { content: 'x'; font-weight: bold; }\n"),
            CssParser::ParseResult::Complete);
  EXPECT_TRUE(writer.hasFirstLetterRules());
  ASSERT_TRUE(writer.saveToCache(true));

  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_TRUE(reader.hasFirstLetterRules());
  const CssStyle paragraph = reader.resolveStyle("p", "");
  EXPECT_TRUE(paragraph.hasTextIndent());
  EXPECT_FALSE(paragraph.hasFontSize());
  EXPECT_FALSE(paragraph.hasFontWeight());

  const CssStyle letter = reader.resolveStyle("p", "", "", nullptr, 0, true);
  EXPECT_TRUE(letter.floatLeft);
  EXPECT_FLOAT_EQ(letter.fontSize.value, 3.0f);
  EXPECT_FALSE(letter.hasTextIndent());
  EXPECT_EQ(letter.initialLetter, 0);

  const CssAncestor chapter[] = {CssParser::makeAncestor("div", "chapter", "")};
  EXPECT_EQ(reader.resolveStyle("p", "", "", chapter, 1, true).initialLetter, 4);
}

TEST_F(CssParserTest, CacheHydrationRejectsNonFiniteStyleLengths) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a { margin-top: 2em; }\n"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));

  const std::vector<uint8_t> validCache = readCache();
  ASSERT_GE(validCache.size(), kCacheHeaderBytes + sizeof(uint16_t));
  uint16_t selectorLength = 0;
  memcpy(&selectorLength, validCache.data() + kCacheHeaderBytes, sizeof(selectorLength));
  const size_t firstLengthOffset = kCacheHeaderBytes + sizeof(selectorLength) + selectorLength + kStyleEnumPrefixBytes;

  using LengthValue = decltype(CssLength::value);
  for (const LengthValue invalidValue :
       {std::numeric_limits<LengthValue>::quiet_NaN(), std::numeric_limits<LengthValue>::infinity(),
        -std::numeric_limits<LengthValue>::infinity()}) {
    std::vector<uint8_t> corruptedCache = validCache;
    ASSERT_LE(firstLengthOffset + sizeof(invalidValue), corruptedCache.size());
    memcpy(corruptedCache.data() + firstLengthOffset, &invalidValue, sizeof(invalidValue));
    writeCache(corruptedCache);

    CssParser reader(cachePath());
    EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
    EXPECT_TRUE(reader.empty());
  }
}

}  // namespace

TEST_F(CssParserTest, PreservedWhitespaceSurvivesCacheAndNormalOverridesIt) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".mono { white-space: pre-wrap; } .normal { white-space: normal; }"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  auto style = reader.resolveStyle("p", "mono");
  ASSERT_TRUE(style.defined.whiteSpace);
  EXPECT_TRUE(style.preserveWhitespace);
  legacy_book_policy::applyOver(style, reader.resolveStyle("span", "normal"));
  EXPECT_FALSE(style.preserveWhitespace);
}

TEST_F(CssParserTest, WhiteSpacePreservationValuesAndUnsupportedOverrides) {
  for (const char* value : {"pre", "pre-wrap", "break-spaces", "PRE", "BREAK-SPACES !important"}) {
    const std::string declaration = std::string("white-space: ") + value;
    auto style = CssParser::parseInlineStyle(declaration);
    EXPECT_TRUE(style.defined.whiteSpace) << value;
    EXPECT_TRUE(style.preserveWhitespace) << value;
    legacy_book_policy::applyOver(style, CssParser::parseInlineStyle("white-space: normal"));
    EXPECT_TRUE(style.defined.whiteSpace);
    EXPECT_FALSE(style.preserveWhitespace);
  }
  const auto unsupported = CssParser::parseInlineStyle("white-space: nowrap");
  EXPECT_FALSE(unsupported.defined.whiteSpace);
  auto style = CssParser::parseInlineStyle("white-space: pre; white-space: nowrap");
  EXPECT_TRUE(style.defined.whiteSpace);
  EXPECT_TRUE(style.preserveWhitespace);
  legacy_book_policy::applyOver(style, unsupported);
  EXPECT_TRUE(style.preserveWhitespace);
}

TEST_F(CssParserTest, BorderComponentsCascadeIndependentlyAndSurviveCache) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer,
                    "p { border: 1px solid; } .wide { border-width: 2px; } "
                    "div { border-width: 3px; } .solid { border-style: solid; } "
                    ".top { border-top-width: 4px; border-left-style: dashed; } "
                    ".none { border-style: none; }"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  CssParser reader(cachePath());
  ASSERT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  for (const CssParser* parser : {&writer, &reader}) {
    const auto wide = parser->resolveStyle("p", "wide");
    EXPECT_TRUE(legacy_book_policy::hasVisibleBorder(wide));
    EXPECT_EQ(wide.borderTop.width, 2);
    EXPECT_EQ(wide.borderTop.style, CssBorderStyle::Solid);
    const auto solid = parser->resolveStyle("div", "solid");
    EXPECT_TRUE(legacy_book_policy::hasVisibleBorder(solid));
    EXPECT_EQ(solid.borderLeft.width, 3);
    const auto top = parser->resolveStyle("p", "top");
    EXPECT_EQ(top.borderTop.width, 4);
    EXPECT_EQ(top.borderTop.style, CssBorderStyle::Solid);
    EXPECT_EQ(top.borderLeft.width, 1);
    EXPECT_EQ(top.borderLeft.style, CssBorderStyle::Dashed);
    EXPECT_FALSE(legacy_book_policy::hasVisibleBorder(parser->resolveStyle("p", "none")));
  }
  const auto inlineStyle = CssParser::parseInlineStyle("border-style: solid; border-width: 2px");
  EXPECT_TRUE(legacy_book_policy::hasVisibleBorder(inlineStyle));
  EXPECT_EQ(inlineStyle.borderTop.width, 2);
}

TEST_F(CssParserTest, DescendantRetriesWholeChildChain) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser, "body > div p { font-weight: bold; } body > div > p { font-style: italic; }"),
            CssParser::ParseResult::Complete);
  const CssAncestor ancestors[] = {CssParser::makeAncestor("body", "", ""), CssParser::makeAncestor("div", "", ""),
                                   CssParser::makeAncestor("div", "", "")};
  const auto style = parser.resolveStyle("p", "", "", ancestors, 3);
  EXPECT_EQ(style.fontWeight, CssFontWeight::Bold);
  EXPECT_FALSE(style.hasFontStyle());
}

TEST_F(CssParserTest, DiagnosticsPreserveParseAndCacheMilestones) {
  logging_stub::Capture logs;
  CssParser parser(cachePath());
  EXPECT_EQ(loadCss(parser, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(parser.saveToCache(false));
  EXPECT_EQ(parser.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"DBG\tCSS\tParsed 1 rules from 20 bytes",
                                                  "DBG\tCSS\tSaved 1 rules to partial cache",
                                                  "DBG\tCSS\tLoaded 1 rules from partial cache"}));
}
TEST_F(CssParserTest, DiagnosticsDistinguishTruncationFromIncompleteSyntax) {
  logging_stub::Capture logs;
  CssParser parser(cachePath());
  EXPECT_EQ(loadCss(parser, "/*unfinished"), CssParser::ParseResult::Partial);
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"DBG\tCSS\tParsed 0 rules from 12 bytes"}));
  logs.lines.clear();
  const std::string source = "." + std::string(1100, 'a') + "{font-weight:bold}";
  EXPECT_EQ(loadCss(parser, source), CssParser::ParseResult::Partial);
  ASSERT_EQ(logs.lines.size(), 2u);
  EXPECT_EQ(logs.lines[0], "ERR\tCSS\tCSS input exceeded parser buffer; cache will remain partial");
}
TEST_F(CssParserTest, DiagnosticsReportSelectorAndStoreLimits) {
  logging_stub::Capture logs;
  CssParser parser(cachePath());
  EXPECT_EQ(loadCss(parser, "." + std::string(256, 'a') + "{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_FALSE(logs.lines.empty());
  EXPECT_EQ(logs.lines.front(), "DBG\tCSS\tSelector too long (257 > 256), skipping");
  logs.lines.clear();
  std::string css;
  for (int i = 0; i < 1501; ++i) css += ".r" + std::to_string(i) + "{font-weight:bold}";
  EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Partial);
  ASSERT_FALSE(logs.lines.empty());
  EXPECT_EQ(logs.lines.front(), "ERR\tCSS\tCSS rule store limit reached at 1500 rules");
}
TEST_F(CssParserTest, DiagnosticsReportCacheValidation) {
  const std::vector<std::pair<std::vector<uint8_t>, std::string>> cases = {
      {{}, "Cache version mismatch (got 0, expected 22), removing stale cache for rebuild"},
      {{18}, "Cache version mismatch (got 18, expected 22), removing stale cache for rebuild"},
      {{22}, "Invalid CSS cache flags: 0"},
      {{22, 2, 0, 0}, "Invalid CSS cache flags: 2"},
      {{22, 0, 221, 5}, "Invalid cache rule count (1501 > 1500)"},
      {{22, 0, 1, 0, 0, 0}, "Invalid selector length in cache: 0"},
      {{22, 0, 1, 0, 2, 1}, "Invalid selector length in cache: 258"},
  };
  for (const auto& [bytes, text] : cases) {
    SCOPED_TRACE(text);
    writeCache(bytes);
    logging_stub::Capture logs;
    CssParser parser(cachePath());
    EXPECT_EQ(parser.loadFromCache(), CssParser::CacheLoadResult::Invalid);
    EXPECT_EQ(logs.lines, (std::vector<std::string>{"DBG\tCSS\t" + text}));
  }
}
TEST_F(CssParserTest, DiagnosticsReportDuplicateAndSortFailure) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(parser.saveToCache(true));
  auto bytes = readCache();
  const std::vector<uint8_t> record(bytes.begin() + 4, bytes.end());
  bytes[2] = 2;
  bytes.insert(bytes.end(), record.begin(), record.end());
  writeCache(bytes);
  logging_stub::Capture logs;
  CssParser reader(cachePath());
  EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"DBG\tCSS\tDuplicate selector in CSS cache"}));
  logs.lines.clear();
  FailScratchAllocation fail(sizeof(uint16_t));
  EXPECT_FALSE(parser.saveToCache(true));
  EXPECT_TRUE(scratchFailureHit);
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"ERR\tCSS\tOOM sorting CSS cache rules"}));
}
extern "C" void cssTestFailAllocation(size_t);
TEST_F(CssParserTest, DiagnosticsReportEachPoolOomBeforeStoreFailure) {
  // Handle, stream box, two token vectors, then the index/selector/style pools.
  const char* pool[] = {"selector index (32 entries)", "selector pool (512 bytes)", "style pool (16 styles)"};
  for (size_t i = 0; i < 3; ++i) {
    logging_stub::Capture logs;
    CssParser parser(cachePath());
    cssTestFailAllocation(4 + i);
    const auto result = loadCss(parser, ".a{font-weight:bold}");
    cssTestFailAllocation(SIZE_MAX);
    EXPECT_EQ(result, CssParser::ParseResult::Partial);
    ASSERT_GE(logs.lines.size(), 2u);
    EXPECT_EQ(logs.lines[0], std::string("ERR\tCSS\tOOM: ") + pool[i]);
    EXPECT_EQ(logs.lines[1], "ERR\tCSS\tOOM while growing CSS rule store at 0 rules");
  }
}

TEST_F(CssParserTest, ShortReadsAreRetriedAndEarlyStopIsPartial) {
  CssParser parser(cachePath());
  css_io_test::readLimit = 3;
  EXPECT_EQ(loadCss(parser, ".a{font-weight:bold}.b{font-style:italic}"), CssParser::ParseResult::Complete);
  EXPECT_EQ(parser.ruleCount(), 2u);
  parser.clear();
  css_io_test::readLimit = 20;
  css_io_test::readsBeforeStop = 1;
  logging_stub::Capture logs;
  EXPECT_EQ(loadCss(parser, ".a{font-weight:bold}.b{font-style:italic}"), CssParser::ParseResult::Partial);
  EXPECT_EQ(parser.ruleCount(), 1u);
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"DBG\tCSS\tParsed 1 rules from 20 bytes"}));
}

TEST_F(CssParserTest, CacheReadChunksAndEarlyStopPreserveDiagnostics) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(false));
  css_io_test::readLimit = 1;
  CssParser reader(cachePath());
  EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(reader.ruleCount(), 1u);
  css_io_test::readsBeforeStop = 2;
  logging_stub::Capture logs;
  EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
  EXPECT_TRUE(reader.empty());
  EXPECT_TRUE(logs.lines.empty());
}

TEST_F(CssParserTest, CacheShortWriteClosesAndRemovesOnlyTemporary) {
  CssParser parser(cachePath());
  ASSERT_EQ(loadCss(parser, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(parser.saveToCache(true));
  const auto previous = readCache();
  css_io_test::writeLimit = 3;
  css_io_test::Trace trace;
  logging_stub::Capture logs;
  EXPECT_FALSE(parser.saveToCache(true));
  EXPECT_EQ(readCache(), previous);
  EXPECT_FALSE(fs::exists(cacheTempFile()));
  EXPECT_EQ(trace.events, (std::vector<std::string>{"remove:" + cacheTempFile().string(), "open:wb", "write:4", "close",
                                                    "remove:" + cacheTempFile().string()}));
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"ERR\tCSS\tFailed to write temporary CSS cache"}));
}

TEST_F(CssParserTest, CacheBackupFailureLeavesPreviousBytesAndOperationOrder) {
  CssParser parser(cachePath());
  ASSERT_TRUE(parser.saveToCache(true));
  const auto previous = readCache();
  css_io_test::failedRenames.emplace_back(cacheFile().string(), cacheBackupFile().string());
  css_io_test::Trace trace;
  logging_stub::Capture logs;
  EXPECT_FALSE(parser.saveToCache(false));
  EXPECT_EQ(readCache(), previous);
  EXPECT_EQ(trace.events,
            (std::vector<std::string>{"remove:" + cacheTempFile().string(), "open:wb", "write:4", "close",
                                      "exists:" + (directory_ / "css_fonts.cache").string(),
                                      "exists:" + cacheFile().string(), "remove:" + cacheBackupFile().string(),
                                      "rename:" + cacheFile().string() + ":" + cacheBackupFile().string(),
                                      "remove:" + cacheTempFile().string()}));
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"ERR\tCSS\tFailed to back up existing CSS cache"}));
}

TEST_F(CssParserTest, PromotionAndRollbackFailuresKeepBackupAndDiagnosticOrder) {
  CssParser parser(cachePath());
  ASSERT_TRUE(parser.saveToCache(true));
  css_io_test::failedRenames = {{cacheTempFile().string(), cacheFile().string()},
                                {cacheBackupFile().string(), cacheFile().string()}};
  logging_stub::Capture logs;
  EXPECT_FALSE(parser.saveToCache(false));
  EXPECT_FALSE(fs::exists(cacheFile()));
  EXPECT_FALSE(fs::exists(cacheTempFile()));
  EXPECT_TRUE(fs::exists(cacheBackupFile()));
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"ERR\tCSS\tFailed to promote temporary CSS cache",
                                                  "ERR\tCSS\tFailed to restore previous CSS cache"}));
  logs.lines.clear();
  css_io_test::failedRenames.emplace_back(cacheBackupFile().string(), cacheFile().string());
  EXPECT_EQ(parser.loadFromCache(), CssParser::CacheLoadResult::Invalid);
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"ERR\tCSS\tFailed to restore CSS cache backup"}));
  logs.lines.clear();
  EXPECT_EQ(parser.loadFromCache(), CssParser::CacheLoadResult::Complete);
  EXPECT_EQ(logs.lines, (std::vector<std::string>{"DBG\tCSS\tRestored CSS cache backup after interrupted replacement",
                                                  "DBG\tCSS\tLoaded 0 rules from complete cache"}));
}

TEST_F(CssParserTest, FontFacesAndRulesRecoverTogether) {
  const auto faces = directory_ / "css_fonts.cache";
  const auto progress = directory_ / "progress.bin";
  std::ofstream(progress) << "chapter";
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer,
                    "@font-face{font-family:Foo;src:url(x.woff2),url(foo.ttf);font-weight:bold;font-style:italic}p{"
                    "font-family:Foo}"),
            CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  const auto rules = readCache();
  std::ifstream file(faces, std::ios::binary);
  const std::vector<uint8_t> sidecar{std::istreambuf_iterator<char>(file), {}};
  ASSERT_EQ(sidecar.size(), 15u);
  ASSERT_EQ(sidecar[0], rules[0]);
  EXPECT_EQ(sidecar[1], 1);
  EXPECT_EQ(sidecar[6], 3);
  EXPECT_EQ(sidecar[7], 7);
  EXPECT_EQ(std::string(sidecar.begin() + 8, sidecar.end()), "foo.ttf");
  for (bool font : {true, false}) {
    const auto path = font ? faces : cacheFile();
    const auto& bytes = font ? sidecar : rules;
    for (size_t i = 0; i < bytes.size() + 2; ++i) {
      SCOPED_TRACE(i);
      auto damaged = bytes;
      if (i < bytes.size())
        damaged.resize(i);
      else
        damaged[0] += i == bytes.size() ? -1 : 1;
      std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(damaged.data()), damaged.size());
      CssParser reader(cachePath());
      EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
      EXPECT_EQ(reader.ruleCount(), 0u);
      ASSERT_TRUE(writer.saveToCache(true));
      EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Complete);
      EXPECT_EQ(reader.resolveStyle("p", "").fontFamily, writer.resolveStyle("p", "").fontFamily);
    }
  }
  css_io_test::failedRenames.emplace_back(cacheTempFile().string(), cacheFile().string());
  EXPECT_FALSE(writer.saveToCache(true));
  EXPECT_FALSE(fs::exists(cacheFile()));
  EXPECT_FALSE(fs::exists(cacheBackupFile()));
  CssParser empty(cachePath());
  EXPECT_TRUE(empty.saveToCache(true));
  EXPECT_FALSE(fs::exists(faces));
  std::string saved;
  std::ifstream(progress) >> saved;
  EXPECT_EQ(saved, "chapter");
}

TEST_F(CssParserTest, EveryInvalidStyleFieldRejectsCacheWithoutChangingDefaults) {
  CssParser writer(cachePath());
  ASSERT_EQ(loadCss(writer, ".a{font-weight:bold}"), CssParser::ParseResult::Complete);
  ASSERT_TRUE(writer.saveToCache(true));
  const auto valid = readCache();
  const size_t start = 6 + valid[4] + (static_cast<size_t>(valid[5]) << 8);
  std::vector<std::pair<size_t, uint8_t>> invalid = {{0, 5},  {1, 3},  {2, 3},  {3, 4},  {4, 2},  {65, 2}, {66, 3},
                                                     {67, 2}, {68, 2}, {69, 2}, {70, 2}, {72, 5}, {74, 5}, {76, 5},
                                                     {78, 5}, {80, 2}, {81, 2}, {82, 7}, {83, 2}, {84, 5}};
  for (size_t i = 0; i < 12; ++i) invalid.emplace_back(9 + 5 * i, 5);
  for (auto [offset, value] : invalid) {
    SCOPED_TRACE(offset);
    auto bytes = valid;
    bytes[start + offset] = value;
    writeCache(bytes);
    CssParser reader(cachePath());
    EXPECT_EQ(reader.loadFromCache(), CssParser::CacheLoadResult::Invalid);
    EXPECT_EQ(reader.ruleCount(), 0u);
    const auto style = reader.resolveStyle("p", "a");
    EXPECT_FALSE(style.hasFontWeight());
    EXPECT_EQ(style.fontWeight, CssFontWeight::Normal);
    EXPECT_EQ(style.textAlign, CssTextAlign::Left);
  }
}

extern "C" size_t cssTestAllocationAttempts();

TEST_F(CssParserTest, EveryRustAllocationFailureThroughFacadeCanRetry) {
  const std::string css = [] {
    std::string result;
    for (size_t i = 0; i < 1500; ++i)
      result += ".class-" + std::to_string(i) + "{margin-top:" + std::to_string(i % 256) + "px}";
    return result;
  }();
  cssTestFailAllocation(SIZE_MAX);
  size_t attempts = 0;
  {
    CssParser parser(cachePath());
    EXPECT_EQ(loadCss(parser, css), CssParser::ParseResult::Complete);
    attempts = cssTestAllocationAttempts();
    ASSERT_TRUE(parser.saveToCache(true));
  }
  for (size_t failAt = 0; failAt < attempts; ++failAt) {
    SCOPED_TRACE(failAt);
    CssParser parser(cachePath());
    cssTestFailAllocation(failAt);
    const auto result = loadCss(parser, css);
    cssTestFailAllocation(SIZE_MAX);
    EXPECT_EQ(result, CssParser::ParseResult::Partial);
    parser.clear();
    EXPECT_EQ(loadCss(parser, ".valid{font-weight:bold}"), CssParser::ParseResult::Complete);
    EXPECT_EQ(parser.ruleCount(), 1u);
  }
  {
    CssParser parser(cachePath());
    cssTestFailAllocation(SIZE_MAX);
    EXPECT_EQ(parser.loadFromCache(), CssParser::CacheLoadResult::Complete);
    attempts = cssTestAllocationAttempts();
  }
  for (size_t failAt = 0; failAt < attempts; ++failAt) {
    SCOPED_TRACE(failAt);
    CssParser parser(cachePath());
    cssTestFailAllocation(failAt);
    const auto result = parser.loadFromCache();
    cssTestFailAllocation(SIZE_MAX);
    EXPECT_EQ(result, CssParser::CacheLoadResult::LowMemory);
    EXPECT_TRUE(parser.empty());
    EXPECT_EQ(parser.loadFromCache(), CssParser::CacheLoadResult::Complete);
    EXPECT_EQ(parser.ruleCount(), 1500u);
  }
}
