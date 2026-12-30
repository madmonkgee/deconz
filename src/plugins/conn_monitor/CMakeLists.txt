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

set(CONN_MONITOR_GATEWAY_LIBDIR "")

if (NOT DECONZ_FULL_BUILD)
    # Prefer the libraries already installed with the gateway. A standalone
    # FetchContent build links copies from the build tree and embeds that path.
    find_library(CONN_MONITOR_DECONZ_LIBRARY
        NAMES deCONZ
        PATHS /usr/lib /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE} /usr/local/lib
    )
    find_library(CONN_MONITOR_SQLITE_LIBRARY
        NAMES deconzsqlite3
        PATHS /usr/lib /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE} /usr/local/lib
    )
    find_path(CONN_MONITOR_DECONZ_INCLUDE_DIR
        NAMES deconz/node.h
        PATHS /usr/include "${CMAKE_CURRENT_LIST_DIR}/../../lib"
    )
    find_path(CONN_MONITOR_SQLITE_INCLUDE_DIR
        NAMES sqlite3.h
        PATHS /usr/include
    )

    if (CONN_MONITOR_DECONZ_LIBRARY AND NOT CONN_MONITOR_DECONZ_INCLUDE_DIR)
        # The gateway package installs libdeCONZ, but not its headers.
        FetchContent_Declare(
          deconzlib
          GIT_REPOSITORY https://github.com/dresden-elektronik/deconz-lib.git
          GIT_TAG        main
        )
        FetchContent_GetProperties(deconzlib)
        if (NOT deconzlib_POPULATED)
            FetchContent_Populate(deconzlib)
        endif()
        set(CONN_MONITOR_DECONZ_INCLUDE_DIR "${deconzlib_SOURCE_DIR}")
    endif()

    if (CONN_MONITOR_DECONZ_LIBRARY AND CONN_MONITOR_SQLITE_LIBRARY
        AND CONN_MONITOR_DECONZ_INCLUDE_DIR AND CONN_MONITOR_SQLITE_INCLUDE_DIR)
        add_library(deCONZLib SHARED IMPORTED)
        set_target_properties(deCONZLib PROPERTIES
            IMPORTED_LOCATION "${CONN_MONITOR_DECONZ_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${CONN_MONITOR_DECONZ_INCLUDE_DIR};${CONN_MONITOR_DECONZ_INCLUDE_DIR}/deconz"
        )

        add_library(deconzsqlite3 SHARED IMPORTED)
        add_library(SQLite::SQLite3 ALIAS deconzsqlite3)
        set_target_properties(deconzsqlite3 PROPERTIES
            IMPORTED_LOCATION "${CONN_MONITOR_SQLITE_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${CONN_MONITOR_SQLITE_INCLUDE_DIR}"
        )

        get_filename_component(CONN_MONITOR_GATEWAY_LIBDIR "${CONN_MONITOR_DECONZ_LIBRARY}" DIRECTORY)
        message(STATUS "conn_monitor_plugin links ${CONN_MONITOR_DECONZ_LIBRARY} and ${CONN_MONITOR_SQLITE_LIBRARY}")
    endif()
endif()

if (NOT DECONZ_FULL_BUILD AND NOT TARGET deCONZLib)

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
# Standalone plugin builds reuse the in-tree amalgamation fetch when the gateway library is absent.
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
    elseif (CONN_MONITOR_GATEWAY_LIBDIR)
        # The copied plugin must load the gateway libraries, not the build tree.
        set_target_properties(${PROJECT_NAME} PROPERTIES
            BUILD_RPATH "${CONN_MONITOR_GATEWAY_LIBDIR}"
            INSTALL_RPATH "${CONN_MONITOR_GATEWAY_LIBDIR}"
            BUILD_WITH_INSTALL_RPATH ON
            INSTALL_RPATH_USE_LINK_PATH OFF)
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
