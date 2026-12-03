cmake_minimum_required(VERSION 3.20)
project(vliv_portable VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(VIPS REQUIRED IMPORTED_TARGET vips)
if(NOT VIPS_LDFLAGS)
  message(FATAL_ERROR
    "pkg-config found vips but returned no linker flags. Check its output with "
    "'pkg-config --cflags --libs vips' and fix any missing dependencies. "
    "After correcting PKG_CONFIG_PATH, rerun CMake with "
    "'-U __pkg_config_checked_VIPS' to refresh its cached result.")
endif()
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale)
if(NOT FFMPEG_LDFLAGS)
  message(FATAL_ERROR "pkg-config could not resolve the FFmpeg development libraries")
endif()
pkg_check_modules(DEEPZOOM REQUIRED IMPORTED_TARGET libxml-2.0 libcurl>=7.62.0)
find_package(glfw3 3.3 REQUIRED)
find_package(OpenGL REQUIRED)

include(FetchContent)
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG f5befd2d29e66809cd1110a152e375a7f1981f06
  GIT_SHALLOW FALSE)
FetchContent_Declare(nfd
  GIT_REPOSITORY https://github.com/btzy/nativefiledialog-extended.git
  GIT_TAG cf47e2a62ba2186d3ed9cc9fb54f6a0506970710
  GIT_SHALLOW FALSE)
FetchContent_Declare(nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG 65ee68451d8eb2b5f3a30b410476ab83deb3289b
  GIT_SHALLOW FALSE)
if(APPLE)
  enable_language(OBJC)
endif()
FetchContent_MakeAvailable(imgui)
FetchContent_MakeAvailable(nfd)
FetchContent_MakeAvailable(nlohmann_json)

add_library(vliv_imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl2.cpp)
target_include_directories(vliv_imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(vliv_imgui PUBLIC glfw OpenGL::GL)

add_library(vliv_image STATIC portable/image.cpp portable/avi.cpp portable/deepzoom.cpp portable/http.cpp portable/khufu.cpp portable/plugins.cpp portable/tile_budget.cpp portable/viewer_status.cpp portable/overview.cpp)
target_include_directories(vliv_image PUBLIC portable)
target_link_libraries(vliv_image PUBLIC PkgConfig::VIPS PkgConfig::FFMPEG PkgConfig::DEEPZOOM ${CMAKE_DL_LIBS}
  PRIVATE nlohmann_json::nlohmann_json)

add_executable(vliv-portable portable/main.cpp)
target_link_libraries(vliv-portable PRIVATE vliv_image vliv_imgui nfd)

add_library(vliv_debug_plugin MODULE portable/debug_plugin.c)
target_include_directories(vliv_debug_plugin PRIVATE portable)
set_target_properties(vliv_debug_plugin PROPERTIES
  PREFIX ""
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")

include(CTest)
if(BUILD_TESTING)
  add_executable(vliv_overview_test portable/overview_test.cpp)
  target_link_libraries(vliv_overview_test PRIVATE vliv_image)
  add_test(NAME portable-overview COMMAND vliv_overview_test)
  add_executable(vliv_tile_test portable/tile_budget_test.cpp)
  target_link_libraries(vliv_tile_test PRIVATE vliv_image)
  add_test(NAME portable-tile-budget COMMAND vliv_tile_test)
  add_executable(vliv_image_test portable/image_test.cpp)
  target_link_libraries(vliv_image_test PRIVATE vliv_image)
  add_test(NAME portable-image
    COMMAND vliv_image_test $<TARGET_FILE:vliv_debug_plugin> ${CMAKE_BINARY_DIR})
  add_executable(vliv_format_test portable/format_test.cpp)
  target_link_libraries(vliv_format_test PRIVATE vliv_image)
  add_test(NAME portable-formats COMMAND vliv_format_test ${CMAKE_BINARY_DIR})
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_executable(vliv_khufu_test portable/khufu_test.cpp)
    target_link_libraries(vliv_khufu_test PRIVATE vliv_image)
    add_test(NAME khufu-image COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/portable/khufu_test_server.py $<TARGET_FILE:vliv_khufu_test>)
  else()
    message(WARNING "Python 3 not found; Khufu mock server tests will not run")
  endif()
  find_program(FFMPEG_EXECUTABLE ffmpeg)
  if(FFMPEG_EXECUTABLE)
    add_executable(vliv_avi_test portable/avi_test.cpp)
    target_link_libraries(vliv_avi_test PRIVATE vliv_image)
    add_test(NAME avi-fixture COMMAND ${FFMPEG_EXECUTABLE} -y -v error
      -f lavfi -i testsrc2=size=32x16:rate=1 -frames:v 101 -c:v ffv1
      ${CMAKE_BINARY_DIR}/vliv-test.avi)
    set_tests_properties(avi-fixture PROPERTIES FIXTURES_SETUP avi)
    add_test(NAME avi-image COMMAND vliv_avi_test ${CMAKE_BINARY_DIR}/vliv-test.avi)
    set_tests_properties(avi-image PROPERTIES FIXTURES_REQUIRED avi)
    add_test(NAME avi-cleanup COMMAND ${CMAKE_COMMAND} -E rm -f ${CMAKE_BINARY_DIR}/vliv-test.avi)
    set_tests_properties(avi-cleanup PROPERTIES FIXTURES_CLEANUP avi)
  else()
    message(WARNING "ffmpeg executable not found; AVI fixture tests will not run")
  endif()
endif()
