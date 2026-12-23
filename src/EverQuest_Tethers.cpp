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

// Tethers: gate, bind and hearthstone positions, the pending gate return, the bind home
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

const char* EverQuestMod::GetTetherColumnPrefix(uint8 tetherType)
{
    if (tetherType == EQ_TETHER_TYPE_HEARTHSTONE)
        return "lasthearth";
    return "lastgate";
}

const char* EverQuestMod::GetTetherDisplayName(uint8 tetherType)
{
    if (tetherType == EQ_TETHER_TYPE_HEARTHSTONE)
        return "hearthstone";
    return "gate";
}

uint8 EverQuestMod::GetTetherTypeForSpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return EQ_TETHER_TYPE_NONE;
    if (spellInfo->World != MW_WORLD_NORRATH)
        return EQ_TETHER_TYPE_NONE;
    if (spellInfo->Effects[EFFECT_0].Effect != SPELL_EFFECT_APPLY_AURA || spellInfo->Effects[EFFECT_0].ApplyAuraName != SPELL_AURA_DUMMY)
        return EQ_TETHER_TYPE_NONE;
    if (spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_GATE)
        return EQ_TETHER_TYPE_GATE;
    // By its ID: a discipline's dummy aura holds an EQ skill ID in the same field, and Ashenhand's (Eagle Strike) is 23 too
    if (ConfigSystemHearthstoneTetherSpellID != 0 && spellInfo->Id == ConfigSystemHearthstoneTetherSpellID)
        return EQ_TETHER_TYPE_HEARTHSTONE;
    return EQ_TETHER_TYPE_NONE;
}

void EverQuestMod::StorePositionAsTether(Player* player, uint8 tetherType, uint32 tetherAuraSpellID)
{
    // Fail if there is no map, or if the map is invalid
    if (player->GetMap() == nullptr)
        return;

    // Gather the new tether reference
    float playerX = player->GetPosition().GetPositionX();
    float playerY = player->GetPosition().GetPositionY();
    float playerZ = player->GetPosition().GetPositionZ();
    float playerOrientation = player->GetOrientation();
    int mapID = player->GetMap()->GetId();
    int zoneID = player->GetAreaId();
    uint32 guidCounter = player->GetGUID().GetCounter();

    // Tethers inside instances can only be returned to while the copy still exists (open world map will be zero here)
    uint32 instanceID = player->GetMap()->GetInstanceId();

    // Upsert only this tether's columns so the class-controller, home-bind and other tether data sharing this row is preserved
    std::string columnPrefix = GetTetherColumnPrefix(tetherType);
    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `{0}MapId`, `{0}ZoneId`, `{0}PosX`, `{0}PosY`, `{0}PosZ`, `{0}Orientation`, `{0}InstanceId`) VALUES ({1}, {2}, {3}, {4}, {5}, {6}, {7}, {8}) "
        "ON DUPLICATE KEY UPDATE `{0}MapId` = {2}, `{0}ZoneId` = {3}, `{0}PosX` = {4}, `{0}PosY` = {5}, `{0}PosZ` = {6}, `{0}Orientation` = {7}, `{0}InstanceId` = {8}",
        columnPrefix, guidCounter, mapID, zoneID, playerX, playerY, playerZ, playerOrientation, instanceID);

    // The write above is queued, so the area goes to the client addon from here rather than being read back
    SendTetherAreaNameToPlayer(player, tetherType, zoneID, tetherAuraSpellID);
}

void EverQuestMod::SendPlayerToTether(Player* player, uint8 tetherType)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    // Fail if in combat
    if (player->IsInCombat() == true)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("Your {} tether broke due to being in combat!", GetTetherDisplayName(tetherType));
        return;
    }

    // Pull the tether position
    std::string columnPrefix = GetTetherColumnPrefix(tetherType);
    QueryResult queryResult = CharacterDatabase.Query("SELECT `{0}MapId`, `{0}ZoneId`, `{0}PosX`, `{0}PosY`, `{0}PosZ`, `{0}Orientation`, `{0}InstanceId` FROM mod_everquest_character_settings WHERE guid = {1} AND `{0}MapId` IS NOT NULL",
        columnPrefix, player->GetGUID().GetCounter());
    if (!queryResult || queryResult->GetRowCount() == 0)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("No {} tether location could be found. Spell failed.", GetTetherDisplayName(tetherType));
        return;
    }

    // Pull the fields out
    Field* fields = queryResult->Fetch();
    uint32 mapId = fields[0].Get<uint32>();
    //uint32 zoneId = fields[1].Get<uint32>();
    float posX = fields[2].Get<float>();
    float posY = fields[3].Get<float>();
    float posZ = fields[4].Get<float>();
    float orientation = fields[5].Get<float>();

    // A row written before the tether remembered its instance has a null here, which reads back as zero and is treated as a copy that is gone
    uint32 instanceId = fields[6].Get<uint32>();

    MapEntry const* mapEntry = sMapStore.LookupEntry(mapId);
    if (mapEntry == nullptr)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("No {} tether location could be found. Spell failed.", GetTetherDisplayName(tetherType));
        return;
    }

    // Returning to an instance needs to be queued because of map threading
    if (mapEntry->Instanceable() == true)
    {
        QueuePendingGateReturn(player, tetherType, mapId, instanceId, posX, posY, posZ, orientation);
        return;
    }

    // Teleport the player
    player->TeleportTo({ mapId, {posX, posY, posZ, orientation} });
}

void EverQuestMod::ApplyHearthstoneTether(Player* player)
{
    if (ConfigSystemHearthstoneTetherSpellID == 0)
        return;
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    StorePositionAsTether(player, EQ_TETHER_TYPE_HEARTHSTONE, ConfigSystemHearthstoneTetherSpellID);

    // Added directly rather than cast so none of the EverQuest spell handling (failure rolls, level limits and so on) can get in the way.  An existing tether is refreshed
    player->AddAura(ConfigSystemHearthstoneTetherSpellID, player);
}

std::string EverQuestMod::GetTetherAreaName(Player* player, uint32 areaID)
{
    AreaTableEntry const* areaEntry = sAreaTableStore.LookupEntry(areaID);
    if (areaEntry == nullptr)
        return "an unknown place";

    // Generated areas only carry an English name, so fall back to it when the client's language has none
    LocaleConstant locale = player->GetSession()->GetSessionDbcLocale();
    std::string areaName = areaEntry->area_name[locale];
    if (areaName.empty() == true)
        areaName = areaEntry->area_name[LOCALE_enUS];

    // A sub area reads better with the zone it sits in beside it
    if (areaEntry->zone != 0)
    {
        AreaTableEntry const* zoneEntry = sAreaTableStore.LookupEntry(areaEntry->zone);
        if (zoneEntry != nullptr)
        {
            std::string zoneName = zoneEntry->area_name[locale];
            if (zoneName.empty() == true)
                zoneName = zoneEntry->area_name[LOCALE_enUS];
            if (areaName.empty() == true)
                areaName = zoneName;
            else if (zoneName.empty() == false && zoneName != areaName)
                areaName = fmt::format("{}, {}", areaName, zoneName);
        }
    }
    if (areaName.empty() == true)
        return "an unknown place";
    return areaName;
}

void EverQuestMod::SendTetherAreaNameToPlayer(Player* player, uint8 tetherType, uint32 areaID, uint32 tetherAuraSpellID)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    vector<uint32> tetherAuraSpellIDs;
    if (tetherAuraSpellID != 0)
        tetherAuraSpellIDs.push_back(tetherAuraSpellID);
    for (auto const& appliedAuraItr : player->GetAppliedAuras())
    {
        SpellInfo const* auraSpellInfo = appliedAuraItr.second->GetBase()->GetSpellInfo();
        if (GetTetherTypeForSpell(auraSpellInfo) != tetherType)
            continue;
        if (std::find(tetherAuraSpellIDs.begin(), tetherAuraSpellIDs.end(), auraSpellInfo->Id) == tetherAuraSpellIDs.end())
            tetherAuraSpellIDs.push_back(auraSpellInfo->Id);
    }

    std::string areaName = GetTetherAreaName(player, areaID);
    for (uint32 auraSpellID : tetherAuraSpellIDs)
    {
        std::string addonMessage = fmt::format("EQTETHER\t{}\t{}", auraSpellID, areaName);
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
        player->GetSession()->SendPacket(&data);
    }
}

void EverQuestMod::SendBindAreaNameToPlayer(Player* player, bool hasBind, uint32 areaID)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    // Labels the gate spell tooltips.  A bare "BIND" means there is no bind point in Norrath to gate to
    std::string addonMessage = "EQTETHER\tBIND";
    if (hasBind == true)
        addonMessage = fmt::format("EQTETHER\tBIND\t{}", GetTetherAreaName(player, areaID));
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
    player->GetSession()->SendPacket(&data);
}

void EverQuestMod::SendGateSpellIDsToPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    // Spell.dbc can't tell the addon which spells gate, so the list goes over in comma separated pieces that stay well under the client's addon message length
    std::string spellIDList;
    for (size_t i = 0; i < GateSpellIDs.size(); ++i)
    {
        if (spellIDList.empty() == false)
            spellIDList += ",";
        spellIDList += std::to_string(GateSpellIDs[i]);
        if (spellIDList.length() >= 200 || i + 1 == GateSpellIDs.size())
        {
            std::string addonMessage = fmt::format("EQTETHER\tGATESPELLS\t{}", spellIDList);
            WorldPacket data;
            ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
            player->GetSession()->SendPacket(&data);
            spellIDList.clear();
        }
    }
}

void EverQuestMod::SendTetherLocationsToPlayer(Player* player, bool showChatMessage)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    // A bare prefix tells the addon to forget what it had, since a tether can end while the addon isn't listening
    std::string clearMessage = "EQTETHER";
    WorldPacket clearData;
    ChatHandler::BuildChatPacket(clearData, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, clearMessage);
    player->GetSession()->SendPacket(&clearData);

    // Only tethers still hanging on the character matter, since the stored position outlives the buff
    bool hasGateTether = false;
    bool hasHearthstoneTether = false;
    for (auto const& appliedAuraItr : player->GetAppliedAuras())
    {
        uint8 tetherType = GetTetherTypeForSpell(appliedAuraItr.second->GetBase()->GetSpellInfo());
        if (tetherType == EQ_TETHER_TYPE_GATE)
            hasGateTether = true;
        else if (tetherType == EQ_TETHER_TYPE_HEARTHSTONE)
            hasHearthstoneTether = true;
    }

    // The bind point labels the gate spell tooltips, so the row is always read, not just when a tether is up
    uint32 gateAreaID = 0;
    uint32 hearthstoneAreaID = 0;
    uint32 bindAreaID = 0;
    bool hasGateLocation = false;
    bool hasHearthstoneLocation = false;
    bool hasBind = false;
    QueryResult queryResult = CharacterDatabase.Query("SELECT lastgateMapId, lastgateZoneId, lasthearthMapId, lasthearthZoneId, homebindMapId, homebindZoneId FROM mod_everquest_character_settings WHERE guid = {}", player->GetGUID().GetCounter());
    if (queryResult)
    {
        Field* fields = queryResult->Fetch();
        hasGateLocation = fields[0].IsNull() == false;
        gateAreaID = fields[1].IsNull() == true ? 0 : fields[1].Get<uint32>();
        hasHearthstoneLocation = fields[2].IsNull() == false;
        hearthstoneAreaID = fields[3].IsNull() == true ? 0 : fields[3].Get<uint32>();
        hasBind = fields[4].IsNull() == false;
        bindAreaID = fields[5].IsNull() == true ? 0 : fields[5].Get<uint32>();
    }
    hasGateTether = hasGateTether && hasGateLocation;
    hasHearthstoneTether = hasHearthstoneTether && hasHearthstoneLocation;
    if (hasGateTether == true)
        SendTetherAreaNameToPlayer(player, EQ_TETHER_TYPE_GATE, gateAreaID, 0);
    if (hasHearthstoneTether == true)
        SendTetherAreaNameToPlayer(player, EQ_TETHER_TYPE_HEARTHSTONE, hearthstoneAreaID, 0);
    SendGateSpellIDsToPlayer(player);
    SendBindAreaNameToPlayer(player, hasBind, bindAreaID);

    if (showChatMessage == false)
        return;
    ChatHandler chatHandler(player->GetSession());
    if (hasGateTether == true)
        chatHandler.PSendSysMessage("Your gate tether returns you to |cff4CFF00{}|r.", GetTetherAreaName(player, gateAreaID));
    else
        chatHandler.PSendSysMessage("You have no gate tether.");
    if (hasHearthstoneTether == true)
        chatHandler.PSendSysMessage("Your hearthstone tether returns you to |cff4CFF00{}|r.", GetTetherAreaName(player, hearthstoneAreaID));
    else
        chatHandler.PSendSysMessage("You have no hearthstone tether.");
    if (hasBind == true)
        chatHandler.PSendSysMessage("Gate spells send you to your bind point at |cff4CFF00{}|r.", GetTetherAreaName(player, bindAreaID));
    else
        chatHandler.PSendSysMessage("You have no bind point in Norrath.");
}

void EverQuestMod::QueuePendingGateReturn(Player* player, uint8 tetherType, uint32 mapID, uint32 instanceID, float x, float y, float z, float orientation)
{
    EverQuestPendingGateReturn pendingGateReturn;
    pendingGateReturn.PlayerGUID = player->GetGUID();
    pendingGateReturn.TetherType = tetherType;
    pendingGateReturn.MapID = mapID;
    pendingGateReturn.InstanceID = instanceID;
    pendingGateReturn.PositionX = x;
    pendingGateReturn.PositionY = y;
    pendingGateReturn.PositionZ = z;
    pendingGateReturn.Orientation = orientation;

    std::lock_guard<std::mutex> lock(PendingGateReturnsMutex);

    // Nothing stops the tether aura being cancelled more than once before the world update runs, and that must not queue a second teleport
    for (EverQuestPendingGateReturn& existingGateReturn : PendingGateReturns)
    {
        if (existingGateReturn.PlayerGUID == pendingGateReturn.PlayerGUID)
        {
            existingGateReturn = pendingGateReturn;
            return;
        }
    }
    PendingGateReturns.push_back(pendingGateReturn);
}

void EverQuestMod::ClearPendingGateReturnForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(PendingGateReturnsMutex);
    for (auto pendingGateReturnIter = PendingGateReturns.begin(); pendingGateReturnIter != PendingGateReturns.end(); ++pendingGateReturnIter)
    {
        if (pendingGateReturnIter->PlayerGUID == playerGUID)
        {
            PendingGateReturns.erase(pendingGateReturnIter);
            return;
        }
    }
}

void EverQuestMod::ProcessPendingGateReturns()
{
    vector<EverQuestPendingGateReturn> gateReturnsToExecute;
    {
        std::lock_guard<std::mutex> lock(PendingGateReturnsMutex);
        if (PendingGateReturns.empty() == true)
            return;
        gateReturnsToExecute.swap(PendingGateReturns);
    }

    // Teleporting reaches back into the maps and the instance bindings, so none of it runs while holding the lock
    for (const EverQuestPendingGateReturn& pendingGateReturn : gateReturnsToExecute)
        ExecuteGateReturn(pendingGateReturn);
}

void EverQuestMod::ExecuteGateReturn(const EverQuestPendingGateReturn& pendingGateReturn)
{
    // The character can log out, or be part way through another teleport, between cancelling the tether and this update
    Player* player = ObjectAccessor::FindConnectedPlayer(pendingGateReturn.PlayerGUID);
    if (player == nullptr || player->IsInWorld() == false || player->GetSession() == nullptr)
        return;

    if (IsGateReturnInstanceStillAvailableForPlayer(player, pendingGateReturn.MapID, pendingGateReturn.InstanceID) == false)
    {
        SendPlayerToGateReturnFallback(player, pendingGateReturn.TetherType, pendingGateReturn.MapID, pendingGateReturn.PositionX, pendingGateReturn.PositionY, pendingGateReturn.PositionZ, pendingGateReturn.Orientation);
        return;
    }

    player->TeleportTo({ pendingGateReturn.MapID, { pendingGateReturn.PositionX, pendingGateReturn.PositionY, pendingGateReturn.PositionZ, pendingGateReturn.Orientation } });
}

bool EverQuestMod::IsGateReturnInstanceStillAvailableForPlayer(Player* player, uint32 mapID, uint32 instanceID)
{
    // A gate stored before the instance was tracked, or one taken on a map that turned out not to be instanced, has no copy to go back to
    if (instanceID == 0)
        return false;

    MapEntry const* mapEntry = sMapStore.LookupEntry(mapID);
    if (mapEntry == nullptr)
        return false;

    // Battlegrounds and arenas are placed by battleground ID rather than by an instance binding, and a gate tether has no meaning inside one
    if (mapEntry->IsBattlegroundOrArena() == true)
        return false;

    // Standing in the zone already makes this a same-map teleport, which stays inside the current copy no matter what the binding says.  Without this check a
    // character could gate at a boss, take a fresh copy of the zone, walk in the front door and then cancel the tether to skip straight back to the boss
    if (player->GetMapId() == mapID)
        return player->GetInstanceId() == instanceID;

    // This is the same lookup MapInstanced::CreateInstanceForPlayer performs to decide which copy of the map to place the character in
    return sInstanceSaveMgr->PlayerGetDestinationInstanceId(player, mapID, player->GetDifficulty(mapEntry->IsRaid())) == instanceID;
}

void EverQuestMod::SendPlayerToGateReturnFallback(Player* player, uint8 tetherType, uint32 mapID, float x, float y, float z, float orientation)
{
    // An EverQuest dungeon or raid instance is a clone of an open world zone, so the shared version of that zone is where the tether lands instead and the position held onto is a valid one over there
    uint32 openWorldMapID = GetOpenWorldMapIDForMapID(mapID);
    if (openWorldMapID != mapID)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("The private copy of the zone your {} tether was anchored in is gone, so your tether pulled you into the shared version of it.", GetTetherDisplayName(tetherType));
        player->TeleportTo({ openWorldMapID, { x, y, z, orientation } });
        return;
    }

    // A stock WoW instance has no shared version to fall back on, so the tether reaches no further than the normal way in
    AreaTriggerTeleport const* entranceTeleport = sObjectMgr->GetMapEntranceTrigger(mapID);
    if (entranceTeleport != nullptr && entranceTeleport->target_mapId == mapID)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("The instance your {} tether was anchored in has been reset, so your tether pulled you to its entrance.", GetTetherDisplayName(tetherType));
        player->TeleportTo(entranceTeleport->target_mapId, entranceTeleport->target_X, entranceTeleport->target_Y, entranceTeleport->target_Z, entranceTeleport->target_Orientation);
        return;
    }

    // Nothing safe to aim at, so the tether fails outright rather than dropping the character somewhere unknown
    ChatHandler(player->GetSession()).PSendSysMessage("Your {} tether broke, as the instance it was anchored to no longer exists.", GetTetherDisplayName(tetherType));
}

// Reads the EverQuest bind point, returning false when the player has never bound in Norrath
bool EverQuestMod::TryGetEQBindHomePosition(Player const* player, uint32& mapIDOut, float& xOut, float& yOut, float& zOut)
{
    QueryResult queryResult = CharacterDatabase.Query("SELECT homebindMapId, homebindZoneId, homebindPosX, homebindPosY, homebindPosZ FROM mod_everquest_character_settings WHERE guid = {} AND homebindMapId IS NOT NULL", player->GetGUID().GetCounter());
    if (!queryResult || queryResult->GetRowCount() == 0)
        return false;

    // Pull the fields out
    Field* fields = queryResult->Fetch();
    mapIDOut = fields[0].Get<uint32>();
    //uint32 zoneId = fields[1].Get<uint32>();
    xOut = fields[2].Get<float>();
    yOut = fields[3].Get<float>();
    zOut = fields[4].Get<float>();
    return true;
}

void EverQuestMod::SendPlayerToEQBindHome(Player* player)
{
    // Pull the bind position
    uint32 mapId = 0;
    float posX = 0;
    float posY = 0;
    float posZ = 0;
    if (TryGetEQBindHomePosition(player, mapId, posX, posY, posZ) == false)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("You have no bind point in Norrath. Spell failed.");
        return;
    }

    // Teleport the player
    player->TeleportTo({mapId, {posX, posY, posZ, player->GetOrientation()}});
}

void EverQuestMod::SetNewBindHome(Player* player)
{
    // Fail if there is no map, or if the map is invalid
    if (player->GetMap() == nullptr)
        return;

    float playerX = player->GetPosition().GetPositionX();
    float playerY = player->GetPosition().GetPositionY();
    float playerZ = player->GetPosition().GetPositionZ();
    int mapID = player->GetMap()->GetId();
    int zoneID = player->GetAreaId();
    int playerGUIDCounter = player->GetGUID().GetCounter();

    SetNewBindHome(player, playerGUIDCounter, mapID, zoneID, playerX, playerY, playerZ);
}

void EverQuestMod::SetNewBindHome(Player* player, uint32 playerGUIDCounter, int mapID, int zoneID, float playerX, float playerY, float playerZ)
{
    // Upsert only the home-bind columns so the class-controller and last-gate data sharing this row is preserved
    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `homebindMapId`, `homebindZoneId`, `homebindPosX`, `homebindPosY`, `homebindPosZ`) VALUES ({}, {}, {}, {}, {}, {}) "
        "ON DUPLICATE KEY UPDATE `homebindMapId` = {}, `homebindZoneId` = {}, `homebindPosX` = {}, `homebindPosY` = {}, `homebindPosZ` = {}",
        playerGUIDCounter, mapID, zoneID, playerX, playerY, playerZ,
        mapID, zoneID, playerX, playerY, playerZ);

    // Send a message to the player
    ChatHandler(player->GetSession()).PSendSysMessage("You feel yourself bind to the area.");

    // The write above is queued, so the area goes to the client addon from here rather than being read back.  A character still being created
    // has no addon listening yet, and picks the bind up from the sync on entering the world
    if (player->IsInWorld() == true)
        SendBindAreaNameToPlayer(player, true, zoneID);
}

void EverQuestMod::DeletePlayerBindHome(ObjectGuid guid)
{
    // Clear only the home-bind and tether columns. The class-controller data sharing this row is left intact
    CharacterDatabase.Execute("UPDATE `mod_everquest_character_settings` SET "
        "`homebindMapId` = NULL, `homebindZoneId` = NULL, `homebindPosX` = NULL, `homebindPosY` = NULL, `homebindPosZ` = NULL, "
        "`lastgateMapId` = NULL, `lastgateZoneId` = NULL, `lastgatePosX` = NULL, `lastgatePosY` = NULL, `lastgatePosZ` = NULL, `lastgateOrientation` = NULL, `lastgateInstanceId` = NULL, "
        "`lasthearthMapId` = NULL, `lasthearthZoneId` = NULL, `lasthearthPosX` = NULL, `lasthearthPosY` = NULL, `lasthearthPosZ` = NULL, `lasthearthOrientation` = NULL, `lasthearthInstanceId` = NULL "
        "WHERE guid = {}", guid.GetCounter());
}
