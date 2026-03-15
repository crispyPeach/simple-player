cmake_minimum_required(VERSION 3.20)
project(player C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ── 查找依赖（通过 pkg-config）──────────────────────────────────────────────
find_package(PkgConfig REQUIRED)

pkg_check_modules(AVCODEC    REQUIRED libavcodec)
pkg_check_modules(AVFORMAT   REQUIRED libavformat)
pkg_check_modules(AVUTIL     REQUIRED libavutil)
pkg_check_modules(SWSCALE    REQUIRED libswscale)
pkg_check_modules(SWRESAMPLE REQUIRED libswresample)
pkg_check_modules(SDL2       REQUIRED sdl2)

# ── 源文件 ───────────────────────────────────────────────────────────────────
add_executable(player
    src/main.c
    src/demux.c
    src/decode.c
    src/render.c
    src/audio.c
    src/packet_queue.c
    src/frame_queue.c
)

# ── Include 目录 ─────────────────────────────────────────────────────────────
target_include_directories(player PRIVATE
    ${AVCODEC_INCLUDE_DIRS}
    ${AVFORMAT_INCLUDE_DIRS}
    ${AVUTIL_INCLUDE_DIRS}
    ${SWSCALE_INCLUDE_DIRS}
    ${SWRESAMPLE_INCLUDE_DIRS}
    ${SDL2_INCLUDE_DIRS}
    src   # 让各模块互相 include 不需要路径前缀
)

# ── 库搜索路径 ───────────────────────────────────────────────────────────────
target_link_directories(player PRIVATE
    ${AVCODEC_LIBRARY_DIRS}
    ${SDL2_LIBRARY_DIRS}
)

# ── 链接库 ───────────────────────────────────────────────────────────────────
target_link_libraries(player PRIVATE
    ${AVCODEC_LIBRARIES}
    ${AVFORMAT_LIBRARIES}
    ${AVUTIL_LIBRARIES}
    ${SWSCALE_LIBRARIES}
    ${SWRESAMPLE_LIBRARIES}
    ${SDL2_LIBRARIES}
)

# ── 编译选项 ─────────────────────────────────────────────────────────────────
target_compile_options(player PRIVATE
    ${AVCODEC_CFLAGS_OTHER}
    -Wall -Wextra
)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()
