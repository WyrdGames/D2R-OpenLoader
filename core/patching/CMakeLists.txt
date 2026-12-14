if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT WIN32)
	message(FATAL_ERROR "ol_patching targets Windows x64 only.")
endif()

# Plugin fixtures embed their manifest through a resource file; the link dispatch thunk is MASM.
enable_language(RC)
enable_language(ASM_MASM)

# The vendored plugin SDK requires CMake 3.29.
if(CMAKE_VERSION VERSION_LESS 3.29)
	message(FATAL_ERROR "ol_patching needs CMake 3.29 or newer (found ${CMAKE_VERSION}).")
endif()

# The plugin SDK provides the service and API struct layouts and the config embedding helper.
if(NOT TARGET D2RLPlugin::D2RLPlugin)
	set(D2RL_PLUGIN_SDK_DIR "${PROJECT_SOURCE_DIR}/third_party/d2rl_pluginsdk" CACHE PATH "Plugin SDK checkout")
	if(NOT EXISTS "${D2RL_PLUGIN_SDK_DIR}/CMakeLists.txt")
		message(FATAL_ERROR "Plugin SDK not found; set D2RL_PLUGIN_SDK_DIR.")
	endif()
	set(D2RLPLUGIN_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
	# The SDK's own contract tests are not built here, so keep them out of this project's CTest registry.
	block(SCOPE_FOR VARIABLES)
		set(BUILD_TESTING OFF)
		add_subdirectory("${D2RL_PLUGIN_SDK_DIR}" PluginSDK EXCLUDE_FROM_ALL SYSTEM)
	endblock()
endif()

add_library(ol_patching STATIC
	src/diagnostics.cpp
	src/engine.cpp
	src/hook_engine.cpp
	src/host_hooks.cpp
	src/json.cpp
	src/memory.cpp
	src/memory_patches.cpp
	src/mutation.cpp
	src/registry.cpp
	src/x64_decode.cpp
)
target_include_directories(ol_patching
	PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
	PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(ol_patching PUBLIC D2RLPlugin::D2RLPlugin PRIVATE bcrypt)
target_compile_features(ol_patching PUBLIC cxx_std_20)
if(MSVC)
	target_compile_options(ol_patching PRIVATE /W4 /permissive- /utf-8)
endif()

# The manifest-driven hook service and the Diagnostics and Mutation service tables, over the seam headers.
add_library(ol_patching_service STATIC
	src/dispatch.cpp
	src/hook_service.cpp
	src/link_dispatch.asm
	src/patch_api.cpp
	src/patching_services.cpp
	src/site_chain.cpp
)
target_include_directories(ol_patching_service
	PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
	PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_include_directories(ol_patching_service PUBLIC
	"${PROJECT_SOURCE_DIR}/sdk/include"
	"${PROJECT_SOURCE_DIR}/core/include"
)
target_link_libraries(ol_patching_service PUBLIC ol_patching)
target_compile_features(ol_patching_service PUBLIC cxx_std_20)
if(MSVC)
	target_compile_options(ol_patching_service PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /permissive- /utf-8>)
endif()

if(BUILD_TESTING)
	add_executable(ol_patching_tests tests/test_main.cpp tests/test_support.cpp)
	target_include_directories(ol_patching_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
	target_link_libraries(ol_patching_tests PRIVATE ol_patching)
	if(MSVC)
		target_compile_options(ol_patching_tests PRIVATE /W4 /permissive- /utf-8)
	endif()
	foreach(test_name IN ITEMS
		decoder decoder_regressions trampoline_refusals write_protected_bytes trampoline_shapes
		direct_patches direct_hooks hook_teardown hook_concurrency chained_hooks mutation_commit
		mutation_rollback mutation_lifecycle diagnostics memory_patch_recipes fingerprint engine_reset
		hook_protection_boundary diagnostics_range_order hook_invalid_following_instruction
		host_hook_disable_then_remove
		mutation_conflict_order)
		add_test(NAME patching.${test_name} COMMAND ol_patching_tests ${test_name})
	endforeach()
endif()

# Differential tests of the decoder and trampoline builder against Zydis.
# Configuring fetches Zydis; switch this off for offline builds.
option(OPENLOADER_PATCHING_REFERENCE_TESTS "Build the Zydis differential tests of the x64 decoder" ON)
if(BUILD_TESTING AND OPENLOADER_PATCHING_REFERENCE_TESTS)
	include(FetchContent)
	set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
	set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
	set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)
	set(ZYDIS_BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
	FetchContent_Declare(zydis
		GIT_REPOSITORY https://github.com/zyantific/zydis.git
		GIT_TAG a2278f1d254e492f6a6b39f6cb5d1f5d515659dc # v4.1.1
	)
	FetchContent_MakeAvailable(zydis)
	enable_language(ASM_MASM)

	add_library(ol_patching_guest_runner OBJECT tests/guest_runner.asm)
	add_executable(ol_patching_reference_tests tests/reference_test.cpp $<TARGET_OBJECTS:ol_patching_guest_runner>)
	target_include_directories(ol_patching_reference_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
	target_link_libraries(ol_patching_reference_tests PRIVATE ol_patching Zydis)
	if(MSVC)
		target_compile_options(ol_patching_reference_tests PRIVATE /W4 /permissive- /utf-8)
	endif()
	foreach(test_name structured random mutated trampoline_synthetic)
		add_test(NAME patching.reference.${test_name} COMMAND ol_patching_reference_tests ${test_name})
	endforeach()
endif()

# Contract tests of the core lane (host-neutral, over synthetic images and the core-sites image).
if(BUILD_TESTING AND EXISTS "${PROJECT_SOURCE_DIR}/tests/contract/core/CMakeLists.txt" AND NOT TARGET ol_contract_core_tests)
	add_subdirectory("${PROJECT_SOURCE_DIR}/tests/contract/core" "${CMAKE_BINARY_DIR}/tests/contract/core")
endif()
