cmake_minimum_required(VERSION 3.20)
project(MeTranslate VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(me_translate_core STATIC
    src/languages.cpp
    src/json_mini.cpp
    src/sse_parser.cpp
    src/config.cpp
)
target_include_directories(me_translate_core PUBLIC src)

if(WIN32)
    target_compile_definitions(me_translate_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(me_translate_core PRIVATE /W4 /EHsc /utf-8)
    endif()
else()
    target_compile_options(me_translate_core PRIVATE -Wall -Wextra)
endif()

add_library(me_translate_updater STATIC src/updater.cpp)
target_link_libraries(me_translate_updater PUBLIC me_translate_core)
if(WIN32)
    target_sources(me_translate_updater PRIVATE src/win32_util.cpp)
    target_link_libraries(me_translate_updater PUBLIC winhttp user32)
    if(MSVC)
        target_compile_options(me_translate_updater PRIVATE /W4 /EHsc /utf-8)
    endif()
else()
    find_package(CURL REQUIRED)
    target_link_libraries(me_translate_updater PUBLIC CURL::libcurl)
endif()

if(WIN32)
    add_executable(MeTranslate WIN32
        src/main.cpp
        src/ui_theme.cpp
        src/translate_client.cpp
        src/app.rc
    )
    set_target_properties(MeTranslate PROPERTIES OUTPUT_NAME "Me Translate")
    target_link_libraries(MeTranslate PRIVATE
        me_translate_updater
        comctl32
        shell32
        gdi32
        dwmapi
        uxtheme
    )
    if(MSVC)
        target_compile_options(MeTranslate PRIVATE /W4 /EHsc /utf-8)
        target_link_options(MeTranslate PRIVATE /MANIFEST:EMBED)
    endif()
elseif(APPLE)
    enable_language(OBJCXX)
    find_package(CURL REQUIRED)
    add_executable(MeTranslate MACOSX_BUNDLE
        src/platform/macos/main_macos.mm
        src/platform/posix/translate_client_curl.cpp
    )
    set_target_properties(MeTranslate PROPERTIES
        OUTPUT_NAME "Me Translate"
        MACOSX_BUNDLE_BUNDLE_NAME "Me Translate"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.metranslate.app"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    )
    target_link_libraries(MeTranslate PRIVATE
        me_translate_updater
        CURL::libcurl
        "-framework Cocoa"
        "-framework Carbon"
    )
else()
    find_package(CURL REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
    add_executable(MeTranslate
        src/platform/linux/main_linux.cpp
        src/platform/posix/translate_client_curl.cpp
    )
    set_target_properties(MeTranslate PROPERTIES OUTPUT_NAME "me-translate")
    target_include_directories(MeTranslate PRIVATE ${GTK3_INCLUDE_DIRS})
    target_link_libraries(MeTranslate PRIVATE
        me_translate_updater
        CURL::libcurl
        ${GTK3_LIBRARIES}
        pthread
    )
endif()

add_executable(me_translate_tests
    tests/unit_tests.cpp
)
target_link_libraries(me_translate_tests PRIVATE me_translate_updater)
if(MSVC)
    target_compile_options(me_translate_tests PRIVATE /W4 /EHsc /utf-8)
endif()
