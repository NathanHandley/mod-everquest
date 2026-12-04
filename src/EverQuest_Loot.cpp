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

// Loot: creature loot data, loot decided before death, rolling loot tables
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

void EverQuestMod::LoadCreatureLootData()
{
    CreatureLootGroupsByCreatureTemplateID.clear();

    // Rows are ordered so that all entries of a creature's loot group are next to each other
    QueryResult queryResult = WorldDatabase.Query("SELECT CreatureTemplateID, LootGroupID, GroupMultiplier, GroupMultiplierMin, GroupProbability, DropLimit, MinDrop, ItemTemplateID, Chance, ItemMultiplier, ItemCharges FROM mod_everquest_creature_loot ORDER BY CreatureTemplateID, LootGroupID");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint32 creatureTemplateID = fields[0].Get<uint32>();
            uint32 lootGroupID = fields[1].Get<uint32>();

            vector<EverQuestCreatureLootGroup>& lootGroups = CreatureLootGroupsByCreatureTemplateID[creatureTemplateID];

            // Find or create the group for this LootGroupID (entries for the same group are contiguous)
            EverQuestCreatureLootGroup* lootGroup = nullptr;
            if (lootGroups.empty() == false && lootGroups.back().LootGroupID == lootGroupID)
                lootGroup = &lootGroups.back();
            else
            {
                EverQuestCreatureLootGroup newLootGroup;
                newLootGroup.LootGroupID = lootGroupID;
                newLootGroup.GroupMultiplier = fields[2].Get<uint32>();
                newLootGroup.GroupMultiplierMin = fields[3].Get<uint32>();
                newLootGroup.GroupProbability = fields[4].Get<float>();
                newLootGroup.DropLimit = fields[5].Get<uint32>();
                newLootGroup.MinDrop = fields[6].Get<uint32>();
                lootGroups.push_back(newLootGroup);
                lootGroup = &lootGroups.back();
            }

            EverQuestCreatureLootEntry lootEntry;
            lootEntry.ItemTemplateID = fields[7].Get<uint32>();
            lootEntry.Chance = fields[8].Get<float>();
            lootEntry.ItemMultiplier = fields[9].Get<uint32>();
            lootEntry.ItemCharges = fields[10].Get<uint32>();
            lootGroup->Entries.push_back(lootEntry);
        } while (queryResult->NextRow());
    }
}

bool EverQuestMod::HasCreatureLootDataForCreatureTemplateEntryID(uint32 creatureTemplateEntryID)
{
    if (CreatureLootGroupsByCreatureTemplateID.find(creatureTemplateEntryID) == CreatureLootGroupsByCreatureTemplateID.end())
        return false;
    return true;
}

bool EverQuestMod::HasPreloadedLootItemIDsForCreatureGUID(Map* map, ObjectGuid creatureGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIt = PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.find(GetMapInstanceKey(map));
    if (mapIt == PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.end())
        return false;
    return mapIt->second.find(creatureGUID) != mapIt->second.end();
}

bool EverQuestMod::HasPreloadedLootItemIDForCreatureGUID(Map* map, ObjectGuid creatureGUID, uint32 itemTemplateID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIt = PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.find(GetMapInstanceKey(map));
    if (mapIt == PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.end())
        return false;
    auto preloadedIt = mapIt->second.find(creatureGUID);
    if (preloadedIt == mapIt->second.end())
        return false;

    for (uint32 preloadedLootItemTemplateID : preloadedIt->second)
    {
        if (preloadedLootItemTemplateID == itemTemplateID)
            return true;
    }
    return false;
}

uint32 EverQuestMod::GetPreloadedLootCountForCreatureGUID(Map* map, ObjectGuid creatureGUID, uint32 itemTemplateID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIt = PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.find(GetMapInstanceKey(map));
    if (mapIt == PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.end())
        return 0;
    auto countsByItem = mapIt->second.find(creatureGUID);
    if (countsByItem == mapIt->second.end())
        return 0;
    auto count = countsByItem->second.find(itemTemplateID);
    if (count == countsByItem->second.end())
        return 0;
    return count->second;
}

const vector<uint32>& EverQuestMod::GetPreloadedLootIDsForCreatureGUID(Map* map, ObjectGuid creatureGUID)
{
    static const vector<uint32> returnEmpty;
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIt = PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.find(GetMapInstanceKey(map));
    if (mapIt == PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.end())
        return returnEmpty;
    auto preloadedIt = mapIt->second.find(creatureGUID);
    if (preloadedIt != mapIt->second.end())
        return preloadedIt->second;
    return returnEmpty;
}

void EverQuestMod::ClearPreloadedLootIDsForCreatureGUID(Map* map, ObjectGuid creatureGUID)
{
    uint64 mapInstanceKey = GetMapInstanceKey(map);
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto preloadedMapIt = PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.find(mapInstanceKey);
    if (preloadedMapIt != PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.end())
    {
        preloadedMapIt->second.erase(creatureGUID);
        if (preloadedMapIt->second.empty())
            PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID.erase(preloadedMapIt);
    }
    auto countsMapIt = PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.find(mapInstanceKey);
    if (countsMapIt != PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.end())
    {
        countsMapIt->second.erase(creatureGUID);
        if (countsMapIt->second.empty())
            PreloadedLootCountsByMapInstanceKeyThenCreatureGUID.erase(countsMapIt);
    }
}

void EverQuestMod::RollLootItemsForCreature(Creature* creature)
{
    ObjectGuid creatureGUID = creature->GetGUID();
    uint64 mapInstanceKey = GetMapInstanceKey(creature->GetMap());

    // Clear previous rolls (and empty counts map means it drops nothing). The values are only touched by this
    // creature's own map thread after this, so only the lookups need the lock
    vector<uint32>* preloadedItemIDs = nullptr;
    unordered_map<uint32, uint32>* counts = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        preloadedItemIDs = &PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID[mapInstanceKey][creatureGUID];
        counts = &PreloadedLootCountsByMapInstanceKeyThenCreatureGUID[mapInstanceKey][creatureGUID];
    }
    preloadedItemIDs->clear();
    counts->clear();

    // Skip creatures with no loot data
    auto creatureLootGroups = CreatureLootGroupsByCreatureTemplateID.find(creature->GetEntry());
    if (creatureLootGroups == CreatureLootGroupsByCreatureTemplateID.end())
        return;

    // The normal roll, always kept whole
    RollLootTableIntoCounts(creatureLootGroups->second, *counts);

    // An open world raid boss rolls its whole loot table again for each extra pass (EverQuest.CreatureWorldBoss.LootMultiplier).  Every pass is a
    // complete, independent EQ roll pooled into the same corpse.  A corpse only has MAX_NR_LOOT_ITEMS loot window slots and the core silently drops
    // anything past them, so the bonus passes only add what still fits, which means an unlucky big roll loses bonus items and never the normal drop
    uint32 lootRollPassCount = GetWorldBossLootRollPassCount(creature);
    if (lootRollPassCount > 1)
    {
        uint32 usedLootWindowSlots = 0;
        for (const auto& itemCount : *counts)
            usedLootWindowSlots += GetLootWindowSlotCountForItem(itemCount.first, itemCount.second);
        for (uint32 lootRollPass = 1; lootRollPass < lootRollPassCount; lootRollPass++)
        {
            unordered_map<uint32, uint32> bonusCounts;
            RollLootTableIntoCounts(creatureLootGroups->second, bonusCounts);
            AddBonusLootCountsWithinLootWindow(bonusCounts, *counts, usedLootWindowSlots);
        }
    }

    // Track preloaded items for visuals and OnItemRoll checks
    for (const auto& itemCount : *counts)
        preloadedItemIDs->push_back(itemCount.first);
}

// One complete EQ roll of a creature's loot table (EQEMU NPC::AddLootTable)
void EverQuestMod::RollLootTableIntoCounts(const vector<EverQuestCreatureLootGroup>& lootGroups, unordered_map<uint32, uint32>& counts)
{
    // Each loot group (lootdrop reference) is processed based on the group multiplier
    for (const EverQuestCreatureLootGroup& lootGroup : lootGroups)
    {
        uint32 groupMultiplier = std::max(lootGroup.GroupMultiplier, 1u);
        for (uint32 t = 0; t < groupMultiplier; t++)
        {
            if (lootGroup.GroupProbability <= 0.0f)
                continue;

            // The first GroupMultiplierMin iterations are guaranteed and skip the probability roll (EQ loottable_entries.multiplier_min)
            if (t >= lootGroup.GroupMultiplierMin && lootGroup.GroupProbability < 100.0f && float(rand_chance()) > lootGroup.GroupProbability)
                continue;

            RollLootGroupIntoCounts(lootGroup, counts);
        }
    }
}

uint32 EverQuestMod::GetLootWindowSlotCountForItem(uint32 itemTemplateID, uint32 count)
{
    if (count == 0)
        return 0;
    ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(itemTemplateID);
    if (itemTemplate == nullptr)
        return 0;
    uint32 maxStackSize = std::max<uint32>(1, itemTemplate->GetMaxStackSize());
    uint32 dropCount = std::min<uint32>(count, 255);
    return (dropCount + maxStackSize - 1) / maxStackSize;
}

void EverQuestMod::AddBonusLootCountsWithinLootWindow(const unordered_map<uint32, uint32>& bonusCounts, unordered_map<uint32, uint32>& counts, uint32& usedLootWindowSlots)
{
    for (const auto& bonusItemCount : bonusCounts)
    {
        uint32 itemTemplateID = bonusItemCount.first;
        for (uint32 copy = 0; copy < bonusItemCount.second; copy++)
        {
            uint32 currentCount = 0;
            unordered_map<uint32, uint32>::const_iterator existingCount = counts.find(itemTemplateID);
            if (existingCount != counts.end())
                currentCount = existingCount->second;
            uint32 slotsBefore = GetLootWindowSlotCountForItem(itemTemplateID, currentCount);
            uint32 slotsAfter = GetLootWindowSlotCountForItem(itemTemplateID, currentCount + 1);
            if (usedLootWindowSlots + (slotsAfter - slotsBefore) > MAX_NR_LOOT_ITEMS)
                break;
            counts[itemTemplateID] = currentCount + 1;
            usedLootWindowSlots += slotsAfter - slotsBefore;
        }
    }
}

void EverQuestMod::RollLootGroupIntoCounts(const EverQuestCreatureLootGroup& lootGroup, unordered_map<uint32, uint32>& counts)
{
    const vector<EverQuestCreatureLootEntry>& entries = lootGroup.Entries;
    if (entries.empty())
        return;

    if (lootGroup.DropLimit == 0 && lootGroup.MinDrop == 0)
    {
        for (const EverQuestCreatureLootEntry& entry : entries)
        {
            uint32 attempts = std::max(entry.ItemMultiplier, 1u);
            for (uint32 j = 0; j < attempts; j++)
                if (float(rand_chance()) <= entry.Chance)
                    counts[entry.ItemTemplateID] += std::max(entry.ItemCharges, 1u);
        }
        return;
    }

    uint32 dropLimit = lootGroup.DropLimit;
    if (entries.size() > 100 && dropLimit == 0)
        dropLimit = 10;
    if (dropLimit < lootGroup.MinDrop)
        dropLimit = lootGroup.MinDrop;

    float rollTotal = 0.0f;
    float noLootProb = 1.0f;
    bool chanceBypass = false;
    for (const EverQuestCreatureLootEntry& entry : entries)
    {
        rollTotal += entry.Chance;
        if (entry.Chance >= 100.0f)
            chanceBypass = true;
        else
            noLootProb *= (100.0f - entry.Chance) / 100.0f;
    }
    if (rollTotal <= 0.0f)
        return;

    uint32 drops = 0;
    for (uint32 i = 0; i < dropLimit; i++)
    {
        // Keep rolling while below MinDrop or a guaranteed item exists, otherwise stop with probability noLootProb
        if (drops < lootGroup.MinDrop || chanceBypass == true || frand(0.0f, 1.0f) >= noLootProb)
        {
            float roll = frand(0.0f, rollTotal);
            for (const EverQuestCreatureLootEntry& entry : entries)
            {
                if (roll < entry.Chance)
                {
                    counts[entry.ItemTemplateID] += std::max(entry.ItemCharges, 1u);
                    drops++;

                    uint32 extraAttempts = std::max(entry.ItemMultiplier, 1u);
                    for (uint32 k = 1; k < extraAttempts; k++)
                        if (float(rand_chance()) <= entry.Chance)
                            counts[entry.ItemTemplateID] += std::max(entry.ItemCharges, 1u);
                    break;
                }
                else
                    roll -= entry.Chance;
            }
        }
    }
}
