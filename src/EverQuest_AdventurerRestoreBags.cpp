//  Author: Nathan Handley (nathanhandley@protonmail.com)
//  Copyright (c) 2026 Nathan Handley + Automation
//
//  This program is free software; you can redistribute it and/or modify it
//  under the terms of the GNU Affero General Public License as published by the
//  Free Software Foundation; either version 3 of the License, or (at your
//  option) any later version.
//
//  This program is distributed in the hope that it will be useful, but WITHOUT
//  ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.See the GNU Affero General Public License for
//  more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <http://www.gnu.org/licenses/>.

// MW-DEV stage 9 chunk 9.7 (MWDevNotes research 13 section 7.4): the EverQuest Adventurer restore over the four carried inventories.  The restore itself
// (its refusals, its one transaction, the mails, the levels and the buff) is EverQuest_AdventurerRestore.cpp; this file is what it does with the bags:
//   - every LOADED inventory (the selected one in the stock carried slots, and each other one at its holder and held bag addresses), walked by the
//     core's iterator (Player::ForEachCarriedItem): every item that is not EverQuest's is taken, contents first (CollectNonEverQuestItemsFromCarriedContents),
//     then every bag that is not EverQuest's (CollectNonEverQuestBagsFromCarriedInventories), after the EverQuest items still in it were moved to empty
//     places of the SAME inventory (its backpack and its EverQuest bags, never the bag being emptied nor another bag that is to go: the core's
//     Player::MoveCarriedItemsWithinInventory, which asks the inventory's world rule and moves all or nothing); a bag whose EverQuest items have
//     nowhere to go stays, with a note.  Each item is taken by the core's Player::TakeCarriedItem (the client told, out of the save queue, its rows
//     deleted in the restore's transaction);
//   - the STORED inventory of every class in no class slot goes through the core's three mail calls with the restore's filter (EverQuest_AdventurerRestore.cpp,
//     CollectNonEverQuestItemsFromStoredClassSets): this file gives the mail lines of those items and the notes of the bags that stay as rows;
//   - the refusals of the bags, before anything changes (GetAdventurerRestoreCarriedRefusal).
// Every EverQuest item stays where it is, except one moved out of a bag that is not EverQuest's into its own inventory.
// Threads: every function here is called only by RestoreAdventurerForPlayer, from the GM command on the world thread while no map updates its sessions
// (CMSG_MESSAGECHAT is processed thread-unsafe), so neither the target nor the game master can act meanwhile.  They touch only that player's items
// through its own Player calls, and the module's read-only item test; no module data that other threads share (no RuntimeStateMutex needed)

#include "Bag.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Spell.h"

#include "EverQuest.h"

#include <string>
#include <vector>

using namespace std;

namespace
{
    uint8 const AllCarriedInventoriesMask = uint8((1u << MW_CARRIED_INVENTORY_COUNT) - 1);

    // "Shared bags", "Norrath Bard's bags", with "(selected)" for the one in the stock carried slots
    std::string GetCarriedInventoryLabel(Player* player, uint8 inventory)
    {
        std::string label = player->GetCarriedInventoryDisplayName(inventory, true) + " bags";
        if (inventory == player->GetSelectedCarriedInventory())
            label += " (selected)";
        return label;
    }

    // An item that is itself a bag at a bag place of its inventory (a stock bag place 19 to 22 of the selected one, or a held bag): in no container, its
    // own slot its bag place.  Everything else of an inventory (a backpack place, a holder place, a place inside a bag) has a container or a backpack slot
    bool IsBagAtBagPlace(Item const* item)
    {
        return const_cast<Item*>(item)->GetContainer() == nullptr && item->GetSlot() >= INVENTORY_SLOT_BAG_START && item->GetSlot() < INVENTORY_SLOT_BAG_END;
    }

    std::string GetBagPlaceNumberText(uint8 bagSlot)
    {
        return std::to_string(uint32(bagSlot - INVENTORY_SLOT_BAG_START + 1));
    }

    std::string GetItemTemplateName(uint32 entry)
    {
        ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(entry);
        return itemTemplate != nullptr ? itemTemplate->Name1 : std::string("?");
    }
}

// Where an item of a loaded inventory is, for the mail's line: the inventory, then "backpack", "in the bag in bag place N (name)" or "the bag in bag place N"
std::string EverQuestMod::GetAdventurerRestoreCarriedPlaceText(Player* player, Item* item, uint8 inventory)
{
    std::string text = GetCarriedInventoryLabel(player, inventory) + ", ";
    if (IsBagAtBagPlace(item))
        return text + "the bag in bag place " + GetBagPlaceNumberText(item->GetSlot());
    Bag* container = item->GetContainer();
    // A stock backpack place of the selected inventory has no container; a backpack place of another inventory is in that inventory's holder
    if (container == nullptr || container == player->GetBagByPos(Player::GetCarriedHolderAddress(inventory)))
        return text + "backpack";
    return text + "in the bag in bag place " + GetBagPlaceNumberText(container->GetSlot()) + " (" + container->GetTemplate()->Name1 + ")";
}

// A stored inventory's item (its row: MWClassMailItemSource), for the mail's line
std::string EverQuestMod::GetAdventurerRestoreStoredInventoryPlaceText(MWClassMailItemSource const& source)
{
    if (source.bag != 0)
        return "in the bag in bag place " + GetBagPlaceNumberText(source.bagSlot) + " (" + GetItemTemplateName(source.bagEntry) + ")";
    if (source.slot >= INVENTORY_SLOT_BAG_START && source.slot < INVENTORY_SLOT_BAG_END)
        return "the bag in bag place " + GetBagPlaceNumberText(source.slot);
    if (source.slot >= INVENTORY_SLOT_ITEM_START && source.slot < INVENTORY_SLOT_ITEM_END)
        return "backpack";
    return "slot " + std::to_string(uint32(source.slot));
}

// The bags of a stored inventory that the filter named but that stay as rows, with the EverQuest items in them (a bag goes only when everything in it goes)
void EverQuestMod::AddAdventurerRestoreKeptStoredBagNotes(MWClassEquipmentMailPlan const& plan, std::string const& className, EverQuestAdventurerRestoreReport& report)
{
    for (MWClassMailKeptBag const& kept : plan.keptBags)
        report.Notes.push_back("Left the container '" + GetItemTemplateName(kept.entry) + "' in the stored bags of its " + className + ", bag place " +
            GetBagPlaceNumberText(kept.slot) + ", where it is, as " + std::to_string(kept.itemsLeft) + " EverQuest item(s) are still in it (a bag goes only when everything "
            "in it goes).");
}

// The refusals of the bags, before anything changes: true with the reason
bool EverQuestMod::GetAdventurerRestoreCarriedRefusal(Player* player, std::string& refusal)
{
    // A module's own set is in the stock carried slots (mod-rowow's Ragnarok set, or the core's stand-in: a Midgard item there): those items are not one
    // of the character's inventories, and the inventories are frozen
    char const* borrowedBy = nullptr;
    if (player->AreCarriedSlotsBorrowed(&borrowedBy) == true)
    {
        refusal = std::string("That character's bags hold another world's set (") + (borrowedBy != nullptr ? borrowedBy : "?") + "). Try again once it is put away. "
            "Nothing was changed.";
        return true;
    }

    // A place of a loaded class inventory whose row the loader left where it is (an item with no template, or one loaded elsewhere): an item nobody can
    // look at, so the buff must not come back over it
    std::vector<std::string> reservedPlaces;
    player->ListCarriedReservedPlaces(reservedPlaces);
    if (reservedPlaces.empty() == false)
    {
        refusal = std::to_string(reservedPlaces.size()) + " place(s) of that character's class bags hold rows the server left unloaded (an item with no template, or one "
            "loaded elsewhere; .mwinv info names them), so those items cannot be looked at. Nothing was changed.";
        return true;
    }

    // An item being looted or cast from must not move under the loot window or the spell
    if (player->GetLootGUID().IsEmpty() == false)
    {
        refusal = "That character has a loot window open. Try again once it is closed. Nothing was changed.";
        return true;
    }
    for (uint8 spellType = CURRENT_FIRST_NON_MELEE_SPELL; spellType < CURRENT_MAX_SPELL; ++spellType)
    {
        Spell* spell = player->GetCurrentSpell(CurrentSpellTypes(spellType));
        if (spell != nullptr && spell->m_CastItem != nullptr)
        {
            refusal = "That character is casting a spell from an item. Try again once it is done. Nothing was changed.";
            return true;
        }
    }
    return false;
}

// Every item that is not EverQuest's and is not a bag at a bag place, in every loaded inventory, taken out of it (its rows deleted in the transaction)
void EverQuestMod::CollectNonEverQuestItemsFromCarriedContents(Player* player, vector<EverQuestAdventurerStrippedItem>& strippedItems, EverQuestAdventurerRestoreReport& report,
    CharacterDatabaseTransaction& transaction)
{
    // Every place is named before anything is taken (a take changes what the places hold, never the item objects)
    vector<std::pair<Item*, std::string>> itemsToTake;
    player->ForEachCarriedItem(AllCarriedInventoriesMask, [&](Item* item, uint8 inventory)
    {
        if (IsBagAtBagPlace(item) == true || IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == true)
            return;
        itemsToTake.emplace_back(item, GetAdventurerRestoreCarriedPlaceText(player, item, inventory));
    });

    for (auto const& itemToTake : itemsToTake)
    {
        uint32 itemGUIDCounter = itemToTake.first->GetGUID().GetCounter();
        uint32 itemEntry = itemToTake.first->GetEntry();
        Item* taken = player->TakeCarriedItem(itemToTake.first, transaction);
        if (taken == nullptr)
        {
            // Cannot happen (the item was just found at its place, and nothing between could move it): said, and the item stays
            LOG_ERROR("module.EverQuest", "EverQuestMod's EverQuest Adventurer restore of player {} (guid {}) could not take item {} (entry {}) at {}; it stays where it is",
                player->GetName(), player->GetGUID().GetCounter(), itemGUIDCounter, itemEntry, itemToTake.second);
            report.Notes.push_back("Item " + std::to_string(itemGUIDCounter) + " (entry " + std::to_string(itemEntry) + ", " + itemToTake.second + ") could not be taken and stays "
                "where it is (see the server's error log).");
            continue;
        }
        EverQuestAdventurerStrippedItem strippedItem;
        strippedItem.SourceDescription = itemToTake.second;
        strippedItem.WasLiveOnPlayer = true;
        strippedItem.StrippedItem = taken;
        strippedItems.push_back(strippedItem);
    }
}

// Every bag that is not EverQuest's at a bag place of a loaded inventory, once what is not EverQuest's was taken out of it: its EverQuest items moved to
// empty places of the same inventory first (all or none), then the bag taken; a bag whose EverQuest items have nowhere to go stays, with a note
void EverQuestMod::CollectNonEverQuestBagsFromCarriedInventories(Player* player, vector<EverQuestAdventurerStrippedItem>& strippedItems, EverQuestAdventurerRestoreReport& report,
    CharacterDatabaseTransaction& transaction)
{
    // The places an EverQuest item may be moved to: the inventory's backpack and its EverQuest bags (a bag that is not EverQuest's is being emptied or is
    // about to be; the core never chooses the bag an item is in)
    std::function<bool(Item const*)> mayEnterBag = [this](Item const* bag) { return IsItemTemplateIDAnEQItemTemplateID(bag->GetEntry()); };
    uint8 const selected = player->GetSelectedCarriedInventory();
    for (uint8 inventory = 0; inventory < MW_CARRIED_INVENTORY_COUNT; ++inventory)
    {
        if (player->IsCarriedInventoryLoaded(inventory) == false)
            continue;
        for (uint8 bagPlace = 0; bagPlace < MW_CARRIED_BAG_PLACES; ++bagPlace)
        {
            uint8 bagSlot = uint8(INVENTORY_SLOT_BAG_START + bagPlace);
            Bag* bag = player->GetBagByPos(inventory == selected ? bagSlot : Player::GetCarriedBagAddress(inventory, bagPlace));
            if (bag == nullptr || IsItemTemplateIDAnEQItemTemplateID(bag->GetEntry()) == true)
                continue;
            std::string const placeText = GetCarriedInventoryLabel(player, inventory) + ", bag place " + GetBagPlaceNumberText(bagSlot);

            // What is still in it: only EverQuest items (everything else was taken above)
            vector<Item*> remainingItems;
            bool remainingForeignItem = false;
            for (uint32 bagIndex = 0; bagIndex < bag->GetBagSize(); ++bagIndex)
            {
                Item* remainingItem = bag->GetItemByPos(uint8(bagIndex));
                if (remainingItem == nullptr)
                    continue;
                remainingItems.push_back(remainingItem);
                if (IsItemTemplateIDAnEQItemTemplateID(remainingItem->GetEntry()) == false)
                    remainingForeignItem = true;
            }
            if (remainingForeignItem == true)
            {
                report.Notes.push_back("Left the container '" + bag->GetTemplate()->Name1 + "' in place (" + placeText + "), as an item that is not EverQuest's could not be "
                    "taken out of it (see the server's error log).");
                continue;
            }
            if (remainingItems.empty() == false)
            {
                std::string refusal;
                std::string where;
                if (player->MoveCarriedItemsWithinInventory(remainingItems, mayEnterBag, &refusal, &where) == false)
                {
                    LOG_INFO("module.EverQuest", "EverQuestMod's EverQuest Adventurer restore of player {} (guid {}) leaves bag {} (entry {}) at {} in place: its {} EverQuest item(s) "
                        "were not moved ({})", player->GetName(), player->GetGUID().GetCounter(), bag->GetGUID().GetCounter(), bag->GetEntry(), placeText,
                        uint32(remainingItems.size()), refusal);
                    report.Notes.push_back("Left the container '" + bag->GetTemplate()->Name1 + "' in place (" + placeText + "), as the " + std::to_string(remainingItems.size()) +
                        " EverQuest item(s) inside it had nowhere else to go in those bags.");
                    continue;
                }
                report.Notes.push_back("Moved " + std::to_string(remainingItems.size()) + " EverQuest item(s) out of the container '" + bag->GetTemplate()->Name1 + "' (" +
                    placeText + ") into other places of the same bags, so that the container could go.");
            }

            std::string const bagText = GetCarriedInventoryLabel(player, inventory) + ", the bag in bag place " + GetBagPlaceNumberText(bagSlot);
            uint32 bagGUIDCounter = bag->GetGUID().GetCounter();
            uint32 bagEntry = bag->GetEntry();
            Item* taken = player->TakeCarriedItem(bag, transaction);
            if (taken == nullptr)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod's EverQuest Adventurer restore of player {} (guid {}) could not take bag {} (entry {}) at {}; it stays where it is",
                    player->GetName(), player->GetGUID().GetCounter(), bagGUIDCounter, bagEntry, placeText);
                report.Notes.push_back("Left the container '" + GetItemTemplateName(bagEntry) + "' in place (" + placeText + "), as it could not be taken (see the server's "
                    "error log).");
                continue;
            }
            EverQuestAdventurerStrippedItem strippedItem;
            strippedItem.SourceDescription = bagText;
            strippedItem.WasLiveOnPlayer = true;
            strippedItem.StrippedItem = taken;
            strippedItems.push_back(strippedItem);
        }
    }
}
