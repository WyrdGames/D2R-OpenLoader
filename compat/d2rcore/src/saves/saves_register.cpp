/*
 * saves_register.cpp -- Export registration for saves group (40 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

#include "openloader/compat/d2rcore_record.hpp"

namespace ol::cr::saves {

// The saves exports are not wired to their _impl functions yet; each ordinal is a placeholder.
template <uint32_t Ordinal>
void placeholder(void) {
    OL_CR_RECORD_PLACEHOLDER(Ordinal);
}

void ol_cr_register_saves(ol_cr_export_table_t* exports,
                          const ol_cr_bindings_t* b) {
    if (!exports) return;
    init_bindings(b);

    struct { uint32_t ordinal; const char* name; void(*fn)(void); } table[] = {
        {1000, "IncrementAdvancedStashItemQuantity",          placeholder<1000>},
        {1043, "ReadItemsByVersion",                          placeholder<1043>},
        {1044, "PlaceDecodedSaveItem",                        placeholder<1044>},
        {1058, "WritePlayerSaveWithEnvironmentCapture",       placeholder<1058>},
        {1059, "WriteItemSaveStatId",                         placeholder<1059>},
        {1060, "WritePlayerSaveStatId",                       placeholder<1060>},
        {1061, "WriteD2sFileWithEnvironment",                 placeholder<1061>},
        {1062, "CloseD2sFileWithEnvironment",                 placeholder<1062>},
        {1063, "ReadOfflineCharacterSummaryWithEnvironment",  placeholder<1063>},
        {1104, "WriteSaveBlock",                              placeholder<1104>},
        {1105, "ReadSaveBlock",                               placeholder<1105>},
        {1125, "GetSharedStashGoldLimit",                     placeholder<1125>},
        {1141, "FindFrontendLaunchCachedSaveFile",            placeholder<1141>},
        {1142, "SetSavedGameDirectoryName",                   placeholder<1142>},
        {1207, "ReadItemFormatFlags",                         placeholder<1207>},
        {1209, "ReadItemFormatIdentity",                      placeholder<1209>},
        {1211, "DecodeItem",                                  placeholder<1211>},
        {1212, "ReadItemHeader",                              placeholder<1212>},
        {1213, "WritePlayerSaveIntro",                        placeholder<1213>},
        {1214, "ReadSharedStashStreams",                       placeholder<1214>},
        {1215, "ProcessSaveFile",                             placeholder<1215>},
        {1216, "WriteAdvancedStashProxySaveToBuffer",         placeholder<1216>},
        {1217, "WriteExpansionPlayerDataSaveToBuffer",        placeholder<1217>},
        {1218, "SerializeItem",                               placeholder<1218>},
        {1219, "ReadSavePreviewBytes",                        placeholder<1219>},
        {1220, "WriteStashItemList",                          placeholder<1220>},
        {1221, "FinishSaveBatch",                             placeholder<1221>},
        {1222, "WriteItemFormatFlags",                        placeholder<1222>},
        {1224, "WriteItemFormatStatList",                     placeholder<1224>},
        {1225, "WriteItemFormatStatEnd",                      placeholder<1225>},
        {1227, "WritePlayerStats",                            placeholder<1227>},
        {1228, "ReadPlayerStats",                             placeholder<1228>},
        {1230, "WritePetFormatStats",                         placeholder<1230>},
        {1231, "ReadPetStats",                                placeholder<1231>},
        {1235, "WriteItemFormatMagicAffix",                   placeholder<1235>},
        {1236, "WriteItemFormatRareName",                     placeholder<1236>},
        {1237, "ReadItemFormatMagicAffix",                    placeholder<1237>},
        {1238, "ReadItemFormatRareName",                      placeholder<1238>},
        {1343, "AppendSaveInputBytes",                        placeholder<1343>},
        {1360, "DeleteCharacterSaveFile",                     placeholder<1360>},
    };

    for (auto& entry : table) {
        ol_cr_export_table_register(exports, entry.ordinal, entry.name, entry.fn);
    }
}

} // namespace ol::cr::saves
