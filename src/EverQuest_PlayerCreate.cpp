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

// Character creation and its data: race starts, automatically learned skills and spells, class start items, Death Knight starters, the Hearthstone, the master totem, racial guises, create info, a faction, race or look change
// (Moved out of EverQuest.cpp by tools/split_everquest_cpp.py: the definitions are unchanged and in their old order.)

#include "Bag.h"
#include "Chat.h"
#include "GameEventMgr.h"
#include "GameGraveyard.h"
#include "InstanceSaveMgr.h"
#include "Group.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "CreatureData.h"
#include "DBCFileLoader.h"
#include "DBCfmt.h"
#include "DBCStores.h"
#include "Formulas.h"
#include "GameTime.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "LFGMgr.h"
#include "LootMgr.h"
#include "Mail.h"
#include "MWClasses.h"
#include "Pet.h"
#include "ScriptMgr.h"
#include "ObjectMgr.h"
#include "QueryHolder.h"
#include "ReputationMgr.h"
#include "Spell.h"
#include "SpellAuraDefines.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "Tokenize.h"
#include "Transaction.h"
#include "Map.h"
#include "MapMgr.h"
#include "MotionMaster.h"
#include "MovementGenerator.h"
#include "PathGenerator.h"
#include "EQPathBuilder.h"
#include "EQMount.h"
#include "EQZoneMap.h"
#include "GridTerrainData.h"
#include "CharacterCache.h"
#include "ObjectAccessor.h"
#include "Opcodes.h"
#include "WorldPacket.h"
#include "GossipDef.h"
#include "ScriptedGossip.h"
#include "TemporarySummon.h"
#include "CellImpl.h"
#include "Corpse.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "WorldSessionMgr.h"
#include "World.h"

#include "EverQuest.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

void EverQuestMod::LoadEQRaceStartData()
{
    EQRaceStartsByKey.clear();
    EQRaceIDsByGuiseItemID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT eqrace, eqclass, startchoice, alignment, map, zone, position_x, position_y, position_z, orientation, illusionitem, startachievement, extrastartitem FROM mod_everquest_eqrace_start;");
    if (!queryResult)
        return;
    do
    {
        Field* fields = queryResult->Fetch();
        uint32 eqRaceID = fields[0].Get<uint16>();
        uint8 eqClassID = fields[1].Get<uint8>();
        uint8 startChoice = fields[2].Get<uint8>();
        EverQuestPlayerCreateInfo eqRaceStart;
        eqRaceStart.Alignment = fields[3].Get<uint8>();
        eqRaceStart.MapID = fields[4].Get<uint16>();
        eqRaceStart.ZoneID = fields[5].Get<uint32>();
        eqRaceStart.PositionX = fields[6].Get<float>();
        eqRaceStart.PositionY = fields[7].Get<float>();
        eqRaceStart.PositionZ = fields[8].Get<float>();
        eqRaceStart.Orientation = fields[9].Get<float>();
        eqRaceStart.IllusionItemID = fields[10].Get<uint32>();
        eqRaceStart.StartAchievementID = fields[11].Get<uint32>();
        eqRaceStart.ExtraStartItemID = fields[12].Get<uint32>();
        eqRaceStart.StartOption = (eqRaceID == EQ_RACE_VAH_SHIR) ? EQ_START_OPTION_SHAR_VAHL : 0;
        EQRaceStartsByKey[GetEQRaceStartKey(eqRaceID, eqClassID, startChoice)] = eqRaceStart;

        // A start with no guise must not make "no guise given" read as its race
        if (eqRaceStart.IllusionItemID != 0)
            EQRaceIDsByGuiseItemID[eqRaceStart.IllusionItemID] = eqRaceID;
    } while (queryResult->NextRow());
}

void EverQuestMod::LoadCreatePlayerData()
{
    PlayerCreateInfoByRaceIDThenClassID.clear();
    PlayerCreateInfoStartOptionsByKey.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT race, class, map, zone, position_x, position_y, position_z, orientation, illusionitem, startachievement, StartOption, defaultsecondclass, extrastartitem FROM mod_everquest_playercreateinfo;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestPlayerCreateInfo everQuestPlayerCreateInfo;
            everQuestPlayerCreateInfo.RaceID = fields[0].Get<uint8>();
            everQuestPlayerCreateInfo.ClassID = fields[1].Get<uint8>();
            everQuestPlayerCreateInfo.MapID = fields[2].Get<uint32>();
            everQuestPlayerCreateInfo.ZoneID = fields[3].Get<uint32>();
            everQuestPlayerCreateInfo.PositionX = fields[4].Get<float>();
            everQuestPlayerCreateInfo.PositionY = fields[5].Get<float>();
            everQuestPlayerCreateInfo.PositionZ = fields[6].Get<float>();
            everQuestPlayerCreateInfo.Orientation = fields[7].Get<float>();
            everQuestPlayerCreateInfo.IllusionItemID = fields[8].Get<uint32>();
            everQuestPlayerCreateInfo.StartAchievementID = fields[9].Get<uint32>();
            everQuestPlayerCreateInfo.StartOption = fields[10].Get<uint8>();
            everQuestPlayerCreateInfo.DefaultSecondClass = fields[11].Get<uint8>();
            everQuestPlayerCreateInfo.ExtraStartItemID = fields[12].Get<uint32>();
            if (everQuestPlayerCreateInfo.StartOption == 0)
                PlayerCreateInfoByRaceIDThenClassID[everQuestPlayerCreateInfo.RaceID][everQuestPlayerCreateInfo.ClassID] = everQuestPlayerCreateInfo;
            else
                PlayerCreateInfoStartOptionsByKey[GetPlayerCreateInfoStartOptionKey(everQuestPlayerCreateInfo.RaceID, everQuestPlayerCreateInfo.ClassID, everQuestPlayerCreateInfo.StartOption)] = everQuestPlayerCreateInfo;
        } while (queryResult->NextRow());
    }
}

void EverQuestMod::LoadAutoLearnSkillsData()
{
    PlayerAutoLearnSkillsByEQClassID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT eqclass, skill FROM mod_everquest_playerautolearnskills;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            uint8 classID = fields[0].Get<uint8>();
            uint32 skillID = fields[1].Get<uint32>();
            PlayerAutoLearnSkillsByEQClassID[classID].push_back(skillID);
        } while (queryResult->NextRow());
    }
}

const list<uint32>& EverQuestMod::GetAutoLearnSkillsForClass(uint8 classID)
{
    if (PlayerAutoLearnSkillsByEQClassID.find(classID) != PlayerAutoLearnSkillsByEQClassID.end())
    {
        return PlayerAutoLearnSkillsByEQClassID[classID];
    }
    else
    {
        static const list<uint32> returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadAutoLearnSpellsData()
{
    PlayerAutoLearnSpellsByClassID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT eqclass, race, wowclass, spell, level FROM mod_everquest_playerautolearnspells;");
    if (queryResult)
    {
        do
        {
            EverQuestAutoLearnSpell autoLearnSpell;
            Field* fields = queryResult->Fetch();
            autoLearnSpell.EQClassID = fields[0].Get<uint8>();
            autoLearnSpell.RaceID = fields[1].Get<uint8>();
            autoLearnSpell.WOWClassID = fields[2].Get<uint8>();
            autoLearnSpell.SpellID = fields[3].Get<uint32>();
            autoLearnSpell.Level = fields[4].Get<uint8>();
            PlayerAutoLearnSpellsByClassID[autoLearnSpell.EQClassID].push_back(autoLearnSpell);
        } while (queryResult->NextRow());
    }
}

const list<EverQuestAutoLearnSpell>& EverQuestMod::GetAutoLearnSpellsForClass(uint8 classID)
{
    if (PlayerAutoLearnSpellsByClassID.find(classID) != PlayerAutoLearnSpellsByClassID.end())
    {
        return PlayerAutoLearnSpellsByClassID[classID];
    }
    else
    {
        static const list<EverQuestAutoLearnSpell> returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadPlayerClassStartItemData()
{
    PlayerClassStartItemWOWIDsByEQClassID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT eqclass, itemid FROM mod_everquest_playerclassstartitems;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint8 eqClassID = fields[0].Get<uint8>();
            uint32 itemID = fields[1].Get<uint32>();
            PlayerClassStartItemWOWIDsByEQClassID[eqClassID].push_back(itemID);
        } while (queryResult->NextRow());
    }
}

bool EverQuestMod::GrantClassStartItemsForPlayer(Player* player, uint8 eqClassID)
{
    if (ConfigPlayerAddClassStartItems == false)
        return true;
    if (player == nullptr || eqClassID == EQ_EQCLASS_NONE)
        return true;
    auto startItemsItr = PlayerClassStartItemWOWIDsByEQClassID.find(eqClassID);
    if (startItemsItr == PlayerClassStartItemWOWIDsByEQClassID.end())
        return true;

    bool grantedEverything = true;
    for (uint32 startItemID : startItemsItr->second)
    {
        // A player already holding the item does not need another copy
        if (player->HasItemCount(startItemID, 1, true) == true)
            continue;

        ItemPosCountVec destPosition;
        InventoryResult invResult = player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destPosition, startItemID, 1);
        if (invResult != EQUIP_ERR_OK || player->StoreNewItem(destPosition, startItemID, true) == nullptr)
            grantedEverything = false;
    }
    return grantedEverything;
}

void EverQuestMod::SetPendingStartItemEQClassForPlayer(Player* player, uint8 eqClassID)
{
    GetOrLoadActivePlayerClassControllerData(player)->PendingStartItemEQClass = eqClassID;

    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `pendingStartItemEQClass`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `pendingStartItemEQClass` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        eqClassID,
        eqClassID);
}

void EverQuestMod::GrantPendingClassStartItemsForPlayer(Player* player)
{
    uint8 pendingEQClassID = GetOrLoadActivePlayerClassControllerData(player)->PendingStartItemEQClass;
    if (pendingEQClassID == EQ_EQCLASS_NONE)
        return;

    // Only clear the pending class once the items were provided
    if (GrantClassStartItemsForPlayer(player, pendingEQClassID) == false)
        return;
    SetPendingStartItemEQClassForPlayer(player, EQ_EQCLASS_NONE);
}

void EverQuestMod::ApplyAutoLearnedClassSkillsAndSpells(Player* player)
{
    // Only the EQ classes the character has (MW-DEV stage 4, step 0e, D17; TODO T32): the Bonus (the class map's base class of the WoW class, which
    // the core derives only with a Norrath Secondary) and the Secondary.  A character with no Secondary has no EQ class, so it learns nothing here:
    // what it learned before stays (nothing is taken away), it just stops gaining base class abilities that no class of its set owns.  MW-DEV stage
    // 5b (chunk 5b.2): the class list without the permission clause (GetEQClassesForPlayer): a Norrath Primary, the Secondary, the Bonus, in slot order
    vector<uint8> autoLearnEQClassIDs;
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, false))
        autoLearnEQClassIDs.push_back(eqClass.EQClassID);

    // Learn any spells the player may not have.  Each class is measured against its own level (stage 3b-1, GetEarnedLevelForPlayerEQClass): the
    // Bonus against the Primary's, the secondary class against its own held to the Primary's.  Spells learned here
    // are permanent, so it is the level actually earned rather than one borrowed from a mentorship.  Nothing is taken away here.  MW-DEV stage 6
    // (chunk 6.2): the core holds back what is above a class's level: a gated spell (an ability every class that owns it has a level row for) is
    // learned once into the character's learned record and is in the spell map only while an active class has reached its level, so "has not got
    // it" is "has not learned it" (HasLearnedClassSpell, or HasSpell for the rest): a learned spell that is locked is not offered again at every
    // login.  Thread safety: the player's own thread (login, level-up, the class switch's end); reads its own record
    bool needsUpdate = false;
    for (uint8 autoLearnEQClassID : autoLearnEQClassIDs)
    {
        uint8 autoLearnLevel = GetEarnedLevelForPlayerEQClass(player, autoLearnEQClassID);
        for (auto autoLearnSpell : GetAutoLearnSpellsForClass(autoLearnEQClassID))
        {
            // A race of 0 means the spell is learned regardless of race
            if (autoLearnSpell.RaceID != 0 && autoLearnSpell.RaceID != player->getRace())
                continue;
            // A WoW class of 0 means the spell is learned regardless of WoW class (Piercing Backstab (Feral) is WoW Druid only).  MW-DEV stage 5
            // (chunk 5.2): any active WoW class, a WoW Secondary too (Player::IsWowClassActiveForRules: the class byte alone for a character with one
            // WoW class).  Thread safety: the player's own thread (login, level-up, the class switch's end); reads its own class set, no lock
            if (autoLearnSpell.WOWClassID != 0 && player->IsWowClassActiveForRules(autoLearnSpell.WOWClassID) == false)
                continue;
            // Only learn once the player has reached the spell's required level
            if (autoLearnLevel < autoLearnSpell.Level)
                continue;
            if (ConfigSpellDisciplinesEnabled == false && IsDisciplineSpell(autoLearnSpell.SpellID) == true)
                continue;
            if (player->HasLearnedClassSpell(autoLearnSpell.SpellID) == false && player->HasSpell(autoLearnSpell.SpellID) == false)
            {
                player->learnSpell(autoLearnSpell.SpellID);
                needsUpdate = true;
            }
        }
    }

    // Learn any skills the player may not have
    for (uint8 autoLearnEQClassID : autoLearnEQClassIDs)
    {
        for (auto skillID : GetAutoLearnSkillsForClass(autoLearnEQClassID))
        {
            // MW-DEV stage 6 chunk 6.5 (W7): "has not got the line", not "its value counts as 0": these are weapon lines, which the level can hold
            // low, and a negative skill bonus on a held line must never bring this grant (1 of 1) down on a trained value
            if (player->HasSkill(skillID) == false)
            {
                player->SetSkill((uint16)skillID, 0, 1, 1);
                needsUpdate = true;
            }
        }
    }

    // Only force an update to the player if there is one
    if (needsUpdate == true)
        player->UpdateSkillsForLevel();

    // Grant starter DK abilities
    GrantDeathKnightStarterAbilitiesIfNeeded(player);
}

void EverQuestMod::GrantDeathKnightStarterAbilitiesIfNeeded(Player* player)
{
    if (ConfigDeathKnightsStartLikeOtherClasses == false)
        return;
    // MW-DEV stage 5b (chunk 5b.2, coordinator decision 1): the Death Knight is an active WoW class of this character (never the class byte, the Shadow
    // Knight's stand-in, D73).  The byte's answer for a WoW Death Knight Primary.  The player's own class set, its thread
    if (player->IsWowClassActiveForRules(CLASS_DEATH_KNIGHT) == false)
        return;

    // Avoid granting lower ranks if higher ranks exist
    uint32 curRankSpellID = EQ_DEATHKNIGHT_BLOODSTRIKE_SPELL_ID;
    while (curRankSpellID != 0)
    {
        if (player->HasSpell(curRankSpellID) == true)
            return;
        curRankSpellID = sSpellMgr->GetNextSpellInChain(curRankSpellID);
    }

    player->learnSpell(EQ_DEATHKNIGHT_BLOODSTRIKE_SPELL_ID);
}

void EverQuestMod::GrantDeathKnightDungeonFinderQuestIfNeeded(Player* player)
{
    if (ConfigDeathKnightsStartLikeOtherClasses == false)
        return;
    // MW-DEV stage 5b (chunk 5b.2, coordinator decision 1): the dungeon finder's Death Knight lock is the real Primary's (LFGMgr, chunk 5.1), so is this
    // quest that lifts it (Player::IsPrimaryWowClass: false for the Shadow Knight's stand-in byte).  The player's own fields, its thread
    if (player->IsPrimaryWowClass(CLASS_DEATH_KNIGHT) == false)
        return;

    // LFGMgr::InitializeLockedDungeons locks every dungeon for a death knight until the last Ebon Hold quest is rewarded, and these death knights never run that chain
    if (player->IsQuestRewarded(EQ_DEATHKNIGHT_FINAL_QUEST_ALLIANCE_ID) == true || player->IsQuestRewarded(EQ_DEATHKNIGHT_FINAL_QUEST_HORDE_ID) == true)
        return;

    // Only the rewarded flag is set, so no experience, money or follow-up quest effects are handed out
    if (player->GetTeamId(true) == TEAM_ALLIANCE)
        player->SetRewardedQuest(EQ_DEATHKNIGHT_FINAL_QUEST_ALLIANCE_ID);
    else
        player->SetRewardedQuest(EQ_DEATHKNIGHT_FINAL_QUEST_HORDE_ID);

    // The core's own login script may already have built this character's dungeon lock list, so rebuild it now that the quest counts
    if (sLFGMgr->isOptionEnabled(lfg::LFG_OPTION_ENABLE_DUNGEON_FINDER | lfg::LFG_OPTION_ENABLE_RAID_BROWSER | lfg::LFG_OPTION_ENABLE_SEASONAL_BOSSES) == true)
        sLFGMgr->InitializeLockedDungeons(player, player->GetGroup());
}

void EverQuestMod::LowerDeathKnightGlyphRequiredLevels()
{
    if (ConfigDeathKnightsStartLikeOtherClasses == false)
        return;

    std::vector<ItemTemplate*> const* itemTemplates = sObjectMgr->GetItemTemplateStoreFast();
    if (itemTemplates == nullptr)
        return;

    uint32 loweredGlyphCount = 0;
    for (ItemTemplate* itemTemplate : *itemTemplates)
    {
        if (itemTemplate == nullptr)
            continue;
        if (itemTemplate->Class != (uint32)ITEM_CLASS_GLYPH || itemTemplate->SubClass != (uint32)ITEM_SUBCLASS_GLYPH_DEATH_KNIGHT)
            continue;
        if (itemTemplate->RequiredLevel <= EQ_DEATHKNIGHT_GLYPH_REQUIRED_LEVEL)
            continue;
        itemTemplate->RequiredLevel = EQ_DEATHKNIGHT_GLYPH_REQUIRED_LEVEL;
        ++loweredGlyphCount;
    }

    LOG_INFO("module.EverQuest", "EverQuestMod::LowerDeathKnightGlyphRequiredLevels lowered the required level of {} death knight glyphs to {}", loweredGlyphCount, (uint32)EQ_DEATHKNIGHT_GLYPH_REQUIRED_LEVEL);
}

void EverQuestMod::AddHearthstoneForNewCharacter(Player* player)
{
    if (ConfigPlayerAddHearthstoneToNewCharacters == false)
        return;
    if (player->HasItemCount(EQ_HEARTHSTONE_ITEM_ID, 1, true) == true)
        return;

    ItemPosCountVec destPosition;
    InventoryResult invResult = player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destPosition, EQ_HEARTHSTONE_ITEM_ID, 1);
    if (invResult == EQUIP_ERR_OK)
        player->StoreNewItem(destPosition, EQ_HEARTHSTONE_ITEM_ID, true);
}

bool EverQuestMod::IsItemTemplateAMasterTotem(Player* player, ItemTemplate const* itemTemplate)
{
    // A master totem is a single item that satisfies the air, earth, fire and water totem requirements all by itself
    if (itemTemplate == nullptr || itemTemplate->TotemCategory == 0)
        return false;
    if (player->IsTotemCategoryCompatiableWith(itemTemplate, TC_EARTH_TOTEM) == false)
        return false;
    if (player->IsTotemCategoryCompatiableWith(itemTemplate, TC_AIR_TOTEM) == false)
        return false;
    if (player->IsTotemCategoryCompatiableWith(itemTemplate, TC_FIRE_TOTEM) == false)
        return false;
    if (player->IsTotemCategoryCompatiableWith(itemTemplate, TC_WATER_TOTEM) == false)
        return false;
    return true;
}

bool EverQuestMod::IsPlayerCarryingMasterTotem(Player* player)
{
    // Equipped items (the bank is intentionally not searched)
    for (uint8 slotIndex = EQUIPMENT_SLOT_START; slotIndex < EQUIPMENT_SLOT_END; ++slotIndex)
    {
        Item* curItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slotIndex);
        if (curItem != nullptr && IsItemTemplateAMasterTotem(player, curItem->GetTemplate()) == true)
            return true;
    }

    // MW-DEV stage 9 chunk 9.7: the bags are the four carried inventories, every loaded one (the selected one in the stock slots and each other one at its
    // holder and held bag addresses), walked by the core's iterator: each one's backpack, its bags and their contents.  Not a count by entry: a Master
    // Totem is told by its template's totem categories, and no single entry names it.  The player's own thread (login, the end of a class switch)
    bool carried = false;
    player->ForEachCarriedItem(uint8((1u << MW_CARRIED_INVENTORY_COUNT) - 1), [&](Item* curItem, uint8 /*inventory*/)
    {
        if (IsItemTemplateAMasterTotem(player, curItem->GetTemplate()) == false)
            return true;
        carried = true;
        return false;
    });
    return carried;
}

void EverQuestMod::AddMasterTotemForShaman(Player* player)
{
    if (ConfigPlayerAddMasterTotemToShamans == false)
        return;
    // MW-DEV stage 5 (chunk 5.2): a Shaman in either slot (Player::IsWowClassActiveForRules: the class byte alone for a character with one WoW class).
    // Thread safety: the player's own thread (login, the class switch's end); reads its own class set and bags, no lock
    if (player->IsWowClassActiveForRules(CLASS_SHAMAN) == false)
        return;
    if (IsPlayerCarryingMasterTotem(player) == true)
        return;

    ItemPosCountVec destPosition;
    InventoryResult invResult = player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destPosition, EQ_MASTER_TOTEM_ITEM_ID, 1);
    if (invResult == EQUIP_ERR_OK)
        player->StoreNewItem(destPosition, EQ_MASTER_TOTEM_ITEM_ID, true);
}

void EverQuestMod::AddRacialGuiseItemForPlayer(Player* player)
{
    if (ConfigPlayerAddRacialGuiseItemOnLogin == false)
        return;
    if (HasCreatePlayerData(player->getRace(), player->getClass()) == false)
        return;
    // A character given an EverQuest race on the creation page shows it through its EverQuest identity, so it's given no guise (one can still be
    // bought).  Only a character from before that page has its race's guise handed out
    if (GetPlayerOriginState(player).EQRaceID != 0)
        return;
    uint32 guiseItemID = GetPlayerCreateInfoForPlayer(player).IllusionItemID;
    if (guiseItemID == 0)
        return;
    if (GetIssuedIllusionItemIDForPlayer(player) != 0)
        return;

    // Only mark it if the player got it, otherwise try again next time
    ItemPosCountVec destPosition;
    InventoryResult invResult = player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destPosition, guiseItemID, 1);
    if (invResult != EQUIP_ERR_OK)
        return;
    if (player->StoreNewItem(destPosition, guiseItemID, true) != nullptr)
        SetIssuedIllusionItemIDForPlayer(player, guiseItemID);
}

bool EverQuestMod::HasCreatePlayerData(uint8 raceID, uint8 classID)
{
    if (PlayerCreateInfoByRaceIDThenClassID.find(raceID) == PlayerCreateInfoByRaceIDThenClassID.end())
        return false;
    else if (PlayerCreateInfoByRaceIDThenClassID[raceID].find(classID) == PlayerCreateInfoByRaceIDThenClassID[raceID].end())
        return false;
    else
        return true;
}

uint32 EverQuestMod::GetPlayerCreateInfoStartOptionKey(uint8 raceID, uint8 classID, uint8 startOption)
{
    return (uint32(raceID) << 16) | (uint32(classID) << 8) | startOption;
}

// With no other towns to pick from, which is the case before Luclin, nothing is stored for any character
uint8 EverQuestMod::GetPlayerStartOption(Player* player)
{
    if (PlayerCreateInfoStartOptionsByKey.empty() == true)
        return 0;
    return GetPlayerOriginState(player).StartOption;
}

// None of this can change once the character is in the world, and it can run on a map thread every time a warder comes out or a mirror packet is built
EverQuestPlayerStartOptionState EverQuestMod::GetPlayerOriginState(Player* player)
{
    if (PlayerCreateInfoStartOptionsByKey.empty() == true && EQRaceStartsByKey.empty() == true)
        return EverQuestPlayerStartOptionState();
    EverQuestPlayerStartOptionState* state = player->CustomData.Get<EverQuestPlayerStartOptionState>(EQ_PLAYER_CUSTOMDATA_STARTOPTION);
    if (state != nullptr)
        return *state;
    // A character with no row has nothing to load, which is kept like a loaded one, as nothing in the world adds these columns
    EverQuestPlayerStartOptionState loadedState;
    QueryResult queryResult = CharacterDatabase.Query("SELECT startOption, eqRace, eqStartChoice, eqStartSecondClass, eqHairStyle, eqHairColor, eqFacialHair, eqEyeColor FROM mod_everquest_character_settings WHERE guid = {}", player->GetGUID().GetCounter());
    if (!queryResult)
    {
        if (player->IsInWorld() == true)
            *player->CustomData.GetDefault<EverQuestPlayerStartOptionState>(EQ_PLAYER_CUSTOMDATA_STARTOPTION) = loadedState;
        return loadedState;
    }
    Field* fields = queryResult->Fetch();
    loadedState.StartOption = fields[0].Get<uint8>();
    loadedState.EQRaceID = fields[1].Get<uint16>();
    loadedState.EQStartChoice = fields[2].Get<uint8>();
    loadedState.EQStartSecondClass = fields[3].Get<uint8>();
    loadedState.EQHairStyle = fields[4].Get<uint8>();
    loadedState.EQHairColor = fields[5].Get<uint8>();
    loadedState.EQFacialHair = fields[6].Get<uint8>();
    loadedState.EQEyeColor = fields[7].Get<uint8>();
    if (player->IsInWorld() == true)
        *player->CustomData.GetDefault<EverQuestPlayerStartOptionState>(EQ_PLAYER_CUSTOMDATA_STARTOPTION) = loadedState;
    return loadedState;
}

// 29-E2c: GetPlayerOriginState without its database read, for the callers that must stay memory only (the Ability Link apparition's look).  False
// when the state was never cached (OnPlayerLogin warms it, so that is only a character not yet in the world).  Same answer as GetPlayerOriginState
// when true
bool EverQuestMod::TryGetCachedPlayerOriginState(Player* player, EverQuestPlayerStartOptionState& stateOut)
{
    stateOut = EverQuestPlayerStartOptionState();
    if (PlayerCreateInfoStartOptionsByKey.empty() == true && EQRaceStartsByKey.empty() == true)
        return true;
    EverQuestPlayerStartOptionState* state = player->CustomData.Get<EverQuestPlayerStartOptionState>(EQ_PLAYER_CUSTOMDATA_STARTOPTION);
    if (state == nullptr)
        return false;
    stateOut = *state;
    return true;
}

// 29-E2c (research 29 spec D1226): the EQ race of the character's own EverQuest identity, never what it shows now.  The race picked on the creation
// page first; for a character from before that page (eqRace 0), the racial guise its WoW race and class are given: the guise item's EQ spell, its form
// spell for the native gender, and that form's EQ race (the same chain as mod-rowow's ROWOWMod::GetEverQuestIdentityLookSpellID, which keeps its own
// copy because it needs the form spell), else the guise item's eqrace_start row.  0 for none.  Memory only when originState came from the cache
// (TryGetCachedPlayerOriginState): GetPlayerCreateInfoForPlayer then reads the cached state too
uint32 EverQuestMod::GetEQIdentityRaceIDForPlayer(Player* player, EverQuestPlayerStartOptionState const& originState, uint32* guiseItemIDOut, uint32* guiseFormSpellIDOut)
{
    if (guiseItemIDOut != nullptr)
        *guiseItemIDOut = 0;
    if (guiseFormSpellIDOut != nullptr)
        *guiseFormSpellIDOut = 0;
    if (originState.EQRaceID != 0)
        return originState.EQRaceID;
    if (HasCreatePlayerData(player->getRace(true), player->getClass()) == false)
        return 0;
    uint32 guiseItemID = GetPlayerCreateInfoForPlayer(player).IllusionItemID;
    if (guiseItemIDOut != nullptr)
        *guiseItemIDOut = guiseItemID;
    ItemTemplate const* guiseItemTemplate = sObjectMgr->GetItemTemplate(guiseItemID);
    if (guiseItemTemplate == nullptr)
        return 0;
    for (uint8 spellIndex = 0; spellIndex < MAX_ITEM_PROTO_SPELLS; spellIndex++)
    {
        int32 guiseSpellID = guiseItemTemplate->Spells[spellIndex].SpellId;
        if (guiseSpellID <= 0 || IsSpellAnEQSpell(uint32(guiseSpellID)) == false)
            continue;
        EverQuestSpell const& guiseSpell = GetSpellDataForSpellID(uint32(guiseSpellID));
        uint32 formSpellID = player->GetNativeGender() == GENDER_MALE ? guiseSpell.MaleFormSpellID : guiseSpell.FemaleFormSpellID;
        if (formSpellID == 0)
            continue;
        uint32 formEQRaceID = GetSpellDataForSpellID(formSpellID).IllusionFormEQRaceID;
        if (formEQRaceID == 0)
            continue;
        if (guiseFormSpellIDOut != nullptr)
            *guiseFormSpellIDOut = formSpellID;
        return formEQRaceID;
    }
    return GetEQRaceIDForGuiseItem(guiseItemID);
}

uint32 EverQuestMod::GetEQRaceStartKey(uint32 eqRaceID, uint8 eqClassID, uint8 startChoice) const
{
    return (eqRaceID << 16) | (uint32(eqClassID) << 8) | startChoice;
}

// The start from the EverQuest character creation page, the town picked when the character was created, or the normal one
const EverQuestPlayerCreateInfo& EverQuestMod::GetPlayerCreateInfoForPlayer(Player* player)
{
    uint8 raceID = player->getRace(true);
    uint8 classID = player->getClass();
    EverQuestPlayerStartOptionState originState = GetPlayerOriginState(player);
    if (originState.EQRaceID != 0)
    {
        auto eqRaceStartItr = EQRaceStartsByKey.find(GetEQRaceStartKey(originState.EQRaceID, GetClassMapForWOWClassID(classID).EQClassIDBase, originState.EQStartChoice));
        if (eqRaceStartItr != EQRaceStartsByKey.end())
            return eqRaceStartItr->second;
    }
    auto startOptionItr = PlayerCreateInfoStartOptionsByKey.find(GetPlayerCreateInfoStartOptionKey(raceID, classID, GetPlayerStartOption(player)));
    if (startOptionItr != PlayerCreateInfoStartOptionsByKey.end())
        return startOptionItr->second;
    return GetPlayerCreateInfo(raceID, classID);
}

const EverQuestPlayerCreateInfo& EverQuestMod::GetPlayerCreateInfo(uint8 raceID, uint8 classID)
{
    if (PlayerCreateInfoByRaceIDThenClassID.find(raceID) != PlayerCreateInfoByRaceIDThenClassID.end())
    {
        if (PlayerCreateInfoByRaceIDThenClassID[raceID].find(classID) != PlayerCreateInfoByRaceIDThenClassID[raceID].end())
            return PlayerCreateInfoByRaceIDThenClassID[raceID][classID];
    }

    static const EverQuestPlayerCreateInfo returnEmpty;
    return returnEmpty;
}

// The data comes from the client, so nothing in it is trusted until it has been checked
bool EverQuestMod::ReadPlayerCreateData(std::vector<uint8> const& modData, EverQuestPlayerCreateData& createDataOut) const
{
    if (modData.size() != EQ_PLAYER_CREATE_DATA_SIZE || modData[0] != EQ_PLAYER_CREATE_DATA_VERSION)
        return false;
    createDataOut.EQRaceID = modData[1];
    createDataOut.StartChoice = modData[2];
    createDataOut.SecondClass = modData[3];
    createDataOut.Face = modData[4];
    createDataOut.HairStyle = modData[5];
    createDataOut.HairColor = modData[6];
    createDataOut.FacialHair = modData[7];
    createDataOut.EyeColor = modData[8];
    return true;
}

void EverQuestMod::ValidatePlayerCreateLook(uint32 eqRaceID, uint8 gender, EverQuestPlayerCreateData& createData)
{
    EverQuestIllusionCharacter const* illusionCharacter = GetIllusionCharacterForRaceAndGender(eqRaceID, gender);
    if (IsIllusionFaceValid(illusionCharacter, createData.Face) == false)
        createData.Face = 0;
    if (createData.HairStyle < EQ_ILLUSION_HAIR_STYLE_LUCLIN_FIRST || createData.HairStyle > EQ_ILLUSION_HAIR_STYLE_LUCLIN_LAST)
        createData.HairStyle = 0;
    if (createData.HairColor > EQ_ILLUSION_HAIR_COLOR_LAST)
        createData.HairColor = 0;
    if (createData.FacialHair < EQ_ILLUSION_FACIAL_HAIR_LUCLIN_FIRST || createData.FacialHair > EQ_ILLUSION_FACIAL_HAIR_LUCLIN_LAST)
        createData.FacialHair = 0;
    if (createData.EyeColor > EQ_ILLUSION_EYE_COLOR_LAST)
        createData.EyeColor = 0;
}

// Returns false to leave the character to the normal start, when what the client sent isn't a pairing its class can start as
bool EverQuestMod::SetEQRaceStartForNewPlayer(Player* player, EverQuestPlayerCreateData createData)
{
    const EverQuestClassMap classMap = GetClassMapForWOWClassID(player->getClass());

    // The World of Warcraft start comes as the EverQuest town it goes with (whose guise, alignment and second class the character still takes) and a flag
    bool isWoWStart = (createData.StartChoice & EQ_START_CHOICE_WOW_FLAG) != 0;
    createData.StartChoice &= ~EQ_START_CHOICE_WOW_FLAG;
    auto eqRaceStartItr = EQRaceStartsByKey.find(GetEQRaceStartKey(createData.EQRaceID, classMap.EQClassIDBase, createData.StartChoice));
    if (eqRaceStartItr == EQRaceStartsByKey.end())
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::SetEQRaceStartForNewPlayer got EQ race {}, start choice {}, which isn't a start for player {}'s EQ class {}", createData.EQRaceID, createData.StartChoice, player->GetName(), classMap.EQClassIDBase);
        return false;
    }
    const EverQuestPlayerCreateInfo& createInfo = eqRaceStartItr->second;
    const EverQuestPlayerCreateInfo* positionInfo = &createInfo;
    if (isWoWStart == true)
    {
        auto wowStartItr = PlayerCreateInfoStartOptionsByKey.find(GetPlayerCreateInfoStartOptionKey(player->getRace(true), player->getClass(), EQ_START_OPTION_WOW));
        if (wowStartItr == PlayerCreateInfoStartOptionsByKey.end() || IsMapRestrictedForPlayers(wowStartItr->second.MapID) == true)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::SetEQRaceStartForNewPlayer got a World of Warcraft start for player {}, whose race {} and class {} have none it can use, so it starts in its EverQuest town", player->GetName(), player->getRace(true), player->getClass());
        }
        else
            positionInfo = &wowStartItr->second;
    }

    uint8 secondClass = createData.SecondClass;
    if (secondClass == 0 || secondClass > 32 || (classMap.EQClassIDEligibleSecondMask & (uint32(1) << (secondClass - 1))) == 0)
        secondClass = classMap.EQClassIDDefaultSecond;
    ValidatePlayerCreateLook(createData.EQRaceID, player->GetNativeGender(), createData);

    // The client asks for the character list as soon as it hears the character was made, and that list carries this row and the start zone, so these two are written
    // before the success goes out rather than queued (with more than one character database worker, a queued write can land after the list's read).  The
    // character's own rows are already committed by the time this runs, and it happens once per character
    uint32 guid = player->GetGUID().GetCounter();
    CharacterDatabase.DirectExecute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `startOption`, `illusionFaceId`, `eqRace`, `eqStartChoice`, `eqStartSecondClass`, `eqHairStyle`, `eqHairColor`, `eqFacialHair`, `eqEyeColor`) "
        "VALUES ({0}, {1}, {1}, 0, {2}, {3}, {4}, {5}, {1}, {6}, {7}, {8}, {9}) ON DUPLICATE KEY UPDATE `currentSecondaryClass` = {1}, `nextSecondaryClass` = {1}, `startOption` = {2}, `illusionFaceId` = {3}, `eqRace` = {4}, `eqStartChoice` = {5}, "
        "`eqStartSecondClass` = {1}, `eqHairStyle` = {6}, `eqHairColor` = {7}, `eqFacialHair` = {8}, `eqEyeColor` = {9}",
        guid, secondClass, createInfo.StartOption, createData.Face, createData.EQRaceID, createData.StartChoice, createData.HairStyle, createData.HairColor, createData.FacialHair, createData.EyeColor);

    // The Hearthstone's bind is the hall (or the World of Warcraft start), as it is for a town picked in the Origins box.  The EverQuest bind is set at first login,
    // and is always the EverQuest town
    CharacterDatabase.Execute("REPLACE INTO `character_homebind` (`guid`, `mapId`, `zoneId`, `posX`, `posY`, `posZ`) VALUES ({}, {}, {}, {}, {}, {})",
        guid, positionInfo->MapID, positionInfo->ZoneID, positionInfo->PositionX, positionInfo->PositionY, positionInfo->PositionZ);
    CharacterDatabase.DirectExecute("UPDATE `characters` SET `map` = {}, `zone` = {}, `position_x` = {}, `position_y` = {}, `position_z` = {}, `orientation` = {} WHERE `guid` = {}",
        positionInfo->MapID, positionInfo->ZoneID, positionInfo->PositionX, positionInfo->PositionY, positionInfo->PositionZ, positionInfo->Orientation, guid);
    return true;
}

// Runs for a character that isn't in the world, on the world thread from the character screen.  A race change and a faction change both go through the
// EverQuest page, so both move the EQ race, its town (which is only its alignment here, as nobody is moved to it) and the look.  The classes stay as they are
void EverQuestMod::HandleCharacterFactionOrRaceChange(ObjectGuid guid, std::vector<uint8> const& modData)
{
    EverQuestPlayerCreateData createData;
    if (ReadPlayerCreateData(modData, createData) == false)
        return;

    // The settings row is cached from the character's last time in the world, and these change it underneath
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        ActivePlayerClassControllerDataByGUID.erase(guid);
    }
    CharacterCacheEntry const* characterEntry = sCharacterCache->GetCharacterCacheByGuid(guid);
    if (characterEntry == nullptr)
        return;
    const EverQuestClassMap classMap = GetClassMapForWOWClassID(characterEntry->Class);
    uint32 lowGuid = guid.GetCounter();
    auto eqRaceStartItr = EQRaceStartsByKey.find(GetEQRaceStartKey(createData.EQRaceID, classMap.EQClassIDBase, createData.StartChoice));
    if (eqRaceStartItr == EQRaceStartsByKey.end())
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::HandleCharacterFactionOrRaceChange got EQ race {}, start choice {}, which isn't a start for character {}'s EQ class {}", createData.EQRaceID, createData.StartChoice, lowGuid, classMap.EQClassIDBase);
        return;
    }
    ValidatePlayerCreateLook(createData.EQRaceID, characterEntry->Sex, createData);

    // A guise still worn shows over the EverQuest identity, so the old race's comes off.  The character keeps the spell, and any other race's guise it wears
    uint32 oldEQRaceID = 0;
    QueryResult queryResult = CharacterDatabase.Query("SELECT eqRace, issuedIllusionItemId FROM mod_everquest_character_settings WHERE guid = {}", lowGuid);
    if (queryResult)
    {
        oldEQRaceID = queryResult->Fetch()[0].Get<uint16>();
        if (oldEQRaceID == 0) // A character from before the EverQuest page goes by the guise it was given
            oldEQRaceID = GetEQRaceIDForGuiseItem(queryResult->Fetch()[1].Get<uint32>());
    }
    if (oldEQRaceID != 0 && oldEQRaceID != createData.EQRaceID)
        DeleteRacialGuiseAurasForCharacter(lowGuid, oldEQRaceID);

    // The EverQuest identity follows the new race, and no guise goes out for it (AddRacialGuiseItemForPlayer); one already given stays with the character.  The row
    // can be missing for a character that has never been in the world.  The client asks for the character list as soon as it hears of the change, and that list
    // reads this row straight away, so it's written before the success goes out rather than queued (as character creation does)
    CharacterDatabase.DirectExecute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `startOption`, `illusionFaceId`, `issuedIllusionItemId`, `eqRace`, `eqStartChoice`, `eqHairStyle`, `eqHairColor`, `eqFacialHair`, `eqEyeColor`) "
        "VALUES ({0}, {1}, {1}, 0, {2}, {3}, 0, {4}, {5}, {6}, {7}, {8}, {10}) ON DUPLICATE KEY UPDATE `startOption` = {2}, `illusionFaceId` = {3}, "
        "`issuedIllusionItemId` = IF(`issuedIllusionItemId` = {9}, `issuedIllusionItemId`, 0), `eqRace` = {4}, `eqStartChoice` = {5}, `eqHairStyle` = {6}, `eqHairColor` = {7}, `eqFacialHair` = {8}, `eqEyeColor` = {10}",
        lowGuid, classMap.EQClassIDDefaultSecond, eqRaceStartItr->second.StartOption, createData.Face, createData.EQRaceID, createData.StartChoice, createData.HairStyle, createData.HairColor, createData.FacialHair,
        eqRaceStartItr->second.IllusionItemID, createData.EyeColor);
}

// The saved auras of a race's guise, for a character that isn't in the world
void EverQuestMod::DeleteRacialGuiseAurasForCharacter(uint32 lowGuid, uint32 eqRaceID)
{
    std::string spellList;
    for (auto const& guiseItemPair : EQRaceIDsByGuiseItemID)
    {
        if (guiseItemPair.second != eqRaceID)
            continue;
        ItemTemplate const* guiseItemTemplate = sObjectMgr->GetItemTemplate(guiseItemPair.first);
        if (guiseItemTemplate == nullptr)
            continue;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            int32 guiseSpellID = guiseItemTemplate->Spells[i].SpellId;
            if (guiseSpellID <= 0 || IsSpellAnEQSpell(uint32(guiseSpellID)) == false)
                continue;
            EverQuestSpell const& guiseSpell = GetSpellDataForSpellID(uint32(guiseSpellID));
            for (uint32 spellID : { uint32(guiseSpellID), guiseSpell.MaleFormSpellID, guiseSpell.FemaleFormSpellID })
            {
                if (spellID == 0)
                    continue;
                if (spellList.empty() == false)
                    spellList += ',';
                spellList += std::to_string(spellID);
            }
        }
    }
    if (spellList.empty() == false)
        CharacterDatabase.DirectExecute("DELETE FROM `character_aura` WHERE `guid` = {} AND `spell` IN ({})", lowGuid, spellList);
}

// Runs for a character that isn't in the world, on the world thread from the character screen, once a paid appearance change is committed.  The EQ look was
// picked for the old gender: beards are only on some males, and the head variants and hair styles differ between the sexes, while the faces and eye colors
// are the same for both.  So a gender change drops the beard, the head variant and the hair style (0 is right for every race and sex), and keeps the face
// when the new gender's model has it
void EverQuestMod::HandleCharacterCustomize(ObjectGuid guid, uint8 oldGender, uint8 newGender)
{
    if (oldGender == newGender)
        return;

    // The settings row is cached from the character's last time in the world, and this changes it underneath
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        ActivePlayerClassControllerDataByGUID.erase(guid);
    }
    uint32 lowGuid = guid.GetCounter();
    QueryResult queryResult = CharacterDatabase.Query("SELECT eqRace, issuedIllusionItemId, illusionFaceId FROM mod_everquest_character_settings WHERE guid = {}", lowGuid);
    if (!queryResult)
        return;
    Field* fields = queryResult->Fetch();
    uint32 eqRaceID = fields[0].Get<uint16>();
    if (eqRaceID == 0)
        eqRaceID = GetEQRaceIDForGuiseItem(fields[1].Get<uint32>());
    uint32 faceID = uint32(std::max(0, fields[2].Get<int32>())) % EQ_ILLUSION_FACE_HEAD_VARIANT_STEP;
    EverQuestIllusionCharacter const* illusionCharacter = eqRaceID != 0 ? GetIllusionCharacterForRaceAndGender(eqRaceID, newGender) : nullptr;
    if (illusionCharacter != nullptr && IsIllusionFaceValid(illusionCharacter, faceID) == false)
        faceID = 0;

    // The client asks for the character list as soon as it hears of the change, and that list reads this row straight away, so this is written before the
    // success goes out rather than queued (as the race change does)
    CharacterDatabase.DirectExecute("UPDATE `mod_everquest_character_settings` SET `illusionFaceId` = {}, `eqHairStyle` = 0, `eqFacialHair` = 0 WHERE `guid` = {}", faceID, lowGuid);
}

// The character screen needs each character's EQ race and look for the race and faction change pages.  One block per character, in the packet's order
void EverQuestMod::AddCharacterOriginsToEnumPacket(std::vector<ObjectGuid> const& guids, WorldPacket& data)
{
    if (EQRaceStartsByKey.empty() == true || guids.empty() == true)
        return;
    std::string guidList;
    for (ObjectGuid const& guid : guids)
    {
        if (guidList.empty() == false)
            guidList += ',';
        guidList += std::to_string(guid.GetCounter());
    }
    std::unordered_map<uint32, std::array<uint8, EQ_CHARACTER_ORIGIN_SIZE>> originsByGuid;
    QueryResult queryResult = CharacterDatabase.Query("SELECT guid, eqRace, eqStartChoice, illusionFaceId, eqHairStyle, eqHairColor, eqFacialHair, issuedIllusionItemId, currentSecondaryClass, eqEyeColor FROM mod_everquest_character_settings WHERE guid IN ({})", guidList);
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint32 eqRaceID = fields[1].Get<uint16>();
            if (eqRaceID == 0) // A character from before the EverQuest page goes by the guise it was given
                eqRaceID = GetEQRaceIDForGuiseItem(fields[7].Get<uint32>());
            originsByGuid[fields[0].Get<uint32>()] = { uint8(eqRaceID), fields[2].Get<uint8>(), uint8(std::clamp(fields[3].Get<int32>(), 0, 255)), fields[4].Get<uint8>(), fields[5].Get<uint8>(), fields[6].Get<uint8>(), fields[8].Get<uint8>(), fields[9].Get<uint8>() };
        } while (queryResult->NextRow());
    }
    data << uint8(EQ_PLAYER_CREATE_DATA_VERSION);
    data << uint8(guids.size());
    for (ObjectGuid const& guid : guids)
    {
        std::array<uint8, EQ_CHARACTER_ORIGIN_SIZE> origin = {};
        auto originItr = originsByGuid.find(guid.GetCounter());
        if (originItr != originsByGuid.end())
            origin = originItr->second;
        for (uint8 value : origin)
            data << value;
    }
}

uint32 EverQuestMod::GetEQRaceIDForGuiseItem(uint32 guiseItemID) const
{
    auto eqRaceItr = EQRaceIDsByGuiseItemID.find(guiseItemID);
    return eqRaceItr != EQRaceIDsByGuiseItemID.end() ? eqRaceItr->second : 0;
}

void EverQuestMod::SetInitialCreatePositionForPlayer(Player* player)
{
    if (HasCreatePlayerData(player->getRace(), player->getClass()) == false)
        return;

    EverQuestPlayerCreateData createData;
    if (ReadPlayerCreateData(player->GetCreateModData(), createData) == true && SetEQRaceStartForNewPlayer(player, createData) == true)
        return;

    // An option that isn't in the table is the normal town, since the byte comes from the client
    const EverQuestPlayerCreateInfo* createInfo = &GetPlayerCreateInfo(player->getRace(), player->getClass());
    auto startOptionItr = PlayerCreateInfoStartOptionsByKey.find(GetPlayerCreateInfoStartOptionKey(player->getRace(), player->getClass(), player->GetCreateOutfitId()));
    if (startOptionItr != PlayerCreateInfoStartOptionsByKey.end())
    {
        createInfo = &startOptionItr->second;
        const EverQuestClassMap classMap = GetClassMapForWOWClassID(player->getClass());
        CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `startOption`) VALUES ({}, {}, {}, 0, {}) ON DUPLICATE KEY UPDATE `startOption` = {}",
            player->GetGUID().GetCounter(), classMap.EQClassIDDefaultSecond, classMap.EQClassIDDefaultSecond, createInfo->StartOption, createInfo->StartOption);

        // The Hearthstone goes by the core's bind, which would otherwise come from the normal town's playercreateinfo row at first login
        CharacterDatabase.Execute("REPLACE INTO `character_homebind` (`guid`, `mapId`, `zoneId`, `posX`, `posY`, `posZ`) VALUES ({}, {}, {}, {}, {}, {})",
            player->GetGUID().GetCounter(), createInfo->MapID, createInfo->ZoneID, createInfo->PositionX, createInfo->PositionY, createInfo->PositionZ);
    }

    CharacterDatabase.Execute("UPDATE `characters` SET `map` = {}, `zone` = {}, `position_x` = {}, `position_y` = {}, `position_z` = {}, `orientation` = {} WHERE `guid` = {}",
        createInfo->MapID, createInfo->ZoneID, createInfo->PositionX, createInfo->PositionY, createInfo->PositionZ, createInfo->Orientation, player->GetGUID().GetCounter());
}
