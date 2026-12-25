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

// Items: templates, focus effects, worn effects, bane damage, equip auras, slotshift, transforms and remembered enchants, weapon poisons, the gear a viewer is shown, who may use an item, combiners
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

void EverQuestMod::LoadItemTemplateData()
{
    ItemTemplatesByEntryID.clear();
    WornEffectSpellIDs.clear();
    CarriedLightTypesByItemTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT ItemTemplateID, NPCEquipItemTemplateID, WornEffectSpellID, AllowedEQClassMask, NeverLootStack, SlotshiftNextItemTemplateID, LightType, BaneDamage, BaneEQBodyType, BaneEQRaceID FROM mod_everquest_item_template ORDER BY ItemTemplateID;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestItemTemplate everQuestItemTemplate;
            everQuestItemTemplate.ItemTemplateEntryID = fields[0].Get<uint32>();
            everQuestItemTemplate.ItemTemplateEntryIDForNPCEquip = fields[1].Get<uint32>();
            everQuestItemTemplate.WornEffectSpellID = fields[2].Get<uint32>();
            everQuestItemTemplate.AllowedEQClassMask = fields[3].Get<uint32>();
            everQuestItemTemplate.NeverLootStack = fields[4].Get<uint8>() != 0;
            everQuestItemTemplate.SlotshiftNextItemTemplateEntryID = fields[5].Get<uint32>();
            everQuestItemTemplate.BaneDamage = fields[7].Get<uint32>();
            everQuestItemTemplate.BaneEQBodyType = fields[8].Get<uint32>();
            everQuestItemTemplate.BaneEQRaceID = fields[9].Get<uint32>();
            ItemTemplatesByEntryID[everQuestItemTemplate.ItemTemplateEntryID] = everQuestItemTemplate;
            if (everQuestItemTemplate.WornEffectSpellID != 0)
                WornEffectSpellIDs.insert(everQuestItemTemplate.WornEffectSpellID);

            // Light sources are kept apart so the carried light check, which looks at every equipped and backpack slot each second, searches a small map
            uint8 lightType = fields[6].Get<uint8>();
            if (lightType != 0 && lightType <= EQ_CARRIED_LIGHT_TYPE_COUNT)
                CarriedLightTypesByItemTemplateID[everQuestItemTemplate.ItemTemplateEntryID] = lightType;
        } while (queryResult->NextRow());
    }

    // Warcraft's own torches and lanterns are light sources too (data/sql/db-world/updates), and they are nothing else to this module
    QueryResult warcraftLightResult = WorldDatabase.Query("SELECT ItemTemplateID, LightType FROM mod_everquest_warcraft_light_item");
    if (warcraftLightResult)
    {
        do
        {
            Field* fields = warcraftLightResult->Fetch();
            uint8 lightType = fields[1].Get<uint8>();
            if (lightType != 0 && lightType <= EQ_CARRIED_LIGHT_TYPE_COUNT)
                CarriedLightTypesByItemTemplateID[fields[0].Get<uint32>()] = lightType;
        } while (warcraftLightResult->NextRow());
    }

    Player::SetLightSourceItemCheck([](uint32 itemEntry) { return EverQuest->GetCarriedLightTypeForItemTemplateID(itemEntry) != 0; });
}

void EverQuestMod::LoadItemFocusDataFromDB()
{
    ItemFocusByItemTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT ItemTemplateID, FocusType, Percent, MaxSpellLevel, SpellType, ResistType, MinDurationInMS, InstantType, MinCastTimeInMS, RequiredTraits, ExcludedTraits, RequiredEQSpellID FROM mod_everquest_item_focus");
    if (queryResult == nullptr)
        return;
    do
    {
        Field* fields = queryResult->Fetch();
        EverQuestItemFocus itemFocus;
        itemFocus.FocusType = fields[1].Get<uint32>();
        itemFocus.Percent = fields[2].Get<uint32>();
        itemFocus.MaxSpellLevel = fields[3].Get<uint32>();
        itemFocus.SpellType = fields[4].Get<uint32>();
        itemFocus.ResistType = fields[5].Get<uint32>();
        itemFocus.MinDurationInMS = fields[6].Get<uint32>();
        itemFocus.InstantType = fields[7].Get<uint32>();
        itemFocus.MinCastTimeInMS = fields[8].Get<uint32>();
        itemFocus.RequiredTraits = fields[9].Get<uint32>();
        itemFocus.ExcludedTraits = fields[10].Get<uint32>();
        itemFocus.RequiredEQSpellID = fields[11].Get<uint32>();
        ItemFocusByItemTemplateID[fields[0].Get<uint32>()] = itemFocus;
    } while (queryResult->NextRow());

    // A focus's level limit asks for the level the caster's class gets the spell at, as TAKP's does.  The converter writes one scroll per class that learns
    // a spell, each limited to that class and needing that class's level, which teaches the spell from its second item spell (trigger 6, learn).  This runs
    // before the core loads its item templates, so it reads the tables
    ScrollLearnLevelByEQClassIDBySpellID.clear();
    QueryResult scrollResult = WorldDatabase.Query("SELECT m.AllowedEQClassMask, i.RequiredLevel, i.spellid_2 FROM mod_everquest_item_template m JOIN item_template i ON i.entry = m.ItemTemplateID "
        "WHERE m.AllowedEQClassMask <> 0 AND i.spelltrigger_2 = 6 AND i.spellid_2 > 0");
    if (scrollResult == nullptr)
        return;
    do
    {
        Field* fields = scrollResult->Fetch();
        uint32 allowedEQClassMask = fields[0].Get<uint32>();
        uint32 requiredLevel = fields[1].Get<uint8>();
        uint32 spellID = uint32(fields[2].Get<int32>());
        for (uint8 eqClassID = 1; eqClassID <= 32; ++eqClassID)
        {
            if ((allowedEQClassMask & (uint32(1) << (eqClassID - 1))) == 0)
                continue;
            unordered_map<uint8, uint32>& learnLevelByEQClassID = ScrollLearnLevelByEQClassIDBySpellID[spellID];
            auto learnLevelIter = learnLevelByEQClassID.find(eqClassID);
            if (learnLevelIter == learnLevelByEQClassID.end() || requiredLevel < learnLevelIter->second)
                learnLevelByEQClassID[eqClassID] = requiredLevel;
        }
    } while (scrollResult->NextRow());
}

// EQ's resist types, 1 through 5, as the schools the converter gives them
static SpellSchoolMask GetSchoolMaskForEQResistType(uint32 resistType)
{
    switch (resistType)
    {
        case 1: return SPELL_SCHOOL_MASK_ARCANE;
        case 2: return SPELL_SCHOOL_MASK_FIRE;
        case 3: return SPELL_SCHOOL_MASK_FROST;
        case 4: return SPELL_SCHOOL_MASK_NATURE;
        case 5: return SPELL_SCHOOL_MASK_SHADOW;
        default: return SPELL_SCHOOL_MASK_NONE;
    }
}

// The spell level and the duration at the caster's level are worked out once per lookup, by GetFocusBreakdownForPlayer
bool EverQuestMod::DoesFocusCoverSpell(EverQuestItemFocus const& itemFocus, SpellInfo const* spellInfo, EverQuestSpell const& spellData, uint32 spellLevel,
    int32 durationAtCasterLevel, uint32 castTimeForMinimumInMS)
{
    // TAKP's level limit also takes some limits past it as a smaller focus (a base2 percent off for each level over), which the data has no field for, so a
    // spell over the limit gets nothing
    if (spellLevel > itemFocus.MaxSpellLevel)
        return false;
    if ((spellData.FocusTraits & itemFocus.RequiredTraits) != itemFocus.RequiredTraits || (spellData.FocusTraits & itemFocus.ExcludedTraits) != 0)
        return false;
    if (itemFocus.RequiredEQSpellID != 0 && spellData.EQSpellID != itemFocus.RequiredEQSpellID)
        return false;
    // 34-A4: an AA focus's spell lists (an item's are empty).  Any one required id; no excluded one
    if (itemFocus.RequiredEQSpellIDs.empty() == false
        && std::find(itemFocus.RequiredEQSpellIDs.begin(), itemFocus.RequiredEQSpellIDs.end(), spellData.EQSpellID) == itemFocus.RequiredEQSpellIDs.end())
        return false;
    if (itemFocus.ExcludedEQSpellIDs.empty() == false
        && std::find(itemFocus.ExcludedEQSpellIDs.begin(), itemFocus.ExcludedEQSpellIDs.end(), spellData.EQSpellID) != itemFocus.ExcludedEQSpellIDs.end())
        return false;
    if ((itemFocus.SpellType == 1 && spellInfo->IsPositive() == true) || (itemFocus.SpellType == 2 && spellInfo->IsPositive() == false))
        return false;
    // EQ's limit asks about the resist type, which a school override can move a spell's school away from.  The school only stands in for a spell with no EQ resist type
    if (itemFocus.ResistType != 0)
    {
        if (spellData.EQResistType != 0 && spellData.EQResistType != itemFocus.ResistType)
            return false;
        if (spellData.EQResistType == 0 && (spellInfo->GetSchoolMask() & GetSchoolMaskForEQResistType(itemFocus.ResistType)) == 0)
            return false;
    }

    // A timed EQ spell holds an infinite placeholder in its SpellInfo, and its real duration in the EQ data.  TAKP's minimum duration limit asks about the
    // duration at the caster's level, and whether the spell is instant doesn't change with level
    int32 maxDuration = spellData.AuraDurationMaxInMS != 0 ? int32(spellData.AuraDurationMaxInMS) : spellInfo->GetMaxDuration();
    if (itemFocus.MinDurationInMS != 0 && (durationAtCasterLevel >= 0 && uint32(durationAtCasterLevel) < itemFocus.MinDurationInMS))
        return false;
    if ((itemFocus.InstantType == 1 && maxDuration != 0) || (itemFocus.InstantType == 2 && maxDuration == 0))
        return false;
    if (itemFocus.MinCastTimeInMS != 0 && std::max<uint32>(uint32(std::max<int32>(spellInfo->CalcCastTime(), 0)), castTimeForMinimumInMS) < itemFocus.MinCastTimeInMS)
        return false;
    return true;
}

// T1447: one AA focus held by one to three seated classes, on top of the worn focus.  One class: its percent is added, as ever.  More: the other
// classes' percents are added too, except for the cast time, where the highest is added and each other class takes its share of what is left, so
// 50 and 50 give 75 and a cast that takes time is never made instant by a second class (Nathan "Good.").  Rounded down to a whole percent
static uint32 AddClassFocusPercents(uint32 focusType, uint32 basePercent, std::vector<uint32> const& classPercents)
{
    uint32 highest = 0;
    uint32 sum = 0;
    for (uint32 percent : classPercents)
    {
        highest = std::max(highest, percent);
        sum += percent;
    }
    if (focusType != EQ_ITEM_FOCUS_TYPE_CAST_TIME)
        return basePercent + sum;
    uint32 const withHighest = basePercent + highest;
    if (withHighest >= 100)
        return withHighest;
    uint64 left = 100 - withHighest;
    uint64 scale = 1;
    bool highestTaken = false;
    for (uint32 percent : classPercents)
    {
        if (percent == highest && highestTaken == false)
        {
            highestTaken = true;
            continue;
        }
        left *= 100 - std::min<uint32>(percent, 100);
        scale *= 100;
    }
    return 100 - uint32((left + scale - 1) / scale);
}

uint32 EverQuestMod::GetItemFocusPercentForPlayer(Player* player, uint32 focusType, SpellInfo const* spellInfo)
{
    FocusBreakdown breakdown;
    GetFocusBreakdownForPlayer(player, focusType, spellInfo, breakdown);
    return breakdown.Percent;
}

void EverQuestMod::GetFocusBreakdownForPlayer(Player* player, uint32 focusType, SpellInfo const* spellInfo, FocusBreakdown& out)
{
    out = FocusBreakdown();
    if (player == nullptr || spellInfo == nullptr)
    {
        out.Skipped = "no player or spell";
        return;
    }
    // 34-A4: the AA foci of the ranks in effect (empty while AA is off or the state is not loaded)
    std::vector<EverQuestAAFocus const*> const* aaFocuses = EverQuestAA->GetPlayerFocuses(player);
    bool const hasAAFocuses = aaFocuses != nullptr && aaFocuses->empty() == false;
    if (ItemFocusByItemTemplateID.empty() == true && hasAAFocuses == false)
    {
        out.Skipped = "no item focus data and no AA focus";
        return;
    }
    if (IsSpellAnEQSpell(spellInfo->Id) == false)
    {
        out.Skipped = "not an EverQuest spell";
        return;
    }

    // TAKP's Client::GetFocusEffect gives a bard song no focus of any kind.  Here that is the song and what each of its pulses casts (read only after startup).
    // 34-A4: an AA hate focus from SPA 114 is EQ's aggro bonus, not a GetFocusEffect focus, so it reaches songs too (Spell Casting Subtlety has a Bard slot)
    bool const isSong = IsSpellAnEQBardSong(spellInfo->Id) == true || BardSongEffectSpellIDs.find(spellInfo->Id) != BardSongEffectSpellIDs.end();
    bool const isHateType = focusType == EQ_ITEM_FOCUS_TYPE_HATE_INCREASE || focusType == EQ_ITEM_FOCUS_TYPE_HATE_DECREASE;
    if (isSong == true && (isHateType == false || hasAAFocuses == false))
    {
        out.Skipped = "a bard song (no focus)";
        return;
    }
    const EverQuestSpell& spellData = GetSpellDataForSpellID(spellInfo->Id);

    // The converter writes a row for the tradeskill and quest combine spells too, with no EQ spell behind them (EQ spell ID 0).  A focus never works on those, as
    // a reagent focus would keep the combine's components and a cast time focus would shorten the combine
    if (spellData.EQSpellID == 0)
    {
        out.Skipped = "no EQ spell behind it (a combine)";
        return;
    }
    // TAKP focuses no special attack and no Disarm: never the research 38 spells, and Bash and the other EQ melee abilities when the O-278 switch is on
    if (IsSpellExcludedFromItemFocus(spellInfo, spellData) == true)
    {
        out.Skipped = "an EQ melee or ranged ability (O-278)";
        return;
    }
    bool hasSpellLimitValues = false;
    uint32 spellLevel = 0;
    int32 durationAtCasterLevel = 0;
    // Only worked out once a focus of the type is found, as most lookups find none
    auto covers = [&](EverQuestItemFocus const& focus, uint32 castTimeForMinimumInMS = 0)
    {
        if (hasSpellLimitValues == false)
        {
            spellLevel = GetSpellLevelForPlayerEQClasses(player, spellInfo, spellData);
            if (spellData.AuraDurationMaxInMS != 0)
                durationAtCasterLevel = GetEQSpellAuraDurationInMSForLevel(spellData,
                    uint8(std::min<uint32>(uint32(GetLevelForEQRules(player)) + EverQuestAA->GetAASongLevels(player, spellInfo->Id), 255)));   // 34-A5 group D: as the aura's own
            else
                durationAtCasterLevel = spellInfo->GetMaxDuration();
            hasSpellLimitValues = true;
        }
        return DoesFocusCoverSpell(focus, spellInfo, spellData, spellLevel, durationAtCasterLevel, castTimeForMinimumInMS);
    };

    // MW-DEV stage 8 chunk 8.5b: every worn item, the Face and Arms items in effect in the class containers too (groups 19 and 20, no stock slot).  A song
    // gets no item focus
    if (isSong == false && ItemFocusByItemTemplateID.empty() == false)
    {
        for (uint8 equipSlot = EQUIPMENT_SLOT_START; equipSlot < MW_EQUIP_GROUP_COUNT; ++equipSlot)
        {
            Item* item = equipSlot < EQUIPMENT_SLOT_END ? player->GetItemByPos(INVENTORY_SLOT_BAG_0, equipSlot) : player->GetClassContainerItemInEffect(equipSlot);
            if (item == nullptr || item->IsAsleep() == true)    // T1330: below its level outside Norrath
                continue;
            auto focusIter = ItemFocusByItemTemplateID.find(item->GetEntry());
            if (focusIter == ItemFocusByItemTemplateID.end() || focusIter->second.FocusType != focusType || focusIter->second.Percent <= out.ItemPercent)
                continue;
            if (covers(focusIter->second) == true)
            {
                out.ItemPercent = focusIter->second.Percent;
                out.ItemTemplateID = item->GetEntry();
            }
        }
    }

    // 34-A4: the AA foci, the best of the type that covers the spell (a song: only the ones that skip the song gate).  T1447: the same block of the
    // same ability held by several seated classes stands side by side in the list and counts as one focus, the classes' percents added up; between
    // different abilities the best counts
    uint32 const itemPercentForAA = EQ_AA_FOCUS_ADDS_TO_ITEM_FOCUS != 0 ? out.ItemPercent : 0;
    uint32 bestAATotal = itemPercentForAA;
    if (hasAAFocuses == true)
    {
        for (size_t first = 0, next = 0; first < aaFocuses->size(); first = next)
        {
            EverQuestAAFocus const* firstFocus = (*aaFocuses)[first];
            std::vector<uint32> classPercents;
            uint8 highestRank = 0;
            for (next = first; next < aaFocuses->size() && (*aaFocuses)[next]->AAID == firstFocus->AAID && (*aaFocuses)[next]->Block == firstFocus->Block; ++next)
            {
                EverQuestAAFocus const* aaFocus = (*aaFocuses)[next];
                if (aaFocus->Focus.FocusType != focusType || (isSong == true && aaFocus->IgnoresSongGate == false))
                    continue;
                // D28 (Nathan "Yes, stat buffs too"): an AA focus's minimum cast time is checked against the buff's cast time before the buff cap;
                // an item's keeps the capped time
                if (covers(aaFocus->Focus, EverQuestAA->GetUncappedCastTimeInMS(spellInfo->Id)) == false)
                    continue;
                classPercents.push_back(aaFocus->Focus.Percent);
                highestRank = std::max(highestRank, aaFocus->Rank);
            }
            if (classPercents.empty() == true)
                continue;
            uint32 const total = AddClassFocusPercents(focusType, itemPercentForAA, classPercents);
            if (total <= bestAATotal)
                continue;
            bestAATotal = total;
            out.AAPercent = AddClassFocusPercents(focusType, 0, classPercents);
            out.AAID = firstFocus->AAID;
            out.AARank = highestRank;
        }
    }
    out.Percent = std::max(out.ItemPercent, bestAATotal);
}

bool EverQuestMod::IsReagentExemptFromConservation(uint32 itemTemplateID)
{
    switch (itemTemplateID)
    {
        case EQ_REAGENT_CONSERVATION_EXEMPT_ITEM_ID_ESSENCE_EMERALD:
        case EQ_REAGENT_CONSERVATION_EXEMPT_ITEM_ID_FULIGAN_SOULSTONE:
        case EQ_REAGENT_CONSERVATION_EXEMPT_ITEM_ID_CLOUDY_STONE:
            return true;
        default:
            return false;
    }
}

void EverQuestMod::RefreshItemFocusRangeAuraForPlayer(Player* player)
{
    if (ItemFocusByItemTemplateID.empty() == true)
        return;
    uint32 bestPercent = 0;
    // MW-DEV stage 8 chunk 8.5b: the Face and Arms items in effect count as worn
    for (uint8 equipSlot = EQUIPMENT_SLOT_START; equipSlot < MW_EQUIP_GROUP_COUNT; ++equipSlot)
    {
        Item* item = equipSlot < EQUIPMENT_SLOT_END ? player->GetItemByPos(INVENTORY_SLOT_BAG_0, equipSlot) : player->GetClassContainerItemInEffect(equipSlot);
        if (item == nullptr || item->IsAsleep() == true)        // T1330
            continue;
        auto focusIter = ItemFocusByItemTemplateID.find(item->GetEntry());
        if (focusIter != ItemFocusByItemTemplateID.end() && focusIter->second.FocusType == EQ_ITEM_FOCUS_TYPE_RANGE && focusIter->second.Percent > bestPercent)
            bestPercent = focusIter->second.Percent;
    }
    uint32 wantedSpellID = 0;
    if (bestPercent >= EQ_ITEM_FOCUS_RANGE_PERCENT_LONG)
        wantedSpellID = EQ_ITEM_FOCUS_RANGE_SPELL_ID_LONG;
    else if (bestPercent != 0)
        wantedSpellID = EQ_ITEM_FOCUS_RANGE_SPELL_ID_SHORT;
    for (uint32 spellID : { uint32(EQ_ITEM_FOCUS_RANGE_SPELL_ID_SHORT), uint32(EQ_ITEM_FOCUS_RANGE_SPELL_ID_LONG) })
    {
        if (spellID != wantedSpellID)
            player->RemoveAurasDueToSpell(spellID);
    }
    if (wantedSpellID != 0 && player->HasAura(wantedSpellID) == false)
        player->AddAura(wantedSpellID, player);
}

void EverQuestMod::ApplyItemFocusToSpellAmount(Unit* caster, uint32 focusType, SpellInfo const* spellInfo, int32& amount)
{
    if (caster == nullptr || caster->IsPlayer() == false || amount <= 0 || spellInfo == nullptr)
        return;

    // TAKP's Client::GetActSpellDamage gives a self only spell (ST_Self) no damage focus
    if (focusType == EQ_ITEM_FOCUS_TYPE_DAMAGE && IsSpellAnEQSpell(spellInfo->Id) == true
        && (GetSpellDataForSpellID(spellInfo->Id).FocusTraits & EQ_SPELL_FOCUS_TRAIT_SELF_TARGET) != 0)
        return;

    // As TAKP's damage and heal focus, the added amount is cut down to a whole number
    uint32 percent = GetItemFocusPercentForPlayer(caster->ToPlayer(), focusType, spellInfo);
    if (percent != 0)
        amount += int32((int64(amount) * int64(percent)) / 100);
}

bool EverQuestMod::IsWornEffectSpell(uint32 spellID)
{
    return WornEffectSpellIDs.find(spellID) != WornEffectSpellIDs.end();
}

// EQ bane damage: a weapon's bane adds to each of its hits against a creature of the bane's EQ body type or race.  The converter puts the
// amount on the WOW scale of the weapon's own damage, so it goes on before armor and crits like the rest of the weapon's damage
uint32 EverQuestMod::GetWeaponBaneDamage(Unit* attacker, Unit* victim, WeaponAttackType attackType)
{
    if (attacker == nullptr || victim == nullptr)
        return 0;
    Player* player = attacker->ToPlayer();
    if (player == nullptr)
        return 0;
    Item* weapon = player->GetWeaponForAttack(attackType, true);
    if (weapon == nullptr)
        return 0;
    return GetItemBaneDamage(weapon->GetEntry(), victim);
}

// The same by the weapon alone.  An Assault asks this way (T1310 C): its weapon is the one its class wears, which need not be in the player's hands
uint32 EverQuestMod::GetItemBaneDamage(uint32 itemTemplateID, Unit const* victim) const
{
    Creature const* creature = victim != nullptr ? victim->ToCreature() : nullptr;
    if (creature == nullptr)
        return 0;
    unordered_map<uint32, EverQuestItemTemplate>::const_iterator itemTemplateItr = ItemTemplatesByEntryID.find(itemTemplateID);
    if (itemTemplateItr == ItemTemplatesByEntryID.end() || itemTemplateItr->second.BaneDamage == 0)
        return 0;
    unordered_map<uint32, EverQuestCreature>::const_iterator creatureItr = CreaturesByTemplateID.find(creature->GetEntry());
    if (creatureItr == CreaturesByTemplateID.end())
        return 0;
    EverQuestItemTemplate const& itemTemplate = itemTemplateItr->second;
    EverQuestCreature const& everQuestCreature = creatureItr->second;
    if (itemTemplate.BaneEQBodyType != 0 && itemTemplate.BaneEQBodyType == everQuestCreature.EQBodyType)
        return itemTemplate.BaneDamage;
    if (itemTemplate.BaneEQRaceID != 0 && itemTemplate.BaneEQRaceID == everQuestCreature.EQRaceID)
        return itemTemplate.BaneDamage;
    return 0;
}

// A spell that hits with a weapon (auto shot, and abilities that deal weapon damage) carries that weapon's bane
uint32 EverQuestMod::GetSpellWeaponBaneDamage(Unit* attacker, Unit* victim, SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return 0;
    if (spellInfo->Id != EQ_SPELL_ID_AUTO_SHOT && spellInfo->HasEffect(SPELL_EFFECT_WEAPON_DAMAGE) == false && spellInfo->HasEffect(SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL) == false
        && spellInfo->HasEffect(SPELL_EFFECT_NORMALIZED_WEAPON_DMG) == false && spellInfo->HasEffect(SPELL_EFFECT_WEAPON_PERCENT_DAMAGE) == false)
        return 0;

    // The weapon the spell swings, as Spell picks its attack type
    WeaponAttackType attackType = BASE_ATTACK;
    if (spellInfo->DmgClass == SPELL_DAMAGE_CLASS_MELEE && spellInfo->HasAttribute(SPELL_ATTR3_REQUIRES_OFF_HAND_WEAPON))
        attackType = OFF_ATTACK;
    else if (spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED && spellInfo->IsRangedWeaponSpell())
        attackType = RANGED_ATTACK;
    else if (spellInfo->DmgClass != SPELL_DAMAGE_CLASS_MELEE && spellInfo->DmgClass != SPELL_DAMAGE_CLASS_RANGED && spellInfo->HasAttribute(SPELL_ATTR2_AUTO_REPEAT))
        attackType = RANGED_ATTACK;
    return GetWeaponBaneDamage(attacker, victim, attackType);
}

bool EverQuestMod::IsNeverLootStackItem(uint32 itemTemplateEntryID)
{
    unordered_map<uint32, EverQuestItemTemplate>::const_iterator itemTemplateItr = ItemTemplatesByEntryID.find(itemTemplateEntryID);
    if (itemTemplateItr == ItemTemplatesByEntryID.end())
        return false;
    return itemTemplateItr->second.NeverLootStack;
}

bool EverQuestMod::IsItemEquipAuraSpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;
    if (IsWornEffectSpell(spellInfo->Id) == true)
        return true;

    // Instrument focus spells are a generated dummy aura.  The focus dummy type values are also used by stock WOW dummy auras (Glyph of Life Tap is MiscValue 8), so only generated spells count
    if (spellInfo->World != MW_WORLD_NORRATH)
        return false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].ApplyAuraName != SPELL_AURA_DUMMY)
            continue;
        int32 spellDummyType = spellInfo->Effects[i].MiscValue;
        if (spellDummyType >= EQ_SPELLDUMMYTYPE_BARDFOCUSBRASS && spellDummyType <= EQ_SPELLDUMMYTYPE_BARDFOCUSALL)
            return true;
    }
    return false;
}

void EverQuestMod::RemoveOrphanedItemEquipAurasForPlayer(Player* player)
{
    if (player == nullptr)
        return;

    // Consider held first
    vector<ObjectGuid> equippedItemGUIDs;
    for (uint8 equipSlotIndex = EQUIPMENT_SLOT_START; equipSlotIndex < INVENTORY_SLOT_BAG_END; ++equipSlotIndex)
    {
        Item* equippedItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, equipSlotIndex);
        if (equippedItem != nullptr && equippedItem->IsAsleep() == false)   // T1330: a sleeping item gives no aura
            equippedItemGUIDs.push_back(equippedItem->GetGUID());
    }
    // MW-DEV stage 8 chunk 8.5b: a Face or Arms item (T1174: or an instrument) in effect in its class's container is worn, and its equip auras are not orphans
    for (uint8 group = EQUIPMENT_SLOT_END; group < MW_EQUIP_GROUP_COUNT; ++group)
        if (Item* inEffectItem = player->GetClassContainerItemInEffect(group))
            equippedItemGUIDs.push_back(inEffectItem->GetGUID());

    // Removing an aura invalidates the aura map iterators, so the orphans get identified before any of them are taken off
    vector<pair<uint32, ObjectGuid>> orphanedSpellIDsAndCastItemGUIDs;
    Unit::AuraMap const& ownedAuras = player->GetOwnedAuras();
    for (auto const& auraIter : ownedAuras)
    {
        Aura* aura = auraIter.second;
        if (aura == nullptr)
            continue;
        if (IsItemEquipAuraSpell(aura->GetSpellInfo()) == false)
            continue;

        // An empty cast item guid never matches which is correct (the core always names the item when it applies an equip spell)
        ObjectGuid castItemGUID = aura->GetCastItemGUID();
        if (std::find(equippedItemGUIDs.begin(), equippedItemGUIDs.end(), castItemGUID) != equippedItemGUIDs.end())
            continue;

        orphanedSpellIDsAndCastItemGUIDs.push_back(make_pair(aura->GetId(), castItemGUID));
    }

    // RemoveAurasDueToItemSpell is the same call the core's unequip path uses so this leaves any legitimate copy from a held item alone
    for (auto const& orphanedSpellIDAndCastItemGUID : orphanedSpellIDsAndCastItemGUIDs)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod Removing orphaned item equip aura (spell {}) from player {} with GUID {}, since the item that granted it ({}) is not equipped",
            orphanedSpellIDAndCastItemGUID.first, player->GetName(), player->GetGUID().GetCounter(), orphanedSpellIDAndCastItemGUID.second.ToString());
        player->RemoveAurasDueToItemSpell(orphanedSpellIDAndCastItemGUID.first, orphanedSpellIDAndCastItemGUID.second);
    }
}

uint32 EverQuestMod::GetSlotshiftNextItemTemplateEntryID(uint32 itemTemplateEntryID)
{
    unordered_map<uint32, EverQuestItemTemplate>::const_iterator itemTemplateItr = ItemTemplatesByEntryID.find(itemTemplateEntryID);
    if (itemTemplateItr == ItemTemplatesByEntryID.end())
        return 0;
    return itemTemplateItr->second.SlotshiftNextItemTemplateEntryID;
}

bool EverQuestMod::AreItemTemplatesInSameSlotshiftRing(uint32 itemTemplateEntryID, uint32 otherItemTemplateEntryID)
{
    uint32 curItemTemplateEntryID = GetSlotshiftNextItemTemplateEntryID(itemTemplateEntryID);
    for (uint32 step = 0; step < EQ_SLOTSHIFT_MAX_RING_SIZE && curItemTemplateEntryID != 0 && curItemTemplateEntryID != itemTemplateEntryID; ++step)
    {
        if (curItemTemplateEntryID == otherItemTemplateEntryID)
            return true;
        curItemTemplateEntryID = GetSlotshiftNextItemTemplateEntryID(curItemTemplateEntryID);
    }
    return false;
}

bool EverQuestMod::IsOtherSlotshiftVersionOfUniqueItemEquippedForPlayer(Player* player, Item* item, uint8 replacedEquipSlot)
{
    // Unique (lore) is counted per item entry, and every version of a slotshift item is its own entry, so without this one lore item could be worn twice
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (itemTemplate == nullptr || itemTemplate->MaxCount != 1)
        return false;
    if (GetSlotshiftNextItemTemplateEntryID(item->GetEntry()) == 0)
        return false;
    // MW-DEV stage 8 chunk 8.5b: the Face and Arms items in effect are worn too (replacedEquipSlot 19 or 20 is the one of that group being replaced)
    for (uint8 equipSlot = EQUIPMENT_SLOT_START; equipSlot < MW_EQUIP_GROUP_COUNT; ++equipSlot)
    {
        // The item being swapped out by this equip doesn't count
        if (equipSlot == replacedEquipSlot)
            continue;
        Item* equippedItem = equipSlot < EQUIPMENT_SLOT_END ? player->GetItemByPos(INVENTORY_SLOT_BAG_0, equipSlot) : player->GetClassContainerItemInEffect(equipSlot);
        if (equippedItem == nullptr || equippedItem == item || equippedItem->GetEntry() == item->GetEntry())
            continue;
        if (AreItemTemplatesInSameSlotshiftRing(item->GetEntry(), equippedItem->GetEntry()) == true)
            return true;
    }
    return false;
}

char const* EverQuestMod::GetSlotshiftSlotName(uint32 inventoryType)
{
    switch (inventoryType)
    {
        case INVTYPE_HEAD: return "Head";
        case INVTYPE_EQ_FACE: return "Face";    // MW-DEV stage 8 chunk 8.5b
        case INVTYPE_EQ_ARMS: return "Arms";
        case INVTYPE_NECK: return "Neck";
        case INVTYPE_SHOULDERS: return "Shoulder";
        case INVTYPE_CLOAK: return "Back";
        case INVTYPE_CHEST: return "Chest";
        case INVTYPE_ROBE: return "Chest";
        case INVTYPE_WRISTS: return "Wrist";
        case INVTYPE_HANDS: return "Hands";
        case INVTYPE_WAIST: return "Waist";
        case INVTYPE_LEGS: return "Legs";
        case INVTYPE_FEET: return "Feet";
        case INVTYPE_FINGER: return "Finger";
        case INVTYPE_TRINKET: return "Trinket";
        case INVTYPE_SHIELD: return "Shield";
        case INVTYPE_RANGED: return "Ranged";
        case INVTYPE_HOLDABLE: return "Held In Off Hand";
        case INVTYPE_WEAPON: return "One-Hand";
        case INVTYPE_WEAPONMAINHAND: return "Main Hand";
        case INVTYPE_WEAPONOFFHAND: return "Off Hand";
        case INVTYPE_2HWEAPON: return "Two-Hand";
        default: return "another";
    }
}

bool EverQuestMod::CanPlayerSlotshiftItem(Player* player, Item* item, bool sendFailMessage)
{
    if (player == nullptr)
        return false;

    char const* failMessage = nullptr;
    if (item == nullptr)
        failMessage = "Slotshift Transform has to be used on an item in your bags.";
    else if (item->GetOwnerGUID() != player->GetGUID())
        failMessage = "You can only slotshift your own items.";
    else if (GetSlotshiftNextItemTemplateEntryID(item->GetEntry()) == 0 || sObjectMgr->GetItemTemplate(GetSlotshiftNextItemTemplateEntryID(item->GetEntry())) == nullptr)
        failMessage = "That item can't slotshift.";
    else if (Player::IsEquipmentPos(item->GetPos()) == true)
        failMessage = "Unequip that item before you slotshift it.";
    else if (Player::IsInventoryPos(item->GetPos()) == false)
        failMessage = "The item has to be in your bags to slotshift it.";
    else if (item->IsInTrade() == true)
        failMessage = "You can't slotshift an item that is in a trade.";
    else if (item->GetCount() != 1)
        failMessage = "That item can't slotshift.";
    else if (item->GetUInt32Value(ITEM_FIELD_DURABILITY) < item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY))
        failMessage = "Repair that item before you slotshift it.";
    else
    {
        // Gems and added sockets can't come along to the new version, and they can't be taken out first either
        for (uint8 enchantSlot = SOCK_ENCHANTMENT_SLOT; enchantSlot <= PRISMATIC_ENCHANTMENT_SLOT; ++enchantSlot)
        {
            if (item->GetEnchantmentId(EnchantmentSlot(enchantSlot)) == 0)
                continue;
            failMessage = "Items with gems or added sockets can't slotshift.";
            break;
        }

        // The permanent enchantment stays behind with this version until it comes back, so there has to be room to remember it
        if (failMessage == nullptr && item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) != 0 && IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == true)
        {
            EverQuestPlayerItemEnchantMemoryState* memoryState = GetOrLoadItemEnchantMemoryForPlayer(player);
            uint32 totalRememberedCount = 0;
            for (uint32 rememberedIndex = 0; rememberedIndex < memoryState->RememberedEnchants.size(); ++rememberedIndex)
                totalRememberedCount += memoryState->RememberedEnchants[rememberedIndex].Count;
            if (totalRememberedCount >= EQ_ITEM_ENCHANT_MEMORY_MAX_PER_CHARACTER)
                failMessage = "Too many enchantments are already waiting on other versions of your items, so this enchanted item can't slotshift until some of them return.";
        }
    }

    if (failMessage == nullptr)
        return true;
    if (sendFailMessage == true)
        ChatHandler(player->GetSession()).SendSysMessage(failMessage);
    return false;
}

void EverQuestMod::SlotshiftItemForPlayer(Player* player, Item* item, Spell* slotshiftSpell)
{
    // The cast takes time, so the item gets checked again now that it lands
    if (IsEnabled == false || slotshiftSpell == nullptr || CanPlayerSlotshiftItem(player, item, true) == false)
        return;
    ItemTemplate const* oldItemTemplate = item->GetTemplate();
    uint32 nextItemTemplateEntryID = GetSlotshiftNextItemTemplateEntryID(item->GetEntry());
    ItemTemplate const* nextItemTemplate = sObjectMgr->GetItemTemplate(nextItemTemplateEntryID);
    if (oldItemTemplate == nullptr || nextItemTemplate == nullptr)
        return;

    Item* newItem = Item::CreateItem(nextItemTemplateEntryID, 1, player);
    if (newItem == nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod could not create item {} to slotshift item {} for player {} with GUID {}",
            nextItemTemplateEntryID, item->GetEntry(), player->GetName(), player->GetGUID().GetCounter());
        return;
    }

    // Every version of an item has the same use spells, so the charges left carry over instead of filling back up.  The sign is what makes
    // a spell's charges expendable, so it follows the new version's template
    for (uint8 spellIndex = 0; spellIndex < MAX_ITEM_PROTO_SPELLS; ++spellIndex)
    {
        if (oldItemTemplate->Spells[spellIndex].SpellId <= 0 || oldItemTemplate->Spells[spellIndex].SpellId != nextItemTemplate->Spells[spellIndex].SpellId)
            continue;
        if (nextItemTemplate->Spells[spellIndex].SpellCharges == 0)
            continue;
        int32 remainingCharges = std::abs(item->GetSpellCharges(spellIndex));
        newItem->SetSpellCharges(spellIndex, nextItemTemplate->Spells[spellIndex].SpellCharges < 0 ? -remainingCharges : remainingCharges);
    }

    if (item->IsSoulBound() == true)
        newItem->SetBinding(true);
    newItem->SetGuidValue(ITEM_FIELD_CREATOR, item->GetGuidValue(ITEM_FIELD_CREATOR));

    // The new version takes the old one's bag slot, so the check counts that slot as free
    uint8 bagSlot = item->GetBagSlot();
    uint8 slot = item->GetSlot();
    ItemPosCountVec destination;
    InventoryResult storeResult = player->CanStoreItem(bagSlot, slot, destination, newItem, true);
    if (storeResult != EQUIP_ERR_OK)
    {
        player->SendEquipError(storeResult, newItem, item);
        delete newItem;
        return;
    }
    std::string oldItemName = oldItemTemplate->Name1;
    bool hadPermanentEnchant = item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) != 0;

    // The permanent enchantment stays with this version and returns when the item is slotshifted back into it
    RememberItemEnchantForItem(player, item);
    player->DestroyItem(bagSlot, slot, true);

    // The spell still points at the destroyed item, which may already be freed, so have it look the item up again (it finds nothing now)
    slotshiftSpell->m_targets.Update(player);

    Item* storedItem = player->StoreItem(destination, newItem, true);
    if (storedItem == nullptr)
        return;
    player->ItemAddedQuestCheck(storedItem->GetEntry(), 1);
    bool restoredPermanentEnchant = RestoreRememberedItemEnchantForItem(player, storedItem);

    // Enchantment memory is written to the database right away, so the swapped inventory is saved with it.  Otherwise a crash before the next
    // save would bring back the enchanted old version while its enchantment is also remembered (or lose one that was just paid back)
    if (hadPermanentEnchant == true || restoredPermanentEnchant == true)
    {
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        player->SaveInventoryAndGoldToDB(trans);
        CharacterDatabase.CommitTransaction(trans);
    }
    ChatHandler(player->GetSession()).PSendSysMessage("Your |cffFFFFFF{}|r can now be worn in the {} slot.", oldItemName, GetSlotshiftSlotName(nextItemTemplate->InventoryType));
}

Spell* EverQuestMod::GetActiveItemTransformSpellForPlayer(Player* player)
{
    if (player == nullptr)
        return nullptr;

    // Item clicks cast as generic spells, and Spell::prepare registers the spell as current before the cast runs, so the whole destroy plus create window sees it
    Spell* spell = player->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (spell == nullptr)
        return nullptr;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr)
        return nullptr;
    if (spellInfo->HasEffect(SPELL_EFFECT_CREATE_ITEM) == false && spellInfo->HasEffect(SPELL_EFFECT_CREATE_ITEM_2) == false)
        return nullptr;

    // A transform always pays for the new item with an old one.  A summon clicky that creates an item from nothing must never move an enchantment around
    if (DoesSpellConsumeAnItemForTransform(spell) == false)
        return nullptr;
    return spell;
}

bool EverQuestMod::DoesSpellConsumeAnItemForTransform(Spell* spell)
{
    SpellInfo const* spellInfo = spell->GetSpellInfo();

    // The combines eat the old item as a reagent
    for (uint8 reagentIndex = 0; reagentIndex < MAX_SPELL_REAGENTS; ++reagentIndex)
        if (spellInfo->Reagent[reagentIndex] > 0)
            return true;

    // The expendable clickies eat the item that was clicked
    if (spell->m_CastItem == nullptr)
        return false;
    ItemTemplate const* castItemTemplate = spell->m_CastItem->GetTemplate();
    if (castItemTemplate == nullptr)
        return false;
    for (uint8 spellIndex = 0; spellIndex < MAX_ITEM_PROTO_SPELLS; ++spellIndex)
        if (castItemTemplate->Spells[spellIndex].SpellCharges < 0)
            return true;
    return false;
}

bool EverQuestMod::IsItemConsumedByTransformSpell(Spell* spell, Item* item)
{
    // The clicked item itself, which is how an expendable clicky is spent
    if (spell->m_CastItem == item)
        return true;

    // Or a reagent, which is how the combines spend the item being transformed.  Spell::TakeReagents clears m_CastItem before destroying it when the
    // clicked item is also the reagent, so this branch is what covers that case
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    for (uint8 reagentIndex = 0; reagentIndex < MAX_SPELL_REAGENTS; ++reagentIndex)
        if (spellInfo->Reagent[reagentIndex] > 0 && uint32(spellInfo->Reagent[reagentIndex]) == item->GetEntry())
            return true;
    return false;
}

bool EverQuestMod::IsItemCreatedByTransformSpell(Spell* spell, Item* item)
{
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        if (spellInfo->Effects[effectIndex].Effect != SPELL_EFFECT_CREATE_ITEM && spellInfo->Effects[effectIndex].Effect != SPELL_EFFECT_CREATE_ITEM_2)
            continue;
        if (spellInfo->Effects[effectIndex].ItemType == item->GetEntry())
            return true;
    }
    return false;
}

EverQuestPlayerItemEnchantMemoryState* EverQuestMod::GetOrLoadItemEnchantMemoryForPlayer(Player* player)
{
    EverQuestPlayerItemEnchantMemoryState* memoryState = player->CustomData.GetDefault<EverQuestPlayerItemEnchantMemoryState>(EQ_PLAYER_CUSTOMDATA_ITEMENCHANTMEMORY);
    if (memoryState->Loaded == true)
        return memoryState;

    // Loaded on first use instead of at login, since most characters never transform an enchanted item and this saves them the query
    memoryState->Loaded = true;
    QueryResult queryResult = CharacterDatabase.Query("SELECT `itemEntry`, `enchantId`, `count` FROM `mod_everquest_character_item_enchant_memory` WHERE `guid` = {}",
        player->GetGUID().GetCounter());
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestRememberedItemEnchant rememberedEnchant;
            rememberedEnchant.ItemEntry = fields[0].Get<uint32>();
            rememberedEnchant.EnchantID = fields[1].Get<uint32>();
            rememberedEnchant.Count = fields[2].Get<uint32>();
            if (rememberedEnchant.ItemEntry == 0 || rememberedEnchant.EnchantID == 0 || rememberedEnchant.Count == 0)
                continue;
            memoryState->RememberedEnchants.push_back(rememberedEnchant);
        } while (queryResult->NextRow());
    }
    return memoryState;
}

void EverQuestMod::RememberItemEnchantForTransformedItem(Player* player, Item* item)
{
    if (IsEnabled == false || player == nullptr || item == nullptr)
        return;

    if (item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) == 0)
        return;
    Spell* transformSpell = GetActiveItemTransformSpellForPlayer(player);
    if (transformSpell == nullptr)
        return;
    if (IsItemConsumedByTransformSpell(transformSpell, item) == false)
        return;
    RememberItemEnchantForItem(player, item);
}

void EverQuestMod::RememberItemEnchantForItem(Player* player, Item* item)
{
    if (IsEnabled == false || player == nullptr || item == nullptr)
        return;

    // Only the permanent slot is remembered.  Temporary enchantments (oils, stones, poisons) run on a timer and are not
    uint32 enchantID = item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT);
    if (enchantID == 0)
        return;
    if (IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == false)
        return;
    if (item->GetOwnerGUID() != player->GetGUID())
        return;

    EverQuestPlayerItemEnchantMemoryState* memoryState = GetOrLoadItemEnchantMemoryForPlayer(player);
    uint32 totalRememberedCount = 0;
    for (uint32 rememberedIndex = 0; rememberedIndex < memoryState->RememberedEnchants.size(); ++rememberedIndex)
        totalRememberedCount += memoryState->RememberedEnchants[rememberedIndex].Count;
    if (totalRememberedCount >= EQ_ITEM_ENCHANT_MEMORY_MAX_PER_CHARACTER)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod Not remembering enchantment {} on item {} for player {} with GUID {}, since they already hold the maximum of {} remembered enchantments",
            enchantID, item->GetEntry(), player->GetName(), player->GetGUID().GetCounter(), EQ_ITEM_ENCHANT_MEMORY_MAX_PER_CHARACTER);
        return;
    }

    uint32 newCount = 1;
    bool foundExistingRow = false;
    for (uint32 rememberedIndex = 0; rememberedIndex < memoryState->RememberedEnchants.size(); ++rememberedIndex)
    {
        EverQuestRememberedItemEnchant& rememberedEnchant = memoryState->RememberedEnchants[rememberedIndex];
        if (rememberedEnchant.ItemEntry != item->GetEntry() || rememberedEnchant.EnchantID != enchantID)
            continue;
        ++rememberedEnchant.Count;
        newCount = rememberedEnchant.Count;
        foundExistingRow = true;
        break;
    }
    if (foundExistingRow == false)
    {
        EverQuestRememberedItemEnchant rememberedEnchant;
        rememberedEnchant.ItemEntry = item->GetEntry();
        rememberedEnchant.EnchantID = enchantID;
        rememberedEnchant.Count = 1;
        memoryState->RememberedEnchants.push_back(rememberedEnchant);
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_item_enchant_memory` (`guid`, `itemEntry`, `enchantId`, `count`) VALUES ({}, {}, {}, {}) ON DUPLICATE KEY UPDATE `count` = {}",
        player->GetGUID().GetCounter(), item->GetEntry(), enchantID, newCount, newCount);
    LOG_INFO("module.EverQuest", "EverQuestMod Remembered enchantment {} from item {} for player {} with GUID {}, since a transform consumed that version of the item",
        enchantID, item->GetEntry(), player->GetName(), player->GetGUID().GetCounter());
}

bool EverQuestMod::RestoreRememberedItemEnchantForItem(Player* player, Item* item)
{
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (itemTemplate == nullptr)
        return false;
    if (IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == false)
        return false;

    // A stack shares one set of enchantment fields across every copy in it, so there is nothing sane to put an enchantment back onto
    if (itemTemplate->Stackable != 1 || item->GetCount() != 1)
        return false;

    // Never paint over an enchantment that is already on the item
    if (item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) != 0)
        return false;

    EverQuestPlayerItemEnchantMemoryState* memoryState = GetOrLoadItemEnchantMemoryForPlayer(player);
    for (uint32 rememberedIndex = 0; rememberedIndex < memoryState->RememberedEnchants.size(); ++rememberedIndex)
    {
        EverQuestRememberedItemEnchant& rememberedEnchant = memoryState->RememberedEnchants[rememberedIndex];
        if (rememberedEnchant.ItemEntry != item->GetEntry())
            continue;

        uint32 enchantID = rememberedEnchant.EnchantID;
        uint32 newCount = rememberedEnchant.Count > 0 ? rememberedEnchant.Count - 1 : 0;

        // One remembered enchantment pays out exactly once, so the row is spent here before the item is touched
        if (newCount == 0)
        {
            memoryState->RememberedEnchants.erase(memoryState->RememberedEnchants.begin() + rememberedIndex);
            CharacterDatabase.Execute("DELETE FROM `mod_everquest_character_item_enchant_memory` WHERE `guid` = {} AND `itemEntry` = {} AND `enchantId` = {}",
                player->GetGUID().GetCounter(), item->GetEntry(), enchantID);
        }
        else
        {
            rememberedEnchant.Count = newCount;
            CharacterDatabase.Execute("UPDATE `mod_everquest_character_item_enchant_memory` SET `count` = {} WHERE `guid` = {} AND `itemEntry` = {} AND `enchantId` = {}",
                newCount, player->GetGUID().GetCounter(), item->GetEntry(), enchantID);
        }

        // The item is always freshly created into a bag here, never into an equipped slot, so no stat application is needed
        item->SetEnchantment(PERM_ENCHANTMENT_SLOT, enchantID, 0, 0);
        item->SetState(ITEM_CHANGED, player);
        ChatHandler(player->GetSession()).PSendSysMessage("The enchantment you placed on |cffFFFFFF{}|r has returned with it.", itemTemplate->Name1);
        LOG_INFO("module.EverQuest", "EverQuestMod Restored remembered enchantment {} onto item {} for player {} with GUID {}",
            enchantID, item->GetEntry(), player->GetName(), player->GetGUID().GetCounter());
        return true;
    }
    return false;
}

void EverQuestMod::RestoreRememberedItemEnchantForCreatedItem(Player* player, Item* item)
{
    if (IsEnabled == false || player == nullptr || item == nullptr)
        return;

    Spell* transformSpell = GetActiveItemTransformSpellForPlayer(player);
    if (transformSpell == nullptr)
        return;
    if (IsItemCreatedByTransformSpell(transformSpell, item) == false)
        return;
    RestoreRememberedItemEnchantForItem(player, item);
}

void EverQuestMod::RestoreRememberedItemEnchantForLootedItem(Player* player, Item* item, ObjectGuid lootGUID)
{
    if (IsEnabled == false || player == nullptr || item == nullptr)
        return;

    // A combine that produces more than one item hands back a container that opens into the real items, so the second half of that transform
    // arrives as container loot rather than as a created item
    if (lootGUID.IsItem() == false)
        return;
    RestoreRememberedItemEnchantForItem(player, item);
}

void EverQuestMod::RegisterEQWeaponPoisonProcSpells(SpellInfo* spellInfo)
{
    // Tracking is used for poison based talents
    if (spellInfo == nullptr)
        return;
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        if (spellInfo->Effects[effectIndex].Effect != SPELL_EFFECT_ENCHANT_ITEM_TEMPORARY)
            continue;
        SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(spellInfo->Effects[effectIndex].MiscValue);
        if (enchantEntry == nullptr)
            continue;
        for (uint8 enchantEffectIndex = 0; enchantEffectIndex < MAX_SPELL_ITEM_ENCHANTMENT_EFFECTS; ++enchantEffectIndex)
        {
            if (enchantEntry->type[enchantEffectIndex] != ITEM_ENCHANTMENT_TYPE_COMBAT_SPELL)
                continue;
            if (enchantEntry->spellid[enchantEffectIndex] == 0)
                continue;
            EQWeaponPoisonProcSpellIDs.insert(enchantEntry->spellid[enchantEffectIndex]);
            EQWeaponPoisonApplySpellIDs.insert(spellInfo->Id);
        }
    }
}

bool EverQuestMod::IsSpellAnEQWeaponPoisonProc(uint32 spellID)
{
    return EQWeaponPoisonProcSpellIDs.find(spellID) != EQWeaponPoisonProcSpellIDs.end();
}

bool EverQuestMod::IsSpellAnEQWeaponPoisonApply(uint32 spellID)
{
    return EQWeaponPoisonApplySpellIDs.find(spellID) != EQWeaponPoisonApplySpellIDs.end();
}

// The core's world (MWWorlds.h, from MWWorldIDRange.dbc): lock free, and right from when the DBC stores load
bool EverQuestMod::IsItemTemplateIDAnEQItemTemplateID(uint32 itemTemplateID)
{
    return MWWorlds::GetItemWorld(itemTemplateID) == MW_WORLD_NORRATH;
}

bool EverQuestMod::IsSpellIDAnEQSpellID(uint32 spellID)
{
    return MWWorlds::GetSpellWorld(spellID) == MW_WORLD_NORRATH;
}

static uint64 GetGearSwapLookupKey(uint32 inventoryType, uint32 itemClassID, uint32 itemSubClassID, uint32 eqClassID)
{
    // A gear swap pool is keyed on the properties of the WoW item being worn, plus the EverQuest class of the wearer
    return ((uint64)inventoryType << 48) | ((uint64)itemClassID << 32) | ((uint64)itemSubClassID << 16) | (uint64)eqClassID;
}

static uint32 GetGearSwapStableRoll(uint32 seedA, uint32 seedB, uint32 seedC)
{
    // Picks are rolled from the seeds instead of urand so that a given character keeps the same disguise across every
    // values update, since a fresh roll per update would make the gear visibly churn
    // Note: Claude came up with these values, but they seem to work well but if an issue do analysis on how to make them proper
    uint64 mixedValue = ((uint64)seedA + 0x9E3779B97F4A7C15ull) * 0xBF58476D1CE4E5B9ull;
    mixedValue ^= ((uint64)seedB + 0x165667B19E3779F9ull) * 0x94D049BB133111EBull;
    mixedValue ^= ((uint64)seedC + 0x27D4EB2F165667C5ull) * 0xC2B2AE3D27D4EB4Full;
    mixedValue ^= mixedValue >> 31;
    mixedValue *= 0xFF51AFD7ED558CCDull;
    mixedValue ^= mixedValue >> 29;
    return (uint32)(mixedValue & 0x7FFFFFFFull);
}

static bool IsGearSwapRenderedEquipSlot(uint8 equipSlot)
{
    // Only the slots that actually draw on a character get swapped, so slots like rings still inspect correctly
    switch (equipSlot)
    {
        case EQUIPMENT_SLOT_HEAD:
        case EQUIPMENT_SLOT_SHOULDERS:
        case EQUIPMENT_SLOT_BODY:
        case EQUIPMENT_SLOT_CHEST:
        case EQUIPMENT_SLOT_WAIST:
        case EQUIPMENT_SLOT_LEGS:
        case EQUIPMENT_SLOT_FEET:
        case EQUIPMENT_SLOT_WRISTS:
        case EQUIPMENT_SLOT_HANDS:
        case EQUIPMENT_SLOT_BACK:
        case EQUIPMENT_SLOT_MAINHAND:
        case EQUIPMENT_SLOT_OFFHAND:
        case EQUIPMENT_SLOT_RANGED:
        case EQUIPMENT_SLOT_TABARD: return true;
        default: return false;
    }
}

void EverQuestMod::LoadItemWoWToEQSwapData()
{
    GearSwapCandidatesByLookupKey.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT InventoryType, ItemClassID, ItemSubClassID, EQClassID, ItemTemplateID, ItemDisplayID FROM mod_everquest_item_wow_to_eq_swap;");
    if (!queryResult)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod::LoadItemWoWToEQSwapData found no mod_everquest_item_wow_to_eq_swap rows, so .eqhidewowgear will hide WoW gear instead of swapping it for EverQuest looks");
        return;
    }
    uint32 candidateCount = 0;
    do
    {
        Field* fields = queryResult->Fetch();
        uint32 inventoryType = fields[0].Get<uint32>();
        uint32 itemClassID = fields[1].Get<uint32>();
        uint32 itemSubClassID = fields[2].Get<uint32>();
        uint32 eqClassID = fields[3].Get<uint32>();
        EverQuestGearSwapCandidate swapCandidate;
        swapCandidate.ItemTemplateID = fields[4].Get<uint32>();
        swapCandidate.ItemDisplayID = fields[5].Get<uint32>();
        GearSwapCandidatesByLookupKey[GetGearSwapLookupKey(inventoryType, itemClassID, itemSubClassID, eqClassID)].push_back(swapCandidate);
        ++candidateCount;
    } while (queryResult->NextRow());
    LOG_INFO("module.EverQuest", "EverQuestMod::LoadItemWoWToEQSwapData loaded {} gear swap candidates across {} pools", candidateCount, (uint32)GearSwapCandidatesByLookupKey.size());
}

bool EverQuestMod::TryGetGearSwapPlayerState(Player* player, bool& hideWoWGear, uint8& secondEQClassID, uint8* primaryNorrathEQClassID, uint8* bonusEQClassID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
    if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
        return false;
    hideWoWGear = controllerDataIt->second.HideWoWGear;
    // MW-DEV stage 8 chunk 8.2: the class set's Secondary (its copy in the cache), no longer the settings' cached secondary class
    secondEQClassID = controllerDataIt->second.SecondaryNorrathEQClass;
    if (primaryNorrathEQClassID != nullptr)
        *primaryNorrathEQClassID = controllerDataIt->second.PrimaryNorrathEQClass;
    if (bonusEQClassID != nullptr)
        *bonusEQClassID = controllerDataIt->second.BonusNorrathEQClass;
    return true;
}

uint32 EverQuestMod::GetGearSwapItemTemplateIDForWornItem(uint32 wearingPlayerGUIDCounter, uint8 rolledEQClassID, uint8 fallbackEQClassID, uint8 equipSlot, uint32 itemTemplateID)
{
    ItemTemplate const* itemProto = sObjectMgr->GetItemTemplate(itemTemplateID);
    if (itemProto == nullptr)
        return 0;

    // The rolled class is used when it has a pool for this item, and otherwise the other class fills in
    const vector<EverQuestGearSwapCandidate>* swapCandidates = nullptr;
    auto swapCandidatesItr = GearSwapCandidatesByLookupKey.find(GetGearSwapLookupKey(itemProto->InventoryType, itemProto->Class, itemProto->SubClass, rolledEQClassID));
    if (swapCandidatesItr != GearSwapCandidatesByLookupKey.end())
        swapCandidates = &swapCandidatesItr->second;
    else if (fallbackEQClassID != EQ_EQCLASS_NONE && fallbackEQClassID != rolledEQClassID)
    {
        swapCandidatesItr = GearSwapCandidatesByLookupKey.find(GetGearSwapLookupKey(itemProto->InventoryType, itemProto->Class, itemProto->SubClass, fallbackEQClassID));
        if (swapCandidatesItr != GearSwapCandidatesByLookupKey.end())
            swapCandidates = &swapCandidatesItr->second;
    }

    // Anything with no EverQuest stand-in at all (cloaks, helms, tabards, wands) simply does not render
    if (swapCandidates == nullptr || swapCandidates->empty() == true)
        return 0;

    uint32 candidateIndex = GetGearSwapStableRoll(wearingPlayerGUIDCounter, (uint32)equipSlot, itemTemplateID) % (uint32)swapCandidates->size();
    return swapCandidates->at(candidateIndex).ItemTemplateID;
}

void EverQuestMod::PatchVisibleGearFieldsInValuesUpdate(Player* wearingPlayer, ByteBuffer& valuesUpdateBuf, BuildValuesCachePosPointers& posPointers)
{
    // The wearer's classes are resolved once up front instead of per slot, so building a values update takes RuntimeStateMutex a single time no matter how many pieces of gear travel in it
    // MW-DEV stage 5b (chunk 5b.2): this runs while ANOTHER player's update is built, so the wearer's class set is never read: its classes come from the
    // controller cache under RuntimeStateMutex (written where the cache is synced, CacheClassSetEQClassesForPlayer).  MW-DEV stage 8 chunk 8.2: they are
    // the class set's EverQuest classes, never the class byte's class map base nor the settings' cached secondary class: the first is the Norrath
    // Primary, else the Bonus; the second the Secondary.  A wearer with no EverQuest class (a WoW class with no Secondary, since D17) has no pool, so its
    // gear of other worlds is hidden to a viewer with .eqhidewowgear on, as gear with no stand-in always was
    uint32 wearingPlayerGUIDCounter = wearingPlayer->GetGUID().GetCounter();
    bool wearingPlayerHideWoWGear = false;
    uint8 secondaryEQClassID = EQ_EQCLASS_NONE;
    uint8 primaryNorrathEQClassID = EQ_EQCLASS_NONE;
    uint8 bonusEQClassID = EQ_EQCLASS_NONE;
    TryGetGearSwapPlayerState(wearingPlayer, wearingPlayerHideWoWGear, secondaryEQClassID, &primaryNorrathEQClassID, &bonusEQClassID);
    uint8 primaryEQClassID = primaryNorrathEQClassID != EQ_EQCLASS_NONE ? primaryNorrathEQClassID : bonusEQClassID;

    // Either of the character's two EverQuest classes can drive the look, and which one it is stays fixed per character
    uint8 rolledEQClassID = primaryEQClassID;
    uint8 fallbackEQClassID = secondaryEQClassID;
    if (secondaryEQClassID != EQ_EQCLASS_NONE && secondaryEQClassID != primaryEQClassID && (GetGearSwapStableRoll(wearingPlayerGUIDCounter, 0, 0) % 2) == 1)
    {
        rolledEQClassID = secondaryEQClassID;
        fallbackEQClassID = primaryEQClassID;
    }

    for (uint8 equipSlot = 0; equipSlot < EQUIPMENT_SLOT_END; ++equipSlot)
    {
        uint16 entryFieldIndex = (uint16)(PLAYER_VISIBLE_ITEM_1_ENTRYID + (equipSlot * 2));
        unordered_map<uint16, uint32>::const_iterator entryPosItr = posPointers.other.find(entryFieldIndex);
        if (entryPosItr != posPointers.other.end() && IsGearSwapRenderedEquipSlot(equipSlot) == true)
        {
            // MW-DEV 66f (66e design Rev 2 M2): each entry is judged by its own world, so only Azeroth-world gear is swapped.  With 66e the fields
            // carry the shown world's looks, and a Norrath look is never WoW gear; a Midgard entry never reaches these fields under the 2026-12-15
            // descope, so this guard changes nothing today.  The viewer's hide wins over a transmog of Azeroth gear (O-293 T7)
            uint32 visibleItemID = valuesUpdateBuf.read<uint32>(entryPosItr->second);
            ItemTemplate const* visibleItemTemplate = visibleItemID != 0 ? sObjectMgr->GetItemTemplate(visibleItemID) : nullptr;
            if (visibleItemTemplate != nullptr && visibleItemTemplate->World == MW_WORLD_AZEROTH && IsItemTemplateIDAnEQItemTemplateID(visibleItemID) == false)
                valuesUpdateBuf.put(entryPosItr->second, GetGearSwapItemTemplateIDForWornItem(wearingPlayerGUIDCounter, rolledEQClassID, fallbackEQClassID, equipSlot, visibleItemID));
        }

        // EverQuest has no enchant visuals (weapon glows, shoulder inscriptions), so clear any enchant being sent
        unordered_map<uint16, uint32>::const_iterator enchantPosItr = posPointers.other.find((uint16)(entryFieldIndex + 1));
        if (enchantPosItr != posPointers.other.end())
        {
            if (valuesUpdateBuf.read<uint32>(enchantPosItr->second) != 0)
                valuesUpdateBuf.put(enchantPosItr->second, (uint32)0);
        }
    }
}

uint32 EverQuestMod::GetNPCEquipItemTemplateIDForItemTemplate(uint32 itemTemplateID)
{
    if (ItemTemplatesByEntryID.find(itemTemplateID) == ItemTemplatesByEntryID.end())
        return itemTemplateID;
    else
        return ItemTemplatesByEntryID[itemTemplateID].ItemTemplateEntryIDForNPCEquip;
}

uint32 EverQuestMod::GetWornEffectSpellIDForItemTemplate(uint32 itemTemplateID)
{
    if (ItemTemplatesByEntryID.find(itemTemplateID) == ItemTemplatesByEntryID.end())
        return 0;
    else
        return ItemTemplatesByEntryID[itemTemplateID].WornEffectSpellID;
}

bool EverQuestMod::IsItemEQClassAllowedForPlayer(Player* player, uint32 itemTemplateID)
{
    // No EQ template data = allowed
    auto itemTemplateItr = ItemTemplatesByEntryID.find(itemTemplateID);
    if (itemTemplateItr == ItemTemplatesByEntryID.end())
        return true;

    // Zero mask = all
    uint32 allowedEQClassMask = itemTemplateItr->second.AllowedEQClassMask;
    if (allowedEQClassMask == 0)
        return true;

    // MW-DEV stage 8 chunk 8.2 (research 12 section 9, the coordinator's point 4): a mask naming every EverQuest class is every class (food, drink, bags,
    // trade goods: as the Azeroth handler takes an AllowableClass naming every playable class), so it needs no EverQuest class
    if ((allowedEQClassMask & EQ_EQCLASS_ALL_MASK) == EQ_EQCLASS_ALL_MASK)
        return true;
    if (player == nullptr)
        return false;
    // A character being created has no class set yet: its outfit is judged at its first login, by the class whose slot it is in (the changeover)
    if (player->GetClassSet().loaded == false)
        return true;

    // MW-DEV stage 8 chunk 8.2: the ACTIVE EverQuest classes of the class set (a Norrath Primary, the Secondary, the Bonus; GetEQClassesForPlayer without
    // the permission clause), never the class byte's class map base nor the settings' cached secondary class.  So since D17 a WoW class with no Secondary
    // has no EverQuest class here (the owner's Y1 for worn gear, W4 for scrolls).  An item worn in a class's slot is judged by that class in the core
    // first (Player::CanClassWearItem); this answer for one is implied by it (the core's owner is an active Norrath class the mask names)
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, false))
        if ((allowedEQClassMask & (1u << (eqClass.EQClassID - 1))) != 0)
            return true;
    return false;
}

bool EverQuestMod::TryGetEQClassFilterBitsForPlayer(Player* player, uint32& eqClassBits)
{
    eqClassBits = 0;
    if (player == nullptr || player->GetClassSet().loaded == false)
        return false;
    // MW-DEV stage 8 chunk 8.2: the active EverQuest classes of the class set, as IsItemEQClassAllowedForPlayer.  Known even when there is none (a WoW
    // class with no Secondary): then only the items every class may use pass the filter
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, false))
        eqClassBits |= 1u << (eqClass.EQClassID - 1);
    return true;
}

bool EverQuestMod::IsItemEQClassAllowedForClassBits(uint32 itemTemplateID, uint32 eqClassBits, bool eqClassBitsKnown)
{
    unordered_map<uint32, EverQuestItemTemplate>::const_iterator itemTemplateItr = ItemTemplatesByEntryID.find(itemTemplateID);
    if (itemTemplateItr == ItemTemplatesByEntryID.end())
        return true;
    uint32 allowedEQClassMask = itemTemplateItr->second.AllowedEQClassMask;
    if (allowedEQClassMask == 0)
        return true;
    // MW-DEV stage 8 chunk 8.2: a mask naming every EverQuest class is every class (IsItemEQClassAllowedForPlayer's rule)
    if ((allowedEQClassMask & EQ_EQCLASS_ALL_MASK) == EQ_EQCLASS_ALL_MASK)
        return true;
    if (eqClassBitsKnown == false)
        return true;
    return (allowedEQClassMask & eqClassBits) != 0;
}

// A quest combiner (the Long Wooden Box) carries each of its combines as a use spell with the components as reagents.  The core would cast every one
// of them, so this casts the first the player has the components for (the client asks for the same one), or the first when none, which names what's
// missing.  Returns true when it handled the use
bool EverQuestMod::HandleCombinerItemUse(Player* player, Item* item, SpellCastTargets const& targets, uint8 castCount, uint32 glyphIndex)
{
    if (player == nullptr || item == nullptr || item->GetTemplate() == nullptr)
        return false;
    ItemTemplate const* proto = item->GetTemplate();
    std::vector<SpellInfo const*> combineSpells;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        _Spell const& spellData = proto->Spells[i];
        if (spellData.SpellId == 0 || spellData.SpellTrigger != ITEM_SPELLTRIGGER_ON_USE)
            continue;
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellData.SpellId);
        if (spellInfo == nullptr || spellInfo->Reagent[0] <= 0)
            return false;
        combineSpells.push_back(spellInfo);
    }
    if (combineSpells.size() < 2)
        return false;

    SpellInfo const* combineSpell = combineSpells.front();
    for (SpellInfo const* spellInfo : combineSpells)
    {
        bool hasComponents = true;
        for (uint8 reagentIndex = 0; reagentIndex < MAX_SPELL_REAGENTS; ++reagentIndex)
            if (spellInfo->Reagent[reagentIndex] > 0 && player->HasItemCount(spellInfo->Reagent[reagentIndex], spellInfo->ReagentCount[reagentIndex]) == false)
                hasComponents = false;
        if (hasComponents == true)
        {
            combineSpell = spellInfo;
            break;
        }
    }

    if (player->HasSpellCooldown(combineSpell->Id) == true)
    {
        Spell::SendCastResult(player, combineSpell, castCount, SPELL_FAILED_NOT_READY);
        return true;
    }
    Spell* spell = new Spell(player, combineSpell, TRIGGERED_NONE);
    spell->m_CastItem = item;
    spell->m_cast_count = castCount;
    spell->m_glyphIndex = glyphIndex;
    spell->prepare(&targets);
    return true;
}
