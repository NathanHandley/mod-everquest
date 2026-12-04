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

// Instances: raid reset times, the low raid and dungeon instances of a zone, entering them by zone line or teleport, eviction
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

static uint32 GetInstanceResetPeriodInSec(uint32 resetTimeInSec)
{
    // Same calculation InstanceSaveMgr::LoadResetTimes uses, so a period here always matches the core's
    uint32 resetPeriodInSec = uint32(((resetTimeInSec * sWorld->getRate(RATE_INSTANCE_RESET_TIME)) / DAY) * DAY);
    if (resetPeriodInSec < uint32(DAY))
        resetPeriodInSec = uint32(DAY);
    return resetPeriodInSec;
}

void EverQuestMod::AlignRaidInstanceResetTimes()
{
    // The core runs a separate reset cycle for every raid map, anchored to whichever day that map's instance_reset row was first created
    // This will align them to ZG or MC depending on the lock duration
    if (InstanceRaidLowMapIDs.empty())
        return;

    string mapDifficultyFilePath = sWorld->GetDataPath() + "dbc/MapDifficulty.dbc";
    DBCFileLoader mapDifficultyFile;
    if (mapDifficultyFile.Load(mapDifficultyFilePath.c_str(), MapDifficultyEntryfmt) == false || mapDifficultyFile.GetCols() != sizeof(MapDifficultyEntryfmt) - 1)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod could not read {}, so raid instance reset times were not aligned", mapDifficultyFilePath);
        return;
    }

    struct EverQuestRaidMapDifficulty
    {
        uint32 MapID;
        uint32 Difficulty;
        uint32 ResetPeriodInSec;
    };
    vector<EverQuestRaidMapDifficulty> raidMapDifficulties;
    unordered_map<uint32, uint32> referenceMapIDByResetPeriodInSec;
    for (uint32 i = 0; i < mapDifficultyFile.GetNumRows(); ++i)
    {
        // Field positions from MapDifficultyEntry in DBCStructure.h
        DBCFileLoader::Record record = mapDifficultyFile.getRecord(i);
        uint32 mapID = record.getUInt(1);
        uint32 difficulty = record.getUInt(2);
        uint32 resetTimeInSec = record.getUInt(20);
        if (resetTimeInSec == 0)
            continue;
        uint32 resetPeriodInSec = GetInstanceResetPeriodInSec(resetTimeInSec);
        if (difficulty == 0 && (mapID == EQ_RAID_RESET_REFERENCE_MAP_ID_3_DAY || mapID == EQ_RAID_RESET_REFERENCE_MAP_ID_7_DAY))
            referenceMapIDByResetPeriodInSec[resetPeriodInSec] = mapID;
        if (InstanceRaidLowMapIDs.find(mapID) != InstanceRaidLowMapIDs.end())
            raidMapDifficulties.push_back({ mapID, difficulty, resetPeriodInSec });
    }

    unordered_map<uint64, uint32> resetTimeByMapDifficultyKey;
    QueryResult queryResult = CharacterDatabase.Query("SELECT mapid, difficulty, resettime FROM instance_reset");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint64 mapDifficultyKey = (uint64(fields[0].Get<uint16>()) << 32) | fields[1].Get<uint8>();
            resetTimeByMapDifficultyKey[mapDifficultyKey] = fields[2].Get<uint32>();
        } while (queryResult->NextRow());
    }

    // A reference raid with no row yet gets the same first reset time the core would give it, written now so the EQ raids line up on this startup too.
    // Every write here is direct rather than queued, since the core reads this table later in this same startup
    time_t now = GameTime::GetGameTime().count();
    time_t today = (now / DAY) * DAY;
    uint32 resetHourOffsetInSec = sWorld->getIntConfig(CONFIG_INSTANCE_RESET_TIME_HOUR) * HOUR;
    unordered_map<uint32, uint32> referenceResetTimeByResetPeriodInSec;
    for (unordered_map<uint32, uint32>::const_iterator referenceItr = referenceMapIDByResetPeriodInSec.begin(); referenceItr != referenceMapIDByResetPeriodInSec.end(); ++referenceItr)
    {
        uint32 resetPeriodInSec = referenceItr->first;
        uint32 referenceMapID = referenceItr->second;
        uint32 referenceResetTime = 0;
        unordered_map<uint64, uint32>::const_iterator currentItr = resetTimeByMapDifficultyKey.find(uint64(referenceMapID) << 32);
        if (currentItr != resetTimeByMapDifficultyKey.end())
            referenceResetTime = currentItr->second;
        else
        {
            referenceResetTime = uint32(today + resetPeriodInSec + resetHourOffsetInSec);
            CharacterDatabase.DirectExecute("INSERT INTO instance_reset (mapid, difficulty, resettime) VALUES ({}, 0, {})", referenceMapID, referenceResetTime);
        }
        referenceResetTimeByResetPeriodInSec[resetPeriodInSec] = referenceResetTime;
    }

    for (const EverQuestRaidMapDifficulty& raidMapDifficulty : raidMapDifficulties)
    {
        if (raidMapDifficulty.ResetPeriodInSec <= uint32(DAY))
            continue;

        unordered_map<uint32, uint32>::const_iterator referenceItr = referenceResetTimeByResetPeriodInSec.find(raidMapDifficulty.ResetPeriodInSec);
        if (referenceItr == referenceResetTimeByResetPeriodInSec.end())
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod raid instance map {} difficulty {} has a reset period of {} seconds, which no reference raid shares, so its reset time was not aligned", raidMapDifficulty.MapID, raidMapDifficulty.Difficulty, raidMapDifficulty.ResetPeriodInSec);
            continue;
        }
        uint32 alignedResetTime = referenceItr->second;

        uint64 mapDifficultyKey = (uint64(raidMapDifficulty.MapID) << 32) | raidMapDifficulty.Difficulty;
        uint32 previousResetTime = 0;
        unordered_map<uint64, uint32>::const_iterator currentItr = resetTimeByMapDifficultyKey.find(mapDifficultyKey);
        if (currentItr != resetTimeByMapDifficultyKey.end())
        {
            previousResetTime = currentItr->second;
            if (previousResetTime == alignedResetTime)
                continue;
        }

        CharacterDatabase.DirectExecute("INSERT INTO instance_reset (mapid, difficulty, resettime) VALUES ({}, {}, {}) ON DUPLICATE KEY UPDATE resettime = {}", raidMapDifficulty.MapID, raidMapDifficulty.Difficulty, alignedResetTime, alignedResetTime);

        // Existing lockouts keep their own copy of the reset time, which is what the raid info window counts down and what the core's startup cleanup expires them by
        CharacterDatabase.DirectExecute("UPDATE instance SET resettime = {} WHERE map = {} AND difficulty = {} AND resettime > 0", alignedResetTime, raidMapDifficulty.MapID, raidMapDifficulty.Difficulty);

        LOG_INFO("module.EverQuest", "EverQuestMod aligned the reset time of raid instance map {} difficulty {} with its reference raid ({} -> {})", raidMapDifficulty.MapID, raidMapDifficulty.Difficulty, previousResetTime, alignedResetTime);
    }
}

uint32 EverQuestMod::GetInstanceRaidLowMapIDForMap(uint32 mapID)
{
    auto zoneIt = ZoneByMapID.find(mapID);
    if (zoneIt == ZoneByMapID.end())
        return 0;
    return zoneIt->second.InstanceRaidLowMapID;
}

bool EverQuestMod::IsMapInstanceRaidLow(uint32 mapID)
{
    return InstanceRaidLowMapIDs.find(mapID) != InstanceRaidLowMapIDs.end();
}

uint32 EverQuestMod::GetOpenWorldMapIDForMapID(uint32 mapID)
{
    // Any data rows keyed by a map ID (kill spawns, forage) are only generated for the open world copy so instanced copies resolve back to the open version
    auto openWorldMapIDIt = OpenWorldMapIDByInstanceMapID.find(mapID);
    if (openWorldMapIDIt == OpenWorldMapIDByInstanceMapID.end())
        return mapID;
    return openWorldMapIDIt->second;
}

uint32 EverQuestMod::GetInstanceDungeonMapIDForMap(uint32 mapID)
{
    auto zoneIt = ZoneByMapID.find(mapID);
    if (zoneIt == ZoneByMapID.end())
        return 0;
    return zoneIt->second.InstanceDungeonMapID;
}

bool EverQuestMod::IsMapInstanceDungeon(uint32 mapID)
{
    return InstanceDungeonMapIDs.find(mapID) != InstanceDungeonMapIDs.end();
}

void EverQuestMod::UpdateInstanceDungeonStateForPlayer(Player* player)
{
    if (player == nullptr)
        return;

    uint32 mapID = player->GetMapId();
    uint32 instanceID = player->GetInstanceId();
    if (instanceID == 0 || IsMapInstanceDungeon(mapID) == false)
        return;

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    InstanceDungeonIDByMapIDByPlayerGUID[player->GetGUID()][mapID] = instanceID;
}

void EverQuestMod::ClearInstanceDungeonStateForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    InstanceDungeonIDByMapIDByPlayerGUID.erase(playerGUID);
}

void EverQuestMod::ForgetInstanceDungeonForPlayer(ObjectGuid playerGUID, uint32 dungeonMapID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto playerIt = InstanceDungeonIDByMapIDByPlayerGUID.find(playerGUID);
    if (playerIt == InstanceDungeonIDByMapIDByPlayerGUID.end())
        return;
    playerIt->second.erase(dungeonMapID);
    if (playerIt->second.empty() == true)
        InstanceDungeonIDByMapIDByPlayerGUID.erase(playerIt);
}

uint32 EverQuestMod::GetLastInstanceDungeonIDForPlayer(ObjectGuid playerGUID, uint32 dungeonMapID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto playerIt = InstanceDungeonIDByMapIDByPlayerGUID.find(playerGUID);
    if (playerIt == InstanceDungeonIDByMapIDByPlayerGUID.end())
        return 0;
    auto instanceIt = playerIt->second.find(dungeonMapID);
    if (instanceIt == playerIt->second.end())
        return 0;
    return instanceIt->second;
}

void EverQuestMod::TryRestoreInstanceDungeonBindForPlayer(Player* player, uint32 dungeonMapID)
{
    if (player == nullptr || dungeonMapID == 0)
        return;
    if (IsMapInstanceDungeon(dungeonMapID) == false)
        return;
    if (player->GetMapId() == dungeonMapID)
        return;

    uint32 instanceID = GetLastInstanceDungeonIDForPlayer(player->GetGUID(), dungeonMapID);
    if (instanceID == 0)
        return;

    Difficulty dungeonDifficulty = player->GetDifficulty(false);
    if (sInstanceSaveMgr->PlayerGetBoundInstance(player->GetGUID(), dungeonMapID, dungeonDifficulty) != nullptr)
        return;

    // The copy is gone (it emptied out and unloaded, or the character used "Reset all instances"), so a fresh one is correct
    InstanceSave* instanceSave = sInstanceSaveMgr->GetInstanceSave(instanceID);
    if (instanceSave == nullptr || instanceSave->GetMapId() != dungeonMapID || instanceSave->GetDifficulty() != dungeonDifficulty)
    {
        ForgetInstanceDungeonForPlayer(player->GetGUID(), dungeonMapID);
        return;
    }

    sInstanceSaveMgr->PlayerCreateBoundInstancesMaps(player->GetGUID());
    sInstanceSaveMgr->PlayerBindToInstance(player->GetGUID(), instanceSave, false, player);
}

bool EverQuestMod::IsCreatureBlockedFromInstanceMap(uint32 creatureTemplateID, Map* map)
{
    if (map == nullptr)
        return false;
    // Only a dungeon instance restricts its creatures (no raid bosses or raid mini bosses, though raid trash is allowed), while a raid instance holds every creature the open world zone does
    if (IsMapInstanceDungeon(map->GetId()) == false)
        return false;
    if (HasCreatureDataForCreatureTemplateID(creatureTemplateID) == false)
        return false;

    uint32 difficultyType = GetCreatureDataForCreatureTemplateID(creatureTemplateID).DifficultyType;
    return (difficultyType == EQ_CREATURE_DIFFICULTY_RAIDBOSS || difficultyType == EQ_CREATURE_DIFFICULTY_RAIDMINIBOSS);
}

void EverQuestMod::SpawnGameEventCreaturesIntoLiveInstances(int16 eventID)
{
    // The core puts a game event's creatures into the grid data and spawns them live on the open world only, so an EQ instance that is already running would not see them until it was
    // created again.  A negative ID is the list the event spawns when it stops.  This runs on the world thread with the map threads parked (game event update and GM commands)
    auto const& creatureGUIDsByEvent = sGameEventMgr->GameEventCreatureGuids;
    int32 eventListIndex = int32(sGameEventMgr->GetEventMap().size()) + eventID - 1;
    if (eventListIndex < 0 || eventListIndex >= int32(creatureGUIDsByEvent.size()))
        return;

    for (ObjectGuid::LowType spawnID : creatureGUIDsByEvent[eventListIndex])
    {
        CreatureData const* creatureData = sObjectMgr->GetCreatureData(spawnID);
        if (creatureData == nullptr)
            continue;
        if (IsMapInstanceRaidLow(creatureData->mapid) == false && IsMapInstanceDungeon(creatureData->mapid) == false)
            continue;
        Map* baseMap = sMapMgr->FindBaseMap(creatureData->mapid);
        if (baseMap == nullptr || baseMap->ToMapInstanced() == nullptr)
            continue;
        for (auto& instanceMapByInstanceID : baseMap->ToMapInstanced()->GetInstancedMaps())
            SpawnGameEventCreatureIntoInstanceMap(instanceMapByInstanceID.second, spawnID, creatureData);
    }
}

void EverQuestMod::SpawnGameEventCreatureIntoInstanceMap(Map* map, ObjectGuid::LowType spawnID, CreatureData const* creatureData)
{
    if (map == nullptr || (creatureData->spawnMask & (1 << map->GetSpawnMode())) == 0 || map->IsGridLoaded(creatureData->posX, creatureData->posY) == false)
        return;

    // Any copy already there, even a corpse waiting on its respawn, is left alone
    if (map->GetCreatureBySpawnIdStore().count(spawnID) > 0)
        return;
    Creature* creature = new Creature();
    if (creature->LoadCreatureFromDB(spawnID, map) == false)
        delete creature;
}

void EverQuestMod::UpdateRaidLowInstanceStateForPlayer(Player* player)
{
    if (player == nullptr)
        return;

    uint32 mapID = player->GetMapId();
    uint32 instanceID = player->GetInstanceId();
    bool isInsideRaidLowInstance = (instanceID != 0 && IsMapInstanceRaidLow(mapID) == true);

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    if (isInsideRaidLowInstance == true)
    {
        EverQuestPlayerRaidLowInstanceState& raidLowInstanceState = RaidLowInstanceStateByPlayerGUID[player->GetGUID()];
        raidLowInstanceState.RaidLowMapID = mapID;
        raidLowInstanceState.InstanceID = instanceID;
        raidLowInstanceState.IsInside = true;
        return;
    }

    // Which instance was left is remembered, since that's what a zone line back into the zone needs to route to
    auto raidLowInstanceStateIt = RaidLowInstanceStateByPlayerGUID.find(player->GetGUID());
    if (raidLowInstanceStateIt != RaidLowInstanceStateByPlayerGUID.end())
        raidLowInstanceStateIt->second.IsInside = false;
}

void EverQuestMod::ClearRaidLowInstanceStateForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    RaidLowInstanceStateByPlayerGUID.erase(playerGUID);
}

// True when the player's own last raid instance for this map still has somebody else standing in it
bool EverQuestMod::HasOccupiedRaidLowInstanceForMap(ObjectGuid playerGUID, uint32 raidLowMapID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto raidLowInstanceStateIt = RaidLowInstanceStateByPlayerGUID.find(playerGUID);
    if (raidLowInstanceStateIt == RaidLowInstanceStateByPlayerGUID.end())
        return false;
    if (raidLowInstanceStateIt->second.RaidLowMapID != raidLowMapID || raidLowInstanceStateIt->second.InstanceID == 0)
        return false;

    uint32 instanceID = raidLowInstanceStateIt->second.InstanceID;
    for (auto const& raidLowInstanceStateByPlayerGUID : RaidLowInstanceStateByPlayerGUID)
    {
        if (raidLowInstanceStateByPlayerGUID.first == playerGUID)
            continue;
        if (raidLowInstanceStateByPlayerGUID.second.IsInside == false)
            continue;
        if (raidLowInstanceStateByPlayerGUID.second.RaidLowMapID == raidLowMapID && raidLowInstanceStateByPlayerGUID.second.InstanceID == instanceID)
            return true;
    }
    return false;
}

bool EverQuestMod::ShouldZoneLineEnterInstanceRaidLow(Player* player, uint32 raidLowMapID)
{
    if (player == nullptr || raidLowMapID == 0)
        return false;

    // A copy entered only through its coordinator is never reached by a zone line or zone teleport from outside, not even to a corpse.  Sanctus Seru's coordinator
    // and graveyard are in the Arx, which only the Arx Key's port reaches, so landing anywhere else in the copy would put the Arx one death away
    auto openWorldIt = OpenWorldMapIDByInstanceMapID.find(raidLowMapID);
    if (openWorldIt != OpenWorldMapIDByInstanceMapID.end())
    {
        auto zoneIt = ZoneByMapID.find(openWorldIt->second);
        if (zoneIt != ZoneByMapID.end() && zoneIt->second.InstanceRaidLowCoordinatorOnly == true)
            return false;
    }

    // Running back to a corpse left inside the instance
    if (player->HasCorpse() == true && player->GetCorpseLocation().GetMapId() == raidLowMapID)
        return true;

    // The instance last entered is still occupied, so the rest of the raid is in there
    return HasOccupiedRaidLowInstanceForMap(player->GetGUID(), raidLowMapID);
}

bool EverQuestMod::TryZoneLineIntoInstanceRaidLow(Player* player, AreaTrigger const* trigger)
{
    uint32 targetMapID = 0;
    float targetX, targetY, targetZ, targetOrientation;
    if (GetZoneLineDestination(player, trigger, targetMapID, targetX, targetY, targetZ, targetOrientation) == false)
        return false;

    uint32 raidLowMapID = GetInstanceRaidLowMapIDForMap(targetMapID);
    if (raidLowMapID == 0)
        return false;
    if (player->GetMapId() == raidLowMapID)
        return false;
    if (ShouldZoneLineEnterInstanceRaidLow(player, raidLowMapID) == false)
        return false;

    // If the core refuses the instance (no raid group, bound elsewhere, full) then fall through and let the zone line work normally
    return player->TeleportTo(raidLowMapID, targetX, targetY, targetZ, targetOrientation, TELE_TO_NOT_LEAVE_TRANSPORT);
}

bool EverQuestMod::TryZoneLineIntoInstanceDungeon(Player* player, AreaTrigger const* trigger)
{
    uint32 targetMapID = 0;
    float targetX, targetY, targetZ, targetOrientation;
    if (GetZoneLineDestination(player, trigger, targetMapID, targetX, targetY, targetZ, targetOrientation) == false)
        return false;

    uint32 dungeonMapID = GetInstanceDungeonMapIDForMap(targetMapID);
    if (dungeonMapID == 0)
        return false;
    if (player->GetMapId() == dungeonMapID)
        return false;
    if (GetDungeonModeInstancedForPlayer(player) == false)
        return false;

    // If the core refuses the instance (full, someone else's group already inside, too many instances this hour) then fall through and let the zone line put the player in the open world copy of the zone instead
    return player->TeleportTo(dungeonMapID, targetX, targetY, targetZ, targetOrientation, TELE_TO_NOT_LEAVE_TRANSPORT);
}

uint32 EverQuestMod::GetInstanceMapIDForZoneTeleport(Player* player, uint32 destinationMapID)
{
    uint32 instanceDungeonMapID = GetInstanceDungeonMapIDForMap(destinationMapID);
    uint32 instanceRaidLowMapID = GetInstanceRaidLowMapIDForMap(destinationMapID);

    // Already standing in a private copy of the destination zone, so a teleport from one part of it to another stays in that copy.  Without this a pad inside an instance would quietly drop the character back out
    // into the shared world, since the pad only knows the open world map
    if (instanceDungeonMapID != 0 && player->GetMapId() == instanceDungeonMapID)
        return instanceDungeonMapID;
    if (instanceRaidLowMapID != 0 && player->GetMapId() == instanceRaidLowMapID)
        return instanceRaidLowMapID;

    // Travelling into the zone from outside it, which is the same decision a zone line makes
    if (instanceDungeonMapID != 0 && GetDungeonModeInstancedForPlayer(player) == true)
        return instanceDungeonMapID;
    if (instanceRaidLowMapID != 0 && ShouldZoneLineEnterInstanceRaidLow(player, instanceRaidLowMapID) == true)
        return instanceRaidLowMapID;
    return 0;
}

bool EverQuestMod::TryRerouteZoneTeleportIntoInstance(Player* player, uint32 destinationMapID, float x, float y, float z, float orientation, uint32 options)
{
    if (player == nullptr)
        return false;
    if (player->m_InstanceValid == false)
        return false;
    if (IsZoneTeleportDestination(destinationMapID, x, y, z) == false)
        return false;

    uint32 instanceMapID = GetInstanceMapIDForZoneTeleport(player, destinationMapID);
    if (instanceMapID == 0)
        return false;

    return player->TeleportTo(instanceMapID, x, y, z, orientation, options);
}

void EverQuestMod::SendInstanceDungeonEntryMessageToPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    // The MapInstanced container of an instanceable map holds no players itself, only its child instances do
    Map* map = player->FindMap();
    if (map == nullptr || map->GetInstanceId() == 0)
        return;
    if (IsMapInstanceDungeon(map->GetId()) == false)
        return;

    // The instance copy's own map name carries a suffix, so the zone's plain name comes off the open world version
    std::string zoneName = map->GetMapName();
    MapEntry const* openWorldMapEntry = sMapStore.LookupEntry(GetOpenWorldMapIDForMapID(map->GetId()));
    if (openWorldMapEntry != nullptr)
        zoneName = openWorldMapEntry->name[sWorld->GetDefaultDbcLocale()];

    ChatHandler(player->GetSession()).PSendSysMessage("You have entered an |cff4CFF00instanced|r version of {}, a private copy for you and your group.", zoneName);
}

void EverQuestMod::RestoreInstanceValidityOutsideInstances(Player* player)
{
    if (player == nullptr || player->m_InstanceValid == true)
        return;
    Map* map = player->FindMap();
    if (map == nullptr || map->IsDungeon() == true)
        return;
    player->m_InstanceValid = true;
}

bool EverQuestMod::TeleportPlayerOutOfInstanceForEviction(Player* player)
{
    Map* map = player->FindMap();
    if (map == nullptr)
        return false;

    uint32 openWorldMapID = GetOpenWorldMapIDForMapID(map->GetId());
    if (openWorldMapID != map->GetId())
    {
        auto zoneSafePointIter = ZoneSafePointByMapID.find(openWorldMapID);
        if (zoneSafePointIter != ZoneSafePointByMapID.end())
        {
            const EverQuestZoneSafePoint& zoneSafePoint = zoneSafePointIter->second;
            player->TeleportTo({ openWorldMapID, { zoneSafePoint.X, zoneSafePoint.Y, zoneSafePoint.Z, zoneSafePoint.Orientation } });
            return true;
        }

        // An instance copy is a clone of the open world zone's geometry, so the position stood in is a valid one over there
        player->TeleportTo({ openWorldMapID, { player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), player->GetOrientation() } });
        return true;
    }

    // No open world copy to land in, so the character's own bind point stands in for it
    uint32 bindMapID = 0;
    float bindX = 0;
    float bindY = 0;
    float bindZ = 0;
    if (TryGetEQBindHomePosition(player, bindMapID, bindX, bindY, bindZ) == true && bindMapID != map->GetId())
    {
        player->TeleportTo({ bindMapID, { bindX, bindY, bindZ, player->GetOrientation() } });
        return true;
    }
    return false;
}

bool EverQuestMod::HandleInstanceEvictionRepop(Player* player)
{
    if (player == nullptr || player->m_InstanceValid == true)
        return true;

    // Player::UpdateHomebindTime never evicts a game master, so neither does this
    if (player->IsGameMaster() == true)
        return true;
    Map* map = player->FindMap();
    if (map == nullptr || map->IsDungeon() == false)
        return true;
    if (IsMapInstanceDungeon(map->GetId()) == false && IsMapInstanceRaidLow(map->GetId()) == false)
        return true;
    return TeleportPlayerOutOfInstanceForEviction(player) == false;
}
