add_executable(XtcParserTest
  XtcParserTest.cpp
  ${REPO_ROOT}/lib/Xtc/Xtc/RustXtcParser.cpp
)
target_include_directories(XtcParserTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/lib/Xtc/Xtc
)
target_link_libraries(XtcParserTest PRIVATE xp_ffi_host crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(XtcParserTest)
