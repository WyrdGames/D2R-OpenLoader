/*
 * saves_bitfmt.cpp -- Bit-level item format read/write exports (ss5.6-5.10, ss6.4-6.5).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

namespace ol::cr::saves {

/* ---- Fake bit buffer ops for synthetic tests ------------------------- */

namespace bitops {

int write(FakeBitBuffer* buf, uint32_t value, uint32_t bits) {
    if (!buf || buf->error) return 0;
    buf->writes.push_back({value, bits});
    buf->bytesUsed += (bits + 7) / 8;
    return 1;
}

uint32_t read(FakeBitBuffer* buf, uint32_t bits) {
    if (!buf || buf->error) return 0;
    if (buf->readPos >= buf->readQueue.size()) { buf->error = true; return 0; }
    uint32_t v = buf->readQueue[buf->readPos++];
    buf->bytesUsed += (bits + 7) / 8;
    return v;
}

uint32_t bytes_used(FakeBitBuffer* buf) {
    return buf ? buf->bytesUsed : 0;
}

} // namespace bitops

/* ---- ss5.6 WriteItemFormatFlags (1222) ------------------------------- */

int WriteItemFormatFlags(FakeBitBuffer* buf, uint32_t flags, uint32_t bits) {
    bool ext = write_extended();
    uint32_t out = (flags & ~kExtendedItemBit) | (ext ? kExtendedItemBit : 0);
    int r = bitops::write(buf, out, bits);
    if (ext) {
        bitops::write(buf, kExtendedItemMarker, 8);
    }
    return r;
}

/* ---- ss5.7 ReadItemFormatFlags (1207) -------------------------------- */

uint32_t ReadItemFormatFlags(FakeBitBuffer* buf, uint32_t /*bits*/,
                             uint32_t originalResult) {
    uint32_t v = originalResult;
    if (v & kExtendedItemBit) {
        uint32_t m = bitops::read(buf, 8);
        if (m != kExtendedItemMarker || buf->error) {
            mark_read_failure();
        }
    }
    return v & ~kExtendedItemBit;
}

/* ---- ss5.8 ReadItemFormatIdentity (1209) ----------------------------- */

uint32_t ReadItemFormatIdentity(FakeBitBuffer* buf, uint32_t bits) {
    auto& st = tls();
    if (st.readExtended) bits = 16;
    uint32_t v = bitops::read(buf, bits);
    uint32_t sentinel = st.readExtended ? 0xFFFFu : 0u; // game.const.itemfmt.identityNone in tests
    if (st.readExtended) {
        if (buf->error || (v != 0xFFFF && v > 0x7FFF)) {
            mark_read_failure();
        }
        return (v == 0xFFFF) ? 0xFFFFFFFFu : v;
    }
    return (v == sentinel) ? 0xFFFFFFFFu : v;
}

/* ---- ss5.9 WriteItemFormatMagicAffix (1235) -------------------------- */

int WriteItemFormatMagicAffix(FakeBitBuffer* buf, uint32_t value, uint32_t bits) {
    if (bits == 1) {
        if (value >= 2) {
            buf->error = true;
            mark_write_overflow();
            return 0;
        }
        return bitops::write(buf, value, 1);
    }

    bool ext = write_extended();
    auto& st = tls();

    if (ext && value > 0x8000 && st.currentItem != nullptr) {
        return bitops::write(buf, 0, 16);
    }

    uint32_t limit = ext ? 0x8000u : 0xFFFFu; // game.const.itemfmt.affixMax in tests
    if (ext) bits = 16;

    if (value > limit) {
        buf->error = true;
        mark_write_overflow();
        return 0;
    }
    return bitops::write(buf, value, bits);
}

/* ---- ss5.9 ReadItemFormatMagicAffix (1237) --------------------------- */

uint32_t ReadItemFormatMagicAffix(FakeBitBuffer* buf, uint32_t bits) {
    auto& st = tls();
    if (st.readExtended) bits = 16;
    uint32_t v = bitops::read(buf, bits);
    if (v <= 0x8000 && !buf->error) return v;
    if (st.readExtended && v > 0x8000 && !buf->error && st.currentItem != nullptr) {
        return 0;
    }
    buf->error = true;
    mark_read_failure();
    return 0;
}

/* ---- ss5.10 WriteItemFormatRareName (1236) --------------------------- */

int WriteItemFormatRareName(FakeBitBuffer* buf, uint32_t value, uint32_t bits) {
    bool ext = write_extended();
    uint32_t limit;
    if (ext) {
        bits = 17;
        limit = 0x10000u;
    } else {
        limit = 0xFFFFu; // game.const.itemfmt.rareNameMax in tests
    }
    if (value > limit) {
        buf->error = true;
        mark_write_overflow();
        return 0;
    }
    return bitops::write(buf, value, bits);
}

/* ---- ss5.10 ReadItemFormatRareName (1238) ---------------------------- */

uint32_t ReadItemFormatRareName(FakeBitBuffer* buf, uint32_t bits) {
    auto& st = tls();
    if (st.readExtended) bits = 17;
    uint32_t v = bitops::read(buf, bits);
    if (v > 0x10000 || buf->error) {
        buf->error = true;
        mark_read_failure();
        return 0;
    }
    return v;
}

/* ---- ss6.4 WriteItemFormatStatEnd (1225) ----------------------------- */

void WriteItemFormatStatEnd(FakeBitBuffer* buf) {
    if (write_extended()) {
        bitops::write(buf, 0xFFFF, 16);
    } else {
        bitops::write(buf, 511, 9); // game.const.itemfmt.statEnd/statIdBits defaults
    }
}

/* ---- ss6.5 WriteItemSaveStatId (1059) -------------------------------- */

void WriteItemSaveStatId(FakeBitBuffer* writer, uint32_t statId, uint32_t bitCount) {
    auto& st = tls();
    if (statId < 32768 && st.statCapture) {
        st.statCapture->set_item(statId);
    }
    bitops::write(writer, statId, bitCount);
}

/* ---- ss6.5 WritePlayerSaveStatId (1060) ------------------------------ */

void WritePlayerSaveStatId(FakeBitBuffer* writer, uint32_t statId, uint32_t bitCount) {
    auto& st = tls();
    if (statId < 32768 && st.statCapture) {
        st.statCapture->set_player(statId);
    }
    bitops::write(writer, statId, bitCount);
}

} // namespace ol::cr::saves
