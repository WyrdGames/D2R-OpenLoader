# Client v1.1 controller service (OL_SERVICE_CONTROLLER): ol_controller_api
# on the host's ol_controller_backend. Host-neutral C++20; no Windows headers.
add_library(ol_controller STATIC src/controller_service.cpp)
add_library(openloader::controller ALIAS ol_controller)
target_include_directories(ol_controller PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(TARGET ol_sdk_headers)
  target_link_libraries(ol_controller PUBLIC ol_sdk_headers)
else()
  get_filename_component(OL_CONTROLLER_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/include" ABSOLUTE)
  target_include_directories(ol_controller PUBLIC "${OL_CONTROLLER_SDK}")
endif()
target_compile_features(ol_controller PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(ol_controller PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(ol_controller PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()

if(BUILD_TESTING AND NOT OL_CONTROLLER_TESTS_INCLUDED)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../tests/contract/controller"
                   "${CMAKE_CURRENT_BINARY_DIR}/contract")
endif()
