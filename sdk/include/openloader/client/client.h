/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 WyrdGames / D2R-OpenLoader contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * <openloader/client/client.h> - Open API client v1.1: every client header.
 *
 * Includes the seven client v1.1 headers (and through them api.h,
 * presentation.h and client_world.h). They compile together with every
 * Open API v1 header, net.h and the host backend headers in one translation
 * unit, as C11 and as C++20 (tests/contract/client_v1_1/).
 *
 *   ui_ext.h        OL_SERVICE_UI_EXT      1000   W2-L1
 *   stash_ui.h      OL_SERVICE_STASH_UI    1100   W2-L1
 *   strings_ui.h    OL_SERVICE_STRINGS_UI  1200   W2-L2
 *   chat.h          OL_SERVICE_CHAT        1300   W2-L3
 *                   OL_SERVICE_WEBSOCKET   1301
 *   render_audio.h  OL_SERVICE_RENDER      1400   W2-L4
 *                   OL_SERVICE_AUDIO       1401
 *   controller.h    OL_SERVICE_CONTROLLER  1500   W2-L5
 *   world_view.h    OL_SERVICE_WORLD_VIEW  1600   W2-L6
 *                   OL_SERVICE_AUTOMAP     1601
 *
 * Design notes: docs/design/client-v1.1.md.
 */

#ifndef OPENLOADER_SDK_CLIENT_CLIENT_H
#define OPENLOADER_SDK_CLIENT_CLIENT_H

#include <openloader/client/ui_ext.h>
#include <openloader/client/stash_ui.h>
#include <openloader/client/strings_ui.h>
#include <openloader/client/chat.h>
#include <openloader/client/render_audio.h>
#include <openloader/client/controller.h>
#include <openloader/client/world_view.h>

#endif /* OPENLOADER_SDK_CLIENT_CLIENT_H */
