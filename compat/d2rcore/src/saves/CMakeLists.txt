cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_saves STATIC
  saves_state.cpp
  saves_format.cpp
  saves_stats.cpp
  saves_items.cpp
  saves_files.cpp
  saves_register.cpp
)

# Ordinals 1208 and 1210 use custom register contracts that only MASM stubs can satisfy.
if(MSVC)
  enable_language(ASM_MASM)
  target_sources(ol_cr_saves PRIVATE saves_1208.asm saves_1210.asm)
endif()

target_link_libraries(ol_cr_saves PUBLIC ol_cr_seam)

target_include_directories(ol_cr_saves PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_features(ol_cr_saves PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_saves PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX>")
else()
  target_compile_options(ol_cr_saves PRIVATE -Wall -Wextra -Wshadow -Werror -pedantic)
endif()
