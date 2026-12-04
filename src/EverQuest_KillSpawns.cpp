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

// Kill spawns and reactions: what a creature death, hail, quest or proximity triggers, reaction walks and arrival actions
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

void EverQuestMod::LoadCreatureKillSpawnData()
{
    CreatureKillSpawnsByTriggerCreatureTemplateID.clear();
    KillSpawnWatchFlagsByCreatureTemplateID.clear();
    ProximityKillSpawnRadiusByCreatureTemplateID.clear();
    OneTimeProximityKillSpawnCreatureTemplateIDs.clear();
    OocTimerKillSpawnDurationMSByCreatureTemplateID.clear();
    CombatTimerKillSpawnIntervalMSByCreatureTemplateID.clear();
    SelfDespawnOocTimerKeys.clear();
    PersistentEventSpawnKeys.clear();

    // Rows load in ID order, since alt groups that play in sequence step through their alternatives in the order they are first seen
    QueryResult queryResult = WorldDatabase.Query("SELECT ID, TriggerCreatureTemplateID, TriggerTypeID, MapID, ActionType, TargetCreatureTemplateID, Chance, AltGroup, AltID, AltWeight, SpawnAtCorpse, PositionX, PositionY, PositionZ, Orientation, DelayMinMS, DelayMaxMS, OnlyIfNotAliveCreatureTemplateID, RequireDeadCreatureTemplateIDs, RequireAliveCreatureTemplateIDs, AddToHateList, TriggerMinLevel, TriggerMaxLevel, RespawnTimeSec, RespawnUsesRaidLockout, TriggerRadius, SpellID, PathListID, ArrivalBehavior, IsPersistent, SayText, TriggerMinZ, TriggerMaxZ, TriggerCrossZ, TargetSpawnPointIDs FROM mod_everquest_creature_kill_spawn ORDER BY ID;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestCreatureKillSpawn killSpawn;
            killSpawn.ID = fields[0].Get<uint32>();
            killSpawn.TriggerCreatureTemplateID = fields[1].Get<uint32>();
            killSpawn.TriggerTypeID = fields[2].Get<uint8>();
            killSpawn.MapID = fields[3].Get<uint32>();
            killSpawn.ActionType = fields[4].Get<uint8>();
            killSpawn.TargetCreatureTemplateID = fields[5].Get<uint32>();
            killSpawn.Chance = fields[6].Get<float>();
            killSpawn.AltGroup = fields[7].Get<uint32>();
            killSpawn.AltID = fields[8].Get<uint32>();
            killSpawn.AltWeight = fields[9].Get<float>();
            killSpawn.SpawnAtCorpse = fields[10].Get<uint8>() != 0;
            killSpawn.PositionX = fields[11].Get<float>();
            killSpawn.PositionY = fields[12].Get<float>();
            killSpawn.PositionZ = fields[13].Get<float>();
            killSpawn.Orientation = fields[14].Get<float>();
            killSpawn.DelayMinMS = fields[15].Get<uint32>();
            killSpawn.DelayMaxMS = fields[16].Get<uint32>();
            killSpawn.OnlyIfNotAliveCreatureTemplateID = fields[17].Get<uint32>();
            string requireDeadString = fields[18].Get<string>();
            for (std::string_view idToken : Acore::Tokenize(requireDeadString, ',', false))
                killSpawn.RequireDeadCreatureTemplateIDs.push_back(Acore::StringTo<uint32>(idToken).value_or(0));
            string requireAliveString = fields[19].Get<string>();
            for (std::string_view idToken : Acore::Tokenize(requireAliveString, ',', false))
                killSpawn.RequireAliveCreatureTemplateIDs.push_back(Acore::StringTo<uint32>(idToken).value_or(0));
            killSpawn.AddToHateList = fields[20].Get<uint8>() != 0;
            killSpawn.TriggerMinLevel = fields[21].Get<uint32>();
            killSpawn.TriggerMaxLevel = fields[22].Get<uint32>();
            killSpawn.RespawnTimeSec = fields[23].Get<uint32>();
            killSpawn.RespawnUsesRaidLockout = fields[24].Get<uint8>() != 0;
            killSpawn.TriggerRadius = fields[25].Get<float>();
            killSpawn.SpellID = fields[26].Get<uint32>();
            killSpawn.PathListID = fields[27].Get<uint32>();
            killSpawn.ArrivalBehavior = fields[28].Get<uint8>();
            killSpawn.IsPersistent = fields[29].Get<uint8>() != 0;
            killSpawn.SayText = fields[30].Get<string>();
            killSpawn.TriggerMinZ = fields[31].Get<float>();
            killSpawn.TriggerMaxZ = fields[32].Get<float>();
            killSpawn.TriggerCrossZ = fields[33].Get<float>();
            string targetSpawnPointsString = fields[34].Get<string>();
            for (std::string_view idToken : Acore::Tokenize(targetSpawnPointsString, ',', false))
                killSpawn.TargetSpawnPointIDs.insert(Acore::StringTo<uint32>(idToken).value_or(0));
            if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_SPAWN && killSpawn.IsPersistent == true)
                PersistentEventSpawnKeys.insert((static_cast<uint64>(killSpawn.MapID) << 32) | killSpawn.TargetCreatureTemplateID);
            if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_ROOT)
                KillSpawnWatchFlagsByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID] |= EQ_KILLSPAWN_WATCH_FLAG_ROOT;
            if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_ATTACKPLAYER)
            {
                // A row that names no one sends the trigger creature itself
                uint32 attackerCreatureTemplateID = (killSpawn.TargetCreatureTemplateID != 0 ? killSpawn.TargetCreatureTemplateID : killSpawn.TriggerCreatureTemplateID);
                KillSpawnWatchFlagsByCreatureTemplateID[attackerCreatureTemplateID] |= EQ_KILLSPAWN_WATCH_FLAG_ATTACKER;
            }
            if (killSpawn.TriggerTypeID == EQ_KILLSPAWN_TRIGGER_EVADE)
                KillSpawnWatchFlagsByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID] |= EQ_KILLSPAWN_WATCH_FLAG_EVADE;
            else if (killSpawn.TriggerTypeID == EQ_KILLSPAWN_TRIGGER_SPAWN)
                KillSpawnWatchFlagsByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID] |= EQ_KILLSPAWN_WATCH_FLAG_SPAWN;
            else if (killSpawn.TriggerTypeID == EQ_KILLSPAWN_TRIGGER_PROXIMITY)
            {
                if (killSpawn.TriggerRadius <= 0)
                    LOG_ERROR("module.EverQuest", "EverQuestMod::LoadCreatureKillSpawnData kill spawn ID {} has a proximity trigger with no radius, so it will never fire", killSpawn.ID);
                else
                {
                    // Who is inside is tracked once per creature, so every proximity row of a template shares one radius
                    float& templateRadius = ProximityKillSpawnRadiusByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID];
                    if (templateRadius != 0 && templateRadius != killSpawn.TriggerRadius)
                        LOG_ERROR("module.EverQuest", "EverQuestMod::LoadCreatureKillSpawnData kill spawn ID {} has a different proximity radius than the other proximity rows of creature template {}, and the largest one is used for all of them", killSpawn.ID, killSpawn.TriggerCreatureTemplateID);
                    KillSpawnWatchFlagsByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID] |= EQ_KILLSPAWN_WATCH_FLAG_PROXIMITY;
                    if (killSpawn.TriggerRadius > templateRadius)
                        templateRadius = killSpawn.TriggerRadius;
                    if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_DESPAWN && killSpawn.SpawnAtCorpse == true && killSpawn.TargetCreatureTemplateID == killSpawn.TriggerCreatureTemplateID)
                        OneTimeProximityKillSpawnCreatureTemplateIDs.insert(killSpawn.TriggerCreatureTemplateID);
                }
            }
            else if (killSpawn.TriggerTypeID == EQ_KILLSPAWN_TRIGGER_OOCTIMER)
            {
                // This delay is the out-of-combat (ooc) countdouwn duration and the creature's countdown uses the longest duration
                if (killSpawn.DelayMinMS == 0)
                    LOG_ERROR("module.EverQuest", "EverQuestMod::LoadCreatureKillSpawnData kill spawn ID {} has an ooctimer trigger with no delay duration, so it will never fire", killSpawn.ID);
                else
                {
                    KillSpawnWatchFlagsByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID] |= EQ_KILLSPAWN_WATCH_FLAG_OOCTIMER;
                    if (killSpawn.DelayMinMS > OocTimerKillSpawnDurationMSByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID])
                        OocTimerKillSpawnDurationMSByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID] = killSpawn.DelayMinMS;

                    // Only a self despawn that can't be skipped by a roll or a requirement counts as the creature's own despawn timer
                    if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_DESPAWN && killSpawn.TargetCreatureTemplateID == killSpawn.TriggerCreatureTemplateID && killSpawn.Chance >= 100 &&
                        killSpawn.AltGroup == 0 && killSpawn.TriggerMinLevel == 0 && killSpawn.TriggerMaxLevel == 0 && killSpawn.RequireDeadCreatureTemplateIDs.empty() == true &&
                        killSpawn.RequireAliveCreatureTemplateIDs.empty() == true)
                        SelfDespawnOocTimerKeys.insert((static_cast<uint64>(killSpawn.MapID) << 32) | killSpawn.TriggerCreatureTemplateID);
                }
            }
            else if (killSpawn.TriggerTypeID == EQ_KILLSPAWN_TRIGGER_COMBATTIMER)
            {
                // This delay is how often the row fires while the creature fights, and the creature's countdown uses the shortest one
                if (killSpawn.DelayMinMS == 0)
                    LOG_ERROR("module.EverQuest", "EverQuestMod::LoadCreatureKillSpawnData kill spawn ID {} has a combattimer trigger with no delay interval, so it will never fire", killSpawn.ID);
                else
                {
                    KillSpawnWatchFlagsByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID] |= EQ_KILLSPAWN_WATCH_FLAG_COMBATTIMER;
                    uint32& templateIntervalMS = CombatTimerKillSpawnIntervalMSByCreatureTemplateID[killSpawn.TriggerCreatureTemplateID];
                    if (templateIntervalMS == 0 || killSpawn.DelayMinMS < templateIntervalMS)
                        templateIntervalMS = killSpawn.DelayMinMS;
                }
            }
            CreatureKillSpawnsByTriggerCreatureTemplateID[killSpawn.TriggerCreatureTemplateID].push_back(killSpawn);
        } while (queryResult->NextRow());
    }
}

// Note: runs at world startup (OnStartup) which runs before sObjectMgr has any creature spawns
void EverQuestMod::ResolveKillSpawnRespawnTargetSpawnPoints()
{
    // The spawn points of every creature a row requires dead or alive, so a requirement judged when an action runs can count one whose grid isn't loaded
    // (IsCreatureTemplateAliveInMapIncludingUnloaded).  Grouped by map, as the open world zone and its instance copies each have their own spawn rows
    KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID.clear();
    unordered_set<uint32> requiredCreatureTemplateIDs;
    for (auto const& killSpawnPair : CreatureKillSpawnsByTriggerCreatureTemplateID)
        for (EverQuestCreatureKillSpawn const& killSpawn : killSpawnPair.second)
        {
            requiredCreatureTemplateIDs.insert(killSpawn.RequireDeadCreatureTemplateIDs.begin(), killSpawn.RequireDeadCreatureTemplateIDs.end());
            requiredCreatureTemplateIDs.insert(killSpawn.RequireAliveCreatureTemplateIDs.begin(), killSpawn.RequireAliveCreatureTemplateIDs.end());
            if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_DESPAWN && killSpawn.IsPersistent == true)
            {
                requiredCreatureTemplateIDs.insert(killSpawn.TriggerCreatureTemplateID);
                requiredCreatureTemplateIDs.insert(killSpawn.TargetCreatureTemplateID);
            }
        }
    if (requiredCreatureTemplateIDs.empty() == false)
    {
        for (auto const& creatureDataPair : sObjectMgr->GetAllCreatureData())
        {
            CreatureData const& creatureData = creatureDataPair.second;
            for (uint32 creatureTemplateID : { creatureData.id, creatureData.id2, creatureData.id3 })
                if (creatureTemplateID != 0 && requiredCreatureTemplateIDs.find(creatureTemplateID) != requiredCreatureTemplateIDs.end())
                {
                    KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID[creatureData.mapid][creatureTemplateID].push_back(creatureDataPair.first);
                    break;
                }
        }
    }

    for (auto& killSpawnPair : CreatureKillSpawnsByTriggerCreatureTemplateID)
    {
        for (EverQuestCreatureKillSpawn& killSpawn : killSpawnPair.second)
        {
            if (killSpawn.ActionType != EQ_KILLSPAWN_ACTION_RESPAWNTARGET)
                continue;

            // The instance copies of the zone have their own spawn rows, so targets resolve for those maps too when they exist
            uint32 instanceRaidLowMapID = GetInstanceRaidLowMapIDForMap(killSpawn.MapID);
            uint32 instanceDungeonMapID = GetInstanceDungeonMapIDForMap(killSpawn.MapID);
            for (auto const& creatureDataPair : sObjectMgr->GetAllCreatureData())
            {
                CreatureData const& creatureData = creatureDataPair.second;
                if (creatureData.mapid != killSpawn.MapID && (instanceRaidLowMapID == 0 || creatureData.mapid != instanceRaidLowMapID) && (instanceDungeonMapID == 0 || creatureData.mapid != instanceDungeonMapID))
                    continue;
                if (creatureData.id != killSpawn.TargetCreatureTemplateID && creatureData.id2 != killSpawn.TargetCreatureTemplateID && creatureData.id3 != killSpawn.TargetCreatureTemplateID)
                    continue;
                killSpawn.TargetSpawnIDsByMapID[creatureData.mapid].push_back(creatureDataPair.first);
            }
            if (killSpawn.TargetSpawnIDsByMapID.find(killSpawn.MapID) == killSpawn.TargetSpawnIDsByMapID.end())
                LOG_ERROR("module.EverQuest", "EverQuestMod::ResolveKillSpawnRespawnTargetSpawnPoints found no spawn points for kill spawn ID {} with target creature template {} on map {}", killSpawn.ID, killSpawn.TargetCreatureTemplateID, killSpawn.MapID);
        }
    }
}

bool EverQuestMod::HasAliveCreatureWithEntryInMap(Map* map, uint32 creatureTemplateID, Creature* ignoreCreature)
{
    uint64 mapInstanceKey = GetMapInstanceKey(map);
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIter = AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.find(mapInstanceKey);
    if (mapIter == AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.end())
        return false;
    auto entryIter = mapIter->second.find(creatureTemplateID);
    if (entryIter == mapIter->second.end())
        return false;
    for (Creature* creature : entryIter->second)
    {
        if (creature == ignoreCreature)
            continue;
        if (creature->IsAlive() == true)
            return true;
    }
    return false;
}

// A creature counts as alive if one of its template is loaded and alive, or if one of its spawn points on this map is in a grid that isn't loaded and isn't
// waiting out a respawn (so it would be there, alive, as soon as the grid loaded).  A spawn point only carries a respawn time while its creature is dead, and
// keeps it through restarts.  A template with no spawn points (one only ever summoned) is judged by the loaded creatures alone
bool EverQuestMod::IsCreatureTemplateAliveInMapIncludingUnloaded(Map* map, uint32 creatureTemplateID)
{
    if (HasAliveCreatureWithEntryInMap(map, creatureTemplateID, nullptr) == true)
        return true;
    auto mapIter = KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID.find(map->GetId());
    if (mapIter == KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID.end())
        return false;
    auto templateIter = mapIter->second.find(creatureTemplateID);
    if (templateIter == mapIter->second.end())
        return false;
    time_t now = GameTime::GetGameTime().count();
    for (ObjectGuid::LowType spawnID : templateIter->second)
    {
        // A loaded one was already looked at above.  A respawn time that has run out in a grid nobody loaded is a creature that would be back
        if (map->GetCreatureBySpawnIdStore().count(spawnID) > 0)
            continue;
        time_t respawnTime = map->GetCreatureRespawnTime(spawnID);
        if (respawnTime == 0 || respawnTime <= now)
            return true;
    }
    return false;
}

// The latest pending respawn time among a template's spawn points on this map (0 if none is waiting), loaded or not
time_t EverQuestMod::GetLatestSpawnPointRespawnTimeInMap(Map* map, uint32 creatureTemplateID)
{
    time_t latestRespawnTime = 0;
    auto mapIter = KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID.find(map->GetId());
    if (mapIter == KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID.end())
        return 0;
    auto templateIter = mapIter->second.find(creatureTemplateID);
    if (templateIter == mapIter->second.end())
        return 0;
    for (ObjectGuid::LowType spawnID : templateIter->second)
        latestRespawnTime = std::max(latestRespawnTime, map->GetCreatureRespawnTime(spawnID));
    return latestRespawnTime;
}

// When what a persistent despawn takes away may come back: when the creature it waits on does, so a gate and its boss return together.  On a death row that
// is the creature that died; on a spawn row (a gate coming back into the world while its boss is dead) it is the creatures the row requires dead.  0 when
// the row isn't persistent or there is nothing to wait on
time_t EverQuestMod::GetKillSpawnHoldUntilTime(Map* map, EverQuestPendingKillSpawnAction const& action)
{
    if (action.HoldsUntilSourceReturns == false)
        return 0;
    time_t holdUntilTime = 0;
    if (action.SourceTriggerTypeID == EQ_KILLSPAWN_TRIGGER_DEATH)
    {
        // Its spawn point's saved time (a raid copy's lockout) wins over what the creature itself was given
        if (action.SourceSpawnID != 0)
            holdUntilTime = map->GetCreatureRespawnTime(action.SourceSpawnID);
        if (Creature* source = map->GetCreature(action.SourceCreatureGUID))
            holdUntilTime = std::max(holdUntilTime, source->GetRespawnTime());
    }
    else
    {
        for (uint32 creatureTemplateID : action.RequireDeadCreatureTemplateIDs)
            holdUntilTime = std::max(holdUntilTime, GetLatestSpawnPointRespawnTimeInMap(map, creatureTemplateID));
    }
    return holdUntilTime;
}

// Talking to a creature is the closest analog to saying 'Hail' in EQ.  The gossip opcode is handled in place, so this can run on the creature's map thread or on the world thread, and either way
// everything it sets off goes through the pending queue and executes from the map's own update
void EverQuestMod::ProcessHailKillSpawnsForCreature(Creature* creature, Player* player)
{
    if (creature == nullptr || player == nullptr)
        return;
    uint32 mapID = creature->GetMapId();
    if (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax)
        return;
    if (creature->IsAlive() == false || creature->IsPet() == true || creature->IsControlledByPlayer() == true)
        return;
    ProcessKillSpawnsForCreatureEvent(creature, player, EQ_KILLSPAWN_TRIGGER_HAIL);
}

void EverQuestMod::ProcessKillSpawnsForCreatureEvent(Creature* eventCreature, Unit* otherUnit, uint8 triggerTypeID, uint32 sequenceIndex)
{
    auto killSpawnIter = CreatureKillSpawnsByTriggerCreatureTemplateID.find(eventCreature->GetEntry());
    if (killSpawnIter == CreatureKillSpawnsByTriggerCreatureTemplateID.end())
        return;
    Map* map = eventCreature->GetMap();

    // A spawn trigger that fires again for the same creature (a respawn, or a game event bringing it back) starts its sequence over, so anything its last run still has waiting is called off first.
    // A placed creature is recognized by its spawn point, since it comes back as a new object with a new GUID
    if (triggerTypeID == EQ_KILLSPAWN_TRIGGER_SPAWN)
    {
        ObjectGuid::LowType eventCreatureSpawnID = eventCreature->GetSpawnId();
        std::lock_guard<std::mutex> lock(PendingKillSpawnActionsMutex);
        auto pendingIter = PendingKillSpawnActionsByMapInstanceKey.find(GetMapInstanceKey(map));
        if (pendingIter != PendingKillSpawnActionsByMapInstanceKey.end())
        {
            vector<EverQuestPendingKillSpawnAction>& pendingActions = pendingIter->second;
            for (size_t i = pendingActions.size(); i > 0; --i)
            {
                const EverQuestPendingKillSpawnAction& pendingAction = pendingActions[i - 1];
                if (pendingAction.SourceTriggerTypeID != EQ_KILLSPAWN_TRIGGER_SPAWN)
                    continue;
                if (pendingAction.SourceCreatureGUID == eventCreature->GetGUID() || (eventCreatureSpawnID != 0 && pendingAction.SourceSpawnID == eventCreatureSpawnID))
                    pendingActions.erase(pendingActions.begin() + (i - 1));
            }
            if (pendingActions.empty() == true)
                PendingKillSpawnActionsByMapInstanceKey.erase(pendingIter);
        }
    }

    // Kill spawn rows only exist for the open world copy of a zone, so events inside a raid instance copy match against its open world map
    uint32 mapID = GetOpenWorldMapIDForMapID(map->GetId());
    uint32 eventCreatureLevel = eventCreature->GetLevel();

    // Roll which alternative wins in each alt group (weighted across distinct alt IDs)
    unordered_map<uint32, vector<pair<uint32, float>>> altWeightsByGroup;
    for (const EverQuestCreatureKillSpawn& killSpawn : killSpawnIter->second)
    {
        if (killSpawn.MapID != mapID || killSpawn.TriggerTypeID != triggerTypeID || killSpawn.AltGroup == 0)
            continue;
        bool altSeen = false;
        for (pair<uint32, float>& altWeight : altWeightsByGroup[killSpawn.AltGroup])
            if (altWeight.first == killSpawn.AltID)
                altSeen = true;
        if (altSeen == false)
            altWeightsByGroup[killSpawn.AltGroup].push_back(pair<uint32, float>(killSpawn.AltID, killSpawn.AltWeight));
    }
    unordered_map<uint32, uint32> chosenAltIDByGroup;
    for (auto& altGroup : altWeightsByGroup)
    {
        float totalWeight = 0;
        for (pair<uint32, float>& altWeight : altGroup.second)
            totalWeight += altWeight.second;

        // A group with no weight at all plays its alternatives in order, one per firing, instead of rolling between them
        if (totalWeight <= 0)
        {
            chosenAltIDByGroup[altGroup.first] = altGroup.second[sequenceIndex % altGroup.second.size()].first;
            continue;
        }
        float weightRoll = frand(0, totalWeight);
        for (pair<uint32, float>& altWeight : altGroup.second)
        {
            weightRoll -= altWeight.second;
            if (weightRoll <= 0)
            {
                chosenAltIDByGroup[altGroup.first] = altWeight.first;
                break;
            }
        }
    }

    for (const EverQuestCreatureKillSpawn& killSpawn : killSpawnIter->second)
    {
        if (killSpawn.MapID != mapID)
            continue;
        if (killSpawn.TriggerTypeID != triggerTypeID)
            continue;
        if (killSpawn.TriggerMinLevel > 0 && eventCreatureLevel < killSpawn.TriggerMinLevel)
            continue;
        if (killSpawn.TriggerMaxLevel > 0 && eventCreatureLevel > killSpawn.TriggerMaxLevel)
            continue;
        if (killSpawn.TriggerMinZ != EQ_KILLSPAWN_NO_Z && eventCreature->GetPositionZ() < killSpawn.TriggerMinZ)
            continue;
        if (killSpawn.TriggerMaxZ != EQ_KILLSPAWN_NO_Z && eventCreature->GetPositionZ() > killSpawn.TriggerMaxZ)
            continue;
        if (killSpawn.TriggerCrossZ != EQ_KILLSPAWN_NO_Z)
        {
            // Pulled to another floor than the one it spawns on (a summoned creature's spawn point is where it was summoned)
            float homeX, homeY, homeZ;
            eventCreature->GetRespawnPosition(homeX, homeY, homeZ);
            if ((homeZ > killSpawn.TriggerCrossZ) == (eventCreature->GetPositionZ() > killSpawn.TriggerCrossZ))
                continue;
        }
        if (killSpawn.AltGroup != 0 && chosenAltIDByGroup[killSpawn.AltGroup] != killSpawn.AltID)
            continue;
        if (killSpawn.Chance < 100 && roll_chance_f(killSpawn.Chance) == false)
            continue;
        // A spawn trigger starts a sequence that can run for minutes, so what its rows require is judged when each action runs instead of here.  So is a
        // combat timer's, which then counts creatures whose grids aren't loaded too
        bool requirementFailed = false;
        if (triggerTypeID != EQ_KILLSPAWN_TRIGGER_SPAWN && triggerTypeID != EQ_KILLSPAWN_TRIGGER_COMBATTIMER)
        {
            for (uint32 creatureTemplateID : killSpawn.RequireDeadCreatureTemplateIDs)
                if (HasAliveCreatureWithEntryInMap(map, creatureTemplateID, eventCreature) == true)
                    requirementFailed = true;
            for (uint32 creatureTemplateID : killSpawn.RequireAliveCreatureTemplateIDs)
                if (HasAliveCreatureWithEntryInMap(map, creatureTemplateID, eventCreature) == false)
                    requirementFailed = true;
        }
        if (requirementFailed == true)
            continue;

        EverQuestPendingKillSpawnAction action;
        if (triggerTypeID == EQ_KILLSPAWN_TRIGGER_SPAWN || triggerTypeID == EQ_KILLSPAWN_TRIGGER_COMBATTIMER)
        {
            action.RequireDeadCreatureTemplateIDs = killSpawn.RequireDeadCreatureTemplateIDs;
            action.RequireAliveCreatureTemplateIDs = killSpawn.RequireAliveCreatureTemplateIDs;
        }
        else if (killSpawn.IsPersistent == true)
        {
            // A spawn standing in for a spawn point can be waiting out a long respawn delay, and by the time it runs something else may already have put its creature back
            action.RequireDeadCreatureTemplateIDs = killSpawn.RequireDeadCreatureTemplateIDs;
        }
        action.ActionType = killSpawn.ActionType;
        action.HoldsUntilSourceReturns = (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_DESPAWN && killSpawn.IsPersistent == true);
        action.Radius = killSpawn.TriggerRadius;
        action.TargetSpawnPointIDs = killSpawn.TargetSpawnPointIDs;
        action.TargetCreatureTemplateID = killSpawn.TargetCreatureTemplateID;
        action.OnlyIfNotAliveCreatureTemplateID = killSpawn.OnlyIfNotAliveCreatureTemplateID;
        action.AddToHateList = killSpawn.AddToHateList;
        action.RespawnTimeSec = killSpawn.RespawnTimeSec;
        action.RespawnUsesRaidLockout = killSpawn.RespawnUsesRaidLockout;
        action.SpellID = killSpawn.SpellID;
        action.PathListID = killSpawn.PathListID;
        action.ArrivalBehavior = killSpawn.ArrivalBehavior;
        action.SayText = killSpawn.SayText;
        action.MoverGUID = eventCreature->GetGUID();
        action.SourceCreatureGUID = eventCreature->GetGUID();
        action.SourceSpawnID = eventCreature->GetSpawnId();
        action.SourceTriggerTypeID = triggerTypeID;
        if (otherUnit != nullptr)
        {
            action.KillerGUID = otherUnit->GetGUID();
            if (otherUnit->IsPlayer() == true)
                action.ListenerGUID = otherUnit->GetGUID();
        }
        if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_SAY || killSpawn.ActionType == EQ_KILLSPAWN_ACTION_EMOTE || killSpawn.ActionType == EQ_KILLSPAWN_ACTION_YELL)
        {
            // A row with no target (or its own trigger as the target) is the trigger creature talking
            if (killSpawn.TargetCreatureTemplateID == 0 || killSpawn.TargetCreatureTemplateID == killSpawn.TriggerCreatureTemplateID)
                action.SpeakerGUID = eventCreature->GetGUID();
            action.SpeakToWholeMap = (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_YELL);
        }
        if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_RESPAWNSELF)
        {
            action.RespawnSpawnID = eventCreature->GetSpawnId();
            if (action.RespawnSpawnID == 0)
                continue;
        }
        else if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_RESPAWNTARGET)
        {
            // Use the spawn rows of the map the event actually happened on, since the raid instance copy has its own spawn rows
            auto targetSpawnIDsIt = killSpawn.TargetSpawnIDsByMapID.find(map->GetId());
            if (targetSpawnIDsIt == killSpawn.TargetSpawnIDsByMapID.end() || targetSpawnIDsIt->second.empty() == true)
                continue;
            action.RespawnTargetSpawnIDs = targetSpawnIDsIt->second;
        }
        else if (killSpawn.SpawnAtCorpse == true)
        {
            action.PositionX = eventCreature->GetPositionX() + killSpawn.PositionX;
            action.PositionY = eventCreature->GetPositionY() + killSpawn.PositionY;
            action.PositionZ = eventCreature->GetPositionZ() + killSpawn.PositionZ;
            action.Orientation = eventCreature->GetOrientation();

            // A despawn 'at the corpse' takes only the creature that set the trigger off, which is how one of many creatures sharing a template depops on its own
            if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_DESPAWN)
                action.DespawnMoverOnly = true;
        }
        else
        {
            action.PositionX = killSpawn.PositionX;
            action.PositionY = killSpawn.PositionY;
            action.PositionZ = killSpawn.PositionZ;
            action.Orientation = killSpawn.Orientation;
            if (killSpawn.ActionType == EQ_KILLSPAWN_ACTION_DESPAWN && (killSpawn.PositionX != 0 || killSpawn.PositionY != 0))
                action.DespawnNearestToPositionOnly = true;
        }

        uint32 delayMS = killSpawn.DelayMinMS;
        if (killSpawn.DelayMaxMS > killSpawn.DelayMinMS)
            delayMS = urand(killSpawn.DelayMinMS, killSpawn.DelayMaxMS);

        // Out-of-combat and combat timer rows consume their delay as the countdown duration, so the actions fire right away
        if (triggerTypeID == EQ_KILLSPAWN_TRIGGER_OOCTIMER || triggerTypeID == EQ_KILLSPAWN_TRIGGER_COMBATTIMER)
            delayMS = 0;

        // Non-death triggers fire from inside the event creature's own hook or update, so always run those through the pending queue to keep actions (like despawning that same creature) out of the current call
        if (delayMS == 0 && triggerTypeID != EQ_KILLSPAWN_TRIGGER_DEATH)
            delayMS = 1;
        if (delayMS == 0)
            ExecuteKillSpawnAction(map, action);
        else
        {
            action.RemainingMS = (int32)delayMS;
            std::lock_guard<std::mutex> lock(PendingKillSpawnActionsMutex);
            PendingKillSpawnActionsByMapInstanceKey[GetMapInstanceKey(map)].push_back(action);
        }
    }
}

void EverQuestMod::ExecuteKillSpawnAction(Map* map, EverQuestPendingKillSpawnAction& action)
{
    // Requirements held over from when the trigger fired, which only some rows carry.  These count a creature whose grid isn't loaded by its spawn point, so
    // a gate (a Vex Thal warder coming back into the world) can't take a boss that is far away, and alive, for dead
    for (uint32 creatureTemplateID : action.RequireDeadCreatureTemplateIDs)
        if (IsCreatureTemplateAliveInMapIncludingUnloaded(map, creatureTemplateID) == true)
            return;
    for (uint32 creatureTemplateID : action.RequireAliveCreatureTemplateIDs)
        if (IsCreatureTemplateAliveInMapIncludingUnloaded(map, creatureTemplateID) == false)
            return;

    switch (action.ActionType)
    {
        case EQ_KILLSPAWN_ACTION_SPAWN:
        {
            if (action.OnlyIfNotAliveCreatureTemplateID != 0 && HasAliveCreatureWithEntryInMap(map, action.OnlyIfNotAliveCreatureTemplateID, nullptr) == true)
                return;
            if (IsCreatureBlockedFromInstanceMap(action.TargetCreatureTemplateID, map) == true)
                return;
            Position spawnPosition(action.PositionX, action.PositionY, action.PositionZ, action.Orientation);
            TempSummon* summonedCreature = map->SummonCreature(action.TargetCreatureTemplateID, spawnPosition);
            if (summonedCreature == nullptr)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod::ExecuteKillSpawnAction failed to summon creature with template ID {}", action.TargetCreatureTemplateID);
                return;
            }
            TrackEventSpawnLifetime(summonedCreature);
            if (action.AddToHateList == true && action.KillerGUID.IsEmpty() == false)
            {
                Unit* killer = ObjectAccessor::GetUnit(*summonedCreature, action.KillerGUID);
                if (killer != nullptr && killer->IsAlive() == true)
                {
                    summonedCreature->SetInCombatWith(killer);
                    summonedCreature->AddThreat(killer, 1.0f);
                }
            }
        } break;
        case EQ_KILLSPAWN_ACTION_DESPAWN:
        {
            if (action.DespawnMoverOnly == true)
            {
                Creature* triggerCreature = map->GetCreature(action.MoverGUID);
                if (triggerCreature == nullptr || triggerCreature->IsInWorld() == false || triggerCreature->IsAlive() == false)
                    return;

                // An out-of-combat timer never pulls a creature out from under a fight, and it comes around again.  Any other trigger only fires the once, so its despawn always goes through
                if (action.SourceTriggerTypeID == EQ_KILLSPAWN_TRIGGER_OOCTIMER && triggerCreature->IsInCombat() == true)
                    return;
                DoCreatureEmoteEvent(triggerCreature, EQ_CREATURE_EMOTE_EVENT_ONDESPAWN, nullptr);
                time_t holdUntilTime = GetKillSpawnHoldUntilTime(map, action);
                time_t now = GameTime::GetGameTime().count();
                if (holdUntilTime > now)
                    triggerCreature->DespawnOrUnsummon(0ms, Seconds(holdUntilTime - now));
                else
                    triggerCreature->DespawnOrUnsummon();
                return;
            }

            // Copy out under the lock, since DespawnOrUnsummon re-enters hooks that also take RuntimeStateMutex
            vector<Creature*> despawnCandidates;
            {
                std::lock_guard<std::mutex> lock(RuntimeStateMutex);
                auto mapIter = AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.find(GetMapInstanceKey(map));
                if (mapIter != AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.end())
                {
                    auto entryIter = mapIter->second.find(action.TargetCreatureTemplateID);
                    if (entryIter != mapIter->second.end())
                        for (Creature* creature : entryIter->second)
                            if (creature->IsAlive() == true)
                                despawnCandidates.push_back(creature);
                }
            }
            // A persistent despawn holds its whole template down until the creature it waits on is back: the loaded ones by their own respawn delay, and
            // the spawn points in grids nobody has loaded by a respawn time written for them, so none of them is standing when that grid loads
            time_t holdUntilTime = GetKillSpawnHoldUntilTime(map, action);
            time_t now = GameTime::GetGameTime().count();
            if (holdUntilTime > now && action.DespawnNearestToPositionOnly == false)
            {
                for (Creature* creature : despawnCandidates)
                {
                    DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONDESPAWN, nullptr);
                    creature->DespawnOrUnsummon(0ms, Seconds(holdUntilTime - now));
                }
                auto mapIter = KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID.find(map->GetId());
                if (mapIter != KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID.end())
                {
                    auto templateIter = mapIter->second.find(action.TargetCreatureTemplateID);
                    if (templateIter != mapIter->second.end())
                        for (ObjectGuid::LowType spawnID : templateIter->second)
                        {
                            if (map->GetCreatureBySpawnIdStore().count(spawnID) > 0 || map->GetCreatureRespawnTime(spawnID) >= holdUntilTime)
                                continue;
                            time_t spawnRespawnTime = holdUntilTime;
                            map->SaveCreatureRespawnTime(spawnID, spawnRespawnTime);
                        }
                }
                return;
            }
            if (despawnCandidates.empty() == true)
                return;
            if (action.DespawnNearestToPositionOnly == true)
            {
                Creature* nearestCreature = despawnCandidates[0];
                float nearestDistance = 0;
                for (Creature* creature : despawnCandidates)
                {
                    float curDistance = creature->GetExactDist2dSq(action.PositionX, action.PositionY);
                    if (creature == despawnCandidates[0] || curDistance < nearestDistance)
                    {
                        nearestCreature = creature;
                        nearestDistance = curDistance;
                    }
                }
                DoCreatureEmoteEvent(nearestCreature, EQ_CREATURE_EMOTE_EVENT_ONDESPAWN, nullptr);
                nearestCreature->DespawnOrUnsummon();
            }
            else
            {
                for (Creature* creature : despawnCandidates)
                {
                    DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONDESPAWN, nullptr);
                    creature->DespawnOrUnsummon();
                }
            }
        } break;
        case EQ_KILLSPAWN_ACTION_SPAWNOBJECT:
        {
            SpawnReactionGameObject(map->GetCreature(action.MoverGUID), action.GameObjectEntryID,
                action.PositionX, action.PositionY, action.PositionZ, action.GameObjectLifetimeSec);
        } break;
        case EQ_KILLSPAWN_ACTION_WALKPATH:
        {
            Creature* walker = map->GetCreature(action.MoverGUID);
            if (walker == nullptr)
                return;
            const vector<EverQuestCreatureWaypoint>& pathNodes = GetWaypoints(0, action.PathListID);
            if (pathNodes.empty() == true)
                return;

            // A walk chained onto the end of another has to start where the last one stopped.  A walk given by a kill spawn row starts from wherever the creature was put
            if (action.SourceCreatureGUID.IsEmpty() == true && walker->GetExactDist2d(pathNodes[0].X, pathNodes[0].Y) > EQ_REACTION_WALK_PATH_JOIN_DISTANCE)
                return;

            // A kill spawn row's walk never drags its creature out of a fight, it waits for the fight to be over
            if (action.SourceCreatureGUID.IsEmpty() == false)
            {
                if (walker->IsAlive() == false)
                    return;

                // Already on this walk, or already standing where it ends, which is what a second copy of the row finds
                const EverQuestCreatureWaypoint& lastPathNode = pathNodes[pathNodes.size() - 1];
                if (IsCreatureInReactionWalk(walker) == true || walker->GetExactDist2d(lastPathNode.X, lastPathNode.Y) <= EQ_REACTION_WALK_PRECISE_ARRIVE_DISTANCE)
                    return;
                if (walker->IsInCombat() == true || walker->IsCharmed() == true || walker->IsInEvadeMode() == true)
                {
                    EverQuestPendingKillSpawnAction retryAction = action;
                    retryAction.RemainingMS = EQ_KILLSPAWN_WALK_RETRY_MS;
                    EnqueuePendingKillSpawnAction(map, retryAction);
                    return;
                }
            }
            vector<EverQuestPendingKillSpawnAction> arrivalActions;
            if (action.ArrivalBehavior == EQ_KILLSPAWN_ARRIVAL_SIT)
            {
                EverQuestPendingKillSpawnAction sitAction;
                sitAction.ActionType = EQ_KILLSPAWN_ACTION_SETSTANDSTATE;
                sitAction.StandState = UNIT_STAND_STATE_SIT;
                arrivalActions.push_back(sitAction);
            }
            else if (action.ArrivalBehavior == EQ_KILLSPAWN_ARRIVAL_DESPAWN)
            {
                EverQuestPendingKillSpawnAction despawnAction;
                despawnAction.ActionType = EQ_KILLSPAWN_ACTION_DESPAWN;
                despawnAction.TargetCreatureTemplateID = walker->GetEntry();
                arrivalActions.push_back(despawnAction);
            }

            // Where a kill spawn row's walk ends is where the creature now belongs, so a fight at the far end doesn't send it back to where it appeared
            if (StartReactionGridWalk(walker, action.PathListID, arrivalActions) == true && action.SourceCreatureGUID.IsEmpty() == false)
            {
                const EverQuestCreatureWaypoint& finalPathNode = pathNodes[pathNodes.size() - 1];
                walker->SetHomePosition(finalPathNode.X, finalPathNode.Y, finalPathNode.Z, walker->GetOrientation());
                SetReactionWalkPreciseArrival(walker);
            }
        } break;
        case EQ_KILLSPAWN_ACTION_SETSTANDSTATE:
        {
            Creature* stander = map->GetCreature(action.MoverGUID);
            if (stander == nullptr || stander->IsAlive() == false || stander->IsInCombat() == true)
                return;
            stander->SetStandState(action.StandState);
        } break;
        case EQ_KILLSPAWN_ACTION_SAY:
        case EQ_KILLSPAWN_ACTION_EMOTE:
        case EQ_KILLSPAWN_ACTION_YELL:
        {
            if (action.SayText.empty() == true)
                return;
            vector<Creature*> speakers;
            if (action.SpeakerGUID.IsEmpty() == false)
            {
                // The trigger creature can speak from its corpse, which is how a death line gets said
                Creature* speaker = map->GetCreature(action.SpeakerGUID);
                if (speaker != nullptr && speaker->IsInWorld() == true && (speaker->IsAlive() == true || action.SourceTriggerTypeID == EQ_KILLSPAWN_TRIGGER_DEATH))
                    speakers.push_back(speaker);
            }
            else
                speakers = GetLivingCreaturesForKillSpawnAction(map, action.TargetCreatureTemplateID);
            if (speakers.empty() == true)
                return;
            Player* listener = (action.ListenerGUID ? ObjectAccessor::GetPlayer(map, action.ListenerGUID) : nullptr);
            EverQuestCreatureEmote spokenLine;
            spokenLine.EmoteText = action.SayText;
            if (action.ActionType == EQ_KILLSPAWN_ACTION_EMOTE)
                spokenLine.EmoteType = EQ_CREATURE_EMOTE_TYPE_EMOTE;
            else if (action.ActionType == EQ_KILLSPAWN_ACTION_YELL && action.SpeakToWholeMap == true)
                spokenLine.EmoteType = EQ_CREATURE_EMOTE_TYPE_SHOUT;
            else if (action.ActionType == EQ_KILLSPAWN_ACTION_YELL)
            {
                for (Creature* speaker : speakers)
                    speaker->Yell(FormatCreatureEmoteText(speaker, listener, action.SayText), LANG_UNIVERSAL, listener);
                return;
            }
            else
                spokenLine.EmoteType = EQ_CREATURE_EMOTE_TYPE_SAY;
            for (Creature* speaker : speakers)
                EmitCreatureEmote(speaker, spokenLine, listener);
        } break;
        case EQ_KILLSPAWN_ACTION_ATTACKPLAYER:
        {
            // Unit::Attack writes into the victim's attacker list, so the player has to belong to this map
            Player* victim = (action.ListenerGUID ? ObjectAccessor::GetPlayer(map, action.ListenerGUID) : nullptr);
            if (victim == nullptr || victim->IsAlive() == false || victim->FindMap() != map)
                return;

            // A row that names its own trigger (or nothing) sends the creature that was triggered, anything else sends the nearest living creature of that template
            Creature* attacker = nullptr;
            Creature* triggerCreature = map->GetCreature(action.MoverGUID);
            if (triggerCreature != nullptr && (action.TargetCreatureTemplateID == 0 || action.TargetCreatureTemplateID == triggerCreature->GetEntry()))
                attacker = triggerCreature;
            else
                attacker = GetNearestLoadedCreatureWithEntryID(map, action.TargetCreatureTemplateID, victim);
            if (attacker == nullptr || attacker->IsInWorld() == false || attacker->IsAlive() == false)
                return;
            attacker->SetFaction(2300); // Make Kill-on-sight
            attacker->SetReactState(REACT_AGGRESSIVE);
            attacker->SetTarget(victim->GetGUID());

            // Going through the AI is what starts the chase, a bare attack only swings at whoever is already in reach
            attacker->SetInCombatWith(victim);
            attacker->AddThreat(victim, 1.0f);
            if (attacker->IsAIEnabled == true && attacker->AI() != nullptr)
                attacker->AI()->AttackStart(victim);
            else
                attacker->Attack(victim, true);

            // These rows can be set off again and again, so the creature is noted as needing its own faction back once this fight is done (see UpdateCreatureKillSpawnCombatWatch)
            EverQuestCreatureKillSpawnWatchState* attackerState = attacker->CustomData.GetDefault<EverQuestCreatureKillSpawnWatchState>(EQ_CREATURE_CUSTOMDATA_KILLSPAWNWATCH);
            attackerState->IsOnAttackPlayerFaction = true;
            attackerState->HasFoughtOnAttackPlayerFaction = false;
            attackerState->AttackPlayerFactionGraceRemainingMS = EQ_KILLSPAWN_ATTACKER_FACTION_GRACE_MS;
        } break;
        case EQ_KILLSPAWN_ACTION_CASTSPELL:
        {
            Creature* caster = map->GetCreature(action.MoverGUID);
            if (caster == nullptr || caster->IsInWorld() == false || caster->IsAlive() == false || action.SpellID == 0)
                return;
            Unit* spellTarget = (action.KillerGUID ? ObjectAccessor::GetUnit(*caster, action.KillerGUID) : nullptr);
            if (spellTarget == nullptr || spellTarget->IsInWorld() == false || spellTarget->IsAlive() == false || spellTarget->FindMap() != map)
                return;
            CastScriptedSpellAtUnit(caster, spellTarget, action.SpellID);
        } break;
        case EQ_KILLSPAWN_ACTION_SLAY:
        {
            Creature* slayer = map->GetCreature(action.MoverGUID);
            if (slayer == nullptr || slayer->IsInWorld() == false || slayer->IsAlive() == false)
                return;
            Unit* victimUnit = (action.KillerGUID ? ObjectAccessor::GetUnit(*slayer, action.KillerGUID) : nullptr);
            if (victimUnit == nullptr || victimUnit->IsInWorld() == false || victimUnit->FindMap() != map)
                return;

            // A pet in the way (one tanking the trigger creature) answers for its owner
            Player* victim = victimUnit->GetCharmerOrOwnerPlayerOrPlayerItself();
            if (victim == nullptr || victim->IsInWorld() == false || victim->IsAlive() == false || victim->FindMap() != map || victim->IsGameMaster() == true)
                return;
            if (action.SpellID != 0)
                CastScriptedSpellAtUnit(slayer, victim, action.SpellID);
            if (action.SayText.empty() == false)
                slayer->TextEmote(action.SayText, victim, true);
            SlayPlayer(slayer, victim);
        } break;
        case EQ_KILLSPAWN_ACTION_SLAYAREA:
        {
            if (action.Radius <= 0)
                return;
            Unit* slayer = map->GetCreature(action.MoverGUID);
            vector<Player*> victims;
            Map::PlayerList const& mapPlayers = map->GetPlayers();
            for (Map::PlayerList::const_iterator playerIter = mapPlayers.begin(); playerIter != mapPlayers.end(); ++playerIter)
            {
                Player* mapPlayer = playerIter->GetSource();
                if (mapPlayer != nullptr && mapPlayer->IsInWorld() == true && mapPlayer->IsAlive() == true && mapPlayer->IsGameMaster() == false
                    && mapPlayer->GetExactDist2d(action.PositionX, action.PositionY) <= action.Radius)
                    victims.push_back(mapPlayer);
            }
            for (Player* victim : victims)
            {
                if (action.SayText.empty() == false)
                    ChatHandler(victim->GetSession()).SendSysMessage(action.SayText);
                SlayPlayer(slayer, victim);
            }
        } break;
        case EQ_KILLSPAWN_ACTION_SLAYHATELIST:
        {
            Creature* slayer = map->GetCreature(action.MoverGUID);
            if (slayer == nullptr || slayer->IsInWorld() == false || slayer->IsAlive() == false)
                return;
            vector<Player*> victims;
            for (ThreatReference const* threatReference : slayer->GetThreatMgr().GetUnsortedThreatList())
            {
                Player* victim = threatReference->GetVictim() != nullptr ? threatReference->GetVictim()->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
                if (victim != nullptr && std::find(victims.begin(), victims.end(), victim) == victims.end())
                    victims.push_back(victim);
            }
            if (victims.empty() == false && action.SpellID != 0)
                CastScriptedSpellAtUnit(slayer, victims[0], action.SpellID);
            if (victims.empty() == false && action.SayText.empty() == false)
                slayer->TextEmote(action.SayText, nullptr, true);
            for (Player* victim : victims)
                if (victim->IsInWorld() == true && victim->FindMap() == map)
                    SlayPlayer(slayer, victim);
        } break;
        case EQ_KILLSPAWN_ACTION_CALLSPAWNS:
        {
            Creature* caller = map->GetCreature(action.MoverGUID);
            if (caller == nullptr || caller->IsInWorld() == false || caller->IsAlive() == false || action.TargetSpawnPointIDs.empty() == true)
                return;
            Unit* callTarget = (action.KillerGUID ? ObjectAccessor::GetUnit(*caller, action.KillerGUID) : nullptr);
            if (callTarget == nullptr || callTarget->IsInWorld() == false || callTarget->IsAlive() == false || callTarget->FindMap() != map)
                return;

            // Copy out under the lock, since starting a fight re-enters hooks that also take RuntimeStateMutex
            vector<Creature*> callees;
            {
                std::lock_guard<std::mutex> lock(RuntimeStateMutex);
                auto mapIter = AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.find(GetMapInstanceKey(map));
                if (mapIter != AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.end())
                    for (auto const& entryPair : mapIter->second)
                        for (Creature* creature : entryPair.second)
                        {
                            if (creature == caller || creature->IsAlive() == false || creature->IsInCombat() == true || creature->GetSpawnId() == 0)
                                continue;
                            auto spawnPointIter = CreatureSpawnPointsByCreatureGUID.find(creature->GetSpawnId());
                            if (spawnPointIter == CreatureSpawnPointsByCreatureGUID.end() || action.TargetSpawnPointIDs.count(spawnPointIter->second.SpawnPointID) == 0)
                                continue;
                            if (action.Radius > 0 && creature->GetExactDist2d(caller) > action.Radius)
                                continue;
                            callees.push_back(creature);
                        }
            }
            for (Creature* callee : callees)
                if (callee->IsValidAttackTarget(callTarget) == true)
                    callee->EngageWithTarget(callTarget);
        } break;
        case EQ_KILLSPAWN_ACTION_RETURNHOME:
        {
            Creature* returner = map->GetCreature(action.MoverGUID);
            if (returner == nullptr || returner->IsInWorld() == false || returner->IsAlive() == false)
                return;
            float homeX, homeY, homeZ, homeOrientation;
            returner->GetRespawnPosition(homeX, homeY, homeZ, &homeOrientation);
            returner->GetThreatMgr().ClearAllThreat();
            returner->CombatStop(true);
            returner->RemoveEvadeAuras();
            returner->SetHomePosition(homeX, homeY, homeZ, homeOrientation);
            returner->NearTeleportTo(homeX, homeY, homeZ, homeOrientation);
        } break;
        case EQ_KILLSPAWN_ACTION_MOVETO:
        {
            vector<Creature*> movers = GetLivingCreaturesForKillSpawnAction(map, action.TargetCreatureTemplateID);
            for (Creature* mover : movers)
            {
                // A creature that is fighting, charmed, or already on a reaction walk sits this one out
                if (mover->IsInCombat() == true || mover->IsCharmed() == true || mover->IsInEvadeMode() == true || IsCreatureInReactionWalk(mover) == true)
                    continue;
                if (mover->GetExactDist2d(action.PositionX, action.PositionY) <= EQ_REACTION_WALK_PRECISE_ARRIVE_DISTANCE)
                    continue;

                // The new spot becomes home, so a fight that ends there doesn't send the creature back to where it first spawned
                vector<EverQuestPendingKillSpawnAction> noArrivalActions;
                if (StartReactionWalk(mover, action.PositionX, action.PositionY, action.PositionZ, action.Orientation, true, false, noArrivalActions) == true)
                {
                    mover->SetHomePosition(action.PositionX, action.PositionY, action.PositionZ, action.Orientation);
                    SetReactionWalkPreciseArrival(mover);
                }
            }
        } break;
        case EQ_KILLSPAWN_ACTION_ROOT:
        {
            Creature* rootedCreature = map->GetCreature(action.MoverGUID);
            if (rootedCreature == nullptr || rootedCreature->IsInWorld() == false || rootedCreature->IsAlive() == false)
                return;
            rootedCreature->StopMoving();
            rootedCreature->SetControlled(true, UNIT_STATE_ROOT);
            rootedCreature->CustomData.GetDefault<EverQuestCreatureKillSpawnWatchState>(EQ_CREATURE_CUSTOMDATA_KILLSPAWNWATCH)->IsScriptRooted = true;
        } break;
        case EQ_KILLSPAWN_ACTION_ENDCASTCOMBAT:
        {
            Creature* caster = map->GetCreature(action.MoverGUID);
            if (caster == nullptr || caster->IsInWorld() == false || caster->IsAlive() == false)
                return;
            Unit* spellTarget = (action.KillerGUID ? ObjectAccessor::GetUnit(*caster, action.KillerGUID) : nullptr);
            if (spellTarget == nullptr || spellTarget->IsInWorld() == false || spellTarget->FindMap() != map)
                return;

            // A real fight between the two is left alone for good
            if (caster->IsThreatenedBy(spellTarget) == true || caster->GetVictim() == spellTarget || spellTarget->GetVictim() == caster)
                return;
            auto const& combatReferences = caster->GetCombatManager().GetPvECombatRefs();
            auto combatReferenceIter = combatReferences.find(spellTarget->GetGUID());
            if (combatReferenceIter != combatReferences.end())
                combatReferenceIter->second->EndCombat();

            // Each tick of a spell that lingers puts the two back in combat, so the passes go on for as long as anything cast by this creature is still on the target
            bool hasLingeringSpell = false;
            Unit::AuraApplicationMap const& appliedAuras = spellTarget->GetAppliedAuras();
            for (Unit::AuraApplicationMap::const_iterator auraIter = appliedAuras.begin(); auraIter != appliedAuras.end(); ++auraIter)
                if (auraIter->second->GetBase()->GetCasterGUID() == caster->GetGUID())
                {
                    hasLingeringSpell = true;
                    break;
                }
            uint32 passesMade = EQ_SCRIPTED_CAST_COMBAT_END_PASSES - action.PassesRemaining + 1;
            if (hasLingeringSpell == false && passesMade >= EQ_SCRIPTED_CAST_COMBAT_END_MIN_PASSES)
                return;
            if (action.PassesRemaining > 1)
            {
                EverQuestPendingKillSpawnAction nextPassAction = action;
                nextPassAction.PassesRemaining = action.PassesRemaining - 1;
                nextPassAction.RemainingMS = EQ_SCRIPTED_CAST_COMBAT_END_INTERVAL_MS;
                EnqueuePendingKillSpawnAction(map, nextPassAction);
            }
        } break;
        case EQ_KILLSPAWN_ACTION_FOLLOW:
        {
            Creature* follower = map->GetCreature(action.MoverGUID);
            if (follower == nullptr || follower->IsInWorld() == false || follower->IsAlive() == false)
                return;
            if (follower->IsInCombat() == true || follower->IsCharmed() == true || follower->IsInEvadeMode() == true)
                return;
            if (follower->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE)
                return;

            // Only a leader that is close by is picked up, so the follower never sets off across the zone in a straight line to reach one
            Creature* leader = GetNearestLoadedCreatureWithEntryID(map, action.TargetCreatureTemplateID, follower);
            if (leader == nullptr || leader == follower || leader->GetExactDist(follower) > EQ_REACTION_WALK_PATH_JOIN_DISTANCE)
                return;
            follower->GetMotionMaster()->MoveFollow(leader, EQ_KILLSPAWN_FOLLOW_DISTANCE, static_cast<float>(M_PI));
        } break;
        case EQ_KILLSPAWN_ACTION_RESPAWNSELF:
        {
            // Copy out the respawning since respawn goes back to engine code and doesn't handle threading well
            vector<Creature*> respawnCandidates;
            auto spawnIDRange = map->GetCreatureBySpawnIdStore().equal_range(action.RespawnSpawnID);
            for (auto spawnIDIter = spawnIDRange.first; spawnIDIter != spawnIDRange.second; ++spawnIDIter)
                if (spawnIDIter->second->IsAlive() == false)
                    respawnCandidates.push_back(spawnIDIter->second);
            for (Creature* respawnCandidate : respawnCandidates)
                respawnCandidate->Respawn(true);
        } break;
        case EQ_KILLSPAWN_ACTION_RESPAWNTARGET:
        {
            for (ObjectGuid::LowType targetSpawnID : action.RespawnTargetSpawnIDs)
            {
                uint32 respawnTimeSec = GetRespawnTimeSecForSpawnOnMap(map, targetSpawnID, action.RespawnTimeSec, action.RespawnUsesRaidLockout);

                // Spawns stay in the world as dead placeholders while despawned, so work with the object directly if one is loaded
                bool spawnHandledInWorld = false;
                vector<Creature*> respawnCandidates;
                auto spawnIDRange = map->GetCreatureBySpawnIdStore().equal_range(targetSpawnID);
                for (auto spawnIDIter = spawnIDRange.first; spawnIDIter != spawnIDRange.second; ++spawnIDIter)
                {
                    if (spawnIDIter->second->IsAlive() == true)
                        spawnHandledInWorld = true; // Already up, leave it be
                    else
                        respawnCandidates.push_back(spawnIDIter->second);
                }
                for (Creature* respawnCandidate : respawnCandidates)
                {
                    spawnHandledInWorld = true;

                    // No respawn time means to bring it back now, otherwise reschedule the spawn point (persists to the DB)
                    if (respawnTimeSec == 0)
                        respawnCandidate->Respawn(true);
                    else
                    {
                        respawnCandidate->SetRespawnTime(respawnTimeSec);
                        respawnCandidate->SaveRespawnTime();
                    }
                }

                // Dynamic (non-compat) spawns are destroyed while despawned, so reschedule through the map's respawn queue instead.  ProcessRespawns will recreate the creature when appropriate (I hope...)
                if (spawnHandledInWorld == false)
                {
                    time_t respawnTime = GameTime::GetGameTime().count() + (time_t)respawnTimeSec;
                    map->SaveCreatureRespawnTime(targetSpawnID, respawnTime);
                }
            }
        } break;
        default: break;
    }
}

void EverQuestMod::RemoveCreatureKillSpawnCombatWatchState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_KILLSPAWNWATCH);
}

// A creature that is talked to sits on a faction the core will not let attack a player who is not at war with it, which makes its harmful spells fail outright.  The creature is
// made hostile for just the cast, the same way an attackplayer row makes it hostile for a fight
void EverQuestMod::CastScriptedSpellAtUnit(Creature* caster, Unit* spellTarget, uint32 spellID)
{
    if (caster == nullptr || spellTarget == nullptr || spellID == 0)
        return;
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
    if (spellInfo == nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::CastScriptedSpellAtUnit creature {} was told to cast spell {}, which does not exist", caster->GetEntry(), spellID);
        return;
    }
    uint32 originalFactionTemplateID = caster->GetFaction();
    bool madeHostileForCast = false;

    // The hidden triggers are immune to players, and an area spell passes over everyone its caster is immune to
    bool liftedImmunityForCast = false;
    if (spellInfo->IsPositive() == false && caster != spellTarget && caster->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC) == true)
    {
        caster->RemoveUnitFlag(UNIT_FLAG_IMMUNE_TO_PC);
        liftedImmunityForCast = true;
    }
    if (spellInfo->IsPositive() == false && caster != spellTarget && caster->IsValidAttackTarget(spellTarget) == false)
    {
        caster->SetFaction(2300); // Make Kill-on-sight
        madeHostileForCast = true;
    }
    bool wasInCombatWithTarget = caster->IsInCombatWith(spellTarget);
    caster->CastSpell(spellTarget, spellID, true);
    if (madeHostileForCast == true)
        caster->SetFaction(originalFactionTemplateID);
    if (liftedImmunityForCast == true)
        caster->SetUnitFlag(UNIT_FLAG_IMMUNE_TO_PC);

    // The spell puts the two in combat with each other, but the creature holds no threat and so never evades to end it.  It is let go of from the map's own update, and
    // again for a while after, since every tick of a spell that lingers brings it back
    if (spellInfo->IsPositive() == false && wasInCombatWithTarget == false && caster != spellTarget)
    {
        EverQuestPendingKillSpawnAction endCombatAction;
        endCombatAction.ActionType = EQ_KILLSPAWN_ACTION_ENDCASTCOMBAT;
        endCombatAction.MoverGUID = caster->GetGUID();
        endCombatAction.KillerGUID = spellTarget->GetGUID();
        endCombatAction.PassesRemaining = EQ_SCRIPTED_CAST_COMBAT_END_PASSES;
        endCombatAction.RemainingMS = EQ_SCRIPTED_CAST_COMBAT_END_INTERVAL_MS;
        EnqueuePendingKillSpawnAction(caster->GetMap(), endCombatAction);
    }
}

// The watcher of a walk that was just started is told the walk has to finish on its spot, instead of anywhere near it
void EverQuestMod::SetReactionWalkPreciseArrival(Creature* creature)
{
    if (creature == nullptr)
        return;
    std::lock_guard<std::mutex> lock(PendingArrivalActionsMutex);
    auto watcherIter = PendingArrivalActionsByMapInstanceKey.find(GetMapInstanceKey(creature->GetMap()));
    if (watcherIter == PendingArrivalActionsByMapInstanceKey.end())
        return;
    for (EverQuestPendingArrivalAction& watcher : watcherIter->second)
    {
        if (watcher.MoverGUID != creature->GetGUID())
            continue;
        watcher.IsPreciseArrival = true;

        // A fight on the way leaves the walker standing wherever it ended, so the walk is picked up again from there.  The first look waits long enough for the walk itself to have started
        watcher.ReissueMoveWhenStalled = true;
        watcher.StallCheckRemainingMS = 3 * EQ_REACTION_WALK_STALL_CHECK_MS;
    }
}

vector<Creature*> EverQuestMod::GetLivingCreaturesForKillSpawnAction(Map* map, uint32 creatureTemplateID)
{
    // Copied out under the lock, since anything done to these creatures can re-enter hooks that also take RuntimeStateMutex
    vector<Creature*> livingCreatures;
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIter = AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.find(GetMapInstanceKey(map));
    if (mapIter == AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.end())
        return livingCreatures;
    auto entryIter = mapIter->second.find(creatureTemplateID);
    if (entryIter == mapIter->second.end())
        return livingCreatures;
    for (Creature* creature : entryIter->second)
        if (creature->IsAlive() == true)
            livingCreatures.push_back(creature);
    return livingCreatures;
}

// EQ's proximity events fire for a player crossing into the area, so who is already inside is remembered and only new arrivals set the trigger off
void EverQuestMod::UpdateCreatureKillSpawnProximity(Creature* creature, EverQuestCreatureKillSpawnWatchState* state, uint32 diff)
{
    if (state->ProximityCheckRemainingMS > diff)
    {
        state->ProximityCheckRemainingMS -= diff;
        return;
    }
    state->ProximityCheckRemainingMS = EQ_KILLSPAWN_PROXIMITY_CHECK_MS;
    if (state->HasFiredOneTimeProximity == true)
        return;
    auto radiusIter = ProximityKillSpawnRadiusByCreatureTemplateID.find(creature->GetEntry());
    if (radiusIter == ProximityKillSpawnRadiusByCreatureTemplateID.end())
        return;
    float radius = radiusIter->second;
    float height = radius / EQ_KILLSPAWN_PROXIMITY_HEIGHT_DIVISOR;

    set<ObjectGuid> playerGUIDsNowInside;
    vector<Player*> enteredPlayers;
    Map::PlayerList const& mapPlayers = creature->GetMap()->GetPlayers();
    for (Map::PlayerList::const_iterator playerIter = mapPlayers.begin(); playerIter != mapPlayers.end(); ++playerIter)
    {
        Player* mapPlayer = playerIter->GetSource();
        if (mapPlayer == nullptr || mapPlayer->IsInWorld() == false || mapPlayer->IsAlive() == false || mapPlayer->IsGameMaster() == true)
            continue;
        if (std::fabs(mapPlayer->GetPositionZ() - creature->GetPositionZ()) > height)
            continue;
        if (creature->GetExactDist2d(mapPlayer) > radius)
            continue;
        playerGUIDsNowInside.insert(mapPlayer->GetGUID());
        if (state->PlayerGUIDsInProximity.find(mapPlayer->GetGUID()) == state->PlayerGUIDsInProximity.end())
            enteredPlayers.push_back(mapPlayer);
    }
    state->PlayerGUIDsInProximity.swap(playerGUIDsNowInside);
    if (state->HasSeededProximity == false)
    {
        state->HasSeededProximity = true;
        return;
    }
    if (enteredPlayers.empty() == true)
        return;

    // A creature that depops itself as part of what it does here only does it for the first player to walk up, however many arrive together
    if (OneTimeProximityKillSpawnCreatureTemplateIDs.find(creature->GetEntry()) != OneTimeProximityKillSpawnCreatureTemplateIDs.end())
    {
        state->HasFiredOneTimeProximity = true;
        ProcessKillSpawnsForCreatureEvent(creature, enteredPlayers[0], EQ_KILLSPAWN_TRIGGER_PROXIMITY);
        return;
    }
    for (Player* enteredPlayer : enteredPlayers)
        ProcessKillSpawnsForCreatureEvent(creature, enteredPlayer, EQ_KILLSPAWN_TRIGGER_PROXIMITY);
}

void EverQuestMod::UpdateCreatureKillSpawnCombatWatch(Creature* creature, uint32 diff)
{
    // This runs on every creature tick, so one lookup has to settle the common case of a creature with nothing to watch
    auto watchFlagsIter = KillSpawnWatchFlagsByCreatureTemplateID.find(creature->GetEntry());
    if (watchFlagsIter == KillSpawnWatchFlagsByCreatureTemplateID.end())
        return;
    uint8 watchFlags = watchFlagsIter->second;
    if (creature->IsPet() == true || creature->IsControlledByPlayer() == true)
        return;
    if (creature->IsAlive() == false)
    {
        RemoveCreatureKillSpawnCombatWatchState(creature);
        return;
    }
    EverQuestCreatureKillSpawnWatchState* state = creature->CustomData.GetDefault<EverQuestCreatureKillSpawnWatchState>(EQ_CREATURE_CUSTOMDATA_KILLSPAWNWATCH);
    bool isInCombat = creature->IsInCombat();

    // The watch state is dropped on death and when the creature leaves the world, so a state that has not fired yet means the creature has just appeared alive
    if ((watchFlags & EQ_KILLSPAWN_WATCH_FLAG_SPAWN) != 0 && state->HasFiredSpawnTrigger == false)
    {
        state->HasFiredSpawnTrigger = true;
        ProcessKillSpawnsForCreatureEvent(creature, nullptr, EQ_KILLSPAWN_TRIGGER_SPAWN);
    }

    if ((watchFlags & EQ_KILLSPAWN_WATCH_FLAG_PROXIMITY) != 0)
        UpdateCreatureKillSpawnProximity(creature, state, diff);

    // The core lets go of a root whenever a root spell on the creature ends, so one that is meant to never move is put back in place
    if ((watchFlags & EQ_KILLSPAWN_WATCH_FLAG_ROOT) != 0 && state->IsScriptRooted == true && creature->HasUnitState(UNIT_STATE_ROOT) == false)
        creature->SetControlled(true, UNIT_STATE_ROOT);

    // A creature that an attackplayer row turned on someone goes back to its own faction when that fight is over, or shortly after if the fight never started
    if ((watchFlags & EQ_KILLSPAWN_WATCH_FLAG_ATTACKER) != 0 && state->IsOnAttackPlayerFaction == true)
    {
        bool restoreFaction = false;
        if (isInCombat == true)
            state->HasFoughtOnAttackPlayerFaction = true;
        else if (state->HasFoughtOnAttackPlayerFaction == true)
            restoreFaction = true;
        else if (state->AttackPlayerFactionGraceRemainingMS > diff)
            state->AttackPlayerFactionGraceRemainingMS -= diff;
        else
            restoreFaction = true;
        if (restoreFaction == true)
        {
            state->IsOnAttackPlayerFaction = false;
            creature->SetFaction(creature->GetCreatureTemplate()->faction);
        }
    }

    if ((watchFlags & EQ_KILLSPAWN_WATCH_FLAG_OOCTIMER) != 0)
    {
        // The flag is only ever set alongside a duration
        uint32 oocTimerDurationMS = OocTimerKillSpawnDurationMSByCreatureTemplateID.find(creature->GetEntry())->second;
        if (isInCombat == true || state->OocTimerRemainingMS == 0)
            state->OocTimerRemainingMS = oocTimerDurationMS;
        else if (state->OocTimerRemainingMS > diff)
            state->OocTimerRemainingMS -= diff;
        else
        {
            state->OocTimerRemainingMS = oocTimerDurationMS;
            uint32 sequenceIndex = state->OocTimerFireCount;
            state->OocTimerFireCount++;
            ProcessKillSpawnsForCreatureEvent(creature, nullptr, EQ_KILLSPAWN_TRIGGER_OOCTIMER, sequenceIndex);
        }
    }

    if ((watchFlags & EQ_KILLSPAWN_WATCH_FLAG_COMBATTIMER) != 0)
    {
        // The flag is only ever set alongside an interval.  The count starts over with each fight
        uint32 combatTimerIntervalMS = CombatTimerKillSpawnIntervalMSByCreatureTemplateID.find(creature->GetEntry())->second;
        if (isInCombat == false || state->CombatTimerRemainingMS == 0)
            state->CombatTimerRemainingMS = combatTimerIntervalMS;
        else if (state->CombatTimerRemainingMS > diff)
            state->CombatTimerRemainingMS -= diff;
        else
        {
            state->CombatTimerRemainingMS = combatTimerIntervalMS;
            ProcessKillSpawnsForCreatureEvent(creature, creature->GetVictim(), EQ_KILLSPAWN_TRIGGER_COMBATTIMER);
        }
    }

    if ((watchFlags & EQ_KILLSPAWN_WATCH_FLAG_EVADE) != 0)
    {
        if (isInCombat == true)
            state->WasInCombat = true;
        else if (state->WasInCombat == true)
        {
            state->WasInCombat = false;
            ProcessKillSpawnsForCreatureEvent(creature, nullptr, EQ_KILLSPAWN_TRIGGER_EVADE);
        }
    }
}

void EverQuestMod::UpdatePendingKillSpawnActions(Map* map, uint32 diff)
{
    vector<EverQuestPendingKillSpawnAction> dueActions;
    {
        std::lock_guard<std::mutex> lock(PendingKillSpawnActionsMutex);
        auto pendingIter = PendingKillSpawnActionsByMapInstanceKey.find(GetMapInstanceKey(map));
        if (pendingIter == PendingKillSpawnActionsByMapInstanceKey.end())
            return;
        vector<EverQuestPendingKillSpawnAction>& pendingActions = pendingIter->second;
        for (size_t i = pendingActions.size(); i > 0; --i)
        {
            EverQuestPendingKillSpawnAction& action = pendingActions[i - 1];
            action.RemainingMS -= (int32)diff;
            if (action.RemainingMS <= 0)
            {
                dueActions.push_back(action);
                pendingActions.erase(pendingActions.begin() + (i - 1));
            }
        }
        if (pendingActions.empty() == true)
            PendingKillSpawnActionsByMapInstanceKey.erase(pendingIter);
    }
    for (EverQuestPendingKillSpawnAction& action : dueActions)
        ExecuteKillSpawnAction(map, action);
}

void EverQuestMod::TriggerQuestKillSpawn(Map* map, const EverQuestQuestReaction& questReaction)
{
    EverQuestTriggeredQuestKillSpawn triggeredKillSpawn;
    triggeredKillSpawn.TriggerCreatureTemplateID = questReaction.QuestgiverCreatureTemplateID;
    triggeredKillSpawn.TargetCreatureTemplateID = questReaction.CreatureTemplateID;
    triggeredKillSpawn.PositionX = questReaction.PositionX;
    triggeredKillSpawn.PositionY = questReaction.PositionY;
    triggeredKillSpawn.PositionZ = questReaction.PositionZ;
    triggeredKillSpawn.Orientation = questReaction.Orientation;

    // Repeat turn-ins only trigger one spawn, like the flag in the EQ quest scripts
    uint64 mapInstanceKey = GetMapInstanceKey(map);
    std::lock_guard<std::mutex> lock(PendingKillSpawnActionsMutex);
    for (EverQuestTriggeredQuestKillSpawn& existing : TriggeredQuestKillSpawnsByMapInstanceKey[mapInstanceKey])
        if (existing.TriggerCreatureTemplateID == triggeredKillSpawn.TriggerCreatureTemplateID && existing.TargetCreatureTemplateID == triggeredKillSpawn.TargetCreatureTemplateID)
            return;
    TriggeredQuestKillSpawnsByMapInstanceKey[mapInstanceKey].push_back(triggeredKillSpawn);
}

void EverQuestMod::ProcessTriggeredQuestKillSpawnsForCreatureDeath(Creature* deadCreature, Unit* killer)
{
    vector<EverQuestPendingKillSpawnAction> dueActions;
    {
        std::lock_guard<std::mutex> lock(PendingKillSpawnActionsMutex);
        auto triggeredIter = TriggeredQuestKillSpawnsByMapInstanceKey.find(GetMapInstanceKey(deadCreature->GetMap()));
        if (triggeredIter == TriggeredQuestKillSpawnsByMapInstanceKey.end())
            return;
        vector<EverQuestTriggeredQuestKillSpawn>& triggeredKillSpawns = triggeredIter->second;
        for (size_t i = triggeredKillSpawns.size(); i > 0; --i)
        {
            EverQuestTriggeredQuestKillSpawn& triggeredKillSpawn = triggeredKillSpawns[i - 1];
            if (triggeredKillSpawn.TriggerCreatureTemplateID != deadCreature->GetEntry())
                continue;
            EverQuestPendingKillSpawnAction action;
            action.ActionType = EQ_KILLSPAWN_ACTION_SPAWN;
            action.TargetCreatureTemplateID = triggeredKillSpawn.TargetCreatureTemplateID;
            action.PositionX = triggeredKillSpawn.PositionX;
            action.PositionY = triggeredKillSpawn.PositionY;
            action.PositionZ = triggeredKillSpawn.PositionZ;
            action.Orientation = triggeredKillSpawn.Orientation;
            action.AddToHateList = true;
            if (killer != nullptr)
                action.KillerGUID = killer->GetGUID();
            dueActions.push_back(action);
            triggeredKillSpawns.erase(triggeredKillSpawns.begin() + (i - 1));
        }
        if (triggeredKillSpawns.empty() == true)
            TriggeredQuestKillSpawnsByMapInstanceKey.erase(triggeredIter);
    }
    for (EverQuestPendingKillSpawnAction& action : dueActions)
        ExecuteKillSpawnAction(deadCreature->GetMap(), action);
}

void EverQuestMod::EnqueuePendingKillSpawnAction(Map* map, EverQuestPendingKillSpawnAction& action)
{
    std::lock_guard<std::mutex> lock(PendingKillSpawnActionsMutex);
    PendingKillSpawnActionsByMapInstanceKey[GetMapInstanceKey(map)].push_back(action);
}

Creature* EverQuestMod::GetNearestLoadedCreatureWithEntryID(Map* map, uint32 entryID, WorldObject* referenceObject)
{
    if (referenceObject == nullptr)
        return nullptr;
    vector<Creature*> loadedCreatures = GetLoadedCreaturesWithEntryID(map, entryID);
    Creature* nearestCreature = nullptr;
    float nearestDistance = 0;
    for (Creature* creature : loadedCreatures)
    {
        if (creature == nullptr || creature->IsAlive() == false)
            continue;
        float distance = creature->GetExactDist(referenceObject);
        if (nearestCreature == nullptr || distance < nearestDistance)
        {
            nearestCreature = creature;
            nearestDistance = distance;
        }
    }
    return nearestCreature;
}

void EverQuestMod::SpeakReactionText(Creature* creature, uint8 actionType, const string& text, Player* listener)
{
    if (creature == nullptr || text.empty() == true)
        return;
    string formattedText = text;
    if (listener != nullptr)
        formattedText = FormatGossipTextForPlayer(listener, text);
    if (actionType == EQ_KILLSPAWN_ACTION_EMOTE)
    {
        // Monster emote text renders raw on the client (no speaker name), so bake the name in
        creature->TextEmote(creature->GetName() + " " + formattedText, listener);
    }
    else if (actionType == EQ_KILLSPAWN_ACTION_YELL)
        creature->Yell(formattedText, LANG_UNIVERSAL, listener);
    else
        creature->Say(formattedText, LANG_UNIVERSAL, listener);
}

bool EverQuestMod::IsCreatureInReactionWalk(Creature* creature)
{
    // This runs from the per-creature AI tick, so the common case of nothing walking must not take the lock at all
    if (creature == nullptr || ReactionWalkCreatureCount.load() == 0)
        return false;
    uint64 mapInstanceKey = GetMapInstanceKey(creature->GetMap());
    std::lock_guard<std::mutex> lock(PendingArrivalActionsMutex);
    return ReactionWalkCreatureKeys.find(std::make_pair(mapInstanceKey, creature->GetGUID())) != ReactionWalkCreatureKeys.end();
}

// A scripted walk or run to a point.  On an EverQuest map the core builds every move the EQ way (on the floor the whole way, along the navigation
// mesh where it can't go straight), so a plain point move is all it takes
bool EverQuestMod::StartEverQuestMoveToPoint(Creature* creature, float x, float y, float z, bool isRun)
{
    if (creature == nullptr)
        return false;
    creature->SetWalk(isRun == false);
    creature->GetMotionMaster()->Clear(false);
    creature->GetMotionMaster()->MovePoint(EQ_REACTION_WALK_POINT_ID, x, y, z, isRun == true ? FORCED_MOVEMENT_RUN : FORCED_MOVEMENT_WALK, 0.0f, 0.0f, true, false);
    return true;
}

bool EverQuestMod::StartReactionWalk(Creature* creature, float x, float y, float z, float orientation, bool hasOrientation, bool isRun, vector<EverQuestPendingKillSpawnAction>& actionsOnArrival, bool reissueMoveWhenStalled)
{
    if (creature == nullptr || creature->IsAlive() == false)
        return false;

    // A long walk cannot be given the same patience as a short one, or its queued actions get dropped in transit
    float moveSpeed = creature->GetSpeed(isRun == true ? MOVE_RUN : MOVE_WALK);
    if (moveSpeed < 0.1f)
        moveSpeed = 0.1f;
    uint32 timeoutMS = EQ_REACTION_WALK_TIMEOUT_MS + static_cast<uint32>((creature->GetExactDist(x, y, z) / moveSpeed) * 2000.0f);
    if (timeoutMS > EQ_REACTION_WALK_MAX_TIMEOUT_MS)
        timeoutMS = EQ_REACTION_WALK_MAX_TIMEOUT_MS;

    // Talking to a creature makes the core pause its movement before any script gets a say, so a creature on a reaction walk is made non-interactable for the trip and gets its flags back when it arrives
    uint32 savedNpcFlags = (uint32)creature->GetCreatureTemplate()->npcflag;
    {
        std::lock_guard<std::mutex> lock(PendingArrivalActionsMutex);
        vector<EverQuestPendingArrivalAction>& watchers = PendingArrivalActionsByMapInstanceKey[GetMapInstanceKey(creature->GetMap())];
        for (size_t i = watchers.size(); i > 0; --i)
            if (watchers[i - 1].MoverGUID == creature->GetGUID())
            {
                // A walk that replaces another inherits the flags the first one put aside, never the blanked ones
                if (watchers[i - 1].HasSavedNpcFlags == true)
                    savedNpcFlags = watchers[i - 1].SavedNpcFlags;
                watchers.erase(watchers.begin() + (i - 1));
            }
        ReactionWalkCreatureKeys.erase(std::make_pair(GetMapInstanceKey(creature->GetMap()), creature->GetGUID()));

        EverQuestPendingArrivalAction watcher;
        watcher.MoverGUID = creature->GetGUID();
        watcher.DestinationX = x;
        watcher.DestinationY = y;
        watcher.DestinationZ = z;
        watcher.DestinationOrientation = orientation;
        watcher.HasDestinationOrientation = hasOrientation;
        watcher.TimeoutMS = timeoutMS;
        watcher.SavedNpcFlags = savedNpcFlags;
        watcher.HasSavedNpcFlags = true;
        watcher.ReissueMoveWhenStalled = reissueMoveWhenStalled;
        watcher.StallCheckRemainingMS = EQ_REACTION_WALK_STALL_CHECK_MS;
        watcher.ActionsOnArrival = actionsOnArrival;
        watchers.push_back(watcher);
        ReactionWalkCreatureKeys.insert(std::make_pair(GetMapInstanceKey(creature->GetMap()), creature->GetGUID()));
        ReactionWalkCreatureCount.store((uint32)ReactionWalkCreatureKeys.size());
    }
    creature->ReplaceAllNpcFlags(UNIT_NPC_FLAG_NONE);

    // Take the creature off whatever it was doing so its normal waypoint or roaming generator does not fight the walk
    StartEverQuestMoveToPoint(creature, x, y, z, isRun);
    LOG_DEBUG("module.EverQuest", "EverQuestMod::StartReactionWalk creature {} walking {} yards to ({}, {}, {}) with a {} ms timeout", creature->GetEntry(), creature->GetExactDist(x, y, z), x, y, z, timeoutMS);
    return true;
}

void EverQuestMod::SpawnReactionGameObject(Creature* summoner, uint32 gameObjectEntryID, float x, float y, float z, uint32 lifetimeSec)
{
    if (summoner == nullptr || gameObjectEntryID == 0)
        return;
    if (lifetimeSec == 0)
        lifetimeSec = EQ_REACTION_OBJECT_DEFAULT_LIFETIME_SEC;
    summoner->SummonGameObject(gameObjectEntryID, x, y, z, 0, 0, 0, 0, 0, lifetimeSec, true, GO_SUMMON_TIMED_DESPAWN);
}

bool EverQuestMod::StartReactionGridWalk(Creature* creature, uint32 pathListID, vector<EverQuestPendingKillSpawnAction>& actionsOnArrival)
{
    if (creature == nullptr || creature->IsAlive() == false)
        return false;

    // Reaction path lists live under map 0, since every instance copy of a zone walks the same nodes
    const vector<EverQuestCreatureWaypoint>& pathNodes = GetWaypoints(0, pathListID);
    if (pathNodes.size() < 2)
    {
        LOG_ERROR("module", "EverQuest: reaction path list {} holds no nodes, so creature {} has nowhere to walk", pathListID, creature->GetEntry());
        return false;
    }

    size_t startIndex = 0;
    float nearestDistanceSquared = -1.0f;
    for (size_t i = 0; i < pathNodes.size(); i++)
    {
        float nodeDeltaX = pathNodes[i].X - creature->GetPositionX();
        float nodeDeltaY = pathNodes[i].Y - creature->GetPositionY();
        float nodeDistanceSquared = (nodeDeltaX * nodeDeltaX) + (nodeDeltaY * nodeDeltaY);
        if (nearestDistanceSquared < 0.0f || nodeDistanceSquared < nearestDistanceSquared)
        {
            nearestDistanceSquared = nodeDistanceSquared;
            startIndex = i;
        }
    }
    if (nearestDistanceSquared > (EQ_REACTION_WALK_PATH_JOIN_DISTANCE * EQ_REACTION_WALK_PATH_JOIN_DISTANCE))
        startIndex = 0;
    if (startIndex + 1 >= pathNodes.size())
        startIndex = 0;

    Movement::PointsArray pathPoints;
    float travelDistance = 0.0f;
    float priorX = creature->GetPositionX();
    float priorY = creature->GetPositionY();
    float priorZ = creature->GetPositionZ();
    for (size_t i = startIndex; i < pathNodes.size(); i++)
    {
        const EverQuestCreatureWaypoint& pathNode = pathNodes[i];
        if (pathPoints.empty() == false && pathNode.X == priorX && pathNode.Y == priorY && pathNode.Z == priorZ)
            continue;
        pathPoints.push_back(G3D::Vector3(pathNode.X, pathNode.Y, pathNode.Z));
        float deltaX = pathNode.X - priorX;
        float deltaY = pathNode.Y - priorY;
        float deltaZ = pathNode.Z - priorZ;
        travelDistance += std::sqrt((deltaX * deltaX) + (deltaY * deltaY) + (deltaZ * deltaZ));
        priorX = pathNode.X;
        priorY = pathNode.Y;
        priorZ = pathNode.Z;
    }
    if (pathPoints.size() < 2)
    {
        LOG_ERROR("module", "EverQuest: reaction path list {} left creature {} with nothing to walk", pathListID, creature->GetEntry());
        return false;
    }

    float walkSpeed = creature->GetSpeed(MOVE_WALK);
    if (walkSpeed < 0.1f)
        walkSpeed = 0.1f;
    uint32 timeoutMS = EQ_REACTION_WALK_TIMEOUT_MS + static_cast<uint32>((travelDistance / walkSpeed) * 2000.0f);
    if (timeoutMS > EQ_REACTION_WALK_MAX_TIMEOUT_MS)
        timeoutMS = EQ_REACTION_WALK_MAX_TIMEOUT_MS;

    const EverQuestCreatureWaypoint& finalNode = pathNodes[pathNodes.size() - 1];

    // Talking to a creature makes the core pause its movement before any script gets a say, so a creature on a reaction walk is made non-interactable for the trip and gets its flags back when it arrives
    uint32 savedNpcFlags = (uint32)creature->GetCreatureTemplate()->npcflag;
    {
        // A second walk on the same creature replaces the first, otherwise the two sets of queued actions would race
        std::lock_guard<std::mutex> lock(PendingArrivalActionsMutex);
        vector<EverQuestPendingArrivalAction>& watchers = PendingArrivalActionsByMapInstanceKey[GetMapInstanceKey(creature->GetMap())];
        for (size_t i = watchers.size(); i > 0; --i)
            if (watchers[i - 1].MoverGUID == creature->GetGUID())
            {
                // A walk that replaces another inherits the flags the first one put aside, never the blanked ones
                if (watchers[i - 1].HasSavedNpcFlags == true)
                    savedNpcFlags = watchers[i - 1].SavedNpcFlags;
                watchers.erase(watchers.begin() + (i - 1));
            }
        ReactionWalkCreatureKeys.erase(std::make_pair(GetMapInstanceKey(creature->GetMap()), creature->GetGUID()));

        EverQuestPendingArrivalAction watcher;
        watcher.MoverGUID = creature->GetGUID();
        watcher.DestinationX = finalNode.X;
        watcher.DestinationY = finalNode.Y;
        watcher.DestinationZ = finalNode.Z;
        watcher.TimeoutMS = timeoutMS;
        watcher.SavedNpcFlags = savedNpcFlags;
        watcher.HasSavedNpcFlags = true;
        watcher.ActionsOnArrival = actionsOnArrival;
        watchers.push_back(watcher);
        ReactionWalkCreatureKeys.insert(std::make_pair(GetMapInstanceKey(creature->GetMap()), creature->GetGUID()));
        ReactionWalkCreatureCount.store((uint32)ReactionWalkCreatureKeys.size());
    }
    creature->ReplaceAllNpcFlags(UNIT_NPC_FLAG_NONE);

    // On an EverQuest map the grid's nodes become the corners of an EQ path, which walks every leg on the floor
    if (EQZoneMap const* eqZoneMap = creature->GetMap()->GetEQZoneMap())
    {
        Movement::PointsArray routeCorners;
        routeCorners.push_back(G3D::Vector3(creature->GetPositionX(), creature->GetPositionY(), creature->GetPositionZ()));
        routeCorners.insert(routeCorners.end(), pathPoints.begin(), pathPoints.end());
        G3D::Vector3 pathEnd = routeCorners.back();
        pathEnd.z = EQPathBuilder::GetGroundZ(eqZoneMap, creature, pathEnd.x, pathEnd.y, pathEnd.z);
        Movement::PointsArray groundPathPoints;
        EQPathBuilder::BuildPath(eqZoneMap, creature, routeCorners.front(), pathEnd, routeCorners, groundPathPoints);
        if (groundPathPoints.size() >= 2)
            pathPoints = groundPathPoints;
    }

    // Take the creature off whatever it was doing so its normal waypoint or roaming generator does not fight the walk
    creature->SetWalk(true);
    creature->GetMotionMaster()->Clear();
    creature->GetMotionMaster()->MoveSplinePath(&pathPoints, FORCED_MOVEMENT_WALK);
    return true;
}

void EverQuestMod::UpdatePendingArrivalActions(Map* map, uint32 diff)
{
    vector<EverQuestPendingArrivalAction> arrivedWatchers;
    vector<pair<ObjectGuid, uint32>> npcFlagRestores;
    vector<EverQuestPendingArrivalAction> stalledWatchers;
    {
        std::lock_guard<std::mutex> lock(PendingArrivalActionsMutex);
        auto watcherIter = PendingArrivalActionsByMapInstanceKey.find(GetMapInstanceKey(map));
        if (watcherIter == PendingArrivalActionsByMapInstanceKey.end())
            return;
        vector<EverQuestPendingArrivalAction>& watchers = watcherIter->second;
        for (size_t i = watchers.size(); i > 0; --i)
        {
            EverQuestPendingArrivalAction& watcher = watchers[i - 1];
            Creature* mover = map->GetCreature(watcher.MoverGUID);
            bool moverIsGone = (mover == nullptr || mover->IsInWorld() == false || mover->IsAlive() == false);

            // A walk that has to finish on its spot is put on hold by a fight rather than run out by it, and picks up again once the walker is free
            bool isHeldByFight = (watcher.IsPreciseArrival == true && moverIsGone == false && (mover->IsInCombat() == true || mover->IsInEvadeMode() == true || mover->IsCharmed() == true));
            if (isHeldByFight == false)
                watcher.ElapsedMS += diff;

            // Arriving finishes the walk.  A creature that died, despawned, or got stuck long enough drops its queued actions on the floor rather than firing them somewhere it never reached
            bool hasArrived = false;
            if (moverIsGone == false)
            {
                float distanceToDestination = mover->GetExactDist2d(watcher.DestinationX, watcher.DestinationY);
                if (watcher.IsPreciseArrival == false)
                    hasArrived = distanceToDestination <= EQ_REACTION_WALK_ARRIVE_DISTANCE;
                else if (isHeldByFight == false)
                {
                    // Either standing on the spot, or still stopped short of it after being sent on once more, which is as close as the path can get
                    hasArrived = distanceToDestination <= EQ_REACTION_WALK_PRECISE_ARRIVE_DISTANCE || (distanceToDestination <= EQ_REACTION_WALK_ARRIVE_DISTANCE &&
                        watcher.HasReissuedMove == true && watcher.ElapsedMS >= EQ_REACTION_WALK_PRECISE_SETTLE_MS && mover->movespline->Finalized() == true);
                }
            }
            bool hasTimedOut = watcher.ElapsedMS >= watcher.TimeoutMS;

            if (moverIsGone == false && hasArrived == false && hasTimedOut == false)
            {
                if (watcher.ReissueMoveWhenStalled == true && mover->IsInCombat() == false && isHeldByFight == false)
                {
                    if (watcher.StallCheckRemainingMS > diff)
                        watcher.StallCheckRemainingMS -= diff;
                    else
                    {
                        watcher.StallCheckRemainingMS = EQ_REACTION_WALK_STALL_CHECK_MS;

                        // The next leg is built after the lock is released below.  Path building and the motion master are engine calls, and holding this mutex across them stalls every
                        // creature tick on every map that asks IsCreatureInReactionWalk while a walk is up
                        if (mover->movespline->Finalized() == true)
                        {
                            stalledWatchers.push_back(watcher);
                            watcher.HasReissuedMove = true;
                        }
                    }
                }
                continue;
            }

            if (hasArrived == false)
                LOG_DEBUG("module.EverQuest", "EverQuestMod::UpdatePendingArrivalActions dropping {} queued action(s) for creature {}, which {} after {} ms", (uint32)watcher.ActionsOnArrival.size(), mover != nullptr ? mover->GetEntry() : 0, moverIsGone == true ? "left the world" : "never reached its destination", watcher.ElapsedMS);

            ReactionWalkCreatureKeys.erase(std::make_pair(watcherIter->first, watcher.MoverGUID));
            ReactionWalkCreatureCount.store((uint32)ReactionWalkCreatureKeys.size());
            if (watcher.HasSavedNpcFlags == true)
                npcFlagRestores.push_back(std::make_pair(watcher.MoverGUID, watcher.SavedNpcFlags));
            if (hasArrived == true)
                arrivedWatchers.push_back(watcher);
            watchers.erase(watchers.begin() + (i - 1));
        }
        if (watchers.empty() == true)
            PendingArrivalActionsByMapInstanceKey.erase(watcherIter);
    }

    // A walker whose spline ran out short of the destination gets the next leg of its walk, now that nothing is held
    for (EverQuestPendingArrivalAction& stalledWatcher : stalledWatchers)
    {
        Creature* stalledMover = map->GetCreature(stalledWatcher.MoverGUID);
        if (stalledMover == nullptr || stalledMover->IsInWorld() == false || stalledMover->IsAlive() == false)
            continue;
        StartEverQuestMoveToPoint(stalledMover, stalledWatcher.DestinationX, stalledWatcher.DestinationY, stalledWatcher.DestinationZ, stalledWatcher.IsPreciseArrival == false);
        LOG_DEBUG("module.EverQuest", "EverQuestMod::UpdatePendingArrivalActions creature {} stalled {} yards short of its reaction walk, so the next leg was built", stalledMover->GetEntry(), stalledMover->GetExactDist2d(stalledWatcher.DestinationX, stalledWatcher.DestinationY));
    }

    // Where a precise walk ends is where its walker now belongs.  The core moves a walker's home to wherever it was attacked along the way, so it is put right on arrival
    for (EverQuestPendingArrivalAction& arrivedWatcher : arrivedWatchers)
    {
        if (arrivedWatcher.IsPreciseArrival == false)
            continue;
        Creature* arrivedMover = map->GetCreature(arrivedWatcher.MoverGUID);
        if (arrivedMover == nullptr)
            continue;
        arrivedMover->SetHomePosition(arrivedWatcher.DestinationX, arrivedWatcher.DestinationY, arrivedWatcher.DestinationZ,
            arrivedWatcher.HasDestinationOrientation == true ? arrivedWatcher.DestinationOrientation : arrivedMover->GetOrientation());
    }

    // The walk is over either way, so the creature can be talked to again before anything it has to say fires
    for (size_t i = 0; i < npcFlagRestores.size(); i++)
    {
        Creature* restoredCreature = map->GetCreature(npcFlagRestores[i].first);
        if (restoredCreature == nullptr)
            continue;
        uint32 restoredNpcFlags = npcFlagRestores[i].second;

        // A creature that walked somewhere as part of a sequence must not offer the quest that started it again until it is home, or the player can hand in a second time and send it walking from the wrong place
        if (restoredCreature->GetExactDist2d(restoredCreature->GetHomePosition().GetPositionX(),
            restoredCreature->GetHomePosition().GetPositionY()) > EQ_REACTION_WALK_HOME_DISTANCE)
            restoredNpcFlags = restoredNpcFlags & ~((uint32)UNIT_NPC_FLAG_QUESTGIVER);
        restoredCreature->ReplaceAllNpcFlags((NPCFlags)restoredNpcFlags);
    }

    for (EverQuestPendingArrivalAction& watcher : arrivedWatchers)
    {
        Creature* mover = map->GetCreature(watcher.MoverGUID);
        if (mover != nullptr)
        {
            mover->GetMotionMaster()->Clear();
            if (watcher.HasDestinationOrientation == true)
                mover->SetFacingTo(watcher.DestinationOrientation);
        }
        for (EverQuestPendingKillSpawnAction& action : watcher.ActionsOnArrival)
        {
            // Anything positioned relative to the walker resolves against where it actually ended up
            if (mover != nullptr)
            {
                if (action.UseMoverPositionX == true)
                    action.PositionX = mover->GetPositionX();
                if (action.UseMoverPositionY == true)
                    action.PositionY = mover->GetPositionY();
                if (action.UseMoverPositionZ == true)
                    action.PositionZ = mover->GetPositionZ();
                if (action.UseMoverOrientation == true)
                    action.Orientation = mover->GetOrientation();
            }
            if (action.ActionType == EQ_KILLSPAWN_ACTION_SAY || action.ActionType == EQ_KILLSPAWN_ACTION_EMOTE || action.ActionType == EQ_KILLSPAWN_ACTION_YELL)
            {
                Creature* speaker = (action.SpeakerGUID ? map->GetCreature(action.SpeakerGUID) : mover);
                Player* listener = (action.ListenerGUID ? ObjectAccessor::GetPlayer(map, action.ListenerGUID) : nullptr);
                SpeakReactionText(speaker, action.ActionType, action.SayText, listener);
                continue;
            }
            if (action.ActionType == EQ_KILLSPAWN_ACTION_ATTACKPLAYER)
            {
                Player* listener = (action.ListenerGUID ? ObjectAccessor::GetPlayer(map, action.ListenerGUID) : nullptr);
                if (listener != nullptr)
                    MakeCreatureAttackPlayer(action.TargetCreatureTemplateID, map, listener);
                continue;
            }
            if (action.ActionType == EQ_KILLSPAWN_ACTION_ATTACKNPC)
            {
                // The creature that made the walk is the one being marched on
                if (mover != nullptr)
                    MakeCreaturesAssaultCreature(action.TargetCreatureTemplateID, map, mover);
                continue;
            }
            if (action.ActionType == EQ_KILLSPAWN_ACTION_ASSAULTARRIVE)
            {
                // Here the mover is the attacker, which has just finished its march to the victim
                Creature* assaultVictim = map->GetCreature(action.AssaultTargetGUID);
                if (mover != nullptr && assaultVictim != nullptr)
                    EngageScriptedAssault(mover, assaultVictim);
                continue;
            }
            if (action.ActionType == EQ_KILLSPAWN_ACTION_DESPAWN && mover != nullptr && action.TargetCreatureTemplateID == mover->GetEntry())
            {
                // Only the copy that made the walk goes away, not every creature of its type in the zone
                action.DespawnNearestToPositionOnly = true;
                action.PositionX = mover->GetPositionX();
                action.PositionY = mover->GetPositionY();
                action.PositionZ = mover->GetPositionZ();
            }
            if (action.MoverGUID == ObjectGuid::Empty)
                action.MoverGUID = watcher.MoverGUID;
            // An arrival action with a delay waits its turn in the pending queue, which is how EQ's pause at the end of a leg becomes the gap before the creature heads back
            if (action.RemainingMS > 0)
                EnqueuePendingKillSpawnAction(map, action);
            else
                ExecuteKillSpawnAction(map, action);
        }
    }
}
