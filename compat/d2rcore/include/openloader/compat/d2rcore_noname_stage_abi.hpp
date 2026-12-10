// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_D2RCORE_NONAME_STAGE_ABI_HPP
#define OPENLOADER_COMPAT_D2RCORE_NONAME_STAGE_ABI_HPP

#include <cstdint>

// Startup-stage call shapes (docs/specs/d2rcore-compat/noname.md section 2); intptr_t = a return the game never reads, passed through whole.
namespace ol::cr::noname_abi::stage {

using UiExtensions = intptr_t();                              // 106
using ConsoleAndPlugins = intptr_t(int32_t a, void* b);       // 144
using MountArchives = bool(void* a);                          // 145, the game reads al
using CommonDataOverlay = bool(void* a);                      // 146, the game reads al
using FrontendLaunchTask = void*(void* a, int32_t b, void* c); // 147, the game reads rax
using PlatformServices = intptr_t(int32_t a, void* b);        // 148
using NetworkInit = intptr_t();                               // 149
using TaskManager = intptr_t(void* a, void* b);               // 150
using JobSystem = intptr_t(void* a);                          // 151
using HuffmanTables = intptr_t();                             // 152
using LanguageSettings = intptr_t();                          // 153
using StartupAction = intptr_t(void* a, void* b);             // 154
using InputEvents = intptr_t(void* a, int32_t b, int32_t c);  // 155
using UiSystem = bool();                                      // 156, the game reads al
using SoundTables = intptr_t();                               // 157
using UiPanels = intptr_t();                                  // 158
using StringTables = intptr_t();                              // 162
using GraphicsContext = int32_t(void* a, void* b);            // 163, the game reads eax
using RenderContext = intptr_t(void* a);                      // 164
using Shutdown = intptr_t();                                  // 204

} // namespace ol::cr::noname_abi::stage

#endif
