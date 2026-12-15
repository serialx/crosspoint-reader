add_executable(FontInstallerTest FontInstallerTest.cpp ${REPO_ROOT}/src/FontInstaller.cpp)
target_include_directories(FontInstallerTest PRIVATE
  ${REPO_ROOT}/test/book_io/stubs
  ${REPO_ROOT}/test/settings_store/stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib/EpdFont
  ${REPO_ROOT}/lib/Epub
  ${REPO_ROOT}/lib/BlePageTurner/include
  ${REPO_ROOT}/freeink-sdk/libs/network/BleKeyboardHost/include
  ${REPO_ROOT}/lib/Serialization
  ${XP_TEST_ARDUINOJSON_SRC}
)
target_compile_definitions(FontInstallerTest PRIVATE
  ARDUINOJSON_ENABLE_ARDUINO_STRING=0
  ARDUINOJSON_ENABLE_ARDUINO_STREAM=0
  ARDUINOJSON_ENABLE_ARDUINO_PRINT=0
)
target_link_libraries(FontInstallerTest PRIVATE xp_ffi_host GTest::gtest_main)
gtest_discover_tests(FontInstallerTest)
