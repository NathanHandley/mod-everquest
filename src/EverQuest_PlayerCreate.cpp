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
#include "MWCharacterService.h"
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
#include "WorldSession.h"
#include "WorldSessionMgr.h"
#include "World.h"

#include "EverQuest.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <set>
#include <thread>

using namespace std;

void EverQuestMod::LoadEQRaceStartData()
{
    ProbeEQStartClassColumn();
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

// Research 18 chunk 18.5 (review L4): whether the characters database has mod_everquest_character_settings.eqStartClass
// (mod_everquest_character_settings_eqstartclass.sql).  Without it, one line, and every reader of the column goes by the class byte, as before 18.5, so no
// character loses its EverQuest origin; a creation with the core create block that holds an EverQuest class is stopped (ValidateCreateBlockForEQ).  Startup
// only (LoadEQRaceStartData), so the map threads read the flag without a lock
void EverQuestMod::ProbeEQStartClassColumn()
{
    EQStartClassColumnPresent = CharacterDatabase.Query("SELECT 1 FROM information_schema.columns WHERE table_schema = DATABASE() AND table_name = 'mod_everquest_character_settings' AND column_name = 'eqStartClass'") != nullptr;
    if (EQStartClassColumnPresent == true)
        LOG_INFO("module.EverQuest", "EverQuestMod: mod_everquest_character_settings has eqStartClass, so EverQuest starts go by the stored start class");
    else
        LOG_ERROR("module.EverQuest", "EverQuestMod: mod_everquest_character_settings has no eqStartClass column (apply mod_everquest_character_settings_eqstartclass.sql), so EverQuest starts go by the class byte and creations with an EverQuest class in the create block are stopped");
}

// Research 18 chunk 18.5: the converter's race/alignment table (PlayerEQRaceAlignments.csv, as the glue's EQ_CREATE_RACE_ALIGNMENT), for the check of a
// creation with the core create block.  Absent (a world database not converted since, or Live): one line, and no creation is checked for its race's
// alignment.  A race with a start and no row is never closed to an alignment (one line naming them).  Runs after LoadEQRaceStartData
void EverQuestMod::LoadEQRaceAlignmentData()
{
    EQRaceAlignmentsByRace.clear();
    EQRaceAlignmentTableLoaded = false;
    if (!WorldDatabase.Query("SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'mod_everquest_eqrace_alignment'"))
    {
        LOG_INFO("module.EverQuest", "EverQuestMod: no mod_everquest_eqrace_alignment table (made by a convert), so creations are not checked for their EQ race's alignment");
        return;
    }
    EQRaceAlignmentTableLoaded = true;
    QueryResult queryResult = WorldDatabase.Query("SELECT eqrace, good, neutral, evil, towns_by_alignment FROM mod_everquest_eqrace_alignment");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestEQRaceAlignment& raceAlignment = EQRaceAlignmentsByRace[fields[0].Get<uint16>()];
            raceAlignment.AllowedByMWAlignment[MW_ALIGNMENT_GOOD] = fields[1].Get<uint8>() != 0;
            raceAlignment.AllowedByMWAlignment[MW_ALIGNMENT_NEUTRAL] = fields[2].Get<uint8>() != 0;
            raceAlignment.AllowedByMWAlignment[MW_ALIGNMENT_EVIL] = fields[3].Get<uint8>() != 0;
            raceAlignment.TownsByAlignment = fields[4].Get<uint8>() != 0;
        } while (queryResult->NextRow());
    }

    std::set<uint32> racesWithNoRow;
    for (auto const& startPair : EQRaceStartsByKey)
        if (EQRaceAlignmentsByRace.find(startPair.first >> 16) == EQRaceAlignmentsByRace.end())
            racesWithNoRow.insert(startPair.first >> 16);
    std::string raceList;
    for (uint32 eqRaceID : racesWithNoRow)
        raceList += (raceList.empty() ? "" : ", ") + std::to_string(eqRaceID);
    LOG_INFO("module.EverQuest", "EverQuestMod: {} EQ race alignment rows loaded{}", EQRaceAlignmentsByRace.size(),
        raceList.empty() ? std::string() : " (EQ races with a start and no row, open to every alignment: " + raceList + ")");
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
    PlayerAutoLearnReqSpellIDs.clear();
    // reqspell (27-T3): the converter's CREATE has the column since mod version 153 (the table is converter-generated, so no module ALTER)
    QueryResult queryResult = WorldDatabase.Query("SELECT eqclass, race, wowclass, spell, level, reqspell FROM mod_everquest_playerautolearnspells;");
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
            autoLearnSpell.ReqSpellID = fields[5].Get<uint32>();
            if (autoLearnSpell.ReqSpellID != 0)
                PlayerAutoLearnReqSpellIDs.insert(autoLearnSpell.ReqSpellID);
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
            // A row with a required spell (27-T3, D1067) waits until that spell is learned: in the learned record (a gated spell, even while locked) or
            // the spell map.  Buying it at a trainer re-runs this (OnPlayerLearnSpell), so the follower comes at once
            if (autoLearnSpell.ReqSpellID != 0 && player->HasLearnedClassSpell(autoLearnSpell.ReqSpellID) == false && player->HasSpell(autoLearnSpell.ReqSpellID) == false)
                continue;
            if (ConfigSpellDisciplinesEnabled == false && IsDisciplineSpell(autoLearnSpell.SpellID) == true)
                continue;
            if (player->HasLearnedClassSpell(autoLearnSpell.SpellID) == false && player->HasSpell(autoLearnSpell.SpellID) == false)
            {
                player->learnSpell(autoLearnSpell.SpellID);
                // MW-DEV 18.27 old profiles: taught while loading (the inventory's and the action bar's hooks), it would never get its row in character_spell
                if (player->isBeingLoaded() == true)
                    player->SaveSpellLearnedWhileLoading(autoLearnSpell.SpellID);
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
    // As in ApplyAutoLearnedClassSkillsAndSpells, which calls this while the character is loading too
    if (player->isBeingLoaded() == true)
        player->SaveSpellLearnedWhileLoading(EQ_DEATHKNIGHT_BLOODSTRIKE_SPELL_ID);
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
    // Research 18 chunk 18.5 (review L4): eqStartClass only when the column is there (EQStartClassColumnPresent); without it, 0 (today's lookup)
    QueryResult queryResult = CharacterDatabase.Query("SELECT startOption, eqRace, eqStartChoice, eqStartSecondClass, eqHairStyle, eqHairColor, eqFacialHair, eqEyeColor{} FROM mod_everquest_character_settings WHERE guid = {}",
        EQStartClassColumnPresent == true ? ", eqStartClass" : "", player->GetGUID().GetCounter());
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
    if (EQStartClassColumnPresent == true)
        loadedState.EQStartClass = fields[8].Get<uint8>();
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
        uint32 formSpellID = GetEQIdentityGender(player) == GENDER_MALE ? guiseSpell.MaleFormSpellID : guiseSpell.FemaleFormSpellID;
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

uint8 EverQuestMod::GetEQIdentityGender(Player* player) const
{
    return player->GetIdentityGender(MW_WORLD_NORRATH);
}

// The start from the EverQuest character creation page, the town picked when the character was created, or the normal one.  Research 18 chunk 18.5:
// the page's start is keyed by the EQ class stored at a creation with the core create block (eqStartClass), else (0, every older character) by the class
// byte's class map base class.  The two fallbacks below still go by the class byte (a stand-in for an EverQuest Primary): they only serve a character
// with no EQ race from the page, which a creation with the block never is
const EverQuestPlayerCreateInfo& EverQuestMod::GetPlayerCreateInfoForPlayer(Player* player)
{
    uint8 raceID = player->getRace(true);
    uint8 classID = player->getClass();
    EverQuestPlayerCreateInfo const* eqRaceStart = FindEQRaceStartForPlayer(player);
    if (eqRaceStart != nullptr)
        return *eqRaceStart;
    auto startOptionItr = PlayerCreateInfoStartOptionsByKey.find(GetPlayerCreateInfoStartOptionKey(raceID, classID, GetPlayerStartOption(player)));
    if (startOptionItr != PlayerCreateInfoStartOptionsByKey.end())
        return startOptionItr->second;
    return GetPlayerCreateInfo(raceID, classID);
}

// The EverQuest page's start row of the character (eqRace, its start class, eqStartChoice): eqStartClass when stored, else the class byte's class map
// base class.  Null for a character with no EQ race from the page, or one whose row is not in this world database
EverQuestPlayerCreateInfo const* EverQuestMod::FindEQRaceStartForPlayer(Player* player)
{
    EverQuestPlayerStartOptionState originState = GetPlayerOriginState(player);
    if (originState.EQRaceID == 0)
        return nullptr;
    uint8 startEQClassID = originState.EQStartClass != EQ_EQCLASS_NONE ? originState.EQStartClass : GetClassMapForWOWClassID(player->getClass()).EQClassIDBase;
    auto eqRaceStartItr = EQRaceStartsByKey.find(GetEQRaceStartKey(originState.EQRaceID, startEQClassID, originState.EQStartChoice));
    if (eqRaceStartItr == EQRaceStartsByKey.end())
        return nullptr;
    return &eqRaceStartItr->second;
}

// MW-DEV T1352 (Nathan, 2026-12-23: after the go-live's Full reset a character starts at the start of its creation picks).  Two steps, because a character
// keeps its old class and alignment for the first seconds after the login and combat holds the new ones back (Player::_UpdateServicePickLanding): in a town
// that hates the old class its guards would fight it there without end.
//   1. The go-live's SQL file (data/sql/mw_golive/T1352_start_places) saves every Norrath character in the East Commonlands tunnel, where nothing attacks
//      any class, and keeps whom it moved in mw_full_reset_old_place
//   2. Here: whoever is on that list goes on to its picked start once the picks have landed, unless something near it would attack
// Each character is struck off the list (moved_at 1; its old place stays for the record) once it was sent on, stays for good, or left the zone or logged in
// elsewhere, so this never happens to anyone later.  Logged out before that, it goes on at its next login.  Anything that doesn't fit leaves the character
// in the tunnel.  The start rows are only read after the startup; the list is under RuntimeStateMutex; the rest is on the player's map thread
// T1382 (the same words of Nathan): the file saves the characters of Azeroth in Stormwind or Orgrimmar, and they go on the same way, to the Azeroth start of
// the race they picked (the World of Warcraft start of the EverQuest page, which every race and class byte has; a Death Knight's is its race's, never Acherus).
// Midgard's stay where the file put them, a new character's own place there
#define EQ_PLAYER_CUSTOMDATA_FULLRESETARRIVAL       "EQFullResetArrival"
static constexpr uint32 EQ_FULL_RESET_ARRIVAL_MAP_ID = 774;             // East Commonlands
static constexpr float EQ_FULL_RESET_CAPITAL_RADIUS = 500.0f;           // Around the file's place in a capital, its graveyards included: whoever is farther away left by itself
static constexpr uint32 EQ_FULL_RESET_ARRIVAL_DELAY_IN_MS = 3000;       // After the landing: the client gets its new spells and bars first
static constexpr uint32 EQ_FULL_RESET_ARRIVAL_TOLD_IN_MS = 5000;        // From the chat line to the journey
static constexpr uint32 EQ_FULL_RESET_ARRIVAL_LIMIT_IN_MS = 300000;     // After the landing: dead or fighting for longer than this, it stays
static constexpr float EQ_RACE_START_NEIGHBOR_RADIUS = 60.0f;
static constexpr uint8 EQ_RACE_START_NEIGHBOR_LEVEL_MIN = 6;
static constexpr float EQ_CREATE_START_REACH_HEIGHT = 7.0f;             // T1383: the core's CREATURE_Z_ATTACK_RANGE (3) and both bodies' combat reach (1.5 and up to 2.7)
static constexpr uint32 EQ_CREATE_START_IGNORED_FACTION_ID = 1223;      // T1383: in reach of a start only a level 10 beggar behind the walls of North Qeynos has it
static constexpr uint32 EQ_CREATE_START_TUNNEL_ZONE_ID = 5124;          // T1383: one of the eight places of T1352_start_places.characters.sql, on EQ_FULL_RESET_ARRIVAL_MAP_ID
static constexpr float EQ_CREATE_START_TUNNEL_X = -350.0f;
static constexpr float EQ_CREATE_START_TUNNEL_Y = 247.0f;
static constexpr float EQ_CREATE_START_TUNNEL_Z = 0.6f;
static constexpr float EQ_CREATE_START_TUNNEL_ORIENTATION = 3.46f;

struct EverQuestFullResetArrivalState : public DataMap::Base
{
    uint32 MSSinceLanded = 0;
    uint32 GoesAtMS = 0;                                                // Told where it goes; 0 not yet
};

// Where the go-live's file puts the characters of Azeroth, by faction
struct EverQuestFullResetCapital
{
    uint32 MapID;
    float PositionX;
    float PositionY;
    char const* Name;
};
static constexpr EverQuestFullResetCapital EQFullResetCapitals[] = { { 0, -8867.68f, 673.373f, "Stormwind" }, { 1, 1633.33f, -4439.11f, "Orgrimmar" } };

static EverQuestFullResetCapital const* FindFullResetCapitalForMapID(uint32 mapID)
{
    for (EverQuestFullResetCapital const& capital : EQFullResetCapitals)
        if (capital.MapID == mapID)
            return &capital;
    return nullptr;
}

static bool IsInFullResetCapital(Player* player, EverQuestFullResetCapital const& capital)
{
    return player->GetExactDist2d(capital.PositionX, capital.PositionY) <= EQ_FULL_RESET_CAPITAL_RADIUS;
}

// Startup only (OnStartup): the Norrath and Azeroth characters the go-live moved and that have not gone on yet.  A database the file never ran on has no such table
void EverQuestMod::LoadFullResetArrivals()
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    FullResetArrivalGUIDs.clear();
    if (!CharacterDatabase.Query("SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'mw_full_reset_old_place'"))
        return;
    QueryResult queryResult = CharacterDatabase.Query("SELECT `guid` FROM `mw_full_reset_old_place` WHERE `moved_at` > 1 AND `map` <= {}", ConfigSystemMapDBCIDMax);
    if (queryResult)
    {
        do
            FullResetArrivalGUIDs.insert(queryResult->Fetch()[0].Get<uint32>());
        while (queryResult->NextRow());
    }
    LOG_INFO("module.EverQuest", "EverQuestMod: {} characters are still to go on from the go-live's place to the start they pick", FullResetArrivalGUIDs.size());
}

// Startup only (OnStartup), once the creatures are loaded: the faction templates of every creature that is always above level 5 and spawns within 60 yards of a start and
// can attack by itself.  Who of them attacks is asked of the character itself, since earned standing outlives a Full reset
void EverQuestMod::BuildEQRaceStartNeighbors()
{
    std::unordered_map<uint32, std::vector<EverQuestPlayerCreateInfo*>> startsByMapID;
    for (auto& eqRaceStartPair : EQRaceStartsByKey)
    {
        eqRaceStartPair.second.NearbyFactionTemplateIDs.clear();
        eqRaceStartPair.second.ReachingFactionTemplateIDs.clear();
        startsByMapID[eqRaceStartPair.second.MapID].push_back(&eqRaceStartPair.second);
    }
    for (auto& startOptionPair : PlayerCreateInfoStartOptionsByKey)
    {
        if (startOptionPair.second.StartOption != EQ_START_OPTION_WOW)
            continue;
        startOptionPair.second.NearbyFactionTemplateIDs.clear();
        startsByMapID[startOptionPair.second.MapID].push_back(&startOptionPair.second);
    }
    for (auto const& creatureDataPair : sObjectMgr->GetAllCreatureData())
    {
        CreatureData const& creatureData = creatureDataPair.second;
        auto startsItr = startsByMapID.find(creatureData.mapid);
        if (startsItr == startsByMapID.end())
            continue;
        for (uint32 creatureTemplateID : { creatureData.id, creatureData.id2, creatureData.id3 })
        {
            CreatureTemplate const* creatureTemplate = creatureTemplateID != 0 ? sObjectMgr->GetCreatureTemplate(creatureTemplateID) : nullptr;
            if (creatureTemplate == nullptr || creatureTemplate->minlevel < EQ_RACE_START_NEIGHBOR_LEVEL_MIN)
                continue;
            if ((creatureTemplate->flags_extra & (CREATURE_FLAG_EXTRA_CIVILIAN | CREATURE_FLAG_EXTRA_TRIGGER)) != 0)
                continue;
            // T1383: how far it attacks a level 1 character, as Creature::GetAggroRange has it (Lane CoH's rule); 0 when it can't or is left out
            float reach = 0.0f;
            FactionTemplateEntry const* factionTemplateEntry = sFactionTemplateStore.LookupEntry(creatureTemplate->faction);
            if ((creatureTemplate->unit_flags & (UNIT_FLAG_NON_ATTACKABLE | UNIT_FLAG_IMMUNE_TO_PC)) == 0 && creatureTemplate->detection_range >= 1.0f
                && factionTemplateEntry != nullptr && factionTemplateEntry->faction != EQ_CREATE_START_IGNORED_FACTION_ID)
                reach = std::clamp(creatureTemplate->detection_range + float(std::min<int32>(int32(creatureTemplate->minlevel) - 1, 25)), 5.0f, 45.0f);
            for (EverQuestPlayerCreateInfo* eqRaceStart : startsItr->second)
            {
                float offsetX = creatureData.posX - eqRaceStart->PositionX;
                float offsetY = creatureData.posY - eqRaceStart->PositionY;
                float offsetZ = creatureData.posZ - eqRaceStart->PositionZ;
                if (offsetX * offsetX + offsetY * offsetY + offsetZ * offsetZ > EQ_RACE_START_NEIGHBOR_RADIUS * EQ_RACE_START_NEIGHBOR_RADIUS)
                    continue;
                std::vector<uint32>& factionTemplateIDs = eqRaceStart->NearbyFactionTemplateIDs;
                if (std::find(factionTemplateIDs.begin(), factionTemplateIDs.end(), creatureTemplate->faction) == factionTemplateIDs.end())
                    factionTemplateIDs.push_back(creatureTemplate->faction);
                if (std::fabs(offsetZ) > EQ_CREATE_START_REACH_HEIGHT || offsetX * offsetX + offsetY * offsetY + offsetZ * offsetZ > reach * reach)
                    continue;
                std::vector<uint32>& reachingFactionTemplateIDs = eqRaceStart->ReachingFactionTemplateIDs;
                if (std::find(reachingFactionTemplateIDs.begin(), reachingFactionTemplateIDs.end(), creatureTemplate->faction) == reachingFactionTemplateIDs.end())
                    reachingFactionTemplateIDs.push_back(creatureTemplate->faction);
            }
        }
    }
}

void EverQuestMod::NoteFullResetArrivalAtLogin(Player* player)
{
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (FullResetArrivalGUIDs.count(player->GetGUID().GetCounter()) == 0)
            return;
    }
    EverQuestFullResetCapital const* capital = FindFullResetCapitalForMapID(player->GetMapId());
    bool isAtArrivalPlace = capital != nullptr ? IsInFullResetCapital(player, *capital) : player->GetMapId() == EQ_FULL_RESET_ARRIVAL_MAP_ID;
    if (ConfigMapRacialStartAfterFullReset == false || isAtArrivalPlace == false)
    {
        EndFullResetArrival(player, ConfigMapRacialStartAfterFullReset == false ? "the step is off" : "logged in elsewhere");
        return;
    }
    player->CustomData.GetDefault<EverQuestFullResetArrivalState>(EQ_PLAYER_CUSTOMDATA_FULLRESETARRIVAL);
}

// Struck off the list first, whatever comes next, so nothing here is ever done twice
void EverQuestMod::EndFullResetArrival(Player* player, std::string const& outcome)
{
    uint32 lowGuid = player->GetGUID().GetCounter();
    player->CustomData.Erase(EQ_PLAYER_CUSTOMDATA_FULLRESETARRIVAL);
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        FullResetArrivalGUIDs.erase(lowGuid);
    }
    CharacterDatabase.Execute("UPDATE `mw_full_reset_old_place` SET `moved_at` = 1 WHERE `guid` = {}", lowGuid);
    LOG_INFO("module.EverQuest", "EverQuestMod Full reset arrival of character {} on map {}: {}", lowGuid, player->GetMapId(), outcome);
}

void EverQuestMod::EndFullResetArrivalOnMapChange(Player* player)
{
    if (player->CustomData.Get<EverQuestFullResetArrivalState>(EQ_PLAYER_CUSTOMDATA_FULLRESETARRIVAL) != nullptr)
        EndFullResetArrival(player, "left the zone by itself");
}

void EverQuestMod::UpdateFullResetArrivalForPlayer(Player* player, uint32 diffInMS)
{
    EverQuestFullResetCapital const* capital = FindFullResetCapitalForMapID(player->GetMapId());
    if (capital == nullptr && player->GetMapId() != EQ_FULL_RESET_ARRIVAL_MAP_ID)
        return;
    EverQuestFullResetArrivalState* arrivalState = player->CustomData.Get<EverQuestFullResetArrivalState>(EQ_PLAYER_CUSTOMDATA_FULLRESETARRIVAL);
    if (arrivalState == nullptr || player->HasPendingServicePicks() == true || player->IsClassSwitchPending() == true || player->IsBeingTeleported() == true)
        return;
    arrivalState->MSSinceLanded += diffInMS;
    if (arrivalState->MSSinceLanded < EQ_FULL_RESET_ARRIVAL_DELAY_IN_MS || arrivalState->MSSinceLanded < arrivalState->GoesAtMS)
        return;
    if (player->IsAlive() == false || player->IsInCombat() == true || player->IsInFlight() == true)
    {
        if (arrivalState->MSSinceLanded >= EQ_FULL_RESET_ARRIVAL_LIMIT_IN_MS)
            EndFullResetArrival(player, "stays, dead or in combat for too long");
        return;
    }
    // Azeroth's maps are whole continents, so a flight or a Hearthstone within one is no map change
    if (capital != nullptr && IsInFullResetCapital(player, *capital) == false)
    {
        EndFullResetArrival(player, "left the capital by itself");
        return;
    }

    EverQuestPlayerCreateInfo const* raceStart = nullptr;
    std::string pickText;
    if (capital != nullptr)
    {
        // In Azeroth: the start of the picked Warcraft race, whatever classes are in use
        pickText = Acore::StringFormat("race {}, class byte {}", uint32(player->getRace(true)), uint32(player->getClass()));
        auto wowStartItr = PlayerCreateInfoStartOptionsByKey.find(GetPlayerCreateInfoStartOptionKey(player->getRace(true), player->getClass(), EQ_START_OPTION_WOW));
        if (wowStartItr != PlayerCreateInfoStartOptionsByKey.end() && IsMapRestrictedForPlayers(wowStartItr->second.MapID) == false)
            raceStart = &wowStartItr->second;
    }
    else
    {
        // The picked EverQuest class must be in use: a character with none picked keeps the race and start of an earlier time in its settings
        EverQuestPlayerStartOptionState originState = GetPlayerOriginState(player);
        pickText = Acore::StringFormat("EQ race {}, class {}, choice {}", uint32(originState.EQRaceID), uint32(originState.EQStartClass), uint32(originState.EQStartChoice));
        MWClassId pickedClass(MW_WORLD_NORRATH, originState.EQStartClass);
        if (originState.EQStartClass == EQ_EQCLASS_NONE || (player->GetPrimaryClass().cls != pickedClass && player->GetSecondaryClass().cls != pickedClass))
        {
            EndFullResetArrival(player, "stays, the EverQuest class is not in use: " + pickText);
            return;
        }
        raceStart = FindEQRaceStartForPlayer(player);
    }
    AreaTableEntry const* areaEntry = raceStart != nullptr ? sAreaTableStore.LookupEntry(raceStart->ZoneID) : nullptr;
    if (areaEntry == nullptr || IsMapIDAnEverQuestMap(raceStart->MapID) != (capital == nullptr))
    {
        EndFullResetArrival(player, "stays, no start for " + pickText);
        return;
    }
    // Who would attack is asked of the spawn data, not of the town's map, which may not be loaded, and with the character's own standing
    for (uint32 factionTemplateID : raceStart->NearbyFactionTemplateIDs)
    {
        if (player->GetFactionReactionTo(sFactionTemplateStore.LookupEntry(factionTemplateID), player) > REP_HOSTILE)
            continue;
        ChatHandler(player->GetSession()).PSendSysMessage("{} isn't safe for you, so you start in {}.", areaEntry->area_name[LOCALE_enUS],
            capital != nullptr ? capital->Name : "the East Commonlands");
        EndFullResetArrival(player, Acore::StringFormat("stays, faction template {} would attack it at the start on map {} of {}", factionTemplateID, raceStart->MapID, pickText));
        return;
    }
    if (arrivalState->GoesAtMS == 0)
    {
        arrivalState->GoesAtMS = arrivalState->MSSinceLanded + EQ_FULL_RESET_ARRIVAL_TOLD_IN_MS;
        ChatHandler(player->GetSession()).PSendSysMessage("You will be taken to {} in a few seconds.", areaEntry->area_name[LOCALE_enUS]);
        return;
    }
    EndFullResetArrival(player, Acore::StringFormat("goes on to the start on map {} of {}", raceStart->MapID, pickText));
    if (player->TeleportTo(raceStart->MapID, raceStart->PositionX, raceStart->PositionY, raceStart->PositionZ, raceStart->Orientation) == false)
        LOG_WARN("module.EverQuest", "EverQuestMod Full reset arrival of character {}: the teleport to map {} was refused, it stays", player->GetGUID().GetCounter(), raceStart->MapID);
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
    ValidatePlayerCreateLook(createData.EQRaceID, GetEQIdentityGender(player), createData);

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
        unordered_map<ObjectGuid, EverQuestPlayerControllerData>::iterator controllerDataIt = ActivePlayerClassControllerDataByGUID.find(guid);
        if (controllerDataIt != ActivePlayerClassControllerDataByGUID.end())
        {
            NoteControllerMentorshipRoleChange(controllerDataIt->second.MentorshipRole, EQ_MENTORSHIP_ROLE_NONE);   // T799
            ActivePlayerClassControllerDataByGUID.erase(controllerDataIt);
        }
    }
    CharacterCacheEntry const* characterEntry = sCharacterCache->GetCharacterCacheByGuid(guid);
    if (characterEntry == nullptr)
        return;
    const EverQuestClassMap classMap = GetClassMapForWOWClassID(characterEntry->Class);
    uint32 lowGuid = guid.GetCounter();
    // Research 18 chunk 18.5 (review L1): the start goes by the class byte's class map base class, as the client's change page lists its towns, also for a
    // character with a stored start class (eqStartClass); a change clears that below.  Research 18 chunk 18.27 moves both sides to world 5's class
    auto eqRaceStartItr = EQRaceStartsByKey.find(GetEQRaceStartKey(createData.EQRaceID, classMap.EQClassIDBase, createData.StartChoice));
    if (eqRaceStartItr == EQRaceStartsByKey.end())
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::HandleCharacterFactionOrRaceChange got EQ race {}, start choice {}, which isn't a start for character {}'s EQ class {}", createData.EQRaceID, createData.StartChoice, lowGuid, classMap.EQClassIDBase);
        return;
    }
    // Research 18 chunk 18.5 (review L3): the look is checked against the EverQuest identity's gender (world 5's), as every in-world reader does
    ValidatePlayerCreateLook(createData.EQRaceID, GetEQIdentityGenderForCharacter(lowGuid, characterEntry->Sex), createData);

    // A guise still worn shows over the EverQuest identity, so the old race's comes off.  The character keeps the spell, and any other race's guise it wears.
    // Research 18 chunk 18.5: also the stored start class, when the column is there (EQStartClassColumnPresent)
    uint32 oldEQRaceID = 0;
    uint8 storedEQStartClass = EQ_EQCLASS_NONE;
    QueryResult queryResult = CharacterDatabase.Query("SELECT eqRace, issuedIllusionItemId{} FROM mod_everquest_character_settings WHERE guid = {}",
        EQStartClassColumnPresent == true ? ", eqStartClass" : "", lowGuid);
    if (queryResult)
    {
        oldEQRaceID = queryResult->Fetch()[0].Get<uint16>();
        if (oldEQRaceID == 0) // A character from before the EverQuest page goes by the guise it was given
            oldEQRaceID = GetEQRaceIDForGuiseItem(queryResult->Fetch()[1].Get<uint32>());
        if (EQStartClassColumnPresent == true)
            storedEQStartClass = queryResult->Fetch()[2].Get<uint8>();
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

    // Research 18 chunk 18.5 (review L1): the new start choice is one of the class byte's towns, so a stored start class would key it to another class's
    // town.  It goes back to 0 (the class byte's class map base, as every older character) until research 18 chunk 18.27
    if (storedEQStartClass != EQ_EQCLASS_NONE)
    {
        CharacterDatabase.DirectExecute("UPDATE `mod_everquest_character_settings` SET `eqStartClass` = 0 WHERE `guid` = {}", lowGuid);
        LOG_INFO("module.EverQuest", "EverQuestMod character {}: race or faction change to EQ race {}, start {} of EQ class {} (the class byte's); its start class {} goes back to 0",
            lowGuid, createData.EQRaceID, createData.StartChoice, classMap.EQClassIDBase, storedEQStartClass);
    }
}

// Research 18 chunk 18.5 (review L3): world 5's identity gender of a character that is not in the world (the race change), as Player::GetIdentityGender
// answers it in the world: the identity row's gender, else the native gender.  The world thread, from the character screen
uint8 EverQuestMod::GetEQIdentityGenderForCharacter(uint32 lowGuid, uint8 nativeGender)
{
    QueryResult queryResult = CharacterDatabase.Query("SELECT gender FROM mw_character_identity WHERE guid = {} AND world = {}", lowGuid, uint32(MW_WORLD_NORRATH));
    if (!queryResult)
        return nativeGender;
    return queryResult->Fetch()[0].Get<uint8>();
}

// MW-DEV 18.27a (PLAN-1827a 2.2 step 5): the guise spells (each guise item's EQ spell and its two form spells) of eqRaceID's guise items, or with
// everyRaceBut of every other race's guise items, in EQRaceIDsByGuiseItemID's order, duplicates kept.  Split out of DeleteRacialGuiseAurasForCharacter
// so the Full reset, which cannot know the old race without a read, can take every race's but the new one's.  Startup data only
void EverQuestMod::CollectRacialGuiseSpellIDs(uint32 eqRaceID, bool everyRaceBut, std::vector<uint32>& spellIDsOut)
{
    for (auto const& guiseItemPair : EQRaceIDsByGuiseItemID)
    {
        if ((guiseItemPair.second == eqRaceID) == everyRaceBut)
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
                spellIDsOut.push_back(spellID);
            }
        }
    }
}

// The saved auras of a race's guise, for a character that isn't in the world
void EverQuestMod::DeleteRacialGuiseAurasForCharacter(uint32 lowGuid, uint32 eqRaceID)
{
    std::vector<uint32> spellIDs;
    CollectRacialGuiseSpellIDs(eqRaceID, false, spellIDs);
    std::string spellList;
    for (uint32 spellID : spellIDs)
    {
        if (spellList.empty() == false)
            spellList += ',';
        spellList += std::to_string(spellID);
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
        unordered_map<ObjectGuid, EverQuestPlayerControllerData>::iterator controllerDataIt = ActivePlayerClassControllerDataByGUID.find(guid);
        if (controllerDataIt != ActivePlayerClassControllerDataByGUID.end())
        {
            NoteControllerMentorshipRoleChange(controllerDataIt->second.MentorshipRole, EQ_MENTORSHIP_ROLE_NONE);   // T799
            ActivePlayerClassControllerDataByGUID.erase(controllerDataIt);
        }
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

// 18.15c-L: the character list's rows for OnPlayerCharEnumLooks, which the core runs right after OnPlayerCharEnum in the same MWCharEnum::AppendBlock on
// the same thread.  Filled by AddCharacterOriginsToEnumPacket (one read for both), emptied at its start and once the looks are written.  A list sent
// without the frame (CharacterHandler) fills it with no looks call after it; the next list's origins empty it first
static thread_local std::unordered_map<uint32, EverQuestEnumLookRow> EnumLookRowsByGuid;

void EverQuestMod::ClearCharacterEnumLookRows()
{
    EnumLookRowsByGuid.clear();
}

// The character screen needs each character's EQ race and look for the race and faction change pages.  One block per character, in the packet's order.
// 18.15c-L: the same read brings what the Norrath look needs (characters' gender, playerFlags, equipmentCache, race and class, and world 5's identity
// gender), kept in EnumLookRowsByGuid; the block itself is unchanged
void EverQuestMod::AddCharacterOriginsToEnumPacket(std::vector<ObjectGuid> const& guids, WorldPacket& data)
{
    EnumLookRowsByGuid.clear();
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
    QueryResult queryResult = CharacterDatabase.Query("SELECT s.guid, s.eqRace, s.eqStartChoice, s.illusionFaceId, s.eqHairStyle, s.eqHairColor, s.eqFacialHair, s.issuedIllusionItemId, s.currentSecondaryClass, s.eqEyeColor, "
        "c.gender, c.playerFlags, c.equipmentCache, i.gender, c.race, c.class, s.startOption FROM mod_everquest_character_settings s LEFT JOIN characters c ON c.guid = s.guid "
        "LEFT JOIN mw_character_identity i ON i.guid = s.guid AND i.world = {} WHERE s.guid IN ({})", uint32(MW_WORLD_NORRATH), guidList);
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint32 eqRaceID = fields[1].Get<uint16>();
            if (eqRaceID == 0) // A character from before the EverQuest page goes by the guise it was given
                eqRaceID = GetEQRaceIDForGuiseItem(fields[7].Get<uint32>());
            originsByGuid[fields[0].Get<uint32>()] = { uint8(eqRaceID), fields[2].Get<uint8>(), uint8(std::clamp(fields[3].Get<int32>(), 0, 255)), fields[4].Get<uint8>(), fields[5].Get<uint8>(), fields[6].Get<uint8>(), fields[8].Get<uint8>(), fields[9].Get<uint8>() };

            // 18.15c-L: the look's row (a settings row with no characters row has no look)
            if (fields[10].IsNull() == true)
                continue;
            EverQuestEnumLookRow& lookRow = EnumLookRowsByGuid[fields[0].Get<uint32>()];
            lookRow.EQRaceID = fields[1].Get<uint16>();
            lookRow.FaceID = uint32(std::max(0, fields[3].Get<int32>()));    // As the world loads it (GetOrLoadActivePlayerClassControllerData)
            lookRow.HairStyle = fields[4].Get<uint8>();
            lookRow.HairColor = fields[5].Get<uint8>();
            lookRow.FacialHair = fields[6].Get<uint8>();
            lookRow.EyeColor = fields[9].Get<uint8>();
            lookRow.Gender = fields[13].IsNull() == true ? fields[10].Get<uint8>() : fields[13].Get<uint8>();
            lookRow.PlayerFlags = fields[11].Get<uint32>();
            lookRow.EquipmentCache = fields[12].IsNull() == true ? std::string() : fields[12].Get<std::string>();
            lookRow.Race = fields[14].Get<uint8>();
            lookRow.Class = fields[15].Get<uint8>();
            lookRow.StartOption = fields[16].Get<uint8>();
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

// 18.15c-L: OnPlayerCharEnumLooks for world 5.  A look for each listed character with a row from the origins read and an EverQuest identity race with a
// character model (BuildCharacterEnumLook); none for the rest (a character with no EverQuest data shows stock).  Empties the rows on every path
void EverQuestMod::AddCharacterLooksToEnum(std::vector<ObjectGuid> const& guids, std::unordered_map<uint32, std::map<uint8, std::vector<uint8>>>& looks)
{
    if (IsEnabled == true && EQRaceStartsByKey.empty() == false && EnumLookRowsByGuid.empty() == false)
    {
        for (ObjectGuid const& guid : guids)
        {
            uint32 const lowGuid = guid.GetCounter();
            auto rowItr = EnumLookRowsByGuid.find(lowGuid);
            if (rowItr == EnumLookRowsByGuid.end())
                continue;
            std::vector<uint8> look;
            if (BuildCharacterEnumLook(lowGuid, rowItr->second, look) == true)
                looks[lowGuid][MW_WORLD_NORRATH] = std::move(look);
        }
    }
    EnumLookRowsByGuid.clear();
}

// 18.15c-L: GetEQIdentityRaceIDForPlayer over the character list's row (no Player): eqRace, else the guise its WoW race and class are given (the create
// info's guise item, its EQ spell, the form spell for the identity gender, that form's EQ race), else the guise item's eqrace_start row.  0 for none
uint32 EverQuestMod::GetEQIdentityRaceIDForCharacter(EverQuestEnumLookRow const& row)
{
    if (row.EQRaceID != 0)
        return row.EQRaceID;
    if (HasCreatePlayerData(row.Race, row.Class) == false)
        return 0;
    // GetPlayerCreateInfoForPlayer with eqRace 0 (FindEQRaceStartForPlayer has no row then): the start option's create info, else the race and class's
    uint8 const startOption = PlayerCreateInfoStartOptionsByKey.empty() == true ? 0 : row.StartOption;
    EverQuestPlayerCreateInfo const* createInfo = &GetPlayerCreateInfo(row.Race, row.Class);
    auto startOptionItr = PlayerCreateInfoStartOptionsByKey.find(GetPlayerCreateInfoStartOptionKey(row.Race, row.Class, startOption));
    if (startOptionItr != PlayerCreateInfoStartOptionsByKey.end())
        createInfo = &startOptionItr->second;
    uint32 const guiseItemID = createInfo->IllusionItemID;
    ItemTemplate const* guiseItemTemplate = sObjectMgr->GetItemTemplate(guiseItemID);
    if (guiseItemTemplate == nullptr)
        return 0;
    for (uint8 spellIndex = 0; spellIndex < MAX_ITEM_PROTO_SPELLS; spellIndex++)
    {
        int32 guiseSpellID = guiseItemTemplate->Spells[spellIndex].SpellId;
        if (guiseSpellID <= 0 || IsSpellAnEQSpell(uint32(guiseSpellID)) == false)
            continue;
        EverQuestSpell const& guiseSpell = GetSpellDataForSpellID(uint32(guiseSpellID));
        uint32 formSpellID = row.Gender == GENDER_MALE ? guiseSpell.MaleFormSpellID : guiseSpell.FemaleFormSpellID;
        if (formSpellID == 0)
            continue;
        uint32 formEQRaceID = GetSpellDataForSpellID(formSpellID).IllusionFormEQRaceID;
        if (formEQRaceID == 0)
            continue;
        return formEQRaceID;
    }
    return GetEQRaceIDForGuiseItem(guiseItemID);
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

// ---------------------------------------------------------------------------------------------------------------------------------------------------
// Research 18 chunk 18.5: a creation with the core create block (MWDevNotes research\18-4-PLAN-Rev1.md B; scratch ROWS14-15-PLAN.md 1)
// ---------------------------------------------------------------------------------------------------------------------------------------------------

// EQ_FACTION_ALIGNMENT_* (the converter's CreatureFactionAlignmentType: None 0, Neutral 1, Good 2, Evil 3, the start rows' alignment column) to
// MWClassAlignment (Good 1, Neutral 2, Evil 3).  None reads as Neutral, as the glue reads it
uint8 EverQuestMod::GetMWAlignmentForEQAlignment(uint8 eqAlignment) const
{
    switch (eqAlignment)
    {
        case EQ_FACTION_ALIGNMENT_GOOD: return MW_ALIGNMENT_GOOD;
        case EQ_FACTION_ALIGNMENT_EVIL: return MW_ALIGNMENT_EVIL;
        default: return MW_ALIGNMENT_NEUTRAL;
    }
}

// The hook CanCreateCharacterWithSections: the world thread (the creation's query callback), startup data only, no lock.  World 5 not in the block
// (not offered, so the core dropped it): nothing to check.  The EQ bytes after the block give the race, the start choice and the look; their Secondary
// byte is not read (world 5's class is the block's).  The look is not checked here: AppendCreateBlockRows zeroes a bad one, as the old page's creation
// does.  Reasons avoid the error gate's words.  MW-DEV 18.27a (PLAN-1827a 2.1): it takes the block and the EQ bytes rather than the creation's info, so
// the character service's Full reset (CanMWCharacterService) checks by the same rule; subject names the character in the one log line (creation:
// "character creation <name>", as before; the Full reset has no name, so "character <guid> Full reset")
bool EverQuestMod::ValidateCreateBlockForEQ(MWCreateBlock const& block, std::vector<uint8> const& modData, std::string const& subject, std::string& reason)
{
    MWCreateClass const* eqClass = block.GetClass(MW_WORLD_NORRATH);
    if (eqClass == nullptr)
        return true;
    // Review L4: AppendCreateBlockRows writes eqStartClass in the creation's transaction, which a missing column would take down whole
    if (EQStartClassColumnPresent == false)
    {
        reason = "mod_everquest_character_settings has no eqStartClass column yet";
        return false;
    }
    if (EQRaceStartsByKey.empty() == true)
    {
        // No EverQuest page in this world database (mod_everquest_eqrace_start is empty): the client sends no EQ bytes, and the class start is the core's
        LOG_INFO("module.EverQuest", "EverQuestMod {}: no EverQuest page starts are loaded, so its EverQuest choices are not checked", subject);
        return true;
    }
    EverQuestPlayerCreateData createData;
    if (ReadPlayerCreateData(modData, createData) == false)
    {
        reason = "no EverQuest choices beside the block";
        return false;
    }
    uint8 startChoice = createData.StartChoice & ~EQ_START_CHOICE_WOW_FLAG;
    auto eqRaceStartItr = EQRaceStartsByKey.find(GetEQRaceStartKey(createData.EQRaceID, uint8(eqClass->classId), startChoice));
    if (eqClass->classId > EQ_EQCLASS_HIGHEST_ID || eqRaceStartItr == EQRaceStartsByKey.end())
    {
        reason = Acore::StringFormat("EverQuest race {} has no start {} for class {}", uint32(createData.EQRaceID), uint32(startChoice), eqClass->classId);
        return false;
    }

    // The race for the alignment (D547, D609).  No table: no check.  A race with no row: open to every alignment
    if (EQRaceAlignmentTableLoaded == false)
        return true;
    auto raceAlignmentItr = EQRaceAlignmentsByRace.find(createData.EQRaceID);
    if (raceAlignmentItr == EQRaceAlignmentsByRace.end())
        return true;
    uint8 alignment = block.alignment;
    if (alignment >= MAX_MW_ALIGNMENTS || raceAlignmentItr->second.AllowedByMWAlignment[alignment] == false)
    {
        reason = Acore::StringFormat("EverQuest race {} is closed to alignment {}", uint32(createData.EQRaceID), uint32(alignment));
        return false;
    }
    // Towns by alignment (Erudite): a Good or Evil character starts only at a town of its own alignment; a Neutral one at any
    if (raceAlignmentItr->second.TownsByAlignment == true && alignment != MW_ALIGNMENT_NEUTRAL
        && GetMWAlignmentForEQAlignment(eqRaceStartItr->second.Alignment) != alignment)
    {
        reason = Acore::StringFormat("EverQuest race {}'s start {} is closed to alignment {}", uint32(createData.EQRaceID), uint32(startChoice), uint32(alignment));
        return false;
    }
    return true;
}

// MW-DEV 18.27 piece 2: the hook CanMWCharacterServiceWithState for a Race change.  Its pages start from what is stored, and a stored race can be one that
// can't be picked today; keeping it changes nothing, so it is no reason to refuse.  The world thread, memory and the state read only.  The state answer and
// this read the same row, so neither moves the result on (one row, Fetch only).  The start is compared without the World of Warcraft flag, which create's rule
// does not check either: it is never stored, and here it only decides whether a character never bound in Norrath is bound at the start (step 4 below)
bool EverQuestMod::ValidateRaceChangeForEQ(MWCharacterServiceStateHolder const& holder, ObjectGuid guid, CharacterCreateInfo const& info, std::string& reason)
{
    std::string const subject = Acore::StringFormat("character {} Race change", guid.GetCounter());
    EverQuestPlayerCreateData createData;
    PreparedQueryResult result = holder.GetModuleResult(MW_WORLD_NORRATH, EQ_STATE_SECTION_ID);
    if (result && info.GetMWCreate().GetClass(MW_WORLD_NORRATH) != nullptr && EQStartClassColumnPresent == true && ReadPlayerCreateData(info.GetModData(), createData) == true)
    {
        Field* fields = result->Fetch();
        bool isFromGuise = false;
        uint32 const storedRaceID = GetStoredEQRaceID(holder, fields, isFromGuise);
        uint8 const storedStart = fields[1].Get<uint8>() & ~EQ_START_CHOICE_WOW_FLAG;
        if (storedRaceID != 0 && storedRaceID == createData.EQRaceID && storedStart == (createData.StartChoice & ~EQ_START_CHOICE_WOW_FLAG))
        {
            LOG_INFO("module.EverQuest", "EverQuestMod {}: the stored EQ race {} and start {} are kept, so they are not checked", subject, storedRaceID, uint32(storedStart));
            return true;
        }
    }
    return ValidateCreateBlockForEQ(info.GetMWCreate(), info.GetModData(), subject, reason);
}

// The hook OnPlayerCreateSave: the world thread, right after the new character's SaveToDB, before the creation's transaction commits (which precedes
// CHAR_CREATE_SUCCESS, so the character list the client asks for next reads these rows; no DirectExecute is needed).  newChar is not in the world: everything
// comes from the block and the EQ bytes, never the class byte (an EverQuest Primary's stand-in) and no cached or loaded state.  The settings row holds the
// Secondary as GetCurrentSecondEQClassForPlayer will read it from the record (world 5's class when it is the Secondary), so the first login's sync logs no
// difference.  Position (T1385, the owner 2026-12-23; before, only an EverQuest Primary got it): the Starting Zone picked on the EverQuest page, whichever
// class is the Primary, for characters and the Hearthstone's bind: the EQ start row, or with the World of Warcraft flag the Azeroth start of the Warcraft
// race and class byte, as SetEQRaceStartForNewPlayer does for a creation without the block.  The EverQuest bind is set at the first login, the EQ town (SetFirstBindHomeForPlayer)
void EverQuestMod::AppendCreateBlockRows(Player* player, CharacterDatabaseTransaction trans)
{
    MWCreateBlock const& block = player->GetMWCreateBlock();
    if (block.present == false)
        return;
    MWCreateClass const* eqClass = block.GetClass(MW_WORLD_NORRATH);
    if (eqClass == nullptr)
        return;
    uint32 guid = player->GetGUID().GetCounter();
    uint8 eqClassID = uint8(eqClass->classId);
    uint8 secondEQClassID = eqClass->slot == MW_CREATE_SLOT_SECONDARY ? eqClassID : uint8(EQ_EQCLASS_NONE);

    EverQuestPlayerCreateData createData;
    bool hasCreateData = ReadPlayerCreateData(player->GetCreateModData(), createData);
    uint8 startChoice = createData.StartChoice & ~EQ_START_CHOICE_WOW_FLAG;
    auto eqRaceStartItr = hasCreateData == true ? EQRaceStartsByKey.find(GetEQRaceStartKey(createData.EQRaceID, eqClassID, startChoice)) : EQRaceStartsByKey.end();
    if (eqRaceStartItr == EQRaceStartsByKey.end())
    {
        // Only with no EverQuest page starts loaded (ValidateCreateBlockForEQ passed it): the class columns alone, and the stock start.  Review L2: an
        // EverQuest Primary then has no Norrath start (OnPlayerCreate's old start is skipped under SET_AT_CREATE) and stays at world 0's stock start, and with
        // no EQ race its guise and start data go by the stand-in class byte.  Only a world database with no EverQuest zones (the converter fills the starts
        // whenever it has zones), so no fallback; the one line says so
        bool isEQPrimaryWithNoStart = eqClass->slot == MW_CREATE_SLOT_PRIMARY;
        trans->Append("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `eqStartClass`) VALUES ({0}, {1}, {1}, 0, {2}) "
            "ON DUPLICATE KEY UPDATE `currentSecondaryClass` = {1}, `nextSecondaryClass` = {1}, `eqStartClass` = {2}", guid, secondEQClassID, eqClassID);
        LOG_INFO("module.EverQuest", "EverQuestMod character {} ({}) created with EQ class {} and no EverQuest page start: the stock start{}", player->GetName(), guid, uint32(eqClassID),
            isEQPrimaryWithNoStart == true ? " (an EverQuest Primary with no Norrath start: no EverQuest zones in this world database)" : "");
        return;
    }
    EverQuestPlayerCreateInfo const& startInfo = eqRaceStartItr->second;
    ValidatePlayerCreateLook(createData.EQRaceID, GetEQIdentityGender(player), createData);

    trans->Append("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `startOption`, `illusionFaceId`, `eqRace`, `eqStartChoice`, `eqStartSecondClass`, `eqHairStyle`, `eqHairColor`, `eqFacialHair`, `eqEyeColor`, `eqStartClass`) "
        "VALUES ({0}, {1}, {1}, 0, {2}, {3}, {4}, {5}, 0, {6}, {7}, {8}, {9}, {10}) ON DUPLICATE KEY UPDATE `currentSecondaryClass` = {1}, `nextSecondaryClass` = {1}, `startOption` = {2}, `illusionFaceId` = {3}, "
        "`eqRace` = {4}, `eqStartChoice` = {5}, `eqStartSecondClass` = 0, `eqHairStyle` = {6}, `eqHairColor` = {7}, `eqFacialHair` = {8}, `eqEyeColor` = {9}, `eqStartClass` = {10}",
        guid, secondEQClassID, startInfo.StartOption, createData.Face, createData.EQRaceID, startChoice, createData.HairStyle, createData.HairColor, createData.FacialHair,
        createData.EyeColor, eqClassID);

    bool isWoWStart = (createData.StartChoice & EQ_START_CHOICE_WOW_FLAG) != 0;
    EverQuestPlayerCreateInfo newStart = GetNewCharacterStart(Acore::StringFormat("character {} ({})", player->GetName(), guid), player->getRace(true), player->getClass(), startInfo, isWoWStart);
    // After SaveToDB's INSERT in the same transaction
    AppendNewCharacterPlace(guid, newStart, trans);
    LOG_INFO("module.EverQuest", "EverQuestMod character {} ({}) created with EQ class {} (slot {}), EQ race {}, start {}{}: starts at map {} ({}, {}, {})", player->GetName(), guid,
        uint32(eqClassID), uint32(eqClass->slot), uint32(createData.EQRaceID), uint32(startChoice), isWoWStart == true ? " (World of Warcraft)" : "",
        newStart.MapID, newStart.PositionX, newStart.PositionY, newStart.PositionZ);
}

// The empty start is map 0 at 0, 0.  A single 0 says nothing: ten of the page's towns have an X of exactly 0
static bool IsStartSet(EverQuestPlayerCreateInfo const& start)
{
    return start.MapID != 0 || start.PositionX != 0 || start.PositionY != 0;
}

// The start of a new character with these picks, for its position and the Hearthstone's bind: the town, with the World of Warcraft flag the Azeroth start of the Warcraft race
// and class byte, and for a town where somebody attacks it (T1383) the East Commonlands tunnel, as T1352 has it for a Full reset.  Startup data only
EverQuestPlayerCreateInfo EverQuestMod::GetNewCharacterStart(std::string const& subject, uint8 raceID, uint8 classByte, EverQuestPlayerCreateInfo const& town, bool isWoWStart,
    uint8 oldClassByte)
{
    if (isWoWStart == true)
    {
        auto wowStartItr = PlayerCreateInfoStartOptionsByKey.find(GetPlayerCreateInfoStartOptionKey(raceID, classByte, EQ_START_OPTION_WOW));
        if (wowStartItr != PlayerCreateInfoStartOptionsByKey.end() && IsMapRestrictedForPlayers(wowStartItr->second.MapID) == false)
            return wowStartItr->second;
        LOG_WARN("module.EverQuest", "EverQuestMod {}: race {} and class byte {} have no World of Warcraft start it can use, so {}", subject, uint32(raceID),
            uint32(classByte), IsStartSet(town) == true ? "it starts in its EverQuest town" : "it has no start here");
    }
    uint32 hostileFactionTemplateID = FindHostileNeighborForNewPlayer(raceID, classByte, town);
    if (hostileFactionTemplateID == 0 && oldClassByte != classByte)
    {
        classByte = oldClassByte;
        hostileFactionTemplateID = FindHostileNeighborForNewPlayer(raceID, classByte, town); // 0 for CLASS_NONE
    }
    if (hostileFactionTemplateID == 0)
        return town;
    bool isTunnelOpen = IsMapRestrictedForPlayers(EQ_FULL_RESET_ARRIVAL_MAP_ID) == false;
    LOG_INFO("module.EverQuest", "EverQuestMod {}, race {}, class byte {}: faction template {} would attack it at the picked start on map {}, so it starts {}", subject, uint32(raceID),
        uint32(classByte), hostileFactionTemplateID, town.MapID, isTunnelOpen == true ? "in the East Commonlands tunnel" : "there all the same: the East Commonlands are closed");
    if (isTunnelOpen == false)
        return town;
    EverQuestPlayerCreateInfo tunnel;
    tunnel.MapID = EQ_FULL_RESET_ARRIVAL_MAP_ID;
    tunnel.ZoneID = EQ_CREATE_START_TUNNEL_ZONE_ID;
    tunnel.PositionX = EQ_CREATE_START_TUNNEL_X;
    tunnel.PositionY = EQ_CREATE_START_TUNNEL_Y;
    tunnel.PositionZ = EQ_CREATE_START_TUNNEL_Z;
    tunnel.Orientation = EQ_CREATE_START_TUNNEL_ORIENTATION;
    return tunnel;
}

// Only for a character that has never been in the world, by at_login 0x20 (AT_LOGIN_FIRST), the mark T1352's file goes by as well: a creation's own INSERT sets it, nothing
// else ever does, and the first save after the first login writes it away together with the place the character has then.  So with any other character these change nothing.
// The home's row can be missing (the first login writes it then)
void EverQuestMod::AppendNewCharacterPlace(uint32 lowGuid, EverQuestPlayerCreateInfo const& start, CharacterDatabaseTransaction trans) const
{
    trans->Append("UPDATE `characters` SET `map` = {}, `zone` = {}, `position_x` = {}, `position_y` = {}, `position_z` = {}, `orientation` = {} WHERE `guid` = {} AND (`at_login` & {}) <> 0",
        start.MapID, start.ZoneID, start.PositionX, start.PositionY, start.PositionZ, start.Orientation, lowGuid, uint32(AT_LOGIN_FIRST));
    trans->Append("REPLACE INTO `character_homebind` (`guid`, `mapId`, `zoneId`, `posX`, `posY`, `posZ`) SELECT `guid`, {}, {}, {}, {}, {} FROM `characters` WHERE `guid` = {} "
        "AND (`at_login` & {}) <> 0", start.MapID, start.ZoneID, start.PositionX, start.PositionY, start.PositionZ, lowGuid, uint32(AT_LOGIN_FIRST));
}

// T1383: the reaction is worked out from the start values, as the character has them at its first login, since the new Player has none yet:
// ReputationMgr::Initialize only runs in LoadFromDB, so GetReputation is 0 and everyone would look neutral.  The login moves the standing with Norrath's
// factions to the picked town's alignment (ApplyEQOriginFactionStandingForPlayer), so those go by the town's, not by the World of Warcraft race
uint32 EverQuestMod::FindHostileNeighborForNewPlayer(uint8 raceID, uint8 classByte, EverQuestPlayerCreateInfo const& town) const
{
    ChrRacesEntry const* raceEntry = sChrRacesStore.LookupEntry(raceID);
    if (raceEntry == nullptr || classByte == CLASS_NONE)
        return 0;
    uint32 raceMask = 1 << (raceID - 1);
    uint32 classMask = 1 << (classByte - 1);
    for (uint32 factionTemplateID : town.ReachingFactionTemplateIDs)
    {
        FactionTemplateEntry const* factionTemplateEntry = sFactionTemplateStore.LookupEntry(factionTemplateID);
        if (factionTemplateEntry == nullptr)
            continue;
        ReputationRank reaction;
        FactionEntry const* factionEntry = sFactionStore.LookupEntry(factionTemplateEntry->faction);
        if (factionEntry == nullptr || factionEntry->CanHaveReputation() == false)
            reaction = Unit::GetFactionReactionTo(factionTemplateEntry, sFactionTemplateStore.LookupEntry(raceEntry->FactionID));
        else if (town.Alignment != EQ_FACTION_ALIGNMENT_NONE && EQReputationFactionInfoByFactionID.find(factionEntry->ID) != EQReputationFactionInfoByFactionID.end())
            reaction = ReputationMgr::ReputationToRank(GetBaseReputationForMasks(factionEntry, GetRaceMaskForAlignment(town.Alignment), classMask));
        else
            reaction = ReputationMgr::ReputationToRank(GetBaseReputationForMasks(factionEntry, raceMask, classMask));
        if (reaction <= REP_HOSTILE)
            return factionTemplateID;
    }
    return 0;
}

// T1383: the EverQuest bind of the first login: the picked town.  But whoever AppendCreateBlockRows sent to the East Commonlands tunnel is bound there too, or Gate,
// Translocate and the first Teleport: Norrath would take it to the residents that attack it.  The home written with that start says who it was: worked out anew, a
// character that picked the World of Warcraft start, or one made before T1383, would be moved as well.  A character that had its Full reset before it was ever in
// the world has its home there as well (T1386).  One that had a Race change instead is bound already (AppendFullResetRows, step 4) but not moved, and keeps that bind
void EverQuestMod::SetFirstBindHomeForPlayer(Player* player, EverQuestPlayerCreateInfo const& town)
{
    uint32 guid = player->GetGUID().GetCounter();
    if (player->m_homebindMapId != EQ_FULL_RESET_ARRIVAL_MAP_ID || std::fabs(player->m_homebindX - EQ_CREATE_START_TUNNEL_X) > 1.0f
        || std::fabs(player->m_homebindY - EQ_CREATE_START_TUNNEL_Y) > 1.0f)
    {
        uint32 bindMapID = 0;
        float bindX = 0.0f;
        float bindY = 0.0f;
        float bindZ = 0.0f;
        if (TryGetEQBindHomePosition(player, bindMapID, bindX, bindY, bindZ) == true && bindMapID == EQ_FULL_RESET_ARRIVAL_MAP_ID)
            return;
        SetNewBindHome(player, guid, town.MapID, town.ZoneID, town.PositionX, town.PositionY, town.PositionZ);
        return;
    }
    SetNewBindHome(player, guid, EQ_FULL_RESET_ARRIVAL_MAP_ID, EQ_CREATE_START_TUNNEL_ZONE_ID, EQ_CREATE_START_TUNNEL_X, EQ_CREATE_START_TUNNEL_Y, EQ_CREATE_START_TUNNEL_Z);
    LOG_INFO("module.EverQuest", "EverQuestMod character {} ({}): started in the East Commonlands tunnel, so its EverQuest bind is there and not in the picked town on map {}",
        player->GetName(), guid, town.MapID);
}

// MW-DEV 18.27a (PLAN-1827a 2.2): the hook OnMWCharacterService for a Full reset (type 1), inside the service's transaction, after the core's rows
// (Player::Customize, the section-4 identities, the service picks) and before its at_login update.  The character is offline, so there is no Player:
// everything comes from the block and the EQ bytes, which CanMWCharacterService already passed (ValidateCreateBlockForEQ), so only the parse is
// repeated here.  Every statement is read-free: where the old value matters (the issued guise item, a held class's start, an existing EQ bind) the
// condition is in the SQL.  Nobody who has been in the world is moved: characters' position and character_homebind are not touched (Q1, as the race
// change's "nobody is moved"; the arrival is 1C's landing).  T1386: a Full reset before the first login starts the character where a new one with its picks
// would (step 4), a Race change never does.  The secondary class columns are not written (Q3): the landing's class switch sets them.  World 5 with no
// section-5 class: nothing is written, and the settings row stays as the record (Q4).  The Race change (type 2, 18.27 piece 2) writes the same rows, with
// a held Norrath class in section 5.  For both, held Norrath classes the new race has no start row for stay held and seatable: nothing in play asks
// for the pair, and eqStartClass is always the class the race was checked with
void EverQuestMod::AppendFullResetRows(ObjectGuid guid, CharacterCreateInfo const& info, CharacterDatabaseTransaction trans, char const* serviceName, bool isRaceChange)
{
    MWCreateBlock const& block = info.GetMWCreate();
    MWCreateClass const* eqClass = block.GetClass(MW_WORLD_NORRATH);
    uint32 lowGuid = guid.GetCounter();
    // T1386: the class byte the picked Primary gives, as a creation has it.  With no class of Norrath picked there is no town either, so the start is the Azeroth one of the
    // Warcraft race.  Not reached while EverQuest's classes are offered: the block needs a class for each world that is set up (MWCreateBlock::CheckShape)
    MWCreateClass const* primaryClass = block.GetSlotClass(MW_CREATE_SLOT_PRIMARY);
    uint8 classByte = primaryClass != nullptr ? sMWClassMgr->GetClassByte(MWClassId(primaryClass->world, primaryClass->classId)) : info.GetClass();
    std::string startSubject = Acore::StringFormat("character {} {}, as a new character", lowGuid, serviceName);
    if (eqClass == nullptr)
    {
        EverQuestPlayerCreateInfo azerothStart = isRaceChange == false ? GetNewCharacterStart(startSubject, info.GetRace(), classByte, EverQuestPlayerCreateInfo(), true) : EverQuestPlayerCreateInfo();
        if (IsStartSet(azerothStart) == true)
            AppendNewCharacterPlace(lowGuid, azerothStart, trans);
        return;
    }
    uint8 eqClassID = uint8(eqClass->classId);

    // The start row as create keys it: world 5's class and the start choice without the World of Warcraft flag (beside the block the Primary decides)
    EverQuestPlayerCreateData createData;
    bool hasCreateData = ReadPlayerCreateData(info.GetModData(), createData);
    uint8 startChoice = createData.StartChoice & ~EQ_START_CHOICE_WOW_FLAG;
    auto eqRaceStartItr = hasCreateData == true ? EQRaceStartsByKey.find(GetEQRaceStartKey(createData.EQRaceID, eqClassID, startChoice)) : EQRaceStartsByKey.end();
    if (eqRaceStartItr == EQRaceStartsByKey.end())
    {
        // A Race change that keeps the stored race and town, which have no start row for this class (ValidateRaceChangeForEQ): the look is new, the town, its
        // class, the bind and the guise item stay.  A race that was only worked out from the guise is stored now: the World of Warcraft race it could be
        // worked out from may be changing.  The gender is the stored one, so no guise aura goes stale.  A race with no model here has nothing to check a
        // look against, so its stored look stays too
        if (isRaceChange == true && hasCreateData == true && EQRaceStartsByKey.empty() == false)
        {
            MWCreateIdentity const* keptIdentity = block.GetIdentity(MW_WORLD_NORRATH);
            uint8 const keptGender = keptIdentity != nullptr ? keptIdentity->gender : info.GetGender();
            if (GetIllusionCharacterForRaceAndGender(createData.EQRaceID, keptGender) == nullptr)
            {
                trans->Append("UPDATE `mod_everquest_character_settings` SET `eqRace` = {} WHERE `guid` = {} AND `eqRace` = 0", uint32(createData.EQRaceID), lowGuid);
                DropControllerDataForServiceCharacter(guid);
                LOG_INFO("module.EverQuest", "EverQuestMod character {} {}: EQ race {} (no model), start {} and the look kept", lowGuid, serviceName,
                    uint32(createData.EQRaceID), uint32(startChoice));
                return;
            }
            ValidatePlayerCreateLook(createData.EQRaceID, keptGender, createData);
            trans->Append("UPDATE `mod_everquest_character_settings` SET `eqRace` = IF(`eqRace` = 0, {1}, `eqRace`), `illusionFaceId` = {2}, `eqHairStyle` = {3}, `eqHairColor` = {4}, "
                "`eqFacialHair` = {5}, `eqEyeColor` = {6} WHERE `guid` = {0}", lowGuid, uint32(createData.EQRaceID), uint32(createData.Face), uint32(createData.HairStyle),
                uint32(createData.HairColor), uint32(createData.FacialHair), uint32(createData.EyeColor));
            DropControllerDataForServiceCharacter(guid);
            LOG_INFO("module.EverQuest", "EverQuestMod character {} {}: EQ race {} and start {} kept (no start row for class {}), face {}", lowGuid, serviceName,
                uint32(createData.EQRaceID), uint32(startChoice), uint32(eqClassID), uint32(createData.Face));
            return;
        }
        // Only with no EverQuest page starts loaded (ValidateCreateBlockForEQ passed it without reading the bytes): there is no start row to take the
        // town, the guise item or the bind from, so the settings row is left as it is
        LOG_INFO("module.EverQuest", "EverQuestMod character {} {} with EQ class {} and no EverQuest page start: its EverQuest settings are kept",
            lowGuid, serviceName, uint32(eqClassID));
        return;
    }
    EverQuestPlayerCreateInfo const& startInfo = eqRaceStartItr->second;

    // 1. The look's gender is the Norrath identity's, taken from the block's section 4 (world 5's entry), not the WoW gender (Q7), and never read:
    // GetEQIdentityGender is a blocking query, and inside this transaction it would return the committed, old gender (the core's section-4 upsert is
    // not committed yet; Lane CoH's E1).  No database read is made anywhere in this function.  Section 4 lacks world 5 only for a world never set up
    // (the core's Q12 check), and then the WoW gender stands in
    MWCreateIdentity const* eqIdentity = block.GetIdentity(MW_WORLD_NORRATH);
    uint8 lookGender = eqIdentity != nullptr ? eqIdentity->gender : info.GetGender();
    ValidatePlayerCreateLook(createData.EQRaceID, lookGender, createData);

    // 2. The EverQuest identity: the start, the race and the look.  A guise item already given stays only when it is the new start's (as the race change
    // keeps it).  The row can be missing for a character never in the world: every column left out has a default (the secondary class columns 0)
    trans->Append("INSERT INTO `mod_everquest_character_settings` (`guid`, `startOption`, `illusionFaceId`, `issuedIllusionItemId`, `eqRace`, `eqStartChoice`, `eqStartSecondClass`, `eqHairStyle`, `eqHairColor`, `eqFacialHair`, `eqEyeColor`, `eqStartClass`) "
        "VALUES ({0}, {1}, {2}, 0, {3}, {4}, 0, {5}, {6}, {7}, {8}, {10}) ON DUPLICATE KEY UPDATE `startOption` = {1}, `illusionFaceId` = {2}, "
        "`issuedIllusionItemId` = IF(`issuedIllusionItemId` = {9}, `issuedIllusionItemId`, 0), `eqRace` = {3}, `eqStartChoice` = {4}, `eqStartSecondClass` = 0, "
        "`eqHairStyle` = {5}, `eqHairColor` = {6}, `eqFacialHair` = {7}, `eqEyeColor` = {8}, `eqStartClass` = {10}",
        lowGuid, uint32(startInfo.StartOption), uint32(createData.Face), uint32(createData.EQRaceID), uint32(startChoice), uint32(createData.HairStyle),
        uint32(createData.HairColor), uint32(createData.FacialHair), uint32(createData.EyeColor), startInfo.IllusionItemID, uint32(eqClassID));

    // 3. (Lane RO at the build, a departure from PLAN-1827a 2.2 step 3) eqStartClass is written with the upsert above, always world 5's picked class.  The
    // start row is keyed by (eqRace, eqStartClass, eqStartChoice) (FindEQRaceStartForPlayer), and the upsert changes eqRace and eqStartChoice: keeping an
    // older eqStartClass for a held class could leave a key with no start row, and the Can hook validated the new race against the picked class.  A held
    // Norrath class keeps its record through the bind (step 4, only when never bound) and nobody being moved; its mw_character_class row is never touched

    // 4. The EQ bind from the new start, only for a character never bound in Norrath (Q2; TryGetEQBindHomePosition reads homebindMapId NULL as
    // that).  The same start row the first login binds to (GetPlayerCreateInfoForPlayer); an existing EQ bind is kept.  As the first login, never to
    // the empty start row (map 0 at 0, 0: EverQuest_PlayerScript.cpp's first-login bind), and not for a World of Warcraft start (the 0x80 flag), whose
    // character starts and binds in Azeroth (Lane CoH's review)
    bool isWoWStart = (createData.StartChoice & EQ_START_CHOICE_WOW_FLAG) != 0;
    bool isEmptyStart = IsStartSet(startInfo) == false;
    // As a creation (T1383): not in a town where somebody attacks it, by the class byte the picked Primary gives and the standing a new character has.  Then the tunnel
    // Nor by the class it still has: a character comes in with it, and combat or death holds the picks back (Player::_UpdateServicePickLanding), so in a town that attacks the
    // old class it would never get the new one.  From the cache, as nothing is read here
    CharacterCacheEntry const* cachedCharacter = isRaceChange == false ? sCharacterCache->GetCharacterCacheByGuid(guid) : nullptr;
    EverQuestPlayerCreateInfo newStart = GetNewCharacterStart(startSubject, info.GetRace(), classByte, startInfo, isWoWStart, cachedCharacter != nullptr ? cachedCharacter->Class : uint8(CLASS_NONE));
    bool isTunnel = newStart.MapID == EQ_FULL_RESET_ARRIVAL_MAP_ID;
    if (isWoWStart == false && isEmptyStart == false)
        trans->Append("UPDATE `mod_everquest_character_settings` AS `s` JOIN `characters` AS `c` ON `c`.`guid` = `s`.`guid` SET `s`.`homebindMapId` = {}, `s`.`homebindZoneId` = {}, "
            "`s`.`homebindPosX` = {}, `s`.`homebindPosY` = {}, `s`.`homebindPosZ` = {} WHERE `s`.`guid` = {} AND (`s`.`homebindMapId` IS NULL OR ({} AND (`c`.`at_login` & {}) <> 0))",
            newStart.MapID, newStart.ZoneID, newStart.PositionX, newStart.PositionY, newStart.PositionZ, lowGuid, isRaceChange == false ? 1 : 0, uint32(AT_LOGIN_FIRST));
    // T1386: before the first login the character itself starts there too
    bool isPlaceWritten = isRaceChange == false && IsStartSet(newStart) == true;
    if (isPlaceWritten == true)
        AppendNewCharacterPlace(lowGuid, newStart, trans);

    // 5. A guise still worn shows over the EverQuest identity, so the old race's comes off.  The old race is not known without a read, so the list is a
    // set difference (Q6, Lane CoH's E2): every race's guise ids minus every id of the new race's own guise, so a form spell two races share is never
    // taken from the new race.  The new race's own form for the other gender is stale after a gender change and goes too, unless the look's gender
    // uses the same id
    std::vector<uint32> newRaceSpellIDs;
    CollectRacialGuiseSpellIDs(createData.EQRaceID, false, newRaceSpellIDs);
    std::vector<uint32> otherRaceSpellIDs;
    CollectRacialGuiseSpellIDs(createData.EQRaceID, true, otherRaceSpellIDs);
    std::set<uint32> keptSpellIDs(newRaceSpellIDs.begin(), newRaceSpellIDs.end());
    std::set<uint32> staleFormSpellIDs;
    for (auto const& guiseItemPair : EQRaceIDsByGuiseItemID)
    {
        if (guiseItemPair.second != createData.EQRaceID)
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
            uint32 lookForm = lookGender == GENDER_FEMALE ? guiseSpell.FemaleFormSpellID : guiseSpell.MaleFormSpellID;
            uint32 otherForm = lookGender == GENDER_FEMALE ? guiseSpell.MaleFormSpellID : guiseSpell.FemaleFormSpellID;
            if (otherForm != 0 && otherForm != lookForm && otherForm != uint32(guiseSpellID))
                staleFormSpellIDs.insert(otherForm);
        }
    }
    std::set<uint32> removedSpellIDs(staleFormSpellIDs.begin(), staleFormSpellIDs.end());
    uint32 sharedCount = 0;
    for (uint32 spellID : otherRaceSpellIDs)
    {
        if (keptSpellIDs.count(spellID) == 0)
            removedSpellIDs.insert(spellID);
        else
            ++sharedCount;
    }
    // Once per server run: how many guise ids the data shares across races (the proof of E2's set difference when it has none)
    static std::atomic<bool> sharedNoted { false };
    if (sharedNoted.exchange(true) == false)
        LOG_INFO("module.EverQuest", "EverQuestMod Full reset: {} shared guise spells between EQ race {} and the other races (kept by the set difference)",
            sharedCount, uint32(createData.EQRaceID));
    if (removedSpellIDs.empty() == false)
    {
        std::string spellList;
        for (uint32 spellID : removedSpellIDs)
        {
            if (spellList.empty() == false)
                spellList += ',';
            spellList += std::to_string(spellID);
        }
        trans->Append("DELETE FROM `character_aura` WHERE `guid` = {} AND `spell` IN ({})", lowGuid, spellList);
    }

    // 6. The controller cache keeps the settings row from the character's last time in the world, and these rows change it underneath, so its entry
    // goes (as the race change drops it).  There is no after-commit module hook, so it goes here, before the commit (Q5, Lane Core's approval):
    //   - no Player can exist for the character: 1A refuses the service while it is online or under an offline session, and refuses the login while
    //     MW_AT_LOGIN_FULL_RESET is set, which only this transaction's commit clears, or (a Race change) until the commit has answered; every loader needs
    //     a Player* (GetOrLoadActivePlayerClassControllerData);
    //   - T799 stays balanced: the role is noted to NONE here, and GetOrLoadActivePlayerClassControllerData notes NONE to the loaded role on its next load
    //     (EverQuest_Classes.cpp, the emplace);
    //   - so a failed commit only means the entry is absent, and the next load reads the old rows again
    DropControllerDataForServiceCharacter(guid);

    // 7. The SQL decides whether the bind was written, so the line says for whom it isn't: whoever is bound, at a Full reset only if it has been in the world; the counts are the
    // DELETE's list
    char const* boundText = isWoWStart == true || isEmptyStart == true ? "" : isRaceChange == true ? " unless bound" : " unless bound and played";
    LOG_INFO("module.EverQuest", "EverQuestMod character {} {}: EQ race {}, start {}, face {} (gender {}), start class {}, bind {}{}{}, {} guise auras listed ({} stale forms)",
        lowGuid, serviceName, uint32(createData.EQRaceID), uint32(startChoice), uint32(createData.Face), uint32(lookGender), uint32(eqClassID),
        isWoWStart == true ? "none (a World of Warcraft start)" : isEmptyStart == true ? "none (the empty start row)"
            : isTunnel == true ? "the East Commonlands tunnel" : "from the start", boundText,
        isPlaceWritten == true ? Acore::StringFormat(", before its first login it starts on map {} ({}, {})", newStart.MapID, newStart.PositionX, newStart.PositionY) : std::string(),
        uint32(removedSpellIDs.size()), uint32(staleFormSpellIDs.size()));
}

void EverQuestMod::DropControllerDataForServiceCharacter(ObjectGuid guid)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    unordered_map<ObjectGuid, EverQuestPlayerControllerData>::iterator controllerDataIt = ActivePlayerClassControllerDataByGUID.find(guid);
    if (controllerDataIt != ActivePlayerClassControllerDataByGUID.end())
    {
        NoteControllerMentorshipRoleChange(controllerDataIt->second.MentorshipRole, EQ_MENTORSHIP_ROLE_NONE);   // T799
        ActivePlayerClassControllerDataByGUID.erase(controllerDataIt);
    }
}

bool EverQuestMod::IsClassSetMadeAtCreate(Player* player) const
{
    return player != nullptr && (player->GetClassSet().flags & MW_CHARACTER_FLAG_SET_AT_CREATE) != 0;
}

// The class mod_everquest_playercreateinfo and the Death Knight start go by.  A set made at creation: its seated Azeroth class (Primary or Secondary),
// since the class byte may be an EverQuest Primary's stand-in; with none seated, or for any other character, the class byte (today's)
uint8 EverQuestMod::GetEQStartGateClassForPlayer(Player* player) const
{
    if (IsClassSetMadeAtCreate(player) == true && player->GetClassSet().loaded == true)
        for (uint8 slot : { MW_CLASS_SLOT_PRIMARY, MW_CLASS_SLOT_SECONDARY })
        {
            MWActiveClass const& active = player->GetClassSet().slots[slot];
            if (active.IsSet() == true && active.cls.world == MW_WORLD_AZEROTH)
                return uint8(active.cls.id);
        }
    return player->getClass();
}

// Research 18 chunk 18.5 (review L5): whether the module's start data serves the character (the first-login EQ bind and extra item, the Vah Shir gate,
// the start achievement).  Any character but a set made at creation: mod_everquest_playercreateinfo of (raceID, the class byte), as before.  A set made at
// creation: the EverQuest page start actually found for it, else that table for (raceID, its seated Azeroth class)
bool EverQuestMod::HasStartDataForPlayer(Player* player, uint8 raceID)
{
    if (IsClassSetMadeAtCreate(player) == false)
        return HasCreatePlayerData(raceID, player->getClass());
    if (FindEQRaceStartForPlayer(player) != nullptr)
        return true;
    return HasCreatePlayerData(raceID, GetEQStartGateClassForPlayer(player));
}

void EverQuestMod::MarkFirstLoginStartItemsGivenForPlayer(Player* player, uint8 eqClassID)
{
    player->CustomData.GetDefault<EverQuestFirstLoginStartItemsState>(EQ_PLAYER_CUSTOMDATA_FIRSTLOGINSTARTITEMS)->GivenEQClassIDs.insert(eqClassID);
}

bool EverQuestMod::WereFirstLoginStartItemsGivenForPlayer(Player* player, uint8 eqClassID) const
{
    EverQuestFirstLoginStartItemsState* state = player->CustomData.Get<EverQuestFirstLoginStartItemsState>(EQ_PLAYER_CUSTOMDATA_FIRSTLOGINSTARTITEMS);
    return state != nullptr && state->GivenEQClassIDs.count(eqClassID) != 0;
}

void EverQuestMod::ClearFirstLoginStartItemsForPlayer(Player* player)
{
    player->CustomData.Erase(EQ_PLAYER_CUSTOMDATA_FIRSTLOGINSTARTITEMS);
}

// MW-DEV 18.27a2 (BUILD-PLAN-27a2; Lane Core and Lane CoH APPROVED): EverQuest's section of the character service's state answer, so the glue can
// prefill a Full reset with what is stored.  Section 16 (the Integrator's Q-D5), version 1, 14 bytes:
//   u8 version, u8 flags (EQ_STATE_FLAG_*), then the create bytes' fields in their order (u8 eqRace, startChoice, secondClass, face, hairStyle,
//   hairColor, facialHair, eyeColor), u8 startOption, u8 eqStartClass, u16 homebindZoneId (0 when not bound in Norrath)
// No settings row: flags 0 and zeros (the module is on, nothing is stored).  eqRace 0 is resolved from the guise item as the rest of the module does
// (Lane CoH M1).  The read: one primary-key lookup, in the service's one async read (CORE-MODSTMT; it was a blocking one on the world thread).  With its
// statement not ready there is no section, so op 1's guard refuses rather than let defaults be written over what is stored
namespace
{
    CharacterDatabaseStatements StateSettingsStatement = MW_MODULE_STATEMENT_NONE;
    CharacterDatabaseStatements StateOldClassesStatement = MW_MODULE_STATEMENT_NONE;
    constexpr uint8 EQ_STATE_OLD_CLASSES_TAG = 1;       // MW-DEV 18.27 old profiles: its key among the module's queries of the state read (no section id)
}

void EverQuestMod::RegisterCharacterStatements()
{
    StateSettingsStatement = RegisterMWModuleStatement("mod-everquest", "state settings", "SELECT `eqRace`, `eqStartChoice`, `eqStartSecondClass`, "
        "`illusionFaceId`, `eqHairStyle`, `eqHairColor`, `eqFacialHair`, `eqEyeColor`, `startOption`, `eqStartClass`, `homebindMapId`, `homebindZoneId`, "
        "`issuedIllusionItemId`, (SELECT n.`gender` FROM `mw_character_identity` n WHERE n.`guid` = `mod_everquest_character_settings`.`guid` AND n.`world` = 5) "
        "FROM `mod_everquest_character_settings` WHERE `guid` = ?", CONNECTION_ASYNC);
    // MW-DEV 18.27 old profiles: the class played before the class system and the classes with a pre-rewrite profile
    StateOldClassesStatement = RegisterMWModuleStatement("mod-everquest", "state old classes", "SELECT s.`currentSecondaryClass`, c.`eqclass`, c.`level` FROM "
        "`mod_everquest_character_settings` s LEFT JOIN `mod_everquest_characters` c ON c.`guid` = s.`guid` AND c.`eqclass` <> 0 WHERE s.`guid` = ? ORDER BY c.`eqclass`",
        CONNECTION_ASYNC);
}

void EverQuestMod::AddCharacterServiceStateQuery(MWCharacterServiceStateHolder& holder, ObjectGuid guid)
{
    if (IsMWModuleStatementReady(StateSettingsStatement) == false)
        return;
    CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(StateSettingsStatement);
    stmt->SetData(0, guid.GetCounter());
    holder.AddModuleQuery(MW_WORLD_NORRATH, EQ_STATE_SECTION_ID, stmt);
    if (IsMWModuleStatementReady(StateOldClassesStatement) == false)
        return;
    stmt = CharacterDatabase.GetPreparedStatement(StateOldClassesStatement);
    stmt->SetData(0, guid.GetCounter());
    holder.AddModuleQuery(MW_WORLD_NORRATH, EQ_STATE_OLD_CLASSES_TAG, stmt);
}

// MW-DEV 18.27 old profiles (PLAN-1827-OLD part B): Norrath's classes of a character from before the class system that has not logged in since (it has no
// mw_character row): the class played (currentSecondaryClass, at the character's level) as its Secondary, and every class with a pre-rewrite profile at
// the profile's level.  A profile of the class played is an older copy, so its level is not used
void EverQuestMod::AppendCharacterServiceOldClasses(MWCharacterServiceStateHolder const& holder, ObjectGuid guid, std::vector<MWOldWorldClasses>& oldClasses) const
{
    if (holder.GetPreparedResult(MWCharacterServiceStateHolder::QUERY_CHARACTER))
        return;
    PreparedQueryResult result = holder.GetModuleResult(MW_WORLD_NORRATH, EQ_STATE_OLD_CLASSES_TAG);
    if (!result)
        return;
    auto isClass = [](uint8 eqClassID) { return eqClassID != EQ_EQCLASS_NONE && sMWClassMgr->GetClassInfo(MWClassId(MW_WORLD_NORRATH, eqClassID)) != nullptr; };
    MWOldWorldClasses norrath;
    norrath.world = MW_WORLD_NORRATH;
    uint8 const playedClassID = result->Fetch()[0].Get<uint8>();
    if (isClass(playedClassID) == true)
    {
        norrath.pickSlot = MW_CREATE_SLOT_SECONDARY;
        norrath.pickClassId = playedClassID;
        norrath.held.push_back({ playedClassID, sCharacterCache->GetCharacterLevelByGuid(guid) });
    }
    do
    {
        Field* fields = result->Fetch();
        if (fields[1].IsNull() == true)
            continue;
        uint8 const eqClassID = fields[1].Get<uint8>();
        if (eqClassID != playedClassID && isClass(eqClassID) == true)
            norrath.held.push_back({ eqClassID, std::max<uint8>(fields[2].Get<uint8>(), 1) });
    } while (result->NextRow());
    if (norrath.held.empty() == false)
        oldClasses.push_back(std::move(norrath));
}

uint32 EverQuestMod::GetStoredEQRaceID(MWCharacterServiceStateHolder const& holder, Field* fields, bool& isFromGuise)
{
    isFromGuise = false;
    uint32 eqRaceID = fields[0].Get<uint16>();
    if (eqRaceID != 0)
        return eqRaceID;
    eqRaceID = GetEQRaceIDForGuiseItem(fields[12].Get<uint32>());
    // MW-DEV 18.27 old profiles: a character from before the page and before the issued guise was stored: the guise its WoW race and class are given, as the
    // world derives it
    if (eqRaceID == 0)
        if (PreparedQueryResult infoResult = holder.GetPreparedResult(MWCharacterServiceStateHolder::QUERY_INFO))
        {
            Field* info = infoResult->Fetch();
            EverQuestEnumLookRow row;
            row.StartOption = fields[8].Get<uint8>();
            row.Race = info[1].Get<uint8>();
            row.Gender = info[2].Get<uint8>();
            row.Class = info[3].Get<uint8>();
            if (fields[13].IsNull() == false)
                row.Gender = fields[13].Get<uint8>();
            eqRaceID = GetEQIdentityRaceIDForCharacter(row);
        }
    isFromGuise = eqRaceID != 0;
    return eqRaceID;
}

void EverQuestMod::AppendCharacterServiceState(MWCharacterServiceStateHolder const& holder, ObjectGuid guid, std::vector<MWStateSection>& sections)
{
    if (IsMWModuleStatementReady(StateSettingsStatement) == false)
        return;
    uint32 const lowGuid = guid.GetCounter();
    MWStateSection section;
    section.id = EQ_STATE_SECTION_ID;
    section.bytes.assign(EQ_STATE_SECTION_SIZE, 0);
    section.bytes[0] = EQ_STATE_SECTION_VERSION;
    uint32 rows = 0;
    if (PreparedQueryResult result = holder.GetModuleResult(MW_WORLD_NORRATH, EQ_STATE_SECTION_ID))
    {
        rows = 1;
        Field* fields = result->Fetch();
        uint8 flags = EQ_STATE_FLAG_ROW;
        bool isFromGuise = false;
        uint32 const eqRaceID = GetStoredEQRaceID(holder, fields, isFromGuise);
        if (isFromGuise == true)
            flags |= EQ_STATE_FLAG_RACE_FROM_GUISE;
        // Lane CoH Q-A2: one byte each, as the create bytes; a stored value past a byte is sent as 0 with one ERROR, never cut
        auto asByte = [lowGuid](char const* column, int64 value) -> uint8
        {
            if (value < 0 || value > 255)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod character {} state answer: {} {} does not fit a byte; sent as 0", lowGuid, column, value);
                return 0;
            }
            return uint8(value);
        };
        bool const bound = !fields[10].IsNull();
        if (bound)
            flags |= EQ_STATE_FLAG_BOUND;
        uint16 const zoneID = bound && !fields[11].IsNull() ? fields[11].Get<uint16>() : 0;
        section.bytes[1] = flags;
        section.bytes[2] = asByte("eqRace", eqRaceID);
        section.bytes[3] = fields[1].Get<uint8>();
        section.bytes[4] = fields[2].Get<uint8>();
        section.bytes[5] = asByte("illusionFaceId", fields[3].Get<int32>());
        section.bytes[6] = fields[4].Get<uint8>();
        section.bytes[7] = fields[5].Get<uint8>();
        section.bytes[8] = fields[6].Get<uint8>();
        section.bytes[9] = fields[7].Get<uint8>();
        section.bytes[10] = fields[8].Get<uint8>();
        section.bytes[11] = fields[9].Get<uint8>();
        section.bytes[12] = uint8(zoneID & 0xFF);
        section.bytes[13] = uint8(zoneID >> 8);
    }
    sections.push_back(std::move(section));
    LOG_DEBUG("module.EverQuest", "EverQuestMod character {} state answer: section {} from {} settings rows", lowGuid, uint32(EQ_STATE_SECTION_ID), rows);
}
