//  Author: Nathan Handley (nathanhandley@protonmail.com)
//  Copyright (c) 2025 Nathan Handley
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

// MergedWorlds EverQuest AA 186, Flesh to Bone (T1555): "Turns a stack of EverQuest meat or body parts in your bags into as many Bone Chips.  Press the button,
// then click the item.  Quest items and items bound to you are refused."  EverQuest's own took whatever was on the cursor, magical and "no trade" items too.
// The button's spell asks for an item, as Slotshift Transform's does (EverQuest_FleshToBoneSpellScript).  Which items are flesh is the converter's list

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Chat.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "Spell.h"

namespace
{
    constexpr uint32 BONE_CHIPS_ITEM_ID = 95026;
}

// Startup, LoadCatalog (the world thread).  Optional like the spell groups: absent, the ability refuses every item
void EverQuestAAMod::LoadFleshItems()
{
    Catalog.FleshItemTemplateIDs.clear();
    QueryResult tableResult = WorldDatabase.Query("SELECT COUNT(*) FROM `information_schema`.`COLUMNS` WHERE `TABLE_SCHEMA` = DATABASE() AND "
        "`TABLE_NAME` = 'mod_everquest_aa_flesh_item' AND `COLUMN_NAME` = 'ItemTemplateID'");
    if (tableResult == nullptr || tableResult->Fetch()[0].Get<uint64>() != 1)
        return;
    if (QueryResult result = WorldDatabase.Query("SELECT `ItemTemplateID` FROM `mod_everquest_aa_flesh_item`"))
    {
        do
            Catalog.FleshItemTemplateIDs.insert(result->Fetch()[0].Get<uint32>());
        while (result->NextRow());
    }
}

// ResolveCatalogSpells (OnStartup), with the quests loaded: the flesh a quest asks for, drops, starts with or gives
void EverQuestAAMod::ResolveFleshQuestItems()
{
    Catalog.FleshQuestItemTemplateIDs.clear();
    if (Catalog.FleshItemTemplateIDs.empty() == true)
        return;
    auto add = [this](uint32 itemTemplateID)
    {
        if (Catalog.FleshItemTemplateIDs.count(itemTemplateID) != 0)
            Catalog.FleshQuestItemTemplateIDs.insert(itemTemplateID);
    };
    for (auto const& questPair : sObjectMgr->GetQuestTemplates())
    {
        Quest const* quest = questPair.second;
        if (quest == nullptr)
            continue;
        add(quest->GetSrcItemId());
        for (uint32 itemTemplateID : quest->RequiredItemId)
            add(itemTemplateID);
        for (uint32 itemTemplateID : quest->ItemDrop)
            add(itemTemplateID);
        for (uint32 itemTemplateID : quest->RewardItemId)
            add(itemTemplateID);
        for (uint32 itemTemplateID : quest->RewardChoiceItemId)
            add(itemTemplateID);
    }
    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: Flesh to Bone takes {} items, and refuses {} of them as quest items", Catalog.FleshItemTemplateIDs.size(),
        Catalog.FleshQuestItemTemplateIDs.size());
}

// Why this item can't be turned into bone, or nothing
std::string EverQuestAAMod::GetFleshToBoneRefusal(Player* player, Item* item) const
{
    if (item == nullptr || item->GetOwnerGUID() != player->GetGUID() || Player::IsInventoryPos(item->GetPos()) == false || Player::IsEquipmentPos(item->GetPos()) == true)
        return "Flesh to Bone has to be used on an item in your bags.";
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (itemTemplate == nullptr || Catalog.FleshItemTemplateIDs.count(item->GetEntry()) == 0)
        return "That is no EverQuest meat or body part.";
    if (Catalog.FleshQuestItemTemplateIDs.count(item->GetEntry()) != 0 || itemTemplate->Class == ITEM_CLASS_QUEST || itemTemplate->StartQuest != 0 ||
        itemTemplate->Bonding == BIND_QUEST_ITEM || itemTemplate->Bonding == BIND_QUEST_ITEM1)
        return "That is a quest item, and can't be turned into bone.";
    if (item->IsSoulBound() == true || item->IsBoundAccountWide() == true)
        return "That item is bound to you, and can't be turned into bone.";
    if (item->IsInTrade() == true)
        return "You can't turn an item that is in a trade into bone.";
    if (item->GetGUID() == player->GetLootGUID())
        return "You can't turn an item you are looting into bone.";
    return "";
}

// The button's OnCheckCast, so a refusal starts no reuse time
SpellCastResult EverQuestAAMod::CheckFleshToBone(Player* player, Item* item, uint32 spellID, bool sendRefusal)
{
    if (Active == false || IsAASpellGranted(player, spellID) == false)
        return SPELL_FAILED_SPELL_UNAVAILABLE;
    std::string const refusal = GetFleshToBoneRefusal(player, item);
    if (refusal.empty() == true)
        return SPELL_CAST_OK;
    if (sendRefusal == true)
        ChatHandler(player->GetSession()).SendSysMessage(refusal);
    return SPELL_FAILED_CUSTOM_ERROR; // With custom id 0 it has no client text, so the line above stays the only message (Slotshift Transform's way)
}

// The Bone Chips take the stack's own place, so full bags are no hindrance.  Nothing is taken before they are sure to fit
void EverQuestAAMod::HandleFleshToBone(Player* player, Item* item, Spell* spell)
{
    if (Active == false || GetFleshToBoneRefusal(player, item).empty() == false)
        return;
    uint32 const itemTemplateID = item->GetEntry();
    uint32 const count = item->GetCount();
    ItemTemplate const* boneTemplate = sObjectMgr->GetItemTemplate(BONE_CHIPS_ITEM_ID);
    if (boneTemplate == nullptr || count == 0 || count > boneTemplate->GetMaxStackSize())
    {
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: Flesh to Bone: player {} ({}): {} of item {} don't fit one stack of item {}, so nothing was changed",
            player->GetName(), player->GetGUID().GetCounter(), count, itemTemplateID, BONE_CHIPS_ITEM_ID);
        return;
    }
    Item* bones = Item::CreateItem(BONE_CHIPS_ITEM_ID, count, player);
    if (bones == nullptr)
        return;
    uint8 const bagSlot = item->GetBagSlot();
    uint8 const slot = item->GetSlot();
    ItemPosCountVec destination;
    InventoryResult const storeResult = player->CanStoreItem(bagSlot, slot, destination, bones, true);
    if (storeResult != EQUIP_ERR_OK)
    {
        player->SendEquipError(storeResult, bones, item);
        delete bones;
        return;
    }

    player->DestroyItem(bagSlot, slot, true);
    // The spell still points at the destroyed item, which may already be freed, so it looks the item up again (and finds nothing)
    spell->m_targets.Update(player);

    Item* storedBones = player->StoreItem(destination, bones, true);
    if (storedBones == nullptr)
        return;
    player->ItemAddedQuestCheck(BONE_CHIPS_ITEM_ID, count);
    player->SendNewItem(storedBones, count, false, true);
    LOG_DEBUG(EQ_AA_LOG_CATEGORY, "Flesh to Bone: {} turns {} of item {} into Bone Chips", player->GetName(), count, itemTemplateID);
}
