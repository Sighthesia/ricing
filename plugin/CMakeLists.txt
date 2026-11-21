# In-process beat tracker for Afloat, exported as the QML module `Afloat.Beat`.
#
# Quickshell treats the config root as a QML import path, so the module has to
# live at <config root>/Afloat/Beat/ for `import Afloat.Beat` to resolve. Only
# the module itself is written into the repo; the build directory stays outside
# it:
#
#   cmake -S plugin -B /tmp/afloat-beat-build -DCMAKE_BUILD_TYPE=Release
#   cmake --build /tmp/afloat-beat-build -j
#
# A missing module is not fatal: services/SpectrumService.qml loads it through a
# Loader and falls back to scripts/beat_tracker_bridge.py.
cmake_minimum_required(VERSION 3.21)
project(AfloatBeat VERSION 1.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(AFLOAT_CONFIG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(AFLOAT_BEAT_MODULE_DIR "${AFLOAT_CONFIG_ROOT}/Afloat/Beat")
set(QT_QML_OUTPUT_DIRECTORY "${AFLOAT_CONFIG_ROOT}")

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Qml)
qt_standard_project_setup()
qt_policy(SET QTP0001 NEW)

find_package(PkgConfig REQUIRED)
pkg_check_modules(Aubio REQUIRED IMPORTED_TARGET aubio)
pkg_check_modules(PipeWire REQUIRED IMPORTED_TARGET libpipewire-0.3)

qt_add_qml_module(afloatbeat
    URI Afloat.Beat
    VERSION 1.0
    SOURCES
        src/beattracker.cpp
        src/beattracker.hpp
)

qt_query_qml_module(afloatbeat PLUGIN_TARGET afloatbeat_plugin)

# Both libraries are loaded from the module directory, so they belong next to
# the qmldir: the plugin finds its backing library through $ORIGIN, not through
# a runpath into a build tree that may not exist next boot.
set_target_properties(${afloatbeat_plugin}
    PROPERTIES
        BUILD_RPATH "$ORIGIN"
        BUILD_RPATH_USE_ORIGIN TRUE
        INSTALL_RPATH "$ORIGIN"
)
set_target_properties(afloatbeat PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${AFLOAT_BEAT_MODULE_DIR}")

# The generated type registration includes the headers by bare name.
target_include_directories(afloatbeat PRIVATE src)

target_link_libraries(afloatbeat PRIVATE Qt::Core Qt::Qml PkgConfig::Aubio PkgConfig::PipeWire)
