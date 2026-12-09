/*
 * saves_internal.hpp -- Internal declarations for the saves group (Group 05).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_SAVES_INTERNAL_HPP
#define OPENLOADER_COMPAT_D2RCORE_SAVES_INTERNAL_HPP

#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <array>
#include <optional>
#include <functional>

namespace ol::cr::saves {

/* ---- Constants from spec ss2 ----------------------------------------- */

static constexpr uint32_t kExtendedVersion = 1146224645u; // 0x44520005
static constexpr uint32_t kExtendedItemBit = 0x00080000u;
static constexpr uint8_t  kExtendedItemMarker = 5;
static constexpr uint32_t kExtendedSizeLimit = 1048576u;
static constexpr uint32_t kSidecarMagic = 0x4C523244u; // "D2RL" as LE u32
static constexpr uint16_t kSidecarContainerVersion = 2;
static constexpr uint16_t kSidecarHeaderSize = 44;
static constexpr uint32_t kSidecarMaxBody = 2097152u;

/* ---- Sidecar container (ss2.4) --------------------------------------- */

#pragma pack(push, 1)
struct SidecarHeader {
    uint32_t magic;
    uint16_t containerVersion;
    uint16_t headerSize;
    uint32_t bodyLength;
    uint8_t  bodyDigest[32];
};
static_assert(sizeof(SidecarHeader) == 44);
#pragma pack(pop)

struct SidecarRecord {
    uint32_t schema;
    uint32_t reserved0;
    uint32_t d2sChecksum;
    uint32_t d2sSize;
    uint8_t  d2sSha256[32];
    uint8_t  recordId[16];
    uint64_t createdAt;
    uint64_t updatedAt;
    uint64_t revision;
    uint8_t  previousSidecarSha256[32];
    uint32_t historyFlags;
    uint32_t reserved1;
    uint64_t observationMask;
    uint32_t observationCount;
    uint32_t reserved2;
    uint64_t firstObservedAt;
    uint64_t lastObservedAt;
    uint32_t sealMode;
    uint32_t reserved3;
    uint8_t  sealBlockA[64];
    uint8_t  sealBlockB[64];
    std::string gameVersion;
    std::string gameBuild;
};

struct PluginEntry {
    uint32_t entryKind;
    uint32_t source;
    uint32_t abiVersion;
    uint32_t pluginFlags;
    uint32_t hasDigest;
    uint32_t reserved;
    uint8_t  binaryDigest[32];
    std::string id;
    std::string name;
    std::string fileName;
    std::string version;
};

struct StatEncodingEntry {
    uint32_t statId;
    uint8_t  descA;
    uint8_t  section;
    uint8_t  descB;
    uint8_t  descC;
    uint32_t descD;
    uint32_t descE;
    uint8_t  descF;
    uint8_t  descG;
    std::string statName;
};

struct ModBlock {
    uint32_t modPresent;
    uint32_t dataBuild;
    std::string modId;
    std::string modName;
    std::string modAuthor;
    std::string modDescription;
    std::string modVersion;
};

struct SidecarBody {
    SidecarRecord record;
    std::optional<ModBlock> mod;
    std::vector<PluginEntry> plugins;
    std::vector<StatEncodingEntry> stats;
};

/* Sidecar parse error codes (ss2.4 reader errors). */
enum class SidecarError : int {
    kNone = 0,
    kNoData = 1,
    kReserved2 = 2,
    kLengthOverLimit = 3,
    kReserved4 = 4,
    kBadMagic = 5,
    kUnsupportedVersion = 6,
    kTruncatedHeader = 7,
    kBodyLengthOverLimit = 8,
    kDigestMismatch = 9,
    kInvalidField = 10,
    kStructuralError = 11,
    kInternalFailure = 12,
    kFileLengthMismatch = 13,
};

bool validate_identifier(const std::string& s);
std::vector<uint8_t> sha256(const uint8_t* data, size_t len);

struct SidecarParseResult {
    SidecarError error = SidecarError::kNoData;
    SidecarBody body{};
    bool ok() const { return error == SidecarError::kNone; }
};

SidecarParseResult parse_sidecar(const uint8_t* data, size_t len);

struct SidecarEncodeResult {
    bool ok = false;
    std::vector<uint8_t> bytes;
};

SidecarEncodeResult encode_sidecar(const SidecarBody& body);

/* ---- Per-thread state (ss3) ------------------------------------------ */

struct WriteCtxFrame {
    bool extended;
    bool overflow;
    bool inherit;
};

struct ReadCtxFrame {
    bool extended;
    bool failed;
    bool inherit;
};

struct StatCaptureSets {
    std::array<uint8_t, 4096> item_ids{};  // 32768 bits
    std::array<uint8_t, 4096> player_ids{}; // 32768 bits

    void set_item(uint32_t id) {
        if (id < 32768) item_ids[id / 8] |= static_cast<uint8_t>(1u << (id % 8));
    }
    void set_player(uint32_t id) {
        if (id < 32768) player_ids[id / 8] |= static_cast<uint8_t>(1u << (id % 8));
    }
    bool get_item(uint32_t id) const {
        if (id >= 32768) return false;
        return (item_ids[id / 8] & (1u << (id % 8))) != 0;
    }
    bool get_player(uint32_t id) const {
        if (id >= 32768) return false;
        return (player_ids[id / 8] & (1u << (id % 8))) != 0;
    }
};

struct PageLoadGuardData {
    void* game;
    void* player;
    bool  hasSnapshot;
    uint32_t identity;
    uint32_t w;
    uint32_t h;
    uint32_t placedCount;
    bool placedAny;
    bool poisoned;
    bool providerUse;
};

struct PendingCaptureData {
    bool valid;
    std::string characterName;
    uint32_t size;
    uint32_t checksum;
    uint8_t sha256[32];
    std::string gameVersion;
    std::string gameBuild;
    std::optional<ModBlock> mod;
    std::vector<PluginEntry> plugins;
    std::vector<StatEncodingEntry> stats;
};

struct ThreadState {
    std::vector<WriteCtxFrame> writeStack;
    std::vector<ReadCtxFrame>  readStack;
    bool readFailed = false;
    bool readExtended = false;
    void* currentItem = nullptr;
    StatCaptureSets* statCapture = nullptr;
    PageLoadGuardData* pageLoadGuard = nullptr;
    bool batchFailed = false;
    PendingCaptureData pendingCapture{};
};

ThreadState& tls();

/* Write context helpers. */
bool write_extended();
void mark_write_overflow();
WriteCtxFrame* current_write_ctx();

/* Read context helpers. */
bool read_ctx_extended();
void mark_read_failure();
ReadCtxFrame* current_read_ctx();

/* ---- Fake bit buffer for testing ------------------------------------- */

struct FakeBitBuffer {
    struct WriteRecord { uint32_t value; uint32_t bits; };
    std::vector<WriteRecord> writes;
    std::vector<uint32_t> readQueue;
    size_t readPos = 0;
    bool error = false;
    uint32_t bytesUsed = 0;
};

/* ---- Bit buffer operations ------------------------------------------- */

namespace bitops {
int write(FakeBitBuffer* buf, uint32_t value, uint32_t bits);
uint32_t read(FakeBitBuffer* buf, uint32_t bits);
uint32_t bytes_used(FakeBitBuffer* buf);
} // namespace bitops

/* ---- Stat types shared between stats and test harness ---------------- */

struct StatDesc {
    uint32_t saveBits;
    int32_t  saveAdd;
    uint32_t saveParamBits;
    uint32_t valShift;
    uint32_t csvBits;
    uint32_t csvParam;
    bool     csvSigned;
};

struct StatEntry {
    uint32_t id;
    uint32_t param;
    int32_t  value;
};

bool EncodeUnitStats(const std::vector<StatEntry>& entries,
                     FakeBitBuffer* buf, bool ext, bool pet,
                     const std::vector<StatDesc>& table);

void WriteItemFormatStatList_impl(const std::vector<StatEntry>& entries,
                                  FakeBitBuffer* buf, bool ext,
                                  const std::vector<StatDesc>& table);

/* ---- Settings -------------------------------------------------------- */

struct SavesSettings {
    bool extendedEnabled = false;
    uint32_t materialsLimit = 99;
    bool chinaRegion = false;
};

SavesSettings& settings();

/* ---- Bindings cache -------------------------------------------------- */

struct SavesBindings {
    const ol_cr_bindings_t* raw = nullptr;
    bool initialized = false;
};

SavesBindings& bindings();
void init_bindings(const ol_cr_bindings_t* b);

/* ---- Logging --------------------------------------------------------- */

enum class LogLevel { kInfo, kWarn, kError };

using LogCallback = std::function<void(LogLevel, const std::string&)>;

void set_log_callback(LogCallback cb);
void log_msg(LogLevel level, const std::string& msg);

/* ---- Item format exports (saves_bitfmt.cpp) -------------------------- */

int WriteItemFormatFlags(FakeBitBuffer* buf, uint32_t flags, uint32_t bits);
uint32_t ReadItemFormatFlags(FakeBitBuffer* buf, uint32_t bits,
                             uint32_t originalResult);
uint32_t ReadItemFormatIdentity(FakeBitBuffer* buf, uint32_t bits);
int WriteItemFormatMagicAffix(FakeBitBuffer* buf, uint32_t value, uint32_t bits);
uint32_t ReadItemFormatMagicAffix(FakeBitBuffer* buf, uint32_t bits);
int WriteItemFormatRareName(FakeBitBuffer* buf, uint32_t value, uint32_t bits);
uint32_t ReadItemFormatRareName(FakeBitBuffer* buf, uint32_t bits);
void WriteItemFormatStatEnd(FakeBitBuffer* buf);
void WriteItemSaveStatId(FakeBitBuffer* writer, uint32_t statId, uint32_t bitCount);
void WritePlayerSaveStatId(FakeBitBuffer* writer, uint32_t statId, uint32_t bitCount);

/* ---- Item serialization (saves_items.cpp) ---------------------------- */

struct SerializeItemResult {
    int returnValue;
    bool overflowed;
};

SerializeItemResult SerializeItem_impl(void* item, FakeBitBuffer* buf,
                                       int inherit, int originalResult);

struct DecodeItemArgs {
    void* owner;
    const uint8_t* data;
    int64_t size;
    int fromSave;
    uint32_t version;
    uint32_t legacyItemHeaderBelowVersion;
    uint32_t legacyHeaderBytes;
    uint32_t flagsFieldOffset;
    uint32_t flagsFieldSize;
};

struct DecodeItemResult {
    uint32_t returnValue;
    int outError;
    uint32_t outA;
    bool readExtendedAfter;
    bool readFailedAfter;
    bool originalCalled;
};

DecodeItemResult DecodeItem_impl(const DecodeItemArgs& args,
                                 int originalResult, int originalError);

struct ReadItemHeaderResult {
    int returnValue;
    bool readExtendedAfter;
    bool originalCalled;
};

ReadItemHeaderResult ReadItemHeader_impl(const DecodeItemArgs& args,
                                         int originalResult);

/* ---- Save file processing (saves_files.cpp) -------------------------- */

struct IncrAdvStashArgs {
    bool hasAdvancedStashState;
    bool itemFound;
    bool stackable;
    uint32_t quantity;
    uint32_t materialsLimit;
};

struct IncrAdvStashResult {
    bool returnNull;
    uint32_t newQuantity;
};

IncrAdvStashResult IncrementAdvancedStashItemQuantity_impl(const IncrAdvStashArgs& args);

int32_t GetSharedStashGoldLimit_impl(uint32_t pageCount, uint32_t goldPerPage);

std::string SetSavedGameDirectoryName_impl(const char* name);

struct CacheEntry {
    std::string fileName;
    int index;
};

int FindFrontendLaunchCachedSaveFile_impl(const std::vector<CacheEntry>& entries,
                                          const char* name,
                                          bool originalFound,
                                          int originalIndex);

struct ProcessSaveFileArgs {
    const uint8_t* data;
    uint32_t size;
    int32_t version;
    bool clientHasPages;
    bool pageArrayNull;
    bool validStashPages;
    uint32_t headerBytes;
    uint32_t magic;
    uint32_t oldestVersion;
    uint32_t currentVersion;
    uint32_t retailMaxBytes;
    int originalResult;
    int badFileResult;
};

struct ProcessSaveFileResult {
    int returnValue;
    bool outPlayerCleared;
    std::string errorMsg;
    bool originalCalled;
};

ProcessSaveFileResult ProcessSaveFile_impl(const ProcessSaveFileArgs& args);

struct AppendArgs {
    int64_t count;
    const void* bytes;
    bool startNewPage;
    bool inputHasPages;
    bool pageArrayNull;
    uint32_t existingSize;
    uint32_t retailMaxBytes;
    uint32_t headerBytes;
    uint32_t saveMagic;
    uint32_t targetIndex;
    uint64_t originalResult;
};

uint64_t AppendSaveInputBytes_impl(const AppendArgs& args);

uint32_t ReadSavePreviewBytes_impl(uint32_t originalN, int64_t readOffset,
                                   const uint8_t* data,
                                   uint32_t headerBytes, uint32_t saveMagic,
                                   uint32_t oldestVersion, uint32_t currentVersion,
                                   uint32_t retailMaxBytes);

void WritePlayerSaveIntro_postprocess(uint8_t* bufferStart, int originalResult);

struct ReadSharedStashResult {
    int returnValue;
};

ReadSharedStashResult ReadSharedStashStreams_impl(bool clientNull,
                                                  bool pagesExistWithNullArray,
                                                  bool validStashPages,
                                                  int originalResult,
                                                  int stashFailedResult);

struct WriteStashBufferResult {
    int returnValue;
    bool batchFailed;
    std::string errorMsg;
};

WriteStashBufferResult WriteStashBufferSave_impl(int originalResult,
                                                  const std::string& section,
                                                  const std::string& charName,
                                                  uint8_t* pageHeader);

int WriteStashItemList_impl(int originalResult);

struct FinishBatchResult {
    bool abortCalled;
    bool commitCalled;
    std::string errorMsg;
};

FinishBatchResult FinishSaveBatch_impl();

struct WriteEnvCaptureArgs {
    bool extendedEnabled;
    int originalResult;
    int32_t outSize;
    bool outSizeNull;
    bool overflowSet;
    int32_t capacity;
    std::string charName;
};

struct WriteEnvCaptureResult {
    int returnValue;
    bool batchFailed;
    bool capturePopulated;
    std::string errorMsg;
};

WriteEnvCaptureResult WritePlayerSaveEnvCapture_impl(const WriteEnvCaptureArgs& args);

struct WriteD2sArgs {
    int originalResult;
    uint32_t size;
    uint32_t written;
    bool writtenNull;
    bool hasPendingCapture;
    bool captureMatches;
    bool pathResolves;
    bool isCompleteD2s;
};

struct WriteD2sResult {
    int returnValue;
    bool sidecarPrepared;
    bool entryRemembered;
    std::string errorMsg;
};

WriteD2sResult WriteD2sFile_impl(const WriteD2sArgs& args);

struct CloseD2sArgs {
    int originalResult;
    bool hasEntry;
    bool hasPreparedBytes;
};

struct CloseD2sResult {
    int returnValue;
    bool sidecarPublished;
    std::string logMsg;
};

CloseD2sResult CloseD2sFile_impl(const CloseD2sArgs& args);

struct ReadSummaryResult {
    bool returnValue;
    std::string sidecarStatus;
};

ReadSummaryResult ReadOfflineSummary_impl(bool originalResult,
                                          bool readCtxFailed,
                                          bool hasSidecar,
                                          bool sidecarMatches,
                                          bool sidecarParseable);

struct DeleteResult {
    int returnValue;
    bool d2rlDeleteCalled;
    std::string d2rlPath;
};

DeleteResult DeleteCharacterSaveFile_impl(const std::string& path,
                                          int originalResult,
                                          int successCode);

/* ---- Chronicle (saves_stats.cpp) ------------------------------------- */

struct ChronicleEntry {
    uint32_t id;
    uint32_t category;
    uint32_t tag;
    uint32_t value;
};

struct ChronicleList {
    std::vector<ChronicleEntry> entries;
    bool valid = false;
};

struct ChronicleReadResult {
    ChronicleList list;
    uint32_t cursorAdvance;
};

ChronicleReadResult ReadSaveBlock_impl(const uint8_t* data, size_t len,
                                       uint32_t headerBytes,
                                       uint32_t recordBytes,
                                       uint32_t magic,
                                       uint32_t version,
                                       uint32_t uniqueTableCount,
                                       uint32_t setTableCount);

struct ChronicleSet {
    std::vector<ChronicleEntry> entries;
};

struct ChronicleWriteResult {
    int returnValue;
    uint32_t cursorAdvance;
    std::vector<uint8_t> written;
};

ChronicleWriteResult WriteSaveBlock_impl(const ChronicleSet& uniqueSet,
                                         const ChronicleSet& setSet,
                                         const ChronicleSet& runewordSet,
                                         uint32_t capacity,
                                         uint32_t headerBytes,
                                         uint32_t recordBytes,
                                         uint32_t magic,
                                         uint32_t version,
                                         uint32_t zeroTag,
                                         uint32_t uniqueTableCount,
                                         uint32_t setTableCount);

/* ---- Registration ---------------------------------------------------- */

void ol_cr_register_saves(ol_cr_export_table_t* exports,
                          const ol_cr_bindings_t* bindings);

} // namespace ol::cr::saves

#endif
