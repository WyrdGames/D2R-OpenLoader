/*
 * saves_files.cpp -- Save file processing, D2S write/close, character
 *                    summary and deletion exports (ss4, ss7, ss8.3-8.4).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"
#include <algorithm>
#include <cctype>

namespace ol::cr::saves {

/* ---- Helpers --------------------------------------------------------- */

namespace {

bool version_accepted(uint32_t v, uint32_t oldest, uint32_t current) {
    if (v == kExtendedVersion && settings().extendedEnabled) return true;
    return v >= oldest && v <= current;
}

uint32_t size_limit(uint32_t v, uint32_t retailMax) {
    return (v == kExtendedVersion) ? kExtendedSizeLimit : retailMax;
}

bool ends_with_d2s(const std::string& path) {
    if (path.size() < 4) return false;
    std::string ext = path.substr(path.size() - 4);
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".d2s";
}

std::string replace_ext_d2rl(const std::string& path) {
    return path.substr(0, path.size() - 4) + ".d2rl";
}

} // anon

/* ---- ss4.1 ProcessSaveFile (1215) ------------------------------------ */

ProcessSaveFileResult ProcessSaveFile_impl(const ProcessSaveFileArgs& args) {
    ProcessSaveFileResult res{0, false, {}, false};

    if (static_cast<int32_t>(args.size) < static_cast<int32_t>(args.headerBytes) ||
        !args.data) {
        res.outPlayerCleared = true;
        res.errorMsg = "Character save rejected: its save format is unsupported or disabled for this mod.";
        res.returnValue = args.badFileResult;
        return res;
    }

    uint32_t fileMagic;
    std::memcpy(&fileMagic, args.data, 4);
    if (fileMagic != args.magic) {
        res.outPlayerCleared = true;
        res.errorMsg = "Character save rejected: its save format is unsupported or disabled for this mod.";
        res.returnValue = args.badFileResult;
        return res;
    }

    uint32_t headerVersion;
    std::memcpy(&headerVersion, args.data + 4, 4);
    if (!version_accepted(args.version, args.oldestVersion, args.currentVersion)) {
        res.outPlayerCleared = true;
        res.errorMsg = "Character save rejected: its save format is unsupported or disabled for this mod.";
        res.returnValue = args.badFileResult;
        return res;
    }

    if (args.size > size_limit(headerVersion, args.retailMaxBytes)) {
        res.outPlayerCleared = true;
        res.errorMsg = "Character save rejected: its save format is unsupported or disabled for this mod.";
        res.returnValue = args.badFileResult;
        return res;
    }

    if (headerVersion != static_cast<uint32_t>(args.version)) {
        res.outPlayerCleared = true;
        res.errorMsg = "Character save rejected: its save format is unsupported or disabled for this mod.";
        res.returnValue = args.badFileResult;
        return res;
    }

    if (args.clientHasPages) {
        if (args.pageArrayNull) {
            res.outPlayerCleared = true;
            res.errorMsg = "Shared stash rejected: a page is damaged or its save format is unsupported or disabled for this mod.";
            res.returnValue = args.badFileResult;
            return res;
        }
        if (!args.validStashPages) {
            res.outPlayerCleared = true;
            res.errorMsg = "Shared stash rejected: a page is damaged or its save format is unsupported or disabled for this mod.";
            res.returnValue = args.badFileResult;
            return res;
        }
    }

    auto& st = tls();
    st.readStack.push_back({args.version == static_cast<int32_t>(kExtendedVersion), false, true});

    res.originalCalled = true;
    int r = args.originalResult;

    bool failed = st.readStack.back().failed;
    if (st.readStack.back().inherit && st.readStack.size() > 1) {
        auto& outer = st.readStack[st.readStack.size() - 2];
        outer.failed = outer.failed || failed;
    }
    st.readStack.pop_back();

    if (r == 0 && failed) {
        res.errorMsg = "Character save rejected: an extended item record is damaged or unsupported.";
        res.returnValue = args.badFileResult;
        return res;
    }

    res.returnValue = r;
    return res;
}

/* ---- ss4.2 AppendSaveInputBytes (1343) ------------------------------- */

uint64_t AppendSaveInputBytes_impl(const AppendArgs& args) {
    if (args.count < 0) return 0;
    if (!args.bytes && args.count != 0) return 0;

    uint64_t total = static_cast<uint64_t>(args.existingSize) + static_cast<uint64_t>(args.count);
    if (total < args.existingSize) return 0;

    if (total < static_cast<uint64_t>(args.retailMaxBytes) + 1) {
        return args.originalResult;
    }

    if (args.targetIndex == 0) {
        if (total <= kExtendedSizeLimit && settings().extendedEnabled) {
            return args.originalResult;
        }
        return 0;
    }

    return 0;
}

/* ---- ss4.3 ReadSavePreviewBytes (1219) ------------------------------- */

uint32_t ReadSavePreviewBytes_impl(uint32_t originalN, int64_t readOffset,
                                   const uint8_t* data,
                                   uint32_t headerBytes, uint32_t saveMagic,
                                   uint32_t oldestVersion, uint32_t currentVersion,
                                   uint32_t retailMaxBytes) {
    if (originalN >= headerBytes && readOffset == 0) {
        uint32_t fileMagic;
        std::memcpy(&fileMagic, data, 4);
        if (fileMagic != saveMagic) return 0;

        uint32_t version;
        std::memcpy(&version, data + 4, 4);
        if (!version_accepted(version, oldestVersion, currentVersion)) return 0;
        if (originalN > size_limit(version, retailMaxBytes)) return 0;

        auto* ctx = current_read_ctx();
        if (ctx) ctx->extended = (version == kExtendedVersion);
        return originalN;
    }
    return originalN;
}

/* ---- ss4.4 WritePlayerSaveIntro (1213) ------------------------------- */

void WritePlayerSaveIntro_postprocess(uint8_t* bufferStart, int originalResult) {
    if (originalResult != 0) return;
    if (write_extended()) {
        std::memcpy(bufferStart + 4, &kExtendedVersion, 4);
    }
}

/* ---- ss4.5 ReadSharedStashStreams (1214) ------------------------------ */

ReadSharedStashResult ReadSharedStashStreams_impl(bool clientNull,
                                                  bool pagesExistWithNullArray,
                                                  bool validStashPages,
                                                  int originalResult,
                                                  int stashFailedResult) {
    if (clientNull || pagesExistWithNullArray || !validStashPages) {
        return {stashFailedResult};
    }

    auto& st = tls();
    st.readStack.push_back({false, false, true});

    int r = originalResult;
    bool failed = st.readStack.back().failed;
    if (st.readStack.back().inherit && st.readStack.size() > 1) {
        auto& outer = st.readStack[st.readStack.size() - 2];
        outer.failed = outer.failed || failed;
    }
    st.readStack.pop_back();

    if (failed) return {stashFailedResult};
    return {r};
}

/* ---- ss4.6 WriteAdvancedStashProxySaveToBuffer / WriteExpansionPlayerDataSaveToBuffer */

WriteStashBufferResult WriteStashBufferSave_impl(int originalResult,
                                                  const std::string& section,
                                                  const std::string& charName,
                                                  uint8_t* pageHeader) {
    auto& st = tls();
    bool ext = settings().extendedEnabled;
    st.writeStack.push_back({ext, false, true});

    int r = originalResult;
    bool overflowed = st.writeStack.back().overflow;

    if (st.writeStack.back().inherit && st.writeStack.size() > 1) {
        auto& outer = st.writeStack[st.writeStack.size() - 2];
        outer.overflow = outer.overflow || overflowed;
    }
    st.writeStack.pop_back();

    if (r < 1 || overflowed) {
        std::string fmt = ext ? "extended" : "retail";
        std::string err = "Shared stash save failed: section=" + section +
            " character=\"" + charName + "\" format=" + fmt +
            " native-result=" + std::to_string(r) +
            " encoding-error=" + (overflowed ? "yes" : "no") +
            ". The save batch was cancelled. Check item and stat data for this mod.";
        st.batchFailed = true;
        return {0, true, err};
    }

    if (pageHeader) {
        uint32_t ver = ext ? kExtendedVersion : 0;
        std::memcpy(pageHeader, &ver, 4);
    }

    return {r, false, {}};
}

/* ---- ss4.7 WriteStashItemList (1220) --------------------------------- */

int WriteStashItemList_impl(int originalResult) {
    if (originalResult < 0) {
        mark_write_overflow();
        return 0;
    }
    return originalResult;
}

/* ---- ss4.8 FinishSaveBatch (1221) ------------------------------------ */

FinishBatchResult FinishSaveBatch_impl() {
    auto& st = tls();
    if (st.batchFailed) {
        return {true, false,
                "Save batch cancelled. Existing files were not replaced. "
                "See the earlier character or shared stash save error for the failed step."};
    }
    return {false, true, {}};
}

/* ---- ss7.1 WritePlayerSaveWithEnvironmentCapture (1058) -------------- */

WriteEnvCaptureResult WritePlayerSaveEnvCapture_impl(const WriteEnvCaptureArgs& args) {
    auto& st = tls();
    st.batchFailed = false;

    StatCaptureSets cap{};
    StatCaptureSets* prevCap = st.statCapture;
    st.statCapture = &cap;

    bool ext = args.extendedEnabled;
    st.writeStack.push_back({ext, false, true});

    int r = args.originalResult;
    if (args.overflowSet) st.writeStack.back().overflow = true;

    bool ctxOverflow = st.writeStack.back().overflow;
    if (st.writeStack.back().inherit && st.writeStack.size() > 1) {
        auto& outer = st.writeStack[st.writeStack.size() - 2];
        outer.overflow = outer.overflow || ctxOverflow;
    }
    st.writeStack.pop_back();
    st.statCapture = prevCap;

    bool failed = args.outSizeNull || r != 0 || ctxOverflow || args.outSize < 1;

    WriteEnvCaptureResult res{};
    if (failed) {
        st.batchFailed = true;
        std::string fmt = ext ? "extended" : "retail";
        res.errorMsg = "Character save failed before the disk write: "
                       "character=\"" + args.charName + "\" format=" + fmt +
                       " native-result=" + std::to_string(r) +
                       " encoding-error=" + (ctxOverflow ? "yes" : "no") +
                       ". The save was cancelled. Check earlier save errors and the mod's item and stat data.";
        res.returnValue = (r != 0) ? r : 1;
        res.batchFailed = true;
        res.capturePopulated = false;
        return res;
    }

    res.returnValue = 0;
    res.batchFailed = false;
    res.capturePopulated = true;
    return res;
}

/* ---- ss7.2 WriteD2sFileWithEnvironment (1061) ------------------------ */

WriteD2sResult WriteD2sFile_impl(const WriteD2sArgs& args) {
    WriteD2sResult res{};
    res.returnValue = args.originalResult;

    if (args.writtenNull || args.originalResult != 0 || args.written != args.size) {
        res.errorMsg = "Character save write failed.";
        return res;
    }

    if (!args.isCompleteD2s || !args.pathResolves) return res;

    if (args.hasPendingCapture) {
        if (!args.captureMatches) return res;
        res.sidecarPrepared = true;
    }

    res.entryRemembered = true;
    return res;
}

/* ---- ss7.3 CloseD2sFileWithEnvironment (1062) ------------------------ */

CloseD2sResult CloseD2sFile_impl(const CloseD2sArgs& args) {
    CloseD2sResult res{};
    res.returnValue = args.originalResult;

    if (args.originalResult != 0) {
        res.logMsg = "Character save close failed.";
        return res;
    }

    if (args.hasEntry && args.hasPreparedBytes) {
        res.sidecarPublished = true;
        res.logMsg = "Character environment sidecar published after the D2S close completed.";
    }

    return res;
}

/* ---- ss7.4 ReadOfflineCharacterSummaryWithEnvironment (1063) --------- */

ReadSummaryResult ReadOfflineSummary_impl(bool originalResult,
                                          bool readCtxFailed,
                                          bool hasSidecar,
                                          bool sidecarMatches,
                                          bool sidecarParseable) {
    auto& st = tls();
    st.readStack.push_back({false, false, true});

    if (readCtxFailed) st.readStack.back().failed = true;

    bool failed = st.readStack.back().failed;
    if (st.readStack.back().inherit && st.readStack.size() > 1) {
        auto& outer = st.readStack[st.readStack.size() - 2];
        outer.failed = outer.failed || failed;
    }
    st.readStack.pop_back();

    bool ok = originalResult && !failed;
    ReadSummaryResult res{};
    res.returnValue = ok;

    if (!ok) return res;

    if (!hasSidecar) {
        res.sidecarStatus = "missing";
    } else if (!sidecarParseable) {
        res.sidecarStatus = "corrupt";
    } else if (sidecarMatches) {
        res.sidecarStatus = "ok";
    } else {
        res.sidecarStatus = "mismatch";
    }

    return res;
}

/* ---- ss7.5 DeleteCharacterSaveFile (1360) ---------------------------- */

DeleteResult DeleteCharacterSaveFile_impl(const std::string& path,
                                          int originalResult,
                                          int successCode) {
    DeleteResult res{};
    res.returnValue = originalResult;

    if (originalResult == successCode && path.size() >= 4 && ends_with_d2s(path)) {
        res.d2rlDeleteCalled = true;
        res.d2rlPath = replace_ext_d2rl(path);
    }

    return res;
}

/* ---- ss8.1 GetSharedStashGoldLimit (1125) ---------------------------- */

int32_t GetSharedStashGoldLimit_impl(uint32_t pageCount, uint32_t goldPerPage) {
    uint64_t product = static_cast<uint64_t>(pageCount) * static_cast<uint64_t>(goldPerPage);
    if (product > 2147483647ull) return 2147483647;
    return static_cast<int32_t>(product);
}

/* ---- ss8.3 SetSavedGameDirectoryName (1142) -------------------------- */

std::string SetSavedGameDirectoryName_impl(const char* name) {
    if (settings().chinaRegion) {
        return "Diablo II Resurrected (CN)";
    }
    return name ? name : "";
}

/* ---- ss8.4 FindFrontendLaunchCachedSaveFile (1141) ------------------- */

int FindFrontendLaunchCachedSaveFile_impl(const std::vector<CacheEntry>& entries,
                                          const char* name,
                                          bool originalFound,
                                          int originalIndex) {
    if (!name || !name[0]) return -1;
    if (originalFound) return originalIndex;

    std::string sname(name);
    if (sname.size() < 4 || !ends_with_d2s(sname)) return -1;

    int found = -1;
    int d2sCount = 0;
    for (auto& e : entries) {
        if (ends_with_d2s(e.fileName)) {
            ++d2sCount;
            found = e.index;
        }
    }

    return (d2sCount == 1) ? found : -1;
}

/* ---- ss8.2 IncrementAdvancedStashItemQuantity (1000) ----------------- */

IncrAdvStashResult IncrementAdvancedStashItemQuantity_impl(const IncrAdvStashArgs& args) {
    if (!args.hasAdvancedStashState) return {true, 0};
    if (!args.itemFound) return {true, 0};
    if (!args.stackable) return {true, 0};
    if (args.quantity >= args.materialsLimit) return {true, 0};
    return {false, args.quantity + 1};
}

} // namespace ol::cr::saves
