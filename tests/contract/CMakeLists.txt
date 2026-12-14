# Contract suites of the Wave 1 Open API v1 lanes, composed for every platform.
#
# Host-neutral suites build and run on linux-x6 and windows-msvc alike. Suites whose
# directory also holds Windows-only fixtures are added first by the lane that owns those
# fixtures on Windows (core/patching adds core/, core/host adds host/, tests/fakegame adds
# attach/ and boot/); here they are added only when that did not happen.
# The data_items and units suites are defined next to their services
# (services/gamedata/v1, services/units).

find_package(Threads REQUIRED)

# Warnings as errors on every portable suite; MSVC gets /W4 and no GCC-only flags.
function(ol_contract_strict target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
  endif()
endfunction()

# One CTest test per case of a suite whose main() takes the case name as argv[1].
# The case names are read from the suite's `{"name", test_fn}` table.
function(ol_contract_cases target prefix source)
  file(STRINGS "${source}" lines REGEX "^[ \t]*\\{\"[A-Za-z0-9_]+\",[ \t]*test_")
  set(count 0)
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "^[ \t]*\\{\"([A-Za-z0-9_]+)\".*$" "\\1" case "${line}")
    add_test(NAME ${prefix}.${case} COMMAND ${target} ${case})
    set_tests_properties(${prefix}.${case} PROPERTIES LABELS "CONTRACT" TIMEOUT 60)
    math(EXPR count "${count} + 1")
  endforeach()
  if(count EQUAL 0)
    message(FATAL_ERROR "ol_contract_cases: no test cases found in ${source}")
  endif()
endfunction()

# ---- Guards (W1-L1) and the hooks API (W1-L2) ------------------------------------
add_subdirectory(guards)
if(NOT TARGET ol_contract_core_hooks_api_tests)
  add_subdirectory(core)
endif()

# ---- Open API v1 dispatch and plugin archives (W1-L3) ----------------------------
if(NOT TARGET ol_api_contract_tests)
  add_subdirectory(host)
endif()

# ---- Lifecycle, net envelope, 0xd0 handshake, facts/replication, wire profiles (W1-L4)
add_executable(ol_contract_lifecycle lifecycle/lifecycle_contract_test.cpp)
target_link_libraries(ol_contract_lifecycle PRIVATE ol_seam_headers)

add_executable(ol_contract_net_envelope net/envelope_contract_test.cpp)
add_executable(ol_contract_handshake handshake/handshake_contract_test.cpp)
add_executable(ol_contract_join_session handshake/join_session_contract_test.cpp)
add_executable(ol_contract_tcpenv handshake/tcpenv_contract_test.cpp)
add_executable(ol_contract_host_wire_abi handshake/host_wire_abi_contract_test.cpp)
target_link_libraries(ol_contract_host_wire_abi PRIVATE ol_seam_headers)
add_executable(ol_contract_facts replication/facts_contract_test.cpp)
add_executable(ol_contract_wire_profile wire_profile/wire_profile_contract_test.cpp)
foreach(target IN ITEMS ol_contract_net_envelope ol_contract_handshake ol_contract_join_session
    ol_contract_facts ol_contract_wire_profile ol_contract_tcpenv)
  target_link_libraries(${target} PRIVATE ol_net_wire Threads::Threads)
endforeach()

add_executable(ol_contract_replication_service replication/replication_service_contract_test.cpp)
target_link_libraries(ol_contract_replication_service PRIVATE ol_replication ol_net_wire)

foreach(suite IN ITEMS
    "ol_contract_lifecycle|contract.lifecycle|lifecycle/lifecycle_contract_test.cpp"
    "ol_contract_net_envelope|contract.net.envelope|net/envelope_contract_test.cpp"
    "ol_contract_handshake|contract.handshake|handshake/handshake_contract_test.cpp"
    "ol_contract_join_session|contract.handshake.join|handshake/join_session_contract_test.cpp"
    "ol_contract_tcpenv|contract.handshake.tcpenv|handshake/tcpenv_contract_test.cpp"
    "ol_contract_host_wire_abi|contract.handshake.host_wire|handshake/host_wire_abi_contract_test.cpp"
    "ol_contract_facts|contract.replication.facts|replication/facts_contract_test.cpp"
    "ol_contract_replication_service|contract.replication.service|replication/replication_service_contract_test.cpp"
    "ol_contract_wire_profile|contract.wire_profile|wire_profile/wire_profile_contract_test.cpp")
  string(REPLACE "|" ";" parts "${suite}")
  list(GET parts 0 target)
  list(GET parts 1 prefix)
  list(GET parts 2 source)
  ol_contract_strict(${target})
  ol_contract_cases(${target} ${prefix} "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
endforeach()

# ---- UI, overlay, input, frame listener and localization (W1-L5) -----------------
add_subdirectory(ui)
add_subdirectory(localization)

# ---- C++20 OOP SDK layer (W1-L8) -------------------------------------------------
add_subdirectory(oop)

# ---- Header coexistence -----------------------------------------------------------
# The X6 gameplay headers compile on their own as C11 and as C++20.
add_executable(ol_contract_gameplay_headers_c gameplay/gameplay_headers_test.c)
target_link_libraries(ol_contract_gameplay_headers_c PRIVATE ol_sdk_headers)
set_target_properties(ol_contract_gameplay_headers_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
set(gameplay_cxx "${CMAKE_CURRENT_BINARY_DIR}/gameplay_headers_test.cpp")
configure_file(gameplay/gameplay_headers_test.c "${gameplay_cxx}" COPYONLY)
add_executable(ol_contract_gameplay_headers_cxx "${gameplay_cxx}")
target_link_libraries(ol_contract_gameplay_headers_cxx PRIVATE ol_sdk_headers)

# The plugin-facing client_world.h and the host backend headers in one translation unit.
add_executable(ol_contract_header_coexist_c header_coexist/header_coexist.c)
target_link_libraries(ol_contract_header_coexist_c PRIVATE ol_sdk_headers)
set_target_properties(ol_contract_header_coexist_c PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
add_executable(ol_contract_header_coexist_cxx header_coexist/header_coexist.cpp)
target_link_libraries(ol_contract_header_coexist_cxx PRIVATE ol_sdk_headers)

foreach(target IN ITEMS ol_contract_gameplay_headers_c ol_contract_gameplay_headers_cxx
    ol_contract_header_coexist_c ol_contract_header_coexist_cxx)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
  endif()
  add_test(NAME contract.headers.${target} COMMAND ${target})
  set_tests_properties(contract.headers.${target} PROPERTIES LABELS "CONTRACT" TIMEOUT 30)
endforeach()

# ---- Client v1.1 headers (S2A) -------------------------------------------------
add_subdirectory(client_v1_1)

# ---- Client v1.1 services (Wave 2) ------------------------------------------------
# ui_ext, stash_ui, render_audio, controller, world_view and automap define their suites next to their services.
add_subdirectory(strings_ui)
add_subdirectory(chat)
add_subdirectory(websocket)

# ---- openloader-lua, the ServerPolicy extension and type 18 UI push (W2-L7) -------
add_subdirectory(lua)

# ---- openloader-menu, the offline title menu and Direct TCP/IP --------------------
add_subdirectory(menu)
