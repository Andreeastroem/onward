cmake_minimum_required(VERSION 3.24)
project(onward_core VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ONWARD_BUILD_TESTS "Build the doctest suite" ON)
option(ONWARD_SANITIZE "Build with AddressSanitizer and UBSan" OFF)

set(ONWARD_DOCS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../docs")

# --- Version: project version + hash of the core sources -------------------------------
# Re-configures automatically when any core source changes, so the hash never goes stale.
file(GLOB_RECURSE ONWARD_HASHED_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/include/*" "${CMAKE_CURRENT_SOURCE_DIR}/src/*")
list(SORT ONWARD_HASHED_SOURCES)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${ONWARD_HASHED_SOURCES})
set(_onward_concat "")
foreach(_f IN LISTS ONWARD_HASHED_SOURCES)
  file(RELATIVE_PATH _rel "${CMAKE_CURRENT_SOURCE_DIR}" "${_f}")
  file(READ "${_f}" _content)
  string(APPEND _onward_concat "${_rel}\n${_content}\n")
endforeach()
string(SHA256 _onward_full_hash "${_onward_concat}")
string(SUBSTRING "${_onward_full_hash}" 0 12 ONWARD_SOURCE_HASH)
configure_file(src/version.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/generated/onward/version.hpp" @ONLY)

# --- Simulation core library ------------------------------------------------------------
add_library(onward_core STATIC
  src/world.cpp
  src/nav.cpp
  src/economy.cpp
  src/scenarios.cpp
  src/onward_c.cpp)
target_include_directories(onward_core
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

if(MSVC)
  target_compile_options(onward_core PRIVATE /W4 /permissive-)
else()
  target_compile_options(onward_core PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()

if(ONWARD_SANITIZE AND NOT MSVC)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
  target_compile_options(onward_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(onward_core PUBLIC -fsanitize=address,undefined)
endif()

if(EMSCRIPTEN)
  # --- Docs build: docs/assets/js/sim-core.js (tech-stack-decision#docs-integration) -----
  # SINGLE_FILE embeds the WASM, so the docs load it with a plain <script> from file://.
  add_executable(sim_core src/wasm_entry.cpp)
  target_link_libraries(sim_core PRIVATE onward_core)
  set_target_properties(sim_core PROPERTIES OUTPUT_NAME "sim-core" SUFFIX ".js")
  set(_exports
    _onward_version _onward_ticks_per_second _onward_unit_stride _onward_hit_stride
    _onward_projectile_stride _onward_projectile_count _onward_projectiles_view
    _onward_final_hit_damage _onward_world_create _onward_world_destroy _onward_set_collision_mode _onward_add_unit
    _onward_command _onward_step _onward_tick _onward_unit_count _onward_units_view
    _onward_hit_count _onward_hits_view _onward_team_alive _onward_team_hp
    _onward_team_damage_dealt _onward_load_mirror_scenario _onward_state_hash_hex
    _onward_site_stride _onward_hive_stride _onward_deposit_stride _onward_set_carry_capacity
    _onward_set_terrain _onward_flow_field_view _onward_add_site _onward_add_patch _onward_add_hive
    _onward_site_count _onward_sites_view _onward_patch_count _onward_patches_view _onward_patch_stride _onward_slot_count _onward_slots_view _onward_slot_stride _onward_hive_count _onward_hives_view
    _onward_deposit_count _onward_deposits_view _onward_team_credited _onward_team_in_transit
    _onward_team_deposits _onward_team_round_trip_ticks _onward_team_round_trips
    _onward_load_corner_scenario _onward_load_gather_scenario
    _malloc _free)
  list(JOIN _exports "," _exports_csv)
  target_link_options(sim_core PRIVATE
    "-sMODULARIZE=1"
    "-sEXPORT_NAME=OnwardSimCore"
    "-sSINGLE_FILE=1"
    "-sENVIRONMENT=web,node"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sFILESYSTEM=0"
    "-sEXPORTED_FUNCTIONS=${_exports_csv}"
    "-sEXPORTED_RUNTIME_METHODS=cwrap,UTF8ToString,HEAP32,HEAPU32,HEAPU8"
    "--no-entry")
  add_custom_command(TARGET sim_core POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:sim_core>" "${ONWARD_DOCS_DIR}/assets/js/sim-core.js"
    COMMENT "Copying sim-core.js into docs/assets/js")
  return()
endif()

# --- Headless CLI -----------------------------------------------------------------------
add_executable(onward_fight tools/onward_fight.cpp)
target_link_libraries(onward_fight PRIVATE onward_core)
target_include_directories(onward_fight PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# --- Tests ------------------------------------------------------------------------------
if(ONWARD_BUILD_TESTS)
  include(FetchContent)
  FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG v2.4.12
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(doctest)

  enable_testing()
  add_executable(onward_tests
    tests/main.cpp
    tests/test_fixed.cpp
    tests/test_spec_tables.cpp
    tests/test_combat.cpp
    tests/test_determinism.cpp
    tests/test_nav.cpp
    tests/test_gather.cpp)
  target_link_libraries(onward_tests PRIVATE onward_core doctest::doctest)
  target_compile_definitions(onward_tests PRIVATE ONWARD_DOCS_DIR="${ONWARD_DOCS_DIR}")
  add_test(NAME onward_tests COMMAND onward_tests)
endif()
