/* SPDX-License-Identifier: MIT
 * Fakegame chat sites: the test host's side (sites/chat/chat_site.cpp).
 *
 * The game half is the exported chat path (sites.list). This header is the
 * host half: an ol_chat_backend wired to that path, a loopback WebSocket
 * transport, and the knobs and observations the contract tests use.
 */
#pragma once

#include <openloader/host/backend/chat.h>

#include <cstdint>
#include <string>
#include <vector>

namespace fakegame::chat {

/* The backend (chat slots and the WebSocket transport). */
const ol_chat_backend* Backend();
/* A backend without the transport slots (the core's own client would serve). */
const ol_chat_backend* BackendWithoutTransport();
void Reset();

/* ---- The game's side: what a player or the server does ------------------ */
int32_t Receive(uint32_t channel, const char* sender, const char* text);   /* a line arrives */
int32_t Type(uint32_t channel, const char* target, const char* text);      /* the player sends */
void SetInput(uint32_t open, uint32_t channel);                           /* the chat box */
uint32_t Link(uint32_t kind, uint64_t linkId, uint32_t itemType, uint32_t itemId, uint32_t button);
int32_t Command(const char* line);                                        /* "/name args" */

/* ---- What the game shows or sent ---------------------------------------- */
std::vector<std::string> LogTexts();          /* the game's message log */
std::vector<std::string> WireTexts();         /* lines that left through the chat path */
std::vector<std::string> TabTexts(uint64_t hostTabId);
std::vector<uint64_t> TabIds();
std::vector<std::string> PlayerLines(uint32_t playerId);
std::string InputText();
std::string LastCommandReply();
uint64_t LastTooltipLink();
uint32_t ActiveHookMask();
std::vector<std::string> Commands();          /* names the host routes to the core */

/* ---- Loopback WebSocket transport --------------------------------------- */
struct WsKnobs {
    bool openInsideConnect = false; /* call opened() before wsConnect returns */
    bool tlsSlot = true;            /* provide wsGetTlsVerified */
    bool tlsVerified = true;        /* what it reports for wss:// */
    int32_t connectResult = 0;      /* wsConnect's result */
    bool echo = true;               /* wsSend echoes back on WsPump */
    /* Runs inside wsConnect after the connection exists and before its id is
     * returned (no site lock held): a test races the core here. */
    void (*duringConnect)(void* context) = nullptr;
    void* duringConnectContext = nullptr;
};
struct WsRequestSeen {
    std::string url;
    uint32_t flags = 0;
    uint32_t headerCount = 0;
    uint32_t pingIntervalMs = 0;
    uint32_t maxMessageBytes = 0;
    uint32_t connectTimeoutMs = 0;
    uint64_t connection = 0;
};
void SetWsKnobs(const WsKnobs& knobs);
std::vector<WsRequestSeen> WsRequests();
std::vector<uint64_t> WsClosedByCore();     /* connections the core closed (wsClose) */
uint32_t WsLastCloseCode();
void WsOpen(uint64_t connection, const char* subprotocol);
void WsServerMessage(uint64_t connection, const void* data, size_t size, int32_t isText);
void WsServerClose(uint64_t connection, uint32_t code, const char* reason, int32_t result);
size_t WsPump();                            /* deliver pending echoes and close acks */

} // namespace fakegame::chat
