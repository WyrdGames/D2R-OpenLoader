# SPDX-License-Identifier: MIT
# The reference client overhaul HUD sample (client v1.1 + declared facts).
openloader_add_plugin(sample_client_hud client_hud.c)
if(MSVC)
  target_compile_options(sample_client_hud PRIVATE /W4 /WX)
else()
  target_compile_options(sample_client_hud PRIVATE -Wall -Wextra -Wshadow -Wpedantic -Werror)
  set_target_properties(sample_client_hud PROPERTIES C_VISIBILITY_PRESET hidden)
endif()
