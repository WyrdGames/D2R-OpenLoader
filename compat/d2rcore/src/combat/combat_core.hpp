/*
 * combat_core.hpp -- Shared types for the combat group and its tests.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OL_CR_COMBAT_CORE_HPP
#define OL_CR_COMBAT_CORE_HPP

#include <cstdint>

struct CrMonPetRow {
    int32_t formula_slot[5];
    int32_t bound_stat[5];
    int32_t bound_stat_formula[5];
    int32_t bindable;
};

struct CrMonPetTable {
    int32_t row_count;
    int32_t code_length;
    CrMonPetRow* rows;
};

struct CrModifierPolicy {
    uint32_t allowedAuraMask;
    int32_t  maxAuraLevel;
    int32_t  minAuras;
    int32_t  maxAuras;
};

struct CrResolveResult {
    int32_t value;
    bool    handled;
};

struct CrResolvers {
    CrResolveResult (*param)(void* ctx, int32_t id);
    CrResolveResult (*func)(void* ctx, int32_t id,
                            const int32_t* args, int32_t arg_count);
    void* ctx;
};

struct CrCombatCore {
    bool           (*aura_rules_32)();
    bool           (*bind_rules_32)();
    CrMonPetTable* (*monpet_table)(uint8_t bank);
    bool           (*monpet_evaluate)(uint8_t bank, uint32_t offset,
                                     const CrResolvers* resolvers,
                                     int32_t* out_value);
    CrModifierPolicy* (*applied_policy)(void* game, void* monster);
    bool           (*consume_pending_herald)(void* game, void* missile);
    void           (*suppress_unit)(uint32_t id);
    void           (*suppress_instance)(void* key);
    bool           (*mod_disabled_debug)();
    void           (*log_info)(const char* text);
    const char*    (*strings_lookup)(const char* key);
};

#endif
