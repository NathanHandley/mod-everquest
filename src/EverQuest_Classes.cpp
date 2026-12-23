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

// Classes: the class map, the controller data of the active classes, the Secondary class change, the pre-rewrite profile import, the class system hooks, class info sent to the client, deleting a character, the pre-rewrite equipment storage queue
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
#include "EverQuest_AltAdvancement.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

void EverQuestMod::LoadClassMapData()
{
    ClassMapByWOWClassID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT wowclass, eqclass_base, eqclass_defaultsecond, eqclass_eligiblesecond_mask FROM mod_everquest_classmap;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestClassMap classMap;
            classMap.WOWClassID = fields[0].Get<uint8>();
            classMap.EQClassIDBase = fields[1].Get<uint8>();
            classMap.EQClassIDDefaultSecond = fields[2].Get<uint8>();
            classMap.EQClassIDEligibleSecondMask = fields[3].Get<uint32>();
            ClassMapByWOWClassID[classMap.WOWClassID] = classMap;
        } while (queryResult->NextRow());
    }

    // The core's bonus rules (MWClasses.h, DESIGN.md 3.5), from the same map: a WoW class X as Primary with any Norrath Secondary gives the
    // Norrath class X maps to as the Bonus (the core gives none when that is the Secondary itself)
    sMWClassMgr->ClearBonusRules(MW_WORLD_NORRATH);
    for (auto const& classMapPair : ClassMapByWOWClassID)
        if (classMapPair.second.EQClassIDBase != EQ_EQCLASS_NONE)
            sMWClassMgr->RegisterBonusRule(MW_WORLD_AZEROTH, classMapPair.second.WOWClassID, MW_WORLD_NORRATH, MW_WORLD_NORRATH, classMapPair.second.EQClassIDBase);
}

const EverQuestClassMap& EverQuestMod::GetClassMapForWOWClassID(uint8 wowClassID)
{
    if (ClassMapByWOWClassID.find(wowClassID) != ClassMapByWOWClassID.end())
        return ClassMapByWOWClassID[wowClassID];
    else
    {
        static const EverQuestClassMap returnEmpty{};
        LOG_ERROR("module.EverQuest", "EverQuestMod::GetClassMapForWOWClassID failure, wowClassID {} could not be found", wowClassID);
        return returnEmpty;
    }
}

bool EverQuestMod::IsEQClassABaseEQClass(uint8 eqClassID)
{
    for (auto& classMapPair : ClassMapByWOWClassID)
        if (classMapPair.second.EQClassIDBase == eqClassID)
            return true;
    return false;
}

bool EverQuestMod::DoesPlayerHaveEQClassOfWOWClass(Player* player, uint8 wowClassID)
{
    if (player == nullptr)
        return false;
    // MW-DEV stage 5 (chunk 5.2): the WoW class itself in either slot (Player::IsWowClassActiveForRules, never Player::IsClass: this answers the
    // OnPlayerIsClass hook, which IsClass asks first; the class byte alone for a character with one WoW class).  Thread safety: the thread that asks
    // IsClass of the player (its own); reads its own class set, no lock
    if (player->IsWowClassActiveForRules(wowClassID) == true)
        return true;

    // Resolve the EQ class that this WoW class represents, since the mapping is data-driven and can change
    uint8 mappedEQClassID = GetClassMapForWOWClassID(wowClassID).EQClassIDBase;
    if (mappedEQClassID == EQ_EQCLASS_NONE)
        return false;
    // MW-DEV stage 5b (chunk 5b.2): one of the character's EQ classes, a WoW Primary's class map base among them (GetEQClassesForPlayer, for a
    // permission), never a stand-in byte's base class (an EverQuest Monk on the Rogue's byte does not have the EverQuest Rogue)
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, true))
        if (eqClass.EQClassID == mappedEQClassID)
            return true;
    return false;
}

// Returns the cached controller data for the player, loading it from the database first if needed. The returned
// pointer stays valid after the lock releases (unordered_map nodes are stable), and the value is only touched by
// the owning player's thread
EverQuestPlayerControllerData* EverQuestMod::GetOrLoadActivePlayerClassControllerData(Player* player)
{
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt != ActivePlayerClassControllerDataByGUID.end())
            return &controllerDataIt->second;
    }

    // Load outside the lock, since this queries the database
    EverQuestPlayerControllerData loadedControllerData = GetPlayerControllerData(player);
    LoadDeathPetTalentLevelsForPlayerGUID(player->GetGUID().GetCounter());

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    std::pair<unordered_map<ObjectGuid, EverQuestPlayerControllerData>::iterator, bool> emplaced = ActivePlayerClassControllerDataByGUID.emplace(player->GetGUID(), loadedControllerData);
    if (emplaced.second == true)
        NoteControllerMentorshipRoleChange(EQ_MENTORSHIP_ROLE_NONE, loadedControllerData.MentorshipRole);   // T799: a tether a crash left on
    return &emplaced.first->second;
}

// The core's class record is the truth for the secondary EQ class (DESIGN.md B.0, stage 3a-2): its Secondary if that is a Norrath class, else None.
// The controller cache's copy (and the settings column it writes) mirrors it; it is read only for a character whose class set is not loaded
// (a character being created).  The record is the player's own and written on its map thread, as the cache entry always was
uint8 EverQuestMod::GetCurrentSecondEQClassForPlayer(Player* player)
{
    if (player != nullptr && player->GetClassSet().loaded == true)
    {
        MWActiveClass const& secondary = player->GetSecondaryClass();
        return (secondary.IsSet() == true && secondary.cls.world == MW_WORLD_NORRATH) ? uint8(secondary.cls.id) : uint8(EQ_EQCLASS_NONE);
    }
    return GetOrLoadActivePlayerClassControllerData(player)->CurrentSecondClass;
}

// The class a change under way is going to (the core's class switch engine holds it while the cast runs), else the current one
uint8 EverQuestMod::GetNextSecondEQClassForPlayer(Player* player)
{
    if (player != nullptr && player->IsClassSwitchPending() == true)
    {
        MWClassSwitchRequest const& request = player->GetPendingClassSwitch();
        if (request.secondary.IsSet() == false)
            return EQ_EQCLASS_NONE;
        if (request.secondary.world == MW_WORLD_NORRATH)
            return uint8(request.secondary.id);
    }
    return GetCurrentSecondEQClassForPlayer(player);
}

// A secondary class change is a cast the player sits through, and the change itself happens the moment the cast finishes, with no relog.  Since
// stage 3a-2 the core's class switch engine (Player::BeginClassSwitch, PlayerClassSwitch.cpp) runs it; this module's command starts it, and its
// Norrath class handler (EverQuest_ClassHandler.cpp) does the EverQuest share of it

// The player picked a secondary class (already checked as one their character can have).  The core's class switch engine checks the switch
// (the character's state, then this module's Norrath class handler: the eligible mask, a game identity form, a legacy profile not brought over
// yet), has the player cast the change spell and carries the switch out once the cast went through.  Every refusal tells the player why
void EverQuestMod::BeginSecondaryClassChangeForPlayer(Player* player, uint8 eqClassID)
{
    ChatHandler handler(player->GetSession());
    // MW-DEV stage 5b (chunk 5b.2, coordinator point 4, D76): no pre-rewrite list exists for a Primary of another world, so with the roles and alignment
    // unset the character's classes are a game master's to set (GM .mwclass secondary takes any).  Dropping the Secondary is refused too: one rule
    if (IsSecondaryClassSetByGameMasterOnlyForPlayer(player) == true)
    {
        handler.SendSysMessage(EQ_SECONDARY_SET_BY_GAME_MASTER_TEXT);
        SendClassInfoAddonMessageToPlayer(player);
        return;
    }
    if (ConfigSystemClassChangeSpellID == 0 || sSpellMgr->GetSpellInfo(ConfigSystemClassChangeSpellID) == nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod Secondary class changes need the class change spell (ClassChangeSpellID in mod_everquest_systemconfigs, spell {}), which is missing", ConfigSystemClassChangeSpellID);
        handler.SendSysMessage("Secondary EQ class changes are not available right now.");
        SendClassInfoAddonMessageToPlayer(player);
        return;
    }

    MWClassSwitchRequest request;
    request.primary = player->GetPrimaryClass().cls;
    request.primaryKey = player->GetPrimaryClass().key;
    if (eqClassID != EQ_EQCLASS_NONE)
    {
        request.secondary = MWClassId(MW_WORLD_NORRATH, eqClassID);
        request.secondaryKey = eqClassID;
    }
    player->BeginClassSwitch(request, ConfigSystemClassChangeSpellID);

    // The class page shows the class being changed to, or the one kept
    SendClassInfoAddonMessageToPlayer(player);
}

// Drops a change that is under way, leaving the character as it is
void EverQuestMod::AbandonSecondaryClassChangeForPlayer(Player* player, bool interruptCast)
{
    player->CancelClassSwitch(interruptCast, "");
}

void EverQuestMod::SetInitialEQClassesForPlayer(Player* player)
{
    const EverQuestClassMap classMap = GetClassMapForWOWClassID(player->getClass());
    uint8 defaultSecondClass = classMap.EQClassIDDefaultSecond;
    if (HasCreatePlayerData(player->getRace(), player->getClass()) == true && GetPlayerCreateInfoForPlayer(player).DefaultSecondClass != 0)
        defaultSecondClass = GetPlayerCreateInfoForPlayer(player).DefaultSecondClass;
    uint8 pickedSecondClass = GetPlayerOriginState(player).EQStartSecondClass;
    if (pickedSecondClass != 0)
        defaultSecondClass = pickedSecondClass;

    // Only the class and pool fields change.  The rest of the settings row can already be there before the first login (the EQ creation page writes the face
    // and look into it), so the cached entry is loaded from it rather than replaced.  The entry itself is only touched by this player's thread
    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(player);
    controllerData.CurrentSecondClass = defaultSecondClass;
    controllerData.NextSecondClass = defaultSecondClass;
    controllerData.SecondaryExpPool = 0;

    // Persist the controller columns immediately, without disturbing any home-bind / last-gate data already in this row
    uint32 guid = player->GetGUID().GetCounter();
    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `nextSecondaryClass`, `currentSecondaryClass`, `secondaryExpPool`) VALUES ({}, {}, {}, {}) "
        "ON DUPLICATE KEY UPDATE `nextSecondaryClass` = {}, `currentSecondaryClass` = {}",   // D16: an existing row's retired pool balance is left as it is
        guid,
        defaultSecondClass,
        defaultSecondClass,
        0,
        defaultSecondClass,
        defaultSecondClass);

    // The first login's pick is the character's first Secondary: it goes on the record as it is
    SyncClassRecordSecondaryForPlayer(player);
}

// The settings' secondary class onto the core's record: only for a character that had no mw_character row at this login (the stage 2 bootstrap,
// DESIGN.md 4.6) and for the first login's initial classes.  With no settings row the controller data holds the class map's default secondary,
// as every legacy check saw it.  Runs on the thread that owns the player (the world thread while it logs in, else its map thread), as the core's
// setters require
void EverQuestMod::SyncClassRecordSecondaryForPlayer(Player* player)
{
    if (player == nullptr || player->GetClassSet().loaded == false)
        return;

    uint8 secondaryEQClassID = GetOrLoadActivePlayerClassControllerData(player)->CurrentSecondClass;
    if (secondaryEQClassID == EQ_EQCLASS_NONE)
        player->ClearSecondaryClass();
    else
        player->SetSecondaryClass(MW_WORLD_NORRATH, secondaryEQClassID, secondaryEQClassID);
    // MW-DEV stage 8 chunk 8.2: a login that takes this path never runs SyncControllerFromClassRecordForPlayer, and the stand-ins need the copy
    CacheClassSetEQClassesForPlayer(player);
}

// MW-DEV stage 8 chunk 8.2 (research 12 section 9: stand-ins by the class set's EverQuest classes).  The class set's Norrath Primary, Secondary and
// Bonus, copied for PatchVisibleGearFieldsInValuesUpdate, which runs while ANOTHER player's update is built and so never reads this player's class
// set.  Thread safety: called on this player's own thread (the login's world thread, its map thread at a class set change or a switch's end), it reads
// its own class set and writes the three copies under RuntimeStateMutex; TryGetGearSwapPlayerState reads them under the same lock
void EverQuestMod::CacheClassSetEQClassesForPlayer(Player* player)
{
    if (player == nullptr || player->GetClassSet().loaded == false)
        return;
    auto norrathClassOf = [](MWActiveClass const& active) -> uint8
    {
        return (active.IsSet() == true && active.cls.world == MW_WORLD_NORRATH && active.cls.id != EQ_EQCLASS_NONE && active.cls.id <= EQ_EQCLASS_HIGHEST_ID)
            ? uint8(active.cls.id) : uint8(EQ_EQCLASS_NONE);
    };
    uint8 primaryNorrathEQClassID = norrathClassOf(player->GetPrimaryClass());
    uint8 secondaryNorrathEQClassID = norrathClassOf(player->GetSecondaryClass());
    uint8 bonusNorrathEQClassID = norrathClassOf(player->GetBonusClass());
    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    controllerData->PrimaryNorrathEQClass = primaryNorrathEQClassID;
    controllerData->SecondaryNorrathEQClass = secondaryNorrathEQClassID;
    controllerData->BonusNorrathEQClass = bonusNorrathEQClassID;
}

// The record's secondary EQ class into the controller cache (whose copy every settings upsert writes back) and, when they differed, into the settings
// mirror.  At login (atLogin: a difference is logged) and whenever the record changes.  The cache entry is only touched by the player's own thread.
// The death-held talent level is no longer read per secondary class here: it is on the Primary's class record (stage 3b-1, TODO T29)
void EverQuestMod::SyncControllerFromClassRecordForPlayer(Player* player, bool atLogin)
{
    if (player == nullptr || player->GetClassSet().loaded == false)
        return;

    uint8 recordEQClassID = GetCurrentSecondEQClassForPlayer(player);
    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);

    // MW-DEV stage 5b (chunk 5b.2): the Primary's Norrath class (EQ_EQCLASS_NONE for a WoW Primary), for the visible gear site, which reads it under
    // RuntimeStateMutex while another player's update is built.  Written on every sync (the login, every class set change and every switch's end), so a
    // Primary change that keeps the Secondary updates it too.  MW-DEV stage 8 chunk 8.2: with the Secondary's and the Bonus's
    CacheClassSetEQClassesForPlayer(player);

    if (controllerData->CurrentSecondClass == recordEQClassID && controllerData->NextSecondClass == recordEQClassID)
        return;

    if (atLogin == true)
        LOG_INFO("module.EverQuest", "EverQuestMod player {} (guid {}) had secondary EQ class {} in its settings and {} on its class record; the record holds, and the settings follow it",
            player->GetName(), player->GetGUID().GetCounter(), uint32(controllerData->CurrentSecondClass), uint32(recordEQClassID));
    controllerData->CurrentSecondClass = recordEQClassID;
    controllerData->NextSecondClass = recordEQClassID;
    WriteSecondaryClassMirrorForPlayer(player);
}

void EverQuestMod::WriteSecondaryClassMirrorForPlayer(Player* player)
{
    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);
    uint8 eqClassID = controllerData->CurrentSecondClass;
    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`) VALUES ({}, {}, {}, {}) "
        "ON DUPLICATE KEY UPDATE `currentSecondaryClass` = {}, `nextSecondaryClass` = {}",
        player->GetGUID().GetCounter(), eqClassID, eqClassID, controllerData->SecondaryExpPool, eqClassID, eqClassID);
}

// MW-DEV 18.27 old profiles: a class with no profile can still have worn items stored for it: the old Secondary Class Equipment window took gear for a class
// that was never played, and the old switch put it on when the class was first taken up.  Only the items come over; the class is as new as it was.  False
// when nothing is stored
static bool PrepareLegacyStoredItemsImport(uint32 playerGUIDCounter, uint8 eqClassID, MWClassImport& importOut)
{
    QueryResult result = CharacterDatabase.Query("SELECT `class`, `bag`, `slot`, `item` FROM `mod_everquest_character_class_inventory` WHERE `guid` = {} AND `eqclass` = {} ORDER BY `bag`, `slot`", playerGUIDCounter, uint32(eqClassID));
    if (!result)
        return false;
    importOut.itemsOnly = true;
    importOut.pairPrimary = MWClassId(MW_WORLD_AZEROTH, result->Fetch()[0].Get<uint8>());
    importOut.source = fmt::format("worn items stored for eqclass {} {}, which has no legacy profile (WoW class {})", uint32(eqClassID),
        eqClassID == EQ_EQCLASS_NONE ? std::string("None") : GetEQClassStringFromID(eqClassID), uint32(importOut.pairPrimary.id));
    do
    {
        Field* fields = result->Fetch();
        MWClassImportItem row;
        row.bag = fields[1].Get<uint32>();
        row.slot = fields[2].Get<uint8>();
        row.item = fields[3].Get<uint32>();
        importOut.items.push_back(row);
    } while (result->NextRow());
    LOG_INFO("module.EverQuest", "EverQuestMod player guid {} has {} {} to bring over", playerGUIDCounter, uint32(importOut.items.size()), importOut.source);
    return true;
}

// The legacy import (stage 3a-3, DESIGN.md B.0 and B.4), the Norrath world handler's PrepareClassImport: the core asks it for a class about to be the
// Primary or the Secondary whose profile may still be brought over (cls unset: having no Secondary, the legacy "None" profile, eqclass 0).
// Its pre-rewrite profile is its mod_everquest_characters row and the mod_everquest_character_class_* rows of the same eqclass, which are only read
// here (they stay as they are for the migration, TODO T1).  What comes over: the spells and skills the EQ class owns (the core's ownership; none
// for None), the action bars, the auras and the worn item rows (the core checks every item), and the row's level and experience.  What stays
// behind, by DESIGN.md B.4: the profile's WoW-class spells, talents, glyphs, quest log and history, pets, and the death-held talent level.
// The profile's bars, auras and gear were its combination's (its WoW class, the EQ class).  MW-DEV 18.27 old profiles (PLAN-1827-OLD): that WoW class is
// named to the core (pairPrimary), which keeps them with that pair whatever the Primary is now; before it, another Primary than that one was refused, so
// a changed Primary shut every old profile of the character.  Blocking reads on the player's map thread (a GM command's on the world thread)
bool EverQuestMod::PrepareLegacyClassImportForPlayer(Player* player, MWClassId cls, MWClassImport& importOut)
{
    if (IsEnabled == false || player == nullptr)
        return false;
    uint8 eqClassID = EQ_EQCLASS_NONE;
    if (cls.IsSet() == true)
    {
        if (cls.world != MW_WORLD_NORRATH || cls.id == EQ_EQCLASS_NONE || cls.id > EQ_EQCLASS_HIGHEST_ID)
            return false;
        eqClassID = uint8(cls.id);
    }

    uint32 playerGUIDCounter = player->GetGUID().GetCounter();
    QueryResult characterResult = CharacterDatabase.Query("SELECT `class`, `level`, `xp` FROM `mod_everquest_characters` WHERE `guid` = {} AND `eqclass` = {}", playerGUIDCounter, uint32(eqClassID));
    if (!characterResult)
        return PrepareLegacyStoredItemsImport(playerGUIDCounter, eqClassID, importOut);
    Field* characterFields = characterResult->Fetch();
    uint8 profileWOWClassID = characterFields[0].Get<uint8>();
    importOut.source = fmt::format("legacy profile eqclass {} {} (mod_everquest_characters, WoW class {})", uint32(eqClassID),
        eqClassID == EQ_EQCLASS_NONE ? std::string("None") : GetEQClassStringFromID(eqClassID), uint32(profileWOWClassID));

    importOut.pairPrimary = MWClassId(MW_WORLD_AZEROTH, profileWOWClassID);

    if (eqClassID != EQ_EQCLASS_NONE)
    {
        importOut.hasLevel = true;
        importOut.level = characterFields[1].Get<uint8>();
        importOut.xp = characterFields[2].Get<uint32>();
    }

    uint32 spellRowCount = 0;
    uint32 skillRowCount = 0;
    if (eqClassID != EQ_EQCLASS_NONE)
    {
        if (QueryResult result = CharacterDatabase.Query("SELECT `spell`, `specMask` FROM `mod_everquest_character_class_spell` WHERE `guid` = {} AND `eqclass` = {} ORDER BY `spell`", playerGUIDCounter, uint32(eqClassID)))
        {
            do
            {
                Field* fields = result->Fetch();
                ++spellRowCount;
                MWClassImportSpell row;
                row.spell = fields[0].Get<uint32>();
                row.specMask = fields[1].Get<uint8>();
                if (sMWClassMgr->ClassOwnsSpell(cls, row.spell) == true)
                    importOut.spells.push_back(row);
            } while (result->NextRow());
        }
        if (QueryResult result = CharacterDatabase.Query("SELECT `skill`, `value`, `max` FROM `mod_everquest_character_class_skills` WHERE `guid` = {} AND `eqclass` = {} ORDER BY `skill`", playerGUIDCounter, uint32(eqClassID)))
        {
            do
            {
                Field* fields = result->Fetch();
                ++skillRowCount;
                MWClassImportSkill row;
                row.skill = fields[0].Get<uint16>();
                row.value = fields[1].Get<uint16>();
                row.max = fields[2].Get<uint16>();
                if (sMWClassMgr->ClassOwnsSkill(cls, row.skill) == true)
                    importOut.skills.push_back(row);
            } while (result->NextRow());
        }
    }

    if (QueryResult result = CharacterDatabase.Query("SELECT `spec`, `button`, `action`, `type` FROM `mod_everquest_character_class_action` WHERE `guid` = {} AND `eqclass` = {} ORDER BY `spec`, `button`", playerGUIDCounter, uint32(eqClassID)))
    {
        do
        {
            Field* fields = result->Fetch();
            MWClassImportAction row;
            row.spec = fields[0].Get<uint8>();
            row.button = fields[1].Get<uint8>();
            row.action = fields[2].Get<uint32>();
            row.type = fields[3].Get<uint8>();
            importOut.actions.push_back(row);
        } while (result->NextRow());
    }

    if (QueryResult result = CharacterDatabase.Query("SELECT `casterGuid`, `itemGuid`, `spell`, `effectMask`, `recalculateMask`, `stackCount`, "
        "`amount0`, `amount1`, `amount2`, `amount3`, `amount4`, `amount5`, `amount6`, `amount7`, `amount8`, `amount9`, `amount10`, `amount11`, "
        "`base_amount0`, `base_amount1`, `base_amount2`, `base_amount3`, `base_amount4`, `base_amount5`, `base_amount6`, `base_amount7`, `base_amount8`, `base_amount9`, `base_amount10`, `base_amount11`, "
        "`maxDuration`, `remainTime`, `remainCharges` FROM `mod_everquest_character_class_aura` WHERE `guid` = {} AND `eqclass` = {} ORDER BY `spell`, `casterGuid`, `itemGuid`, `effectMask`",
        playerGUIDCounter, uint32(eqClassID)))
    {
        do
        {
            Field* fields = result->Fetch();
            MWClassImportAura row;
            row.casterGuid = fields[0].Get<uint64>();
            row.itemGuid = fields[1].Get<uint64>();
            row.spell = fields[2].Get<uint32>();
            row.effectMask = fields[3].Get<uint16>();
            row.recalculateMask = fields[4].Get<uint16>();
            row.stackCount = fields[5].Get<uint8>();
            for (uint8 i = 0; i < 12; ++i)
            {
                row.amount[i] = fields[6 + i].Get<int32>();
                row.baseAmount[i] = fields[18 + i].Get<int32>();
            }
            row.maxDuration = fields[30].Get<int32>();
            row.remainTime = fields[31].Get<int32>();
            row.remainCharges = fields[32].Get<uint8>();
            importOut.auras.push_back(row);
        } while (result->NextRow());
    }

    // The legacy table's primary key is the item, so no other legacy profile row can name an item named here
    if (QueryResult result = CharacterDatabase.Query("SELECT `bag`, `slot`, `item` FROM `mod_everquest_character_class_inventory` WHERE `guid` = {} AND `eqclass` = {} ORDER BY `bag`, `slot`", playerGUIDCounter, uint32(eqClassID)))
    {
        do
        {
            Field* fields = result->Fetch();
            MWClassImportItem row;
            row.bag = fields[0].Get<uint32>();
            row.slot = fields[1].Get<uint8>();
            row.item = fields[2].Get<uint32>();
            importOut.items.push_back(row);
        } while (result->NextRow());
    }

    LOG_INFO("module.EverQuest", "EverQuestMod player {} (guid {}) has a {} to bring over: level {}, {} of {} spell rows and {} of {} skill rows the class owns, {} action rows, {} aura rows, {} worn item rows",
        player->GetName(), playerGUIDCounter, importOut.source, uint32(importOut.level), uint32(importOut.spells.size()), spellRowCount, uint32(importOut.skills.size()), skillRowCount,
        uint32(importOut.actions.size()), uint32(importOut.auras.size()), uint32(importOut.items.size()));
    return true;
}

// A Norrath class leaves the set (the switch engine, the player's map thread, before the character is saved for it): what it was doing ends as at a
// logout.  A borrowed mentorship level is handed back before the save.  Idempotent, so the Secondary and the Bonus leaving together do no harm
void EverQuestMod::HandleNorrathClassDeactivatedForPlayer(Player* player, uint8 /*slot*/, MWClassId /*cls*/)
{
    if (IsEnabled == false || player == nullptr)
        return;
    EndMentorshipForPlayer(player, "you changed class", true);
    if (ConfigPlayerLevelCap != 0)
        ProcessLevelCapStateForPlayer(player);
    StopTrackingForPlayer(player, false);
    ClearEQCastTimeForPlayer(player);
}

// A Norrath class enters the set, the character already holding its rows.  A secondary class taken on for the first time is owed its start items
// (pendingStartItemEQClass, a settings column; the refresh that ends the switch hands them over, or a later login if the bags are full).  The
// start-item grant used to key on the legacy table (DoesSavedClassDataExistForPlayer); the core's record state decides it now
void EverQuestMod::HandleNorrathClassActivatedForPlayer(Player* player, uint8 slot, MWClassId cls, bool firstTime)
{
    if (IsEnabled == false || player == nullptr)
        return;
    SyncControllerFromClassRecordForPlayer(player, false);
    // MW-DEV stage 5b (chunk 5b.2, D78): the Primary slot too (a picked class, unlike the Bonus, D27).  Its autolearn comes from the
    // switch's refresh (RefreshPlayerAfterSecondaryClassChange), through the class list
    if (firstTime == true && (slot == MW_CLASS_SLOT_SECONDARY || slot == MW_CLASS_SLOT_PRIMARY)
        && PlayerClassStartItemWOWIDsByEQClassID.find(uint8(cls.id)) != PlayerClassStartItemWOWIDsByEQClassID.end())
    {
        // Research 18 chunk 18.5 (design check F1): the first login of a set made at creation already gave this class its start items (OnPlayerLogin's
        // first-login block, just before the core's Player::ActivateClassesMadeAtCreate), so nothing is owed: a pending class would give an item the player
        // used, sold or destroyed back at the next login
        if (WereFirstLoginStartItemsGivenForPlayer(player, uint8(cls.id)) == true)
        {
            LOG_INFO("module.EverQuest", "EverQuestMod player {} (guid {}): EQ class {} activated at the first login, its start items already given this login",
                player->GetName(), player->GetGUID().GetCounter(), uint32(cls.id));
            return;
        }
        SetPendingStartItemEQClassForPlayer(player, uint8(cls.id));
    }
}

// The switch engine is done (MWClassSwitchOutcome): the controller cache follows the record; a switch that went through gets the module's share of a
// login (RefreshPlayerAfterSecondaryClassChange, before the core tells the client); one that did not reach the database gets back what
// HandleNorrathClassDeactivatedForPlayer ended.  The class page is told in every case (after a switch, from OnPlayerClassSetChanged)
void EverQuestMod::HandleNorrathClassSwitchEndedForPlayer(Player* player, uint8 outcome)
{
    if (IsEnabled == false || player == nullptr)
        return;
    SyncControllerFromClassRecordForPlayer(player, false);
    // Research 34 (34-A3 C2, D1853, L4): EverQuest AA level points of the classes the switch seated (idempotent; OnPlayerClassSetChanged runs it too)
    if (player->GetSession() != nullptr && player->GetSession()->PlayerLogout() == false)
        EverQuestAA->SyncAALevelPoints(player, "class switch end");
    // C4 (D1624, L4): the spells of a class no longer seated taken back, the carriers the switch took off put back (idempotent)
    EverQuestAA->RefreshAAEffects(player, "class switch end");
    if (outcome == MW_CLASS_SWITCH_SWITCHED)
    {
        RefreshPlayerAfterSecondaryClassChange(player);
        return;
    }
    if (outcome == MW_CLASS_SWITCH_NOT_COMMITTED)
        ClearEQCastTimeForPlayer(player);
    if (player->GetSession() != nullptr && player->GetSession()->PlayerLogout() == false)
        SendClassInfoAddonMessageToPlayer(player);
}

map<string, EverQuestPlayerClassInfoItem> EverQuestMod::GetPlayerClassInfoByClassNameForPlayer(Player* player)
{
    map<string, EverQuestPlayerClassInfoItem> playerClassInfoByClass;

    // Get levels for classes first, and populate the base list
    map<uint8, uint8> classLevelsByClass = GetClassLevelsByClassForPlayer(player);
    for (auto& curClassLevel : classLevelsByClass)
    {
        EverQuestPlayerClassInfoItem curClassInfo;
        curClassInfo.ClassID = curClassLevel.first;
        curClassInfo.ClassName = GetEQClassStringFromID(curClassInfo.ClassID);
        curClassInfo.Level = curClassLevel.second;
        playerClassInfoByClass.insert(pair<string, EverQuestPlayerClassInfoItem>(curClassInfo.ClassName, curClassInfo));
    }

    return playerClassInfoByClass;
}

// The level of each secondary EQ class the character has (the EQ class page, .class info, the Adventurer level snapshot).  Since stage 3a-2 the core's
// class record is the source (mw_character_class, world Norrath, as the class set holds it); a legacy profile not brought over yet keeps the level of
// its mod_everquest_characters row, read only.  Each is the class's own (real) level, the active secondary class's too (stage 3b-1): what it plays at
// is GetEarnedLevelForPlayerEQClass
map<uint8, uint8> EverQuestMod::GetClassLevelsByClassForPlayer(Player* player)
{
    map<uint8, uint8> levelsByClass;
    QueryResult classQueryResult = CharacterDatabase.Query("SELECT `eqclass`, `level` FROM mod_everquest_characters WHERE guid = {}", player->GetGUID().GetCounter());
    if (classQueryResult)
    {
        do
        {
            Field* fields = classQueryResult->Fetch();
            levelsByClass[fields[0].Get<uint8>()] = fields[1].Get<uint8>();
        } while (classQueryResult->NextRow());
    }

    for (MWClassRecordRow const& row : player->GetClassSet().records)
        if (row.world == MW_WORLD_NORRATH && row.key != EQ_EQCLASS_NONE && row.key <= EQ_EQCLASS_HIGHEST_ID)
            levelsByClass[uint8(row.key)] = row.level;

    // The active secondary class's own level (before its record row is made, at the stage 2 bootstrap, that is the character's)
    uint8 secondEQClassID = GetCurrentSecondEQClassForPlayer(player);
    if (secondEQClassID != EQ_EQCLASS_NONE && player->GetClassRealLevel(MW_CLASS_SLOT_SECONDARY) != 0)
        levelsByClass[secondEQClassID] = player->GetClassRealLevel(MW_CLASS_SLOT_SECONDARY);
    // MW-DEV stage 5b (chunk 5b.2): a Norrath Primary's own level is the character's (its record holds it only from the next save)
    MWActiveClass const& primary = player->GetPrimaryClass();
    if (player->GetClassSet().loaded == true && primary.IsSet() == true && primary.cls.world == MW_WORLD_NORRATH && primary.cls.id <= EQ_EQCLASS_HIGHEST_ID
        && player->GetClassRealLevel(MW_CLASS_SLOT_PRIMARY) != 0)
        levelsByClass[uint8(primary.cls.id)] = player->GetClassRealLevel(MW_CLASS_SLOT_PRIMARY);
    return levelsByClass;
}

// T1380: the pre-rewrite class profiles into memory.  Called from OnPlayerLoadFromDB (the world thread; one read by guid), before the first class set and
// class book are sent
void EverQuestMod::LoadOldClassProfilesForPlayer(Player* player)
{
    std::map<uint8, EverQuestOldClassProfile>& profiles = player->CustomData.GetDefault<EverQuestOldClassProfilesState>(EQ_PLAYER_CUSTOMDATA_OLDCLASSPROFILES)->ProfileByEQClassID;
    profiles.clear();
    QueryResult result = CharacterDatabase.Query("SELECT `eqclass`, `level`, `xp` FROM `mod_everquest_characters` WHERE `guid` = {}", player->GetGUID().GetCounter());
    if (!result)
        return;
    do
    {
        Field* fields = result->Fetch();
        uint8 eqClassID = fields[0].Get<uint8>();
        if (eqClassID == EQ_EQCLASS_NONE || eqClassID > EQ_EQCLASS_HIGHEST_ID)
            continue;
        EverQuestOldClassProfile profile;
        profile.Level = std::max<uint8>(fields[1].Get<uint8>(), 1);     // As the import takes it (Player::_PerformClassSwitch)
        profile.Experience = fields[2].Get<uint32>();
        profiles[eqClassID] = profile;
    } while (result->NextRow());
}

// T1380: the pre-rewrite profile that the class would still be brought over from when it is next taken up, or nullptr.  A class record with an import mark
// (MW_CHARACTER_CLASS_FLAGS_MARKED: brought over, or begun under the class system) never reads its old profile again (MWClassRecordState::CanStillImport).
// Memory only
EverQuestOldClassProfile const* EverQuestMod::GetWaitingOldClassProfile(Player* player, uint8 eqClassID) const
{
    if (player->GetClassSet().loaded == false)
        return nullptr;
    EverQuestOldClassProfilesState* state = player->CustomData.Get<EverQuestOldClassProfilesState>(EQ_PLAYER_CUSTOMDATA_OLDCLASSPROFILES);
    if (state == nullptr)
        return nullptr;
    auto profileIt = state->ProfileByEQClassID.find(eqClassID);
    if (profileIt == state->ProfileByEQClassID.end())
        return nullptr;
    MWClassRecordRow const* record = player->GetClassRecord(MW_WORLD_NORRATH, eqClassID);
    if (record != nullptr && (record->flags & MW_CHARACTER_CLASS_FLAGS_MARKED) != 0)
        return nullptr;
    return &profileIt->second;
}

// T1374: every class with an old profile still to be brought over and no record yet (one with a record is in the book already, at its record's level).
// Memory only
void EverQuestMod::AddOldClassProfilesToClassBook(Player* player, MWClassBook& book) const
{
    EverQuestOldClassProfilesState* state = player->CustomData.Get<EverQuestOldClassProfilesState>(EQ_PLAYER_CUSTOMDATA_OLDCLASSPROFILES);
    if (state == nullptr)
        return;
    for (auto const& profilePair : state->ProfileByEQClassID)
    {
        if (GetWaitingOldClassProfile(player, profilePair.first) == nullptr || player->GetClassRecord(MW_WORLD_NORRATH, profilePair.first) != nullptr)
            continue;
        MWClassBook::SetAside entry;
        entry.world = MW_WORLD_NORRATH;
        entry.classId = profilePair.first;
        entry.key = profilePair.first;
        entry.level = profilePair.second.Level;
        entry.xp = profilePair.second.Experience;
        book.setAside.push_back(entry);
    }
}

// The auras that stay on a character through a secondary class switch (like gate tether).  The database move and the player object both go by this
std::unordered_set<uint32> EverQuestMod::GetAuraSpellIDsKeptOnSecondaryClassSwitch()
{
    std::unordered_set<uint32> keptSpellIDs;
    for (auto const& spellPair : SpellDataBySpellID)
    {
        if (spellPair.second.AuraStaysOnSecondaryClassSwitch == true)
            keptSpellIDs.insert(spellPair.second.SpellID);
    }

    // Make certain that the adventurer aura is never missed in retention
    if (ConfigSystemAdventurerAuraSpellID != 0)
        keptSpellIDs.insert(ConfigSystemAdventurerAuraSpellID);
    return keptSpellIDs;
}

// What OnPlayerLogin does for the parts of a character that come and go with the secondary class, for one who has just changed class in the world
void EverQuestMod::RefreshPlayerAfterSecondaryClassChange(Player* player)
{
    // The equipment is the new class's, so clean up auras, and put the right light source aura on.  MW-DEV stage 8 chunk 8.5b: and the worn range
    // focus aura, which the switch's reload took off with every aura (seen with a Face item in effect; an item in a stock slot lost it the same way)
    RemoveOrphanedItemEquipAurasForPlayer(player);
    RefreshItemFocusRangeAuraForPlayer(player);
    RefreshCarriedLightForPlayer(player);

    // Give players the ability to see invis vs undead
    if (ConfigSystemInvisVsUndeadDetectSpellID != 0 && player->HasAura(ConfigSystemInvisVsUndeadDetectSpellID) == false)
        player->CastSpell(player, ConfigSystemInvisVsUndeadDetectSpellID, true);

    // Catch any level that was reached without Player::GiveLevel, which is the only thing that updates the criteria behind the "Level 10" through "Level 60" achievements
    player->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_REACH_LEVEL);

    // The login grants this by the character's WoW class, which a Primary change changes, so a switch gives what the next login would
    GrantStartAchievementIfMissing(player);

    ApplyAdventurerAuraStateOnLogin(player);

    if (ConfigBardMaxConcurrentSongs != 0)
    {
        deque<uint32>* queue = nullptr;
        {
            std::lock_guard<std::mutex> lock(RuntimeStateMutex);
            queue = &PlayerCasterConcurrentBardSongs[player->GetGUID()];
        }
        queue->clear();
        for (auto const& itr : player->GetAppliedAuras())
        {
            uint32 spellID = itr.second->GetBase()->GetId();
            if (IsSpellAnEQBardSong(spellID) == true)
                queue->push_back(spellID);
        }
    }

    // Death knights that skip the Ebon Hold chain still need its final quest for the dungeon finder, and each class has its own quests
    GrantDeathKnightDungeonFinderQuestIfNeeded(player);

    // Autolearning is based on EQ classes (primary and secondary)
    ApplyAutoLearnedClassSkillsAndSpells(player);
    AddMasterTotemForShaman(player);

    // A secondary class taken on for the first time has its start items waiting
    GrantPendingClassStartItemsForPlayer(player);

    // An illusion left with the old class's auras
    ClearStaleMirrorImageFlagForPlayer(player);

    // Auras and quests changed, and both feed the temporary faction reactions and the faction gated quests
    RecalculateTemporaryFactionReactionsForPlayer(player);
    QueueFactionGatedQuestRefreshForPlayer(player->GetGUID());

    // The bear form and the armor it was holding back are both gone
    RefreshBearFormArmorShiftForPlayer(player);

    // The cast speed helper and the instant flag start clean
    ClearEQCastTimeForPlayer(player);

    // Track range goes by class and level
    HandleTrackingRangeChangeForPlayer(player);

    // Discipline reuse goes by level, which a Primary change changes, and the spell tooltips show it
    SendDisciplineReusesToPlayer(player);

    // An auction search answered for the old class would be repeated from its results
    ClearAuctionSearchScanForPlayer(player);

    // What a group works out from its members as they come online
    if (Group* group = player->GetGroup())
        group->ResetMaxEnchantingLevel();

    // Players who see stand-in gear for this character are shown it by class, slot by slot as each is sent, so send them all
    for (uint8 equipSlot = EQUIPMENT_SLOT_START; equipSlot < EQUIPMENT_SLOT_END; ++equipSlot)
        player->ForceValuesUpdateAtIndex(PLAYER_VISIBLE_ITEM_1_ENTRYID + (equipSlot * 2));
}

// Every mod table record with this player guid, appended to the core's own delete transaction (OnPlayerDeleteFromDB): it runs on every
// final delete (the client's, .character erase, .character deleted delete, the startup purge of old deleted characters, an account
// delete), and not when CharDelete.Method 1 only unlinks a character, so a restore keeps its EverQuest data.  DB statements only: the
// startup purge runs before the module's data is loaded (H1, EQ-H1)
void EverQuestMod::AppendPlayerDeleteStatements(CharacterDatabaseTransaction transaction, uint32 playerGUID)
{
    transaction->Append("DELETE FROM mod_everquest_characters WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_talent WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_aura WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_light_source WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_spell WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_skills WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_action WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_glyphs WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_inventory WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_settings WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_item_enchant_memory WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_queststatus WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_class_queststatus_rewarded WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM character_pet WHERE owner = 0 AND eq_owner = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_death_talent_level WHERE guid = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_pet_death_talent_level WHERE owner = {}", playerGUID);
    transaction->Append("DELETE FROM mod_everquest_character_adventurer_loss WHERE guid = {}", playerGUID);
    // Research 34 (34-A3): the EverQuest AA rows, only when their tables exist (probed once; the startup purge comes before any module data)
    EverQuestAA->AppendPlayerDeleteStatements(transaction, playerGUID);
}

// The runtime state kept for a character, dropped when it is deleted (memory only; safe before anything is loaded and safe twice)
bool EverQuestMod::PerformPlayerDelete(ObjectGuid guid)
{
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestPlayerControllerData>::iterator controllerDataIt = ActivePlayerClassControllerDataByGUID.find(guid);
        if (controllerDataIt != ActivePlayerClassControllerDataByGUID.end())
        {
            NoteControllerMentorshipRoleChange(controllerDataIt->second.MentorshipRole, EQ_MENTORSHIP_ROLE_NONE);   // T799
            ActivePlayerClassControllerDataByGUID.erase(controllerDataIt);
        }
        MentorshipStatesByPlayerGUID.erase(guid);
        MentorshipRequestsByTargetGUID.erase(guid);
        MentorshipStateCount.store(static_cast<uint32>(MentorshipStatesByPlayerGUID.size()));
        PendingEquipmentStorageCommitMSByGUID.erase(guid);
    }
    {
        std::lock_guard<std::mutex> lock(PendingStorageTransactionMutex);
        PendingStorageTransactionCallbacksByGUID.erase(guid);
    }
    return true;
}

std::string GetEQClassStringFromID(uint8 classID)
{
    switch (classID)
    {
    case EQ_EQCLASS_WARRIOR:        return "Warrior (WAR)";
    case EQ_EQCLASS_CLERIC:         return "Cleric (CLR)";
    case EQ_EQCLASS_PALADIN:        return "Paladin (PAL)";
    case EQ_EQCLASS_RANGER:         return "Ranger (RNG)";
    case EQ_EQCLASS_SHADOWKNIGHT:   return "Shadow Knight (SHD)";
    case EQ_EQCLASS_DRUID:          return "Druid (DRU)";
    case EQ_EQCLASS_MONK:           return "Monk (MNK)";
    case EQ_EQCLASS_BARD:           return "Bard (BRD)";
    case EQ_EQCLASS_ROGUE:          return "Rogue (ROG)";
    case EQ_EQCLASS_SHAMAN:         return "Shaman (SHM)";
    case EQ_EQCLASS_NECROMANCER:    return "Necromancer (NEC)";
    case EQ_EQCLASS_WIZARD:         return "Wizard (WIZ)";
    case EQ_EQCLASS_MAGICIAN:       return "Magician (MAG)";
    case EQ_EQCLASS_ENCHANTER:      return "Enchanter (ENC)";
    case EQ_EQCLASS_BEASTLORD:      return "Beastlord (BST)";
    default:                        return "None";
    }
}

std::string GetEQClassCommandNameFromID(uint8 classID)
{
    switch (classID)
    {
    case EQ_EQCLASS_WARRIOR:        return "warrior";
    case EQ_EQCLASS_CLERIC:         return "cleric";
    case EQ_EQCLASS_PALADIN:        return "paladin";
    case EQ_EQCLASS_RANGER:         return "ranger";
    case EQ_EQCLASS_SHADOWKNIGHT:   return "shadowknight";
    case EQ_EQCLASS_DRUID:          return "druid";
    case EQ_EQCLASS_MONK:           return "monk";
    case EQ_EQCLASS_BARD:           return "bard";
    case EQ_EQCLASS_ROGUE:          return "rogue";
    case EQ_EQCLASS_SHAMAN:         return "shaman";
    case EQ_EQCLASS_NECROMANCER:    return "necromancer";
    case EQ_EQCLASS_WIZARD:         return "wizard";
    case EQ_EQCLASS_MAGICIAN:       return "magician";
    case EQ_EQCLASS_ENCHANTER:      return "enchanter";
    case EQ_EQCLASS_BEASTLORD:      return "beastlord";
    default:                        return "none";
    }
}

// Sends the player's EQ class state to the client UI (the EQ Class character tab) as a hidden addon message
void EverQuestMod::SendClassInfoAddonMessageToPlayer(Player* player)
{
    if (player == nullptr)
        return;

    // MW-DEV stage 5b (chunk 5b.2): the header names a Norrath Primary itself (GetDisplayPrimaryEQClassForPlayer), never its stand-in byte's base class
    uint8 displayPrimaryEQClassID = GetDisplayPrimaryEQClassForPlayer(player);
    uint8 currentSecondClass = GetCurrentSecondEQClassForPlayer(player);
    uint8 nextSecondClass = GetNextSecondEQClassForPlayer(player);
    bool setByGameMasterOnly = IsSecondaryClassSetByGameMasterOnlyForPlayer(player);
    uint8 secondaryListWOWClassID = GetSecondaryListWOWClassIDForPlayer(player);

    // Level lookup by EQ class id: each class's own level, the active secondary class's too (stage 3b-1; mirrors the ".class info" command)
    map<string, EverQuestPlayerClassInfoItem> playerClassInfoItems = GetPlayerClassInfoByClassNameForPlayer(player);
    map<uint8, uint8> levelByEQClassID;
    for (auto& playerClassInfoItem : playerClassInfoItems)
        levelByEQClassID[playerClassInfoItem.second.ClassID] = playerClassInfoItem.second.Level;
    // MW-DEV stage 3b-2: the character's own level (GetUnclampedLevel: GetLevel() unless the core's world level clamp holds it lower)
    if (currentSecondClass == EQ_EQCLASS_NONE)
        levelByEQClassID[currentSecondClass] = player->GetUnclampedLevel();

    // Format (after the "EQCLASS\t" prefix the 3.3.5 client strips):
    //   H|<baseId>|<baseName>|<currentSecondId>|<nextSecondId>|<owed>|<owed>
    //   (feed50: the pool no longer fills; the two old pool fields stay for a client from before research 37 D1967, both 0 since D16 (the pool
    //   expired unspent).  Today's client reads only the first five)
    //   ~R|<id>|<name>|<level>|<changecmd>   (one per row: None first, then each eligible secondary class)
    std::ostringstream payload;
    payload << "H|" << uint32(displayPrimaryEQClassID) << "|" << GetEQClassStringFromID(displayPrimaryEQClassID)
            << "|" << uint32(currentSecondClass) << "|" << uint32(nextSecondClass)
            << "|0|0";   // D16: the retired pool expired wholly, so nothing is owed

    for (int16 eqClassID = EQ_EQCLASS_NONE; eqClassID <= EQ_EQCLASS_HIGHEST_ID; ++eqClassID)
    {
        // None is always listed and every other class must be an eligible secondary (the class map's list, or the class matrix for a character with its
        // roles and alignment set: MW-DEV stage 2b).  MW-DEV stage 5b (chunk 5b.2, coordinator point 4): a character whose classes a game master sets
        // (a Primary of another world, roles and alignment unset) has nothing to switch to: only its current row (its Secondary, or None), and no list
        // is read, the stand-in's least of all
        if (setByGameMasterOnly == true)
        {
            if (eqClassID != currentSecondClass)
                continue;
        }
        else if (eqClassID != EQ_EQCLASS_NONE && IsEQClassEligibleSecondaryForPlayer(player, secondaryListWOWClassID, uint8(eqClassID)) == false)
            continue;

        // A class never played starts at the start level (stage 3b-1)
        uint8 level = Player::GetNewClassStartLevel(MWClassId(MW_WORLD_NORRATH, uint16(eqClassID)));
        auto levelItr = levelByEQClassID.find(static_cast<uint8>(eqClassID));
        if (levelItr != levelByEQClassID.end())
            level = levelItr->second;

        payload << "~R|" << uint32(eqClassID) << "|" << GetEQClassStringFromID(static_cast<uint8>(eqClassID))
                << "|" << uint32(level) << "|" << GetEQClassCommandNameFromID(static_cast<uint8>(eqClassID));
    }

    std::string addonMessage = "EQCLASS\t" + payload.str();
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
    player->SendDirectMessage(&data);
}

static const uint64 EQ_EQUIPSTORAGE_PENDING_EXPIRY_MS = 10000;

bool EverQuestMod::IsEquipmentStorageCommitPendingForPlayer(Player* player)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto pendingItr = PendingEquipmentStorageCommitMSByGUID.find(player->GetGUID());
    if (pendingItr == PendingEquipmentStorageCommitMSByGUID.end())
        return false;
    uint64 nowMS = uint64(GameTime::GetGameTimeMS().count());
    if (nowMS - pendingItr->second > EQ_EQUIPSTORAGE_PENDING_EXPIRY_MS)
    {
        PendingEquipmentStorageCommitMSByGUID.erase(pendingItr);
        return false;
    }
    return true;
}

void EverQuestMod::SetEquipmentStorageCommitPendingForPlayerGUID(ObjectGuid playerGUID, bool pending)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    if (pending == true)
        PendingEquipmentStorageCommitMSByGUID[playerGUID] = uint64(GameTime::GetGameTimeMS().count());
    else
        PendingEquipmentStorageCommitMSByGUID.erase(playerGUID);
}

void EverQuestMod::AppendCharacterRowLockAnchor(CharacterDatabaseTransaction& transaction, uint32 playerGUIDCounter)
{
    transaction->Append("UPDATE characters SET online = online WHERE guid = {}", playerGUIDCounter);
}

Item* EverQuestMod::LoadDetachedItemForPlayer(uint32 itemGUIDCounter, Player* player)
{
    // Never create a second live object for an item the player already holds
    if (player->GetItemByGuid(ObjectGuid::Create<HighGuid::Item>(itemGUIDCounter)) != nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod LoadDetachedItemForPlayer refused item guid {} for player guid {} because that item is already live on the player", itemGUIDCounter, player->GetGUID().GetCounter());
        return nullptr;
    }

    QueryResult queryResult = CharacterDatabase.Query("SELECT creatorGuid, giftCreatorGuid, count, duration, charges, flags, enchantments, randomPropertyId, durability, playedTime, text, itemEntry FROM item_instance WHERE guid = {}", itemGUIDCounter);
    if (!queryResult)
        return nullptr;
    Field* fields = queryResult->Fetch();
    uint32 itemEntry = fields[11].Get<uint32>();
    ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(itemEntry);
    if (itemTemplate == nullptr)
        return nullptr;
    Item* item = NewItemOrBag(itemTemplate);
    if (item->LoadFromDB(itemGUIDCounter, player->GetGUID(), fields, itemEntry) == false)
    {
        delete item;
        return nullptr;
    }
    return item;
}

// MW-DEV stage 8 chunk 8.2: the window this told of its stored equipment was removed with its commands; only the pending mark is cleared now
static void ClearEquipmentStorageCommitPendingAfterCommit(ObjectGuid playerGUID, uint8 /*eqClassID*/, bool /*commitSucceeded*/)
{
    // The commit landed (or definitively failed), so the next storage mutation may proceed
    EverQuest->SetEquipmentStorageCommitPendingForPlayerGUID(playerGUID, false);
}

void EverQuestMod::QueuePendingEquipmentStorageTransaction(Player* player, uint8 eqClassID, CharacterDatabaseTransaction& transaction)
{
    SetEquipmentStorageCommitPendingForPlayerGUID(player->GetGUID(), true);
    TransactionCallback callback = CharacterDatabase.AsyncCommitTransaction(transaction);
    callback.AfterComplete(std::bind(&ClearEquipmentStorageCommitPendingAfterCommit, player->GetGUID(), eqClassID, std::placeholders::_1));

    std::lock_guard<std::mutex> lock(PendingStorageTransactionMutex);
    PendingStorageTransactionCallbacksByGUID.erase(player->GetGUID());
    PendingStorageTransactionCallbacksByGUID.emplace(player->GetGUID(), std::move(callback));
}

void EverQuestMod::ProcessPendingEquipmentStorageTransactions()
{
    std::lock_guard<std::mutex> lock(PendingStorageTransactionMutex);
    for (auto callbackItr = PendingStorageTransactionCallbacksByGUID.begin(); callbackItr != PendingStorageTransactionCallbacksByGUID.end();)
    {
        if (callbackItr->second.InvokeIfReady() == true)
            callbackItr = PendingStorageTransactionCallbacksByGUID.erase(callbackItr);
        else
            ++callbackItr;
    }
}

void EverQuestMod::WaitForPendingEquipmentStorageCommitForPlayer(ObjectGuid playerGUID)
{
    for (uint32 waitedMS = 0; waitedMS < 5000; ++waitedMS)
    {
        {
            std::lock_guard<std::mutex> lock(PendingStorageTransactionMutex);
            auto callbackItr = PendingStorageTransactionCallbacksByGUID.find(playerGUID);
            if (callbackItr == PendingStorageTransactionCallbacksByGUID.end())
                return;
            if (callbackItr->second.InvokeIfReady() == true)
            {
                PendingStorageTransactionCallbacksByGUID.erase(callbackItr);
                return;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    LOG_ERROR("module.EverQuest", "EverQuestMod Timed out waiting on a pending equipment storage commit for player guid {}", playerGUID.GetCounter());
}
