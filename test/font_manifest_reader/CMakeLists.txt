add_executable(FontManifestReaderTest FontManifestReaderTest.cpp)
target_include_directories(FontManifestReaderTest PRIVATE
  ${REPO_ROOT}/src/activities/settings
  ${REPO_ROOT}/test/chapter_html_slim_parser/stubs
  ${REPO_ROOT}/lib/Memory
)
target_link_libraries(FontManifestReaderTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(FontManifestReaderTest)
