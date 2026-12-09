/*
 * saves_items.cpp -- Item serialization exports (ss5.1-5.5).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

namespace ol::cr::saves {

/* ---- ss5.1 SerializeItem (1218) -------------------------------------- */

SerializeItemResult SerializeItem_impl(void* item, FakeBitBuffer* /*buf*/,
                                       int inherit, int originalResult) {
    auto& st = tls();
    bool outerExt = true;
    if (inherit != 0) {
        auto* outer = current_write_ctx();
        if (outer) outerExt = outer->extended;
    }

    st.writeStack.push_back({outerExt, false, inherit != 0});
    void* prevItem = st.currentItem;
    st.currentItem = item;

    int r = originalResult;
    if (r < 1) mark_write_overflow();

    bool ov = st.writeStack.back().overflow;
    if (st.writeStack.back().inherit && st.writeStack.size() > 1) {
        auto& outer = st.writeStack[st.writeStack.size() - 2];
        outer.overflow = outer.overflow || ov;
    }
    st.writeStack.pop_back();
    st.currentItem = prevItem;

    return {ov ? 0 : r, ov};
}

/* ---- ss5.2 DecodeItem (1211) ----------------------------------------- */

DecodeItemResult DecodeItem_impl(const DecodeItemArgs& args,
                                 int originalResult, int originalError) {
    auto& st = tls();
    DecodeItemResult res{0, 0, 0, false, false, false};

    bool legacy = args.version < args.legacyItemHeaderBelowVersion;
    uint32_t hdr = (legacy && args.fromSave) ? args.legacyHeaderBytes : 0;

    if (args.size < 0 || !args.data ||
        static_cast<uint64_t>(args.size) < hdr + args.flagsFieldSize) {
        st.readFailed = true;
        res.outError = 1;
        res.outA = 0;
        return res;
    }

    uint32_t flags;
    std::memcpy(&flags, args.data + hdr + args.flagsFieldOffset, 4);
    bool ext = (flags & kExtendedItemBit) != 0;

    if (ext && legacy) {
        st.readFailed = true;
        res.outError = 1;
        res.outA = 0;
        return res;
    }

    if (ext && !legacy) {
        size_t markerOff = hdr + args.flagsFieldOffset + args.flagsFieldSize;
        if (static_cast<uint64_t>(args.size) < markerOff + 1) {
            st.readFailed = true;
            res.outError = 1;
            res.outA = 0;
            return res;
        }
        if (args.data[markerOff] != kExtendedItemMarker) {
            st.readFailed = true;
            res.outError = 1;
            res.outA = 0;
            return res;
        }
    }

    bool savedReadExtended = st.readExtended;
    bool savedReadFailed = st.readFailed;
    void* savedItem = st.currentItem;

    st.readExtended = ext;
    st.readFailed = false;
    st.currentItem = args.owner;

    res.originalCalled = true;
    uint32_t r = static_cast<uint32_t>(originalResult);
    int outErr = originalError;

    if (!ext) {
        if (st.readFailed) {
            r = 0;
            outErr = 1;
        }
    } else {
        if (r < 1 || outErr != 0) {
            mark_read_failure();
            r = 0;
            outErr = 1;
        } else if (st.readFailed) {
            r = 0;
            outErr = 1;
        }
    }

    res.returnValue = r;
    res.outError = outErr;
    res.readExtendedAfter = st.readExtended;
    res.readFailedAfter = st.readFailed;

    st.readExtended = savedReadExtended;
    st.readFailed = savedReadFailed;
    st.currentItem = savedItem;

    return res;
}

/* ---- ss5.3 ReadItemHeader (1212) ------------------------------------- */

ReadItemHeaderResult ReadItemHeader_impl(const DecodeItemArgs& args,
                                         int originalResult) {
    auto& st = tls();
    ReadItemHeaderResult res{0, false, false};

    bool legacy = args.version < args.legacyItemHeaderBelowVersion;
    uint32_t hdr = (legacy && args.fromSave) ? args.legacyHeaderBytes : 0;

    if (args.size < 0 || !args.data ||
        static_cast<uint64_t>(args.size) < hdr + args.flagsFieldSize) {
        return res;
    }

    uint32_t flags;
    std::memcpy(&flags, args.data + hdr + args.flagsFieldOffset, 4);
    bool ext = (flags & kExtendedItemBit) != 0;

    if (ext && legacy) return res;

    if (ext && !legacy) {
        size_t markerOff = hdr + args.flagsFieldOffset + args.flagsFieldSize;
        if (static_cast<uint64_t>(args.size) < markerOff + 1) return res;
        if (args.data[markerOff] != kExtendedItemMarker) return res;
    }

    bool savedReadExtended = st.readExtended;
    bool savedReadFailed = st.readFailed;

    st.readExtended = ext;
    st.readFailed = false;

    res.originalCalled = true;
    int r = originalResult;

    if (ext && r == 0) {
        auto* ctx = current_read_ctx();
        if (ctx) ctx->failed = true;
    } else if (st.readFailed) {
        r = 0;
    }

    res.returnValue = r;
    res.readExtendedAfter = st.readExtended;

    st.readExtended = savedReadExtended;
    st.readFailed = savedReadFailed;

    return res;
}

} // namespace ol::cr::saves
