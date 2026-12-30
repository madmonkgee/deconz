cmake_minimum_required(VERSION 3.13)

project(conn_monitor_plugin VERSION 2.33.4 LANGUAGES C;CXX)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Qt 6.8 requires C++17.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

if (QT_VERSION_MAJOR EQUAL 6)
    find_package(Qt6 COMPONENTS Core Widgets REQUIRED)
else()
    find_package(Qt5 COMPONENTS Core Widgets REQUIRED)
endif()


#--- deCONZ library ---------------------------------------------------

include(FetchContent)

if (NOT DECONZ_FULL_BUILD)

FetchContent_Declare(
  deconzlib
  GIT_REPOSITORY https://github.com/dresden-elektronik/deconz-lib.git
  GIT_TAG        main
)
# FetchContent_MakeAvailable(deconzlib)
# FetchContent_MakeAvailable requires CMake 3.14, but Debian Buster has only 3.13
FetchContent_GetProperties(deconzlib)
if (NOT deconzlib_POPULATED)
    FetchContent_Populate(deconzlib)
    add_subdirectory(${deconzlib_SOURCE_DIR} ${deconzlib_BINARY_DIR})
endif()

endif() # NOT DECONZ_FULL_BUILD
#----------------------------------------------------------------------

#--- SQLite -----------------------------------------------------------
# Full deCONZ builds provide SQLite::SQLite3 (ALIAS deconzsqlite3) from lib/sqlite3.
# Standalone plugin builds reuse the in-tree amalgamation fetch.
if (NOT TARGET SQLite::SQLite3)
    if (EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../../lib/sqlite3/CMakeLists.txt")
        add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../../lib/sqlite3"
                         "${CMAKE_CURRENT_BINARY_DIR}/sqlite3")
        # The plugin hides its own symbols. SQLite must still export sqlite3_* for the plugin to load.
        set_target_properties(deconzsqlite3 PROPERTIES
            C_VISIBILITY_PRESET default
            VISIBILITY_INLINES_HIDDEN OFF)
    else()
        message(FATAL_ERROR "conn_monitor_plugin requires SQLite::SQLite3 (deconzsqlite3)")
    endif()
endif()
#----------------------------------------------------------------------

set(PLUGIN_INCLUDE_FILES
    conn_monitor_plugin.h
    conn_monitor_widget.h
    conn_monitor_db.h
    conn_monitor_names.h
)

add_library(${PROJECT_NAME} SHARED
    ${PLUGIN_INCLUDE_FILES}

    conn_monitor_plugin.cpp
    conn_monitor_widget.cpp
    conn_monitor_db.cpp
    conn_monitor_names.cpp
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    OUTPUT_NAME conn_monitor_plugin
)

target_link_libraries(${PROJECT_NAME}
    PRIVATE Qt${QT_VERSION_MAJOR}::Core
    PRIVATE Qt${QT_VERSION_MAJOR}::Gui
    PRIVATE Qt${QT_VERSION_MAJOR}::Widgets
    PRIVATE SQLite::SQLite3
    PRIVATE deCONZLib
)

#--------------------------------------------------------------
include(GNUInstallDirs)

if (UNIX)
    if (APPLE)
        set_target_properties(${PROJECT_NAME} PROPERTIES
            INSTALL_RPATH @loader_path)
    else()
        set_target_properties(${PROJECT_NAME} PROPERTIES
            INSTALL_RPATH "${CMAKE_INSTALL_FULL_LIBDIR}")
    endif()
endif()


if (${CMAKE_SYSTEM_NAME} MATCHES "Linux")
    install(TARGETS ${PROJECT_NAME}
        LIBRARY DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/deCONZ/plugins"
    )
endif()
