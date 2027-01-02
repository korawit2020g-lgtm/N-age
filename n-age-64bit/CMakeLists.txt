cmake_minimum_required(VERSION 3.20)

project(nage64_server
    VERSION 0.2.0
    DESCRIPTION "N-Age 64-bit native C++20 map server rebuild"
    LANGUAGES CXX
)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "n-age 64bit must be configured for an x64 (64-bit) target.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static MSVC runtime (/MT, /MTd) so nage64_map_server.exe runs standalone
# on Windows Server without requiring a matching VC++ Redistributable install.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(nage64_options INTERFACE)
if(MSVC)
    target_compile_options(nage64_options INTERFACE
        /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus
        /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00
    )
else()
    target_compile_options(nage64_options INTERFACE -Wall -Wextra -Wpedantic)
endif()

add_library(nage64_core STATIC
    src/packet_framing.cpp
    src/spawn_world.cpp
    src/npc_shop.cpp
    src/personal_shop.cpp
    src/combat_rules.cpp
    src/special_rules.cpp
    src/boss_rules.cpp
    src/chat_rules.cpp
    src/gm_commands.cpp
    src/party_rules.cpp
    src/trade_rules.cpp
    src/union_rules.cpp
    src/upgrade_rules.cpp
    src/warehouse_rules.cpp
    src/player_rules.cpp
    src/map_rules.cpp
    src/drop_engine.cpp
    src/config.cpp
    src/logger.cpp
    src/packet_dispatcher.cpp
    src/net_server.cpp
    src/peer_client.cpp
    src/peer_registry.cpp
    src/game_data.cpp
    src/character_store.cpp
    src/legacy_char_codec.cpp
    src/legacy_client_crypto.cpp
    src/legacy_enter_world.cpp
    src/database_odbc.cpp
    src/game_store.cpp
    src/world_grid.cpp
    src/buff_manager.cpp
    src/inventory.cpp
    src/upgrade_engine.cpp
    src/combat_boss.cpp
    src/social_manager.cpp
    src/handlers_system.cpp
    src/handlers_world.cpp
    src/handlers_inventory.cpp
    src/handlers_economy.cpp
    src/handlers_store_portal.cpp
    src/handlers_chmap.cpp
    src/handlers_relay_ext.cpp
    src/handlers_lifecycle.cpp
    src/handlers_world_ext.cpp
    src/handlers_0c_0d_0f.cpp
    src/handlers_group_0e.cpp
    src/handlers_inventory_ext.cpp
    src/handlers_direct_reply.cpp
    src/handlers_gameplay_core.cpp
    src/handlers_boot_tables.cpp
    src/handlers_gameplay_v2.cpp
    src/map_server_app.cpp
)
target_include_directories(nage64_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(nage64_core PUBLIC nage64_options)
if(WIN32)
    target_link_libraries(nage64_core PUBLIC ws2_32 odbc32)
endif()

add_executable(nage64_map_server
    src/main.cpp
)
target_link_libraries(nage64_map_server PRIVATE nage64_core)

add_executable(nage64_shadow_proxy
    src/shadow_proxy_main.cpp
)
target_link_libraries(nage64_shadow_proxy PRIVATE nage64_core)

add_executable(nage64_peer_hub
    src/peer_hub_main.cpp
)
target_link_libraries(nage64_peer_hub PRIVATE nage64_core)

add_executable(nage64_login_server
    src/login_server_main.cpp
)
target_link_libraries(nage64_login_server PRIVATE nage64_core)

add_executable(nage64_soak_load
    src/soak_load_main.cpp
)
target_link_libraries(nage64_soak_load PRIVATE nage64_core)

option(NAGE64_BUILD_TESTS "Build nage64_tests executable" ON)
if(NAGE64_BUILD_TESTS)
    enable_testing()
    set(NAGE64_ORACLE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../native-rebuild/tests")
    add_executable(nage64_tests
        tests/test_main.cpp
    )
    target_link_libraries(nage64_tests PRIVATE nage64_core)
    if(EXISTS "${NAGE64_ORACLE_DIR}/server_framing_oracle.h" AND EXISTS "${NAGE64_ORACLE_DIR}/server_drop_oracle.h")
        target_compile_definitions(nage64_tests PRIVATE NAGE64_HAS_ORIGINAL_ORACLES=1)
        target_include_directories(nage64_tests PRIVATE
            "${NAGE64_ORACLE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../native-rebuild/src/server"
        )
        message(STATUS "Enabling original N-Age 9.0 binary oracle parity tests from ${NAGE64_ORACLE_DIR}")
    else()
        message(STATUS "Original oracle headers not found; building standalone unit tests only.")
    endif()
    add_test(NAME nage64_tests COMMAND nage64_tests)
endif()
