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

// Aura rules: tracked aura effects, the haste cap, highest-only attack power, slow on bosses, per-caster damage over time copies, aura amounts through a save, bear form armor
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
#include "MWMetaMgr.h"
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

static const uint64 EQ_AURA_EFFECT_TRACKING_KEY_PLAYERS = UINT64_MAX;

uint64 EverQuestMod::GetAuraEffectTrackingKeyForUnit(Unit* unit)
{
    if (unit->IsPlayer() == true)
        return EQ_AURA_EFFECT_TRACKING_KEY_PLAYERS;
    return GetMapInstanceKey(unit->GetMap());
}

AuraEffect* EverQuestMod::GetTrackedAuraEffectOnUnit(Unit* unit, uint32 spellID, uint8 effectIndex, ObjectGuid casterGUID)
{
    AuraApplication* auraApplication = unit->GetAuraApplication(spellID, casterGUID);
    if (auraApplication == nullptr)
        return nullptr;

    // An effect the unit was immune to never becomes part of the application
    if ((auraApplication->GetEffectsToApply() & (1 << effectIndex)) == 0)
        return nullptr;
    return auraApplication->GetBase()->GetEffect(effectIndex);
}

// The haste cap and the attack power rule move a buff's amount elsewhere (a buff held back has zero, and the one carrying the haste total has more than its
// own), so the core's highest only spell group rule has to compare what each buff is worth by itself.  Otherwise a weak haste clicky replaces a far better
// buff that is only held back, and a better buff is refused by one that carries the total
int32 EverQuestMod::GetExclusiveAuraAmountForEffect(Unit const* target, AuraEffect const* auraEffect)
{
    Unit* unit = const_cast<Unit*>(target);
    uint64 trackingKey = GetAuraEffectTrackingKeyForUnit(unit);
    uint32 spellID = auraEffect->GetId();
    uint8 effectIndex = auraEffect->GetEffIndex();
    ObjectGuid casterGUID = auraEffect->GetCasterGUID();

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto hasteMapIter = EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.find(trackingKey);
    if (hasteMapIter != EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.end())
    {
        auto hasteIter = hasteMapIter->second.find(unit->GetGUID());
        if (hasteIter != hasteMapIter->second.end())
            for (EverQuestUnitHasteAuraEffect const& trackedEffect : hasteIter->second)
                if (trackedEffect.SpellID == spellID && trackedEffect.EffectIndex == effectIndex && trackedEffect.CasterGUID == casterGUID)
                    return trackedEffect.NaturalAmount;
    }
    auto attackPowerMapIter = EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.find(trackingKey);
    if (attackPowerMapIter != EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.end())
    {
        auto attackPowerIter = attackPowerMapIter->second.find(unit->GetGUID());
        if (attackPowerIter != attackPowerMapIter->second.end())
            for (EverQuestUnitAttackPowerAuraEffect const& trackedEffect : attackPowerIter->second)
                if (trackedEffect.SpellID == spellID && trackedEffect.EffectIndex == effectIndex && trackedEffect.CasterGUID == casterGUID)
                    return trackedEffect.NaturalAmount;
    }
    return auraEffect->GetAmount();
}

void EverQuestMod::TrackEQHasteAurasAndEnforceCapOnAuraApply(Unit* unit, Aura* aura)
{
    if (ConfigSpellHasteCapEnabled == false)
        return;
    uint32 spellID = aura->GetId();
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return;
    if (IsSpellAnEQSpell(spellID) == false)
        return;
    // The Meta mechanic spells' haste is exempt from the cap by design (research 36 D1743, as the class auras' was)
    if (MWMetaMechanics::IsMechanicSpell(spellID) == true)
        return;
    // So is the hand-built AAs' (36-X6: Ranger's Reflex)
    if (EverQuestAA->IsHandBuiltExemptSpell(spellID) == true)
        return;

    // Only positive melee/ranged haste effects count against the cap (slows stay untouched)
    bool hasPositiveHasteEffect = false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        AuraEffect* auraEffect = aura->GetEffect(i);
        if (auraEffect == nullptr)
            continue;
        AuraType auraType = auraEffect->GetAuraType();
        if (auraType != SPELL_AURA_MOD_MELEE_HASTE && auraType != SPELL_AURA_MOD_RANGED_HASTE)
            continue;
        if (auraEffect->GetAmount() <= 0)
            continue;
        hasPositiveHasteEffect = true;
        break;
    }
    if (hasPositiveHasteEffect == false)
        return;

    // Only the lookup needs the lock (the vector itself is only touched by the unit's own map thread)
    vector<EverQuestUnitHasteAuraEffect>* trackedHasteAuraEffects = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        trackedHasteAuraEffects = &EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID[GetAuraEffectTrackingKeyForUnit(unit)][unit->GetGUID()];
    }

    // EQ haste category comes from the spell row, falling back to worn-spell lookup then the spell/song for safety
    uint32 hasteType = GetSpellDataForSpellID(spellID).HasteType;
    if (hasteType == EQ_HASTE_TYPE_NONE)
        hasteType = IsWornEffectSpell(spellID) == true ? EQ_HASTE_TYPE_WORNITEM : EQ_HASTE_TYPE_SPELL_V1;

    // Capture the natural (pre-cap) amounts.  Buff refreshes reset effect amounts to their recalculated natural values before this hook fires, so the current amount is always the natural amount here
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        AuraEffect* auraEffect = aura->GetEffect(i);
        if (auraEffect == nullptr)
            continue;
        AuraType auraType = auraEffect->GetAuraType();
        if (auraType != SPELL_AURA_MOD_MELEE_HASTE && auraType != SPELL_AURA_MOD_RANGED_HASTE)
            continue;
        if (auraEffect->GetAmount() <= 0)
            continue;

        bool foundExisting = false;
        for (EverQuestUnitHasteAuraEffect& trackedHasteAuraEffect : *trackedHasteAuraEffects)
        {
            if (trackedHasteAuraEffect.SpellID == spellID && trackedHasteAuraEffect.CasterGUID == aura->GetCasterGUID() && trackedHasteAuraEffect.EffectIndex == i)
            {
                trackedHasteAuraEffect.NaturalAmount = auraEffect->GetAmount();
                foundExisting = true;
                break;
            }
        }
        if (foundExisting == false)
        {
            EverQuestUnitHasteAuraEffect trackedHasteAuraEffect;
            trackedHasteAuraEffect.SpellID = spellID;
            trackedHasteAuraEffect.CasterGUID = aura->GetCasterGUID();
            trackedHasteAuraEffect.EffectIndex = i;
            trackedHasteAuraEffect.AuraType = (uint32)auraType;
            trackedHasteAuraEffect.NaturalAmount = auraEffect->GetAmount();
            trackedHasteAuraEffect.HasteType = hasteType;
            trackedHasteAuraEffects->push_back(trackedHasteAuraEffect);
        }
    }

    EnforceEQHastePercentCapOnUnit(unit, *trackedHasteAuraEffects);
}

void EverQuestMod::UntrackEQHasteAurasAndEnforceCapOnAuraRemove(Unit* unit, Aura* aura)
{
    if (ConfigSpellHasteCapEnabled == false)
        return;
    uint32 spellID = aura->GetId();
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return;

    // Only the lookup needs the lock (the vector itself is only touched by the unit's own map thread)
    vector<EverQuestUnitHasteAuraEffect>* trackedHasteAuraEffects = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto trackedMapIter = EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.find(GetAuraEffectTrackingKeyForUnit(unit));
        if (trackedMapIter == EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.end())
            return;
        auto trackedIter = trackedMapIter->second.find(unit->GetGUID());
        if (trackedIter == trackedMapIter->second.end())
            return;
        trackedHasteAuraEffects = &trackedIter->second;
    }

    bool removedAny = false;
    for (vector<EverQuestUnitHasteAuraEffect>::iterator effectIter = trackedHasteAuraEffects->begin(); effectIter != trackedHasteAuraEffects->end();)
    {
        if (effectIter->SpellID == spellID && effectIter->CasterGUID == aura->GetCasterGUID())
        {
            effectIter = trackedHasteAuraEffects->erase(effectIter);
            removedAny = true;
        }
        else
            ++effectIter;
    }
    if (removedAny == false)
        return;

    if (trackedHasteAuraEffects->empty() == true)
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto trackedMapIter = EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.find(GetAuraEffectTrackingKeyForUnit(unit));
        if (trackedMapIter != EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.end())
        {
            trackedMapIter->second.erase(unit->GetGUID());
            if (trackedMapIter->second.empty())
                EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID.erase(trackedMapIter);
        }
        return;
    }

    EnforceEQHastePercentCapOnUnit(unit, *trackedHasteAuraEffects);
}

void EverQuestMod::EnforceEQHastePercentCapOnUnit(Unit* unit, vector<EverQuestUnitHasteAuraEffect>& trackedHasteAuraEffects)
{
    float capPercent = GetEQHasteCapPercentForUnit(unit);
    uint8 unitLevel = unit->GetLevel();

    // EQ haste never stacks within a category (worn/item, spell/song/clicky, v2, v3) - only the strongest effect of each category applies and
    // the categories then add together additively, matching TAKP Mob::GetHaste, with v3 added on after the cap.  WoW stacks haste auras multiplicatively, so the capped additive
    // total is handed to a single carrier effect and every other tracked effect is clamped to zero.  Losing and zeroed effects stay on the unit as
    // visible buffs and go back into the running the moment the enforcement runs again.  Melee and ranged process independently
    uint32 auraTypesToProcess[2] = { SPELL_AURA_MOD_MELEE_HASTE, SPELL_AURA_MOD_RANGED_HASTE };
    for (uint32 auraType : auraTypesToProcess)
    {
        // Find the strongest active effect per category (haste types 1 = worn, 2 = spell/song/clicky, 3 = v2, 4 = v3)
        int winnerIndexByHasteType[5] = { -1, -1, -1, -1, -1 };
        for (size_t i = 0; i < trackedHasteAuraEffects.size(); ++i)
        {
            EverQuestUnitHasteAuraEffect& trackedHasteAuraEffect = trackedHasteAuraEffects[i];
            if (trackedHasteAuraEffect.AuraType != auraType)
                continue;
            if (GetTrackedAuraEffectOnUnit(unit, trackedHasteAuraEffect.SpellID, trackedHasteAuraEffect.EffectIndex, trackedHasteAuraEffect.CasterGUID) == nullptr)
                continue;
            uint32 hasteType = trackedHasteAuraEffect.HasteType;
            if (hasteType < EQ_HASTE_TYPE_WORNITEM || hasteType > EQ_HASTE_TYPE_SPELL_V3)
                hasteType = EQ_HASTE_TYPE_SPELL_V1;
            int winnerIndex = winnerIndexByHasteType[hasteType];
            if (winnerIndex == -1 || trackedHasteAuraEffect.NaturalAmount > trackedHasteAuraEffects[winnerIndex].NaturalAmount)
                winnerIndexByHasteType[hasteType] = (int)i;
        }

        // In TAKP worn haste is capped at 10 until level 26, and v2 haste only works at level 50+ and adds at most 10.  Both are ceilings out of the TAKP level rules, the same
        // as the total caps in GetEQHasteCapPercentForUnit, so they take the same EverQuest.Spells.HasteCapMod scaling and stay in proportion with the total cap
        float categoryCapMod = ConfigSpellHasteCapMod < 0.0f ? 0.0f : ConfigSpellHasteCapMod;
        float wornBelowLevel26CapPercent = 10.0f * categoryCapMod;
        float spellV2MaxContributionPercent = 10.0f * categoryCapMod;
        float spellV3MaxContributionPercent = (unitLevel > 50 ? 25.0f : 10.0f) * categoryCapMod;

        float contributionsByHasteType[5] = { 0, 0, 0, 0, 0 };
        if (winnerIndexByHasteType[1] >= 0)
        {
            float wornAmount = (float)trackedHasteAuraEffects[winnerIndexByHasteType[1]].NaturalAmount;
            contributionsByHasteType[1] = unitLevel > 25 ? wornAmount : std::min(wornAmount, wornBelowLevel26CapPercent);
        }
        if (winnerIndexByHasteType[2] >= 0)
            contributionsByHasteType[2] = (float)trackedHasteAuraEffects[winnerIndexByHasteType[2]].NaturalAmount;
        if (winnerIndexByHasteType[3] >= 0 && unitLevel > 49)
            contributionsByHasteType[3] = std::min((float)trackedHasteAuraEffects[winnerIndexByHasteType[3]].NaturalAmount, spellV2MaxContributionPercent);

        float totalPercent = contributionsByHasteType[EQ_HASTE_TYPE_WORNITEM] + contributionsByHasteType[EQ_HASTE_TYPE_SPELL_V1] + contributionsByHasteType[EQ_HASTE_TYPE_SPELL_V2];
        float cappedTotalPercent = std::min(totalPercent, capPercent);
        int32 cappedTotalAmount = (int32)std::lround(cappedTotalPercent);

        // A cap that lands on a fraction (the level rules scaled by EverQuest.Spells.HasteCapMod) is rounded down to it rather than past it
        if ((float)cappedTotalAmount > capPercent)
            cappedTotalAmount = (int32)std::floor(capPercent);

        // v3 is the one category that goes on top of the cap.  Its ceiling takes the same scaling and can land on a fraction too (25 at 0.5 is 12.5), so it rounds down the same way
        if (winnerIndexByHasteType[EQ_HASTE_TYPE_SPELL_V3] >= 0)
            cappedTotalAmount += (int32)std::floor(std::min((float)trackedHasteAuraEffects[winnerIndexByHasteType[EQ_HASTE_TYPE_SPELL_V3]].NaturalAmount, spellV3MaxContributionPercent));

        // The whole total rides on the strongest category winner and everything else is zeroed, because the unit multiplies its haste effects together and each
        // applied amount is a whole percent.  Splitting the total across the effects has to round every factor, and the rounded factors multiply out short of the
        // target (15% and 30% give 1.495, not the 1.50 a 50% cap calls for), so the ceiling could never actually be reached.  One carrier makes the applied total
        // exact at any cap.  Nothing player facing reads these amounts - the buff tooltip is the spell's own description text - and losing the carrier's aura runs
        // the enforcement again off the aura remove hook, which hands the total to whatever is left
        bool carrierAssigned = false;
        for (size_t i = 0; i < trackedHasteAuraEffects.size(); ++i)
        {
            EverQuestUnitHasteAuraEffect& trackedHasteAuraEffect = trackedHasteAuraEffects[i];
            if (trackedHasteAuraEffect.AuraType != auraType)
                continue;
            AuraEffect* auraEffect = GetTrackedAuraEffectOnUnit(unit, trackedHasteAuraEffect.SpellID, trackedHasteAuraEffect.EffectIndex, trackedHasteAuraEffect.CasterGUID);
            if (auraEffect == nullptr)
                continue;
            uint32 hasteType = trackedHasteAuraEffect.HasteType;
            if (hasteType < EQ_HASTE_TYPE_WORNITEM || hasteType > EQ_HASTE_TYPE_SPELL_V3)
                hasteType = EQ_HASTE_TYPE_SPELL_V1;

            int32 newAmount = 0;
            if (carrierAssigned == false && winnerIndexByHasteType[hasteType] == (int)i)
            {
                newAmount = cappedTotalAmount;
                carrierAssigned = true;
            }
            if (auraEffect->GetAmount() != newAmount)
                auraEffect->ChangeAmount(newAmount);
        }
    }
}

float EverQuestMod::GetEQHasteCapPercentForUnit(Unit* unit)
{
    // Follows TAKP Client::GetHasteCap and NPC::GetHasteCap, with the config value taking the place of the 60+ player rule value.
    // Every cap that comes out of the TAKP level rules gets scaled by the config mod, since those aren't directly configurable.
    // ConfigSpellHasteCapPercent is already the finished 60+ player value, so it is deliberately left unscaled
    float capMod = ConfigSpellHasteCapMod < 0.0f ? 0.0f : ConfigSpellHasteCapMod;
    if (unit->IsPlayer() == true)
    {
        uint8 level = unit->GetLevel();
        if (level > 59)
            return ConfigSpellHasteCapPercent < 0 ? 0 : ConfigSpellHasteCapPercent;
        else if (level > 50)
            return 85.0f * capMod;
        else
            return (float)(level + 25) * capMod;
    }

    // Non-charmed pets cap based on their and their owner's level, and all other creatures are effectively uncapped.  TAKP's NPC::GetHasteCap returns totals
    // where 100 is no haste at all (a pet's 110 + level, a creature's 250), and the cap here is the bonus alone, so the 100 is off both
    Unit* owner = unit->GetOwner();
    if (owner != nullptr && unit->GetCharmerGUID().IsEmpty() == true)
    {
        int capPercent = 10 + (int)unit->GetLevel();
        capPercent += std::max(0, (int)owner->GetLevel() - 39);
        capPercent += std::max(0, (int)owner->GetLevel() - 60);
        return (float)capPercent * capMod;
    }
    return 150.0f * capMod;
}

bool EverQuestMod::DoesAuraHaveAttackPowerEffect(Aura* aura)
{
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    if (spellInfo == nullptr)
        return false;
    return spellInfo->HasAura(SPELL_AURA_MOD_ATTACK_POWER) == true || spellInfo->HasAura(SPELL_AURA_MOD_RANGED_ATTACK_POWER) == true;
}

bool EverQuestMod::IsHighestOnlyAttackPowerSpell(uint32 spellID)
{
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
    if (spellInfo == nullptr)
        return false;

    // The stock WOW flat attack power buffs (Battle Shout, Blessing of Might) and reductions (Demoralizing Shout, Curse of Weakness) already refuse to stack within their own
    // kind through spell groups 1004 and 1062, so they take part here too and the EQ spells join those same pools instead of adding on top of them
    SpellInfo const* firstRankSpellInfo = spellInfo->GetFirstRankSpell();
    uint32 firstRankSpellID = firstRankSpellInfo != nullptr ? firstRankSpellInfo->Id : spellID;
    if (sSpellMgr->IsSpellMemberOfSpellGroup(firstRankSpellID, SpellGroup(EQ_WOW_FLAT_ATTACK_POWER_BUFF_SPELL_GROUP_ID)) == true)
        return true;
    if (sSpellMgr->IsSpellMemberOfSpellGroup(firstRankSpellID, SpellGroup(EQ_WOW_FLAT_ATTACK_POWER_DEBUFF_SPELL_GROUP_ID)) == true)
        return true;

    // Everything else has to be a converted EverQuest spell
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return false;

    // Worn item effects are their own additive bucket in EverQuest and stack with spell attack power, and passives are not buffs a player stacked on themselves
    if (IsWornEffectSpell(spellID) == true)
        return false;
    if (spellInfo->IsPassive() == true)
        return false;
    return true;
}

void EverQuestMod::TrackAttackPowerAurasAndEnforceHighestOnlyOnAuraApply(Unit* unit, Aura* aura)
{
    if (ConfigSpellAttackPowerHighestOnlyEnabled == false)
        return;
    if (DoesAuraHaveAttackPowerEffect(aura) == false)
        return;
    uint32 spellID = aura->GetId();
    if (IsHighestOnlyAttackPowerSpell(spellID) == false)
        return;

    // Capture the natural (unclamped) amounts.  Buff refreshes reset effect amounts to their recalculated natural values before this/ hook fires, so the current amount is the natural amount
    // except for an effect that was already clamped to zero when the character was saved, which comes back clamped and has to be recovered from the spell data
    Unit* caster = aura->GetCaster();
    bool isBardSong = BardSongEffectSpellIDs.find(spellID) != BardSongEffectSpellIDs.end();
    EverQuestUnitAttackPowerAuraEffect newAttackPowerAuraEffects[MAX_SPELL_EFFECTS];
    uint8 newAttackPowerAuraEffectCount = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        AuraEffect* auraEffect = aura->GetEffect(i);
        if (auraEffect == nullptr)
            continue;
        AuraType auraType = auraEffect->GetAuraType();
        if (auraType != SPELL_AURA_MOD_ATTACK_POWER && auraType != SPELL_AURA_MOD_RANGED_ATTACK_POWER)
            continue;

        int32 naturalAmount = auraEffect->GetAmount();
        if (naturalAmount == 0)
        {
            int32 baseAmount = auraEffect->GetBaseAmount();
            naturalAmount = aura->GetSpellInfo()->Effects[i].CalcValue(caster, &baseAmount);
        }
        if (naturalAmount == 0)
            continue;

        newAttackPowerAuraEffects[newAttackPowerAuraEffectCount].SpellID = spellID;
        newAttackPowerAuraEffects[newAttackPowerAuraEffectCount].CasterGUID = aura->GetCasterGUID();
        newAttackPowerAuraEffects[newAttackPowerAuraEffectCount].EffectIndex = i;
        newAttackPowerAuraEffects[newAttackPowerAuraEffectCount].AuraType = (uint32)auraType;
        newAttackPowerAuraEffects[newAttackPowerAuraEffectCount].NaturalAmount = naturalAmount;
        newAttackPowerAuraEffects[newAttackPowerAuraEffectCount].IsBardSong = isBardSong;
        ++newAttackPowerAuraEffectCount;
    }
    if (newAttackPowerAuraEffectCount == 0)
        return;

    // Only the lookup needs the lock (the vector itself is only touched by the unit's own map thread)
    vector<EverQuestUnitAttackPowerAuraEffect>* trackedAttackPowerAuraEffects = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        trackedAttackPowerAuraEffects = &EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID[GetAuraEffectTrackingKeyForUnit(unit)][unit->GetGUID()];
    }

    for (uint8 i = 0; i < newAttackPowerAuraEffectCount; ++i)
    {
        EverQuestUnitAttackPowerAuraEffect& newAttackPowerAuraEffect = newAttackPowerAuraEffects[i];
        bool foundExisting = false;
        for (EverQuestUnitAttackPowerAuraEffect& trackedAttackPowerAuraEffect : *trackedAttackPowerAuraEffects)
        {
            if (trackedAttackPowerAuraEffect.SpellID == newAttackPowerAuraEffect.SpellID && trackedAttackPowerAuraEffect.CasterGUID == newAttackPowerAuraEffect.CasterGUID
                && trackedAttackPowerAuraEffect.EffectIndex == newAttackPowerAuraEffect.EffectIndex)
            {
                trackedAttackPowerAuraEffect.NaturalAmount = newAttackPowerAuraEffect.NaturalAmount;
                foundExisting = true;
                break;
            }
        }
        if (foundExisting == false)
            trackedAttackPowerAuraEffects->push_back(newAttackPowerAuraEffect);
    }

    EnforceHighestOnlyAttackPowerOnUnit(unit, *trackedAttackPowerAuraEffects);
}

void EverQuestMod::UntrackAttackPowerAurasAndEnforceHighestOnlyOnAuraRemove(Unit* unit, Aura* aura)
{
    if (ConfigSpellAttackPowerHighestOnlyEnabled == false)
        return;
    if (DoesAuraHaveAttackPowerEffect(aura) == false)
        return;
    uint32 spellID = aura->GetId();

    // Only the lookup needs the lock (the vector itself is only touched by the unit's own map thread)
    vector<EverQuestUnitAttackPowerAuraEffect>* trackedAttackPowerAuraEffects = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto trackedMapIter = EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.find(GetAuraEffectTrackingKeyForUnit(unit));
        if (trackedMapIter == EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.end())
            return;
        auto trackedIter = trackedMapIter->second.find(unit->GetGUID());
        if (trackedIter == trackedMapIter->second.end())
            return;
        trackedAttackPowerAuraEffects = &trackedIter->second;
    }

    bool removedAny = false;
    for (vector<EverQuestUnitAttackPowerAuraEffect>::iterator effectIter = trackedAttackPowerAuraEffects->begin(); effectIter != trackedAttackPowerAuraEffects->end();)
    {
        if (effectIter->SpellID == spellID && effectIter->CasterGUID == aura->GetCasterGUID())
        {
            effectIter = trackedAttackPowerAuraEffects->erase(effectIter);
            removedAny = true;
        }
        else
            ++effectIter;
    }
    if (removedAny == false)
        return;

    if (trackedAttackPowerAuraEffects->empty() == true)
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto trackedMapIter = EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.find(GetAuraEffectTrackingKeyForUnit(unit));
        if (trackedMapIter != EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.end())
        {
            trackedMapIter->second.erase(unit->GetGUID());
            if (trackedMapIter->second.empty())
                EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID.erase(trackedMapIter);
        }
        return;
    }

    EnforceHighestOnlyAttackPowerOnUnit(unit, *trackedAttackPowerAuraEffects);
}

void EverQuestMod::EnforceHighestOnlyAttackPowerOnUnit(Unit* unit, vector<EverQuestUnitAttackPowerAuraEffect>& trackedAttackPowerAuraEffects)
{
    // Highest attack power gains fight for the slot, and Bard songs have their own slot
    uint32 auraTypesToProcess[2] = { SPELL_AURA_MOD_ATTACK_POWER, SPELL_AURA_MOD_RANGED_ATTACK_POWER };
    for (uint32 auraType : auraTypesToProcess)
    {
        int gainWinnerIndexes[2] = { -1, -1 };      // Indexed by IsBardSong
        int reductionWinnerIndex = -1;              // Songs share the one reduction pool with everything else
        for (size_t i = 0; i < trackedAttackPowerAuraEffects.size(); ++i)
        {
            EverQuestUnitAttackPowerAuraEffect& trackedAttackPowerAuraEffect = trackedAttackPowerAuraEffects[i];
            if (trackedAttackPowerAuraEffect.AuraType != auraType)
                continue;
            if (GetTrackedAuraEffectOnUnit(unit, trackedAttackPowerAuraEffect.SpellID, trackedAttackPowerAuraEffect.EffectIndex, trackedAttackPowerAuraEffect.CasterGUID) == nullptr)
                continue;
            uint8 pool = trackedAttackPowerAuraEffect.IsBardSong == true ? 1 : 0;
            if (trackedAttackPowerAuraEffect.NaturalAmount > 0)
            {
                if (gainWinnerIndexes[pool] == -1 || trackedAttackPowerAuraEffect.NaturalAmount > trackedAttackPowerAuraEffects[gainWinnerIndexes[pool]].NaturalAmount)
                    gainWinnerIndexes[pool] = (int)i;
            }
            else if (trackedAttackPowerAuraEffect.NaturalAmount < 0)
            {
                if (reductionWinnerIndex == -1 || trackedAttackPowerAuraEffect.NaturalAmount < trackedAttackPowerAuraEffects[reductionWinnerIndex].NaturalAmount)
                    reductionWinnerIndex = (int)i;
            }
        }

        for (size_t i = 0; i < trackedAttackPowerAuraEffects.size(); ++i)
        {
            EverQuestUnitAttackPowerAuraEffect& trackedAttackPowerAuraEffect = trackedAttackPowerAuraEffects[i];
            if (trackedAttackPowerAuraEffect.AuraType != auraType)
                continue;
            AuraEffect* auraEffect = GetTrackedAuraEffectOnUnit(unit, trackedAttackPowerAuraEffect.SpellID, trackedAttackPowerAuraEffect.EffectIndex, trackedAttackPowerAuraEffect.CasterGUID);
            if (auraEffect == nullptr)
                continue;
            uint8 pool = trackedAttackPowerAuraEffect.IsBardSong == true ? 1 : 0;
            bool isWinner = gainWinnerIndexes[pool] == (int)i || reductionWinnerIndex == (int)i;
            int32 newAmount = isWinner == true ? trackedAttackPowerAuraEffect.NaturalAmount : 0;
            if (auraEffect->GetAmount() != newAmount)
                auraEffect->ChangeAmount(newAmount);
        }
    }
}

void EverQuestMod::ApplyEQSlowBossReductionOnAuraApply(Unit* unit, Aura* aura)
{
    if (ConfigSpellSlowsWeakerOnBossesEnabled == false)
        return;
    if (unit == nullptr || aura == nullptr || aura->IsRemoved() == true || aura->GetType() != UNIT_AURA_TYPE)
        return;

    // Only EverQuest slows are adjusted here, but the boss test is the creature flag so WoW bosses (Ragnaros and friends) count too
    uint32 spellID = aura->GetId();
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return;
    if (IsSpellAnEQSpell(spellID) == false)
        return;
    Creature* creature = unit->ToCreature();
    if (creature == nullptr || creature->isWorldBoss() == false)
        return;

    float effectivenessMod = ConfigSystemSlowBossEffectivenessMod;
    if (effectivenessMod >= 1.0f)
        return;

    // Recalculating the natural amount keeps a buff refresh from stacking the reduction on top of an already reduced amount
    Unit* caster = aura->GetCaster();
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        AuraEffect* auraEffect = aura->GetEffect(i);
        if (auraEffect == nullptr)
            continue;
        AuraType auraType = auraEffect->GetAuraType();
        if (auraType != SPELL_AURA_MOD_MELEE_HASTE && auraType != SPELL_AURA_MOD_RANGED_HASTE && auraType != SPELL_AURA_MOD_MELEE_RANGED_HASTE && auraType != SPELL_AURA_MELEE_SLOW)
            continue;
        int32 reducedAmount = 0;
        if (TryGetEQSlowBossReducedAmount(unit, spellID, auraType, auraEffect->CalculateAmount(caster), reducedAmount) == false)
            continue;
        if (auraEffect->GetAmount() != reducedAmount)
            auraEffect->ChangeAmount(reducedAmount);
    }
}

bool EverQuestMod::TryGetEQSlowBossReducedAmount(Unit* unit, uint32 spellID, uint32 auraType, int32 naturalAmount, int32& reducedAmount)
{
    if (ConfigSpellSlowsWeakerOnBossesEnabled == false || unit == nullptr)
        return false;
    if (auraType != SPELL_AURA_MOD_MELEE_HASTE && auraType != SPELL_AURA_MOD_RANGED_HASTE && auraType != SPELL_AURA_MOD_MELEE_RANGED_HASTE && auraType != SPELL_AURA_MELEE_SLOW)
        return false;
    if (naturalAmount >= 0)
        return false;
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return false;
    if (IsSpellAnEQSpell(spellID) == false)
        return false;
    Creature* creature = unit->ToCreature();
    if (creature == nullptr || creature->isWorldBoss() == false)
        return false;

    float effectivenessMod = ConfigSystemSlowBossEffectivenessMod;
    if (effectivenessMod < 0.0f)
        effectivenessMod = 0.0f;
    if (effectivenessMod >= 1.0f)
        return false;
    reducedAmount = (int32)std::lround((float)naturalAmount * effectivenessMod);

    // Never let the reduction erase a slow completely, since the spell still reads as a slow on the tooltip
    if (reducedAmount == 0)
        reducedAmount = -1;
    return true;
}

bool EverQuestMod::IsPerCasterDoTSharedAuraType(uint32 auraType)
{
    // The effects that add up when two copies of one spell sit on a unit.  Anything not listed either doesn't add up in the core (snares and
    // speed take the strongest) or is on/off (roots, stuns, fears), so a second copy of those changes nothing.  Maximum health and mana effects
    // aren't here because a spell with one never gets a copy per caster (DoesSpellHaveEffectUnsafeToDuplicate)
    switch (auraType)
    {
        case SPELL_AURA_MOD_STAT:
        case SPELL_AURA_MOD_PERCENT_STAT:
        case SPELL_AURA_MOD_TOTAL_STAT_PERCENTAGE:
        case SPELL_AURA_MOD_RESISTANCE:
        case SPELL_AURA_MOD_BASE_RESISTANCE:
        case SPELL_AURA_MOD_RESISTANCE_PCT:
        case SPELL_AURA_MOD_BASE_RESISTANCE_PCT:
        case SPELL_AURA_MOD_HIT_CHANCE:
        case SPELL_AURA_MOD_SPELL_HIT_CHANCE:
        case SPELL_AURA_MOD_MELEE_HASTE:
        case SPELL_AURA_MOD_RANGED_HASTE:
        case SPELL_AURA_MOD_MELEE_RANGED_HASTE:
        case SPELL_AURA_MELEE_SLOW:
        case SPELL_AURA_MOD_ATTACK_POWER:
        case SPELL_AURA_MOD_RANGED_ATTACK_POWER:
        case SPELL_AURA_MOD_DAMAGE_DONE:
        case SPELL_AURA_MOD_DAMAGE_TAKEN:
        case SPELL_AURA_MOD_DAMAGE_PERCENT_DONE:
        case SPELL_AURA_MOD_DAMAGE_PERCENT_TAKEN:
        case SPELL_AURA_MOD_HEALING:
        case SPELL_AURA_MOD_HEALING_PCT:
        case SPELL_AURA_MOD_SKILL:
        case SPELL_AURA_MOD_SCALE:
        case SPELL_AURA_MOD_DODGE_PERCENT:
        case SPELL_AURA_MOD_PARRY_PERCENT:
        case SPELL_AURA_MOD_BLOCK_PERCENT:
        case SPELL_AURA_MOD_WEAPON_CRIT_PERCENT:
        case SPELL_AURA_MOD_SPELL_CRIT_CHANCE:
        case SPELL_AURA_MOD_REGEN:
        case SPELL_AURA_MOD_POWER_REGEN:
            return true;
        default:
            return false;
    }
}

void EverQuestMod::EnforcePerCasterDoTCopyRulesOnAuraApply(Unit* unit, Aura* aura)
{
    if (unit == nullptr || aura == nullptr || aura->IsRemoved() == true || aura->GetType() != UNIT_AURA_TYPE)
        return;
    uint32 spellID = aura->GetId();
    if (IsPerCasterDoTSpell(spellID) == false)
        return;

    // Each player (or player's pet) keeps their own copy, but creatures still share the one, so a creature's cast takes the place of any other creature's copy
    // the same as its refresh did before the copies were per caster
    ObjectGuid casterGUID = aura->GetCasterGUID();
    if (casterGUID.IsPlayer() == false && casterGUID.IsPet() == false)
    {
        vector<Aura*> otherCreatureCopies;
        Unit::AuraMapBounds ownedAuraBounds = unit->GetOwnedAuras().equal_range(spellID);
        for (Unit::AuraMap::const_iterator ownedAuraItr = ownedAuraBounds.first; ownedAuraItr != ownedAuraBounds.second; ++ownedAuraItr)
        {
            Aura* otherAura = ownedAuraItr->second;
            if (otherAura == nullptr || otherAura == aura || otherAura->IsRemoved() == true)
                continue;
            ObjectGuid otherCasterGUID = otherAura->GetCasterGUID();
            if (otherCasterGUID.IsPlayer() == true || otherCasterGUID.IsPet() == true)
                continue;
            otherCreatureCopies.push_back(otherAura);
        }
        for (Aura* otherCreatureCopy : otherCreatureCopies)
            if (otherCreatureCopy->IsRemoved() == false)
                unit->RemoveOwnedAura(otherCreatureCopy);
    }

    EnforceSharedEffectsAcrossPerCasterDoTCopies(unit, spellID, aura, nullptr);

    // A refresh also refreshes the spells chained off of this aura, which puts their amounts back without this hook running for them
    EnforceSharedEffectsOnAuraLinkedPerCasterDoTSpells(unit, spellID, casterGUID, 0);
}

void EverQuestMod::EnforcePerCasterDoTCopyRulesOnAuraRemove(Unit* unit, Aura* aura)
{
    if (unit == nullptr || aura == nullptr || aura->GetType() != UNIT_AURA_TYPE)
        return;
    uint32 spellID = aura->GetId();
    if (IsPerCasterDoTSpell(spellID) == false)
        return;

    // A unit that died or is leaving the world is losing every copy anyway
    if (unit->IsInWorld() == false || unit->IsAlive() == false)
        return;

    EnforceSharedEffectsAcrossPerCasterDoTCopies(unit, spellID, nullptr, aura);
}

void EverQuestMod::EnforceSharedEffectsOnAuraLinkedPerCasterDoTSpells(Unit* unit, uint32 spellID, ObjectGuid casterGUID, uint8 depth)
{
    // A chained spell can chain a further spell, but never deeply
    if (depth > 3)
        return;
    std::vector<int32> const* linkedSpellIDs = sSpellMgr->GetSpellLinked((int32)spellID + SPELL_LINK_AURA);
    if (linkedSpellIDs == nullptr)
        return;
    for (int32 linkedSpellID : *linkedSpellIDs)
    {
        if (linkedSpellID <= 0)
            continue;
        if (IsPerCasterDoTSpell((uint32)linkedSpellID) == true)
        {
            // The caster's own copy of the chained spell is the one that was refreshed.  It came back at its natural amounts, so a slow on a boss is weakened again
            // before the copies are sorted out
            Aura* refreshedCopy = unit->GetOwnedAura((uint32)linkedSpellID, casterGUID);
            if (refreshedCopy != nullptr)
            {
                ApplyEQSlowBossReductionOnAuraApply(unit, refreshedCopy);

                // Attack power is left to its own tracking, which also only hears about a copy through the aura apply hook
                TrackAttackPowerAurasAndEnforceHighestOnlyOnAuraApply(unit, refreshedCopy);
            }
            EnforceSharedEffectsAcrossPerCasterDoTCopies(unit, (uint32)linkedSpellID, refreshedCopy, nullptr);
        }
        EnforceSharedEffectsOnAuraLinkedPerCasterDoTSpells(unit, (uint32)linkedSpellID, casterGUID, depth + 1);
    }
}

void EverQuestMod::EnforceSharedEffectsAcrossPerCasterDoTCopies(Unit* unit, uint32 spellID, Aura* appliedAura, Aura* removedAura)
{
    // Only the damage is meant to add up across the copies each caster holds.  Everything else the spell does (stat, resist, attack speed reductions and so on)
    // counts once, so each of those effects stays live on one copy and is zeroed on the rest.  The zeroed copies keep ticking their damage.  The copy holding
    // an effect keeps it until that copy is gone, and then it passes to the copy with the most time left
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
    if (spellInfo == nullptr)
        return;

    vector<Aura*> copies;
    Unit::AuraMapBounds ownedAuraBounds = unit->GetOwnedAuras().equal_range(spellID);
    for (Unit::AuraMap::const_iterator ownedAuraItr = ownedAuraBounds.first; ownedAuraItr != ownedAuraBounds.second; ++ownedAuraItr)
    {
        Aura* copy = ownedAuraItr->second;
        if (copy == nullptr || copy == removedAura || copy->IsRemoved() == true)
            continue;
        copies.push_back(copy);
    }
    if (copies.empty() == true)
        return;

    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].IsEffect() == false)
            continue;
        uint32 auraType = spellInfo->Effects[i].ApplyAuraName;
        if (IsPerCasterDoTSharedAuraType(auraType) == false)
            continue;

        // Attack power and positive haste already keep to a single winner through their own tracking, which rewrites these same amounts
        if (ConfigSpellAttackPowerHighestOnlyEnabled == true && (auraType == SPELL_AURA_MOD_ATTACK_POWER || auraType == SPELL_AURA_MOD_RANGED_ATTACK_POWER))
            continue;
        bool isTrackedHasteType = ConfigSpellHasteCapEnabled == true && (auraType == SPELL_AURA_MOD_MELEE_HASTE || auraType == SPELL_AURA_MOD_RANGED_HASTE);

        // The effect only counts on copies the unit actually took it from (it could have been immune when one landed).  The copy that just landed or refreshed
        // came in with its natural amount, so it only reads as the holder when nothing else is
        vector<AuraEffect*> copyEffects(copies.size(), nullptr);
        size_t copyCount = copies.size();
        int holderIndex = -1;
        bool isHolderLive = false;
        int32 holderDuration = 0;
        for (size_t copyIndex = 0; copyIndex < copyCount; ++copyIndex)
        {
            Aura* copy = copies[copyIndex];
            copyEffects[copyIndex] = nullptr;
            AuraApplication const* auraApplication = copy->GetApplicationOfTarget(unit->GetGUID());
            if (auraApplication == nullptr || (auraApplication->GetEffectsToApply() & (1 << i)) == 0)
                continue;
            AuraEffect* auraEffect = copy->GetEffect(i);
            if (auraEffect == nullptr)
                continue;
            copyEffects[copyIndex] = auraEffect;

            // A copy with no duration never runs out
            bool isLive = auraEffect->GetAmount() != 0 && copy != appliedAura;
            int32 copyDuration = copy->GetDuration() < 0 ? INT32_MAX : copy->GetDuration();
            if (holderIndex == -1 || (isLive == true && isHolderLive == false) || (isLive == isHolderLive && copyDuration > holderDuration))
            {
                holderIndex = (int)copyIndex;
                isHolderLive = isLive;
                holderDuration = copyDuration;
            }
        }
        if (holderIndex == -1)
            continue;

        for (size_t copyIndex = 0; copyIndex < copyCount; ++copyIndex)
        {
            AuraEffect* auraEffect = copyEffects[copyIndex];
            if (auraEffect == nullptr)
                continue;
            int32 currentAmount = auraEffect->GetAmount();
            if ((int)copyIndex != holderIndex)
            {
                if (currentAmount == 0)
                    continue;
                if (isTrackedHasteType == true && currentAmount > 0)
                    continue;
                auraEffect->ChangeAmount(0);
                continue;
            }

            // The holder takes over at the strength of the copy that just left when that one was holding the effect, and otherwise gets its own natural amount back
            // (weakened again if it's a slow on a boss, which the amount taken from the copy that left already is)
            if (currentAmount != 0)
                continue;
            int32 restoredAmount = 0;
            if (removedAura != nullptr && removedAura->GetEffect(i) != nullptr)
                restoredAmount = removedAura->GetEffect(i)->GetAmount();
            if (restoredAmount == 0)
            {
                restoredAmount = auraEffect->CalculateAmount(copies[copyIndex]->GetCaster());
                int32 reducedAmount = 0;
                if (TryGetEQSlowBossReducedAmount(unit, spellID, auraType, restoredAmount, reducedAmount) == true)
                    restoredAmount = reducedAmount;
            }
            if (restoredAmount == 0)
                continue;
            if (isTrackedHasteType == true && restoredAmount > 0)
                continue;
            auraEffect->ChangeAmount(restoredAmount);
        }
    }
}

void EverQuestMod::PreserveEQAuraAmountsThroughSaveAndLoadOnAuraApply(Aura* aura)
{
    // Without this, spells will lose their spell power in an aura on relog
    if (aura->GetType() != UNIT_AURA_TYPE || aura->IsPassive() == true)
        return;
    uint32 spellID = aura->GetId();
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return;
    if (IsSpellAnEQSpell(spellID) == false || IsWornEffectSpell(spellID) == true)
        return;

    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        AuraEffect* auraEffect = aura->GetEffect(i);
        if (auraEffect == nullptr || auraEffect->CanBeRecalculated() == false)
            continue;

        // The haste cap, highest only attack power, boss slow reduction and cast speed helper handling rewrite these amounts and count on the load recalculation to hand back the natural amount
        switch (auraEffect->GetAuraType())
        {
            case SPELL_AURA_MOD_MELEE_HASTE:
            case SPELL_AURA_MOD_RANGED_HASTE:
            case SPELL_AURA_MOD_MELEE_RANGED_HASTE:
            case SPELL_AURA_MELEE_SLOW:
            case SPELL_AURA_MOD_ATTACK_POWER:
            case SPELL_AURA_MOD_RANGED_ATTACK_POWER:
            case SPELL_AURA_MOD_CASTING_SPEED_NOT_STACK:
                continue;
            default:
                break;
        }
        auraEffect->SetCanBeRecalculated(false);
    }
}

bool EverQuestMod::IsItemArmorExcludedFromBearFormMultiplier(ItemTemplate const* itemTemplate)
{
    // Bear and dire bear form are meant to multiply only cloth and leather armor.  Druids in EQ can wear shields, mail and plate, so those keep their face value
    if (itemTemplate == nullptr)
        return false;
    if (itemTemplate->Class != ITEM_CLASS_ARMOR)
        return false;
    switch (itemTemplate->SubClass)
    {
        case ITEM_SUBCLASS_ARMOR_MAIL:
        case ITEM_SUBCLASS_ARMOR_PLATE:
        case ITEM_SUBCLASS_ARMOR_SHIELD:
            return true;
        default:
            return false;
    }
}

uint32 EverQuestMod::GetEquippedItemBaseArmorExcludedFromBearFormMultiplier(Item* item)
{
    if (item == nullptr)
        return 0;

    // The core skips item bonuses entirely for a broken item (T1330: or a sleeping one), so it has put no armor into the base value
    if (item->GivesNothing() == true)
        return 0;
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (IsItemArmorExcludedFromBearFormMultiplier(itemTemplate) == false)
        return 0;

    // Scaling stat (heirloom) armor is resolved against the player's level inside the core and is not reproduced here
    if (itemTemplate->ScalingStatValue > 0)
        return 0;

    // Mirrors Player::_ApplyItemBonuses, which pulls the armor damage modifier back out before adding item armor to the base value
    uint32 itemArmor = itemTemplate->Armor;
    if (itemArmor != 0 && itemTemplate->ArmorDamageModifier != 0)
    {
        if ((uint32)itemTemplate->ArmorDamageModifier >= itemArmor)
            return 0;
        itemArmor -= (uint32)itemTemplate->ArmorDamageModifier;
    }
    return itemArmor;
}

uint32 EverQuestMod::GetEquippedBaseArmorExcludedFromBearFormMultiplierForPlayer(Player* player)
{
    if (player == nullptr)
        return 0;
    uint32 totalExcludedArmor = 0;
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        totalExcludedArmor += GetEquippedItemBaseArmorExcludedFromBearFormMultiplier(player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
    // MW-DEV stage 8 chunk 8.5b: the items in effect in the class places (Face, Arms, Instrument) put their armor into the base value too
    for (uint8 group = EQUIPMENT_SLOT_END; group < MW_EQUIP_GROUP_COUNT; ++group)
        if (Item* inEffectItem = player->GetClassContainerItemInEffect(group))
            totalExcludedArmor += GetEquippedItemBaseArmorExcludedFromBearFormMultiplier(inEffectItem);
    return totalExcludedArmor;
}

void EverQuestMod::RefreshBearFormArmorShiftForPlayer(Player* player)
{
    if (ConfigPlayerHeavyArmorIgnoresBearFormMultiplier == false)
        return;
    if (player == nullptr)
        return;

    // Bear and dire bear form multiply every point of armor that equipped items put into the armor base value.  Shields, mail and plate are wearable by druids in EQ, and their AC
    // should come through at face value, so while the player is in one of those forms that armor is moved out of the base value (which the form multiplies) and into the total
    // value (which it does not).  Everything else about the armor calculation, including percent auras, is unchanged
    uint32 desiredShiftAmount = 0;
    uint8 currentForm = player->GetShapeshiftForm();
    if (currentForm == FORM_BEAR || currentForm == FORM_DIREBEAR)
        desiredShiftAmount = GetEquippedBaseArmorExcludedFromBearFormMultiplierForPlayer(player);

    uint32 appliedShiftAmount = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto appliedShiftItr = BearFormArmorShiftAmountByPlayerGUID.find(player->GetGUID());
        if (appliedShiftItr != BearFormArmorShiftAmountByPlayerGUID.end())
            appliedShiftAmount = appliedShiftItr->second;
    }
    if (appliedShiftAmount == desiredShiftAmount)
        return;

    // Take back any prior shift first, since the equipped items (and so the amount moved) can change while the form is held
    if (appliedShiftAmount != 0)
    {
        player->HandleStatFlatModifier(UNIT_MOD_ARMOR, BASE_VALUE, (float)appliedShiftAmount, true);
        player->HandleStatFlatModifier(UNIT_MOD_ARMOR, TOTAL_VALUE, (float)appliedShiftAmount, false);
    }
    if (desiredShiftAmount != 0)
    {
        player->HandleStatFlatModifier(UNIT_MOD_ARMOR, BASE_VALUE, (float)desiredShiftAmount, false);
        player->HandleStatFlatModifier(UNIT_MOD_ARMOR, TOTAL_VALUE, (float)desiredShiftAmount, true);
    }

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    if (desiredShiftAmount == 0)
        BearFormArmorShiftAmountByPlayerGUID.erase(player->GetGUID());
    else
        BearFormArmorShiftAmountByPlayerGUID[player->GetGUID()] = desiredShiftAmount;
}

void EverQuestMod::ClearBearFormArmorShiftForPlayer(ObjectGuid playerGUID)
{
    // Only the tracking is dropped, since the stat modifiers themselves live on the player object and are rebuilt on the next login
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    BearFormArmorShiftAmountByPlayerGUID.erase(playerGUID);
}
