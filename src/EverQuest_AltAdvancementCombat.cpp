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

// MergedWorlds EverQuest AA, 34-A5 group C (Lane CoH; scratch\lane\34a5\PLAN.md section 8, the Integrator's rulings Q-C1..Q-C3): the melee and
// combat skill script abilities.  Each reads its SPA from the player's script values (GetPlayerScriptValue, the rank in effect per ability,
// summed per SPA).  Finishing Blow and Flurry act on a melee swing (ModifyMeleeDamage), Archery Mastery and Chaotic Stab's damage on a direct
// damage spell (ModifySpellDamageTaken), Dragon Punch on the Monk skill's damage and landing, Chaotic Stab and 2 Hand Bash at the cast check,
// Rapid Feign after the cast, Critical Mend in Mend's heal script, and Bandage Wound through the core's damage interrupt hook (EQMovementHooks.h
// DamageInterruptExempt).  Ambidexterity and Return Kick's SPA 173 are carriers (converter)

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Creature.h"
#include "Item.h"
#include "Log.h"
#include "MWAbilityLink.h"
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "WorldPacket.h"

#include <algorithm>
#include <limits>

namespace
{
    constexpr uint32 FINISHING_BLOW_CHANCE_SCALE      = 1000;   // SPA 278 base1 500: a 500 in 1000 chance (TAKP's per-mille rolls)
    constexpr uint32 FINISHING_BLOW_HEALTH_PERCENT    = 10;     // the target at or below 10% health
    constexpr uint32 FINISHING_BLOW_DAMAGE            = 32000;  // SPA 278 base2, before armor: at least the target's health four times over
    constexpr uint32 FLURRY_EXTRA_ATTACK_SOURCE_SPELL = 12966;  // WoW "Flurry": the extra attacks' source (the combat log's "gains N extra attacks through")
    constexpr int32  CHAOTIC_STAB_DAMAGE_PERCENT      = 20;     // the grooming's Backstab +20% (SPA 253 is a flag)
    constexpr float  DRAGON_PUNCH_KNOCKBACK_SPEED_XY  = 8.0f;
    constexpr float  DRAGON_PUNCH_KNOCKBACK_SPEED_Z   = 4.0f;

    // Rapid Feign (SPA 227 base1 1/3/5, TAKP's seconds off a ~10 s reuse): the grooming's 10/25/50% of Feign Death's cooldown
    int32 GetRapidFeignCooldownPercent(int32 value)
    {
        if (value >= 5)
            return 50;
        if (value >= 3)
            return 25;
        return value > 0 ? 10 : 0;
    }

    bool IsShield(Item const* item)
    {
        return item != nullptr && item->GetTemplate() != nullptr && item->GetTemplate()->Class == ITEM_CLASS_ARMOR && item->GetTemplate()->SubClass == ITEM_SUBCLASS_ARMOR_SHIELD;
    }

    bool IsTwoHandedWeapon(Item const* item)
    {
        return item != nullptr && item->GetTemplate() != nullptr && item->GetTemplate()->InventoryType == INVTYPE_2HWEAPON;
    }

    // Every rank of the Paladin's Lay on Hands (633 and up), which the EverQuest Paladin learns too
    bool IsLayOnHands(SpellInfo const* spellInfo)
    {
        return spellInfo->SpellFamilyName == SPELLFAMILY_PALADIN && spellInfo->HasEffect(SPELL_EFFECT_HEAL_MAX_HEALTH) == true;
    }
}

bool EverQuestAAMod::IsMeleeScriptSPA(uint16 spa)
{
    switch (spa)
    {
        case EQ_AA_SPA_SCRIPT_FINISHING_BLOW:
        case EQ_AA_SPA_SCRIPT_FINISHING_BLOW_LEVEL:
        case EQ_AA_SPA_SCRIPT_FLURRY:
        case EQ_AA_SPA_SCRIPT_CHAOTIC_STAB:
        case EQ_AA_SPA_SCRIPT_DRAGON_PUNCH:
        case EQ_AA_SPA_SCRIPT_TWO_HAND_BASH:
        case EQ_AA_SPA_SCRIPT_RAPID_FEIGN:
        case EQ_AA_SPA_SCRIPT_CRITICAL_MEND:
        case EQ_AA_SPA_SCRIPT_ARCHERY_MASTERY:
        case EQ_AA_SPA_SCRIPT_BANDAGE_WOUND:
        case EQ_AA_SPA_SCRIPT_FIRST_AID:            // group E
        case EQ_AA_SPA_SCRIPT_ENDLESS_QUIVER:       // T1555
        case EQ_AA_SPA_SCRIPT_MW_LAY_ON_HANDS:      // T1555
        case EQ_AA_SPA_SCRIPT_MW_PET_COMPONENTS:    // T1555
        case EQ_AA_SPA_SCRIPT_MW_PET_DAMAGE:        // T1555
            return true;
        default:
            return false;
    }
}

// A player's melee swing (ModifyMeleeDamage, before armor): Finishing Blow, then Flurry on a main-hand swing that is not itself an extra attack
void EverQuestAAMod::ApplyAAMeleeScripts(Unit* attacker, Unit* target, WeaponAttackType attackType, uint32& damage)
{
    if (Active == false || attacker == nullptr || target == nullptr || attacker->IsPlayer() == false || target->IsAlive() == false)
        return;
    if (attackType != BASE_ATTACK && attackType != OFF_ATTACK)
        return;
    Player* player = attacker->ToPlayer();
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false || state->ScriptValues.empty() == true)
        return;

    // Finishing Blow: a non-boss creature at or below 10% health and at or below the level gate (SPA 440)
    int32 finishingChance = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_FINISHING_BLOW);
    int32 finishingLevel = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_FINISHING_BLOW_LEVEL);
    if (damage > 0 && finishingChance > 0 && finishingLevel > 0 && target->IsCreature() == true && EverQuest->IsEQBossTierCreature(target) == false
        && target->GetHealthPct() <= float(FINISHING_BLOW_HEALTH_PERCENT) && int32(EverQuest->GetLevelForEQRules(target)) <= finishingLevel
        && urand(1, FINISHING_BLOW_CHANCE_SCALE) <= uint32(finishingChance))
    {
        uint32 healthBefore = target->GetHealth();
        damage = std::max<uint32>(damage, std::max<uint32>(FINISHING_BLOW_DAMAGE, healthBefore * 4));
        ++state->FinishingBlows;
        LOG_INFO(EQ_AA_LOG_CATEGORY, "Finishing Blow: {} on {} ({}, EQ level {}, {:.1f}% health, {} left): the swing is {} before armor", player->GetName(),
            target->GetName(), target->GetEntry(), uint32(EverQuest->GetLevelForEQRules(target)), target->GetHealthPct(), healthBefore, damage);
    }

    // Flurry: 1-2 extra main-hand attacks, queued as an extra attack effect would be (drained next update, never chaining)
    int32 flurryChance = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_FLURRY);
    bool flurryEligible = flurryChance > 0 && attackType == BASE_ATTACK && player->GetLastExtraAttackSpell() == 0;
    if (flurryEligible == true)
        ++state->FlurryChances;
    if (flurryEligible == true && roll_chance_i(flurryChance) == true)
    {
        uint32 extraAttacks = urand(1, 2);
        player->SetLastDamagedTargetGuid(target->GetGUID());
        player->AddExtraAttacks(extraAttacks);
        player->SetLastExtraAttackSpell(FLURRY_EXTRA_ATTACK_SOURCE_SPELL);
        ++state->FlurryRounds;
        state->FlurryExtraAttacks += extraAttacks;
    }
}

// A direct damage spell by a player (ModifySpellDamageTaken): Archery Mastery on a ranged attack (Auto Shot, Shoot, a ranged ability), and
// Chaotic Stab's +20% on Piercing Backstab
void EverQuestAAMod::ApplyAASpellDamageScripts(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo)
{
    if (Active == false || attacker == nullptr || target == nullptr || spellInfo == nullptr || attacker->IsPlayer() == false)
        return;
    Player* player = attacker->ToPlayer();
    if (EverQuest->ConfigSystemCombatSkillBashSpellID != 0 && spellInfo->Id == EverQuest->ConfigSystemCombatSkillBashSpellID)
        ++GetPlayerState(player)->BashDamageEvents;
    if (damage <= 0)
        return;
    if (spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED)
    {
        int32 archeryPercent = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_ARCHERY_MASTERY);
        if (archeryPercent > 0)
            damage += int32((int64(damage) * archeryPercent) / 100);
    }
    if (EverQuest->IsPiercingBackstabSpell(spellInfo->Id) == true && GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_CHAOTIC_STAB) > 0)
        damage += int32((int64(damage) * CHAOTIC_STAB_DAMAGE_PERCENT) / 100);
    damage = int32(GetPoisonMasteryDamage(player, uint32(damage), spellInfo));
}

// Dragon Punch (SPA 288): its damage percent (ApplyCombatSkillSpellDamageRules adds it to the skill's hit)
int32 EverQuestAAMod::GetDragonPunchDamagePercent(Player* player)
{
    return std::max<int32>(GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_DRAGON_PUNCH), 0);
}

// Dragon Punch landed: a knockback on a non-boss creature
void EverQuestAAMod::OnDragonPunchLanded(Player* player, Unit* target)
{
    if (Active == false || player == nullptr || target == nullptr || target->IsAlive() == false || target->IsCreature() == false)
        return;
    if (GetDragonPunchDamagePercent(player) <= 0 || EverQuest->IsEQBossTierCreature(target) == true)
        return;
    target->KnockbackFrom(player->GetPositionX(), player->GetPositionY(), DRAGON_PUNCH_KNOCKBACK_SPEED_XY, DRAGON_PUNCH_KNOCKBACK_SPEED_Z);
    ++GetPlayerState(player)->DragonPunchKnockbacks;
}

// The cast check (OnSpellCheckCast): Piercing Backstab must come from behind without Chaotic Stab (the core's custom attribute is taken off at
// load), and Bash needs a shield, or a two-handed weapon with 2 Hand Bash (the Spell.dbc requirement is gone).  The refusals are the core's own
bool EverQuestAAMod::CheckAACombatSkillCast(Player* player, Spell const* spell, SpellCastResult& res)
{
    if (player == nullptr || spell == nullptr)
        return false;
    uint32 spellID = spell->GetSpellInfo()->Id;
    if (EverQuest->IsPiercingBackstabSpell(spellID) == true)
    {
        Unit* target = spell->m_targets.GetUnitTarget();
        // T1310: the core's one answer for where a cast comes from (the player's place, or a link partner's apparition's)
        if (target != nullptr && target != player && MWAbilityLink::IsAttackerInFront(target, player, spellID) == true && GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_CHAOTIC_STAB) <= 0)
        {
            res = SPELL_FAILED_NOT_BEHIND;
            return true;
        }
        return false;
    }
    if (EverQuest->ConfigSystemCombatSkillBashSpellID != 0 && spellID == EverQuest->ConfigSystemCombatSkillBashSpellID)
    {
        Item const* offHand = player->GetUseableItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
        Item const* mainHand = player->GetUseableItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
        EverQuestAAPlayerState* state = GetPlayerState(player);
        bool const isDryCheck = spell->IsMWDryCheck(); // CoH-Q3: the same answers, with no count and no packet
        if (IsShield(offHand) == true)
        {
            if (isDryCheck == false)
                ++state->BashShieldAllowed;
            return false;
        }
        if (IsTwoHandedWeapon(mainHand) == true && GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_TWO_HAND_BASH) > 0)
        {
            if (isDryCheck == false)
                ++state->BashTwoHandAllowed;
            return false;
        }
        if (isDryCheck == true)
        {
            EverQuest->LogQuietSpellCheck(player, spellID, "Bash needs a shield in the off hand (or a two-handed weapon and 2 Hand Bash)");
            res = SPELL_FAILED_DONT_REPORT;
            return true;
        }
        ++state->BashRefused;
        // The refusal the client showed before (its Spell.dbc asked for a shield): SPELL_FAILED_EQUIPPED_ITEM_CLASS with the item class and
        // subclass mask it names ("Must have a Shield equipped").  The core would send the spell's own, now none ("Must have a %s equipped"), so
        // this sends it and the cast ends unreported
        WorldPacket data(SMSG_CAST_FAILED, 1 + 4 + 1 + 4 + 4);
        data << uint8(spell->m_cast_count);
        data << uint32(spellID);
        data << uint8(SPELL_FAILED_EQUIPPED_ITEM_CLASS);
        data << uint32(ITEM_CLASS_ARMOR);
        data << uint32(1 << ITEM_SUBCLASS_ARMOR_SHIELD);
        player->SendDirectMessage(&data);
        res = SPELL_FAILED_DONT_REPORT;
        return true;
    }
    return false;
}

// After the cast (OnSpellCast, after the core started the cooldown): Bash casts are counted, and Rapid Feign shortens Feign Death's
void EverQuestAAMod::OnAACombatSkillCast(Player* player, Spell const* spell, SpellInfo const* spellInfo)
{
    if (Active == false || player == nullptr || spellInfo == nullptr)
        return;
    if (EverQuest->ConfigSystemCombatSkillBashSpellID != 0 && spellInfo->Id == EverQuest->ConfigSystemCombatSkillBashSpellID)
    {
        EverQuestAAPlayerState* state = GetPlayerState(player);
        ++state->BashCast;
        Unit const* target = spell != nullptr ? spell->m_targets.GetUnitTarget() : nullptr;
        state->LastBashTarget = target == nullptr ? "none" : (target == player ? "self" : target->GetName());
        return;
    }
    if (EverQuest->ConfigSystemCombatSkillFeignDeathSpellID == 0 || spellInfo->Id != EverQuest->ConfigSystemCombatSkillFeignDeathSpellID)
        return;
    int32 percent = GetRapidFeignCooldownPercent(GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_RAPID_FEIGN));
    if (percent <= 0)
        return;
    uint32 delay = player->GetSpellCooldownDelay(spellInfo->Id);
    if (delay == 0)
        return;
    int32 cut = int32((uint64(delay) * uint64(percent)) / 100);
    player->ModifySpellCooldown(spellInfo->Id, -cut);
    EverQuestAAPlayerState* state = GetPlayerState(player);
    ++state->FeignCooldownCuts;
    state->LastFeignCooldownMS = delay;
    state->LastFeignCooldownCutMS = uint32(cut);
}

// Critical Mend (SPA 275): Mend's chance of a superior mend, twice the heal (EverQuest_FixedPercentHealSpellScript)
bool EverQuestAAMod::RollSuperiorMend(Player* player, uint32 spellID)
{
    if (Active == false || player == nullptr || EverQuest->ConfigSystemCombatSkillMendSpellID == 0 || spellID != EverQuest->ConfigSystemCombatSkillMendSpellID)
        return false;
    int32 chance = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_CRITICAL_MEND);
    if (chance <= 0 || roll_chance_i(chance) == false)
        return false;
    ++GetPlayerState(player)->SuperiorMends;
    return true;
}

// Bandage Wound (SPA 282, D32 "Damage won't interrupt"): the core asks, on damage only, for each aura damage would remove and for the channel it
// would interrupt.  A bandage (MECHANIC_BANDAGE: the First Aid bandages, aura and channel) on a player who has the AA is kept.  Moving and every
// other interrupt are the core's as before, and Recently Bandaged is unchanged.  Every rank gives the same here (the Integrator), and more healing by rank
// below (Nathan, 2026-12-25, T1627)
bool EverQuestAAMod::IsBandageDamageExempt(Unit const* unit, SpellInfo const* spellInfo)
{
    if (Active == false || unit == nullptr || spellInfo == nullptr || unit->IsPlayer() == false || spellInfo->Mechanic != MECHANIC_BANDAGE)
        return false;
    Player* player = const_cast<Player*>(unit->ToPlayer());
    if (GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_BANDAGE_WOUND) <= 0)
        return false;
    ++GetPlayerState(player)->BandageDamageKept;
    return true;
}

// Group E: First Aid (SPA 269, D29) raises a WoW bandage's heal by its percent.  The core hands the caster to ModifyHealReceived as the healer on
// a periodic heal tick (AuraEffect::HandlePeriodicHealAurasTick, after the healing bonuses and the crit), so the bandager's value counts, as EQ's
// bind wound cap is the binder's, whoever is bandaged.  Bandage Wound's 10, 25 or 50 % (T1627) are added to it, not multiplied
void EverQuestAAMod::ApplyAAFirstAid(Unit* healer, uint32& heal, SpellInfo const* spellInfo)
{
    if (Active == false || healer == nullptr || spellInfo == nullptr || heal == 0 || healer->IsPlayer() == false || spellInfo->Mechanic != MECHANIC_BANDAGE)
        return;
    Player* player = healer->ToPlayer();
    int32 percent = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_FIRST_AID);
    if (EverQuest->ConfigAAButtonEffectsEnable == true)
        percent += GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_BANDAGE_WOUND);
    if (percent <= 0)
        return;
    uint32 before = heal;
    heal = uint32(std::min<uint64>(uint64(heal) * uint64(100 + percent) / 100, std::numeric_limits<uint32>::max()));
    EverQuestAAPlayerState* state = GetPlayerState(player);
    ++state->FirstAidTicks;
    state->LastFirstAidHealBefore = before;
    state->LastFirstAidHealAfter = heal;
}

// Improved Lay on Hands (AA 189, T1555), its heal: the core heals for the caster's most health, the ability's text promises the target's, and the larger one
// counts, so it never heals less than without.  The heal is raised in proportion, which keeps whatever lowers or raises the target's healing
void EverQuestAAMod::ApplyAALayOnHandsHeal(Unit* caster, Unit* target, uint32& heal, SpellInfo const* spellInfo)
{
    if (Active == false || caster == nullptr || target == nullptr || spellInfo == nullptr || heal == 0 || caster->IsPlayer() == false || IsLayOnHands(spellInfo) == false)
        return;
    if (caster->GetMaxHealth() == 0 || target->GetMaxHealth() <= caster->GetMaxHealth())
        return;
    if (GetPlayerScriptValue(caster->ToPlayer(), EQ_AA_SPA_SCRIPT_MW_LAY_ON_HANDS) <= 0)
        return;
    heal = uint32(std::min<uint64>(uint64(heal) * target->GetMaxHealth() / caster->GetMaxHealth(), std::numeric_limits<uint32>::max()));
}

// Its reuse (OnSpellCast, after the core started the cooldown): value seconds at most.  Every rank shares the reuse, so each one's is cut, and one that is
// already shorter stays.  The shortened time is the one the core saves, so it also holds after a login.
// The client started its own 20 minutes at the go just sent, and a change of a running reuse may not reach it there (probe p46b, T1246).  So it is told as the
// core tells it Meta's times (Player::FlushMetaCooldownDeltas): the old one cleared, then the time left, and again for each rank the player knows, as the
// explicit time locks one spell only
void EverQuestAAMod::ApplyAALayOnHandsReuse(Player* player, SpellInfo const* spellInfo)
{
    if (Active == false || player == nullptr || spellInfo == nullptr || IsLayOnHands(spellInfo) == false)
        return;
    int32 seconds = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_MW_LAY_ON_HANDS);
    if (seconds <= 0)
        return;
    uint32 mostMS = uint32(seconds) * IN_MILLISECONDS;
    for (uint32 rankSpellID = sSpellMgr->GetFirstSpellInChain(spellInfo->Id); rankSpellID != 0; rankSpellID = sSpellMgr->GetNextSpellInChain(rankSpellID))
    {
        uint32 delay = player->GetSpellCooldownDelay(rankSpellID);
        if (delay <= mostMS)
            continue;
        player->ModifySpellCooldown(rankSpellID, -int32(delay - mostMS));
        if (player->HasSpell(rankSpellID) == false)
            continue;
        player->SendClearCooldown(rankSpellID, player);
        WorldPacket cooldownPacket;
        bool const wasCast = rankSpellID == spellInfo->Id;     // the clear also ends the global cooldown the cast started
        player->BuildCooldownPacket(cooldownPacket, wasCast == true && spellInfo->StartRecoveryTime > 0 ? SPELL_COOLDOWN_FLAG_INCLUDE_GCD : SPELL_COOLDOWN_FLAG_NONE, rankSpellID, mostMS);
        player->SendDirectMessage(&cooldownPacket);
    }
}

// Elemental Pact (AA 182, T1555), the components: a Magician's pet spell keeps them.  The core still wants them in the bags for the cast
bool EverQuestAAMod::IsPetComponentKept(Player* player, SpellInfo const* spellInfo)
{
    if (Active == false || player == nullptr || spellInfo == nullptr || spellInfo->HasEffect(SPELL_EFFECT_SUMMON_PET) == false)
        return false;
    if (GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_MW_PET_COMPONENTS) <= 0)
        return false;
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        if (spellInfo->Effects[effectIndex].Effect != SPELL_EFFECT_SUMMON_PET)
            continue;
        uint8 world = MW_CLASS_WORLD_NONE;
        uint32 key = 0;
        Pet::ResolveMWClassOwner(player, spellInfo->Id, uint32(spellInfo->Effects[effectIndex].MiscValue), SUMMON_PET, world, key);
        return world == MW_WORLD_NORRATH && key == EQ_EQCLASS_MAGICIAN;
    }
    return false;
}

// Its damage: what a Magician's pet does to others, in melee and with its spells, is value % higher.  No other class's pet of the same player gains
uint32 EverQuestAAMod::GetElementalPactDamage(Unit* attacker, uint32 damage)
{
    if (Active == false || attacker == nullptr || damage == 0)
        return damage;
    Pet* pet = attacker->ToPet();
    if (pet == nullptr || pet->GetMWClassWorld() != MW_WORLD_NORRATH || pet->GetMWClassKey() != EQ_EQCLASS_MAGICIAN || pet->GetOwner() == nullptr)
        return damage;
    int32 percent = GetPlayerScriptValue(pet->GetOwner(), EQ_AA_SPA_SCRIPT_MW_PET_DAMAGE);
    if (percent <= 0)
        return damage;
    return uint32(std::min<uint64>(uint64(damage) * uint64(100 + percent) / 100, uint64(std::numeric_limits<int32>::max())));
}

// Poison Mastery (AA 244, T1555): what an EverQuest poison on the weapon does, at once and over time, 15 / 30 / 45 % more.  Other games' poisons are not meant
uint32 EverQuestAAMod::GetPoisonMasteryDamage(Unit* attacker, uint32 damage, SpellInfo const* spellInfo)
{
    if (Active == false || attacker == nullptr || spellInfo == nullptr || damage == 0 || attacker->IsPlayer() == false)
        return damage;
    if (EverQuest->IsSpellAnEQWeaponPoisonProc(spellInfo->Id) == false)
        return damage;
    uint32 const percent = uint32(GetPlayerState(attacker->ToPlayer())->PoisonMasteryRank) * EQ_AA_POISON_MASTERY_DAMAGE_PERCENT;
    return uint32(std::min<uint64>((uint64(damage) * uint64(100 + percent) + 50) / 100, uint64(std::numeric_limits<int32>::max())));
}

// And putting one on takes 25 / 50 / 75 % less time (from 4 seconds: 3, 2, 1)
void EverQuestAAMod::ApplyPoisonMasteryCastTime(Player* player, SpellInfo const* spellInfo, int32& castTime)
{
    if (Active == false || player == nullptr || spellInfo == nullptr || castTime <= 0 || EverQuest->IsSpellAnEQWeaponPoisonApply(spellInfo->Id) == false)
        return;
    int32 const percent = std::min<int32>(int32(GetPlayerState(player)->PoisonMasteryRank) * EQ_AA_POISON_MASTERY_FASTER_PERCENT, 100);
    castTime = int32(int64(castTime) * (100 - percent) / 100);
}

// Endless Quiver (AA 205, SPA 251, T1555): a shot leaves the arrow in the bags.  Arrows only, no bullets, and the client wants one there to shoot at all.
// The 15% faster shots of its text come later
bool EverQuestAAMod::IsArrowKept(Player* player, uint32 ammoItemID)
{
    if (Active == false || player == nullptr)
        return false;
    ItemTemplate const* ammoTemplate = sObjectMgr->GetItemTemplate(ammoItemID);
    if (ammoTemplate == nullptr || ammoTemplate->Class != ITEM_CLASS_PROJECTILE || ammoTemplate->SubClass != ITEM_SUBCLASS_ARROW)
        return false;
    int32 percent = GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_ENDLESS_QUIVER);
    return percent > 0 && (percent >= 100 || roll_chance_i(percent) == true);
}
