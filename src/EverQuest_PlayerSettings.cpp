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

// Player settings kept per character and the options sent to the client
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

EverQuestPlayerControllerData EverQuestMod::GetPlayerControllerData(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    controllerData.GUID = player->GetGUID().GetCounter();
    QueryResult queryResult = CharacterDatabase.Query("SELECT nextSecondaryClass, currentSecondaryClass, secondaryExpPool, illusionFaceId, showBardPulse, issuedIllusionItemId, hideWoWGear, dungeonMode, adventurerDisqualified, deathExpLost, deathExpRestGranted, deathExpLostClass, hailWindowOnRightClick, showDispelMessage, dispelMessageColor, pendingStartItemEQClass, mentorshipRole, mentorshipRealLevel, mentorshipRealExp, mentorshipBankedProgress, druidFormBear, druidFormCat, druidFormTravel, druidFormTree, druidFormMoonkin, mentorshipPetNumber, mentorshipPetLevel, moveWhileCasting, showMezBreakMessage, mountInertia FROM mod_everquest_character_settings WHERE guid = {}", player->GetGUID().GetCounter());
    if (!queryResult || queryResult->GetRowCount() == 0)
    {
        const EverQuestClassMap classMap = GetClassMapForWOWClassID(player->getClass());
        controllerData.MoveWhileCasting = true;
        controllerData.MountInertia = true;
        controllerData.CurrentSecondClass = classMap.EQClassIDDefaultSecond;
        controllerData.NextSecondClass = classMap.EQClassIDDefaultSecond;
        controllerData.SecondaryExpPool = 0;
        controllerData.IllusionFaceID = 0;
        controllerData.ShowBardPulse = true;
        controllerData.IssuedIllusionItemID = 0;
        controllerData.HideWoWGear = false;
        controllerData.DungeonModeInstanced = false;
        controllerData.HailWindowOnRightClick = false;
        controllerData.ShowDispelMessage = false;
        controllerData.DispelMessageColor = EQ_DISPEL_MESSAGE_DEFAULT_COLOR;
        controllerData.ShowMezBreakMessage = true;
        controllerData.AdventurerDisqualified = false;
        controllerData.DeathExpLost = 0;
        controllerData.DeathExpRestGranted = 0;
        controllerData.DeathExpLostSecondaryClass = 0;
        controllerData.PendingStartItemEQClass = EQ_EQCLASS_NONE;
        controllerData.MentorshipRole = EQ_MENTORSHIP_ROLE_NONE;
        controllerData.MentorshipRealLevel = 0;
        controllerData.MentorshipRealExperience = 0;
        controllerData.MentorshipBankedProgress = 0.0f;
        controllerData.MentorshipPetNumber = 0;
        controllerData.MentorshipPetRealLevel = 0;
        controllerData.DruidFormBear = EQ_DRUID_FORM_BEAR_FACTION_DEFAULT;
        controllerData.DruidFormCat = EQ_DRUID_FORM_CAT_FACTION_DEFAULT;
        controllerData.DruidFormTravel = EQ_DRUID_FORM_TRAVEL_AZEROTH_CHEETAH;
        controllerData.DruidFormTree = EQ_DRUID_FORM_TREE_AZEROTH_TREANT;
        controllerData.DruidFormMoonkin = EQ_DRUID_FORM_MOONKIN_ON;
    }
    else
    {
        Field* fields = queryResult->Fetch();
        controllerData.CurrentSecondClass = fields[1].Get<uint8>();

        // A change only exists while its cast is running, so one on record was never carried out (it used to wait for a logout)
        controllerData.NextSecondClass = controllerData.CurrentSecondClass;
        controllerData.SecondaryExpPool = fields[2].Get<uint32>();
        controllerData.IllusionFaceID = (uint32)std::max(0, fields[3].Get<int32>());
        controllerData.ShowBardPulse = fields[4].Get<bool>();
        controllerData.IssuedIllusionItemID = fields[5].Get<uint32>();
        controllerData.HideWoWGear = fields[6].Get<bool>();
        controllerData.DungeonModeInstanced = fields[7].Get<bool>();
        controllerData.AdventurerDisqualified = fields[8].Get<bool>();
        controllerData.DeathExpLost = fields[9].Get<uint32>();
        controllerData.DeathExpRestGranted = fields[10].Get<uint32>();
        controllerData.DeathExpLostSecondaryClass = fields[11].Get<uint8>();
        controllerData.HailWindowOnRightClick = fields[12].Get<bool>();
        controllerData.ShowDispelMessage = fields[13].Get<bool>();
        controllerData.DispelMessageColor = fields[14].Get<uint32>() & 0xFFFFFF;
        controllerData.PendingStartItemEQClass = fields[15].Get<uint8>();
        controllerData.MentorshipRole = fields[16].Get<uint8>();
        controllerData.MentorshipRealLevel = fields[17].Get<uint8>();
        controllerData.MentorshipRealExperience = fields[18].Get<uint32>();
        controllerData.MentorshipBankedProgress = fields[19].Get<float>();

        // A value that no longer names one of the options (an option removed since it was saved) falls back to the default look
        controllerData.DruidFormBear = std::min<uint8>(fields[20].Get<uint8>(), EQ_DRUID_FORM_BEAR_MAX);
        controllerData.DruidFormCat = std::min<uint8>(fields[21].Get<uint8>(), EQ_DRUID_FORM_CAT_MAX);
        controllerData.DruidFormTravel = std::min<uint8>(fields[22].Get<uint8>(), EQ_DRUID_FORM_TRAVEL_MAX);
        controllerData.DruidFormTree = std::min<uint8>(fields[23].Get<uint8>(), EQ_DRUID_FORM_TREE_MAX);
        controllerData.DruidFormMoonkin = std::min<uint8>(fields[24].Get<uint8>(), EQ_DRUID_FORM_MOONKIN_MAX);

        controllerData.MentorshipPetNumber = fields[25].Get<uint32>();
        controllerData.MentorshipPetRealLevel = fields[26].Get<uint8>();
        controllerData.MoveWhileCasting = fields[27].Get<bool>();
        controllerData.ShowMezBreakMessage = fields[28].Get<bool>();
        controllerData.MountInertia = fields[29].Get<bool>();
    }

    // The death-held talent level is not part of this: it is on the Primary's class record (stage 3b-1, TODO T29; CarryLegacyDeathTalentLevelForPlayer)
    return controllerData;
}

uint32 EverQuestMod::GetSecondaryExpPoolForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->SecondaryExpPool;
}

uint32 EverQuestMod::AddToSecondaryExpPoolForPlayer(Player* player, uint32 grantedExp)
{
    if (ConfigSecondaryExpPoolGainPercent <= 0.0f)
        return 0;

    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(player);

    uint32 gain = static_cast<uint32>(static_cast<float>(grantedExp) * (ConfigSecondaryExpPoolGainPercent * 0.01f));
    if (gain == 0)
        return 0;

    // Clamp to the configured maximum pool size
    if (controllerData.SecondaryExpPool >= ConfigSecondaryExpPoolMaxPooled)
        return 0;
    uint32 room = ConfigSecondaryExpPoolMaxPooled - controllerData.SecondaryExpPool;
    if (gain > room)
        gain = room;

    controllerData.SecondaryExpPool += gain;
    SaveSecondaryExpPoolForPlayer(player);
    return gain;
}

// 34-A3 C2 (review M1): the pool's row in the caller's transaction, beside the AA row its credit changed
void EverQuestMod::AppendSecondaryExpPoolSaveForPlayer(Player* player, CharacterDatabaseTransaction trans)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    trans->Append("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`) VALUES ({}, {}, {}, {}) ON DUPLICATE KEY UPDATE `secondaryExpPool` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.SecondaryExpPool);
}

void EverQuestMod::SaveSecondaryExpPoolForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`) VALUES ({}, {}, {}, {}) ON DUPLICATE KEY UPDATE `secondaryExpPool` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.SecondaryExpPool);
}

uint32 EverQuestMod::GetIllusionFaceIDForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->IllusionFaceID;
}

// 29-E2c: GetIllusionFaceIDForPlayer without its database read on a cold cache, for the callers that must stay memory only (the Ability Link
// apparition's look); 0 (the race's default face) when the controller data is not cached.  OnPlayerLogin warms it
uint32 EverQuestMod::GetCachedIllusionFaceIDForPlayer(Player* player)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
    if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
        return 0;
    return controllerDataIt->second.IllusionFaceID;
}

void EverQuestMod::SetIllusionFaceIDForPlayer(Player* player, uint32 faceID)
{
    GetOrLoadActivePlayerClassControllerData(player)->IllusionFaceID = faceID;
    SaveIllusionFaceIDForPlayer(player);
}

void EverQuestMod::SaveIllusionFaceIDForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `illusionFaceId`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `illusionFaceId` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.IllusionFaceID,
        controllerData.IllusionFaceID);
}

bool EverQuestMod::GetShowBardPulseForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->ShowBardPulse;
}

void EverQuestMod::SetShowBardPulseForPlayer(Player* player, bool showBardPulse)
{
    GetOrLoadActivePlayerClassControllerData(player)->ShowBardPulse = showBardPulse;
    SaveShowBardPulseForPlayer(player);
}

void EverQuestMod::SaveShowBardPulseForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `showBardPulse`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `showBardPulse` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.ShowBardPulse == true ? 1 : 0,
        controllerData.ShowBardPulse == true ? 1 : 0);
}

bool EverQuestMod::GetHideWoWGearForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->HideWoWGear;
}

void EverQuestMod::SetHideWoWGearForPlayer(Player* player, bool hideWoWGear)
{
    GetOrLoadActivePlayerClassControllerData(player)->HideWoWGear = hideWoWGear;
    SaveHideWoWGearForPlayer(player);
}

void EverQuestMod::SaveHideWoWGearForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `hideWoWGear`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `hideWoWGear` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.HideWoWGear == true ? 1 : 0,
        controllerData.HideWoWGear == true ? 1 : 0);
}

bool EverQuestMod::GetDungeonModeInstancedForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->DungeonModeInstanced;
}

void EverQuestMod::SetDungeonModeInstancedForPlayer(Player* player, bool dungeonModeInstanced)
{
    GetOrLoadActivePlayerClassControllerData(player)->DungeonModeInstanced = dungeonModeInstanced;
    SaveDungeonModeInstancedForPlayer(player);
}

void EverQuestMod::SaveDungeonModeInstancedForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `dungeonMode`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `dungeonMode` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.DungeonModeInstanced == true ? 1 : 0,
        controllerData.DungeonModeInstanced == true ? 1 : 0);
}

void EverQuestMod::SendDungeonModeStateToPlayer(Player* player, bool showChatMessage)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    bool isInstanced = GetDungeonModeInstancedForPlayer(player);
    if (showChatMessage == true)
    {
        if (isInstanced == true)
            ChatHandler(player->GetSession()).PSendSysMessage("EQ Dungeon Mode is set to |cff4CFF00Instanced|r, so entering an EverQuest dungeon makes a private copy for you and your group.");
        else
            ChatHandler(player->GetSession()).PSendSysMessage("EQ Dungeon Mode is set to |cff4CFF00Shared World|r, so EverQuest dungeons are the shared world versions everyone else is in.");
    }

    std::string addonMessage = "EQDUNGEONMODE\t" + std::string(isInstanced == true ? "1" : "0");
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
    player->GetSession()->SendPacket(&data);
}

bool EverQuestMod::GetHailWindowOnRightClickForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->HailWindowOnRightClick;
}

void EverQuestMod::SetHailWindowOnRightClickForPlayer(Player* player, bool hailWindowOnRightClick)
{
    GetOrLoadActivePlayerClassControllerData(player)->HailWindowOnRightClick = hailWindowOnRightClick;
    SaveHailWindowOnRightClickForPlayer(player);
}

void EverQuestMod::SaveHailWindowOnRightClickForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `hailWindowOnRightClick`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `hailWindowOnRightClick` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.HailWindowOnRightClick == true ? 1 : 0,
        controllerData.HailWindowOnRightClick == true ? 1 : 0);
}

bool EverQuestMod::TryGetHailWindowOnRightClickForPlayer(Player* player, bool& hailWindowOnRightClick)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
    if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
        return false;
    hailWindowOnRightClick = controllerDataIt->second.HailWindowOnRightClick;
    return true;
}

bool EverQuestMod::GetMoveWhileCastingForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->MoveWhileCasting;
}

void EverQuestMod::SetMoveWhileCastingForPlayer(Player* player, bool moveWhileCasting)
{
    GetOrLoadActivePlayerClassControllerData(player)->MoveWhileCasting = moveWhileCasting;
    SaveMoveWhileCastingForPlayer(player);
    RefreshMoveWhileCastingStateForPlayer(player);
}

void EverQuestMod::RefreshMoveWhileCastingStateForPlayer(Player* player)
{
    if (player == nullptr)
        return;
    bool moveWhileCasting = GetMoveWhileCastingForPlayer(player);
    player->CustomData.GetDefault<EverQuestPlayerMoveWhileCastingState>(EQ_PLAYER_CUSTOMDATA_MOVEWHILECASTING)->Enabled = moveWhileCasting;
}

void EverQuestMod::SaveMoveWhileCastingForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `moveWhileCasting`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `moveWhileCasting` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.MoveWhileCasting == true ? 1 : 0,
        controllerData.MoveWhileCasting == true ? 1 : 0);
}

bool EverQuestMod::IsMoveWhileCastingEnabledForPlayer(Player* player)
{
    EverQuestPlayerMoveWhileCastingState* state = player->CustomData.Get<EverQuestPlayerMoveWhileCastingState>(EQ_PLAYER_CUSTOMDATA_MOVEWHILECASTING);
    if (state == nullptr)
        return true;
    return state->Enabled;
}

bool EverQuestMod::GetMountInertiaForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->MountInertia;
}

void EverQuestMod::SetMountInertiaForPlayer(Player* player, bool mountInertia)
{
    GetOrLoadActivePlayerClassControllerData(player)->MountInertia = mountInertia;
    SaveMountInertiaForPlayer(player);
    RefreshMountInertiaStateForPlayer(player);
}

void EverQuestMod::RefreshMountInertiaStateForPlayer(Player* player)
{
    if (player == nullptr)
        return;
    bool mountInertia = GetMountInertiaForPlayer(player);
    player->CustomData.GetDefault<EverQuestPlayerMountInertiaState>(EQ_PLAYER_CUSTOMDATA_MOUNTINERTIA)->Enabled = mountInertia;
}

void EverQuestMod::SaveMountInertiaForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `mountInertia`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `mountInertia` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.MountInertia == true ? 1 : 0,
        controllerData.MountInertia == true ? 1 : 0);
}

// Read on the map thread (the casting slow), so it comes from the copy on the player rather than the controller data
bool EverQuestMod::IsMountInertiaEnabledForPlayer(Player* player)
{
    EverQuestPlayerMountInertiaState* state = player->CustomData.Get<EverQuestPlayerMountInertiaState>(EQ_PLAYER_CUSTOMDATA_MOUNTINERTIA);
    if (state == nullptr)
        return true;
    return state->Enabled;
}

bool EverQuestMod::GetShowDispelMessageForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->ShowDispelMessage;
}

void EverQuestMod::SetShowDispelMessageForPlayer(Player* player, bool showDispelMessage)
{
    GetOrLoadActivePlayerClassControllerData(player)->ShowDispelMessage = showDispelMessage;
    SaveShowDispelMessageForPlayer(player);
}

void EverQuestMod::SaveShowDispelMessageForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `showDispelMessage`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `showDispelMessage` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.ShowDispelMessage == true ? 1 : 0,
        controllerData.ShowDispelMessage == true ? 1 : 0);
}

uint32 EverQuestMod::GetDispelMessageColorForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->DispelMessageColor;
}

void EverQuestMod::SetDispelMessageColorForPlayer(Player* player, uint32 dispelMessageColor)
{
    GetOrLoadActivePlayerClassControllerData(player)->DispelMessageColor = dispelMessageColor & 0xFFFFFF;
    SaveDispelMessageColorForPlayer(player);
}

void EverQuestMod::SaveDispelMessageColorForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `dispelMessageColor`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `dispelMessageColor` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.DispelMessageColor,
        controllerData.DispelMessageColor);
}

bool EverQuestMod::TryGetDispelMessageSettingsForPlayer(Player* player, bool& showDispelMessage, uint32& dispelMessageColor)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
    if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
        return false;
    showDispelMessage = controllerDataIt->second.ShowDispelMessage;
    dispelMessageColor = controllerDataIt->second.DispelMessageColor;
    return true;
}

bool EverQuestMod::GetShowMezBreakMessageForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->ShowMezBreakMessage;
}

void EverQuestMod::SetShowMezBreakMessageForPlayer(Player* player, bool showMezBreakMessage)
{
    GetOrLoadActivePlayerClassControllerData(player)->ShowMezBreakMessage = showMezBreakMessage;
    SaveShowMezBreakMessageForPlayer(player);
}

void EverQuestMod::SaveShowMezBreakMessageForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `showMezBreakMessage`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `showMezBreakMessage` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.ShowMezBreakMessage == true ? 1 : 0,
        controllerData.ShowMezBreakMessage == true ? 1 : 0);
}

bool EverQuestMod::TryGetShowMezBreakMessageForPlayer(Player* player, bool& showMezBreakMessage)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
    if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
        return false;
    showMezBreakMessage = controllerDataIt->second.ShowMezBreakMessage;
    return true;
}

void EverQuestMod::SendPlayerOptionsToPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    EverQuestPlayerControllerData controllerData;
    {
        GetOrLoadActivePlayerClassControllerData(player);
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    // Newer settings go on the end (move while casting, then the mesmerize break message, then horse inertia), so an options page from before them still reads every field ahead.
    // The face goes out without its head variant (stored as variant * 10 + face): the page edits only the face against IllusionMaxFaceIndex, and .eqface keeps the variant
    std::string addonMessage = fmt::format("EQOPTIONS\t{}\t{}\t{}\t{}\t{}\t{}\t{:06X}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
        controllerData.IllusionFaceID % EQ_ILLUSION_FACE_HEAD_VARIANT_STEP,
        IllusionMaxFaceIndex,
        controllerData.ShowBardPulse == true ? 1 : 0,
        controllerData.HideWoWGear == true ? 1 : 0,
        controllerData.HailWindowOnRightClick == true ? 1 : 0,
        controllerData.ShowDispelMessage == true ? 1 : 0,
        controllerData.DispelMessageColor & 0xFFFFFF,
        controllerData.DruidFormBear == 0 ? GetDruidFormFactionDefaultOption(player, EQ_DRUID_FORM_TYPE_BEAR) : controllerData.DruidFormBear,
        controllerData.DruidFormCat == 0 ? GetDruidFormFactionDefaultOption(player, EQ_DRUID_FORM_TYPE_CAT) : controllerData.DruidFormCat,
        controllerData.DruidFormTravel,
        controllerData.DruidFormTree,
        controllerData.DruidFormMoonkin,
        controllerData.MoveWhileCasting == true ? 1 : 0,
        controllerData.ShowMezBreakMessage == true ? 1 : 0,
        controllerData.MountInertia == true ? 1 : 0);
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
    player->GetSession()->SendPacket(&data);
}

bool EverQuestMod::IsCreatureGossipOnlyFromHailText(uint32 creatureTemplateID)
{
    unordered_map<uint32, EverQuestCreature>::const_iterator creatureIterator = CreaturesByTemplateID.find(creatureTemplateID);
    if (creatureIterator == CreaturesByTemplateID.end())
        return false;
    return creatureIterator->second.GossipIsOnlyFromHailText;
}

void EverQuestMod::ResendNpcFlagsOfNearbyCreaturesToPlayer(Player* player)
{
    // Forcing the field dirty rebroadcasts it to every viewer of each nearby creature
    Map* map = player->FindMap();
    if (map == nullptr)
        return;
    float visibilityRange = map->GetVisibilityRange();
    std::list<Creature*> nearbyCreatures;
    Acore::AnyUnitInObjectRangeCheck check(player, visibilityRange);
    Acore::CreatureListSearcher<Acore::AnyUnitInObjectRangeCheck> searcher(player, nearbyCreatures, check);
    Cell::VisitObjects(player, searcher, visibilityRange);
    for (Creature* nearbyCreature : nearbyCreatures)
    {
        if (nearbyCreature == nullptr)
            continue;
        if (IsCreatureGossipOnlyFromHailText(nearbyCreature->GetEntry()) == false)
            continue;
        nearbyCreature->ForceValuesUpdateAtIndex(UNIT_NPC_FLAGS);
    }
}

void EverQuestMod::ResendVisibleGearOfNearbyPlayersToPlayer(Player* player)
{
    // Forcing the fields dirty rebroadcasts them to every viewer of each nearby player
    Map* map = player->FindMap();
    if (map == nullptr)
        return;
    Map::PlayerList const& mapPlayers = map->GetPlayers();
    for (Map::PlayerList::const_iterator playerIter = mapPlayers.begin(); playerIter != mapPlayers.end(); ++playerIter)
    {
        Player* mapPlayer = playerIter->GetSource();
        if (mapPlayer == nullptr || mapPlayer == player || mapPlayer->IsInWorld() == false)
            continue;
        if (player->IsWithinDistInMap(mapPlayer, map->GetVisibilityRange()) == false)
            continue;
        for (uint8 equipSlot = 0; equipSlot < EQUIPMENT_SLOT_END; ++equipSlot)
        {
            uint16 entryFieldIndex = (uint16)(PLAYER_VISIBLE_ITEM_1_ENTRYID + (equipSlot * 2));
            mapPlayer->ForceValuesUpdateAtIndex(entryFieldIndex);
            mapPlayer->ForceValuesUpdateAtIndex(entryFieldIndex + 1);
        }
    }
}

uint32 EverQuestMod::GetIssuedIllusionItemIDForPlayer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->IssuedIllusionItemID;
}

void EverQuestMod::SetIssuedIllusionItemIDForPlayer(Player* player, uint32 itemID)
{
    GetOrLoadActivePlayerClassControllerData(player)->IssuedIllusionItemID = itemID;
    SaveIssuedIllusionItemIDForPlayer(player);
}

void EverQuestMod::SaveIssuedIllusionItemIDForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `issuedIllusionItemId`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `issuedIllusionItemId` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.IssuedIllusionItemID,
        controllerData.IssuedIllusionItemID);
}
