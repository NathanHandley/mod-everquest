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

// Zones: forbidden areas, traps, ship triggers, forage, safe points, zone lines, graveyards and the world a death or login belongs to, zone data, teleport destinations, binding, keys, mounts by zone, restricted maps, timed ports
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
#include "MapWorlds.h"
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

// Death outright, for a gate or a guard against a way around one.  A GM, or a player in god mode, is left alone
void EverQuestMod::SlayPlayer(Unit* slayer, Player* victim)
{
    if (victim == nullptr || victim->IsAlive() == false || victim->IsGameMaster() == true || victim->GetCommandStatus(CHEAT_GOD) == true)
        return;
    Unit::Kill(slayer != nullptr ? slayer : victim, victim, false);
}

void EverQuestMod::LoadForbiddenAreaData()
{
    ForbiddenAreasByMapID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT ID, MapID, MinX, MaxX, MinY, MaxY, MinZ, MaxZ, SpellID, Message, RequireCombatWithCreatureTemplateID FROM mod_everquest_zone_forbidden_area;");
    if (!queryResult)
        return;
    do
    {
        Field* fields = queryResult->Fetch();
        EverQuestForbiddenArea forbiddenArea;
        forbiddenArea.ID = fields[0].Get<uint32>();
        forbiddenArea.MinX = fields[2].Get<float>();
        forbiddenArea.MaxX = fields[3].Get<float>();
        forbiddenArea.MinY = fields[4].Get<float>();
        forbiddenArea.MaxY = fields[5].Get<float>();
        forbiddenArea.MinZ = fields[6].Get<float>();
        forbiddenArea.MaxZ = fields[7].Get<float>();
        forbiddenArea.SpellID = fields[8].Get<uint32>();
        forbiddenArea.Message = fields[9].Get<string>();
        forbiddenArea.RequireCombatWithCreatureTemplateID = fields[10].Get<uint32>();
        ForbiddenAreasByMapID[fields[1].Get<uint32>()].push_back(forbiddenArea);
    } while (queryResult->NextRow());
}

void EverQuestMod::UpdateForbiddenAreasForPlayer(Player* player, uint32 diffInMS)
{
    if (ForbiddenAreasByMapID.empty() == true)
        return;
    EverQuestPlayerForbiddenAreaState* areaState = player->CustomData.GetDefault<EverQuestPlayerForbiddenAreaState>(EQ_PLAYER_CUSTOMDATA_FORBIDDENAREA);
    areaState->MSSinceCheck += diffInMS;
    if (areaState->MSSinceCheck < EQ_FORBIDDEN_AREA_CHECK_INTERVAL_IN_MS)
        return;
    areaState->MSSinceCheck = 0;

    // Rows are kept for the open world map, and a raid or dungeon copy of the zone has the same ground
    auto areasIter = ForbiddenAreasByMapID.find(GetOpenWorldMapIDForMapID(player->GetMapId()));
    if (areasIter == ForbiddenAreasByMapID.end() || player->IsAlive() == false || player->IsGameMaster() == true || player->IsInFlight() == true)
        return;
    float x = player->GetPositionX();
    float y = player->GetPositionY();
    float z = player->GetPositionZ();
    for (EverQuestForbiddenArea const& forbiddenArea : areasIter->second)
    {
        if (x < forbiddenArea.MinX || x > forbiddenArea.MaxX || y < forbiddenArea.MinY || y > forbiddenArea.MaxY || z < forbiddenArea.MinZ || z > forbiddenArea.MaxZ)
            continue;
        if (forbiddenArea.RequireCombatWithCreatureTemplateID != 0)
        {
            bool isFightingIt = false;
            for (auto const& combatReferencePair : player->GetCombatManager().GetPvECombatRefs())
            {
                Unit* other = combatReferencePair.second->GetOther(player);
                if (other != nullptr && other->IsCreature() == true && other->GetEntry() == forbiddenArea.RequireCombatWithCreatureTemplateID)
                {
                    isFightingIt = true;
                    break;
                }
            }
            if (isFightingIt == false)
                continue;
        }

        // Unseen, as Stop_Cheating is, and hostile so that the spell treats the player as its enemy
        Creature* trigger = player->SummonTrigger(x, y, z, 0.0f, EQ_TRAP_TRIGGER_LIFETIME_IN_MS, true);
        if (trigger != nullptr)
        {
            trigger->SetFaction(EQ_TRAP_TRIGGER_FACTION);
            if (forbiddenArea.SpellID != 0)
                trigger->CastSpell(player, forbiddenArea.SpellID, true);
        }
        if (forbiddenArea.Message.empty() == false)
            ChatHandler(player->GetSession()).SendSysMessage(forbiddenArea.Message);
        SlayPlayer(trigger, player);
        return;
    }
}

void EverQuestMod::LoadTrapData()
{
    TrapsByMapID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT ID, MapID, X, Y, Z, Radius, MaxZDifference, ChancePercent, SpellID, LevelEQ, RespawnInSeconds, RespawnVarianceInSeconds FROM mod_everquest_trap;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestTrap trap;
            trap.ID = fields[0].Get<uint32>();
            trap.X = fields[2].Get<float>();
            trap.Y = fields[3].Get<float>();
            trap.Z = fields[4].Get<float>();
            trap.Radius = fields[5].Get<float>();
            trap.MaxZDifference = fields[6].Get<float>();
            trap.ChancePercent = fields[7].Get<uint32>();
            trap.SpellID = fields[8].Get<uint32>();
            trap.LevelEQ = fields[9].Get<uint32>();
            trap.RespawnInSeconds = fields[10].Get<uint32>();
            trap.RespawnVarianceInSeconds = fields[11].Get<uint32>();
            TrapsByMapID[fields[1].Get<uint32>()].push_back(trap);
        } while (queryResult->NextRow());
    }
}

void EverQuestMod::UpdateTrapsForPlayer(Player* player, uint32 diffInMS)
{
    if (TrapsByMapID.empty() == true)
        return;
    auto trapsIter = TrapsByMapID.find(player->GetMapId());
    if (trapsIter == TrapsByMapID.end() || player->IsAlive() == false || player->IsGameMaster() == true || player->IsInFlight() == true)
        return;
    EverQuestPlayerTrapState* trapState = player->CustomData.GetDefault<EverQuestPlayerTrapState>(EQ_PLAYER_CUSTOMDATA_TRAP);
    trapState->MSSinceCheck += diffInMS;
    if (trapState->MSSinceCheck < EQ_TRAP_CHECK_INTERVAL_IN_MS)
        return;
    trapState->MSSinceCheck = 0;

    time_t now = GameTime::GetGameTime().count();
    for (EverQuestTrap const& trap : trapsIter->second)
    {
        if (std::fabs(player->GetPositionZ() - trap.Z) > trap.MaxZDifference || player->GetExactDist2d(trap.X, trap.Y) > trap.Radius)
            continue;
        // TAKP's Trap::CheckTraps treats a chance of 0 as always
        if (trap.ChancePercent != 0 && roll_chance_i(int32(trap.ChancePercent)) == false)
            continue;

        // The re-arm time is shared with everyone in this copy of the map, and a map can update apart from a player leaving it
        uint64 rearmKey = (uint64(player->GetInstanceId()) << 32) | trap.ID;
        {
            std::lock_guard<std::mutex> lock(TrapRearmTimesMutex);

            // An instance copy's traps would otherwise stay in here after the copy is gone.  A time that has run out reads the same as no entry
            if (now >= TrapRearmTimesNextPruneTime)
            {
                for (auto rearmIter = TrapRearmTimesByMapInstanceAndTrapKey.begin(); rearmIter != TrapRearmTimesByMapInstanceAndTrapKey.end();)
                {
                    if (rearmIter->second <= now)
                        rearmIter = TrapRearmTimesByMapInstanceAndTrapKey.erase(rearmIter);
                    else
                        ++rearmIter;
                }
                TrapRearmTimesNextPruneTime = now + EQ_TRAP_REARM_PRUNE_INTERVAL_IN_SECONDS;
            }

            time_t& rearmTime = TrapRearmTimesByMapInstanceAndTrapKey[rearmKey];
            if (rearmTime > now)
                continue;
            rearmTime = now + trap.RespawnInSeconds + (trap.RespawnVarianceInSeconds != 0 ? urand(0, trap.RespawnVarianceInSeconds) : 0);
        }

        // Unseen, as EQ's is, and hostile so that the spell treats the player as its enemy.  It casts at the trap's own level, as TAKP's does, stretched as
        // a creature's EQ level is, rather than the trigger's own level 1 that every resist roll would see.  A trap with no level casts at the walker's
        Creature* trigger = player->SummonTrigger(trap.X, trap.Y, trap.Z, 0.0f, EQ_TRAP_TRIGGER_LIFETIME_IN_MS, true);
        if (trigger == nullptr)
            continue;
        if (trap.LevelEQ != 0)
            trigger->SetLevel(GetStretchedLevelForEQLevel(trap.LevelEQ));
        trigger->SetFaction(EQ_TRAP_TRIGGER_FACTION);
        trigger->CastSpell(player, trap.SpellID, true);

        // As TAKP's Trap::Trigger, everyone close by hears it, the one who set it off included
        WorldPacket trapMessagePacket;
        ChatHandler::BuildChatPacket(trapMessagePacket, CHAT_MSG_SYSTEM, LANG_UNIVERSAL, nullptr, nullptr, Acore::StringFormat("{} triggers a trap!", player->GetName()));
        player->SendMessageToSetInRange(&trapMessagePacket, EQ_TRAP_MESSAGE_RANGE_IN_EQ_UNITS * ConfigWorldScale, true);
    }
}

void EverQuestMod::LoadTimedPortData()
{
    TimedPorts.clear();
    TimedPortWarnings.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT MapID, X, Y, Z, Radius, DestinationMapID, DestinationX, DestinationY, DestinationZ, DestinationOrientation, CycleInSeconds, OffsetInSeconds, RequiredItemTemplateID, MissingItemText FROM mod_everquest_timed_port ORDER BY ID;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestTimedPort timedPort;
            timedPort.MapID = fields[0].Get<uint32>();
            timedPort.X = fields[1].Get<float>();
            timedPort.Y = fields[2].Get<float>();
            timedPort.Z = fields[3].Get<float>();
            timedPort.Radius = fields[4].Get<float>();
            timedPort.DestinationMapID = fields[5].Get<uint32>();
            timedPort.DestinationX = fields[6].Get<float>();
            timedPort.DestinationY = fields[7].Get<float>();
            timedPort.DestinationZ = fields[8].Get<float>();
            timedPort.DestinationOrientation = fields[9].Get<float>();
            timedPort.CycleInSeconds = fields[10].Get<uint32>();
            timedPort.OffsetInSeconds = fields[11].Get<uint32>();
            timedPort.RequiredItemTemplateID = fields[12].Get<uint32>();
            timedPort.MissingItemText = fields[13].Get<std::string>();
            if (timedPort.CycleInSeconds == 0)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod::LoadTimedPortData skipped a timed port on map {}, as it has no cycle", timedPort.MapID);
                continue;
            }
            TimedPorts.push_back(timedPort);
        } while (queryResult->NextRow());
    }

    queryResult = WorldDatabase.Query("SELECT MapID, X, Y, Radius, CycleInSeconds, OffsetInSeconds, Text FROM mod_everquest_timed_port_warning ORDER BY ID;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestTimedPortWarning timedPortWarning;
            timedPortWarning.MapID = fields[0].Get<uint32>();
            timedPortWarning.X = fields[1].Get<float>();
            timedPortWarning.Y = fields[2].Get<float>();
            timedPortWarning.Radius = fields[3].Get<float>();
            timedPortWarning.CycleInSeconds = fields[4].Get<uint32>();
            timedPortWarning.OffsetInSeconds = fields[5].Get<uint32>();
            timedPortWarning.Text = fields[6].Get<std::string>();
            if (timedPortWarning.CycleInSeconds == 0)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod::LoadTimedPortData skipped a timed port warning on map {}, as it has no cycle", timedPortWarning.MapID);
                continue;
            }
            TimedPortWarnings.push_back(timedPortWarning);
        } while (queryResult->NextRow());
    }
}

bool EverQuestMod::IsMapIDAnEverQuestMap(uint32 mapID)
{
    if (ConfigSystemMapDBCIDMin == 0 || ConfigSystemMapDBCIDMax == 0)
        return false;
    if (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax)
        return false;
    return true;
}

void EverQuestMod::LoadShipTriggerData()
{
    ShipTriggersByTriggeringGameObjectTemplateEntryID.clear();
    ShipWaitNodesByGameObjectTemplateEntryID.clear();

    // Pulls in all the kill faction rewards
    QueryResult queryResult = WorldDatabase.Query("SELECT TriggeringShipEntryID, TriggeredShipEntryID, TriggeringNodeID, TriggeredActivateNodeID FROM mod_everquest_transport_trigger;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestTransportShipTrigger shipTrigger;
            shipTrigger.TriggeringShipGameObjectEntryTemplateID = fields[0].Get<uint32>();
            shipTrigger.TriggeredShipGameObjectTemplateEntryID = fields[1].Get<uint32>();
            shipTrigger.TriggeringNodeID = fields[2].Get<uint32>();
            shipTrigger.TriggerActivateNodeID = fields[3].Get<int32>();
            ShipTriggersByTriggeringGameObjectTemplateEntryID[shipTrigger.TriggeringShipGameObjectEntryTemplateID].push_back(shipTrigger);
            ShipWaitNodesByGameObjectTemplateEntryID[shipTrigger.TriggeredShipGameObjectTemplateEntryID] = shipTrigger.TriggerActivateNodeID;
        } while (queryResult->NextRow());
    }
}

const vector<EverQuestTransportShipTrigger>& EverQuestMod::GetShipTriggersForShip(int triggeringGameObjectTemplateEntryID)
{
    if (ShipTriggersByTriggeringGameObjectTemplateEntryID.find(triggeringGameObjectTemplateEntryID) != ShipTriggersByTriggeringGameObjectTemplateEntryID.end())
    {
        return ShipTriggersByTriggeringGameObjectTemplateEntryID[triggeringGameObjectTemplateEntryID];
    }
    else
    {
        static const vector<EverQuestTransportShipTrigger> returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadForageData()
{
    ForageZoneItemsByMapID.clear();
    ForageZoneItemTotalChanceByMapID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT MapID, ItemTemplateID, Chance, ForageType FROM mod_everquest_forage_zone_items;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestForageZoneItem forageZoneItem;
            forageZoneItem.MapID = fields[0].Get<uint32>();
            forageZoneItem.ItemTemplateID = fields[1].Get<uint32>();
            forageZoneItem.Chance = fields[2].Get<uint32>();
            forageZoneItem.ForageType = fields[3].Get<uint32>();
            ForageZoneItemsByMapID[forageZoneItem.MapID].push_back(forageZoneItem);
            ForageZoneItemTotalChanceByMapID[forageZoneItem.MapID] += forageZoneItem.Chance;
        } while (queryResult->NextRow());
    }
}

const vector<EverQuestForageZoneItem>& EverQuestMod::GetForageZoneItemsInMap(uint32 mapID)
{
    if (ForageZoneItemsByMapID.find(mapID) != ForageZoneItemsByMapID.end())
    {
        return ForageZoneItemsByMapID[mapID];
    }
    else
    {
        static const vector<EverQuestForageZoneItem> returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadZoneSafePointData()
{
    ZoneSafePointByMapID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT MapID, X, Y, Z, Orientation FROM mod_everquest_zone_safe_point;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestZoneSafePoint zoneSafePoint;
            zoneSafePoint.MapID = fields[0].Get<uint32>();
            zoneSafePoint.X = fields[1].Get<float>();
            zoneSafePoint.Y = fields[2].Get<float>();
            zoneSafePoint.Z = fields[3].Get<float>();
            zoneSafePoint.Orientation = fields[4].Get<float>();
            ZoneSafePointByMapID[zoneSafePoint.MapID] = zoneSafePoint;
        } while (queryResult->NextRow());
    }
}

void EverQuestMod::LoadZoneLineData()
{
    ZoneLineKeepFlagsByAreaTriggerID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT AreaTriggerID, KeepX, KeepY, KeepZ, KeepOrientation FROM mod_everquest_zone_line;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestZoneLineKeepFlags keepFlags;
            keepFlags.KeepX = fields[1].Get<uint8>() != 0;
            keepFlags.KeepY = fields[2].Get<uint8>() != 0;
            keepFlags.KeepZ = fields[3].Get<uint8>() != 0;
            keepFlags.KeepOrientation = fields[4].Get<uint8>() != 0;
            ZoneLineKeepFlagsByAreaTriggerID[fields[0].Get<uint32>()] = keepFlags;
        } while (queryResult->NextRow());
    }

    // The zone line boxes by map, read straight from the table since the core's area trigger store may not be loaded yet
    ZoneLineBoxesByMapID.clear();
    queryResult = WorldDatabase.Query("SELECT a.entry, a.map, a.x, a.y, a.z, a.length, a.width, a.height, a.orientation FROM areatrigger a INNER JOIN mod_everquest_zone_line z ON z.AreaTriggerID = a.entry WHERE a.radius = 0;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestZoneLineBox zoneLineBox;
            zoneLineBox.AreaTriggerID = fields[0].Get<uint32>();
            zoneLineBox.X = fields[2].Get<float>();
            zoneLineBox.Y = fields[3].Get<float>();
            zoneLineBox.Z = fields[4].Get<float>();
            zoneLineBox.Length = fields[5].Get<float>();
            zoneLineBox.Width = fields[6].Get<float>();
            zoneLineBox.Height = fields[7].Get<float>();
            zoneLineBox.Orientation = fields[8].Get<float>();
            ZoneLineBoxesByMapID[fields[1].Get<uint32>()].push_back(zoneLineBox);
        } while (queryResult->NextRow());
    }
}

static thread_local bool IsResolvingGraveyardDomain = false;

class EverQuestGraveyardDomainProbeGuard
{
public:
    EverQuestGraveyardDomainProbeGuard() { IsResolvingGraveyardDomain = true; }
    ~EverQuestGraveyardDomainProbeGuard() { IsResolvingGraveyardDomain = false; }
};

uint32 EverQuestMod::GetNearestEverQuestGraveyardIDForPosition(uint32 mapID, float x, float y, float z)
{
    if (IsMapIDAnEverQuestMap(mapID) == false)
        return 0;

    uint32 nearestGraveyardID = 0;
    float nearestDistanceSquared = 0.0f;
    for (auto const& graveyardIter : sGraveyard->GetGraveyardData())
    {
        GraveyardStruct const& graveyard = graveyardIter.second;
        if (graveyard.Map != mapID)
            continue;

        float deltaX = graveyard.x - x;
        float deltaY = graveyard.y - y;
        float deltaZ = graveyard.z - z;
        float distanceSquared = (deltaX * deltaX) + (deltaY * deltaY) + (deltaZ * deltaZ);

        // The core's store is unordered, so an exact tie is settled by the lower ID to keep the same death resolving the same way
        bool isCloser = (distanceSquared < nearestDistanceSquared) || (distanceSquared == nearestDistanceSquared && graveyard.ID < nearestGraveyardID);
        if (nearestGraveyardID == 0 || isCloser == true)
        {
            nearestGraveyardID = graveyard.ID;
            nearestDistanceSquared = distanceSquared;
        }
    }
    return nearestGraveyardID;
}

uint32 EverQuestMod::GetFallbackEverQuestGraveyardID()
{
    // The configured catch-all is used only when it really is a graveyard inside an EverQuest zone, since sending a corpse to it is the last thing tried before giving up
    GraveyardStruct const* configuredGraveyard = sGraveyard->GetGraveyard(ConfigDeathFallbackGraveyardID);
    if (configuredGraveyard != nullptr && IsMapIDAnEverQuestMap(configuredGraveyard->Map) == true)
        return ConfigDeathFallbackGraveyardID;

    // Otherwise the lowest EverQuest graveyard ID stands in for it, which stays the same across server starts
    uint32 lowestGraveyardID = 0;
    for (auto const& graveyardIter : sGraveyard->GetGraveyardData())
    {
        GraveyardStruct const& graveyard = graveyardIter.second;
        if (IsMapIDAnEverQuestMap(graveyard.Map) == false)
            continue;
        if (lowestGraveyardID == 0 || graveyard.ID < lowestGraveyardID)
            lowestGraveyardID = graveyard.ID;
    }
    return lowestGraveyardID;
}

void EverQuestMod::ValidateGraveyardDomainConfiguration()
{
    if (ConfigDeathEnforceGraveyardDomain == false)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod has EverQuest.Death.EnforceGraveyardDomain turned off, so a death in an EverQuest zone can be sent to a WoW graveyard");
        return;
    }

    uint32 everQuestGraveyardCount = 0;
    for (auto const& graveyardIter : sGraveyard->GetGraveyardData())
    {
        if (IsMapIDAnEverQuestMap(graveyardIter.second.Map) == true)
            everQuestGraveyardCount++;
    }

    if (everQuestGraveyardCount == 0)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod found no graveyards on maps {} - {}, so a death in an EverQuest zone cannot be held out of a WoW graveyard. Check that the converter's game_graveyard rows were deployed", ConfigSystemMapDBCIDMin, ConfigSystemMapDBCIDMax);
        return;
    }

    GraveyardStruct const* configuredGraveyard = sGraveyard->GetGraveyard(ConfigDeathFallbackGraveyardID);
    if (configuredGraveyard == nullptr || IsMapIDAnEverQuestMap(configuredGraveyard->Map) == false)
        LOG_ERROR("module.EverQuest", "EverQuestMod has EverQuest.Death.FallbackGraveyardID set to {}, which is not a graveyard inside an EverQuest zone. Graveyard {} is used in its place", ConfigDeathFallbackGraveyardID, GetFallbackEverQuestGraveyardID());
    else
        LOG_INFO("module.EverQuest", "EverQuestMod is holding EverQuest deaths to the {} graveyards in Norrath, with graveyard {} as the fallback", everQuestGraveyardCount, ConfigDeathFallbackGraveyardID);
}

void EverQuestMod::EnforceGraveyardDomainForDeath(Player* player, TeamId teamId, bool nearCorpse, uint32& graveyardOverride)
{
    if (ConfigDeathEnforceGraveyardDomain == false || player == nullptr)
        return;
    if (IsResolvingGraveyardDomain == true)
        return;

    // Where the death is anchored.  A corpse left behind on a different map is not a place to search from, so the player's own position stands in for it there, which is also what keeps a ghost that walked into another zone out of the corpse zone's graveyard
    WorldLocation deathLocation = player->GetWorldLocation();
    bool useCorpseLocation = false;
    if (nearCorpse == true && player->HasCorpse() == true)
    {
        WorldLocation corpseLocation = player->GetCorpseLocation();
        if (corpseLocation.GetMapId() == deathLocation.GetMapId())
        {
            deathLocation = corpseLocation;
            useCorpseLocation = true;
        }
    }

    // What the core lands on by itself, which is left alone unless it crossed worlds.  The returned pointer lives in the core's graveyard store, so the ID comes off it right away instead of being held on to
    uint32 coreGraveyardID = 0;
    uint32 coreGraveyardMapID = 0;
    bool hasCoreGraveyard = false;
    {
        EverQuestGraveyardDomainProbeGuard probeGuard;
        GraveyardStruct const* coreGraveyard = sGraveyard->GetClosestGraveyard(player, teamId, useCorpseLocation);
        if (coreGraveyard != nullptr)
        {
            coreGraveyardID = coreGraveyard->ID;
            coreGraveyardMapID = coreGraveyard->Map;
            hasCoreGraveyard = true;
        }
    }

    bool isEverQuestDeath = IsMapIDAnEverQuestMap(deathLocation.GetMapId());
    if (hasCoreGraveyard == true && IsMapIDAnEverQuestMap(coreGraveyardMapID) == isEverQuestDeath)
    {
        graveyardOverride = coreGraveyardID;
        return;
    }

    uint32 replacementGraveyardID = 0;
    if (isEverQuestDeath == true)
    {
        // The zone died in comes first, then the open world copy of it for a death inside an instance, and the catch-all last
        replacementGraveyardID = GetNearestEverQuestGraveyardIDForPosition(deathLocation.GetMapId(), deathLocation.GetPositionX(), deathLocation.GetPositionY(), deathLocation.GetPositionZ());
        if (replacementGraveyardID == 0)
        {
            uint32 openWorldMapID = GetOpenWorldMapIDForMapID(deathLocation.GetMapId());
            if (openWorldMapID != deathLocation.GetMapId())
                replacementGraveyardID = GetNearestEverQuestGraveyardIDForPosition(openWorldMapID, deathLocation.GetPositionX(), deathLocation.GetPositionY(), deathLocation.GetPositionZ());
        }
        if (replacementGraveyardID == 0)
            replacementGraveyardID = GetFallbackEverQuestGraveyardID();
    }
    else
    {
        // A WoW death that reached an EverQuest graveyard has broken zone links of its own, so the core's own faction default stands in
        GraveyardStruct const* defaultGraveyard = sGraveyard->GetDefaultGraveyard(teamId);
        if (defaultGraveyard != nullptr && IsMapIDAnEverQuestMap(defaultGraveyard->Map) == false)
            replacementGraveyardID = defaultGraveyard->ID;
    }

    if (replacementGraveyardID == 0)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod could not hold the death of player {} on map {} (area {}) to a graveyard in {}, as no replacement graveyard was found, so graveyard {} is used",
            player->GetName(), deathLocation.GetMapId(), player->GetAreaId(), isEverQuestDeath == true ? "Norrath" : "Azeroth", coreGraveyardID);
        return;
    }

    LOG_WARN("module.EverQuest", "EverQuestMod moved the death of player {} on map {} (area {}) from graveyard {} to graveyard {}, since the first one was not in {}. Check the graveyard_zone rows for that area",
        player->GetName(), deathLocation.GetMapId(), player->GetAreaId(), coreGraveyardID, replacementGraveyardID, isEverQuestDeath == true ? "Norrath" : "Azeroth");
    graveyardOverride = replacementGraveyardID;
}

void EverQuestMod::EnforceWorldDomainAtLogin(Player* player)
{
    if (ConfigLoginReturnCharactersToNorrath == false || player == nullptr)
        return;
    if (player->GetSession() == nullptr)
        return;
    if (player->IsGameMaster() == true)
        return;

    // A far teleport started by the login itself (WorldSession::HandlePlayerLogin when Player::CheckInstanceLoginValid fails) has already taken the character off their map, sothe pending destination is where they are really headed

    uint32 arrivalMapID = player->GetMapId();
    if (player->IsBeingTeleportedFar() == true)
        arrivalMapID = player->GetTeleportDest().GetMapId();

    // Landing in Norrath is the whole point, so there is nothing to undo
    if (IsMapIDAnEverQuestMap(arrivalMapID) == true)
        return;

    // Only a landing in Azeroth (the core's fallback: a home bind or a start) is undone.  A landing in another world (Midgard, Primal Earth, any
    // later one) is a login by that world's identity (MW-DEV 18.19), and the core put the character there on purpose: pulling it back to Norrath
    // would cut that login short.  Keyed on the arrival map's world, not the identity asked for, so no world needs listing (Lane CoH's review)
    if (MapWorlds::GetWorldOfMap(arrivalMapID) != MAP_WORLD_AZEROTH)
        return;

    // A ghost is handled off its corpse, which needs no lookup at all, and everything else off the row the character was saved in
    if (TryReturnGhostToNorrathGraveyardAtLogin(player, arrivalMapID) == true)
        return;
    TryReturnCharacterToNorrathAtLogin(player, arrivalMapID);
}

bool EverQuestMod::TryReturnGhostToNorrathGraveyardAtLogin(Player* player, uint32 arrivalMapID)
{
    // Only a ghost carries a death that still has to be honored.  A dead character whose corpse row was already gone was resurrected by Player::LoadCorpse before this point
    if (player->IsAlive() == true || player->HasCorpse() == false)
        return false;

    // The corpse row records where the character actually fell and it outlives the instance it was left in, so it is the one anchor the login relocation cannot erase
    WorldLocation corpseLocation = player->GetCorpseLocation();
    uint32 deathMapID = corpseLocation.GetMapId();
    if (IsMapIDAnEverQuestMap(deathMapID) == false)
        return false;

    // Instances have the same geometry as the world version, so it's okay to just move over
    uint32 searchMapID = GetOpenWorldMapIDForMapID(deathMapID);

    uint32 destinationMapID = 0;
    float destinationX = 0.0f;
    float destinationY = 0.0f;
    float destinationZ = 0.0f;

    // The graveyard for the zone died in comes first
    uint32 graveyardID = GetNearestEverQuestGraveyardIDForPosition(searchMapID, corpseLocation.GetPositionX(), corpseLocation.GetPositionY(), corpseLocation.GetPositionZ());
    if (graveyardID != 0)
    {
        GraveyardStruct const* nearestGraveyard = sGraveyard->GetGraveyard(graveyardID);
        if (nearestGraveyard != nullptr)
        {
            destinationMapID = nearestGraveyard->Map;
            destinationX = nearestGraveyard->x;
            destinationY = nearestGraveyard->y;
            destinationZ = nearestGraveyard->z;
        }
    }

    // Then the character's own bind point in Norrath, which is the last resort a player would expect to be at
    if (destinationMapID == 0)
    {
        uint32 bindMapID = 0;
        float bindX = 0.0f;
        float bindY = 0.0f;
        float bindZ = 0.0f;
        if (TryGetEQBindHomePosition(player, bindMapID, bindX, bindY, bindZ) == true && IsMapIDAnEverQuestMap(bindMapID) == true)
        {
            destinationMapID = bindMapID;
            destinationX = bindX;
            destinationY = bindY;
            destinationZ = bindZ;
        }
    }

    // Catch-all graveyard behind that
    if (destinationMapID == 0)
    {
        GraveyardStruct const* fallbackGraveyard = sGraveyard->GetGraveyard(GetFallbackEverQuestGraveyardID());
        if (fallbackGraveyard != nullptr && IsMapIDAnEverQuestMap(fallbackGraveyard->Map) == true)
        {
            destinationMapID = fallbackGraveyard->Map;
            destinationX = fallbackGraveyard->x;
            destinationY = fallbackGraveyard->y;
            destinationZ = fallbackGraveyard->z;
        }
    }

    if (destinationMapID == 0)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod could not return the ghost of player {} to Norrath after logging in placed them on map {}, as no graveyard, bind point or fallback graveyard could be found for their corpse on map {}",
            player->GetName(), arrivalMapID, deathMapID);
        return false;
    }

    LOG_WARN("module.EverQuest", "EverQuestMod returned the ghost of player {} to map {} ({}, {}, {}), since logging in placed them on map {} while their corpse is on map {}",
        player->GetName(), destinationMapID, destinationX, destinationY, destinationZ, arrivalMapID, deathMapID);

    ChatHandler(player->GetSession()).PSendSysMessage("Your spirit drifted out of Norrath while you were away, and has been drawn back to it.");
    player->TeleportTo(destinationMapID, destinationX, destinationY, destinationZ, player->GetOrientation());
    return true;
}

bool EverQuestMod::TryReturnCharacterToNorrathAtLogin(Player* player, uint32 arrivalMapID)
{
    QueryResult queryResult = CharacterDatabase.Query("SELECT map, position_x, position_y, position_z FROM characters WHERE guid = {}", player->GetGUID().GetCounter());
    if (!queryResult || queryResult->GetRowCount() == 0)
        return false;

    Field* fields = queryResult->Fetch();
    uint32 loggedOutMapID = fields[0].Get<uint16>();
    float loggedOutX = fields[1].Get<float>();
    float loggedOutY = fields[2].Get<float>();
    float loggedOutZ = fields[3].Get<float>();

    // A character that really was in Azeroth belongs at their home bind, which is exactly where the core already put them
    if (IsMapIDAnEverQuestMap(loggedOutMapID) == false)
        return false;

    // The open world copy stands in for an instance copy that is gone, the same substitution TeleportPlayerOutOfInstanceForEviction makes
    uint32 openWorldMapID = GetOpenWorldMapIDForMapID(loggedOutMapID);

    uint32 destinationMapID = 0;
    float destinationX = 0.0f;
    float destinationY = 0.0f;
    float destinationZ = 0.0f;
    float destinationOrientation = player->GetOrientation();

    // The zone's own safe point comes first, since the saved position is the one thing already known not to have worked
    auto zoneSafePointIter = ZoneSafePointByMapID.find(openWorldMapID);
    if (zoneSafePointIter != ZoneSafePointByMapID.end())
    {
        const EverQuestZoneSafePoint& zoneSafePoint = zoneSafePointIter->second;
        destinationMapID = openWorldMapID;
        destinationX = zoneSafePoint.X;
        destinationY = zoneSafePoint.Y;
        destinationZ = zoneSafePoint.Z;
        destinationOrientation = zoneSafePoint.Orientation;
    }

    // An instance copy is a geometry clone of the open world zone, so the same spot over there is a safe stand in when that zone has no safe point of its own
    if (destinationMapID == 0 && openWorldMapID != loggedOutMapID)
    {
        destinationMapID = openWorldMapID;
        destinationX = loggedOutX;
        destinationY = loggedOutY;
        destinationZ = loggedOutZ;
    }

    // Then the character's own bind point in Norrath
    if (destinationMapID == 0)
    {
        uint32 bindMapID = 0;
        float bindX = 0.0f;
        float bindY = 0.0f;
        float bindZ = 0.0f;
        if (TryGetEQBindHomePosition(player, bindMapID, bindX, bindY, bindZ) == true && IsMapIDAnEverQuestMap(bindMapID) == true)
        {
            destinationMapID = bindMapID;
            destinationX = bindX;
            destinationY = bindY;
            destinationZ = bindZ;
        }
    }

    // And where this race and class starts out in Norrath behind that, matching what RelocatePlayerOutOfRestrictedMap falls back on
    if (destinationMapID == 0 && HasCreatePlayerData(player->getRace(), player->getClass()) == true)
    {
        const EverQuestPlayerCreateInfo& createInfo = GetPlayerCreateInfoForPlayer(player);
        if (IsMapIDAnEverQuestMap(createInfo.MapID) == true)
        {
            destinationMapID = createInfo.MapID;
            destinationX = createInfo.PositionX;
            destinationY = createInfo.PositionY;
            destinationZ = createInfo.PositionZ;
        }
    }

    if (destinationMapID == 0)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod could not return player {} to Norrath after logging in placed them on map {}, as map {} has no zone safe point and they have no usable bind point or create data",
            player->GetName(), arrivalMapID, loggedOutMapID);
        return false;
    }

    LOG_WARN("module.EverQuest", "EverQuestMod returned player {} to map {} ({}, {}, {}), since logging in placed them on map {} while they logged out on map {}",
        player->GetName(), destinationMapID, destinationX, destinationY, destinationZ, arrivalMapID, loggedOutMapID);

    if (openWorldMapID != loggedOutMapID)
        ChatHandler(player->GetSession()).PSendSysMessage("The private copy of the zone you left is no longer there, so you have been returned to the open version of it.");
    else
        ChatHandler(player->GetSession()).PSendSysMessage("The spot you left could not be reached again, so you have been returned to a safe place in Norrath.");
    player->TeleportTo(destinationMapID, destinationX, destinationY, destinationZ, destinationOrientation);
    return true;
}

void EverQuestMod::LoadZoneData()
{
    ZoneByMapID.clear();
    HighestZoneExpansionID = -1;
    InstanceRaidLowMapIDs.clear();
    InstanceDungeonMapIDs.clear();
    OpenWorldMapIDByInstanceMapID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT MapID, AllowBind, ExpansionID, MaxAgroZDistance, InstanceRaidLowMapID, InstanceDungeonMapID, RequiredKeyItemID, AllowEQMount, AllowEQLevitate, IsAirless, AllowOutdoorCast, InstanceRaidLowCoordinatorOnly FROM mod_everquest_zone;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestZone zone;
            zone.MapID = fields[0].Get<uint32>();
            zone.AllowBind = fields[1].Get<uint8>() != 0;
            zone.ExpansionID = fields[2].Get<int32>();
            zone.MaxAgroZDistance = fields[3].Get<float>();
            zone.InstanceRaidLowMapID = fields[4].Get<uint32>();
            zone.InstanceDungeonMapID = fields[5].Get<uint32>();
            zone.RequiredKeyItemID = fields[6].Get<uint32>();
            zone.AllowEQMount = fields[7].Get<uint8>() != 0;
            zone.AllowEQLevitate = fields[8].Get<uint8>() != 0;
            zone.IsAirless = fields[9].Get<uint8>() != 0;
            zone.AllowOutdoorCast = fields[10].Get<uint8>() != 0;
            zone.InstanceRaidLowCoordinatorOnly = fields[11].Get<uint8>() != 0;
            ZoneByMapID[zone.MapID] = zone;
            HighestZoneExpansionID = std::max(HighestZoneExpansionID, zone.ExpansionID);
            if (zone.InstanceRaidLowMapID != 0)
            {
                InstanceRaidLowMapIDs.insert(zone.InstanceRaidLowMapID);
                OpenWorldMapIDByInstanceMapID[zone.InstanceRaidLowMapID] = zone.MapID;
            }
            if (zone.InstanceDungeonMapID != 0)
            {
                InstanceDungeonMapIDs.insert(zone.InstanceDungeonMapID);
                OpenWorldMapIDByInstanceMapID[zone.InstanceDungeonMapID] = zone.MapID;
            }
        } while (queryResult->NextRow());
    }
}

void EverQuestMod::LoadZoneTeleportDestinationData()
{
    ZoneTeleportDestinationsByMapID.clear();

    // 62 is SMART_ACTION_TELEPORT, which carries its destination map in the first action parameter and its landing spot in the target columns
    QueryResult queryResult = WorldDatabase.Query("SELECT action_param1, target_x, target_y, target_z FROM smart_scripts WHERE action_type = 62;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint32 destinationMapID = fields[0].Get<uint32>();

            // Only a zone that has a private copy can ever be rerouted into one, so the rest are not worth holding on to
            if (GetInstanceDungeonMapIDForMap(destinationMapID) == 0 && GetInstanceRaidLowMapIDForMap(destinationMapID) == 0)
                continue;

            EverQuestZoneTeleportDestination zoneTeleportDestination;
            zoneTeleportDestination.X = fields[1].Get<float>();
            zoneTeleportDestination.Y = fields[2].Get<float>();
            zoneTeleportDestination.Z = fields[3].Get<float>();
            ZoneTeleportDestinationsByMapID[destinationMapID].push_back(zoneTeleportDestination);
        } while (queryResult->NextRow());
    }
}

bool EverQuestMod::IsZoneTeleportDestination(uint32 mapID, float x, float y, float z)
{
    auto zoneTeleportDestinationsIter = ZoneTeleportDestinationsByMapID.find(mapID);
    if (zoneTeleportDestinationsIter == ZoneTeleportDestinationsByMapID.end())
        return false;

    // The position comes back out of the same rows it went in through
    const float positionTolerance = 0.1f;
    for (const EverQuestZoneTeleportDestination& zoneTeleportDestination : zoneTeleportDestinationsIter->second)
    {
        if (std::fabs(zoneTeleportDestination.X - x) > positionTolerance)
            continue;
        if (std::fabs(zoneTeleportDestination.Y - y) > positionTolerance)
            continue;
        if (std::fabs(zoneTeleportDestination.Z - z) > positionTolerance)
            continue;
        return true;
    }
    return false;
}

bool EverQuestMod::IsBindAllowedForMap(uint32 mapID)
{
    // Any zone missing from the zone data is considered bind-restricted
    auto zoneIt = ZoneByMapID.find(mapID);
    if (zoneIt == ZoneByMapID.end())
        return false;
    return zoneIt->second.AllowBind;
}

uint32 EverQuestMod::GetRequiredKeyItemIDForMap(uint32 mapID)
{
    auto zoneIt = ZoneByMapID.find(mapID);
    if (zoneIt == ZoneByMapID.end())
        return 0;
    return zoneIt->second.RequiredKeyItemID;
}

bool EverQuestMod::DoesPlayerHaveRequiredKeyForMap(Player* player, uint32 mapID)
{
    uint32 requiredKeyItemID = GetRequiredKeyItemIDForMap(mapID);
    if (requiredKeyItemID == 0)
        return true;
    if (player == nullptr)
        return false;
    if (player->IsGameMaster() == true)
        return true;

    // The key must be carried, so what sits in the bank is no help
    return player->HasItemCount(requiredKeyItemID, 1, false);
}

std::string EverQuestMod::GetRequiredKeyItemName(uint32 requiredKeyItemID)
{
    ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(requiredKeyItemID);
    if (itemTemplate == nullptr)
        return "a key you do not have";
    return itemTemplate->Name1;
}

std::string EverQuestMod::GetZoneNameForMap(uint32 mapID)
{
    // An instance copy's own map name carries a suffix, so the zone's plain name comes off the open world version
    MapEntry const* mapEntry = sMapStore.LookupEntry(GetOpenWorldMapIDForMapID(mapID));
    if (mapEntry == nullptr)
        return "that place";
    return mapEntry->name[sWorld->GetDefaultDbcLocale()];
}

static bool IsEQHorseSpell(SpellInfo const* spellInfo)
{
    if (spellInfo->HasAura(SPELL_AURA_MOUNTED) == false)
        return false;
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
        if (spellInfo->Effects[effectIndex].ApplyAuraName == SPELL_AURA_DUMMY && spellInfo->Effects[effectIndex].MiscValue == EQMount::DUMMY_MISC_VALUE)
            return true;
    return false;
}

// EQ's outdoor only spells (its zone type 1).  MW-DEV round 40 (Nathan 2026-12-18): only mounts keep the indoor rule; Spirit of Wolf, the wolf forms,
// Selo's and every other zone type 1 spell or song is cast anywhere, as a WoW spell is.  Since that round's convert only a mount carries
// SPELL_ATTR0_ONLY_OUTDOORS; data from an older convert still has it on the others, so it comes off every non-mount here (the core would take such an
// aura off indoors).  A mount keeps it and is registered: HandleEQMountOnCheckCast refuses it where EQ's zone allows no horse
void EverQuestMod::RegisterOutdoorOnlySpell(SpellInfo* spellInfo)
{
    if (spellInfo->HasAttribute(SPELL_ATTR0_ONLY_OUTDOORS) == false)
        return;
    if (spellInfo->HasAura(SPELL_AURA_MOUNTED) == false)
    {
        spellInfo->Attributes &= ~SPELL_ATTR0_ONLY_OUTDOORS;
        ++OutdoorOnlyStrippedSpellCount;
        return;
    }
    OutdoorOnlySpellIDs.insert(spellInfo->Id);
}

// Mounts only (MW-DEV round 40): EQ decides where a horse rides by the zone (its AllowEQMount: an indoor zone, and Sanctus Seru, refuse it).  WoW can't
// tell, as every EQ zone is built as outdoors.  Off EQ's maps the building the caster stands in decides, as for any WoW mount.  Every other spell of EQ's
// zone type 1 is no longer refused indoors.  An EQ horse can be ridden in Azeroth too (T1328 point 5), where it goes by the rules of a WoW mount: it isn't
// "riding an EQ horse" there (EQMount), so no fighting or casting from the saddle.  The worlds of the other games refuse it
bool EverQuestMod::HandleEQMountOnCheckCast(Player* player, Spell* spell, SpellCastResult& res)
{
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    bool isMountSpell = spellInfo->HasAura(SPELL_AURA_MOUNTED);
    if (isMountSpell == false)
        return false;
    bool isEQHorseSpell = IsEQHorseSpell(spellInfo);
    bool isOutdoorOnlySpell = spellInfo->HasAttribute(SPELL_ATTR0_ONLY_OUTDOORS) == true || OutdoorOnlySpellIDs.find(spellInfo->Id) != OutdoorOnlySpellIDs.end();
    if (isEQHorseSpell == false && isOutdoorOnlySpell == false)
        return false;
    auto zoneIter = ZoneByMapID.find(player->GetMapId());
    if (zoneIter == ZoneByMapID.end())
    {
        if (player->IsOutdoors() == true && (isEQHorseSpell == false || MapWorlds::IsMapOfWorld(player->GetMapId(), MAP_WORLD_AZEROTH) == true))
            return false;
        res = SPELL_FAILED_ONLY_OUTDOORS;
        return true;
    }
    if (zoneIter->second.AllowEQMount == false)
    {
        res = SPELL_FAILED_ONLY_OUTDOORS;
        return true;
    }
    return false;
}

// Reads the marker itself, as a horse carried off an EQ map no longer counts as riding one.  It has to be on the horse's own spell, as EQMount::IsRidingEQHorse asks
static bool HasEQHorseMountAura(Player* player)
{
    for (AuraEffect const* dummyEffect : player->GetAuraEffectsByType(SPELL_AURA_DUMMY))
        if (dummyEffect->GetMiscValue() == EQMount::DUMMY_MISC_VALUE && dummyEffect->GetSpellInfo()->HasAura(SPELL_AURA_MOUNTED) == true)
            return true;
    return false;
}

// No mount, of either world, rides into an indoor EQ zone, and an EQ horse fades on any map that is neither EQ's nor Azeroth's (T1328 point 5; what an
// Azeroth map itself allows is the core's business).  Every other effect stays, songs too (MW-DEV round 40: a song is no longer ended on arriving in an
// indoor zone)
void EverQuestMod::RemoveEQMountWhereNotAllowed(Player* player)
{
    auto zoneIter = ZoneByMapID.find(player->GetMapId());
    if (zoneIter != ZoneByMapID.end() && zoneIter->second.AllowEQMount == true)
        return;
    if (zoneIter != ZoneByMapID.end() || (HasEQHorseMountAura(player) == true && MapWorlds::IsMapOfWorld(player->GetMapId(), MAP_WORLD_AZEROTH) == false))
        player->RemoveAurasByType(SPELL_AURA_MOUNTED);
}

void EverQuestMod::UpdateEQMountRulesForPlayer(Player* player)
{
    if (player->IsMounted() == false || EQMount::IsRidingEQHorse(player) == false)
    {
        if (player->HasAura(EQ_MOUNT_SADDLE_REST_SPELL_ID) == true)
            player->RemoveAurasDueToSpell(EQ_MOUNT_SADDLE_REST_SPELL_ID);
        return;
    }

    // Feigning or going under drops the rider
    if (player->HasAuraType(SPELL_AURA_FEIGN_DEATH) == true || player->IsUnderWater() == true)
    {
        player->RemoveAurasByType(SPELL_AURA_MOUNTED);
        return;
    }

    player->RemoveAurasDueToSpell(EQ_SPELL_ID_YAULP_V);
    player->RemoveAurasDueToSpell(EQ_SPELL_ID_YAULP_VI);

    bool isResting = player->isMoving() == false && player->GetVictim() == nullptr;
    if (isResting == true && player->HasAura(EQ_MOUNT_SADDLE_REST_SPELL_ID) == false)
        player->AddAura(EQ_MOUNT_SADDLE_REST_SPELL_ID, player);
    else if (isResting == false && player->HasAura(EQ_MOUNT_SADDLE_REST_SPELL_ID) == true)
        player->RemoveAurasDueToSpell(EQ_MOUNT_SADDLE_REST_SPELL_ID);
}

void EverQuestMod::RemoveEQMountAtLogin(Player* player)
{
    // Wherever the character was saved (a horse saved on, then logged in on a WoW map, isn't "riding" by EQMount's reckoning, but its aura is still there)
    if (HasEQHorseMountAura(player) == true)
        player->RemoveAurasByType(SPELL_AURA_MOUNTED);
}

float EverQuestMod::GetMaxAgroZDistanceForMap(uint32 mapID)
{
    auto zoneIt = ZoneByMapID.find(mapID);
    if (zoneIt == ZoneByMapID.end())
        return -1.0f;
    return zoneIt->second.MaxAgroZDistance;
}

bool EverQuestMod::IsEverQuestZoneLine(uint32 areaTriggerID)
{
    return ZoneLineKeepFlagsByAreaTriggerID.find(areaTriggerID) != ZoneLineKeepFlagsByAreaTriggerID.end();
}

bool EverQuestMod::HandleZoneLineAreaTrigger(Player* player, AreaTrigger const* trigger)
{
    if (IsEnabled == false || player == nullptr || trigger == nullptr)
        return false;

    // A raid still inside (or a corpse left behind) wins over dungeon mode, since a zone can have both kinds of instance copy
    if (TryZoneLineIntoInstanceRaidLow(player, trigger) == true)
        return true;
    if (TryZoneLineIntoInstanceDungeon(player, trigger) == true)
        return true;

    // EQ zone lines are all placed here, since the teleport row only has fixed values that aren't on the ground (and those that keep the
    // player's own position on an axis can't be done by it at all)
    if (IsEverQuestZoneLine(trigger->entry) == false)
        return false;
    uint32 targetMapID = 0;
    float targetX, targetY, targetZ, targetOrientation;
    if (GetZoneLineDestination(player, trigger, targetMapID, targetX, targetY, targetZ, targetOrientation) == false)
        return false;
    return player->TeleportTo(targetMapID, targetX, targetY, targetZ, targetOrientation, TELE_TO_NOT_LEAVE_TRANSPORT);
}

bool EverQuestMod::GetZoneLineDestination(Player* player, AreaTrigger const* trigger, uint32& mapID, float& x, float& y, float& z, float& orientation)
{
    if (player == nullptr || trigger == nullptr)
        return false;

    AreaTriggerTeleport const* areaTriggerTeleport = sObjectMgr->GetAreaTriggerTeleport(trigger->entry);
    if (areaTriggerTeleport == nullptr)
        return false;

    mapID = areaTriggerTeleport->target_mapId;
    x = areaTriggerTeleport->target_X;
    y = areaTriggerTeleport->target_Y;
    z = areaTriggerTeleport->target_Z;
    orientation = areaTriggerTeleport->target_Orientation;

    // EQ zones share one scale, so a value kept from the player lines up with the same spot along the next zone's edge (EQ's long zone
    // lines, such as between the Commonlands, keep how far along the line the player was)
    auto keepFlagsIter = ZoneLineKeepFlagsByAreaTriggerID.find(trigger->entry);
    if (keepFlagsIter == ZoneLineKeepFlagsByAreaTriggerID.end())
        return true;
    EverQuestZoneLineKeepFlags const& keepFlags = keepFlagsIter->second;
    if (keepFlags.KeepX == true)
        x = player->GetPositionX();
    if (keepFlags.KeepY == true)
        y = player->GetPositionY();
    if (keepFlags.KeepZ == true)
        z = player->GetPositionZ() + EQ_ZONE_LINE_KEPT_Z_LIFT;
    if (keepFlags.KeepOrientation == true)
        orientation = player->GetOrientation();

    // EQ's arrival heights are over the floor (EQ positions sit above the feet) and kept ones come from the other zone's ground, so the
    // player is put on the next zone's ground near that height (EQ's best Z).  An arrival in a zone line box would send the player straight back
    if (EQZoneMap const* targetZoneMap = sEQZoneMapMgr->GetZoneMap(mapID))
    {
        AlignZoneLineArrivalToGround(targetZoneMap, x, y, z);
        MoveZoneLineArrivalOutOfZoneLines(mapID, targetZoneMap, x, y, z, orientation);
    }
    return true;
}

// False when there's neither ground nor liquid near the spot (z is left as it was)
bool EverQuestMod::AlignZoneLineArrivalToGround(EQZoneMap const* zoneMap, float x, float y, float& z)
{
    // An arrival in liquid stays where it is, so the player swims from there
    EQZoneLiquidInfo liquidInfo;
    if (zoneMap->GetLiquidInfo(x, y, z, 0.0f, liquidInfo) == true && z < liquidInfo.SurfaceZ)
        return true;
    float groundZ = zoneMap->FindBestZ(x, y, z, EQ_ZONE_LINE_GROUND_SEARCH_UP, EQ_ZONE_LINE_GROUND_SEARCH_DOWN);
    if (groundZ <= EQ_ZONE_MAP_INVALID_HEIGHT)
        return false;

    // Ground under liquid puts the player on the liquid's surface instead of on the bottom
    if (zoneMap->GetLiquidInfo(x, y, groundZ, 0.0f, liquidInfo) == true && liquidInfo.SurfaceZ > groundZ)
    {
        z = liquidInfo.SurfaceZ;
        return true;
    }
    z = groundZ + EQ_ZONE_LINE_ARRIVAL_GROUND_LIFT;
    return true;
}

// Same test as the client's (AreaTriggerContains), which is the one that fires the trigger
static bool IsPointInEverQuestZoneLineBox(EverQuestZoneLineBox const& zoneLineBox, float x, float y, float z)
{
    float offsetX = x - zoneLineBox.X;
    float offsetY = y - zoneLineBox.Y;
    float cosOrientation = std::cos(zoneLineBox.Orientation);
    float sinOrientation = std::sin(zoneLineBox.Orientation);
    float alongLength = offsetX * cosOrientation + offsetY * sinOrientation;
    float alongWidth = -offsetX * sinOrientation + offsetY * cosOrientation;
    return std::fabs(alongLength) < zoneLineBox.Length * 0.5f && std::fabs(alongWidth) < zoneLineBox.Width * 0.5f
        && std::fabs(z - zoneLineBox.Z) < zoneLineBox.Height * 0.5f;
}

// How far a point inside the box goes along a direction before it leaves the box's sides
static float GetEverQuestZoneLineBoxExitDistance(EverQuestZoneLineBox const& zoneLineBox, float x, float y, float directionX, float directionY)
{
    float offsetX = x - zoneLineBox.X;
    float offsetY = y - zoneLineBox.Y;
    float cosOrientation = std::cos(zoneLineBox.Orientation);
    float sinOrientation = std::sin(zoneLineBox.Orientation);
    float positions[2] = { offsetX * cosOrientation + offsetY * sinOrientation, -offsetX * sinOrientation + offsetY * cosOrientation };
    float directions[2] = { directionX * cosOrientation + directionY * sinOrientation, -directionX * sinOrientation + directionY * cosOrientation };
    float halfSizes[2] = { zoneLineBox.Length * 0.5f, zoneLineBox.Width * 0.5f };
    float exitDistance = std::numeric_limits<float>::max();
    for (int axis = 0; axis < 2; ++axis)
    {
        if (directions[axis] > 0.0001f)
            exitDistance = std::min(exitDistance, (halfSizes[axis] - positions[axis]) / directions[axis]);
        else if (directions[axis] < -0.0001f)
            exitDistance = std::min(exitDistance, (-halfSizes[axis] - positions[axis]) / directions[axis]);
    }
    return std::max(exitDistance, 0.0f);
}

void EverQuestMod::MoveZoneLineArrivalOutOfZoneLines(uint32 mapID, EQZoneMap const* zoneMap, float& x, float& y, float& z, float orientation)
{
    auto zoneLineBoxesIter = ZoneLineBoxesByMapID.find(mapID);
    if (zoneLineBoxesIter == ZoneLineBoxesByMapID.end())
        return;
    vector<EverQuestZoneLineBox> const& zoneLineBoxes = zoneLineBoxesIter->second;
    for (int move = 0; move < EQ_ZONE_LINE_ARRIVAL_MAX_MOVES; ++move)
    {
        EverQuestZoneLineBox const* holdingBox = nullptr;
        for (EverQuestZoneLineBox const& zoneLineBox : zoneLineBoxes)
        {
            if (IsPointInEverQuestZoneLineBox(zoneLineBox, x, y, z) == true)
            {
                holdingBox = &zoneLineBox;
                break;
            }
        }
        if (holdingBox == nullptr)
            return;

        // Forward first (the way the player is going into the zone), then out through the box's sides, nearest first.  A spot past a wall,
        // or off the zone's geometry (a kept facing can point back out of the zone, and zone lines often sit at the end of a tunnel),
        // doesn't count
        float cosBox = std::cos(holdingBox->Orientation);
        float sinBox = std::sin(holdingBox->Orientation);
        float directions[5][2] = { { std::cos(orientation), std::sin(orientation) }, { cosBox, sinBox }, { -cosBox, -sinBox }, { -sinBox, cosBox },
            { sinBox, -cosBox } };
        float moveDistances[5];
        for (int directionIndex = 0; directionIndex < 5; ++directionIndex)
            moveDistances[directionIndex] = GetEverQuestZoneLineBoxExitDistance(*holdingBox, x, y, directions[directionIndex][0], directions[directionIndex][1])
                + EQ_ZONE_LINE_ARRIVAL_CLEARANCE;
        for (int sortedCount = 2; sortedCount < 5; ++sortedCount)
        {
            for (int directionIndex = sortedCount; directionIndex > 1 && moveDistances[directionIndex] < moveDistances[directionIndex - 1]; --directionIndex)
            {
                std::swap(moveDistances[directionIndex], moveDistances[directionIndex - 1]);
                std::swap(directions[directionIndex][0], directions[directionIndex - 1][0]);
                std::swap(directions[directionIndex][1], directions[directionIndex - 1][1]);
            }
        }
        bool moved = false;
        for (int directionIndex = 0; directionIndex < 5 && moved == false; ++directionIndex)
        {
            float moveDistance = moveDistances[directionIndex];
            float movedX = x + directions[directionIndex][0] * moveDistance;
            float movedY = y + directions[directionIndex][1] * moveDistance;
            float movedZ = z;
            if (AlignZoneLineArrivalToGround(zoneMap, movedX, movedY, movedZ) == false)
                continue;
            if (zoneMap->IsInLineOfSight(x, y, z + EQ_ZONE_LINE_ARRIVAL_LOS_HEIGHT, movedX, movedY, movedZ + EQ_ZONE_LINE_ARRIVAL_LOS_HEIGHT) == false)
                continue;
            x = movedX;
            y = movedY;
            z = movedZ;
            moved = true;
        }
        if (moved == false)
        {
            LOG_DEBUG("module.EverQuest", "EverQuestMod: zone line arrival on map {} at ({}, {}, {}) is in zone line {} with no clear way out", mapID, x, y, z, holdingBox->AreaTriggerID);
            return;
        }
    }
}

bool EverQuestMod::IsBlockedByAgroZDistance(WorldObject const* source, WorldObject const* target, float maxAgroZDistance)
{
    if (maxAgroZDistance < 0.0f)
        return false;
    if (source == nullptr || target == nullptr)
        return false;
    return std::fabs(source->GetPositionZ() - target->GetPositionZ()) > maxAgroZDistance;
}

bool EverQuestMod::IsMapRestrictedByExpansion(uint32 mapID)
{
    // A negative maximum disables the restriction entirely
    if (ConfigMapMaxExpansionID < 0)
        return false;

    // Only EverQuest zones carry an expansion, so anything else (like Azeroth) is left to other rules
    auto zoneIt = ZoneByMapID.find(mapID);
    if (zoneIt == ZoneByMapID.end())
        return false;

    return zoneIt->second.ExpansionID > ConfigMapMaxExpansionID;
}

// For a Luclin change that an expansion 2 server's own data can't keep out.  The converter writes no expansion setting, but it leaves out every zone past the
// expansion it ran at, so only a Luclin or later conversion has a Luclin zone.  This is what was converted, not what EverQuest.Map.MaxExpansionID lets players into
bool EverQuestMod::IsLuclinServer() const
{
    return HighestZoneExpansionID >= EQ_EXPANSION_ID_SHADOWS_OF_LUCLIN;
}

bool EverQuestMod::IsMapRestrictedForPlayers(uint32 mapID)
{
    if (ConfigMapRestrictPlayersToNorrath == true && (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax))
        return true;
    return IsMapRestrictedByExpansion(mapID);
}

bool EverQuestMod::RelocatePlayerOutOfRestrictedMap(Player* player)
{
    // The bind point is preferred, but it is no help if it sits on a restricted map itself
    uint32 bindMapID = 0;
    float bindX = 0;
    float bindY = 0;
    float bindZ = 0;
    if (TryGetEQBindHomePosition(player, bindMapID, bindX, bindY, bindZ) == true && IsMapRestrictedForPlayers(bindMapID) == false)
    {
        player->TeleportTo({ bindMapID, {bindX, bindY, bindZ, player->GetOrientation()} });
        return true;
    }

    // Fall back on where this race and class starts out in Norrath
    if (HasCreatePlayerData(player->getRace(), player->getClass()) == false)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod could not relocate player {} with GUID {} off of restricted map {}, as they have no EverQuest bind point and no EverQuest create data for race {} and class {}",
            player->GetName(), player->GetGUID().GetCounter(), player->GetMapId(), player->getRace(), player->getClass());
        return false;
    }

    // A town picked at creation can be on a restricted map when the normal one isn't
    const EverQuestPlayerCreateInfo* createInfo = &GetPlayerCreateInfoForPlayer(player);
    if (IsMapRestrictedForPlayers(createInfo->MapID) == true)
        createInfo = &GetPlayerCreateInfo(player->getRace(), player->getClass());
    if (IsMapRestrictedForPlayers(createInfo->MapID) == true)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod could not relocate player {} with GUID {} off of restricted map {}, as their EverQuest start map {} is restricted as well. Check EverQuest.Map.MaxExpansionID and EverQuest.Map.RestrictPlayersToNorrath",
            player->GetName(), player->GetGUID().GetCounter(), player->GetMapId(), createInfo->MapID);
        return false;
    }

    player->TeleportTo({ createInfo->MapID, {createInfo->PositionX, createInfo->PositionY, createInfo->PositionZ, createInfo->Orientation} });
    return true;
}

void EverQuestMod::UpdateRestrictedMapPlayerCheck(uint32 diff)
{
    if (ConfigMapRestrictedMapCheckIntervalInSeconds == 0)
        return;

    // Nothing can be restricted unless at least one of the map rules is turned on
    if (ConfigMapRestrictPlayersToNorrath == false && ConfigMapMaxExpansionID < 0)
        return;

    uint32 intervalInMS = ConfigMapRestrictedMapCheckIntervalInSeconds * IN_MILLISECONDS;
    RestrictedMapCheckTimerInMS += diff;
    if (RestrictedMapCheckTimerInMS < intervalInMS)
        return;
    RestrictedMapCheckTimerInMS = 0;

    WorldSessionMgr::SessionMap const& sessions = sWorldSessionMgr->GetAllSessions();
    for (WorldSessionMgr::SessionMap::const_iterator sessionIter = sessions.begin(); sessionIter != sessions.end(); ++sessionIter)
    {
        if (sessionIter->second == nullptr)
            continue;
        Player* player = sessionIter->second->GetPlayer();
        if (player == nullptr || player->IsInWorld() == false || player->IsGameMaster() == true)
            continue;

        // A teleport already in flight gets to land before being judged on where it left from
        if (player->IsBeingTeleported() == true)
            continue;

        if (IsMapRestrictedForPlayers(player->GetMapId()) == false)
            continue;

        if (RelocatePlayerOutOfRestrictedMap(player) == true)
            ChatHandler(player->GetSession()).PSendSysMessage("You have been returned, as you were somewhere you are not permitted to be.");
    }
}

// Like the restricted map sweep this runs from the world update, after the map updates have been waited on, so it can look at every
// online player and move them.  The schedule comes from the wall clock, so a restart keeps the same times and nothing has to be saved
void EverQuestMod::UpdateTimedPorts(uint32 diff)
{
    if (TimedPorts.empty() == true && TimedPortWarnings.empty() == true)
        return;

    TimedPortCheckTimerInMS += diff;
    if (TimedPortCheckTimerInMS < IN_MILLISECONDS)
        return;
    TimedPortCheckTimerInMS = 0;

    uint64 currentTimeInSeconds = (uint64)GameTime::GetGameTime().count();
    vector<const EverQuestTimedPort*> duePorts;
    for (EverQuestTimedPort& timedPort : TimedPorts)
    {
        uint64 cycleNumber = (currentTimeInSeconds - timedPort.OffsetInSeconds) / timedPort.CycleInSeconds;
        if (cycleNumber == timedPort.LastCycleNumber)
            continue;
        if (timedPort.LastCycleNumber != 0)
            duePorts.push_back(&timedPort);
        timedPort.LastCycleNumber = cycleNumber;
    }
    vector<const EverQuestTimedPortWarning*> dueWarnings;
    for (EverQuestTimedPortWarning& timedPortWarning : TimedPortWarnings)
    {
        uint64 cycleNumber = (currentTimeInSeconds - timedPortWarning.OffsetInSeconds) / timedPortWarning.CycleInSeconds;
        if (cycleNumber == timedPortWarning.LastCycleNumber)
            continue;
        if (timedPortWarning.LastCycleNumber != 0)
            dueWarnings.push_back(&timedPortWarning);
        timedPortWarning.LastCycleNumber = cycleNumber;
    }
    if (duePorts.empty() == true && dueWarnings.empty() == true)
        return;

    WorldSessionMgr::SessionMap const& sessions = sWorldSessionMgr->GetAllSessions();
    for (WorldSessionMgr::SessionMap::const_iterator sessionIter = sessions.begin(); sessionIter != sessions.end(); ++sessionIter)
    {
        if (sessionIter->second == nullptr)
            continue;
        Player* player = sessionIter->second->GetPlayer();
        if (player == nullptr || player->IsInWorld() == false || player->IsBeingTeleported() == true)
            continue;

        for (const EverQuestTimedPortWarning* timedPortWarning : dueWarnings)
        {
            if (player->GetMapId() != timedPortWarning->MapID)
                continue;
            if (timedPortWarning->Radius > 0 && player->GetExactDist2d(timedPortWarning->X, timedPortWarning->Y) > timedPortWarning->Radius)
                continue;
            ChatHandler(player->GetSession()).SendSysMessage(timedPortWarning->Text);
        }

        for (const EverQuestTimedPort* timedPort : duePorts)
        {
            if (player->GetMapId() != timedPort->MapID || player->GetExactDist(timedPort->X, timedPort->Y, timedPort->Z) > timedPort->Radius)
                continue;
            ApplyTimedPortToPlayer(player, *timedPort);
            break;
        }
    }
}

void EverQuestMod::ApplyTimedPortToPlayer(Player* player, const EverQuestTimedPort& timedPort)
{
    if (player->IsAlive() == false || player->IsInFlight() == true)
        return;

    if (timedPort.RequiredItemTemplateID != 0 && player->HasItemCount(timedPort.RequiredItemTemplateID, 1) == false)
    {
        if (timedPort.MissingItemText.empty() == false)
            ChatHandler(player->GetSession()).SendSysMessage(timedPort.MissingItemText);
        return;
    }

    // The token is taken before the player leaves, while they are still in the world, so that a disconnect during a far port's load (which saves the character
    // at the destination) can't keep both the token and the port
    if (timedPort.RequiredItemTemplateID != 0)
        player->DestroyItemCount(timedPort.RequiredItemTemplateID, 1, true);
    bool isPorting = player->TeleportTo({ timedPort.DestinationMapID, {timedPort.DestinationX, timedPort.DestinationY, timedPort.DestinationZ, timedPort.DestinationOrientation} });
    uint32 arrivalMapID = timedPort.DestinationMapID;
    Position arrivalPosition(timedPort.DestinationX, timedPort.DestinationY, timedPort.DestinationZ);

    // A port into a zone the character has a private copy of is sent on to the copy (OnPlayerBeforeTeleport), which reports this teleport as refused while the
    // player is already on the way.  The sweep never ports a player who was already being teleported, so a far teleport now is that one
    if (isPorting == false && player->IsBeingTeleportedFar() == true)
    {
        isPorting = true;
        arrivalMapID = player->GetTeleportDest().GetMapId();
        arrivalPosition.Relocate(player->GetTeleportDest().GetPositionX(), player->GetTeleportDest().GetPositionY(), player->GetTeleportDest().GetPositionZ());
    }
    if (isPorting == false)
    {
        if (timedPort.RequiredItemTemplateID != 0)
            GiveBackTimedPortToken(player, timedPort.RequiredItemTemplateID);
        return;
    }

    // A port within the map is done.  One to another map can still be turned back when the player arrives (the core sends them home then), so the token is
    // given back if they land anywhere else
    if (timedPort.RequiredItemTemplateID == 0 || arrivalMapID == timedPort.MapID)
        return;
    EverQuestPlayerTimedPortTokenState* tokenState = player->CustomData.GetDefault<EverQuestPlayerTimedPortTokenState>(EQ_PLAYER_CUSTOMDATA_TIMEDPORTTOKEN);
    tokenState->ItemTemplateID = timedPort.RequiredItemTemplateID;
    tokenState->DestinationMapID = arrivalMapID;
    tokenState->DestinationX = arrivalPosition.GetPositionX();
    tokenState->DestinationY = arrivalPosition.GetPositionY();
    tokenState->DestinationZ = arrivalPosition.GetPositionZ();
}

// Runs as the player is added to their new map, from the world update's session handling like the port itself.  The map alone can't tell a landed port from
// one the core turned back to a bind point on that same map, so the arrival also has to be near where the port was going
void EverQuestMod::SettleTimedPortTokenOnMapChange(Player* player)
{
    EverQuestPlayerTimedPortTokenState* tokenState = player->CustomData.Get<EverQuestPlayerTimedPortTokenState>(EQ_PLAYER_CUSTOMDATA_TIMEDPORTTOKEN);
    if (tokenState == nullptr || tokenState->ItemTemplateID == 0)
        return;
    uint32 itemTemplateID = tokenState->ItemTemplateID;
    uint32 destinationMapID = tokenState->DestinationMapID;
    float destinationX = tokenState->DestinationX;
    float destinationY = tokenState->DestinationY;
    float destinationZ = tokenState->DestinationZ;
    tokenState->ItemTemplateID = 0;
    tokenState->DestinationMapID = 0;
    if (player->GetMapId() != destinationMapID || player->GetExactDist(destinationX, destinationY, destinationZ) > EQ_TIMED_PORT_ARRIVAL_TOLERANCE_IN_YARDS)
        GiveBackTimedPortToken(player, itemTemplateID);
}

// The slot the token left is normally still free, and the mail is for when it isn't
void EverQuestMod::GiveBackTimedPortToken(Player* player, uint32 itemTemplateID)
{
    ItemPosCountVec destinationPosition;
    if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destinationPosition, itemTemplateID, 1) == EQUIP_ERR_OK)
    {
        Item* returnedItem = player->StoreNewItem(destinationPosition, itemTemplateID, true);
        if (returnedItem != nullptr)
        {
            player->SendNewItem(returnedItem, 1, true, false);
            return;
        }
    }

    Item* mailedItem = Item::CreateItem(itemTemplateID, 1, player);
    if (mailedItem == nullptr)
    {
        LOG_ERROR("module.EverQuest", "Could not hand timed port token {} back to player {} after the port was turned back", itemTemplateID, player->GetGUID().ToString());
        return;
    }
    CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
    mailedItem->SaveToDB(transaction);
    MailDraft mailDraft("Returned token", "Your passage was turned back, so the token it took has been sent back to you.");
    mailDraft.AddItem(mailedItem);
    mailDraft.SendMailTo(transaction, MailReceiver(player), MailSender(MAIL_NORMAL, player->GetGUID().GetCounter(), MAIL_STATIONERY_DEFAULT), MAIL_CHECK_MASK_COPIED);
    CharacterDatabase.CommitTransaction(transaction);
    if (player->GetSession() != nullptr)
        ChatHandler(player->GetSession()).SendSysMessage("Your bags were full, so the token your turned back passage took has been mailed to you.");
}

void EverQuestMod::SendPlayerToZoneSafePoint(Player* player, bool includeGroup)
{
    // In-zone succor sends to the safe point of the zone the caster is currently in
    uint32 mapID = player->GetMapId();
    if (ZoneSafePointByMapID.find(mapID) == ZoneSafePointByMapID.end())
    {
        ChatHandler(player->GetSession()).PSendSysMessage("There is no safe location in this zone. Spell failed.");
        return;
    }

    const EverQuestZoneSafePoint& zoneSafePoint = ZoneSafePointByMapID[mapID];
    player->TeleportTo({ mapID, {zoneSafePoint.X, zoneSafePoint.Y, zoneSafePoint.Z, zoneSafePoint.Orientation} });

    // Party-target succor also pulls the caster's living group members that share the same zone to the safe point
    if (includeGroup == true)
    {
        Group* group = player->GetGroup();
        if (group != nullptr)
        {
            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                Player* member = itr->GetSource();
                if (member == nullptr || member == player)
                    continue;
                if (member->IsAlive() == false || member->IsInWorld() == false)
                    continue;
                if (member->GetMapId() != mapID)
                    continue;
                member->TeleportTo({ mapID, {zoneSafePoint.X, zoneSafePoint.Y, zoneSafePoint.Z, zoneSafePoint.Orientation} });
            }
        }
    }
}

void EverQuestMod::ProcessForage(Player* player)
{
    if (player == nullptr)
        return;
    if (player->GetMap() == nullptr)
        return;
    uint32 mapID = player->GetMap()->GetId();
    if (mapID < EverQuest->ConfigSystemMapDBCIDMin || mapID > EverQuest->ConfigSystemMapDBCIDMax)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("There is nothing to forage outside of Norrath.");
        return;
    }

    // Forage rows only exist for the open world copy of a zone, so a raid instance copy forages from its open world map's list
    mapID = GetOpenWorldMapIDForMapID(mapID);
    vector<EverQuestForageZoneItem> forageZoneItems = GetForageZoneItemsInMap(mapID);
    if (forageZoneItems.empty() == true)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("This area has nothing to forage.");
        return;
    }
    // Looked up rather than indexed, since operator[] on a miss would insert into a table that every map thread reads without a lock
    auto totalChanceIter = ForageZoneItemTotalChanceByMapID.find(mapID);
    if (totalChanceIter == ForageZoneItemTotalChanceByMapID.end())
    {
        ChatHandler(player->GetSession()).PSendSysMessage("This area has nothing to forage.");
        return;
    }
    int32 roll = (int32)urand(0, totalChanceIter->second);
    for (const EverQuestForageZoneItem& zoneItem : forageZoneItems)
    {
        roll -= zoneItem.Chance;
        if (roll <= 0)
        {
            ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(zoneItem.ItemTemplateID);
            if (!itemTemplate)
            {
                ChatHandler(player->GetSession()).PSendSysMessage("You fail to locate any food nearby.");
                return;
            }

            ItemPosCountVec destPosition;
            InventoryResult invResult = player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destPosition, zoneItem.ItemTemplateID, 1);
            if (invResult == EQUIP_ERR_OK)
                player->StoreNewItem(destPosition, zoneItem.ItemTemplateID, true);
            else
            {
                ChatHandler(player->GetSession()).PSendSysMessage("You lack the space to pick anything up.");
                return;
            }

            string itemLink = "|cffffffff|Hitem:" + to_string(zoneItem.ItemTemplateID) + ":0:0:0:0:0:0:0:0:0|h[" + itemTemplate->Name1 + "]|h|r";
            ChatHandler(player->GetSession()).PSendSysMessage("You have recieved: " + itemLink);
            if (zoneItem.ForageType == EQ_FORAGE_TYPE_FOOD)
                ChatHandler(player->GetSession()).PSendSysMessage("You have scrounged up some food.");
            else if (zoneItem.ForageType == EQ_FORAGE_TYPE_DRINK)
                ChatHandler(player->GetSession()).PSendSysMessage("You have scrounged up some water.");
            else if (zoneItem.ForageType == EQ_FORAGE_TYPE_BAIT)
                ChatHandler(player->GetSession()).PSendSysMessage("You have scrounged up some fishing grubs.");
            else
                ChatHandler(player->GetSession()).PSendSysMessage("You have scrounged up something that doesn't look edible.");
            return;
        }
    }
    ChatHandler(player->GetSession()).PSendSysMessage("You fail to locate any food nearby.");
}
