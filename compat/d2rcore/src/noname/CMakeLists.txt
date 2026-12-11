cmake_minimum_required(VERSION 3.25)

add_library(ol_cr_noname STATIC
  noname.cpp
  session.cpp
)

# Ordinals 1064 and 1065 take their icon context from the caller's registers.
if(MSVC)
  enable_language(ASM_MASM)
  target_sources(ol_cr_noname PRIVATE noname_name_icon.asm)
endif()

# Ordinals 1047, 1051, 1052, 1072, 1106 and 1344 are entered with a hidden argument in a register (rsi, rbp, rdi, r14b), which only a MASM stub can pick up on the Windows target.
if(MSVC)
  enable_language(ASM_MASM)
  target_sources(ol_cr_noname PRIVATE noname_inventory_grid.asm noname_1072.asm noname_1106.asm noname_1344.asm)
endif()

target_link_libraries(ol_cr_noname PUBLIC ol_cr_seam ol_cr_network ol_cr_stash ol_cr_kernel32)

target_include_directories(ol_cr_noname
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
)

target_compile_features(ol_cr_noname PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(ol_cr_noname PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX>")
else()
  target_compile_options(ol_cr_noname PRIVATE
    -Wall -Wextra -Wshadow -Werror -pedantic
  )
endif()
