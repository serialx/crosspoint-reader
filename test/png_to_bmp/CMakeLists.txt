find_package(ZLIB REQUIRED)
add_executable(PngToBmpTest PngToBmpTest.cpp
  ${REPO_ROOT}/lib/PngToBmpConverter/PngToBmpConverter.cpp
  ${REPO_ROOT}/lib/Memory/BuildScratch.cpp)
target_include_directories(PngToBmpTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/test/build_scratch/stubs
  ${REPO_ROOT}/test/image_golden/stubs
  ${REPO_ROOT}/test/chapter_html_slim_parser/stubs
  ${REPO_ROOT}/lib/PngToBmpConverter
  ${REPO_ROOT}/lib/PngDiagnostics
  ${REPO_ROOT}/lib/ImageOps/include
  ${REPO_ROOT}/lib/Memory)
target_link_libraries(PngToBmpTest PRIVATE xp_ffi_host GTest::gtest_main ZLIB::ZLIB)
target_compile_definitions(PngToBmpTest PRIVATE FREEINK_DEVICE_X3=1)
if(XP_FFI_HOST_FEATURES MATCHES "(^|,)s3-images(,|$)")
  target_compile_definitions(PngToBmpTest PRIVATE XP_IMAGE_KERNEL_TEST CONFIG_IDF_TARGET_ESP32S3=1)
  target_sources(PngToBmpTest PRIVATE
    ${REPO_ROOT}/lib/GfxRenderer/ImagePackedWriter.cpp
    ${REPO_ROOT}/lib/ImageOps/src/Rgb24.cpp
    ${REPO_ROOT}/lib/ImageOps/src/TilePlanes.cpp
    ${REPO_ROOT}/lib/ImageOps/src/BayerDither.cpp
    ${REPO_ROOT}/test/image_ops/image_ops_model.cpp
    ${REPO_ROOT}/test/image_ops/rgb24_model.cpp
    ${REPO_ROOT}/test/image_ops/tile_planes_model.cpp)
endif()
gtest_discover_tests(PngToBmpTest)
