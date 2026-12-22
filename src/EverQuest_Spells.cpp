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

// Spells: spell data, per-caster damage over time spells, bard song and gate spell lists, casting while moving, spell levels and durations, fixed damage, heal clamps, swing timers through a cast, focus boosts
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
#include "MWAbilityLink.h"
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
#include "EverQuest_MetaMechanics.h"
#include "EverQuest_AltAdvancement.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

// TAKP's focus level limits use the level the caster's class gets the spell at.  A character here has two EQ classes, so it is the lower of the two that learn
// it from a scroll.  A spell neither class has a scroll for (a recourse, proc or song tick, or one given another way) keeps the level the converter gave it
uint32 EverQuestMod::GetSpellLevelForPlayerEQClasses(Player* player, SpellInfo const* spellInfo, EverQuestSpell const& spellData)
{
    uint32 spellLevel = 0;
    auto learnLevelsIter = ScrollLearnLevelByEQClassIDBySpellID.find(spellInfo->Id);
    if (learnLevelsIter != ScrollLearnLevelByEQClassIDBySpellID.end())
    {
        // MW-DEV stage 5b (chunk 5b.2): the character's EQ classes with a WoW Primary's class map base (GetEQClassesForPlayer, for a permission)
        for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, true))
        {
            auto classLevelIter = learnLevelsIter->second.find(eqClass.EQClassID);
            if (classLevelIter != learnLevelsIter->second.end() && (spellLevel == 0 || classLevelIter->second < spellLevel))
                spellLevel = classLevelIter->second;
        }
    }
    if (spellLevel != 0)
        return spellLevel;
    return spellData.LearnLevel != 0 ? spellData.LearnLevel : std::max(spellInfo->SpellLevel, spellInfo->BaseLevel);
}

// The EQ duration of a timed EQ spell cast at a level.  Must stay the same as the aura's own (CalculateEQSpellMaxDuration in the spell script)
int32 EverQuestMod::GetEQSpellAuraDurationInMSForLevel(EverQuestSpell const& spellData, uint8 level)
{
    if (spellData.AuraDurationBaseInMS == spellData.AuraDurationMaxInMS)
        return int32(spellData.AuraDurationMaxInMS);
    if (level < spellData.AuraDurationCalcMinLevel)
        return int32(spellData.AuraDurationBaseInMS);
    if (level > spellData.AuraDurationCalcMaxLevel || spellData.AuraDurationAddPerLevelInMS == 0)
        return int32(spellData.AuraDurationMaxInMS);
    uint32 levelDiff = uint32(level) - spellData.AuraDurationCalcMinLevel;
    return int32(spellData.AuraDurationBaseInMS + (spellData.AuraDurationAddPerLevelInMS * levelDiff));
}

void EverQuestMod::LoadSpellData()
{
    SpellDataBySpellID.clear();
    BardSongTickSpellIDs.clear();
    IdentityTraitSpellIDs.clear();
    CombatSkillButtonSpellIDsByEQSkill.clear();
    CombatSkillPassiveSpellIDsByEQSkill.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT SpellID, AuraDurationBaseInMS, AuraDurationAddPerLevelInMS, AuraDurationMaxInMS, AuraDurationCalcMinLevel, AuraDurationCalcMaxLevel, RecourseSpellID, SpellIDCastOnMeleeAttacker, FocusBoostType, PeriodicAuraSpellID, PeriodicAuraSpellRadius, MaleFormSpellID, FemaleFormSpellID, EffectFailChancePercent, EffectFailableType, StunUsesBashKickChance, SpellIDCastOnTargetWhenStunLands, AuraStaysOnSecondaryClassSwitch, MinTargetLevel, MaxCreatureTargetLevel, ResistDiff, HasteType, ModFactionRepValue, IllusionFormAlignment, IllusionFormEQRaceID, PersistOnClassChange, IllusionObjectClass, ManaGainSpellPowerCoefficient, DamageIsFixed, IntensifyingRampStartMultiplier1, IntensifyingRampStartMultiplier2, IntensifyingRampStartMultiplier3, IntensifyingRampStartMultiplier4, IntensifyingRampStartMultiplier5, IntensifyingRampStartMultiplier6, IntensifyingRampStartMultiplier7, IntensifyingRampStartMultiplier8, IntensifyingRampStartMultiplier9, IntensifyingRampStartMultiplier10, IntensifyingRampStartMultiplier11, IntensifyingRampStartMultiplier12, CasterVisualKitID, CreatureLossOfControlGrantsImmunity, EQResistType, IsEQPartialResistCapable, LearnLevel, EQSpellID, FocusTraits, BlockedOnRaidBossTargets, IdentityTraitSpellID, IsCreatureDamageBaked, EQSkill FROM mod_everquest_spell ORDER BY SpellID;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestSpell everQuestSpell;
            everQuestSpell.SpellID = fields[0].Get<uint32>();
            everQuestSpell.AuraDurationBaseInMS = fields[1].Get<uint32>();
            everQuestSpell.AuraDurationAddPerLevelInMS = fields[2].Get<uint32>();
            everQuestSpell.AuraDurationMaxInMS = fields[3].Get<uint32>();
            everQuestSpell.AuraDurationCalcMinLevel = fields[4].Get<uint32>();
            everQuestSpell.AuraDurationCalcMaxLevel = fields[5].Get<uint32>();
            everQuestSpell.RecourseSpellID = fields[6].Get<uint32>();
            everQuestSpell.SpellIDCastOnMeleeAttacker = fields[7].Get<uint32>();
            everQuestSpell.FocusBoostType = fields[8].Get<uint32>();
            everQuestSpell.PeriodicAuraSpellID = fields[9].Get<uint32>();
            everQuestSpell.PeriodicAuraSpellRadius = fields[10].Get<uint32>();
            everQuestSpell.MaleFormSpellID = fields[11].Get<uint32>();
            everQuestSpell.FemaleFormSpellID = fields[12].Get<uint32>();
            everQuestSpell.EffectFailChancePercent = fields[13].Get<uint32>();
            everQuestSpell.EffectFailableType = fields[14].Get<uint32>();
            everQuestSpell.StunUsesBashKickChance = fields[15].Get<bool>();
            everQuestSpell.SpellIDCastOnTargetWhenStunLands = fields[16].Get<uint32>();
            everQuestSpell.AuraStaysOnSecondaryClassSwitch = fields[17].Get<bool>();
            everQuestSpell.MinTargetLevel = fields[18].Get<uint32>();
            everQuestSpell.MaxCreatureTargetLevel = fields[19].Get<uint32>();
            everQuestSpell.ResistDiff = fields[20].Get<int32>();
            everQuestSpell.HasteType = fields[21].Get<uint8>();
            everQuestSpell.ModFactionRepValue = fields[22].Get<int32>();
            everQuestSpell.IllusionFormAlignment = fields[23].Get<uint8>();
            everQuestSpell.IllusionFormEQRaceID = fields[24].Get<uint32>();
            everQuestSpell.PersistOnClassChange = fields[25].Get<bool>();
            everQuestSpell.IllusionObjectClass = fields[26].Get<uint8>();
            everQuestSpell.ManaGainSpellPowerCoefficient = fields[27].Get<float>();
            everQuestSpell.DamageIsFixed = fields[28].Get<bool>();
            for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
                everQuestSpell.IntensifyingRampStartMultipliers[effectIndex] = fields[29 + effectIndex].Get<float>();
            everQuestSpell.CasterVisualKitID = fields[29 + MAX_SPELL_EFFECTS].Get<uint32>();
            everQuestSpell.CreatureLossOfControlGrantsImmunity = fields[30 + MAX_SPELL_EFFECTS].Get<uint8>() != 0;
            everQuestSpell.EQResistType = fields[31 + MAX_SPELL_EFFECTS].Get<uint8>();
            everQuestSpell.IsEQPartialResistCapable = fields[32 + MAX_SPELL_EFFECTS].Get<uint8>() != 0;
            everQuestSpell.LearnLevel = fields[33 + MAX_SPELL_EFFECTS].Get<uint32>();
            everQuestSpell.EQSpellID = fields[34 + MAX_SPELL_EFFECTS].Get<uint32>();
            everQuestSpell.FocusTraits = fields[35 + MAX_SPELL_EFFECTS].Get<uint32>();
            everQuestSpell.BlockedOnRaidBossTargets = fields[36 + MAX_SPELL_EFFECTS].Get<bool>();
            everQuestSpell.IdentityTraitSpellID = fields[37 + MAX_SPELL_EFFECTS].Get<uint32>();
            everQuestSpell.IsCreatureDamageBaked = fields[38 + MAX_SPELL_EFFECTS].Get<uint8>() != 0;
            everQuestSpell.EQSkill = fields[39 + MAX_SPELL_EFFECTS].Get<uint16>();
            // Research 38-B: the pressed combat skills by their TAKP skill.  Research 38-P: the passives (never cast), looked up by their skill too
            switch (everQuestSpell.EQSkill)
            {
                case EQ_SKILL_ID_BLOCK:
                case EQ_SKILL_ID_DOUBLE_ATTACK:
                case EQ_SKILL_ID_RIPOSTE:
                case EQ_SKILL_ID_SAFE_FALL:
                    CombatSkillPassiveSpellIDsByEQSkill[everQuestSpell.EQSkill] = everQuestSpell.SpellID;
                    break;
                case EQ_SKILL_ID_DISARM:
                case EQ_SKILL_ID_DRAGON_PUNCH:
                case EQ_SKILL_ID_EAGLE_STRIKE:
                case EQ_SKILL_ID_FLYING_KICK:
                case EQ_SKILL_ID_KICK:
                case EQ_SKILL_ID_ROUND_KICK:
                case EQ_SKILL_ID_TIGER_CLAW:
                case EQ_SKILL_ID_TAUNT:
                    CombatSkillButtonSpellIDsByEQSkill[everQuestSpell.EQSkill] = everQuestSpell.SpellID;
                    break;
                default:
                    break;
            }
            if (everQuestSpell.IdentityTraitSpellID != 0)
                IdentityTraitSpellIDs.insert(everQuestSpell.IdentityTraitSpellID);
            SpellDataBySpellID[everQuestSpell.SpellID] = everQuestSpell;
            if (everQuestSpell.PeriodicAuraSpellID != 0)
                BardSongTickSpellIDs.insert(everQuestSpell.PeriodicAuraSpellID);
        } while (queryResult->NextRow());
    }
}

bool EverQuestMod::IsHarmfulPeriodicAuraType(uint32 auraType)
{
    switch (auraType)
    {
        case SPELL_AURA_PERIODIC_DAMAGE:
        case SPELL_AURA_PERIODIC_DAMAGE_PERCENT:
        case SPELL_AURA_PERIODIC_LEECH:
        case SPELL_AURA_PERIODIC_MANA_LEECH:
        case SPELL_AURA_POWER_BURN:
            return true;
        default:
            return false;
    }
}

void EverQuestMod::RememberLoadedEQSpellInfo(SpellInfo* spellInfo)
{
    if (spellInfo == nullptr)
        return;
    LoadedEQSpellInfosBySpellID[spellInfo->Id] = spellInfo;
}

void EverQuestMod::BuildPerCasterDoTSpells()
{
    // In EQ a recast of a spell refreshes the one copy on the target no matter who cast it, which is what the shared copy attribute does for every converted aura spell.
    // Damage over time is the exception, since every caster's damage should land.  A detrimental spell that ticks damage keeps a copy per caster instead, and so does
    // every spell its aura chains to or from, because the core adds, refreshes and removes a chained spell by its caster.  A shared spell in a per caster chain would be
    // taken away when the first caster's copy ends.  What those spells do besides damage still only counts once (EnforceSharedEffectsAcrossPerCasterDoTCopies)
    PerCasterDoTSpellIDs.clear();
    if (ConfigSpellDisableStackingOfSameDOT == false)
    {
        // Anything reached through a link is a chained spell, and the rest are the spells that get cast
        int32 linkTypes[2] = { SPELL_LINK_AURA, SPELL_LINK_HIT };
        unordered_set<uint32> chainedSpellIDs;
        for (unordered_map<uint32, EverQuestSpell>::const_iterator spellItr = SpellDataBySpellID.begin(); spellItr != SpellDataBySpellID.end(); ++spellItr)
        {
            for (int32 linkType : linkTypes)
            {
                std::vector<int32> const* linkedSpellIDs = sSpellMgr->GetSpellLinked((int32)spellItr->first + linkType);
                if (linkedSpellIDs == nullptr)
                    continue;
                for (int32 linkedSpellID : *linkedSpellIDs)
                    if (linkedSpellID > 0)
                        chainedSpellIDs.insert((uint32)linkedSpellID);
            }
        }

        for (unordered_map<uint32, EverQuestSpell>::const_iterator spellItr = SpellDataBySpellID.begin(); spellItr != SpellDataBySpellID.end(); ++spellItr)
        {
            uint32 castSpellID = spellItr->first;
            if (chainedSpellIDs.find(castSpellID) != chainedSpellIDs.end())
                continue;
            if (IsWornEffectSpell(castSpellID) == true || MWMetaMechanics::IsMechanicSpell(castSpellID) == true)
                continue;
            if (EverQuestAA->IsHandBuiltExemptSpell(castSpellID) == true)   // 36-X6
                continue;
            SpellInfo const* castSpellInfo = sSpellMgr->GetSpellInfo(castSpellID);
            if (castSpellInfo == nullptr || castSpellInfo->IsPassive() == true)
                continue;

            // Only the cast spell can say whether the whole thing is detrimental.  A spell it chains is aimed at whoever the cast spell hit, as that unit casting on
            // itself, which the core reads as a helpful effect
            bool hasEffect = false;
            bool hasPositiveEffect = false;
            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                if (castSpellInfo->Effects[i].IsEffect() == false)
                    continue;
                hasEffect = true;
                if (castSpellInfo->IsPositiveEffect(i) == true)
                    hasPositiveEffect = true;
            }
            if (hasEffect == false || hasPositiveEffect == true)
                continue;

            // Gather the cast spell and every spell chained under it
            vector<uint32> blockSpellIDs;
            vector<pair<uint32, uint32>> auraLinks;
            blockSpellIDs.push_back(castSpellID);
            for (size_t blockIndex = 0; blockIndex < blockSpellIDs.size() && blockSpellIDs.size() < 32; ++blockIndex)
            {
                uint32 blockSpellID = blockSpellIDs[blockIndex];
                for (int32 linkType : linkTypes)
                {
                    std::vector<int32> const* linkedSpellIDs = sSpellMgr->GetSpellLinked((int32)blockSpellID + linkType);
                    if (linkedSpellIDs == nullptr)
                        continue;
                    for (int32 linkedSpellID : *linkedSpellIDs)
                    {
                        if (linkedSpellID <= 0)
                            continue;
                        if (linkType == SPELL_LINK_AURA)
                            auraLinks.push_back(make_pair(blockSpellID, (uint32)linkedSpellID));
                        if (std::find(blockSpellIDs.begin(), blockSpellIDs.end(), (uint32)linkedSpellID) == blockSpellIDs.end())
                            blockSpellIDs.push_back((uint32)linkedSpellID);
                    }
                }
            }

            // The spells that tick damage, then everything joined to one of them by an aura link
            unordered_set<uint32> perCasterBlockSpellIDs;
            for (uint32 blockSpellID : blockSpellIDs)
            {
                SpellInfo const* blockSpellInfo = sSpellMgr->GetSpellInfo(blockSpellID);
                if (blockSpellInfo == nullptr)
                    continue;
                for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
                {
                    if (blockSpellInfo->Effects[i].IsEffect() == false)
                        continue;
                    if (IsHarmfulPeriodicAuraType(blockSpellInfo->Effects[i].ApplyAuraName) == true)
                    {
                        perCasterBlockSpellIDs.insert(blockSpellID);
                        break;
                    }
                }
            }
            if (perCasterBlockSpellIDs.empty() == true)
                continue;
            bool addedAny = true;
            while (addedAny == true)
            {
                addedAny = false;
                for (pair<uint32, uint32> const& auraLink : auraLinks)
                {
                    bool hasTrigger = perCasterBlockSpellIDs.find(auraLink.first) != perCasterBlockSpellIDs.end();
                    bool hasLinked = perCasterBlockSpellIDs.find(auraLink.second) != perCasterBlockSpellIDs.end();
                    if (hasTrigger == hasLinked)
                        continue;
                    perCasterBlockSpellIDs.insert(auraLink.first);
                    perCasterBlockSpellIDs.insert(auraLink.second);
                    addedAny = true;
                }
            }

            // A second copy's effects are live for a moment before they can be zeroed, which is harmless for anything that simply comes back off again.  Lowering
            // maximum health or mana is not, since the unit's current health or mana is cut down to the doubled reduction and stays there, and neither is an effect
            // that acts each time a copy lands or leaves, so those spells keep the one shared copy
            bool hasEffectUnsafeToDuplicate = false;
            for (uint32 blockSpellID : perCasterBlockSpellIDs)
            {
                if (DoesSpellHaveEffectUnsafeToDuplicate(sSpellMgr->GetSpellInfo(blockSpellID)) == true)
                {
                    hasEffectUnsafeToDuplicate = true;
                    break;
                }
            }
            if (hasEffectUnsafeToDuplicate == true)
                continue;

            for (uint32 blockSpellID : perCasterBlockSpellIDs)
            {
                if (IsWornEffectSpell(blockSpellID) == true || MWMetaMechanics::IsMechanicSpell(blockSpellID) == true)
                    continue;
                if (EverQuestAA->IsHandBuiltExemptSpell(blockSpellID) == true)  // 36-X6
                    continue;

                // Only converted spells that apply an aura were remembered
                unordered_map<uint32, SpellInfo*>::const_iterator loadedSpellInfoItr = LoadedEQSpellInfosBySpellID.find(blockSpellID);
                if (loadedSpellInfoItr == LoadedEQSpellInfosBySpellID.end())
                    continue;
                SpellInfo* blockSpellInfo = loadedSpellInfoItr->second;
                if (blockSpellInfo->IsPassive() == true)
                    continue;

                // The stacking rule attribute lets copies from different casters sit side by side even when the spell hits an area
                blockSpellInfo->AttributesCu &= ~SPELL_ATTR0_CU_SINGLE_AURA_STACK;
                blockSpellInfo->AttributesEx3 |= SPELL_ATTR3_DOT_STACKING_RULE;
                PerCasterDoTSpellIDs.insert(blockSpellID);
            }
        }

        // The core handles a chained spell by the caster of the aura that chains it, so a chain with a per caster copy on only one end loses or keeps the wrong spell
        for (unordered_map<uint32, EverQuestSpell>::const_iterator spellItr = SpellDataBySpellID.begin(); spellItr != SpellDataBySpellID.end(); ++spellItr)
        {
            std::vector<int32> const* linkedSpellIDs = sSpellMgr->GetSpellLinked((int32)spellItr->first + SPELL_LINK_AURA);
            if (linkedSpellIDs == nullptr)
                continue;
            for (int32 linkedSpellID : *linkedSpellIDs)
            {
                if (linkedSpellID <= 0)
                    continue;
                if (IsPerCasterDoTSpell(spellItr->first) != IsPerCasterDoTSpell((uint32)linkedSpellID))
                    LOG_ERROR("module.EverQuest", "EverQuestMod::BuildPerCasterDoTSpells found spell {} chaining spell {} with only one of them keeping a damage over time copy per caster", spellItr->first, linkedSpellID);
            }
        }
        LOG_INFO("module.EverQuest", "EverQuestMod marked {} spells to keep a damage over time copy per caster", PerCasterDoTSpellIDs.size());
    }
    LoadedEQSpellInfosBySpellID.clear();
}

bool EverQuestMod::DoesSpellHaveEffectUnsafeToDuplicate(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].IsEffect() == false)
            continue;
        switch (spellInfo->Effects[i].ApplyAuraName)
        {
            case SPELL_AURA_MOD_INCREASE_HEALTH:
            case SPELL_AURA_MOD_INCREASE_HEALTH_2:
            case SPELL_AURA_230:
            case SPELL_AURA_MOD_INCREASE_HEALTH_PERCENT:
            case SPELL_AURA_MOD_INCREASE_ENERGY:
            case SPELL_AURA_MOD_INCREASE_ENERGY_PERCENT:
            case SPELL_AURA_MOD_BASE_HEALTH_PCT:
                return true;
            case SPELL_AURA_MOD_STAT:
            case SPELL_AURA_MOD_PERCENT_STAT:
            case SPELL_AURA_MOD_TOTAL_STAT_PERCENTAGE:
            {
                // Stamina and intellect are what maximum health and mana are built from (a negative value is every stat)
                int32 stat = spellInfo->Effects[i].MiscValue;
                if (stat < 0 || stat == STAT_STAMINA || stat == STAT_INTELLECT)
                    return true;
                break;
            }
            // Feigning death wipes the player's threat every time a copy lands, and a copy leaving stands them back up even with another copy still on them
            case SPELL_AURA_FEIGN_DEATH:
                return true;
            // These tell the client to change how the unit moves each time a copy lands, and hovering can lift it a second time
            case SPELL_AURA_HOVER:
            case SPELL_AURA_FEATHER_FALL:
            case SPELL_AURA_WATER_WALK:
                return true;
            default:
                break;
        }
    }
    return false;
}

bool EverQuestMod::IsPerCasterDoTSpell(uint32 spellID)
{
    return PerCasterDoTSpellIDs.find(spellID) != PerCasterDoTSpellIDs.end();
}

void EverQuestMod::LoadBardSongEffectSpellIDs()
{
    // A song's effects are its tick spell and anything that tick chains into (a stun), and only spell_linked_spell knows about those chained spells
    BardSongEffectSpellIDs.clear();
    for (uint32 tickSpellID : BardSongTickSpellIDs)
    {
        BardSongEffectSpellIDs.insert(tickSpellID);
        int32 linkKeys[2] = { (int32)tickSpellID + SPELL_LINK_AURA, (int32)tickSpellID + SPELL_LINK_HIT };
        for (int32 linkKey : linkKeys)
        {
            std::vector<int32> const* linkedSpellIDs = sSpellMgr->GetSpellLinked(linkKey);
            if (linkedSpellIDs == nullptr)
                continue;
            for (int32 linkedSpellID : *linkedSpellIDs)
                if (linkedSpellID > 0)
                    BardSongEffectSpellIDs.insert((uint32)linkedSpellID);
        }
    }
}

void EverQuestMod::LoadGateSpellIDs()
{
    // Anything carrying the gate dummy in its first slot sends the caster to the EQ bind point, which covers the class spells and the item clickies alike
    GateSpellIDs.clear();
    for (uint32 spellID = ConfigSystemSpellDBCIDMin; spellID <= ConfigSystemSpellDBCIDMax && spellID < sSpellMgr->GetSpellInfoStoreSize(); ++spellID)
    {
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
        if (spellInfo == nullptr)
            continue;
        if (spellInfo->Effects[EFFECT_0].Effect != SPELL_EFFECT_DUMMY
            && (spellInfo->Effects[EFFECT_0].Effect != SPELL_EFFECT_APPLY_AURA || spellInfo->Effects[EFFECT_0].ApplyAuraName != SPELL_AURA_DUMMY))
            continue;
        if (spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_GATE)
            GateSpellIDs.push_back(spellID);
    }
}

const EverQuestSpell& EverQuestMod::GetSpellDataForSpellID(uint32 spellID)
{
    if (SpellDataBySpellID.find(spellID) != SpellDataBySpellID.end())
    {
        return SpellDataBySpellID[spellID];
    }
    else
    {
        static const EverQuestSpell returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadSpellMovementCastSnareData()
{
    MovementCastSnareSpellIDs.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT SpellID FROM mod_everquest_spell_movement_cast_snare;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            MovementCastSnareSpellIDs.insert(fields[0].Get<uint32>());
        } while (queryResult->NextRow());
    }
    LOG_INFO("module.EverQuest", "EverQuestMod loaded {} spells that slow the caster when cast on the move", uint32(MovementCastSnareSpellIDs.size()));
}

bool EverQuestMod::IsMovementCastSpell(uint32 spellID)
{
    return MovementCastSnareSpellIDs.find(spellID) != MovementCastSnareSpellIDs.end();
}

bool EverQuestMod::IsMovementCastSnareSpell(uint32 spellID)
{
    if (ConfigSpellMovementCastSnareEnabled == false || ConfigSystemMovementCastSnareSpellID == 0)
        return false;
    return IsMovementCastSpell(spellID);
}

bool EverQuestMod::IsMovementCastInProgress(Spell const* spell)
{
    // An Ability Link's joint cast (29-L C4b, PLAN-29L 2.17: movement follows the two spells) runs as the trigger's own Spell, so its partner counts
    // too when it has a cast time of its own.  An instant trigger cast for the joint time does not count by itself: alone it has no cast to break
    // or slow.  The move cancel, the jump cancel and the casting slow all ask here
    if (spell == nullptr)
        return false;
    if (IsMovementCastSpell(spell->GetSpellInfo()->Id) == true && MWAbilityLink::IsStretchedInstant(spell) == false)
        return true;
    uint32 partnerCastMs = 0;
    SpellInfo const* partner = MWAbilityLink::GetJointPartner(spell, &partnerCastMs);
    return partner != nullptr && partnerCastMs > 0 && IsMovementCastSpell(partner->Id) == true;
}

Spell* EverQuestMod::GetActiveMovementCastSpellForPlayer(Player* player)
{
    if (player == nullptr || MovementCastSnareSpellIDs.empty() == true)
        return nullptr;
    Spell* spell = player->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (spell == nullptr || spell->getState() != SPELL_STATE_PREPARING || spell->GetCastTimeRemaining() <= 0)
        return nullptr;
    if (spell->IsTriggered() == true || spell->IsAutoRepeat() == true || spell->IsNextMeleeSwingSpell() == true)
        return nullptr;
    if (IsMovementCastInProgress(spell) == false)
        return nullptr;
    return spell;
}

bool EverQuestMod::IsMovementCastStartBlockedForPlayer(Player* player, Spell* spell)
{
    if (player == nullptr || spell == nullptr || MovementCastSnareSpellIDs.empty() == true)
        return false;
    if (player->isMoving() == false || spell->IsTriggered() == true || spell->IsAutoRepeat() == true)
        return false;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr || IsMovementCastSpell(spellInfo->Id) == false)
        return false;
    if (IsMoveWhileCastingEnabledForPlayer(player) == true)
        return false;
    if (player->GetCommandStatus(CHEAT_CASTTIME) == true)
        return false;
    return spellInfo->CalcCastTime(player, spell) > 0;
}

void EverQuestMod::CancelMovementCastForJumpingPlayer(Player* player)
{
    if (player == nullptr || ConfigSpellMovementCastJumpCancelEnabled == false)
        return;
    Spell* spell = GetActiveMovementCastSpellForPlayer(player);
    if (spell == nullptr)
        return;

    // The cancel runs the module's own OnSpellCastCancel hook, which is what lifts the casting slow
    spell->cancel(true);
}

void EverQuestMod::CancelMovementCastForMovingPlayer(Player* player, bool isMoving)
{
    if (isMoving == false)
        return;
    Spell* spell = GetActiveMovementCastSpellForPlayer(player);
    if (spell == nullptr || IsMoveWhileCastingEnabledForPlayer(player) == true)
        return;
    spell->cancel(true);
}

void EverQuestMod::ApplyMovementCastSnareForPlayer(Player* player, Spell* spell)
{
    if (player == nullptr || spell == nullptr)
        return;
    if (spell->IsTriggered() == true || spell->getState() != SPELL_STATE_PREPARING || spell->GetCastTimeRemaining() <= 0)
        return;
    if (player->isMoving() == false)
        return;
    if (ConfigSpellMovementCastSnareEnabled == false || ConfigSystemMovementCastSnareSpellID == 0 || IsMovementCastInProgress(spell) == false)
        return;
    if (player->HasAura(ConfigSystemMovementCastSnareSpellID) == true)
        return;
    // A rider on an EverQuest horse with horse inertia on casts on the move at full speed: the horse carries the speed, and its ramp already holds it back
    if (player->IsMounted() == true && EQMount::IsRidingEQHorse(player) == true && IsMountInertiaEnabledForPlayer(player) == true)
        return;
    // A character that turned casting on the move off has the cast broken instead
    if (IsMoveWhileCastingEnabledForPlayer(player) == false)
        return;
    // Meta keystone 69 Mindful Steps (T1314)
    if (EverQuestMeta->HasMechanic(player, MW_META_STAT_MINDFUL_STEPS) == true)
        return;

    // Everything needed off the spell is read before the aura goes on, so nothing here touches a spell that is mid-prepare
    // after another system has had a chance to run
    int32 snareDurationInMS = spell->GetCastTimeRemaining() + EQ_MOVEMENT_CAST_SNARE_DURATION_BUFFER_IN_MS;

    Aura* snareAura = player->AddAura(ConfigSystemMovementCastSnareSpellID, player);
    if (snareAura == nullptr)
        return;

    // Run the debuff timer down with the cast it belongs to, so the icon reads as what it is.  The buffer covers a cast that
    // gets pushed back, and if it does run out early the next movement packet simply puts the slow back on
    if (snareDurationInMS < snareAura->GetMaxDuration())
    {
        snareAura->SetMaxDuration(snareDurationInMS);
        snareAura->SetDuration(snareDurationInMS);
        snareAura->SetNeedClientUpdateForTargets();
    }
}

void EverQuestMod::ApplyMovementCastSnareForPlayerCurrentCast(Player* player)
{
    if (player == nullptr || MovementCastSnareSpellIDs.empty() == true)
        return;
    ApplyMovementCastSnareForPlayer(player, player->GetCurrentSpell(CURRENT_GENERIC_SPELL));
}

void EverQuestMod::ClearMovementCastSnareForPlayer(Player* player)
{
    if (player == nullptr || ConfigSystemMovementCastSnareSpellID == 0)
        return;
    if (player->HasAura(ConfigSystemMovementCastSnareSpellID) == false)
        return;
    player->RemoveAurasDueToSpell(ConfigSystemMovementCastSnareSpellID);
}

void EverQuestMod::UpdateMovementCastSnareForPlayer(Player* player)
{
    if (player == nullptr || ConfigSystemMovementCastSnareSpellID == 0)
        return;
    if (player->HasAura(ConfigSystemMovementCastSnareSpellID) == false)
        return;
    Spell* spell = player->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (spell != nullptr && spell->getState() == SPELL_STATE_PREPARING && ConfigSpellMovementCastSnareEnabled == true && IsMovementCastInProgress(spell) == true)
        return;
    player->RemoveAurasDueToSpell(ConfigSystemMovementCastSnareSpellID);
}

bool EverQuestMod::IsSpellAnEQSpell(uint32 spellID)
{
    if (SpellDataBySpellID.find(spellID) != SpellDataBySpellID.end())
        return true;
    else
        return false;
}

bool EverQuestMod::IsSpellDamageFixed(uint32 spellID)
{
    std::unordered_map<uint32, EverQuestSpell>::const_iterator spellDataItr = SpellDataBySpellID.find(spellID);
    if (spellDataItr == SpellDataBySpellID.end())
        return false;
    return spellDataItr->second.DamageIsFixed;
}

// The maximum health increase (the converter's maximum health aura) of a spell
static bool TryGetSpellMaximumHealthIncrease(SpellInfo const* spellInfo, Unit* caster, int32& maximumHealthIncrease)
{
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].Effect == SPELL_EFFECT_APPLY_AURA && spellInfo->Effects[i].ApplyAuraName == SPELL_AURA_230)
        {
            maximumHealthIncrease = spellInfo->Effects[i].CalcValue(caster);
            return true;
        }
    }
    return false;
}

// An EverQuest buff that raises maximum health and heals too never heals for more than it raised the maximum, whatever spell power, talents and crits added.  The
// converter already holds the heal's own amount to the increase
void EverQuestMod::ClampHealToSpellMaximumHealthIncrease(Unit* caster, uint32& heal, SpellInfo const* spellInfo)
{
    if (caster == nullptr || spellInfo == nullptr || heal == 0)
        return;
    if (spellInfo->HasEffect(SPELL_EFFECT_HEAL) == false)
        return;
    if (IsSpellAnEQSpell(spellInfo->Id) == false)
        return;
    int32 maximumHealthIncrease = 0;
    if (TryGetSpellMaximumHealthIncrease(spellInfo, caster, maximumHealthIncrease) == false || maximumHealthIncrease <= 0)
        return;
    if (heal > uint32(maximumHealthIncrease))
        heal = uint32(maximumHealthIncrease);
}

float EverQuestMod::GetSpellIntensifyingRampStartMultiplier(uint32 spellID, uint8 effectIndex)
{
    if (effectIndex >= MAX_SPELL_EFFECTS)
        return 0.0f;
    std::unordered_map<uint32, EverQuestSpell>::const_iterator spellDataItr = SpellDataBySpellID.find(spellID);
    if (spellDataItr == SpellDataBySpellID.end())
        return 0.0f;
    return spellDataItr->second.IntensifyingRampStartMultipliers[effectIndex];
}

static thread_local EverQuestPendingSwingTimerRestore PendingSwingTimerRestore;

bool EverQuestMod::ShouldSpellPreserveSwingTimers(uint32 spellID)
{
    if (IsSpellIDAnEQSpellID(spellID) == true)
        return ConfigSpellNoSwingTimerResetForEQSpells;
    else
        return ConfigSpellNoSwingTimerResetForWoWSpells;
}

float EverQuestMod::GetFullSwingTimeInMS(Unit* unit, uint8 attackType)
{
    if (unit == nullptr)
        return 0.0f;

    // This is the same value resetAttackTimer writes into the swing timer, since GetAttackTime divides the base attack time by the same attack speed modifier that resetAttackTimer multiplies it back by
    return unit->GetFloatValue(static_cast<uint16>(UNIT_FIELD_BASEATTACKTIME) + attackType);
}

float EverQuestMod::GetSwingTimerRemainingPercent(Unit* unit, uint8 attackType)
{
    float fullSwingTimeInMS = GetFullSwingTimeInMS(unit, attackType);
    if (fullSwingTimeInMS <= 0.0f)
        return -1.0f;

    int32 remainingTimeInMS = unit->getAttackTimer(static_cast<WeaponAttackType>(attackType));
    if (remainingTimeInMS < 0)
        remainingTimeInMS = 0;

    float remainingPercent = static_cast<float>(remainingTimeInMS) / fullSwingTimeInMS;
    if (remainingPercent > 1.0f)
        remainingPercent = 1.0f;
    return remainingPercent;
}

void EverQuestMod::StashSwingTimersBeforeSpellCast(Player* player, Spell* spell)
{
    // Triggered casts never reset the swing timer in the core, so there is nothing to stash or give back for them.
    if (spell != nullptr && spell->IsTriggered() == true)
        return;

    // Clear first on every non-triggered player cast.  A cast that bails out between here and the reset then cannot leave a stale entry sitting on this thread waiting to be matched against some later spell
    PendingSwingTimerRestore.IsActive = false;
    PendingSwingTimerRestore.SpellToken = nullptr;
    PendingSwingTimerRestore.CasterGUID.Clear();

    if (IsEnabled == false)
        return;
    if (player == nullptr || spell == nullptr)
        return;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr)
        return;
    if (ShouldSpellPreserveSwingTimers(spellInfo->Id) == false)
        return;

    for (uint8 attackType = BASE_ATTACK; attackType < MAX_ATTACK; ++attackType)
        PendingSwingTimerRestore.RemainingPercentByAttackType[attackType] = GetSwingTimerRemainingPercent(player, attackType);

    PendingSwingTimerRestore.SpellToken = static_cast<const void*>(spell);
    PendingSwingTimerRestore.CasterGUID = player->GetGUID();
    PendingSwingTimerRestore.IsActive = true;
}

void EverQuestMod::RestoreSwingTimersAfterSpellCast(Unit* caster, Spell* spell)
{
    if (PendingSwingTimerRestore.IsActive == false)
        return;
    if (spell == nullptr || static_cast<const void*>(spell) != PendingSwingTimerRestore.SpellToken)
        return;

    // Consume the snapshot no matter what happens below, so it can never be applied twice
    PendingSwingTimerRestore.IsActive = false;
    PendingSwingTimerRestore.SpellToken = nullptr;

    if (caster == nullptr || caster->IsPlayer() == false)
        return;
    if (caster->GetGUID() != PendingSwingTimerRestore.CasterGUID)
        return;

    for (uint8 attackType = BASE_ATTACK; attackType < MAX_ATTACK; ++attackType)
    {
        float remainingPercent = PendingSwingTimerRestore.RemainingPercentByAttackType[attackType];
        if (remainingPercent < 0.0f)
            continue;
        float fullSwingTimeInMS = GetFullSwingTimeInMS(caster, attackType);
        if (fullSwingTimeInMS <= 0.0f)
            continue;

        int32 restoredTimeInMS = static_cast<int32>(fullSwingTimeInMS * remainingPercent);

        // Only ever hand swing time back, never take any away, so anything the spell itself legitimately did to the timer is left alone
        if (restoredTimeInMS < caster->getAttackTimer(static_cast<WeaponAttackType>(attackType)))
            caster->setAttackTimer(static_cast<WeaponAttackType>(attackType), restoredTimeInMS);
    }
}

bool EverQuestMod::IsSpellAnEQBardSong(uint32 spellID)
{
    if (SpellDataBySpellID.find(spellID) != SpellDataBySpellID.end())
    {
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
        if (!spellInfo)
            return false;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spellInfo->Effects[i].ApplyAuraName != SPELL_AURA_PERIODIC_DUMMY)
                continue;
            if (spellInfo->Effects[i].MiscValue >= EQ_SPELLDUMMYTYPE_BARDSONGENEMYAREA && spellInfo->Effects[i].MiscValue <= EQ_SPELLDUMMYTYPE_BARDSONGANY)
                return true;
        }
    }
    return false;
}

uint32 EverQuestMod::CalculateSpellFocusBoostValue(Unit* caster, uint32 spellID)
{
    if (caster == nullptr)
        return 0;

    // Calculate the boost amount based on caster's auras
    EverQuestSpell curSpell = EverQuest->GetSpellDataForSpellID(spellID);
    uint32 boostValue = 0;
    int32 singingAmplification = 0;
    bool instrumentPlayed = false;      // 34-A5 group D: an instrument that plays the song is held (Instrument Mastery needs one)
    Unit::AuraMap const& auras = caster->GetOwnedAuras();
    for (auto const& aurIter : auras)
    {
        Aura* aura = aurIter.second;
        SpellInfo const* auraInfo = aura->GetSpellInfo();

        // Stock WOW dummy auras reuse the focus dummy type values, so only generated spells can be instruments
        if (auraInfo->World != MW_WORLD_NORRATH)
            continue;
        for (uint8 effIndex = 0; effIndex < MAX_SPELL_EFFECTS; ++effIndex)
        {
            // Focus auras are always dummy
            if (auraInfo->Effects[effIndex].ApplyAuraName != SPELL_AURA_DUMMY)
                continue;
            int auraDummyType = auraInfo->Effects[effIndex].MiscValue;

            // Amplification, Resonance and Harmonize add to each other and to whatever else boosts a sung song
            if (auraDummyType == EQ_SPELLDUMMYTYPE_BARDSINGINGAMPLIFICATION)
            {
                if (curSpell.FocusBoostType == EQ_SPELLFOCUSBOOSTTYPE_BARDSINGING)
                    if (AuraEffect const* amplificationEffect = aura->GetEffect(effIndex))
                        singingAmplification += amplificationEffect->GetAmount();
                continue;
            }

            // Match up focus types and add the boost
            bool focusMatchesSong = false;
            switch (curSpell.FocusBoostType)
            {
                case EQ_SPELLFOCUSBOOSTTYPE_BARDBRASS:
                    focusMatchesSong = (auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSBRASS || auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSALL);
                    break;
                case EQ_SPELLFOCUSBOOSTTYPE_BARDSTRINGED:
                    focusMatchesSong = (auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSSTRING || auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSALL);
                    break;
                case EQ_SPELLFOCUSBOOSTTYPE_BARDWIND:
                    focusMatchesSong = (auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSWIND || auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSALL);
                    break;
                case EQ_SPELLFOCUSBOOSTTYPE_BARDPERCUSSION:
                    focusMatchesSong = (auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSPERCUSSION || auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSALL);
                    break;
                case EQ_SPELLFOCUSBOOSTTYPE_BARDSINGING:
                    focusMatchesSong = (auraDummyType == EQ_SPELLDUMMYTYPE_BARDFOCUSALL);
                    break;
                default:
                    break;
            }

            if (focusMatchesSong == true)
                instrumentPlayed = true;

            // Keep the best (highest) matching instrument
            if (focusMatchesSong && static_cast<uint32>(auraInfo->Effects[effIndex].MiscValueB) > boostValue)
                boostValue = auraInfo->Effects[effIndex].MiscValueB;
        }
    }

    if (singingAmplification > 0)
        boostValue = std::min<uint32>(boostValue + uint32(singingAmplification), EQ_INSTRUMENT_MAX_BOOST_PERCENT);

    // 34-A5 group D: Instrument Mastery (with a matching instrument played) and Singing Mastery, under the same cap
    int32 masteryBoost = EverQuestAA->GetAAInstrumentBoost(caster, curSpell.FocusBoostType, instrumentPlayed);
    if (masteryBoost > 0)
        boostValue = std::min<uint32>(boostValue + uint32(masteryBoost), EQ_INSTRUMENT_MAX_BOOST_PERCENT);

    // Puretone adds to whatever is being played, or to no instrument at all
    switch (curSpell.FocusBoostType)
    {
        case EQ_SPELLFOCUSBOOSTTYPE_BARDBRASS:
        case EQ_SPELLFOCUSBOOSTTYPE_BARDSTRINGED:
        case EQ_SPELLFOCUSBOOSTTYPE_BARDWIND:
        case EQ_SPELLFOCUSBOOSTTYPE_BARDPERCUSSION:
        case EQ_SPELLFOCUSBOOSTTYPE_BARDSINGING:
            if (caster->HasAura(EQ_DISCIPLINE_PURETONE_SPELL_ID) == true)
                boostValue = std::min<uint32>(boostValue + EQ_DISCIPLINE_PURETONE_BOOST_PERCENT, EQ_INSTRUMENT_MAX_BOOST_PERCENT);
            break;
        default:
            break;
    }
    return boostValue;
}
