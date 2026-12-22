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

// Creature combat: dual wield and extra attacks, ranged attacks, summoning, combat abilities, enrage, flurry and rampage, the enrage riposte, damage multipliers, world bosses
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
#include "MWMetaMelee.h"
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

bool EverQuestMod::IsCreatureDualWielding(Map* map, ObjectGuid creatureGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    auto mapIt = VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.find(GetMapInstanceKey(map));
    if (mapIt == VisualEquippedItemsByMapInstanceKeyThenCreatureGUID.end())
        return false;
    auto it = mapIt->second.find(creatureGUID);
    if (it == mapIt->second.end())
        return false;
    return it->second.IsDualWielding;
}

// Formula based from formulas in TAKP (EQMacEmu/Server)
uint32 EverQuestMod::GetEQNPCMeleeWeaponSkillForLevel(uint32 level)
{
    if (level <= 7)
        return 0;
    if (level > 50)
        return 250;
    return std::min<uint32>(level * 5, 210);
}

// Set while a creature swings its off-hand round (which the core swings as BASE_ATTACK), so hooks reached from those swings can tell them from main-hand ones.  An
// EverQuest Disarm takes only the primary (research 38-B)
static thread_local bool IsDoingCreatureOffHandRound = false;

class EverQuestCreatureOffHandRoundGuard
{
public:
    EverQuestCreatureOffHandRoundGuard() : PreviousValue(IsDoingCreatureOffHandRound) { IsDoingCreatureOffHandRound = true; }
    ~EverQuestCreatureOffHandRoundGuard() { IsDoingCreatureOffHandRound = PreviousValue; }
private:
    bool PreviousValue;
};

bool EverQuestMod::IsCreatureOffHandRoundInProgress()
{
    return IsDoingCreatureOffHandRound;
}

// Formula based from formulas in TAKP (EQMacEmu/Server). Driven from landed main-hand auto attack.
void EverQuestMod::TryDoCreatureEQMeleeExtraAttacks(Unit* attacker, Unit* victim)
{
    if (attacker == nullptr || victim == nullptr)
        return;
    if (attacker->IsCreature() == false)
        return;
    if (victim->IsAlive() == false)
        return;

    Creature* creature = attacker->ToCreature();

    // Restrict to EverQuest zones
    uint32 mapID = creature->GetMap()->GetId();
    if (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax)
        return;

    // Prevent injected swings from repeating
    ObjectGuid attackerGUID = attacker->GetGUID();
    uint64 mapInstanceKey = GetMapInstanceKey(creature->GetMap());
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto guardMapIt = CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.find(mapInstanceKey);
        if (guardMapIt != CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.end() && guardMapIt->second.count(attackerGUID) > 0)
            return;
    }

    uint32 level = GetLevelForEQRules(creature);
    uint32 weaponSkill = GetEQNPCMeleeWeaponSkillForLevel(level);
    if (weaponSkill == 0)
        return;

    uint32 effectiveSkill = weaponSkill;
    if (level > 35)
        effectiveSkill += level;

    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey[mapInstanceKey].insert(attackerGUID);
    }

    // Main-hand double attack. "effectiveSkill" out of 500. Warrior creatures 60+ rolls for a triple attack at 13.5%
    if (effectiveSkill > urand(0, 499))
    {
        if (victim->IsAlive() == true)
            creature->AttackerStateUpdate(victim, BASE_ATTACK, true);

        if (victim->IsAlive() == true && creature->getClass() == CLASS_WARRIOR && level >= 60 && urand(0, 999) < 135)
            creature->AttackerStateUpdate(victim, BASE_ATTACK, true);
    }

    // For creatures with an off-hand weapon only, calc per-round chance out of effectiveSkill 375.
    // Also, connecting off-hand swing can double attack once the creature's skil reaches 150 (level 30+)
    if (victim->IsAlive() == true && IsCreatureDualWielding(creature->GetMap(), attackerGUID) == true)
    {
        if (effectiveSkill > urand(0, 374))
        {
            EverQuestCreatureOffHandRoundGuard offHandRoundGuard;
            if (victim->IsAlive() == true)
                creature->AttackerStateUpdate(victim, BASE_ATTACK, true);

            if (victim->IsAlive() == true && weaponSkill >= 150 && effectiveSkill > urand(0, 499))
                creature->AttackerStateUpdate(victim, BASE_ATTACK, true);
        }
    }

    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto guardMapIt = CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.find(mapInstanceKey);
        if (guardMapIt != CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.end())
        {
            guardMapIt->second.erase(attackerGUID);
            if (guardMapIt->second.empty())
                CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.erase(guardMapIt);
        }
    }
}

void EverQuestMod::StoreCreatureRangedAttackState(Creature* creature, float minRange, float maxRange, int32 damageModPct)
{
    EverQuestCreatureRangedAttackState* state = creature->CustomData.GetDefault<EverQuestCreatureRangedAttackState>(EQ_CREATURE_CUSTOMDATA_RANGEDATTACK);
    state->MinRange = minRange;
    state->MaxRange = maxRange;
    state->DamageModPct = damageModPct;
    state->SwingTimerRemainingMS = 0; // Ready to fire as soon as a valid target is in range
}

void EverQuestMod::RemoveCreatureRangedAttackState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_RANGEDATTACK);
}

// Logic reference was TAKP's NPC::RangedAttack. Creature will always try to get in melee range, but shoot while going towards them
void EverQuestMod::UpdateCreatureRangedAttack(Creature* creature, uint32 diff)
{
    if (creature == nullptr)
        return;
    if (ConfigCombatSkillsRangedAttackEnabled == false || ConfigSystemRangedAttackSpellID == 0)
        return;

    EverQuestCreatureRangedAttackState* state = creature->CustomData.Get<EverQuestCreatureRangedAttackState>(EQ_CREATURE_CUSTOMDATA_RANGEDATTACK);
    if (state == nullptr)
        return;

    // Use creature swing for timing. Probably right.
    if (state->SwingTimerRemainingMS > diff)
    {
        state->SwingTimerRemainingMS -= diff;
        return;
    }
    state->SwingTimerRemainingMS = 0;

    // Don't shoot if crowd controlled or casting
    if (creature->IsAlive() == false || creature->IsInCombat() == false)
        return;
    if (creature->HasUnitState(UNIT_STATE_CASTING) || creature->IsNonMeleeSpellCast(false))
        return;
    if (creature->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_FLEEING | UNIT_STATE_CONFUSED))
        return;

    Unit* victim = creature->GetVictim();
    if (victim == nullptr || victim->IsAlive() == false)
        return;
    if (creature->IsValidAttackTarget(victim) == false)
        return;

    // Only shoot a target that is out of melee reach but inside the ranged band, with line of sight
    if (creature->IsWithinMeleeRange(victim) == true)
        return;
    float minRange = state->MinRange > 0.0f ? state->MinRange : ConfigCombatSkillsRangedAttackDefaultMinRange * EverQuest->ConfigWorldScale;
    float maxRange = state->MaxRange > 0.0f ? state->MaxRange : ConfigCombatSkillsRangedAttackDefaultMaxRange * EverQuest->ConfigWorldScale;
    float distance = creature->GetExactDist2d(victim);
    if (distance < minRange || distance > maxRange)
        return;
    if (creature->IsWithinLOSInMap(victim) == false)
        return;

    // Damage from the creature's own (melee) weapon output, scaled by the archery multiplier and the special ability modifier
    int32 damage = (int32)creature->CalculateDamage(BASE_ATTACK, false, true);
    damage = (int32)(damage * ConfigCombatSkillsRangedAttackDamageMultiplier);
    damage += damage * state->DamageModPct / 100;
    if (damage < 1)
        damage = 1;

    creature->CastCustomSpell(ConfigSystemRangedAttackSpellID, SPELLVALUE_BASE_POINT0, damage, victim, false);

    // Avoid machine gun type events. The cast above can despawn creatures (and erase state) through scripted
    // side effects, so look the state up fresh instead of writing through the earlier pointer
    uint32 swingTime = creature->GetAttackTime(BASE_ATTACK);
    if (swingTime < 1000)
        swingTime = 1000;
    EverQuestCreatureRangedAttackState* stateAfterCast = creature->CustomData.Get<EverQuestCreatureRangedAttackState>(EQ_CREATURE_CUSTOMDATA_RANGEDATTACK);
    if (stateAfterCast != nullptr)
        stateAfterCast->SwingTimerRemainingMS = swingTime;
}

void EverQuestMod::SetupCreatureSummon(Creature* creature)
{
    if (HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
        return;
    const EverQuestCreature& eqCreature = GetCreatureDataForCreatureTemplateID(creature->GetEntry());

    // Only raid bosses and raid mini bosses summon (for now)
    if (eqCreature.DifficultyType != EQ_CREATURE_DIFFICULTY_RAIDBOSS && eqCreature.DifficultyType != EQ_CREATURE_DIFFICULTY_RAIDMINIBOSS)
        return;

    // Reset runtime fields in case this creature object was recycled
    EverQuestCreatureSummonState* state = creature->CustomData.GetDefault<EverQuestCreatureSummonState>(EQ_CREATURE_CUSTOMDATA_SUMMON);
    state->CooldownRemainingMS = 0;
}

void EverQuestMod::RemoveCreatureSummonState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_SUMMON);
}

// Reference was TAKP's Mob::CheckHateSummon and Mob::HateSummon
void EverQuestMod::UpdateCreatureSummon(Creature* creature, uint32 diff)
{
    if (creature == nullptr)
        return;
    if (ConfigCombatSkillsRaidBossSummonEnabled == false)
        return;

    EverQuestCreatureSummonState* state = creature->CustomData.Get<EverQuestCreatureSummonState>(EQ_CREATURE_CUSTOMDATA_SUMMON);
    if (state == nullptr)
        return;

    // Tick down the reuse timer
    if (state->CooldownRemainingMS > 0)
    {
        if (state->CooldownRemainingMS > diff)
        {
            state->CooldownRemainingMS -= diff;
            return;
        }
        state->CooldownRemainingMS = 0;
    }

    if (creature->IsAlive() == false || creature->IsInCombat() == false)
        return;

    // A charmed or player-controlled boss should never summon its target
    if (creature->IsCharmed() == true || creature->IsControlledByPlayer() == true)
        return;

    // Boss has to have taken damage
    if (creature->GetHealthPct() > (float)ConfigCombatSkillsRaidBossSummonMaxHealthPct)
        return;

    Unit* victim = creature->GetVictim();
    if (victim == nullptr || victim->IsAlive() == false)
        return;
    if (creature->IsValidAttackTarget(victim) == false)
        return;

    // Summoning only happens once the target has gotten out of melee reach
    if (creature->IsWithinMeleeRange(victim) == true)
        return;

    // Put the target right in front of the boss
    float destX = 0.0f;
    float destY = 0.0f;
    float destZ = 0.0f;
    creature->GetClosePoint(destX, destY, destZ, victim->GetCombatReach(), 0.0f, 0.0f, victim, true);

    creature->Say("You will not evade me, " + victim->GetName() + "!", LANG_UNIVERSAL, victim);
    victim->NearTeleportTo(destX, destY, destZ, victim->GetOrientation());

    // The teleport can despawn creatures (and erase state) through scripted side effects, so look the state up fresh instead of writing through the earlier pointer
    EverQuestCreatureSummonState* stateAfterSummon = creature->CustomData.Get<EverQuestCreatureSummonState>(EQ_CREATURE_CUSTOMDATA_SUMMON);
    if (stateAfterSummon != nullptr)
        stateAfterSummon->CooldownRemainingMS = ConfigCombatSkillsRaidBossSummonCooldownInMS;
}

void EverQuestMod::SetupCreatureCombatAbilities(Creature* creature)
{
    if (HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
        return;
    const EverQuestCreature& eqCreature = GetCreatureDataForCreatureTemplateID(creature->GetEntry());
    bool enrageEnabled = eqCreature.EnrageEnabled == true && ConfigCombatSkillsEnrageEnabled == true;
    bool flurryEnabled = eqCreature.FlurryEnabled == true && ConfigCombatSkillsFlurryEnabled == true;
    bool rampageEnabled = eqCreature.RampageEnabled == true && ConfigCombatSkillsRampageEnabled == true;
    bool wildRampageEnabled = eqCreature.WildRampageEnabled == true && ConfigCombatSkillsWildRampageEnabled == true;
    if (enrageEnabled == false && flurryEnabled == false && rampageEnabled == false && wildRampageEnabled == false)
        return;

    // Reset runtime fields in case this creature object was recycled
    EverQuestCreatureCombatAbilityState* state = creature->CustomData.GetDefault<EverQuestCreatureCombatAbilityState>(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
    state->EnrageEnabled = enrageEnabled;
    state->EnrageHPPct = eqCreature.EnrageHPPct;
    state->EnrageDurationInMS = eqCreature.EnrageDurationInMS;
    state->EnrageCooldownInMS = eqCreature.EnrageCooldownInMS;
    state->FlurryEnabled = flurryEnabled;
    state->FlurryChancePct = eqCreature.FlurryChancePct;
    state->RampageEnabled = rampageEnabled;
    state->RampageChancePct = eqCreature.RampageChancePct;
    state->RampageRange = (float)eqCreature.RampageRange;
    state->RampageDamagePct = eqCreature.RampageDamagePct;
    state->WildRampageEnabled = wildRampageEnabled;
    state->WildRampageChancePct = eqCreature.WildRampageChancePct;
    state->WildRampageMaxTargets = eqCreature.WildRampageMaxTargets;
    state->WildRampageDamagePct = eqCreature.WildRampageDamagePct;
    state->AttackRoundTimeInMS = eqCreature.AttackRoundTimeInMS;
    state->IsEnraged = false;
    state->EnrageDurationRemainingMS = 0;
    state->EnrageCooldownRemainingMS = 0;
    state->SpecialAttackTimerRemainingMS = 0;
    state->ActiveSwingDamageModPct = 100;
}

void EverQuestMod::RemoveCreatureCombatAbilityState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
}

void EverQuestMod::UpdateCreatureCombatAbilities(Creature* creature, uint32 diff)
{
    if (creature == nullptr)
        return;
    EverQuestCreatureCombatAbilityState* state = creature->CustomData.Get<EverQuestCreatureCombatAbilityState>(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
    if (state == nullptr)
        return;
    UpdateCreatureEnrage(creature, state, diff);
    UpdateCreatureSpecialAttacks(creature, state, diff);
}

// This was written referencing TAKP's Mob::CheckEnrage, Mob::StartEnrage, Mob:ProcessEnrage
void EverQuestMod::UpdateCreatureEnrage(Creature* creature, EverQuestCreatureCombatAbilityState* state, uint32 diff)
{
    if (state->EnrageEnabled == false)
        return;

    // Wind down an active enrage, and start the reuse cooldown when it ends
    if (state->IsEnraged == true)
    {
        if (state->EnrageDurationRemainingMS > diff)
        {
            state->EnrageDurationRemainingMS -= diff;
            return;
        }
        state->IsEnraged = false;
        state->EnrageDurationRemainingMS = 0;
        state->EnrageCooldownRemainingMS = state->EnrageCooldownInMS > 0 ? state->EnrageCooldownInMS : ConfigCombatSkillsEnrageDefaultCooldownInMS;
        if (creature->IsAlive() == true)
            creature->TextEmote(creature->GetName() + " is no longer enraged.", nullptr, true);
        return;
    }

    // Tick down the reuse cooldown
    if (state->EnrageCooldownRemainingMS > 0)
    {
        if (state->EnrageCooldownRemainingMS > diff)
        {
            state->EnrageCooldownRemainingMS -= diff;
            return;
        }
        state->EnrageCooldownRemainingMS = 0;
    }

    // Start an enrage when low enough on health.
    // Note: TAKP also blocks starting one while feared and not rooted
    if (creature->IsAlive() == false || creature->IsInCombat() == false)
        return;
    if (creature->HasUnitState(UNIT_STATE_FLEEING) == true && creature->HasUnitState(UNIT_STATE_ROOT) == false)
        return;
    uint32 hpPctTrigger = state->EnrageHPPct > 0 ? state->EnrageHPPct : ConfigCombatSkillsEnrageDefaultHPPct;
    if (creature->GetHealthPct() > (float)hpPctTrigger)
        return;
    state->IsEnraged = true;
    state->EnrageDurationRemainingMS = state->EnrageDurationInMS > 0 ? state->EnrageDurationInMS : ConfigCombatSkillsEnrageDefaultDurationInMS;
    creature->TextEmote(creature->GetName() + " has become ENRAGED.", nullptr, true);
}

// Written by referencing TAKP's Mod:AI_Process for special attacks
void EverQuestMod::UpdateCreatureSpecialAttacks(Creature* creature, EverQuestCreatureCombatAbilityState* state, uint32 diff)
{
    if (state->FlurryEnabled == false && state->RampageEnabled == false && state->WildRampageEnabled == false)
        return;

    // Roll at the creature's main-hand swing rate to mirror TAKP checking after each attack round
    if (state->SpecialAttackTimerRemainingMS > diff)
    {
        state->SpecialAttackTimerRemainingMS -= diff;
        return;
    }
    state->SpecialAttackTimerRemainingMS = 0;

    if (creature->IsAlive() == false || creature->IsInCombat() == false)
        return;
    if (creature->IsCharmed() == true)
        return;
    if (creature->HasUnitState(UNIT_STATE_CASTING) || creature->IsNonMeleeSpellCast(false))
        return;
    if (creature->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_FLEEING | UNIT_STATE_CONFUSED))
        return;
    Unit* victim = creature->GetVictim();
    if (victim == nullptr || victim->IsAlive() == false)
        return;
    if (creature->IsWithinMeleeRange(victim) == false)
        return;

    // Rebalanced WoW swing time is typically faster than EQ attack delay, so control for that
    uint32 swingTime = state->AttackRoundTimeInMS > 0 ? state->AttackRoundTimeInMS : creature->GetAttackTime(BASE_ATTACK);
    if (swingTime < 1000)
        swingTime = 1000;
    state->SpecialAttackTimerRemainingMS = swingTime;

    if (state->FlurryEnabled == true)
    {
        uint32 chance = state->FlurryChancePct > 0 ? state->FlurryChancePct : ConfigCombatSkillsFlurryDefaultChancePct;
        if (urand(0, 99) < chance)
        {
            DoCreatureFlurry(creature, victim);
            return;
        }
    }
    if (state->RampageEnabled == true)
    {
        uint32 chance = state->RampageChancePct > 0 ? state->RampageChancePct : ConfigCombatSkillsRampageDefaultChancePct;
        if (urand(0, 99) < chance)
        {
            float range = state->RampageRange > 0.0f ? state->RampageRange : ConfigCombatSkillsRampageDefaultRange * ConfigWorldScale;
            uint32 damagePct = state->RampageDamagePct > 0 ? state->RampageDamagePct : 100;
            DoCreatureRampage(creature, victim, range, damagePct);
            return;
        }
    }
    if (state->WildRampageEnabled == true)
    {
        uint32 chance = state->WildRampageChancePct > 0 ? state->WildRampageChancePct : ConfigCombatSkillsWildRampageDefaultChancePct;
        if (urand(0, 99) < chance)
        {
            uint32 maxTargets = state->WildRampageMaxTargets > 0 ? state->WildRampageMaxTargets : ConfigCombatSkillsWildRampageDefaultMaxTargets;
            uint32 damagePct = state->WildRampageDamagePct > 0 ? state->WildRampageDamagePct : 100;
            DoCreatureWildRampage(creature, victim, maxTargets, damagePct);
        }
    }
}

// Similar to TAKP's "DoMainHandRound" + "DoOffHandRound". Intentionally not adding an explicit off-hand swing here
// Set while a creature swings at everyone around it (wild rampage), so hooks reached from those swings can treat them as an area attack
static thread_local bool IsDoingCreatureAreaSwingRound = false;

class EverQuestCreatureAreaSwingRoundGuard
{
public:
    EverQuestCreatureAreaSwingRoundGuard() : PreviousValue(IsDoingCreatureAreaSwingRound) { IsDoingCreatureAreaSwingRound = true; }
    ~EverQuestCreatureAreaSwingRoundGuard() { IsDoingCreatureAreaSwingRound = PreviousValue; }
private:
    bool PreviousValue;
};

bool EverQuestMod::IsCreatureAreaSwingRoundInProgress()
{
    return IsDoingCreatureAreaSwingRound;
}

void EverQuestMod::DoCreatureCombatAbilitySwingRound(Creature* creature, Unit* target, uint32 damagePct)
{
    if (target == nullptr || target->IsAlive() == false)
        return;

    EverQuestCreatureCombatAbilityState* state = creature->CustomData.Get<EverQuestCreatureCombatAbilityState>(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
    if (state != nullptr)
        state->ActiveSwingDamageModPct = damagePct;

    creature->AttackerStateUpdate(target, BASE_ATTACK, true);

    // Make sure the custom data was not changed via scripting or whatever
    state = creature->CustomData.Get<EverQuestCreatureCombatAbilityState>(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
    if (state != nullptr)
        state->ActiveSwingDamageModPct = 100;
}

// Based on TAKP's Mob::Flurry of having one extra full attack round on the current target
void EverQuestMod::DoCreatureFlurry(Creature* creature, Unit* victim)
{
    creature->TextEmote(creature->GetName() + " executes a FLURRY of attacks on " + victim->GetName() + "!", victim);
    DoCreatureCombatAbilitySwingRound(creature, victim, 100);
}

// Based on TAKP's Mob::Rampage, but use the hate list instead of engage list
void EverQuestMod::DoCreatureRampage(Creature* creature, Unit* victim, float range, uint32 damagePct)
{
    // TAKP still emits the message even when nobody else ends up eligible to hit, so let's do that too
    creature->TextEmote(creature->GetName() + " goes on a RAMPAGE!", nullptr);

    // Take a snapshot of the hate list in case it changes mid execution
    vector<ObjectGuid> hatedUnitGUIDs;
    for (ThreatReference const* threatReference : creature->GetThreatMgr().GetSortedThreatList())
    {
        if (threatReference == nullptr || threatReference->IsAvailable() == false)
            continue;
        Unit* hatedUnit = threatReference->GetVictim();
        if (hatedUnit == nullptr)
            continue;
        hatedUnitGUIDs.push_back(hatedUnit->GetGUID());
    }

    for (ObjectGuid hatedUnitGUID : hatedUnitGUIDs)
    {
        if (victim != nullptr && hatedUnitGUID == victim->GetGUID())
            continue;
        Unit* rampageTarget = ObjectAccessor::GetUnit(*creature, hatedUnitGUID);
        if (rampageTarget == nullptr || rampageTarget->IsAlive() == false)
            continue;
        if (creature->GetExactDist(rampageTarget) > range)
            continue;

        // Regular rampage hits exactly one extra target
        DoCreatureCombatAbilitySwingRound(creature, rampageTarget, damagePct);
        return;
    }
}

// Based on TAKP's Mob::WildRampage + HateList::WildRampage.
void EverQuestMod::DoCreatureWildRampage(Creature* creature, Unit* victim, uint32 maxTargets, uint32 damagePct)
{
    creature->TextEmote(creature->GetName() + " goes on a WILD RAMPAGE!", nullptr);
    EverQuestCreatureAreaSwingRoundGuard areaSwingRoundGuard;

    // Take a snapshot of the hate list in case it changes mid execution
    vector<ObjectGuid> hatedUnitGUIDs;
    for (ThreatReference const* threatReference : creature->GetThreatMgr().GetSortedThreatList())
    {
        if (threatReference == nullptr || threatReference->IsAvailable() == false)
            continue;
        Unit* hatedUnit = threatReference->GetVictim();
        if (hatedUnit == nullptr)
            continue;
        hatedUnitGUIDs.push_back(hatedUnit->GetGUID());
    }

    bool includeCurrentVictim = (hatedUnitGUIDs.size() == 1);
    uint32 targetsHit = 0;
    for (ObjectGuid hatedUnitGUID : hatedUnitGUIDs)
    {
        if (targetsHit >= maxTargets)
            break;
        if (creature->IsAlive() == false)
            break;
        if (includeCurrentVictim == false && victim != nullptr && hatedUnitGUID == victim->GetGUID())
            continue;
        Unit* rampageTarget = ObjectAccessor::GetUnit(*creature, hatedUnitGUID);
        if (rampageTarget == nullptr || rampageTarget->IsAlive() == false)
            continue;
        if (creature->IsWithinMeleeRange(rampageTarget) == false)
            continue;
        DoCreatureCombatAbilitySwingRound(creature, rampageTarget, damagePct);
        targetsHit++;
    }
}

bool EverQuestMod::IsCreatureEnragedForRiposte(Unit const* unit, Unit const* attacker)
{
    if (unit == nullptr || attacker == nullptr)
        return false;
    if (unit->IsCreature() == false)
        return false;
    const EverQuestCreatureCombatAbilityState* state = unit->CustomData.Get<EverQuestCreatureCombatAbilityState>(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
    if (state == nullptr || state->IsEnraged == false)
        return false;
    if (unit->IsAlive() == false)
        return false;
    if (unit->ToCreature()->HasFlagsExtra(CREATURE_FLAG_EXTRA_NO_PARRY))
        return false;
    if (unit->HasInArc(M_PI, attacker) == false)
        return false;
    if (unit->IsNonMeleeSpellCast(false, false, true) == true || unit->HasUnitState(UNIT_STATE_CONTROLLED))
        return false;
    return true;
}

void EverQuestMod::TryDoCreatureEnrageRiposteCounter(Unit* victim, Unit* attacker)
{
    if (IsCreatureEnragedForRiposte(victim, attacker) == false)
        return;

    Creature* enragedCreature = victim->ToCreature();
    ObjectGuid enragedCreatureGUID = enragedCreature->GetGUID();
    uint64 mapInstanceKey = GetMapInstanceKey(enragedCreature->GetMap());
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey[mapInstanceKey].count(enragedCreatureGUID) > 0)
            return;
        CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey[mapInstanceKey].insert(enragedCreatureGUID);
    }

    enragedCreature->AttackerStateUpdate(attacker, BASE_ATTACK, true);

    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto guardMapIt = CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.find(mapInstanceKey);
        if (guardMapIt != CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.end())
        {
            guardMapIt->second.erase(enragedCreatureGUID);
            if (guardMapIt->second.empty())
                CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey.erase(guardMapIt);
        }
    }
}

// An on next swing ability an enraged creature riposted, held until the ability has finished so the counter swing lands after it rather than while the ability
// is still picking its targets.  A swing and the ability it carries run start to finish on one thread
struct EverQuestPendingEnrageRiposte
{
    Spell const* RipostedSpell = nullptr;
    uint32 SpellID = 0;
    ObjectGuid CasterGUID;
    ObjectGuid CreatureGUID;
};
static thread_local EverQuestPendingEnrageRiposte PendingEnrageRiposte;

bool EverQuestMod::IsSpellRipostedByCreatureEnrage(Spell* spell, Unit* target, SpellMissInfo missCondition)
{
    // An on next swing ability (Heroic Strike, Maul, Cleave, Raptor Strike) takes the place of a swing, so an enraged creature ripostes it the same as one.  Only
    // the target it was aimed at does, not the extra targets of Cleave or a glyphed Maul.  A result that is not about the swing landing (immune, evade, resist,
    // reflect) stands
    if (spell == nullptr || target == nullptr)
        return false;

    // A fresh result for the target this spell was aimed at replaces any riposte left by an earlier spell that had the same address (one that failed after
    // picking its targets and was freed)
    if (PendingEnrageRiposte.RipostedSpell == spell && target == spell->m_targets.GetUnitTarget())
        PendingEnrageRiposte = EverQuestPendingEnrageRiposte();

    if (spell->IsNextMeleeSwingSpell() == false)
        return false;
    if (missCondition != SPELL_MISS_NONE && missCondition != SPELL_MISS_MISS && missCondition != SPELL_MISS_DODGE && missCondition != SPELL_MISS_PARRY
        && missCondition != SPELL_MISS_BLOCK)
        return false;
    Unit* caster = spell->GetCaster() != nullptr ? spell->GetCaster()->ToUnit() : nullptr;
    if (caster == nullptr || target != spell->m_targets.GetUnitTarget())
        return false;
    // Only the ability that was waiting on the swing, not one cast outright with the same attribute (a triggered or scripted cast)
    if (caster->GetCurrentSpell(CURRENT_MELEE_SPELL) != spell)
        return false;
    if (IsCreatureEnragedForRiposte(target, caster) == false)
        return false;
    if (MWMetaMelee::IsCarefulAbility(caster, spell->GetSpellInfo()) == true) // T1314, Meta 68 Careful Strikes: it can't be avoided
        return false;

    PendingEnrageRiposte.RipostedSpell = spell;
    PendingEnrageRiposte.SpellID = spell->GetSpellInfo()->Id;
    PendingEnrageRiposte.CasterGUID = caster->GetGUID();
    PendingEnrageRiposte.CreatureGUID = target->GetGUID();
    return true;
}

void EverQuestMod::HandleCreatureEnrageRiposteOnSpellCast(Spell* spell, Unit* caster)
{
    // Spells the ability sets off finish first, so a different spell leaves the riposte waiting.  One left behind by an ability that failed after picking its
    // targets is replaced by the next riposte
    if (PendingEnrageRiposte.RipostedSpell == nullptr || PendingEnrageRiposte.RipostedSpell != spell || caster == nullptr)
        return;
    if (PendingEnrageRiposte.SpellID != spell->GetSpellInfo()->Id || PendingEnrageRiposte.CasterGUID != caster->GetGUID())
        return;
    ObjectGuid creatureGUID = PendingEnrageRiposte.CreatureGUID;
    PendingEnrageRiposte = EverQuestPendingEnrageRiposte();

    // Only a cast that really holds the parry against that creature, never a later spell that took over the freed address of a failed one without
    // reaching its target
    bool isParriedTarget = false;
    for (TargetInfo const& targetInfo : *spell->GetUniqueTargetInfo())
    {
        if (targetInfo.targetGUID == creatureGUID && targetInfo.missCondition == SPELL_MISS_PARRY)
        {
            isParriedTarget = true;
            break;
        }
    }
    if (isParriedTarget == false)
        return;

    Unit* enragedCreature = ObjectAccessor::GetUnit(*caster, creatureGUID);
    if (enragedCreature == nullptr)
        return;
    TryDoCreatureEnrageRiposteCounter(enragedCreature, caster);
}

void EverQuestMod::ApplyCreatureCombatAbilityDamageMod(Unit* attacker, uint32& damage)
{
    if (attacker == nullptr || attacker->IsCreature() == false || damage == 0)
        return;
    EverQuestCreatureCombatAbilityState* state = attacker->CustomData.Get<EverQuestCreatureCombatAbilityState>(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
    if (state == nullptr || state->ActiveSwingDamageModPct == 100)
        return;
    damage = damage * state->ActiveSwingDamageModPct / 100;
}

float EverQuestMod::GetCreatureSpellDamageMultiplier(Unit const* attacker, SpellInfo const* spellInfo)
{
    if (attacker == nullptr || attacker->IsCreature() == false || attacker->IsCharmedOwnedByPlayerOrPlayer() == true)
        return 1.0f;
    unordered_map<uint32, EverQuestCreature>::const_iterator creatureIterator = CreaturesByTemplateID.find(attacker->GetEntry());
    if (creatureIterator == CreaturesByTemplateID.end())
        return 1.0f;
    if (creatureIterator->second.SpellDamageMultiplier < 0.0f)
        return 0.0f;
    float spellDamageMultiplier = creatureIterator->second.SpellDamageMultiplier;

    // The converter's copy of the spell for this creature already has its multiplier in the amounts, so only the open world boss part is left
    if (spellInfo != nullptr)
    {
        unordered_map<uint32, EverQuestSpell>::const_iterator spellDataItr = SpellDataBySpellID.find(spellInfo->Id);
        if (spellDataItr != SpellDataBySpellID.end() && spellDataItr->second.IsCreatureDamageBaked == true)
            spellDamageMultiplier = 1.0f;
    }
    if (IsEQWorldBossTierCreature(attacker) == true)
        spellDamageMultiplier *= ConfigCreatureWorldBossDamageMultiplier;
    return spellDamageMultiplier;
}

bool EverQuestMod::IsEQWorldBossTierCreature(Unit const* unit)
{
    if (unit == nullptr || unit->IsCreature() == false)
        return false;
    Map* map = unit->FindMap();
    if (map == nullptr || map->Instanceable() == true)
        return false;
    unordered_map<uint32, EverQuestCreature>::const_iterator creatureIterator = CreaturesByTemplateID.find(unit->GetEntry());
    if (creatureIterator == CreaturesByTemplateID.end())
        return false;
    return creatureIterator->second.DifficultyType == EQ_CREATURE_DIFFICULTY_RAIDBOSS || creatureIterator->second.DifficultyType == EQ_CREATURE_DIFFICULTY_RAIDMINIBOSS;
}

void EverQuestMod::ApplyWorldBossHealthMultiplier(Creature* creature)
{
    if (ConfigCreatureWorldBossHealthMultiplier == 1.0f)
        return;
    if (IsEQWorldBossTierCreature(creature) == false)
        return;
    double scaledHealth = double(creature->GetCreateHealth()) * double(ConfigCreatureWorldBossHealthMultiplier);
    uint32 health = uint32(std::clamp(scaledHealth, 1.0, 2000000000.0));
    creature->SetCreateHealth(health);
    creature->SetStatFlatModifier(UNIT_MOD_HEALTH, BASE_VALUE, float(health));
    creature->SetMaxHealth(health);
    creature->SetHealth(health);
    creature->ResetPlayerDamageReq();
}

void EverQuestMod::ApplyWorldBossMeleeDamageMultiplier(Unit* attacker, uint32& damage)
{
    if (damage == 0 || ConfigCreatureWorldBossDamageMultiplier == 1.0f)
        return;
    if (attacker == nullptr || attacker->IsCharmedOwnedByPlayerOrPlayer() == true)
        return;
    if (IsEQWorldBossTierCreature(attacker) == false)
        return;
    double scaledDamage = double(damage) * double(ConfigCreatureWorldBossDamageMultiplier);
    damage = uint32(std::clamp(std::round(scaledDamage), 0.0, 2000000000.0));
}

uint32 EverQuestMod::GetWorldBossLootRollPassCount(Creature* creature)
{
    if (ConfigCreatureWorldBossLootMultiplier <= 1)
        return 1;
    if (IsEQWorldBossTierCreature(creature) == false)
        return 1;
    return ConfigCreatureWorldBossLootMultiplier;
}

void EverQuestMod::QueueWorldBossKillAnnouncement(Creature* deadCreature, Unit* killer)
{
    if (ConfigCreatureWorldBossKillAnnouncementEnabled == false)
        return;
    // Only the full raid bosses are announced, not the raid mini bosses
    if (IsEQWorldBossTierCreature(deadCreature) == false)
        return;
    if (CreaturesByTemplateID.at(deadCreature->GetEntry()).DifficultyType != EQ_CREATURE_DIFFICULTY_RAIDBOSS)
        return;
    // Pets, totems and charmed creatures credit the player controlling them, and a boss killed by nothing a player controls is not announced
    if (killer == nullptr)
        return;
    Player* killerPlayer = killer->GetCharmerOrOwnerPlayerOrPlayerItself();
    if (killerPlayer == nullptr)
        return;

    // This runs on a map thread, so only copy the names off here.  Sending to every session and looking up the guild happen on the world thread
    EverQuestPendingWorldBossKillAnnouncement announcement;
    announcement.CreatureName = deadCreature->GetName();
    announcement.KillerPlayerName = killerPlayer->GetName();
    announcement.KillerGuildID = killerPlayer->GetGuildId();
    std::lock_guard<std::mutex> lock(PendingWorldBossKillAnnouncementsMutex);
    PendingWorldBossKillAnnouncements.push_back(announcement);
}

void EverQuestMod::ProcessPendingWorldBossKillAnnouncements()
{
    vector<EverQuestPendingWorldBossKillAnnouncement> announcementsToSend;
    {
        std::lock_guard<std::mutex> lock(PendingWorldBossKillAnnouncementsMutex);
        if (PendingWorldBossKillAnnouncements.empty() == true)
            return;
        announcementsToSend.swap(PendingWorldBossKillAnnouncements);
    }

    for (const EverQuestPendingWorldBossKillAnnouncement& announcement : announcementsToSend)
    {
        std::string guildName;
        if (announcement.KillerGuildID != 0)
            guildName = sGuildMgr->GetGuildNameById(announcement.KillerGuildID);
        std::string message;
        if (guildName.empty() == true)
            message = Acore::StringFormat("{} received a killing blow by player {}", announcement.CreatureName, announcement.KillerPlayerName);
        else
            message = Acore::StringFormat("{} has been slain by guild {}", announcement.CreatureName, guildName);
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_UNIVERSAL, nullptr, nullptr, message);
        sWorldSessionMgr->SendGlobalMessage(&data);
    }
}
