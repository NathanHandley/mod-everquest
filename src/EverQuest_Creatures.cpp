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

// Creatures: their data, spawn points, cycle spawns, raid boss respawns, presence groups, the Vulak lock, instance data and waypoints, the worn items a creature shows, the registry of loaded creatures, spawning and despawning, reaction and event spawns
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

void EverQuestMod::LoadCreatureData()
{
    CreaturesByTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT CreatureTemplateID, CanShowHeldLootItems, CanShowHeldLootShields, SpawnLimit, RangedAttackEnabled, RangedAttackMinRange, RangedAttackMaxRange, RangedAttackDamageModPct, AgroSocialDistanceMod, EnrageEnabled, EnrageHPPct, EnrageDurationInMS, EnrageCooldownInMS, FlurryEnabled, FlurryChancePct, RampageEnabled, RampageChancePct, RampageRange, RampageDamagePct, WildRampageEnabled, WildRampageChancePct, WildRampageMaxTargets, WildRampageDamagePct, AttackRoundTimeInMS, DifficultyType, GossipIsOnlyFromHailText, SpellDamageMultiplier, GossipHelloAchievementID, DefaultHeldMainhandItemID, DefaultHeldOffhandItemID, LevelEQ, MaxLevelEQ, VendorBuyPriceMod, VendorSellPriceMod, EQBodyType, EQRaceID FROM mod_everquest_creature ORDER BY CreatureTemplateID;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestCreature everQuestCreature;
            everQuestCreature.CreatureTemplateID = fields[0].Get<uint32>();
            everQuestCreature.CanShowHeldLootItems = fields[1].Get<bool>();
            everQuestCreature.CanShowHeldLootShields = fields[2].Get<bool>();
            everQuestCreature.SpawnLimit = fields[3].Get<uint32>();
            everQuestCreature.RangedAttackEnabled = fields[4].Get<bool>();
            everQuestCreature.RangedAttackMinRange = fields[5].Get<uint32>();
            everQuestCreature.RangedAttackMaxRange = fields[6].Get<uint32>();
            everQuestCreature.RangedAttackDamageModPct = fields[7].Get<int32>();
            everQuestCreature.AgroSocialDistanceMod = fields[8].Get<float>();
            everQuestCreature.EnrageEnabled = fields[9].Get<bool>();
            everQuestCreature.EnrageHPPct = fields[10].Get<uint32>();
            everQuestCreature.EnrageDurationInMS = fields[11].Get<uint32>();
            everQuestCreature.EnrageCooldownInMS = fields[12].Get<uint32>();
            everQuestCreature.FlurryEnabled = fields[13].Get<bool>();
            everQuestCreature.FlurryChancePct = fields[14].Get<uint32>();
            everQuestCreature.RampageEnabled = fields[15].Get<bool>();
            everQuestCreature.RampageChancePct = fields[16].Get<uint32>();
            everQuestCreature.RampageRange = fields[17].Get<uint32>();
            everQuestCreature.RampageDamagePct = fields[18].Get<uint32>();
            everQuestCreature.WildRampageEnabled = fields[19].Get<bool>();
            everQuestCreature.WildRampageChancePct = fields[20].Get<uint32>();
            everQuestCreature.WildRampageMaxTargets = fields[21].Get<uint32>();
            everQuestCreature.WildRampageDamagePct = fields[22].Get<uint32>();
            everQuestCreature.AttackRoundTimeInMS = fields[23].Get<uint32>();
            everQuestCreature.DifficultyType = fields[24].Get<uint32>();
            everQuestCreature.GossipIsOnlyFromHailText = fields[25].Get<bool>();
            everQuestCreature.SpellDamageMultiplier = fields[26].Get<float>();
            everQuestCreature.GossipHelloAchievementID = fields[27].Get<uint32>();
            everQuestCreature.DefaultHeldMainhandItemID = fields[28].Get<uint32>();
            everQuestCreature.DefaultHeldOffhandItemID = fields[29].Get<uint32>();
            everQuestCreature.LevelEQ = uint8(fields[30].Get<uint32>());
            everQuestCreature.MaxLevelEQ = uint8(fields[31].Get<uint32>());
            everQuestCreature.VendorBuyPriceMod = fields[32].Get<uint32>();
            everQuestCreature.VendorSellPriceMod = fields[33].Get<uint32>();
            everQuestCreature.EQBodyType = fields[34].Get<uint32>();
            everQuestCreature.EQRaceID = fields[35].Get<uint32>();
            CreaturesByTemplateID[everQuestCreature.CreatureTemplateID] = everQuestCreature;
        } while (queryResult->NextRow());
    }
}

void EverQuestMod::LoadCreatureSpawnPoints()
{
    CreatureSpawnPointsByCreatureGUID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT CreatureGUID, MapID, SpawnPointID, SpawnGroupID, SpawnGroupLimit, CycleRespawnTimeSec, CycleChance FROM mod_everquest_creature_spawn_point;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestCreatureSpawnPoint creatureSpawnPoint;
            creatureSpawnPoint.CreatureGUID = fields[0].Get<uint32>();
            creatureSpawnPoint.MapID = fields[1].Get<uint32>();
            creatureSpawnPoint.SpawnPointID = fields[2].Get<uint32>();
            creatureSpawnPoint.SpawnGroupID = fields[3].Get<uint32>();
            creatureSpawnPoint.SpawnGroupLimit = fields[4].Get<uint32>();
            creatureSpawnPoint.CycleRespawnTimeSec = fields[5].Get<uint32>();
            creatureSpawnPoint.CycleChance = fields[6].Get<uint32>();
            CreatureSpawnPointsByCreatureGUID[creatureSpawnPoint.CreatureGUID] = creatureSpawnPoint;
        } while (queryResult->NextRow());
    }

    // Cycle group spawn metadata
    CycleSpawnGroupsByMapIDThenSpawnGroupID.clear();
    {
        std::lock_guard<std::mutex> lock(CycleSpawnCheckTimerMutex);
        CycleSpawnCheckTimerInMSByMapInstanceKey.clear();
    }
    for (auto& spawnPointPair : CreatureSpawnPointsByCreatureGUID)
    {
        const EverQuestCreatureSpawnPoint& spawnPoint = spawnPointPair.second;
        if (spawnPoint.CycleRespawnTimeSec == 0)
            continue;
        EverQuestCycleSpawnGroup& cycleSpawnGroup = CycleSpawnGroupsByMapIDThenSpawnGroupID[spawnPoint.MapID][spawnPoint.SpawnGroupID];
        cycleSpawnGroup.MapID = spawnPoint.MapID;
        cycleSpawnGroup.SpawnGroupID = spawnPoint.SpawnGroupID;
        if (spawnPoint.SpawnGroupLimit > 0)
            cycleSpawnGroup.SpawnGroupLimit = spawnPoint.SpawnGroupLimit;
        cycleSpawnGroup.CycleRespawnTimeSec = spawnPoint.CycleRespawnTimeSec;
        EverQuestCycleSpawnCandidate cycleSpawnCandidate;
        cycleSpawnCandidate.CreatureGUID = spawnPoint.CreatureGUID;
        cycleSpawnCandidate.Chance = spawnPoint.CycleChance;
        cycleSpawnGroup.CandidatesBySpawnPointID[spawnPoint.SpawnPointID].push_back(cycleSpawnCandidate);
    }
}

ObjectGuid::LowType EverQuestMod::RollCycleSpawnCreatureGUID(const EverQuestCycleSpawnGroup& cycleSpawnGroup, uint32 excludedSpawnPointID, Map* map)
{
    vector<uint32> eligibleSpawnPointIDs;
    unordered_set<ObjectGuid::LowType> corpseSpawnIDs;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto loadedMapIter = AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.find(GetMapInstanceKey(map));
        for (auto& candidatesPair : cycleSpawnGroup.CandidatesBySpawnPointID)
        {
            uint32 spawnPointID = candidatesPair.first;
            if (spawnPointID == excludedSpawnPointID)
                continue;
            bool hasAliveCreature = false;
            if (loadedMapIter != AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.end())
            {
                auto spawnPointIter = loadedMapIter->second.find(spawnPointID);
                if (spawnPointIter != loadedMapIter->second.end())
                {
                    for (Creature* loadedCreature : spawnPointIter->second)
                    {
                        if (loadedCreature->IsAlive() == true)
                            hasAliveCreature = true;
                        else if (loadedCreature->GetSpawnId() != 0)
                            corpseSpawnIDs.insert(loadedCreature->GetSpawnId());
                    }
                }
            }
            if (hasAliveCreature == false)
                eligibleSpawnPointIDs.push_back(spawnPointID);
        }
    }

    // If skipping the excluded point left nothing (a single point group), allow every point instead
    if (eligibleSpawnPointIDs.empty() == true && excludedSpawnPointID != 0)
        return RollCycleSpawnCreatureGUID(cycleSpawnGroup, 0, map);
    if (eligibleSpawnPointIDs.empty() == true)
        return 0;

    uint32 chosenSpawnPointID = eligibleSpawnPointIDs[urand(0, eligibleSpawnPointIDs.size() - 1)];
    const vector<EverQuestCycleSpawnCandidate>& candidates = cycleSpawnGroup.CandidatesBySpawnPointID.at(chosenSpawnPointID);
    vector<const EverQuestCycleSpawnCandidate*> rollableCandidates;
    uint32 totalChance = 0;
    for (const EverQuestCycleSpawnCandidate& candidate : candidates)
    {
        if (corpseSpawnIDs.find(candidate.CreatureGUID) != corpseSpawnIDs.end())
            continue;
        rollableCandidates.push_back(&candidate);
        totalChance += candidate.Chance;
    }
    if (rollableCandidates.empty() == true)
        return 0;
    if (totalChance == 0)
        return rollableCandidates[urand(0, rollableCandidates.size() - 1)]->CreatureGUID;
    uint32 chanceRoll = urand(1, totalChance);
    for (const EverQuestCycleSpawnCandidate* candidate : rollableCandidates)
    {
        if (chanceRoll <= candidate->Chance)
            return candidate->CreatureGUID;
        chanceRoll -= candidate->Chance;
    }
    return rollableCandidates[rollableCandidates.size() - 1]->CreatureGUID;
}

void EverQuestMod::ProcessCycleSpawnForCreatureDeath(Creature* deadCreature)
{
    if (deadCreature->GetSpawnId() == 0)
        return;
    auto spawnPointIter = CreatureSpawnPointsByCreatureGUID.find(deadCreature->GetSpawnId());
    if (spawnPointIter == CreatureSpawnPointsByCreatureGUID.end())
        return;
    const EverQuestCreatureSpawnPoint& spawnPoint = spawnPointIter->second;
    if (spawnPoint.CycleRespawnTimeSec == 0)
        return;
    uint32 mapID = deadCreature->GetMapId();
    auto cycleMapIter = CycleSpawnGroupsByMapIDThenSpawnGroupID.find(mapID);
    if (cycleMapIter == CycleSpawnGroupsByMapIDThenSpawnGroupID.end())
        return;
    auto cycleGroupIter = cycleMapIter->second.find(spawnPoint.SpawnGroupID);
    if (cycleGroupIter == cycleMapIter->second.end())
        return;
    const EverQuestCycleSpawnGroup& cycleSpawnGroup = cycleGroupIter->second;
    ObjectGuid::LowType nextCreatureGUID = RollCycleSpawnCreatureGUID(cycleSpawnGroup, spawnPoint.SpawnPointID, deadCreature->GetMap());
    if (nextCreatureGUID == 0)
        return;

    // Always defer through the pending queue so the respawn is prepped
    EverQuestPendingKillSpawnAction action;
    action.ActionType = EQ_KILLSPAWN_ACTION_RESPAWNTARGET;
    action.RespawnTimeSec = cycleSpawnGroup.CycleRespawnTimeSec;
    action.RespawnUsesRaidLockout = true;
    action.RespawnTargetSpawnIDs.push_back(nextCreatureGUID);
    action.RemainingMS = 1;
    EnqueuePendingKillSpawnAction(deadCreature->GetMap(), action);
}

uint32 EverQuestMod::GetRespawnTimeSecForSpawnOnMap(Map* map, ObjectGuid::LowType spawnID, uint32 respawnTimeSec, bool usesRaidLockout)
{
    // Inside a raid instance a named raid creature is generated with the lockout as its respawn time, and a normal respawn (a cycle, or a kill row asking for the raid boss window) must
    // not bring it back sooner.  An immediate respawn (0) is an encounter reset rather than a respawn, so it is left alone
    if (usesRaidLockout == false || respawnTimeSec == 0 || map == nullptr || IsMapInstanceRaidLow(map->GetId()) == false)
        return respawnTimeSec;
    CreatureData const* creatureData = sObjectMgr->GetCreatureData(spawnID);
    if (creatureData == nullptr || HasCreatureDataForCreatureTemplateID(creatureData->id) == false)
        return respawnTimeSec;
    uint32 difficultyType = GetCreatureDataForCreatureTemplateID(creatureData->id).DifficultyType;
    if (difficultyType != EQ_CREATURE_DIFFICULTY_RAIDBOSS && difficultyType != EQ_CREATURE_DIFFICULTY_RAIDMINIBOSS)
        return respawnTimeSec;
    return creatureData->spawntimesecs > 0 ? creatureData->spawntimesecs : respawnTimeSec;
}

void EverQuestMod::ApplyRaidBossRespawnVariance(Creature* deadCreature)
{
    if (HasCreatureDataForCreatureTemplateID(deadCreature->GetEntry()) == false)
        return;
    const EverQuestCreature& eqCreature = GetCreatureDataForCreatureTemplateID(deadCreature->GetEntry());

    // Both boss tiers randomize their respawn, just around their own center with their own swing
    uint32 configuredVarianceInSec;
    if (eqCreature.DifficultyType == EQ_CREATURE_DIFFICULTY_RAIDBOSS)
        configuredVarianceInSec = ConfigSystemRaidBossRespawnVarianceInSec;
    else if (eqCreature.DifficultyType == EQ_CREATURE_DIFFICULTY_RAIDMINIBOSS)
        configuredVarianceInSec = ConfigSystemRaidMiniBossRespawnVarianceInSec;
    else
        return;
    if (configuredVarianceInSec == 0)
        return;

    // Named raid creatures inside a raid instance are generated with a respawn time of the whole instance reset, so the variance must not reschedule them shorter
    // Everything else in a raid instance, and all of a dungeon instance, mirrors the open world
    if (IsMapInstanceRaidLow(deadCreature->GetMap()->GetId()) == true)
        return;

    // Only world spawns have a respawn to reschedule (summons and pets never do)
    ObjectGuid::LowType spawnID = deadCreature->GetSpawnId();
    if (spawnID == 0)
        return;

    // Base off spawn point's database timer since the creature's live respawn delay holds the previous roll and would drift with every death
    CreatureData const* creatureData = sObjectMgr->GetCreatureData(spawnID);
    if (creatureData == nullptr)
        return;
    uint32 centerInSec = creatureData->spawntimesecs;
    if (centerInSec == 0)
        return;

    // A variance configured wider than the center would roll a near-instant respawn, so keep the swing inside half of it
    uint32 varianceInSec = std::min(configuredVarianceInSec, centerInSec / 2);
    if (varianceInSec == 0)
        return;
    uint32 respawnInSec = (centerInSec - varianceInSec) + urand(0, varianceInSec * 2);

    // The engine already set a respawn using the unrandomized delay back in setDeathState, so overwrite both it and the delay that corpse removal recalculates from
    deadCreature->SetRespawnDelay(respawnInSec);
    deadCreature->SetRespawnTime(respawnInSec + deadCreature->GetCorpseDelay());
    deadCreature->SaveRespawnTime();
}

void EverQuestMod::BindRaidInstanceOnCreatureKill(Creature* deadCreature, Unit* killer)
{
    // The converter flags these with CREATURE_FLAG_EXTRA_MODULE instead of CREATURE_FLAG_EXTRA_INSTANCE_BIND, since the same template also spawns in the open world
    // copy of the zone and the core logs an error at load for each of those spawns.  Reading the flag here at kill time instead of restoring INSTANCE_BIND in memory
    // also keeps working after a '.reload creature_template', which would otherwise wipe a restored flag.  The conditions mirror the core's check in Unit::Kill
    if (deadCreature->HasFlagsExtra(CREATURE_FLAG_EXTRA_MODULE) == false)
        return;
    // Stock templates also carry CREATURE_FLAG_EXTRA_MODULE (the Karazhan chess pieces, in a raid), so only converted EQ creatures may bind
    if (HasCreatureDataForCreatureTemplateID(deadCreature->GetEntry()) == false)
        return;
    if (deadCreature->GetInstanceId() == 0)
        return;
    if (killer == nullptr || killer->GetCharmerOrOwnerPlayerOrPlayerItself() == nullptr)
        return;
    Map* map = deadCreature->GetMap();
    if (map->IsDungeon() == false || map->IsRaidOrHeroicDungeon() == false)
        return;
    map->ToInstanceMap()->PermBindAllPlayers();
}

void EverQuestMod::UpdateCycleSpawns(Map* map, uint32 diff)
{
    // The MapInstanced container of an instanceable map holds no spawns itself, only its child instances do
    if (map->Instanceable() == true && map->GetInstanceId() == 0)
        return;

    // Instanced copies of a zone mirror the open world spawns and get their own spawn point rows, so they run their own cycles
    uint32 mapID = map->GetId();
    auto cycleMapIter = CycleSpawnGroupsByMapIDThenSpawnGroupID.find(mapID);
    if (cycleMapIter == CycleSpawnGroupsByMapIDThenSpawnGroupID.end())
        return;

    // Each instance of a map updates on its own thread, so the check timers are both per-instance and guarded
    {
        std::lock_guard<std::mutex> lock(CycleSpawnCheckTimerMutex);
        int32& cycleSpawnCheckTimerInMS = CycleSpawnCheckTimerInMSByMapInstanceKey[GetMapInstanceKey(map)];
        cycleSpawnCheckTimerInMS -= (int32)diff;
        if (cycleSpawnCheckTimerInMS > 0)
            return;
        cycleSpawnCheckTimerInMS = EQ_CYCLE_SPAWN_CHECK_INTERVAL_IN_MS;
    }

    time_t nowTime = GameTime::GetGameTime().count();
    for (auto& cycleSpawnGroupPair : cycleMapIter->second)
    {
        const EverQuestCycleSpawnGroup& cycleSpawnGroup = cycleSpawnGroupPair.second;

        // Nothing to do while the group is at its limit
        uint32 aliveCount = 0;
        {
            std::lock_guard<std::mutex> lock(RuntimeStateMutex);
            auto loadedMapIter = AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.find(GetMapInstanceKey(map));
            if (loadedMapIter != AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.end())
            {
                auto loadedGroupIter = loadedMapIter->second.find(cycleSpawnGroup.SpawnGroupID);
                if (loadedGroupIter != loadedMapIter->second.end())
                    for (Creature* loadedCreature : loadedGroupIter->second)
                        if (loadedCreature->IsAlive() == true)
                            aliveCount++;
            }
        }
        if (aliveCount >= cycleSpawnGroup.SpawnGroupLimit)
            continue;

        // A member with a near respawn time means the cycle is already moving
        bool hasPendingRespawn = false;
        for (auto& candidatesPair : cycleSpawnGroup.CandidatesBySpawnPointID)
        {
            for (const EverQuestCycleSpawnCandidate& candidate : candidatesPair.second)
            {
                time_t respawnTime = map->GetCreatureRespawnTime(candidate.CreatureGUID);
                if (respawnTime != 0 && respawnTime <= nowTime + (time_t)cycleSpawnGroup.CycleRespawnTimeSec + EQ_CYCLE_SPAWN_PENDING_WINDOW_IN_SEC)
                {
                    hasPendingRespawn = true;
                    break;
                }
            }
            if (hasPendingRespawn == true)
                break;
        }
        if (hasPendingRespawn == true)
            continue;

        ObjectGuid::LowType nextCreatureGUID = RollCycleSpawnCreatureGUID(cycleSpawnGroup, 0, map);
        if (nextCreatureGUID == 0)
            continue;
        time_t respawnTime = nowTime + (time_t)GetRespawnTimeSecForSpawnOnMap(map, nextCreatureGUID, cycleSpawnGroup.CycleRespawnTimeSec, true);
        map->SaveCreatureRespawnTime(nextCreatureGUID, respawnTime);
    }
}

bool EverQuestMod::ShouldDespawnCreatureDueToSpawnRestrictions(Creature* creature)
{
    // Creatures loading in dead (corpses) never count against spawn restrictions
    if (creature->IsAlive() == false)
        return false;

    // Pets and summoned creatures are not placed spawns, so never restrict them
    if (creature->IsPet() == true || creature->IsSummon() == true)
        return false;

    // Restricted creatures (EQ "spawn_limit") can only have so many alive in a map at once
    uint64 mapInstanceKey = GetMapInstanceKey(creature->GetMap());
    uint32 spawnLimit = GetCreatureDataForCreatureTemplateID(creature->GetEntry()).SpawnLimit;
    if (spawnLimit > 0)
    {
        uint32 aliveCount = 0;
        for (Creature* loadedCreature : GetLoadedCreaturesWithEntryID(creature->GetMap(), creature->GetEntry()))
            if (loadedCreature != creature && loadedCreature->IsAlive() == true && loadedCreature->IsPet() == false && loadedCreature->IsSummon() == false)
                aliveCount++;
        if (aliveCount >= spawnLimit)
            return true;
    }

    // Pooled spawn points can only ever have one creature alive on them, and capped spawn groups so many alive in total
    if (creature->GetSpawnId() != 0 && CreatureSpawnPointsByCreatureGUID.find(creature->GetSpawnId()) != CreatureSpawnPointsByCreatureGUID.end())
    {
        const EverQuestCreatureSpawnPoint& creatureSpawnPoint = CreatureSpawnPointsByCreatureGUID[creature->GetSpawnId()];
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.find(mapInstanceKey) != AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.end())
        {
            unordered_map<uint32, vector<Creature*>>& spawnPointMap = AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID[mapInstanceKey];
            if (spawnPointMap.find(creatureSpawnPoint.SpawnPointID) != spawnPointMap.end())
                for (Creature* loadedCreature : spawnPointMap[creatureSpawnPoint.SpawnPointID])
                    if (loadedCreature != creature && loadedCreature->IsAlive() == true)
                        return true;
        }
        if (creatureSpawnPoint.SpawnGroupLimit > 0 && AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.find(mapInstanceKey) != AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.end())
        {
            unordered_map<uint32, vector<Creature*>>& spawnGroupMap = AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID[mapInstanceKey];
            if (spawnGroupMap.find(creatureSpawnPoint.SpawnGroupID) != spawnGroupMap.end())
            {
                uint32 aliveCount = 0;
                for (Creature* loadedCreature : spawnGroupMap[creatureSpawnPoint.SpawnGroupID])
                    if (loadedCreature != creature && loadedCreature->IsAlive() == true)
                        aliveCount++;
                if (aliveCount >= creatureSpawnPoint.SpawnGroupLimit)
                    return true;
            }
        }
    }

    return false;
}

bool EverQuestMod::HasCreatureDataForCreatureTemplateID(uint32 creatureTemplateID)
{
    if (CreaturesByTemplateID.find(creatureTemplateID) != CreaturesByTemplateID.end())
        return true;
    else
        return false;
}

bool EverQuestMod::IsCreatureTemplateIDAnEQCreatureTemplateID(uint32 creatureTemplateID)
{
    if (ConfigSystemCreatureTemplateIDMin == 0 || ConfigSystemCreatureTemplateIDMax == 0)
        return false;
    return creatureTemplateID >= ConfigSystemCreatureTemplateIDMin && creatureTemplateID <= ConfigSystemCreatureTemplateIDMax;
}

// EQ prices (converter EQMerchantPricing): an EQ item's buy price is already EverQuest's, for a player at indifferent faction with the
// CHA where EQ's prices stop improving, so neither an EQ vendor nor any vendor selling an EQ item gives a reputation discount on top.
// That keeps an item's price above what a vendor pays for it, which is close to it (price x 1.05 against price / 1.05).  A greedy EQ
// vendor charges more, by its VendorBuyPriceMod.  The price comes in after the core's discount, and is worked out again from the item
void EverQuestMod::UpdateVendorItemBuyPrice(Creature const* vendor, ItemTemplate const* itemTemplate, uint32 count, uint32& price)
{
    if (itemTemplate == nullptr || itemTemplate->BuyPrice == 0)
        return;
    bool isEQVendor = vendor != nullptr && IsCreatureTemplateIDAnEQCreatureTemplateID(vendor->GetEntry());
    if (isEQVendor == false && IsItemTemplateIDAnEQItemTemplateID(itemTemplate->ItemId) == false)
        return;

    uint64 buyPriceMod = EQ_VENDOR_PRICE_MOD_SCALE;
    if (isEQVendor == true)
    {
        unordered_map<uint32, EverQuestCreature>::const_iterator creatureIterator = CreaturesByTemplateID.find(vendor->GetEntry());
        if (creatureIterator != CreaturesByTemplateID.end() && creatureIterator->second.VendorBuyPriceMod > EQ_VENDOR_PRICE_MOD_SCALE)
            buyPriceMod = creatureIterator->second.VendorBuyPriceMod;
    }

    // Per buy stack, rounded, as the vendor's list shows it
    uint64 stackPrice = ((uint64)itemTemplate->BuyPrice * buyPriceMod + EQ_VENDOR_PRICE_MOD_SCALE / 2) / EQ_VENDOR_PRICE_MOD_SCALE;
    price = (uint32)std::min<uint64>(stackPrice * std::max<uint32>(count, 1), uint64(MAX_MONEY_AMOUNT));
}

// A greedy EQ vendor pays less for anything, by its VendorSellPriceMod (the client's tooltip shows the same, from VendorSellPriceMod.dbc)
void EverQuestMod::UpdateVendorItemSellPrice(Creature const* vendor, uint32& unitPrice)
{
    if (vendor == nullptr || unitPrice == 0)
        return;
    unordered_map<uint32, EverQuestCreature>::const_iterator creatureIterator = CreaturesByTemplateID.find(vendor->GetEntry());
    if (creatureIterator == CreaturesByTemplateID.end() || creatureIterator->second.VendorSellPriceMod >= EQ_VENDOR_PRICE_MOD_SCALE)
        return;

    // Rounded, but a sellable item stays worth at least a copper
    uint64 sellPrice = ((uint64)unitPrice * creatureIterator->second.VendorSellPriceMod + EQ_VENDOR_PRICE_MOD_SCALE / 2) / EQ_VENDOR_PRICE_MOD_SCALE;
    unitPrice = (uint32)std::max<uint64>(sellPrice, 1);
}

const EverQuestCreature& EverQuestMod::GetCreatureDataForCreatureTemplateID(uint32 creatureTemplateID)
{
    if (CreaturesByTemplateID.find(creatureTemplateID) != CreaturesByTemplateID.end())
    {
        return CreaturesByTemplateID[creatureTemplateID];
    }
    else
    {
        static const EverQuestCreature returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadCreaturePresenceGroupData()
{
    CreaturePresenceGroupsByMapID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT ID, MapID, PrimaryCreatureTemplateID, OtherCreatureTemplateID1, OtherCreatureTemplateID2, OtherCreatureTemplateID3, OtherCreatureTemplateID4, CheckIntervalMS FROM mod_everquest_creature_presence_group ORDER BY ID;");
    if (!queryResult)
        return;
    do
    {
        Field* fields = queryResult->Fetch();
        EverQuestCreaturePresenceGroup presenceGroup;
        presenceGroup.ID = fields[0].Get<uint32>();
        presenceGroup.MapID = fields[1].Get<uint32>();
        presenceGroup.PrimaryCreatureTemplateID = fields[2].Get<uint32>();
        for (uint32 otherIndex = 0; otherIndex < EQ_PRESENCE_GROUP_MAX_OTHER_CREATURES; otherIndex++)
        {
            uint32 otherCreatureTemplateID = fields[3 + otherIndex].Get<uint32>();
            if (otherCreatureTemplateID != 0)
                presenceGroup.OtherCreatureTemplateIDs.push_back(otherCreatureTemplateID);
        }
        presenceGroup.CheckIntervalMS = fields[3 + EQ_PRESENCE_GROUP_MAX_OTHER_CREATURES].Get<uint32>();
        if (presenceGroup.OtherCreatureTemplateIDs.empty() == true || presenceGroup.CheckIntervalMS == 0)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::LoadCreaturePresenceGroupData skipped presence group ID {}, since it has no other creatures or no check interval", presenceGroup.ID);
            continue;
        }
        CreaturePresenceGroupsByMapID[presenceGroup.MapID].push_back(presenceGroup);
    } while (queryResult->NextRow());
}

// Note: runs at world startup (OnStartup), since sObjectMgr has no creature spawns when the data tables load
void EverQuestMod::ResolveCreaturePresenceGroupSpawnPoints()
{
    for (auto& presenceGroupPair : CreaturePresenceGroupsByMapID)
    {
        for (EverQuestCreaturePresenceGroup& presenceGroup : presenceGroupPair.second)
        {
            // The instance copies of the zone have their own spawn rows, so the primary resolves for those maps too
            uint32 instanceRaidLowMapID = GetInstanceRaidLowMapIDForMap(presenceGroup.MapID);
            uint32 instanceDungeonMapID = GetInstanceDungeonMapIDForMap(presenceGroup.MapID);
            for (auto const& creatureDataPair : sObjectMgr->GetAllCreatureData())
            {
                CreatureData const& creatureData = creatureDataPair.second;
                if (creatureData.mapid != presenceGroup.MapID && (instanceRaidLowMapID == 0 || creatureData.mapid != instanceRaidLowMapID) && (instanceDungeonMapID == 0 || creatureData.mapid != instanceDungeonMapID))
                    continue;
                if (creatureData.id != presenceGroup.PrimaryCreatureTemplateID && creatureData.id2 != presenceGroup.PrimaryCreatureTemplateID && creatureData.id3 != presenceGroup.PrimaryCreatureTemplateID)
                    continue;
                EverQuestCreaturePresenceSpawnPoint spawnPoint;
                spawnPoint.SpawnID = creatureDataPair.first;
                spawnPoint.PositionX = creatureData.posX;
                spawnPoint.PositionY = creatureData.posY;
                presenceGroup.PrimarySpawnPointsByMapID[creatureData.mapid].push_back(spawnPoint);
            }
            if (presenceGroup.PrimarySpawnPointsByMapID.find(presenceGroup.MapID) == presenceGroup.PrimarySpawnPointsByMapID.end())
                LOG_ERROR("module.EverQuest", "EverQuestMod::ResolveCreaturePresenceGroupSpawnPoints found no spawn points for presence group ID {} with primary creature template {} on map {}", presenceGroup.ID, presenceGroup.PrimaryCreatureTemplateID, presenceGroup.MapID);
        }
    }
}

void EverQuestMod::SetPresenceGroupPrimaryRespawnTime(Map* map, const EverQuestCreaturePresenceGroup& presenceGroup, uint32 respawnTimeSec)
{
    auto spawnPointsIter = presenceGroup.PrimarySpawnPointsByMapID.find(map->GetId());
    if (spawnPointsIter == presenceGroup.PrimarySpawnPointsByMapID.end() || spawnPointsIter->second.empty() == true)
        return;
    EverQuestPendingKillSpawnAction action;
    action.ActionType = EQ_KILLSPAWN_ACTION_RESPAWNTARGET;
    for (const EverQuestCreaturePresenceSpawnPoint& spawnPoint : spawnPointsIter->second)
        action.RespawnTargetSpawnIDs.push_back(spawnPoint.SpawnID);
    action.RespawnTimeSec = respawnTimeSec;
    ExecuteKillSpawnAction(map, action);
}

bool EverQuestMod::IsPresenceGroupPrimaryGridLoaded(Map* map, const EverQuestCreaturePresenceGroup& presenceGroup)
{
    auto spawnPointsIter = presenceGroup.PrimarySpawnPointsByMapID.find(map->GetId());
    if (spawnPointsIter == presenceGroup.PrimarySpawnPointsByMapID.end())
        return false;
    for (const EverQuestCreaturePresenceSpawnPoint& spawnPoint : spawnPointsIter->second)
        if (map->IsGridLoaded(spawnPoint.PositionX, spawnPoint.PositionY) == true)
            return true;
    return false;
}

void EverQuestMod::ClearCreaturePresenceGroupStateForMap(Map* map)
{
    if (map == nullptr)
        return;
    uint64 mapInstanceKey = GetMapInstanceKey(map);
    std::lock_guard<std::mutex> lock(CreaturePresenceGroupStateMutex);
    PresenceGroupCheckTimerInMSByMapInstanceKeyThenGroupID.erase(mapInstanceKey);
    SuppressedPresenceGroupIDsByMapInstanceKey.erase(mapInstanceKey);
}

void EverQuestMod::UpdateCreaturePresenceGroups(Map* map, uint32 diff)
{
    // The MapInstanced container of an instanceable map holds no spawns itself, only its child instances do
    if (map->Instanceable() == true && map->GetInstanceId() == 0)
        return;
    auto presenceGroupMapIter = CreaturePresenceGroupsByMapID.find(GetOpenWorldMapIDForMapID(map->GetId()));
    if (presenceGroupMapIter == CreaturePresenceGroupsByMapID.end())
        return;
    uint64 mapInstanceKey = GetMapInstanceKey(map);

    for (const EverQuestCreaturePresenceGroup& presenceGroup : presenceGroupMapIter->second)
    {
        // Each instance of a map updates on its own thread, so the check timers are both per-instance and guarded
        {
            std::lock_guard<std::mutex> lock(CreaturePresenceGroupStateMutex);
            int32& checkTimerInMS = PresenceGroupCheckTimerInMSByMapInstanceKeyThenGroupID[mapInstanceKey][presenceGroup.ID];
            checkTimerInMS -= (int32)diff;
            if (checkTimerInMS > 0)
                continue;
            checkTimerInMS = (int32)presenceGroup.CheckIntervalMS;
        }

        if (IsPresenceGroupPrimaryGridLoaded(map, presenceGroup) == false)
            continue;

        bool primaryIsAlive = HasAliveCreatureWithEntryInMap(map, presenceGroup.PrimaryCreatureTemplateID, nullptr);
        bool standInIsAlive = false;
        if (primaryIsAlive == false)
            for (uint32 otherCreatureTemplateID : presenceGroup.OtherCreatureTemplateIDs)
                if (HasAliveCreatureWithEntryInMap(map, otherCreatureTemplateID, nullptr) == true)
                {
                    standInIsAlive = true;
                    break;
                }

        // The primary is back on its feet, so the group is free to hold it down again on the next swap
        if (primaryIsAlive == true)
        {
            std::lock_guard<std::mutex> lock(CreaturePresenceGroupStateMutex);
            SuppressedPresenceGroupIDsByMapInstanceKey[mapInstanceKey].erase(presenceGroup.ID);
            continue;
        }

        // A stand-in took the primary's place.  Push the primary's spawn point out once, or its own respawn timer would eventually put a second member of the group in the room alongside the stand-in
        if (standInIsAlive == true)
        {
            {
                std::lock_guard<std::mutex> lock(CreaturePresenceGroupStateMutex);
                if (SuppressedPresenceGroupIDsByMapInstanceKey[mapInstanceKey].insert(presenceGroup.ID).second == false)
                    continue;
            }
            SetPresenceGroupPrimaryRespawnTime(map, presenceGroup, EQ_PRESENCE_GROUP_SUPPRESSED_RESPAWN_IN_SEC);
            continue;
        }

        // Nothing in the group is standing, so the spot is empty.  Bring the primary back now rather than leaving the zone short an NPC until whatever respawn timer it happens to be carrying runs out
        {
            std::lock_guard<std::mutex> lock(CreaturePresenceGroupStateMutex);
            SuppressedPresenceGroupIDsByMapInstanceKey[mapInstanceKey].erase(presenceGroup.ID);
        }
        SetPresenceGroupPrimaryRespawnTime(map, presenceGroup, 0);
    }
}

static const uint32 VulakRequiredDragonCreatureTemplateIDs[] =
{
    // Lord Koi'Doken is intentionally skipped
    54930,  // Aaryonar
    54923,  // Vyemm
    54928,  // Feshlak
    54993,  // Kreizenn
    54995,  // Nevederia
    54996,  // Mirenilla
};

// Note: Runs at world startup (OnStartup) since the creature spawn tables aren't loaded before that
void EverQuestMod::ResolveVulakRequiredDragonSpawnPoints()
{
    for (uint32 requiredDragonCreatureTemplateID : VulakRequiredDragonCreatureTemplateIDs)
    {
        bool foundSpawnPoint = false;
        for (auto const& creatureDataPair : sObjectMgr->GetAllCreatureData())
        {
            CreatureData const& creatureData = creatureDataPair.second;
            if (creatureData.id != requiredDragonCreatureTemplateID && creatureData.id2 != requiredDragonCreatureTemplateID && creatureData.id3 != requiredDragonCreatureTemplateID)
                continue;

            // Grouped by map so the open world zone and its raid instance copy each track only their own dragons
            VulakRequiredDragonSpawnIDsByMapID[creatureData.mapid].push_back(creatureDataPair.first);
            foundSpawnPoint = true;
        }
        if (foundSpawnPoint == false)
            LOG_ERROR("module.EverQuest", "EverQuestMod::ResolveVulakRequiredDragonSpawnPoints found no spawn points for required dragon creature template {}, so it will not prevent the Vulak`Aerr unlock", requiredDragonCreatureTemplateID);
    }
}

void EverQuestMod::SetVulakLocked(Creature* creature, bool locked)
{
    creature->SetImmuneToPC(locked);
    creature->SetImmuneToNPC(locked);
    creature->SetReactState(locked == true ? REACT_PASSIVE : REACT_AGGRESSIVE);
}

bool EverQuestMod::AreAllVulakRequiredDragonsDead(Map* map)
{
    auto dragonSpawnIDsIt = VulakRequiredDragonSpawnIDsByMapID.find(map->GetId());
    if (dragonSpawnIDsIt == VulakRequiredDragonSpawnIDsByMapID.end() || dragonSpawnIDsIt->second.empty() == true)
        return false;

    // Spawn points only carry a pending respawn time while the creature is dead
    for (ObjectGuid::LowType dragonSpawnID : dragonSpawnIDsIt->second)
        if (map->GetCreatureRespawnTime(dragonSpawnID) == 0)
            return false;
    return true;
}

void EverQuestMod::UpdateVulakLock(Creature* creature, uint32 diff)
{
    if (creature->GetEntry() != EQ_VULAK_CREATURE_TEMPLATE_ID)
        return;
    EverQuestVulakLockState* state = creature->CustomData.GetDefault<EverQuestVulakLockState>(EQ_CREATURE_CUSTOMDATA_VULAKLOCK);
    if (creature->IsAlive() == false)
    {
        state->WasAlive = false;
        return;
    }

    // Lock on fresh spawns (includes respawn and server boots)
    if (state->WasAlive == false)
    {
        state->WasAlive = true;
        state->Unlocked = false;
        state->RecheckRemainingMS = 0;
        creature->SetControlled(true, UNIT_STATE_ROOT);
        SetVulakLocked(creature, true);
    }

    if (state->RecheckRemainingMS > diff)
    {
        state->RecheckRemainingMS -= diff;
        return;
    }
    state->RecheckRemainingMS = EQ_VULAK_LOCK_RECHECK_MS;

    // Permarooted even while unlocked
    if (creature->HasUnitState(UNIT_STATE_ROOT) == false)
        creature->SetControlled(true, UNIT_STATE_ROOT);

    if (state->Unlocked == false)
    {
        if (AreAllVulakRequiredDragonsDead(creature->GetMap()) == true)
        {
            state->Unlocked = true;
            SetVulakLocked(creature, false);
        }
    }
    else if (creature->IsInCombat() == false && AreAllVulakRequiredDragonsDead(creature->GetMap()) == false)
    {
        state->Unlocked = false;
        SetVulakLocked(creature, true);
    }
}

void EverQuestMod::RemoveVulakLockState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_VULAKLOCK);
}

void EverQuestMod::TrackVisualEquippedItemsForCreatureGUID(Map* map, ObjectGuid creatureGUID, uint32 mainhandItemID, uint32 offhandItemID, bool isDualWielding)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    EverQuestLoadedCreatureEquippedVisualItems& visualItems = VisualEquippedItemsByMapInstanceKeyThenCreatureGUID[GetMapInstanceKey(map)][creatureGUID];
    visualItems.MainhandItemID = mainhandItemID;
    visualItems.OffhandItemID = offhandItemID;
    visualItems.IsDualWielding = isDualWielding;
}

void EverQuestMod::ClearVisualEquippedItemsForCreatureGUID(Map* map, ObjectGuid creatureGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIt = VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.find(GetMapInstanceKey(map));
    if (mapIt == VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.end())
        return;
    mapIt->second.erase(creatureGUID);
    if (mapIt->second.empty())
        VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.erase(mapIt);
}

void EverQuestMod::RemoveVisualEquippedItemForCreatureGUIDIfExists(Map* map, ObjectGuid creatureGUID, uint32 itemTemplateID)
{
    EverQuestLoadedCreatureEquippedVisualItems* visualItems = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto mapIt = VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.find(GetMapInstanceKey(map));
        if (mapIt == VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.end())
            return;
        auto visualItemsIt = mapIt->second.find(creatureGUID);
        if (visualItemsIt == mapIt->second.end())
            return;
        visualItems = &visualItemsIt->second;
    }

    Creature* creature = map->GetCreature(creatureGUID);
    if (!creature)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::RemoveVisualEquippedItemForCreatureGUIDIfExists failure, as creature with GUID could not be found in the map");
        return;
    }

    uint32 npcItemTemplateID = EverQuest->GetNPCEquipItemTemplateIDForItemTemplate(itemTemplateID);

    // Mainhand first, then offhand
    if (visualItems->MainhandItemID == npcItemTemplateID)
    {
        creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0, 0);
        visualItems->MainhandItemID = 0;
    }
    else if (visualItems->OffhandItemID == npcItemTemplateID)
    {
        creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 1, 0);
        visualItems->OffhandItemID = 0;
    }
}

void EverQuestMod::LoadCreatureInstanceData()
{
    CreatureInstancesByCreatureGUID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT CreatureGUID, WanderType, PauseType, MapID, WaypointID, DoesRoam, RoamMinX, RoamMaxX, RoamMinY, RoamMaxY, RoamMinZ, RoamMaxZ, RoamMinDelayInMS, RoamMaxDelayInMS FROM mod_everquest_creature_instance;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestCreatureInstance creatureInstance;
            creatureInstance.CreatureGUID = fields[0].Get<uint32>();
            creatureInstance.WanderType = fields[1].Get<int8>();
            creatureInstance.PauseType = fields[2].Get<int8>();
            creatureInstance.MapID = fields[3].Get<uint32>();
            creatureInstance.WaypointListID = fields[4].Get<uint32>();
            creatureInstance.DoesRoam = fields[5].Get<int8>() == 1 ? true : false;
            creatureInstance.RoamMinX = fields[6].Get<float>();
            creatureInstance.RoamMaxX = fields[7].Get<float>();
            creatureInstance.RoamMinY = fields[8].Get<float>();
            creatureInstance.RoamMaxY = fields[9].Get<float>();
            creatureInstance.RoamMinZ = fields[10].Get<float>();
            creatureInstance.RoamMaxZ = fields[11].Get<float>();
            creatureInstance.RoamMinDelayInMS = fields[12].Get<uint32>();
            creatureInstance.RoamMaxDelayInMS = fields[13].Get<uint32>();
            CreatureInstancesByCreatureGUID[creatureInstance.CreatureGUID] = creatureInstance;
        } while (queryResult->NextRow());
    }
}

const EverQuestCreatureInstance& EverQuestMod::GetCreatureInstanceData(uint32 creatureInstanceGUID)
{
    if (CreatureInstancesByCreatureGUID.find(creatureInstanceGUID) != CreatureInstancesByCreatureGUID.end())
    {
        return CreatureInstancesByCreatureGUID[creatureInstanceGUID];
    }
    else
    {
        static const EverQuestCreatureInstance returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadCreatureWaypointData()
{
    CreatureWaypointsByMapIDAndWaypointID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT MapID, WaypointID, Number, X, Y, Z, PauseInSec, Heading, IsCenterPoint FROM mod_everquest_creature_waypoint ORDER BY MapID, WaypointID, Number;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestCreatureWaypoint creatureWaypoint;
            creatureWaypoint.MapID = fields[0].Get<uint32>();
            creatureWaypoint.WaypointID = fields[1].Get<uint32>();
            creatureWaypoint.Number = fields[2].Get<uint32>();
            creatureWaypoint.X = fields[3].Get<float>();
            creatureWaypoint.Y = fields[4].Get<float>();
            creatureWaypoint.Z = fields[5].Get<float>();
            creatureWaypoint.PauseInSec = fields[6].Get<uint32>();
            creatureWaypoint.Heading = fields[7].Get<float>();
            creatureWaypoint.IsCenterPoint = fields[8].Get<uint8>() != 0;
            CreatureWaypointsByMapIDAndWaypointID[creatureWaypoint.MapID][creatureWaypoint.WaypointID].push_back(creatureWaypoint);
        } while (queryResult->NextRow());
    }
}

const vector<EverQuestCreatureWaypoint>& EverQuestMod::GetWaypoints(uint32 mapID, uint32 waypointListID)
{
    static const vector<EverQuestCreatureWaypoint> returnEmpty;
    auto outerIt = CreatureWaypointsByMapIDAndWaypointID.find(mapID);
    if (outerIt == CreatureWaypointsByMapIDAndWaypointID.end())
        return returnEmpty;
    const unordered_map<uint32, vector<EverQuestCreatureWaypoint>>& innerMap = outerIt->second;
    auto innerIt = innerMap.find(waypointListID);
    if (innerIt == innerMap.end())
        return returnEmpty;

    return innerIt->second;
}

// Instanced maps (like the raid instance zone versions) run one copy of the map per instance ID, so all per-map runtime creature state must be keyed by map AND instance or
// concurrent instances pollute each other (world maps always have an instance ID of 0)
uint64 EverQuestMod::GetMapInstanceKey(Map* map)
{
    return (uint64(map->GetId()) << 32) | uint64(map->GetInstanceId());
}

void EverQuestMod::AddCreatureAsLoaded(Creature* creature)
{
    uint64 mapInstanceKey = GetMapInstanceKey(creature->GetMap());
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID[mapInstanceKey][creature->GetEntry()].push_back(creature);

    // Track by spawn point and spawn group, if this creature has one
    if (creature->GetSpawnId() != 0 && CreatureSpawnPointsByCreatureGUID.find(creature->GetSpawnId()) != CreatureSpawnPointsByCreatureGUID.end())
    {
        const EverQuestCreatureSpawnPoint& creatureSpawnPoint = CreatureSpawnPointsByCreatureGUID[creature->GetSpawnId()];
        AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID[mapInstanceKey][creatureSpawnPoint.SpawnPointID].push_back(creature);
        AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID[mapInstanceKey][creatureSpawnPoint.SpawnGroupID].push_back(creature);
    }
}

void EverQuestMod::RemoveCreatureAsLoaded(Creature* creature)
{
    uint64 mapInstanceKey = GetMapInstanceKey(creature->GetMap());
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto entryMapIt = AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.find(mapInstanceKey);
    if (entryMapIt != AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.end())
    {
        unordered_map<int, vector<Creature*>>& innerMap = entryMapIt->second;

        // The entry can change while the creature is tracked (Creature::UpdateEntry), so if it's not under its
        // current entry then scan the other buckets, otherwise a dangling pointer is left behind
        auto bucketIt = innerMap.find((int)creature->GetEntry());
        if (bucketIt == innerMap.end() || find(bucketIt->second.begin(), bucketIt->second.end(), creature) == bucketIt->second.end())
        {
            bucketIt = innerMap.end();
            for (auto candidateIt = innerMap.begin(); candidateIt != innerMap.end(); ++candidateIt)
            {
                if (find(candidateIt->second.begin(), candidateIt->second.end(), creature) != candidateIt->second.end())
                {
                    bucketIt = candidateIt;
                    break;
                }
            }
        }

        if (bucketIt != innerMap.end())
        {
            vector<Creature*>& creatureVector = bucketIt->second;
            creatureVector.erase(find(creatureVector.begin(), creatureVector.end(), creature));
            if (creatureVector.empty())
            {
                innerMap.erase(bucketIt);
                if (innerMap.empty())
                    AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.erase(entryMapIt);
            }
        }
    }

    // Remove from the spawn point and spawn group trackers, if this creature has one
    if (creature->GetSpawnId() != 0 && CreatureSpawnPointsByCreatureGUID.find(creature->GetSpawnId()) != CreatureSpawnPointsByCreatureGUID.end())
    {
        const EverQuestCreatureSpawnPoint& creatureSpawnPoint = CreatureSpawnPointsByCreatureGUID[creature->GetSpawnId()];
        if (AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.find(mapInstanceKey) != AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.end())
        {
            unordered_map<uint32, vector<Creature*>>& spawnPointMap = AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID[mapInstanceKey];
            if (spawnPointMap.find(creatureSpawnPoint.SpawnPointID) != spawnPointMap.end())
            {
                vector<Creature*>& spawnPointCreatureVector = spawnPointMap[creatureSpawnPoint.SpawnPointID];
                vector<Creature*>::iterator spawnPointIt = find(spawnPointCreatureVector.begin(), spawnPointCreatureVector.end(), creature);
                if (spawnPointIt != spawnPointCreatureVector.end())
                {
                    spawnPointCreatureVector.erase(spawnPointIt);
                    if (spawnPointCreatureVector.empty())
                    {
                        spawnPointMap.erase(creatureSpawnPoint.SpawnPointID);
                        if (spawnPointMap.empty())
                            AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.erase(mapInstanceKey);
                    }
                }
            }
        }
        if (AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.find(mapInstanceKey) != AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.end())
        {
            unordered_map<uint32, vector<Creature*>>& spawnGroupMap = AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID[mapInstanceKey];
            if (spawnGroupMap.find(creatureSpawnPoint.SpawnGroupID) != spawnGroupMap.end())
            {
                vector<Creature*>& spawnGroupCreatureVector = spawnGroupMap[creatureSpawnPoint.SpawnGroupID];
                vector<Creature*>::iterator spawnGroupIt = find(spawnGroupCreatureVector.begin(), spawnGroupCreatureVector.end(), creature);
                if (spawnGroupIt != spawnGroupCreatureVector.end())
                {
                    spawnGroupCreatureVector.erase(spawnGroupIt);
                    if (spawnGroupCreatureVector.empty())
                    {
                        spawnGroupMap.erase(creatureSpawnPoint.SpawnGroupID);
                        if (spawnGroupMap.empty())
                            AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.erase(mapInstanceKey);
                    }
                }
            }
        }
    }

    auto preloadedMapIt = PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.find(mapInstanceKey);
    if (preloadedMapIt != PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.end())
    {
        preloadedMapIt->second.erase(creature->GetGUID());
        if (preloadedMapIt->second.empty())
            PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.erase(preloadedMapIt);
    }
    auto countsMapIt = PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.find(mapInstanceKey);
    if (countsMapIt != PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.end())
    {
        countsMapIt->second.erase(creature->GetGUID());
        if (countsMapIt->second.empty())
            PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.erase(countsMapIt);
    }
    auto visualMapIt = VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.find(mapInstanceKey);
    if (visualMapIt != VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.end())
    {
        visualMapIt->second.erase(creature->GetGUID());
        if (visualMapIt->second.empty())
            VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.erase(visualMapIt);
    }
}

vector<Creature*> EverQuestMod::GetLoadedCreaturesWithEntryID(Map* map, uint32 entryID)
{
    uint64 mapInstanceKey = GetMapInstanceKey(map);
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto entryMapIt = AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.find(mapInstanceKey);
    if (entryMapIt == AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.end())
        return vector<Creature*>();
    auto bucketIt = entryMapIt->second.find(entryID);
    if (bucketIt == entryMapIt->second.end())
        return vector<Creature*>();
    return bucketIt->second;
}

void EverQuestMod::ClearPerMapRuntimeStateForMap(Map* map)
{
    if (map == nullptr)
        return;
    uint64 mapInstanceKey = GetMapInstanceKey(map);

    {
        std::lock_guard<std::mutex> lock(PendingKillSpawnActionsMutex);
        PendingKillSpawnActionsByMapInstanceKey.erase(mapInstanceKey);
        TriggeredQuestKillSpawnsByMapInstanceKey.erase(mapInstanceKey);
    }

    {
        std::lock_guard<std::mutex> lock(PendingArrivalActionsMutex);
        auto watcherIter = PendingArrivalActionsByMapInstanceKey.find(mapInstanceKey);
        if (watcherIter != PendingArrivalActionsByMapInstanceKey.end())
        {
            // The walkers themselves are gone with the map, so their entries in the shared walk set have to go too
            for (const EverQuestPendingArrivalAction& watcher : watcherIter->second)
                ReactionWalkCreatureKeys.erase(std::make_pair(mapInstanceKey, watcher.MoverGUID));
            PendingArrivalActionsByMapInstanceKey.erase(watcherIter);
            ReactionWalkCreatureCount.store((uint32)ReactionWalkCreatureKeys.size());
        }
    }

    {
        std::lock_guard<std::mutex> lock(CycleSpawnCheckTimerMutex);
        CycleSpawnCheckTimerInMSByMapInstanceKey.erase(mapInstanceKey);
    }

    // Map::UnloadAll removes every creature ahead of this, and OnCreatureRemoveWorld clears these per creature, so anything still here means a creature left the map without the hook firing
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        size_t strandedCreatureCount = 0;
        auto entryMapIt = AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.find(mapInstanceKey);
        if (entryMapIt != AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.end())
        {
            for (const auto& bucket : entryMapIt->second)
                strandedCreatureCount += bucket.second.size();
            AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID.erase(entryMapIt);
        }
        AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID.erase(mapInstanceKey);
        AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID.erase(mapInstanceKey);
        PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.erase(mapInstanceKey);
        PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.erase(mapInstanceKey);
        VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.erase(mapInstanceKey);
        CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.erase(mapInstanceKey);
        EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.erase(mapInstanceKey);
        EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.erase(mapInstanceKey);
        if (strandedCreatureCount > 0)
            LOG_ERROR("module.EverQuest", "EverQuestMod::ClearPerMapRuntimeStateForMap dropped {} creature(s) still tracked on map {} instance {} at destruction, which means OnCreatureRemoveWorld did not fire for them", strandedCreatureCount, map->GetId(), map->GetInstanceId());
    }
}

void EverQuestMod::SpawnCreature(uint32 entryID, Map* map, float x, float y, float z, float orientation, bool enforceUniqueSpawn)
{
    if (map == nullptr)
        return;
    if (!sObjectMgr->GetCreatureTemplate(entryID))
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::SpawnCreature failure, as creature with entryID of {} did not exist in creature templates", entryID);
        return;
    }

    // Quest and gossip reactions can name creatures that don't belong in the instanced copy of the zone they were triggered in
    if (IsCreatureBlockedFromInstanceMap(entryID, map) == true)
        return;

    EverQuestPendingReactionSpawn pendingSpawn;
    pendingSpawn.CreatureTemplateID = entryID;
    pendingSpawn.MapID = map->GetId();
    pendingSpawn.InstanceID = map->GetInstanceId();
    pendingSpawn.PositionX = x;
    pendingSpawn.PositionY = y;
    pendingSpawn.PositionZ = z;
    pendingSpawn.Orientation = orientation;
    pendingSpawn.EnforceUniqueSpawn = enforceUniqueSpawn;

    std::lock_guard<std::mutex> lock(ReactionSpawnedCreaturesMutex);
    ReactionSpawnsPendingCreation.push_back(pendingSpawn);
}

// Only ever called from the world update, where every map thread has been waited on
void EverQuestMod::ExecutePendingReactionSpawn(const EverQuestPendingReactionSpawn& pendingSpawn)
{
    // The map can be gone by now (an instance torn down between the trigger and this update)
    Map* map = sMapMgr->FindMap(pendingSpawn.MapID, pendingSpawn.InstanceID);
    if (map == nullptr)
        return;

    uint32 entryID = pendingSpawn.CreatureTemplateID;
    float x = pendingSpawn.PositionX;
    float y = pendingSpawn.PositionY;
    float z = pendingSpawn.PositionZ;
    float orientation = pendingSpawn.Orientation;

    // Cancel out if it should be a unique spawn and a live copy is already up.  A corpse or a despawned placeholder
    // counts as the creature not being up, matching EQ's unique_spawn, so a stale body never blocks the event
    if (pendingSpawn.EnforceUniqueSpawn == true && HasAliveCreatureWithEntryInMap(map, entryID, nullptr) == true)
        return;

    Creature* creature = new Creature();
    if (!creature->Create(map->GenerateLowGuid<HighGuid::Unit>(), map, PHASEMASK_NORMAL, entryID, 0, x, y, z, orientation)) // Players are always in phase 1
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::ExecutePendingReactionSpawn failure, error calling creature->Create with entryID of {}", entryID);
        delete creature;
        return;
    }

    creature->SaveToDB(map->GetId(), (1 << map->GetSpawnMode()), PHASEMASK_NORMAL);
    ObjectGuid::LowType spawnId = creature->GetSpawnId();

    // Taken from .npc add in AzerothCore core: "To call _LoadGoods(); _LoadQuests(); CreateTrainerSpells(), current "creature" variable is deleted
    // and created fresh new, otherwise old values might trigger asserts or cause undefined behavior"
    creature->CleanupsBeforeDelete();
    delete creature;
    creature = new Creature();
    if (!creature->LoadCreatureFromDB(spawnId, map, true, true))
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::ExecutePendingReactionSpawn failure, as creature with entryID of {} could not be loaded from the database", entryID);
        delete creature;
        return;
    }
    // The grid registration is shared by every copy of a map, so on an instanced map it would put this creature into any other copy that loads while it lives.  An instance loads all of its
    // grids when it is created and never unloads one on its own, so the creature needs no registration there to survive
    if (map->Instanceable() == false)
        sObjectMgr->AddCreatureToGrid(spawnId, sObjectMgr->GetCreatureData(spawnId));

    // Remove only the database rows so the spawn doesn't persist across restarts.
    WorldDatabase.Execute("DELETE FROM `creature_addon` WHERE `guid` = {}", spawnId);
    WorldDatabase.Execute("DELETE FROM `creature` WHERE `guid` = {}", spawnId);

    // In EverQuest a scripted spawn has no spawn point behind it, so it is gone for good once it dies or depops.
    TrackReactionSpawnedCreature(creature);
    TrackEventSpawnLifetime(creature);
}

void EverQuestMod::ProcessPendingReactionSpawnCreations()
{
    vector<EverQuestPendingReactionSpawn> spawnsToCreate;
    {
        std::lock_guard<std::mutex> lock(ReactionSpawnedCreaturesMutex);
        if (ReactionSpawnsPendingCreation.empty() == true)
            return;
        spawnsToCreate.swap(ReactionSpawnsPendingCreation);
    }

    // Creating reaches back into the shared trackers, so none of it runs while holding the lock
    for (const EverQuestPendingReactionSpawn& pendingSpawn : spawnsToCreate)
        ExecutePendingReactionSpawn(pendingSpawn);
}

void EverQuestMod::TrackReactionSpawnedCreature(Creature* creature)
{
    if (creature == nullptr || creature->GetSpawnId() == 0)
        return;
    std::lock_guard<std::mutex> lock(ReactionSpawnedCreaturesMutex);
    ReactionSpawnedCreatureSpawnIDsByMapInstanceKey[GetMapInstanceKey(creature->GetMap())].push_back(creature->GetSpawnId());
    RefreshReactionSpawnedCreatureCount();
}

void EverQuestMod::RefreshReactionSpawnedCreatureCount()
{
    uint32 trackedCount = 0;
    for (auto& spawnIDsByMapInstanceKey : ReactionSpawnedCreatureSpawnIDsByMapInstanceKey)
        trackedCount += (uint32)spawnIDsByMapInstanceKey.second.size();
    ReactionSpawnedCreatureCount.store(trackedCount);
}

void EverQuestMod::RetireReactionSpawnedCreature(Map* map, ObjectGuid::LowType spawnID)
{
    // The respawn queue belongs to this map and this runs on the map's own thread, so it can be cleared right here
    if (map != nullptr)
        map->RemoveCreatureRespawnTime(spawnID);

    // The grid registration is shared state that every map thread reads while loading grids, so dropping it waits for the world update instead
    std::lock_guard<std::mutex> lock(ReactionSpawnedCreaturesMutex);
    ReactionSpawnedCreatureSpawnIDsPendingGridRemoval.push_back(spawnID);
}

void EverQuestMod::ProcessPendingReactionSpawnGridRemovals()
{
    vector<ObjectGuid::LowType> spawnIDsToRemove;
    {
        std::lock_guard<std::mutex> lock(ReactionSpawnedCreaturesMutex);
        if (ReactionSpawnedCreatureSpawnIDsPendingGridRemoval.empty() == true)
            return;
        spawnIDsToRemove.swap(ReactionSpawnedCreatureSpawnIDsPendingGridRemoval);
    }

    for (ObjectGuid::LowType spawnID : spawnIDsToRemove)
    {
        CreatureData const* creatureData = sObjectMgr->GetCreatureData(spawnID);
        if (creatureData != nullptr)
            sObjectMgr->RemoveCreatureFromGrid(spawnID, creatureData);
    }
}

void EverQuestMod::UpdateReactionSpawnedCreatures(Map* map)
{
    // This runs on every map tick, so the common case of nothing reaction-spawned must not take the lock at all
    if (ReactionSpawnedCreatureCount.load() == 0)
        return;
    if (map == nullptr)
        return;
    uint64 mapInstanceKey = GetMapInstanceKey(map);

    vector<ObjectGuid::LowType> spawnIDsToRetire;
    vector<Creature*> creaturesToRemoveFromWorld;
    {
        std::lock_guard<std::mutex> lock(ReactionSpawnedCreaturesMutex);
        auto trackedIter = ReactionSpawnedCreatureSpawnIDsByMapInstanceKey.find(mapInstanceKey);
        if (trackedIter == ReactionSpawnedCreatureSpawnIDsByMapInstanceKey.end())
            return;

        vector<ObjectGuid::LowType> stillSpawnedIDs;
        for (ObjectGuid::LowType spawnID : trackedIter->second)
        {
            // A spawn point can briefly hold more than one creature, a fresh one standing next to its own corpse, so the whole range decides whether the spot is still occupied rather than the first entry
            bool isStillStanding = false;
            vector<Creature*> deadCreatures;
            auto creatureBySpawnIDBounds = map->GetCreatureBySpawnIdStore().equal_range(spawnID);
            for (auto creatureIter = creatureBySpawnIDBounds.first; creatureIter != creatureBySpawnIDBounds.second; ++creatureIter)
            {
                Creature* spawnedCreature = creatureIter->second;

                // Still up, or a corpse that players may not have finished looting, so leave it be
                if (spawnedCreature->IsAlive() == true || spawnedCreature->getDeathState() == DeathState::Corpse)
                {
                    isStillStanding = true;
                    break;
                }
                deadCreatures.push_back(spawnedCreature);
            }
            if (isStillStanding == true)
            {
                stillSpawnedIDs.push_back(spawnID);
                continue;
            }
            for (Creature* deadCreature : deadCreatures)
                creaturesToRemoveFromWorld.push_back(deadCreature);
            spawnIDsToRetire.push_back(spawnID);
        }
        if (stillSpawnedIDs.empty() == true)
            ReactionSpawnedCreatureSpawnIDsByMapInstanceKey.erase(trackedIter);
        else
            trackedIter->second = stillSpawnedIDs;
        RefreshReactionSpawnedCreatureCount();
    }

    // Both of these reach back into the map and the shared queue, so neither runs while holding the lock
    for (Creature* creatureToRemove : creaturesToRemoveFromWorld)
        creatureToRemove->AddObjectToRemoveList();
    for (ObjectGuid::LowType spawnID : spawnIDsToRetire)
        RetireReactionSpawnedCreature(map, spawnID);
}

void EverQuestMod::ClearReactionSpawnedCreaturesForMap(Map* map)
{
    // A map going away takes its creatures with it, so every spawn still tracked on it can be retired right now. Skipping this would leave grid registrations behind that spawn the creature into the next copy of the map
    if (ReactionSpawnedCreatureCount.load() == 0)
        return;
    if (map == nullptr)
        return;
    uint64 mapInstanceKey = GetMapInstanceKey(map);

    vector<ObjectGuid::LowType> spawnIDsToRetire;
    {
        std::lock_guard<std::mutex> lock(ReactionSpawnedCreaturesMutex);
        auto trackedIter = ReactionSpawnedCreatureSpawnIDsByMapInstanceKey.find(mapInstanceKey);
        if (trackedIter == ReactionSpawnedCreatureSpawnIDsByMapInstanceKey.end())
            return;
        spawnIDsToRetire.swap(trackedIter->second);
        ReactionSpawnedCreatureSpawnIDsByMapInstanceKey.erase(trackedIter);
        RefreshReactionSpawnedCreatureCount();
    }

    for (ObjectGuid::LowType spawnID : spawnIDsToRetire)
        RetireReactionSpawnedCreature(map, spawnID);
}

void EverQuestMod::TrackEventSpawnLifetime(Creature* creature)
{
    // A backstop for event spawns with no despawn rule of their own, so they can't stand around forever.  Creatures that already carry their own despawn timer keep it instead
    if (creature == nullptr || ConfigEventSpawnMaxLifetimeInSeconds == 0)
        return;
    uint64 selfDespawnOocTimerKey = (static_cast<uint64>(GetOpenWorldMapIDForMapID(creature->GetMap()->GetId())) << 32) | creature->GetEntry();
    if (SelfDespawnOocTimerKeys.find(selfDespawnOocTimerKey) != SelfDespawnOocTimerKeys.end())
        return;

    // A spawn that stands in for a real spawn point (its row is marked persistent) is brought back by its own rows when it dies, so timing it out would leave the spot empty for good
    if (PersistentEventSpawnKeys.find(selfDespawnOocTimerKey) != PersistentEventSpawnKeys.end())
        return;

    EverQuestEventSpawnLifetime lifetime;
    lifetime.CreatureGUID = creature->GetGUID();
    lifetime.DespawnAtGameTimeMS = static_cast<uint64>(GameTime::GetGameTimeMS().count()) + static_cast<uint64>(ConfigEventSpawnMaxLifetimeInSeconds) * 1000;
    std::lock_guard<std::mutex> lock(EventSpawnLifetimesMutex);
    EventSpawnLifetimesByMapInstanceKey[GetMapInstanceKey(creature->GetMap())].push_back(lifetime);
    RefreshEventSpawnLifetimeCount();
}

void EverQuestMod::RefreshEventSpawnLifetimeCount()
{
    uint32 trackedCount = 0;
    for (auto& lifetimesByMapInstanceKey : EventSpawnLifetimesByMapInstanceKey)
        trackedCount += (uint32)lifetimesByMapInstanceKey.second.size();
    EventSpawnLifetimeCount.store(trackedCount);
}

void EverQuestMod::UpdateEventSpawnLifetimes(Map* map)
{
    // This runs on every map tick, so the common case of nothing event-spawned must not take the lock at all
    if (EventSpawnLifetimeCount.load() == 0)
        return;
    if (map == nullptr)
        return;
    uint64 nowMS = static_cast<uint64>(GameTime::GetGameTimeMS().count());

    vector<ObjectGuid> expiredCreatureGUIDs;
    {
        std::lock_guard<std::mutex> lock(EventSpawnLifetimesMutex);
        auto trackedIter = EventSpawnLifetimesByMapInstanceKey.find(GetMapInstanceKey(map));
        if (trackedIter == EventSpawnLifetimesByMapInstanceKey.end())
            return;
        vector<EverQuestEventSpawnLifetime>& lifetimes = trackedIter->second;
        for (size_t i = lifetimes.size(); i > 0; --i)
        {
            if (lifetimes[i - 1].DespawnAtGameTimeMS > nowMS)
                continue;
            expiredCreatureGUIDs.push_back(lifetimes[i - 1].CreatureGUID);
            lifetimes.erase(lifetimes.begin() + (i - 1));
        }
        if (expiredCreatureGUIDs.empty() == true)
            return;
        if (lifetimes.empty() == true)
            EventSpawnLifetimesByMapInstanceKey.erase(trackedIter);
        RefreshEventSpawnLifetimeCount();
    }

    // Despawning reaches back into hooks and the other spawn trackers, so none of it runs while holding the lock
    vector<ObjectGuid> stillBusyCreatureGUIDs;
    for (const ObjectGuid& creatureGUID : expiredCreatureGUIDs)
    {
        // Already gone, dead, or a corpse, which the death and corpse handling of each spawn path takes care of
        Creature* creature = map->GetCreature(creatureGUID);
        if (creature == nullptr || creature->IsInWorld() == false || creature->IsAlive() == false)
            continue;

        // The backstop may have been switched off by a config reload since this creature spawned
        if (ConfigEventSpawnMaxLifetimeInSeconds == 0)
            continue;

        // Never pull a creature out from under a fight or away from whoever charmed it, so try again shortly
        if (creature->IsInCombat() == true || creature->IsCharmed() == true)
        {
            stillBusyCreatureGUIDs.push_back(creatureGUID);
            continue;
        }

        LOG_INFO("module.EverQuest", "EverQuestMod::UpdateEventSpawnLifetimes despawned event spawned creature {} on map {} instance {} after reaching the {} second lifetime limit, as it has no despawn rule of its own", creature->GetEntry(), map->GetId(), map->GetInstanceId(), ConfigEventSpawnMaxLifetimeInSeconds);
        DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONDESPAWN, nullptr);
        creature->DespawnOrUnsummon();
    }

    if (stillBusyCreatureGUIDs.empty() == true)
        return;
    std::lock_guard<std::mutex> lock(EventSpawnLifetimesMutex);
    vector<EverQuestEventSpawnLifetime>& lifetimes = EventSpawnLifetimesByMapInstanceKey[GetMapInstanceKey(map)];
    for (const ObjectGuid& creatureGUID : stillBusyCreatureGUIDs)
    {
        EverQuestEventSpawnLifetime lifetime;
        lifetime.CreatureGUID = creatureGUID;
        lifetime.DespawnAtGameTimeMS = nowMS + EQ_EVENT_SPAWN_LIFETIME_RECHECK_MS;
        lifetimes.push_back(lifetime);
    }
    RefreshEventSpawnLifetimeCount();
}

void EverQuestMod::ClearEventSpawnLifetimesForMap(Map* map)
{
    if (EventSpawnLifetimeCount.load() == 0)
        return;
    if (map == nullptr)
        return;
    std::lock_guard<std::mutex> lock(EventSpawnLifetimesMutex);
    EventSpawnLifetimesByMapInstanceKey.erase(GetMapInstanceKey(map));
    RefreshEventSpawnLifetimeCount();
}

void EverQuestMod::DespawnCreature(uint32 entryID, Map* map)
{
    vector<Creature*> loadedCreatures = GetLoadedCreaturesWithEntryID(map, entryID);
    for (Creature* creature : loadedCreatures)
        if (creature != nullptr)
        {
            DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONDESPAWN, nullptr);
            creature->DespawnOrUnsummon(0ms);
        }
}

void EverQuestMod::MakeCreatureAttackPlayer(uint32 entryID, Map* map, Player* player)
{
    // Unit::Attack writes into the victim's attacker list, so the player has to belong to the same map as the creatures.
    // Attacking across maps would be writing to another map thread's objects, and means nothing in game anyway
    if (map == nullptr || player == nullptr || player->FindMap() != map)
        return;

    vector<Creature*> loadedCreatures = GetLoadedCreaturesWithEntryID(map, entryID);
    for (Creature* creature : loadedCreatures)
        if (creature != nullptr)
        {
            creature->SetFaction(2300); // Make Kill-on-sight
            //creature->SetReputationRewardDisabled(true); // Prevent rep hits for mobs that go good -> bad
            creature->SetReactState(REACT_AGGRESSIVE);
            creature->SetTarget(player->GetGUID());
            creature->Attack(player, true); // Should this be false when there is magic/ranged involved?
        }
}

void EverQuestMod::MakeCreaturesAssaultCreature(uint32 entryID, Map* map, Creature* victim)
{
    if (map == nullptr || victim == nullptr || victim->IsAlive() == false)
        return;

    vector<Creature*> loadedCreatures = GetLoadedCreaturesWithEntryID(map, entryID);
    uint32 sentCount = 0;
    for (Creature* attacker : loadedCreatures)
    {
        if (attacker == nullptr || attacker == victim || attacker->IsAlive() == false)
            continue;

        // An attacker already on top of the victim just swings.  Anything further off marches the whole way there first, since the EQ spawn points for these ambushes sit well away from the npc being hunted
        if (attacker->GetExactDist(victim) <= EQ_ASSAULT_ENGAGE_DISTANCE)
        {
            EngageScriptedAssault(attacker, victim);
            sentCount++;
            continue;
        }

        EverQuestPendingKillSpawnAction arrivalAction;
        arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_ASSAULTARRIVE;
        arrivalAction.AssaultTargetGUID = victim->GetGUID();
        vector<EverQuestPendingKillSpawnAction> actionsOnArrival;
        actionsOnArrival.push_back(arrivalAction);
        if (StartReactionWalk(attacker, victim->GetPositionX(), victim->GetPositionY(), victim->GetPositionZ(), 0, false, true, actionsOnArrival, true) == true)
            sentCount++;
        else
            LOG_ERROR("module.EverQuest", "EverQuestMod::MakeCreaturesAssaultCreature could not send creature {} on its march to creature {}", attacker->GetEntry(), victim->GetEntry());
    }
    if (sentCount == 0)
        LOG_ERROR("module.EverQuest", "EverQuestMod::MakeCreaturesAssaultCreature found no living creature with template {} on map {} to send at creature {}, so nothing was ordered to attack it", entryID, map->GetId(), victim->GetEntry());
    else
        LOG_INFO("module.EverQuest", "EverQuestMod::MakeCreaturesAssaultCreature sent {} creature(s) of template {} at creature {}", sentCount, entryID, victim->GetEntry());
}

void EverQuestMod::EngageScriptedAssault(Creature* attacker, Creature* victim)
{
    if (attacker == nullptr || victim == nullptr)
        return;
    if (attacker->IsAlive() == false || victim->IsAlive() == false)
        return;
    if (attacker->GetMap() != victim->GetMap())
        return;

    // Quest npcs sit on a neutral faction that nothing in the world is hostile to, so the core refuses the attack outright.  The assailant faction exists only for this, and names those neutral factions as its enemies
    if (attacker->IsHostileTo(victim) == false)
    {
        if (sFactionTemplateStore.LookupEntry(EQ_FACTION_TEMPLATE_SCRIPTED_ASSAILANT) == nullptr)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::EngageScriptedAssault cannot send creature {} at creature {}, as faction template {} is missing from FactionTemplate.dbc", attacker->GetEntry(), victim->GetEntry(), EQ_FACTION_TEMPLATE_SCRIPTED_ASSAILANT);
            return;
        }
        attacker->SetFaction(EQ_FACTION_TEMPLATE_SCRIPTED_ASSAILANT);
    }
    attacker->SetReactState(REACT_AGGRESSIVE);
    attacker->SetTarget(victim->GetGUID());

    // One point of hate, like the EQ script, so a player who steps in front of the attacker pulls it off the victim
    attacker->SetInCombatWith(victim);
    attacker->AddThreat(victim, 1.0f);
    if (attacker->IsAIEnabled == true && attacker->AI() != nullptr)
        attacker->AI()->AttackStart(victim);
    else
        attacker->Attack(victim, true);

    // Hostility is the one thing that can silently fail here, and without it the attacker stands next to the victim doing nothing
    if (attacker->IsHostileTo(victim) == false)
        LOG_ERROR("module.EverQuest", "EverQuestMod::EngageScriptedAssault creature {} is still not hostile to creature {} on faction template {}, so it cannot fight it.  The victim's faction needs an enemy slot on the scripted assailant faction", attacker->GetEntry(), victim->GetEntry(), attacker->GetFaction());
    else
        LOG_INFO("module.EverQuest", "EverQuestMod::EngageScriptedAssault creature {} engaged creature {}", attacker->GetEntry(), victim->GetEntry());
}
