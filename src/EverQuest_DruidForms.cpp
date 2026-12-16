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

// Druid form displays and the option a player chose for each form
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

void EverQuestMod::LoadDruidFormDisplayData()
{
    DruidFormDisplaysByFormTypeAndOptionKey.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT FormType, OptionID, DisplayID, DisplayScale FROM mod_everquest_druid_form_display;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint8 formType = fields[0].Get<uint8>();
            uint8 optionID = fields[1].Get<uint8>();

            // Option zero always means leave the display the core picked alone
            if (optionID == 0)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod::LoadDruidFormDisplayData skipped form type {} option 0, which is reserved for the core's own display.", formType);
                continue;
            }

            EverQuestDruidFormDisplay druidFormDisplay;
            druidFormDisplay.DisplayID = fields[2].Get<uint32>();
            druidFormDisplay.DisplayScale = fields[3].Get<float>();
            if (druidFormDisplay.DisplayScale <= 0.0f)
                druidFormDisplay.DisplayScale = 1.0f;
            DruidFormDisplaysByFormTypeAndOptionKey[(uint32(formType) << 8) | uint32(optionID)] = druidFormDisplay;
        } while (queryResult->NextRow());
    }
}

void EverQuestMod::RemoveInvalidDruidFormDisplays()
{
    unordered_map<uint32, EverQuestDruidFormDisplay>::iterator displayIter = DruidFormDisplaysByFormTypeAndOptionKey.begin();
    while (displayIter != DruidFormDisplaysByFormTypeAndOptionKey.end())
    {
        if (sCreatureDisplayInfoStore.LookupEntry(displayIter->second.DisplayID) == nullptr)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::RemoveInvalidDruidFormDisplays dropped druid form type {} option {} as its display ID {} is missing from CreatureDisplayInfo.dbc.  Deploy the current DBC files.",
                (displayIter->first >> 8) & 0xFF, displayIter->first & 0xFF, displayIter->second.DisplayID);
            displayIter = DruidFormDisplaysByFormTypeAndOptionKey.erase(displayIter);
        }
        else
            ++displayIter;
    }
}

// Which of the five settings a shapeshift form reads, or zero for a form that is not one of them
uint8 EverQuestMod::GetDruidFormTypeForShapeshiftForm(uint8 shapeshiftForm)
{
    switch (shapeshiftForm)
    {
        case FORM_BEAR:
        case FORM_DIREBEAR:
            return EQ_DRUID_FORM_TYPE_BEAR;
        case FORM_CAT:
            return EQ_DRUID_FORM_TYPE_CAT;
        case FORM_TRAVEL:
            return EQ_DRUID_FORM_TYPE_TRAVEL;
        case FORM_TREE:
            return EQ_DRUID_FORM_TYPE_TREE;
        case FORM_MOONKIN:
            return EQ_DRUID_FORM_TYPE_MOONKIN;
        default:
            return 0;
    }
}

uint8 EverQuestMod::GetMaxDruidFormOption(uint8 formType)
{
    switch (formType)
    {
        case EQ_DRUID_FORM_TYPE_BEAR:    return EQ_DRUID_FORM_BEAR_MAX;
        case EQ_DRUID_FORM_TYPE_CAT:     return EQ_DRUID_FORM_CAT_MAX;
        case EQ_DRUID_FORM_TYPE_TRAVEL:  return EQ_DRUID_FORM_TRAVEL_MAX;
        case EQ_DRUID_FORM_TYPE_TREE:    return EQ_DRUID_FORM_TREE_MAX;
        case EQ_DRUID_FORM_TYPE_MOONKIN: return EQ_DRUID_FORM_MOONKIN_MAX;
        default:                         return 0;
    }
}

uint8 EverQuestMod::GetDruidFormFactionDefaultOption(Player const* player, uint8 formType)
{
    if (player == nullptr)
        return 0;
    bool isAlliance = (player->GetTeamId() == TEAM_ALLIANCE);
    switch (formType)
    {
        case EQ_DRUID_FORM_TYPE_BEAR:
            return isAlliance == true ? EQ_DRUID_FORM_BEAR_ALLIANCE : EQ_DRUID_FORM_BEAR_HORDE;
        case EQ_DRUID_FORM_TYPE_CAT:
            return isAlliance == true ? EQ_DRUID_FORM_CAT_ALLIANCE : EQ_DRUID_FORM_CAT_HORDE;
        default:
            return 0;
    }
}

uint8 EverQuestMod::GetDruidFormOptionForPlayer(Player* player, uint8 formType)
{
    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);
    uint8 optionID = 0;
    switch (formType)
    {
        case EQ_DRUID_FORM_TYPE_BEAR:    optionID = controllerData->DruidFormBear; break;
        case EQ_DRUID_FORM_TYPE_CAT:     optionID = controllerData->DruidFormCat; break;
        case EQ_DRUID_FORM_TYPE_TRAVEL:  optionID = controllerData->DruidFormTravel; break;
        case EQ_DRUID_FORM_TYPE_TREE:    optionID = controllerData->DruidFormTree; break;
        case EQ_DRUID_FORM_TYPE_MOONKIN: optionID = controllerData->DruidFormMoonkin; break;
        default: return 0;
    }
    if (optionID == 0)
        return GetDruidFormFactionDefaultOption(player, formType);
    return optionID;
}

void EverQuestMod::SetDruidFormOptionForPlayer(Player* player, uint8 formType, uint8 optionID)
{
    if (optionID > GetMaxDruidFormOption(formType))
        return;

    // Picking the look this character would have had anyway stores as zero
    if (optionID != 0 && optionID == GetDruidFormFactionDefaultOption(player, formType))
        optionID = 0;

    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);
    switch (formType)
    {
        case EQ_DRUID_FORM_TYPE_BEAR:    controllerData->DruidFormBear = optionID; break;
        case EQ_DRUID_FORM_TYPE_CAT:     controllerData->DruidFormCat = optionID; break;
        case EQ_DRUID_FORM_TYPE_TRAVEL:  controllerData->DruidFormTravel = optionID; break;
        case EQ_DRUID_FORM_TYPE_TREE:    controllerData->DruidFormTree = optionID; break;
        case EQ_DRUID_FORM_TYPE_MOONKIN: controllerData->DruidFormMoonkin = optionID; break;
        default: return;
    }
    SaveDruidFormOptionsForPlayer(player);
}

void EverQuestMod::SaveDruidFormOptionsForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `druidFormBear`, `druidFormCat`, `druidFormTravel`, `druidFormTree`, `druidFormMoonkin`) VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}) "
        "ON DUPLICATE KEY UPDATE `druidFormBear` = {}, `druidFormCat` = {}, `druidFormTravel` = {}, `druidFormTree` = {}, `druidFormMoonkin` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.DruidFormBear,
        controllerData.DruidFormCat,
        controllerData.DruidFormTravel,
        controllerData.DruidFormTree,
        controllerData.DruidFormMoonkin,
        controllerData.DruidFormBear,
        controllerData.DruidFormCat,
        controllerData.DruidFormTravel,
        controllerData.DruidFormTree,
        controllerData.DruidFormMoonkin);
}

bool EverQuestMod::TryGetDruidFormOptionForPlayer(Player* player, uint8 formType, uint8& optionID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
    if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
        return false;
    switch (formType)
    {
        case EQ_DRUID_FORM_TYPE_BEAR:    optionID = controllerDataIt->second.DruidFormBear; return true;
        case EQ_DRUID_FORM_TYPE_CAT:     optionID = controllerDataIt->second.DruidFormCat; return true;
        case EQ_DRUID_FORM_TYPE_TRAVEL:  optionID = controllerDataIt->second.DruidFormTravel; return true;
        case EQ_DRUID_FORM_TYPE_TREE:    optionID = controllerDataIt->second.DruidFormTree; return true;
        case EQ_DRUID_FORM_TYPE_MOONKIN: optionID = controllerDataIt->second.DruidFormMoonkin; return true;
        default: return false;
    }
}

static thread_local uint64 EQPreShapeshiftDisplayUnitGUIDValue = 0;
static thread_local uint32 EQPreShapeshiftDisplayID = 0;

// Guards against the SetDisplayId below coming straight back through OnDisplayIdChange
static thread_local bool EQApplyingDruidFormDisplay = false;

void EverQuestMod::RecordPreShapeshiftDisplayIDForUnit(Unit* unit, uint8 shapeshiftForm)
{
    if (unit == nullptr || unit->IsPlayer() == false)
        return;
    if (GetDruidFormTypeForShapeshiftForm(shapeshiftForm) == 0)
        return;
    EQPreShapeshiftDisplayUnitGUIDValue = unit->GetGUID().GetRawValue();
    EQPreShapeshiftDisplayID = unit->GetDisplayId();
}

bool EverQuestMod::TryGetDruidFormDisplayForPlayer(Player* player, uint8 formType, uint32& displayID, float& displayScale)
{
    if (player == nullptr || formType == 0)
        return false;

    // A player whose settings are not cached yet (still logging in) sees the untouched form rather than blocking a map thread on a load
    uint8 optionID = 0;
    if (TryGetDruidFormOptionForPlayer(player, formType, optionID) == false)
        return false;
    if (optionID == 0)
        return false;

    if (formType == EQ_DRUID_FORM_TYPE_MOONKIN)
    {
        // Moonkin is the one form whose only choice is whether the graphic happens at all, so it has no display rows of its own
        if (optionID != EQ_DRUID_FORM_MOONKIN_OFF)
            return false;
        displayID = 0;
        displayScale = 1.0f;
        return true;
    }

    // Bear and cat can also go without a graphic, which keeps an illusion showing while its wearer uses the form's abilities
    if ((formType == EQ_DRUID_FORM_TYPE_BEAR && optionID == EQ_DRUID_FORM_BEAR_NONE) || (formType == EQ_DRUID_FORM_TYPE_CAT && optionID == EQ_DRUID_FORM_CAT_NONE))
    {
        displayID = 0;
        displayScale = 1.0f;
        return true;
    }

    unordered_map<uint32, EverQuestDruidFormDisplay>::const_iterator displayIter = DruidFormDisplaysByFormTypeAndOptionKey.find((uint32(formType) << 8) | uint32(optionID));
    if (displayIter == DruidFormDisplaysByFormTypeAndOptionKey.end())
        return false;
    displayID = displayIter->second.DisplayID;
    displayScale = displayIter->second.DisplayScale;
    if (displayID == 0)
        return false;
    return true;
}

struct EverQuestDruidFormDisplayApplyScope
{
    EverQuestDruidFormDisplayApplyScope() { EQApplyingDruidFormDisplay = true; }
    ~EverQuestDruidFormDisplayApplyScope() { EQApplyingDruidFormDisplay = false; }
};

void EverQuestMod::ApplyDruidFormDisplayForPlayerOnDisplayChange(Unit* unit, uint32 displayID)
{
    if (EQApplyingDruidFormDisplay == true)
        return;
    if (unit == nullptr || unit->IsPlayer() == false)
        return;

    uint8 formType = GetDruidFormTypeForShapeshiftForm(unit->GetShapeshiftForm());
    if (formType == 0)
        return;

    Player* player = unit->ToPlayer();
    uint32 wantedDisplayID = 0;
    float wantedDisplayScale = 1.0f;
    if (TryGetDruidFormDisplayForPlayer(player, formType, wantedDisplayID, wantedDisplayScale) == false)
        return;

    // No graphic at all, so back to the look from just before the form took hold, which keeps an illusion already being worn
    if (wantedDisplayID == 0)
    {
        if (displayID != GetActiveShapeshiftModelIDForPlayer(player))
            return;
        wantedDisplayID = (EQPreShapeshiftDisplayUnitGUIDValue == player->GetGUID().GetRawValue() && EQPreShapeshiftDisplayID != 0)
            ? EQPreShapeshiftDisplayID
            : player->GetNativeDisplayId();
        wantedDisplayScale = 1.0f;
    }

    if (wantedDisplayID == 0 || wantedDisplayID == displayID)
        return;

    EverQuestDruidFormDisplayApplyScope applyScope;
    unit->SetDisplayId(wantedDisplayID, GetObjectScaleWithSizeAuras(player, wantedDisplayScale));
}

void EverQuestMod::RefreshDruidFormDisplayForPlayer(Player* player, uint8 formType)
{
    if (player == nullptr || player->IsInWorld() == false)
        return;
    if (GetDruidFormTypeForShapeshiftForm(player->GetShapeshiftForm()) != formType)
        return;
    player->RestoreDisplayId();
    RefreshIllusionGearDisplayForPlayer(player);
}
