#include <gtest/gtest.h>

#include <fstream>

#include "FontManifestReader.h"
#include "test/ScopedTempDir.h"

TEST(FontManifestReader, RevisitsOnlyRootFamiliesAcrossBufferBoundaries) {
  ScopedTempDir dir;
  const auto path = dir.path() / "manifest.json";
  std::ofstream(path) << R"({"unknown":{"families":[{}]},"padding":")" << std::string(520, 'x')
                      << R"(","famili\u0065s":[{"name":"A,]"},{"name":"B"}],"version":1})";
  HalFile file;
  ASSERT_TRUE(file.open(path.c_str(), "rb"));
  FontManifestReader reader(file);
  ASSERT_TRUE(reader.good());
  const auto families = reader.field(reader.root, "families");
  for (int pass = 0; pass < 2; ++pass) {
    size_t cursor = 0;
    XpJsonSpan family{};
    for (const char* name : {"A,]", "B"}) {
      ASSERT_TRUE(reader.next(families, cursor, family));
      char actual[8]{};
      EXPECT_EQ(reader.string(reader.field(family, "name"), actual, sizeof(actual)), strlen(name));
      EXPECT_STREQ(name, actual);
    }
    EXPECT_FALSE(reader.next(families, cursor, family));
    EXPECT_TRUE(reader.good());
  }
}

TEST(FontManifestReader, RejectsTruncatedArrayAfterValidFamily) {
  ScopedTempDir dir;
  const auto path = dir.path() / "short.json";
  std::ofstream(path) << R"({"families":[{"name":"A"},)";
  HalFile file;
  ASSERT_TRUE(file.open(path.c_str(), "rb"));
  FontManifestReader reader(file);
  EXPECT_FALSE(reader.good());
}
