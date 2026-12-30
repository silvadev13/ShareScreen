cmake_minimum_required(VERSION 3.22)
project(sharescreen VERSION 1.1 LANGUAGES C)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)
# o GLFW vai dentro do executável, para não precisar estar instalado
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 ON)
set(FFMPEG_DIR "" CACHE PATH "Onde ./build.sh instalou o libavcodec")

include(FetchContent)
FetchContent_Declare(vulkui
  URL https://github.com/trindadedev13/VulkUI/archive/7ad63ce73679daa71d48ee378af1600464560f59.tar.gz)
FetchContent_Declare(monocypher
  URL https://github.com/LoupVaillant/Monocypher/archive/refs/tags/4.0.2.tar.gz)
FetchContent_MakeAvailable(vulkui monocypher)
find_package(Threads REQUIRED)

add_library(core STATIC
  src/adb.c
  src/discover.c
  src/link.c
  src/receive.c
  ${monocypher_SOURCE_DIR}/src/monocypher.c)
target_include_directories(core PUBLIC src ${monocypher_SOURCE_DIR}/src)
target_compile_options(core PUBLIC -Wall -Wextra -Wno-format-truncation)
target_link_libraries(core PUBLIC Threads::Threads m)
set_target_properties(core PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(ANDROID)
  add_library(sharescreen SHARED src/main.c src/android.c src/serve.c src/video.c)
  target_link_libraries(sharescreen PRIVATE mediandk)
  target_link_options(sharescreen PRIVATE
    -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,--gc-sections -s)
  set_target_properties(sharescreen PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
else()
  FetchContent_GetProperties(glfw)
  add_executable(sharescreen WIN32 src/main.c src/desktop.c)
  target_include_directories(sharescreen PRIVATE ${FFMPEG_DIR}/include ${glfw_SOURCE_DIR}/deps)
  target_link_libraries(sharescreen PRIVATE ${FFMPEG_DIR}/lib/libavcodec.a ${FFMPEG_DIR}/lib/libavutil.a)
  target_link_options(sharescreen PRIVATE -s)
  if(WIN32)
    target_link_libraries(core PUBLIC ws2_32)
    target_link_libraries(sharescreen PRIVATE bcrypt)
    target_link_options(sharescreen PRIVATE -static)
    enable_language(RC)
    target_sources(sharescreen PRIVATE windows/sharescreen.rc)
  else()
    target_link_libraries(sharescreen PRIVATE m)
    enable_testing()
    add_executable(link_test tests/link_test.c src/serve.c)
    target_link_libraries(link_test PRIVATE core)
    add_test(NAME link COMMAND link_test)
    add_executable(video_test tests/video_test.c src/video.c)
    target_include_directories(video_test PRIVATE src)
    add_test(NAME video COMMAND video_test)
  endif()
endif()
target_link_libraries(sharescreen PRIVATE core vulkui::app vulkui::md3)
