cmake_minimum_required(VERSION 3.10)
project(VideoStreamModule VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -pthread")

# Клиент требует SDL2, сервер — нет. На headless-платах (например, ARM-устройствах
# без дисплея) SDL2 не нужен, поэтому клиент можно отключить при конфигурации:
#   cmake -DBUILD_CLIENT=OFF ..
option(BUILD_CLIENT "Build video_client (requires SDL2)" ON)

# Опция GPL-сборки. Включает libx264 (энкодер H.264) в цепочку выбора кодека
# на сервере. Требует FFmpeg, собранного с --enable-gpl --enable-libx264.
# Сборки с этим флагом НЕЛЬЗЯ распространять (передавать коллегам, класть
# в релизы, CI-артефакты, Docker-образы) — только локальные тесты.
option(ENABLE_LIBX264 "Build with libx264 (GPL). LOCAL TESTING ONLY, do not distribute binaries!" OFF)
if(ENABLE_LIBX264)
    message(WARNING "============================================================\n"
    "  BUILD WITH GPL (libx264) ENABLED.\n"
    "  Local testing only!\n"
    "  Binaries built with this flag MUST NOT be distributed.\n"
    "============================================================")
endif()

# Находим FFmpeg компоненты
find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG
    libavcodec
    libavformat
    libavdevice
    libavutil
    libswscale
)
if(NOT FFMPEG_FOUND)
    message(FATAL_ERROR
        "FFmpeg libraries not found!\n"
        "Please install the required packages:\n"
        "  sudo apt install libavcodec-dev libavformat-dev libavdevice-dev libavutil-dev libswscale-dev libvpx-dev\n"
        "For other distributions, please install the equivalent development packages for FFmpeg (with VP9 support)."
    )
endif()

# Находим SDL2 — только если собираем клиент.
if(BUILD_CLIENT)
    find_package(SDL2)
    # Если не находится, можно использовать pkg-config:
    # pkg_check_modules(SDL2 REQUIRED sdl2)
    if(NOT SDL2_FOUND)
        message(FATAL_ERROR
            "SDL2 library not found!\n"
            "Please install:\n"
            "  sudo apt install libsdl2-dev\n"
            "For other distributions, install the SDL2 development package.\n"
            "Or configure with -DBUILD_CLIENT=OFF to build only the server."
        )
    endif()
endif()

# Общие заголовки
include_directories(include)

# Сервер
add_executable(video_server
    src/common/logger.cpp
    src/common/protocol.cpp
    src/config/Parser.cpp
    src/config/config_loader.cpp
    src/server/capture.cpp
    src/server/encoder.cpp
    src/server/sender.cpp
    src/server/recorder.cpp
    src/server/stats_receiver.cpp
    src/server/server_main.cpp
)

target_include_directories(video_server PRIVATE include)
target_link_libraries(video_server
    ${FFMPEG_LIBRARIES}
    # ${SDL2_LIBRARIES}   # Серверу SDL2 не нужен, но для простоты не мешает (хотя линковка лишняя). Можно попробовать закомментировать.
    pthread
)
target_compile_options(video_server PRIVATE ${FFMPEG_CFLAGS_OTHER})

# Клиент — только если включён BUILD_CLIENT.
if(BUILD_CLIENT)
    add_executable(video_client
        src/common/logger.cpp
        src/common/protocol.cpp
        src/config/Parser.cpp
        src/config/config_loader.cpp
        src/client/receiver.cpp
        src/client/decoder.cpp
        src/client/renderer.cpp
        src/client/stats_sender.cpp
        src/client/client_main.cpp
    )

    target_include_directories(video_client PRIVATE include)
    target_link_libraries(video_client
        ${FFMPEG_LIBRARIES}
        ${SDL2_LIBRARIES}
        pthread
    )
    target_compile_options(video_client PRIVATE ${FFMPEG_CFLAGS_OTHER})
endif()

# Проброс ENABLE_LIBX264 в код сервера — только для серверного таргета,
# потому что декодер H.264 не требует GPL => на клиенте доступен всегда.
if(ENABLE_LIBX264)
    target_compile_definitions(video_server PRIVATE ENABLE_LIBX264=1)
endif()
