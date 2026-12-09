set(OPENLOADER_FRONTEND_DIR "${PROJECT_SOURCE_DIR}/services/frontend")
set(OPENLOADER_TEST_SUPPORT_DIR "${PROJECT_SOURCE_DIR}/core/host/tests")
set(OPENLOADER_FRONTEND_CXX_OPTIONS /W4 /permissive- /utf-8)

#   ol_frontend_service(<service> SOURCES ... [LIBS ...])
function(ol_frontend_service service)
    cmake_parse_arguments(PARSE_ARGV 1 FS "" "" "SOURCES;LIBS")
    add_library(ol_frontend_${service} STATIC ${FS_SOURCES})
    target_include_directories(ol_frontend_${service} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(ol_frontend_${service} PUBLIC ol_frontend_common ${FS_LIBS})
    target_compile_options(ol_frontend_${service} PRIVATE ${OPENLOADER_FRONTEND_CXX_OPTIONS})
    set_property(GLOBAL APPEND PROPERTY OPENLOADER_FRONTEND_SERVICE_LIBS ol_frontend_${service})
endfunction()

#   ol_frontend_fixture(<service> <name> SOURCE <file> [ID <plugin id>] [DEFINES ...])
# Builds a plugin DLL with an ABI 4 manifest. Tests see its path as
# FIXTURE_DLL_<name>.
function(ol_frontend_fixture service name)
    if(NOT BUILD_TESTING)
        return()
    endif()
    cmake_parse_arguments(PARSE_ARGV 2 FX "" "SOURCE;ID" "DEFINES")
    set(target "ol_frontend_fixture_${name}")
    set(rc "${CMAKE_CURRENT_BINARY_DIR}/fixtures/${name}-manifest.rc")
    file(WRITE "${rc}" "1001 RCDATA { 4L }\n")
    add_library(${target} SHARED "${CMAKE_CURRENT_SOURCE_DIR}/${FX_SOURCE}" "${rc}")
    target_link_libraries(${target} PRIVATE D2RLPlugin::D2RLPlugin)
    if(FX_ID)
        target_compile_definitions(${target} PRIVATE "FIXTURE_ID=\"${FX_ID}\"")
    endif()
    target_compile_definitions(${target} PRIVATE ${FX_DEFINES})
    target_compile_options(${target} PRIVATE /utf-8)
    set_target_properties(${target} PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        OUTPUT_NAME "${name}")
    set_property(GLOBAL APPEND PROPERTY OPENLOADER_FRONTEND_FIXTURES_${service} ${name})
endfunction()

#   ol_frontend_tests(<service> SOURCES ... TESTS ...)
# One executable per service. Each name in TESTS becomes a CTest entry
# ol_frontend_<service>_<name> that runs that test in its own process.
function(ol_frontend_tests service)
    if(NOT BUILD_TESTING)
        return()
    endif()
    cmake_parse_arguments(PARSE_ARGV 1 FT "" "" "SOURCES;TESTS;LIBS")
    set(target "ol_frontend_${service}_tests")
    get_property(fixtures GLOBAL PROPERTY OPENLOADER_FRONTEND_FIXTURES_${service})
    set(header "${CMAKE_CURRENT_BINARY_DIR}/fixtures/${service}_fixture_paths_$<CONFIG>.h")
    set(lines "#pragma once\n")
    foreach(name IN LISTS fixtures)
        string(APPEND lines "#define FIXTURE_DLL_${name} L\"$<TARGET_FILE:ol_frontend_fixture_${name}>\"\n")
    endforeach()
    string(APPEND lines "#define FIXTURE_WORK_DIR L\"${CMAKE_CURRENT_BINARY_DIR}/${service}-test-work\"\n")
    file(GENERATE OUTPUT "${header}" CONTENT "${lines}")

    add_executable(${target}
        "${OPENLOADER_FRONTEND_DIR}/tests/test_main.cpp"
        "${OPENLOADER_TEST_SUPPORT_DIR}/test_support.cpp"
        ${FT_SOURCES})
    target_include_directories(${target} PRIVATE "${OPENLOADER_FRONTEND_DIR}/tests" "${OPENLOADER_TEST_SUPPORT_DIR}")
    target_link_libraries(${target} PRIVATE ol_frontend_${service} ${FT_LIBS})
    target_compile_options(${target} PRIVATE ${OPENLOADER_FRONTEND_CXX_OPTIONS})
    target_compile_definitions(${target} PRIVATE "FIXTURE_PATHS_HEADER=\"${header}\"")
    foreach(name IN LISTS fixtures)
        add_dependencies(${target} ol_frontend_fixture_${name})
    endforeach()
    foreach(test IN LISTS FT_TESTS)
        add_test(NAME ol_frontend_${service}_${test} COMMAND ${target} ${test})
        set_tests_properties(ol_frontend_${service}_${test} PROPERTIES TIMEOUT 60)
    endforeach()
endfunction()

