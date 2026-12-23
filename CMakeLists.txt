cmake_minimum_required(VERSION 3.24)

project(RecoilModelEditor VERSION 0.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(RME_BUILD_GUI "Build the Qt 6 desktop application" ON)
option(RME_BUILD_CLI "Build the rmodel command line tool" ON)
if(WIN32)
    set(RME_BUILD_TESTS_DEFAULT OFF)
else()
    set(RME_BUILD_TESTS_DEFAULT ON)
endif()
option(RME_BUILD_TESTS "Build GoogleTest based tests (Linux/POSIX test harness)" ${RME_BUILD_TESTS_DEFAULT})
option(RME_ENABLE_WARNINGS "Enable compiler warnings for project targets" ON)

include(GNUInstallDirs)
enable_testing()

find_package(ZLIB REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(assimp CONFIG REQUIRED)

set(RME_WARNING_FLAGS)
if(RME_ENABLE_WARNINGS)
    if(MSVC)
        list(APPEND RME_WARNING_FLAGS /W4 /permissive- /utf-8)
    else()
        list(APPEND RME_WARNING_FLAGS -Wall -Wextra -Wpedantic)
    endif()
endif()

function(rme_configure_target target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    if(RME_WARNING_FLAGS)
        target_compile_options(${target} PRIVATE ${RME_WARNING_FLAGS})
    endif()
    target_compile_definitions(${target} PUBLIC GLM_ENABLE_EXPERIMENTAL RME_VERSION="${PROJECT_VERSION}")
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# rme_core: GUI- and OpenGL-independent model editing core
# ---------------------------------------------------------------------------
file(GLOB_RECURSE RME_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/scene/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/editor/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/formats/s3o/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/importers/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/exporters/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/collision/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/animation/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/materials/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/optimization/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/project/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/*.cpp"
)
add_library(rme_core STATIC ${RME_CORE_SOURCES})
target_include_directories(rme_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
rme_configure_target(rme_core)
target_link_libraries(rme_core
    PUBLIC glm::glm
    PRIVATE assimp::assimp nlohmann_json::nlohmann_json ZLIB::ZLIB
)

# ---------------------------------------------------------------------------
# rme_renderer + GUI application
# ---------------------------------------------------------------------------
if(RME_BUILD_GUI)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets OpenGL OpenGLWidgets Concurrent)
    find_package(OpenGL REQUIRED)

    file(GLOB_RECURSE RME_RENDERER_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/*.h"
    )
    add_library(rme_renderer STATIC ${RME_RENDERER_SOURCES})
    set_target_properties(rme_renderer PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
    target_include_directories(rme_renderer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    rme_configure_target(rme_renderer)
    target_link_libraries(rme_renderer PUBLIC rme_core Qt6::Widgets Qt6::OpenGL Qt6::OpenGLWidgets OpenGL::GL)

    file(GLOB_RECURSE RME_APP_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.ui"
    )
    list(FILTER RME_APP_SOURCES EXCLUDE REGEX "/src/app/main\\.cpp$")
    add_library(rme_app STATIC ${RME_APP_SOURCES})
    set_target_properties(rme_app PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
    target_include_directories(rme_app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    rme_configure_target(rme_app)
    target_link_libraries(rme_app PUBLIC rme_renderer rme_core Qt6::Widgets Qt6::OpenGLWidgets Qt6::Concurrent)

    set(RME_APP_MAIN_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/app/main.cpp")
    if(WIN32)
        add_executable(recoil-model-editor WIN32 ${RME_APP_MAIN_SOURCES})
    else()
        add_executable(recoil-model-editor ${RME_APP_MAIN_SOURCES})
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/resources.qrc")
        target_sources(recoil-model-editor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/resources/resources.qrc")
    endif()
    set_target_properties(recoil-model-editor PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
    target_include_directories(recoil-model-editor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    rme_configure_target(recoil-model-editor)
    target_link_libraries(recoil-model-editor PRIVATE rme_app)

    install(TARGETS recoil-model-editor RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------
if(RME_BUILD_CLI)
    file(GLOB_RECURSE RME_CLI_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/cli/*.cpp"
    )
    add_executable(rmodel ${RME_CLI_SOURCES})
    rme_configure_target(rmodel)
    target_link_libraries(rmodel PRIVATE rme_core)
    install(TARGETS rmodel RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(RME_BUILD_TESTS)
    find_package(GTest CONFIG REQUIRED)
    file(GLOB RME_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h"
    )
    if(RME_TEST_SOURCES)
        add_executable(rme_tests ${RME_TEST_SOURCES})
        rme_configure_target(rme_tests)
        target_include_directories(rme_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        target_link_libraries(rme_tests PRIVATE rme_core GTest::gtest GTest::gtest_main)
        target_compile_definitions(rme_tests PRIVATE
            RME_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
        )
        if(RME_BUILD_CLI)
            target_compile_definitions(rme_tests PRIVATE
                RME_CLI_DEFAULT_PATH="$<TARGET_FILE:rmodel>"
            )
            add_dependencies(rme_tests rmodel)
        endif()
        include(GoogleTest)
        gtest_discover_tests(rme_tests DISCOVERY_TIMEOUT 30)
    endif()

    if(RME_BUILD_GUI)
        file(GLOB RME_RENDERER_TEST_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/*.h"
        )
        if(RME_RENDERER_TEST_SOURCES)
            add_executable(rme_renderer_tests ${RME_RENDERER_TEST_SOURCES})
            rme_configure_target(rme_renderer_tests)
            target_include_directories(rme_renderer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
            target_link_libraries(rme_renderer_tests PRIVATE rme_renderer rme_core GTest::gtest GTest::gtest_main)
            target_compile_definitions(rme_renderer_tests PRIVATE
                RME_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
            )
            gtest_discover_tests(rme_renderer_tests DISCOVERY_TIMEOUT 30)
        endif()

        find_package(Qt6 6.5 QUIET COMPONENTS Test)
        if(Qt6Test_FOUND AND TARGET rme_app)
            file(GLOB RME_GUI_TEST_SOURCES CONFIGURE_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/gui/*.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/gui/*.h"
            )
            if(RME_GUI_TEST_SOURCES)
                add_executable(rme_gui_tests ${RME_GUI_TEST_SOURCES})
                if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/resources.qrc")
                    target_sources(rme_gui_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/resources/resources.qrc")
                endif()
                set_target_properties(rme_gui_tests PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
                rme_configure_target(rme_gui_tests)
                target_include_directories(rme_gui_tests PRIVATE
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/gui"
                )
                target_link_libraries(rme_gui_tests PRIVATE
                    rme_app rme_renderer rme_core
                    Qt6::Widgets Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Test
                )
                target_compile_definitions(rme_gui_tests PRIVATE
                    RME_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
                )
                # CI can use Xvfb/xcb for a real OpenGL context; keep offscreen as the local default.
                set(RME_TEST_QPA_PLATFORM "offscreen" CACHE STRING "Qt platform for GUI tests")
                add_test(NAME rme_gui_tests COMMAND rme_gui_tests)
                set_tests_properties(rme_gui_tests PROPERTIES
                    ENVIRONMENT "QT_QPA_PLATFORM=${RME_TEST_QPA_PLATFORM};QT_SCALE_FACTOR=1"
                    LABELS gui
                    TIMEOUT 120
                )
            endif()
        endif()
    endif()
endif()

install(FILES
    README.md
    README.ru.md
    CONTRIBUTING.md
    SECURITY.md
    THIRD_PARTY_NOTICES.md
    LICENSE
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
    OPTIONAL
)


# Native Linux distribution packages reuse the normal install tree.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND RME_BUILD_GUI AND RME_BUILD_CLI)
    install(FILES packaging/recoil-model-editor.desktop DESTINATION share/applications)
    install(FILES packaging/icons/recoil-model-editor.svg DESTINATION share/icons/hicolor/scalable/apps)
    install(FILES packaging/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml DESTINATION share/metainfo)
    install(FILES packaging/QUICKSTART.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
    install(FILES packaging/README.md DESTINATION ${CMAKE_INSTALL_DOCDIR} RENAME PACKAGING.md)
    set(CPACK_PACKAGE_NAME "recoil-model-editor")
    set(CPACK_PACKAGE_VENDOR "Recoil Model Editor")
    set(CPACK_PACKAGE_CONTACT "Recoil Model Editor maintainers")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "3D model editor and S3O/Lua package exporter for Recoil Engine")
    set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/Sesdear/Recoil-Model-Editor")
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
    set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Recoil Model Editor maintainers <56186901+Sesdear@users.noreply.github.com>")
    set(CPACK_DEBIAN_PACKAGE_SECTION "graphics")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-qpa-plugins")
    set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-only")
    set(CPACK_RPM_PACKAGE_GROUP "Applications/Multimedia")
    set(CPACK_RPM_PACKAGE_AUTOREQPROV ON)
    set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtbase-gui")
    # Do not claim ownership of shared system directories in the RPM.
    set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
        "/usr/share/applications" "/usr/share/doc"
        "/usr/share/metainfo" "/usr/share/icons" "/usr/share/icons/hicolor"
        "/usr/share/icons/hicolor/scalable" "/usr/share/icons/hicolor/scalable/apps")
    include(CPack)
endif()
