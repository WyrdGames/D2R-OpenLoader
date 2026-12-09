# SPDX-License-Identifier: MIT
# The reference X6 Gameplay plugin sample (plain C).
openloader_add_plugin(sample_gameplay gameplay.c)
if(MSVC)
  target_compile_options(sample_gameplay PRIVATE /W4 /WX)
else()
  target_compile_options(sample_gameplay PRIVATE -Wall -Wextra -Wshadow -Wpedantic -Werror)
  set_target_properties(sample_gameplay PROPERTIES C_VISIBILITY_PRESET hidden)
endif()
