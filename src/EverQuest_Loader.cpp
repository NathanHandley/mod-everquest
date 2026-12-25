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

#include "EQAreaTriggerHooks.h"
#include "EQMovementHooks.h"
#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_MetaMechanics.h"
#include "EverQuest_MovementGenerator.h"
#include "MWAssault.h"
#include "MWLinkPartnerHooks.h"
#include "ObjectMgr.h"
#include "Spell.h"
#include "SpellAuraEffects.h"

// A worn focus lowers what the wearer's spells cost
static int32 ModifyEverQuestSpellPowerCost(Spell const* spell, int32 powerCost)
{
    if (powerCost <= 0 || EverQuest->IsEnabled == false || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
        return powerCost;
    // TAKP gives an item's cast no mana cost focus
    if (spell->m_CastItem != nullptr)
        return powerCost;
    // A focus past 100% in the data can't make the spell pay the caster
    uint32 focusPercent = std::min<uint32>(EverQuest->GetItemFocusPercentForPlayer(spell->GetCaster()->ToPlayer(), EQ_ITEM_FOCUS_TYPE_MANA_COST, spell->GetSpellInfo()), 100);
    if (focusPercent == 0)
        return powerCost;

    // As TAKP's Mob::SpellFinished: the saving is cut down to whole mana, and a focus that applies always saves at least one
    int32 savedMana = int32((int64(powerCost) * int64(focusPercent)) / 100);
    if (savedMana == 0)
        savedMana = 1;
    return std::max<int32>(0, powerCost - savedMana);
}

// T1555: the EverQuest AA Endless Quiver
static bool IsEverQuestAmmoKept(Player* player, uint32 ammoItemID)
{
    return EverQuest->IsEnabled == true && EverQuestAA->IsArrowKept(player, ammoItemID);
}

// T1555: the EverQuest AA Acrobatics
static uint32 ModifyEverQuestFallDamage(Player* player, uint32 damage)
{
    if (EverQuest->IsEnabled == false || player == nullptr)
        return damage;
    return EverQuest->GetFallDamageAfterAcrobatics(player, damage);
}

// EverQuest's Destroy is the only EQ effect the converter makes an instant kill.  The core asks this on the map thread the spell hits on
static bool HandleEverQuestSpellInstaKill(Spell* spell, Unit* target)
{
    if (EverQuest->IsEnabled == false || spell == nullptr || target == nullptr)
        return false;
    return EverQuest->HandleDestroySpellHit(spell, target);
}

// Worn reagent focuses roll to keep a spell's reagents.  As TAKP's Mob::HasSpellReagent, each unit of a reagent rolls on its own, and the few reagents EQ's
// client never lets a focus keep are always taken.  The core asks once for each reagent a spell names, on the caster's map thread
static uint32 SaveEverQuestSpellReagents(Spell const* spell, uint32 itemID, uint32 itemCount)
{
    if (EverQuest->IsEnabled == false || itemCount == 0 || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
        return 0;
    // T1555: Elemental Pact keeps all of a Magician's pet components, whatever a focus may keep
    if (EverQuestAA->IsPetComponentKept(spell->GetCaster()->ToPlayer(), spell->GetSpellInfo()) == true)
        return itemCount;
    if (EverQuest->IsReagentExemptFromConservation(itemID) == true)
        return 0;
    uint32 focusPercent = EverQuest->GetItemFocusPercentForPlayer(spell->GetCaster()->ToPlayer(), EQ_ITEM_FOCUS_TYPE_REAGENT, spell->GetSpellInfo());
    if (focusPercent == 0)
        return 0;
    uint32 savedCount = 0;
    for (uint32 unitIndex = 0; unitIndex < itemCount; ++unitIndex)
    {
        if (roll_chance_i(int32(focusPercent)) == true)
            ++savedCount;
    }
    return savedCount;
}

// A worn range focus reaches the client as one spell mod for every spell, so what the focus doesn't cover comes back off here.  The core gives that mod to
// every spell that takes spell mods, and so not to one that ignores caster modifiers (every fixed damage EQ spell), and it gives the owner's to a pet's or a
// totem's spells.  The core asks this everywhere it applies the range mod (the range check, the channel range, and SpellInfo::GetMaxRange with a caster,
// which picks nearby targets), always on the caster's map thread
static float ModifyEverQuestSpellRange(Unit const* caster, SpellInfo const* spellInfo, float range)
{
    // No worn focus data (any server before Luclin) means no range focus aura to correct for
    if (EverQuest->IsEnabled == false || caster == nullptr || spellInfo == nullptr || EverQuest->ItemFocusByItemTemplateID.empty() == true)
        return range;
    Player* modOwner = caster->GetSpellModOwner();
    if (modOwner == nullptr)
        return range;
    uint32 appliedPercent = 0;
    if (spellInfo->IsAffectedBySpellMods() == true)
    {
        if (modOwner->HasAura(EQ_ITEM_FOCUS_RANGE_SPELL_ID_LONG) == true)
            appliedPercent = EQ_ITEM_FOCUS_RANGE_PERCENT_LONG;
        else if (modOwner->HasAura(EQ_ITEM_FOCUS_RANGE_SPELL_ID_SHORT) == true)
            appliedPercent = EQ_ITEM_FOCUS_RANGE_PERCENT_SHORT;
    }

    // A focus is for its wearer's own spells, never a pet's
    uint32 coveredPercent = caster->IsPlayer() == true ? EverQuest->GetItemFocusPercentForPlayer(modOwner, EQ_ITEM_FOCUS_TYPE_RANGE, spellInfo) : 0;
    if (appliedPercent == coveredPercent)
        return range;
    return range * float(100 + coveredPercent) / float(100 + appliedPercent);
}

// Worn hate focuses raise or lower the threat the wearer's spells make.  Only real threat is changed, as a focus scaling a spell's threat reduction would make it
// reduce more, and a decrease of 100% or more stops at none rather than turning to a reduction
static float ModifyEverQuestSpellThreat(Unit const* caster, SpellInfo const* spellInfo, float threat)
{
    if (EverQuest->IsEnabled == false || caster == nullptr || caster->IsPlayer() == false || threat <= 0.0f)
        return threat;
    Player* player = const_cast<Player*>(caster->ToPlayer());
    int32 percent = int32(EverQuest->GetItemFocusPercentForPlayer(player, EQ_ITEM_FOCUS_TYPE_HATE_INCREASE, spellInfo));
    percent -= int32(EverQuest->GetItemFocusPercentForPlayer(player, EQ_ITEM_FOCUS_TYPE_HATE_DECREASE, spellInfo));
    return threat * std::max(0.0f, float(100 + percent) / 100.0f);
}

// EverQuest's long heals over time and mana regen buffs, the ones whose ticks show no floating number (lasting over 30 seconds or until cancelled,
// as the client decides it), draw no aggro to the caster as they tick
static bool IsEverQuestHealTickThreatless(AuraEffect const* auraEffect)
{
    if (EverQuest->IsEnabled == false || EverQuest->IsSpellAnEQSpell(auraEffect->GetId()) == false)
        return false;
    int32 maxDuration = auraEffect->GetBase()->GetMaxDuration();
    return maxDuration <= 0 || maxDuration > 30000;
}

static int32 GetEverQuestExclusiveAuraAmount(Unit const* target, AuraEffect const* auraEffect)
{
    if (EverQuest->IsEnabled == false)
        return auraEffect->GetAmount();
    return EverQuest->GetExclusiveAuraAmountForEffect(target, auraEffect);
}

// 34-A5 group C, 263 Bandage Wound (DIRECTION D32): damage leaves the bandage of a player who has the AA alone (EverQuest_AltAdvancementCombat.cpp)
static bool IsEverQuestDamageInterruptExempt(Unit const* unit, SpellInfo const* spellInfo)
{
    if (EverQuest->IsEnabled == false)
        return false;
    return EverQuestAA->IsBandageDamageExempt(unit, spellInfo);
}

// EverQuest spells cost a flat amount of mana whoever casts them, but the converter writes it as a percent of base mana, and base mana differs by class (a
// Death Knight's is far above a Mage's, with a smaller pool).  So every class pays the percent of the Mage's base mana at its level.  The client does the same
// for the same spell ID range (Spell_C_GetPowerCost)
static uint32 GetEverQuestSpellBaseMana(Unit const* caster, SpellInfo const* spellInfo, uint32 baseMana)
{
    if (EverQuest->IsEnabled == false || caster->IsPlayer() == false || spellInfo->World != MW_WORLD_NORRATH)
        return baseMana;
    PlayerClassLevelInfo mageLevelInfo;
    sObjectMgr->GetPlayerClassLevelInfo(CLASS_MAGE, caster->GetLevel(), &mageLevelInfo);
    return mageLevelInfo.basemana != 0 ? mageLevelInfo.basemana : baseMana;
}

// An EQ pet whose owner hovers over a spot with no ground comes in at its owner, on a Luclin server
static bool ShouldEverQuestPetLoadAtOwner(Pet const* pet)
{
    if (EverQuest->IsEnabled == false)
        return false;
    return EverQuest->ShouldPetLoadAtOwnerWhenPositionInvalid(pet);
}

// T1310: Battlemage for an Ability Link's partner
static bool IsEverQuestLinkSpellInstantInMelee(Player* player, SpellInfo const* spellInfo)
{
    return EverQuest->IsEnabled == true && EverQuestMeta->IsCloseQuartersLinkSpell(player, spellInfo) == true;
}

static bool IsInEverQuestLinkSpellMelee(Player* player, Unit* target, Position const* place)
{
    return EverQuestMeta->IsInCloseQuartersRange(player, target, place);
}

static void HandleEverQuestLinkSpellWent(Player* player, SpellInfo const* spellInfo)
{
    EverQuestMeta->AddCloseQuartersCooldown(player, spellInfo);
}

static void HandleEverQuestLinkPartnerCastStart(Player* player, uint32 trigger, SpellInfo const* spellInfo)
{
    EverQuestMeta->HandleLinkPartnerCastStart(player, trigger, spellInfo);
}

static void HandleEverQuestLinkPartnerCastEnd(Player* player, SpellInfo const* spellInfo, bool went)
{
    EverQuestMeta->HandleLinkPartnerCastEnd(player, spellInfo, went);
}

// T1310 C: an Assault's weapon carries its bane damage, as in the player's own hands
static uint32 GetEverQuestAssaultWeaponBonus(uint32 weaponEntry, Unit const* target)
{
    return EverQuest->IsEnabled == true ? EverQuest->GetItemBaneDamage(weaponEntry, target) : 0;
}

void AddEverQuestPlayerScripts();
void AddEverQuestWorldScripts();
void AddEverQuestUnitScripts();
void AddEverQuestAllGameObjectScripts();
void AddEverQuestGameEventScripts();
void AddEverQuestAllCreatureScripts();
void AddEverQuestAccountScripts();
void AddEverQuestAllMapScripts();
void AddEverQuestAllSpellScripts();
void AddEverQuestFocusBoostAuraScripts();
void AddEverQuestFocusBoostNonAuraScripts();
void AddEverQuestBardSongAuraScripts();
void AddEverQuestCharmAuraScripts();
void AddEverQuestMetaKeysPetScripts();
void AddEverQuestMesmerizeAuraScripts();
void AddEverQuestIllusionSpellScripts();
void AddEverQuestResistDiffSpellScripts();
void AddEverQuestPlayerCasterOnlySpellScripts();
void AddEverQuestFrostbiteChillSpellScripts();
void AddEverQuestManaGainSpellPowerSpellScripts();
void AddEverQuestLifeCostSpellScripts();
void AddEverQuestFixedPercentHealSpellScripts();
void AddEverQuestHarmTouchSpellScripts();
void AddEverQuestDamageShieldMarkScripts();
void AddEverQuestIntenseHealingExhaustionScripts();
void AddEverQuestDisciplineScripts();
void AddEverQuestRainTargetBudgetScripts();
void AddEverQuestIntensifyingPeriodicAuraScripts();
void AddEverQuestTalentInteractionScripts();
void AddEverQuestItemScripts();
void AddEverQuestPetScripts();
void AddEverQuestCommandScripts();
void AddEverQuestServerScripts();
void AddEverQuestGlobalScripts();
void AddEverQuestTransportScripts();
void AddEverQuestGossipScripts();
void AddEverQuestMiscScripts();
void AddEverQuestAreaTriggerScripts();
bool HandleEverQuestZoneLineAreaTriggerForGameMaster(Player* player, AreaTrigger const* trigger);
void AddEverQuestSpellEffectScripts();

void Addmod_everquestScripts()
{
    EverQuestMod::RegisterCharacterStatements(); // CORE-MODSTMT: before the databases open
    AddEverQuestWorldScripts();
    AddEverQuestPlayerScripts();
    AddEverQuestUnitScripts();
    AddEverQuestAllGameObjectScripts();
    AddEverQuestGameEventScripts();
    AddEverQuestAllCreatureScripts();
    AddEverQuestAccountScripts();
    AddEverQuestAllMapScripts();
    AddEverQuestAllSpellScripts();
    AddEverQuestFocusBoostAuraScripts();
    AddEverQuestFocusBoostNonAuraScripts();
    AddEverQuestBardSongAuraScripts();
    AddEverQuestCharmAuraScripts();
    AddEverQuestMesmerizeAuraScripts();
    AddEverQuestIllusionSpellScripts();
    AddEverQuestResistDiffSpellScripts();
    AddEverQuestPlayerCasterOnlySpellScripts();
    AddEverQuestFrostbiteChillSpellScripts();
    AddEverQuestManaGainSpellPowerSpellScripts();
    AddEverQuestLifeCostSpellScripts();
    AddEverQuestFixedPercentHealSpellScripts();
    AddEverQuestHarmTouchSpellScripts();
    AddEverQuestDamageShieldMarkScripts();
    AddEverQuestIntenseHealingExhaustionScripts();
    AddEverQuestDisciplineScripts();
    AddEverQuestMetaMechanicScripts();
    AddEverQuestMetaKeysPetScripts();
    AddEverQuestRainTargetBudgetScripts();
    AddEverQuestIntensifyingPeriodicAuraScripts();
    AddEverQuestTalentInteractionScripts();
    AddEverQuestItemScripts();
    AddEverQuestPetScripts();
    AddEverQuestCommandScripts();
    AddEverQuestServerScripts();
    AddEverQuestGlobalScripts();
    AddEverQuestTransportScripts();

    // EverQuest grids and roam boxes are the idle movement of spawns on EverQuest maps (the core asks through this hook)
    EverQuestMovementHooks::IdleMovementSelector = &SelectEverQuestIdleMovementGenerator;
    EverQuestMovementHooks::SpellPowerCostModifier = &ModifyEverQuestSpellPowerCost;
    EverQuestMovementHooks::SpellReagentSaver = SaveEverQuestSpellReagents;
    EverQuestMovementHooks::SpellRangeModifier = ModifyEverQuestSpellRange;
    EverQuestMovementHooks::SpellThreatModifier = ModifyEverQuestSpellThreat;
    EverQuestMovementHooks::PetLoadAtOwnerSelector = ShouldEverQuestPetLoadAtOwner;
    EverQuestMovementHooks::SpellInstaKillHandler = HandleEverQuestSpellInstaKill;
    EverQuestMovementHooks::HealTickThreatless = IsEverQuestHealTickThreatless;
    EverQuestMovementHooks::ExclusiveAuraAmount = GetEverQuestExclusiveAuraAmount;
    EverQuestMovementHooks::SpellBaseMana = GetEverQuestSpellBaseMana;
    EverQuestMovementHooks::DamageInterruptExempt = IsEverQuestDamageInterruptExempt;
    EverQuestMovementHooks::FallDamageModifier = ModifyEverQuestFallDamage;
    EverQuestMovementHooks::AmmoKept = IsEverQuestAmmoKept;
    MWLinkPartnerHooks::InstantInMelee = IsEverQuestLinkSpellInstantInMelee;
    MWLinkPartnerHooks::InMelee = IsInEverQuestLinkSpellMelee;
    MWLinkPartnerHooks::Went = HandleEverQuestLinkSpellWent;
    MWLinkPartnerHooks::CastStart = HandleEverQuestLinkPartnerCastStart;
    MWLinkPartnerHooks::CastEnd = HandleEverQuestLinkPartnerCastEnd;
    MWAssault::WeaponBonusDamage = GetEverQuestAssaultWeaponBonus;

    // Game masters skip area trigger scripts, so the core hands their EverQuest zone lines over through this
    EverQuestAreaTriggerHooks::GameMasterZoneLineHandler = &HandleEverQuestZoneLineAreaTriggerForGameMaster;
    AddEverQuestGossipScripts();
    AddEverQuestMiscScripts();
    AddEverQuestAreaTriggerScripts();
    AddEverQuestSpellEffectScripts();
}
