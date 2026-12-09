/*
 * saves_register.cpp -- Export registration for saves group (40 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

namespace ol::cr::saves {

/* Stub trampolines for the 40 exports. In the full build these would be
   the Microsoft x64 calling convention thunks; here they are typed
   stubs registered at the correct ordinals so the export table is
   populated and countable. The real dispatch is through the _impl
   functions tested by the synthetic vectors. */

static void stub_IncrementAdvancedStashItemQuantity(void) {}
static void stub_ReadItemsByVersion(void) {}
static void stub_PlaceDecodedSaveItem(void) {}
static void stub_WritePlayerSaveWithEnvironmentCapture(void) {}
static void stub_WriteItemSaveStatId(void) {}
static void stub_WritePlayerSaveStatId(void) {}
static void stub_WriteD2sFileWithEnvironment(void) {}
static void stub_CloseD2sFileWithEnvironment(void) {}
static void stub_ReadOfflineCharacterSummaryWithEnvironment(void) {}
static void stub_WriteSaveBlock(void) {}
static void stub_ReadSaveBlock(void) {}
static void stub_GetSharedStashGoldLimit(void) {}
static void stub_FindFrontendLaunchCachedSaveFile(void) {}
static void stub_SetSavedGameDirectoryName(void) {}
static void stub_ReadItemFormatFlags(void) {}
static void stub_ReadItemFormatIdentity(void) {}
static void stub_DecodeItem(void) {}
static void stub_ReadItemHeader(void) {}
static void stub_WritePlayerSaveIntro(void) {}
static void stub_ReadSharedStashStreams(void) {}
static void stub_ProcessSaveFile(void) {}
static void stub_WriteAdvancedStashProxySaveToBuffer(void) {}
static void stub_WriteExpansionPlayerDataSaveToBuffer(void) {}
static void stub_SerializeItem(void) {}
static void stub_ReadSavePreviewBytes(void) {}
static void stub_WriteStashItemList(void) {}
static void stub_FinishSaveBatch(void) {}
static void stub_WriteItemFormatFlags(void) {}
static void stub_WriteItemFormatStatList(void) {}
static void stub_WriteItemFormatStatEnd(void) {}
static void stub_WritePlayerStats(void) {}
static void stub_ReadPlayerStats(void) {}
static void stub_WritePetFormatStats(void) {}
static void stub_ReadPetStats(void) {}
static void stub_WriteItemFormatMagicAffix(void) {}
static void stub_WriteItemFormatRareName(void) {}
static void stub_ReadItemFormatMagicAffix(void) {}
static void stub_ReadItemFormatRareName(void) {}
static void stub_AppendSaveInputBytes(void) {}
static void stub_DeleteCharacterSaveFile(void) {}

void ol_cr_register_saves(ol_cr_export_table_t* exports,
                          const ol_cr_bindings_t* b) {
    if (!exports) return;
    init_bindings(b);

    struct { uint32_t ordinal; const char* name; void(*fn)(void); } table[] = {
        {1000, "IncrementAdvancedStashItemQuantity",          stub_IncrementAdvancedStashItemQuantity},
        {1043, "ReadItemsByVersion",                          stub_ReadItemsByVersion},
        {1044, "PlaceDecodedSaveItem",                        stub_PlaceDecodedSaveItem},
        {1058, "WritePlayerSaveWithEnvironmentCapture",       stub_WritePlayerSaveWithEnvironmentCapture},
        {1059, "WriteItemSaveStatId",                         stub_WriteItemSaveStatId},
        {1060, "WritePlayerSaveStatId",                       stub_WritePlayerSaveStatId},
        {1061, "WriteD2sFileWithEnvironment",                 stub_WriteD2sFileWithEnvironment},
        {1062, "CloseD2sFileWithEnvironment",                 stub_CloseD2sFileWithEnvironment},
        {1063, "ReadOfflineCharacterSummaryWithEnvironment",  stub_ReadOfflineCharacterSummaryWithEnvironment},
        {1104, "WriteSaveBlock",                              stub_WriteSaveBlock},
        {1105, "ReadSaveBlock",                               stub_ReadSaveBlock},
        {1125, "GetSharedStashGoldLimit",                     stub_GetSharedStashGoldLimit},
        {1141, "FindFrontendLaunchCachedSaveFile",            stub_FindFrontendLaunchCachedSaveFile},
        {1142, "SetSavedGameDirectoryName",                   stub_SetSavedGameDirectoryName},
        {1207, "ReadItemFormatFlags",                         stub_ReadItemFormatFlags},
        {1209, "ReadItemFormatIdentity",                      stub_ReadItemFormatIdentity},
        {1211, "DecodeItem",                                  stub_DecodeItem},
        {1212, "ReadItemHeader",                              stub_ReadItemHeader},
        {1213, "WritePlayerSaveIntro",                        stub_WritePlayerSaveIntro},
        {1214, "ReadSharedStashStreams",                       stub_ReadSharedStashStreams},
        {1215, "ProcessSaveFile",                             stub_ProcessSaveFile},
        {1216, "WriteAdvancedStashProxySaveToBuffer",         stub_WriteAdvancedStashProxySaveToBuffer},
        {1217, "WriteExpansionPlayerDataSaveToBuffer",        stub_WriteExpansionPlayerDataSaveToBuffer},
        {1218, "SerializeItem",                               stub_SerializeItem},
        {1219, "ReadSavePreviewBytes",                        stub_ReadSavePreviewBytes},
        {1220, "WriteStashItemList",                          stub_WriteStashItemList},
        {1221, "FinishSaveBatch",                             stub_FinishSaveBatch},
        {1222, "WriteItemFormatFlags",                        stub_WriteItemFormatFlags},
        {1224, "WriteItemFormatStatList",                     stub_WriteItemFormatStatList},
        {1225, "WriteItemFormatStatEnd",                      stub_WriteItemFormatStatEnd},
        {1227, "WritePlayerStats",                            stub_WritePlayerStats},
        {1228, "ReadPlayerStats",                             stub_ReadPlayerStats},
        {1230, "WritePetFormatStats",                         stub_WritePetFormatStats},
        {1231, "ReadPetStats",                                stub_ReadPetStats},
        {1235, "WriteItemFormatMagicAffix",                   stub_WriteItemFormatMagicAffix},
        {1236, "WriteItemFormatRareName",                     stub_WriteItemFormatRareName},
        {1237, "ReadItemFormatMagicAffix",                    stub_ReadItemFormatMagicAffix},
        {1238, "ReadItemFormatRareName",                      stub_ReadItemFormatRareName},
        {1343, "AppendSaveInputBytes",                        stub_AppendSaveInputBytes},
        {1360, "DeleteCharacterSaveFile",                     stub_DeleteCharacterSaveFile},
    };

    for (auto& entry : table) {
        ol_cr_export_table_register(exports, entry.ordinal, entry.name, entry.fn);
    }
}

} // namespace ol::cr::saves
