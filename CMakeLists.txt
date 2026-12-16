cmake_minimum_required(VERSION 3.22)

project(SpBridge LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "SpBridge targets Windows x64 only")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Installed Backlane SDK (cmake --install <build> --prefix <stage> --component SDK).
# Pass -DBacklaneSDK_DIR=<stage>/lib/cmake/BacklaneSDK on the configure line.
find_package(BacklaneSDK CONFIG REQUIRED)

set(SP_LUA_SCRIPT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lua")
set(SP_COMMON_DEFINITIONS UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

# ---------------------------------------------------------------------------------------------
# SpBridgeCore.dll: shared injection / Lua runtime / cfg state, loaded on demand by the
# category plugins (single instance per process).
# ---------------------------------------------------------------------------------------------
add_library(sp_bridge_core SHARED
    src/core.cpp
    src/log.cpp
    src/lua_host.cpp
    src/wrapper.cpp
    src/third_party/hde/hde64.c)
set_target_properties(sp_bridge_core PROPERTIES
    PREFIX ""
    OUTPUT_NAME "SpBridgeCore"
    PDB_NAME "SpBridgeCore"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/core"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/core"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/core"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/core")
target_include_directories(sp_bridge_core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/hde")
target_link_libraries(sp_bridge_core PRIVATE Backlane::sdk)
target_compile_definitions(sp_bridge_core PRIVATE ${SP_COMMON_DEFINITIONS} SP_CORE_BUILD)
target_compile_options(sp_bridge_core PRIVATE /utf-8 /W4 /EHsc)

install(TARGETS sp_bridge_core
    RUNTIME DESTINATION Backlane COMPONENT GameRuntime
    LIBRARY DESTINATION Backlane COMPONENT GameRuntime)

# ---------------------------------------------------------------------------------------------
# Category plugins: one thin Backlane plugin package per feature category.
# ---------------------------------------------------------------------------------------------
function(sp_add_category_plugin target package manifest group)
    backlane_add_plugin(${target}
        SOURCES ui_plugin.cpp
        MANIFEST manifests/${manifest}
        PACKAGE_NAME ${package})
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(${target} PRIVATE ${SP_COMMON_DEFINITIONS} SP_PLUGIN_GROUP=${group})
    target_compile_options(${target} PRIVATE /utf-8)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/lua"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${SP_LUA_SCRIPT_DIR}/bridge_init.lua"
                "${SP_LUA_SCRIPT_DIR}/probe.lua"
                "${SP_LUA_SCRIPT_DIR}/main_runtime.lua"
                "$<TARGET_FILE_DIR:${target}>/lua"
        COMMENT "Copying Lua scripts into ${package}")
    install(FILES
            "${SP_LUA_SCRIPT_DIR}/bridge_init.lua"
            "${SP_LUA_SCRIPT_DIR}/probe.lua"
            "${SP_LUA_SCRIPT_DIR}/main_runtime.lua"
            DESTINATION "Backlane/plugins/${package}/lua"
            COMPONENT GameRuntime)
endfunction()

sp_add_category_plugin(sp_bridge_combat SpBridge1Combat combat.json 0)
sp_add_category_plugin(sp_bridge_movement SpBridge2Movement movement.json 1)
sp_add_category_plugin(sp_bridge_world SpBridge3World world.json 2)
sp_add_category_plugin(sp_bridge_automation SpBridge4Automation automation.json 3)
sp_add_category_plugin(sp_bridge_display SpBridge5Display display.json 4)
