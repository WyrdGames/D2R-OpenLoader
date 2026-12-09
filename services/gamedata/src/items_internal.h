#pragma once

// Item service steps that run on raw native pointers, exposed for the
// differential tests. Return values
// are the reference Items::Result codes.

#include <openloader/gamedata/items.h>

#include <cstdint>

namespace openloader::gamedata::items_detail {

// The plan writes for: {u32 stat, u8 make ethereal}.
struct EditPlan {
	uint32_t statId       = 0x46;
	bool     makeEthereal = false;
};

uint32_t ValidateEdit(ItemGame& items, void* item, const D2RL::Items::ItemEdit& edit, EditPlan& plan);
uint32_t ApplyEdit(ItemGame& items, const ItemSession& session, void* item, const D2RL::Items::ItemEdit& edit,
                   const EditPlan& plan);
uint32_t ResendByLocation(ItemGame& items, const ItemSession& session, void* item);
uint32_t LogicalQuantity(ItemGame& items, void* item, uint32_t& statId, uint32_t& quantity);

}
