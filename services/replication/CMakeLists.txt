add_library(ol_replication STATIC
    src/replication_service.cpp
)
target_include_directories(ol_replication PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ol_replication PUBLIC ol_seam_headers)
target_compile_features(ol_replication PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(ol_replication PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(ol_replication PRIVATE -Wall -Wextra -Wshadow -Werror)
endif()
