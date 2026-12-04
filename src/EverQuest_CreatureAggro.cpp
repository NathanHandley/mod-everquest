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

// Creature aggro: unsticking, leashes, social aggro and its scaling, lull and harmony, the height limit on aggro, retaliation, the last aggro position, bash and kick stuns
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

void EverQuestMod::RemoveCreatureUnstickState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_UNSTICK);
}

void EverQuestMod::CalculateUnstickTeleportPosition(Creature* creature, Unit* victim, float& xOut, float& yOut, float& zOut)
{
    float creatureX = creature->GetPositionX();
    float creatureY = creature->GetPositionY();
    float creatureZ = creature->GetPositionZ();
    float victimX = victim->GetPositionX();
    float victimY = victim->GetPositionY();
    float victimZ = victim->GetPositionZ();

    // Fall back to the victim's exact position if no stepped candidate qualifies
    xOut = victimX;
    yOut = victimY;
    zOut = victimZ;

    float stepFraction = (float)ConfigEvadeUnstickStepPercent / 100.0f;
    if (stepFraction >= 1.0f)
        return;

    // Lift floor probes slightly so a spot exactly at floor level isn't borderline-rejected
    float floorTestZLift = 0.5f;

    // A floor must be within this distance below a probe to count as floor at that spot
    float floorSearchDistance = 10.0f;

    bool victimIsAbove = victimZ > (creatureZ + floorTestZLift);
    for (float fraction = stepFraction; fraction < 0.999f; fraction += stepFraction)
    {
        float candidateX = creatureX + ((victimX - creatureX) * fraction);
        float candidateY = creatureY + ((victimY - creatureY) * fraction);
        float candidateZ = creatureZ + ((victimZ - creatureZ) * fraction);

        // Level or downward teleports skip floor validation, so the first step is always taken
        if (victimIsAbove == false)
        {
            xOut = candidateX;
            yOut = candidateY;
            zOut = candidateZ;
            return;
        }

        // Prefer a floor at the candidate's own height, otherwise accept one at the player's height
        float floorZ = creature->GetMapHeight(candidateX, candidateY, candidateZ + floorTestZLift, true, floorSearchDistance);
        if (floorZ > INVALID_HEIGHT)
        {
            xOut = candidateX;
            yOut = candidateY;
            zOut = floorZ;
            return;
        }
        floorZ = creature->GetMapHeight(candidateX, candidateY, victimZ + floorTestZLift, true, floorSearchDistance);
        if (floorZ > INVALID_HEIGHT)
        {
            xOut = candidateX;
            yOut = candidateY;
            zOut = floorZ;
            return;
        }
    }
}

// Added this unstuck logic due to pathing errors in converted EQ content
void EverQuestMod::UpdateCreatureUnstick(Creature* creature, uint32 diff)
{
    if (creature == nullptr)
        return;
    if (ConfigEvadeEnabled == false)
        return;

    // Only do this special unstuck for EQ zones
    uint32 mapID = creature->GetMap()->GetId();
    if (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax)
        return;

    // Only for living in-combat creatures should we do anything
    bool eligible = creature->IsAlive() == true && creature->IsInCombat() == true &&
        creature->IsPet() == false && creature->IsControlledByPlayer() == false;
    Unit* victim = creature->GetVictim();
    if (victim == nullptr || victim->IsAlive() == false)
        eligible = false;

    if (eligible == false)
    {
        EverQuestCreatureUnstickState* existingState = creature->CustomData.Get<EverQuestCreatureUnstickState>(EQ_CREATURE_CUSTOMDATA_UNSTICK);
        if (existingState != nullptr)
        {
            bool wasSettling = existingState->SettleRemainingMS > 0;
            creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_UNSTICK);
            if (wasSettling == true)
                creature->ClearUnitState(UNIT_STATE_NO_COMBAT_MOVEMENT);
        }
        return;
    }

    // This forces creatures to continue chasing if they are doing so legitimately
    creature->UpdateLeashExtensionTime();

    EverQuestCreatureUnstickState* state = creature->CustomData.GetDefault<EverQuestCreatureUnstickState>(EQ_CREATURE_CUSTOMDATA_UNSTICK);
    // Take over 'cannot reach' to avoid early evades
    if (creature->CanNotReachTarget() == true)
        creature->SetCannotReachTarget();

    // Settle window after a teleport.  Stop chasing and delay next swing, but do allow spellcast
    if (state->SettleRemainingMS > 0)
    {
        if (state->SettleRemainingMS > diff)
            state->SettleRemainingMS -= diff;
        else
            state->SettleRemainingMS = 0;

        creature->AddUnitState(UNIT_STATE_NO_COMBAT_MOVEMENT);
        creature->StopMoving();
        creature->setAttackTimer(BASE_ATTACK, (int32)state->SettleRemainingMS);
        creature->setAttackTimer(OFF_ATTACK, (int32)state->SettleRemainingMS);

        if (state->SettleRemainingMS == 0)
        {
            creature->ClearUnitState(UNIT_STATE_NO_COMBAT_MOVEMENT);
            state->HasAnchor = false;
            state->StuckTimerMS = 0;
        }
        return;
    }

    // Clear if target is reached
    if (creature->IsWithinMeleeRange(victim) == true)
    {
        state->StuckTimerMS = 0;
        state->HasAnchor = false;
        return;
    }

    // If a creature is casting or movement-impaired, then it's not really stuck
    bool casting = creature->HasUnitState(UNIT_STATE_CASTING) || creature->IsNonMeleeSpellCast(false) ||
        creature->IsMovementPreventedByCasting();
    bool impaired = creature->HasUnitState(UNIT_STATE_ROOT | UNIT_STATE_STUNNED | UNIT_STATE_CONFUSED |
        UNIT_STATE_FLEEING | UNIT_STATE_DISTRACTED) || creature->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED);
    if (casting == true || impaired == true)
    {
        state->StuckTimerMS = 0;
        state->HasAnchor = false;
        return;
    }

    // Genuinely stuck creatures don't actually move
    float currentX = creature->GetPositionX();
    float currentY = creature->GetPositionY();
    if (state->HasAnchor == false ||
        creature->GetExactDist2d(state->AnchorX, state->AnchorY) > ConfigEvadeUnstickMoveThreshold)
    {
        state->StuckTimerMS = 0;
        state->AnchorX = currentX;
        state->AnchorY = currentY;
        state->HasAnchor = true;
        return;
    }

    // If we got here, it's actually stuck
    state->StuckTimerMS += diff;
    uint32 stallThresholdMS = (uint32)(ConfigEvadeUnstickStallSeconds * 1000.0f);
    if (state->StuckTimerMS >= stallThresholdMS && state->TeleportAttemptsUsed < ConfigEvadeUnstickMaxAttempts)
    {
        // Teleport partway towards the player and pause action in an attempt to unstick
        float teleportX;
        float teleportY;
        float teleportZ;
        CalculateUnstickTeleportPosition(creature, victim, teleportX, teleportY, teleportZ);
        creature->NearTeleportTo(teleportX, teleportY, teleportZ, creature->GetAngle(victim));
        state->TeleportAttemptsUsed += 1;
        state->StuckTimerMS = 0;
        state->HasAnchor = false;
        state->SettleRemainingMS = (uint32)(ConfigEvadeUnstickSettleSeconds * 1000.0f);
        creature->AddUnitState(UNIT_STATE_NO_COMBAT_MOVEMENT);
        creature->StopMoving();
        creature->setAttackTimer(BASE_ATTACK, (int32)state->SettleRemainingMS);
        creature->setAttackTimer(OFF_ATTACK, (int32)state->SettleRemainingMS);
        return;
    }

    // Just go into evade if all teleport attempts are exausted
    uint32 evadeThresholdMS = (uint32)(ConfigEvadeUnreachableSeconds * 1000.0f);
    if (state->StuckTimerMS >= evadeThresholdMS)
    {
        if (creature->AI() != nullptr)
            creature->AI()->EnterEvadeMode(CreatureAI::EVADE_REASON_NO_PATH);
        RemoveCreatureUnstickState(creature);
    }
}

// This is a re-implementation of AzerothCore's CreatureLeashRadius since worldselver has to have "CreatureLeashRadius = 0" in order for bosses not to tether back too quickly in EQ zones
void EverQuestMod::UpdateNonEQCreatureLeash(Creature* creature)
{
    if (creature == nullptr)
        return;
    if (ConfigEvadeNonEQMapLeashRadius <= 0.0f)
        return;

    uint32 mapID = creature->GetMap()->GetId();
    if (mapID >= ConfigSystemMapDBCIDMin && mapID <= ConfigSystemMapDBCIDMax)
        return;

    // Core skips all leash logic on instanced maps
    if (creature->GetMap()->IsDungeon() == true)
        return;

    if (creature->IsAlive() == false || creature->IsInCombat() == false || creature->IsInEvadeMode() == true)
        return;
    if (creature->AI() == nullptr || creature->GetVictim() == nullptr)
        return;

    // Owned/charmed units take the owner-distance branch in the core
    if (creature->GetCharmerOrOwnerGUID().IsEmpty() == false)
        return;

    if (creature->isWorldBoss() == false)
    {
        if (creature->GetLastLeashExtensionTime() + creature->GetLeashTimer() > GameTime::GetGameTime().count())
            return;
        if (creature->HasTauntAura() == true)
            return;
    }

    float x, y, z;
    x = y = z = 0.0f;
    bool insideLeashRadius = false;
    MovementGenerator* idleSlot = creature->GetMotionMaster()->GetMotionSlot(MOTION_SLOT_IDLE);
    if (idleSlot != nullptr && idleSlot->GetResetPosition(x, y, z))
        insideLeashRadius = creature->IsInDist2d(x, y, ConfigEvadeNonEQMapLeashRadius);
    else
        insideLeashRadius = creature->IsInDist2d(&creature->GetHomePosition(), ConfigEvadeNonEQMapLeashRadius);

    if (insideLeashRadius == false)
        creature->AI()->EnterEvadeMode(CreatureAI::EVADE_REASON_BOUNDARY);
}

bool EverQuestMod::TryGetCustomSocialAggroScale(Creature* creature, float& scaleOut)
{
    if (creature == nullptr)
        return false;
    if (HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
        return false;
    float scale = GetCreatureDataForCreatureTemplateID(creature->GetEntry()).AgroSocialDistanceMod;
    if (std::fabs(scale - 1.0f) <= 0.0001f) // Should probably use epsilon...
        return false;
    scaleOut = scale;
    return true;
}

bool EverQuestMod::IsSocialAggroOverrideNeededForCreature(Creature* creature, float& scaleOut, float& maxAgroZDistanceOut)
{
    scaleOut = 1.0f;
    maxAgroZDistanceOut = -1.0f;
    if (creature == nullptr)
        return false;

    bool hasCustomScale = TryGetCustomSocialAggroScale(creature, scaleOut);
    if (hasCustomScale == false)
        scaleOut = 1.0f;

    uint32 mapID = creature->GetMapId();
    if (mapID >= ConfigSystemMapDBCIDMin && mapID <= ConfigSystemMapDBCIDMax)
        maxAgroZDistanceOut = GetMaxAgroZDistanceForMap(mapID);

    return hasCustomScale == true || maxAgroZDistanceOut >= 0.0f;
}

// Kinda-sorta a mirror of Creature:CallAssistance, but need to override to make custom social behavior
void EverQuestMod::DoScaledSocialAggroSearch(Creature* caller, Unit* victim, float scale, float maxAgroZDistance)
{
    if (caller == nullptr || victim == nullptr)
        return;

    float radius = sWorld->getFloatConfig(CONFIG_CREATURE_FAMILY_ASSISTANCE_RADIUS) * scale;
    if (radius <= 0.0f)
        return;

    std::list<Creature*> assistList;
    Acore::AnyAssistCreatureInRangeCheck check(caller, victim, radius);
    Acore::CreatureListSearcher<Acore::AnyAssistCreatureInRangeCheck> searcher(caller, assistList, check);
    Cell::VisitObjects(caller, searcher, radius);
    std::vector<ObjectGuid> assistantGUIDs;
    assistantGUIDs.reserve(assistList.size());
    for (Creature* assistant : assistList)
    {
        if (assistant == nullptr)
            continue;
        if (IsBlockedByAgroZDistance(assistant, caller, maxAgroZDistance) == true)
            continue;

        if (IsBlockedByAgroZDistance(assistant, victim, maxAgroZDistance) == true)
            continue;
        if (IsCreatureAssistBlockedByHarmony(assistant, caller) == true)
            continue;
        assistantGUIDs.push_back(assistant->GetGUID());
    }

    for (ObjectGuid assistantGUID : assistantGUIDs)
    {
        Creature* assistant = ObjectAccessor::GetCreature(*caller, assistantGUID);
        if (assistant == nullptr || assistant->IsAlive() == false)
            continue;

        // Suppress immediate call, link leash timers
        assistant->SetNoCallAssistance(true);
        assistant->EngageWithTarget(victim);
        if (assistant->IsEngaged() == true)
            assistant->SetLastLeashExtensionTimePtr(caller->GetLastLeashExtensionTimePtr());
    }
}

void EverQuestMod::ApplyScaledCreatureSocialAggroOnEngage(Creature* creature, Unit* victim)
{
    // Only apply if a creature has a custom setting, or the zone restricts vertical agro
    float scale = 1.0f;
    float maxAgroZDistance = -1.0f;
    if (IsSocialAggroOverrideNeededForCreature(creature, scale, maxAgroZDistance) == false)
    {
        // While something is lulled, the calls this creature would leave to the core are answered by the mod instead, after the core's usual delay
        if (IsHarmonySocialAggroTakeoverNeeded(creature) == false)
            return;
        creature->SetNoCallAssistance(true);

        // With periodic calls turned off there is no later update to make the call from, so it's made now
        if (sWorld->getIntConfig(CONFIG_CREATURE_FAMILY_ASSISTANCE_PERIOD) == 0)
        {
            DoScaledSocialAggroSearch(creature, victim, scale, maxAgroZDistance);
            return;
        }
        EverQuestCreatureSocialAggroState* state = creature->CustomData.GetDefault<EverQuestCreatureSocialAggroState>(EQ_CREATURE_CUSTOMDATA_SOCIALAGGRO);
        state->IsHarmonyTakeover = true;
        state->RecallTimerMS = sWorld->getIntConfig(CONFIG_CREATURE_FAMILY_ASSISTANCE_DELAY);
        return;
    }

    creature->SetNoCallAssistance(true);
    DoScaledSocialAggroSearch(creature, victim, scale, maxAgroZDistance);
}

void EverQuestMod::RemoveCreatureSocialAggroState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_SOCIALAGGRO);
}

bool EverQuestMod::IsCreatureAssistBlockedByHarmony(Creature* assistant, Creature* caller)
{
    if (HarmonyAuraCreatureCount.load() == 0 || assistant == nullptr || caller == nullptr)
        return false;
    int32 smallestAssistRangeInHundredths = -1;
    Unit::AuraEffectList const& dummyAuraEffects = assistant->GetAuraEffectsByType(SPELL_AURA_DUMMY);
    for (AuraEffect const* dummyAuraEffect : dummyAuraEffects)
    {
        if (dummyAuraEffect == nullptr || dummyAuraEffect->GetMiscValue() != EQ_SPELLDUMMYTYPE_HARMONY)
            continue;
        if (IsSpellIDAnEQSpellID(dummyAuraEffect->GetId()) == false)
            continue;
        int32 assistRangeInHundredths = std::max<int32>(0, dummyAuraEffect->GetAmount());
        if (smallestAssistRangeInHundredths < 0 || assistRangeInHundredths < smallestAssistRangeInHundredths)
            smallestAssistRangeInHundredths = assistRangeInHundredths;
    }
    if (smallestAssistRangeInHundredths < 0)
        return false;

    // TAKP answers a call from as far as the larger of the aggro and assist radius, and a lull shrinks both (SE_ChangeFrenzyRad and SE_Harmony)
    int32 answerRangeInHundredths = smallestAssistRangeInHundredths;
    int32 smallestAggroRangeInHundredths = GetSmallestLullAggroRangeInHundredths(assistant, nullptr, nullptr);
    if (smallestAggroRangeInHundredths > answerRangeInHundredths)
        answerRangeInHundredths = smallestAggroRangeInHundredths;
    return caller->GetExactDist(assistant) * 100.0f > float(answerRangeInHundredths);
}

int32 EverQuestMod::GetSmallestLullAggroRangeInHundredths(Unit* unit, Aura const* excludedAura, AuraEffect const** smallestEffectOut)
{
    if (smallestEffectOut != nullptr)
        *smallestEffectOut = nullptr;
    if (unit == nullptr)
        return -1;
    int32 smallestAggroRangeInHundredths = -1;
    Unit::AuraEffectList const& detectRangeEffects = unit->GetAuraEffectsByType(SPELL_AURA_MOD_DETECT_RANGE);
    for (AuraEffect const* detectRangeEffect : detectRangeEffects)
    {
        if (detectRangeEffect == nullptr || detectRangeEffect->GetBase() == excludedAura || detectRangeEffect->GetBase()->IsRemoved() == true)
            continue;
        uint32 spellID = detectRangeEffect->GetId();
        if (IsSpellIDAnEQSpellID(spellID) == false || IsSpellAnEQSpell(spellID) == false)
            continue;
        int32 aggroRangeInHundredths = std::max<int32>(0, detectRangeEffect->GetMiscValue());
        if (smallestAggroRangeInHundredths < 0 || aggroRangeInHundredths < smallestAggroRangeInHundredths)
        {
            smallestAggroRangeInHundredths = aggroRangeInHundredths;
            if (smallestEffectOut != nullptr)
                *smallestEffectOut = detectRangeEffect;
        }
    }
    return smallestAggroRangeInHundredths;
}

int32 EverQuestMod::GetLullAggroRangeAuraAmount(Unit* unit, int32 lullAggroRangeInHundredths)
{
    Creature* creature = (unit != nullptr) ? unit->ToCreature() : nullptr;
    if (creature == nullptr || lullAggroRangeInHundredths < 0)
        return 0;
    float differenceInYards = float(lullAggroRangeInHundredths) / 100.0f - creature->GetDetectionRange() - EQ_LULL_CORE_AGGRO_LEVEL_TERM_MAX_IN_YARDS;
    if (differenceInYards >= 0.0f)
        return 0;
    return int32(std::floor(differenceInYards));
}

int32 EverQuestMod::GetLullAggroRangeAmountForNewEffect(Unit* unit, AuraEffect const* newLullEffect)
{
    if (unit == nullptr || newLullEffect == nullptr)
        return 0;
    uint32 spellID = newLullEffect->GetId();
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return 0;
    int32 newAggroRangeInHundredths = std::max<int32>(0, newLullEffect->GetMiscValue());
    AuraEffect const* otherSmallestEffect = nullptr;
    int32 otherSmallestInHundredths = GetSmallestLullAggroRangeInHundredths(unit, newLullEffect->GetBase(), &otherSmallestEffect);
    if (otherSmallestInHundredths >= 0 && otherSmallestInHundredths < newAggroRangeInHundredths)
        return 0;

    // A tie goes to whichever already holds the amount.  This also runs when a lull is refreshed (a recast or a bard song pulse), which doesn't
    // run the apply hook that would otherwise put the amounts right, so giving up the amount to a tied lull holding 0 would leave neither counting
    if (otherSmallestInHundredths == newAggroRangeInHundredths && otherSmallestEffect != nullptr && otherSmallestEffect->GetAmount() != 0)
        return 0;
    return GetLullAggroRangeAuraAmount(unit, newAggroRangeInHundredths);
}

void EverQuestMod::RefreshLullAggroRanges(Unit* unit, Aura const* excludedAura)
{
    if (unit == nullptr)
        return;
    AuraEffect const* smallestEffect = nullptr;
    int32 smallestAggroRangeInHundredths = GetSmallestLullAggroRangeInHundredths(unit, excludedAura, &smallestEffect);
    if (smallestAggroRangeInHundredths < 0)
        return;

    // Among tied smallest lulls, keep the amount on the one already holding it, so a refresh never has to move it (see GetLullAggroRangeAmountForNewEffect)
    Unit::AuraEffectList const& tiedCandidateEffects = unit->GetAuraEffectsByType(SPELL_AURA_MOD_DETECT_RANGE);
    for (AuraEffect const* tiedCandidateEffect : tiedCandidateEffects)
    {
        if (tiedCandidateEffect == nullptr || tiedCandidateEffect->GetBase() == excludedAura || tiedCandidateEffect->GetBase()->IsRemoved() == true)
            continue;
        uint32 spellID = tiedCandidateEffect->GetId();
        if (IsSpellIDAnEQSpellID(spellID) == false || IsSpellAnEQSpell(spellID) == false)
            continue;
        if (std::max<int32>(0, tiedCandidateEffect->GetMiscValue()) == smallestAggroRangeInHundredths && tiedCandidateEffect->GetAmount() != 0)
        {
            smallestEffect = tiedCandidateEffect;
            break;
        }
    }

    // Collect first, so no amount changes while the unit's aura list is being walked
    vector<AuraEffect*> lullEffects;
    Unit::AuraEffectList const& detectRangeEffects = unit->GetAuraEffectsByType(SPELL_AURA_MOD_DETECT_RANGE);
    for (AuraEffect* detectRangeEffect : detectRangeEffects)
    {
        if (detectRangeEffect == nullptr || detectRangeEffect->GetBase() == excludedAura || detectRangeEffect->GetBase()->IsRemoved() == true)
            continue;
        uint32 spellID = detectRangeEffect->GetId();
        if (IsSpellIDAnEQSpellID(spellID) == false || IsSpellAnEQSpell(spellID) == false)
            continue;
        lullEffects.push_back(detectRangeEffect);
    }
    for (AuraEffect* lullEffect : lullEffects)
    {
        int32 wantedAmount = (lullEffect == smallestEffect) ? GetLullAggroRangeAuraAmount(unit, smallestAggroRangeInHundredths) : 0;
        if (lullEffect->GetAmount() != wantedAmount)
            lullEffect->ChangeAmount(wantedAmount);
    }
}

bool EverQuestMod::IsHarmonySocialAggroTakeoverNeeded(Creature* creature)
{
    if (HarmonyAuraCreatureCount.load() == 0 || creature == nullptr)
        return false;
    if (creature->GetEntry() < ConfigSystemCreatureTemplateIDMin || creature->GetEntry() > ConfigSystemCreatureTemplateIDMax)
        return false;
    if (creature->IsPet() == true || creature->IsControlledByPlayer() == true || creature->IsCharmed() == true)
        return false;
    if (creature->HasFlagsExtra(CREATURE_FLAG_EXTRA_DONT_CALL_ASSISTANCE) == true)
        return false;

    // The same creatures the core leaves out of periodic calls (Creature::CanPeriodicallyCallForAssistance)
    if (creature->HasUnitState(UNIT_STATE_POSSESSED) == true || (creature->IsSummon() == true && creature->GetMap()->Instanceable() == true))
        return false;
    return true;
}

void EverQuestMod::MarkCreatureAgroZBlockOnEngage(Creature* creature, Unit* victim)
{
    if (creature == nullptr || victim == nullptr || creature == victim)
        return;

    uint32 mapID = creature->GetMapId();
    if (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax)
        return;

    // Must match the gate on UpdateCreatureAgroZBlock's caller, otherwise a pending block could be recorded and never consumed
    uint32 entryID = creature->GetEntry();
    if (entryID < ConfigSystemCreatureTemplateIDMin || entryID > ConfigSystemCreatureTemplateIDMax)
        return;

    float maxAgroZDistance = GetMaxAgroZDistanceForMap(mapID);
    if (maxAgroZDistance < 0.0f)
        return;

    // Player owned creatures keep stock engine behavior
    if (creature->IsPet() == true || creature->IsControlledByPlayer() == true || creature->IsCharmed() == true)
        return;
    if (IsBlockedByAgroZDistance(creature, victim, maxAgroZDistance) == false)
        return;

    // Only unprovoked agro is blocked.  Anything that is actually fighting this creature still gets a response, so the
    // rule can never leave a creature unkillable from above or below
    if (victim->GetVictim() == creature)
        return;
    if (creature->GetThreatMgr().GetThreat(victim) > 0.0f)
        return;

    EverQuestCreatureAgroZBlockState* state = creature->CustomData.GetDefault<EverQuestCreatureAgroZBlockState>(EQ_CREATURE_CUSTOMDATA_AGROZBLOCK);
    state->BlockedVictimGUID = victim->GetGUID();
    state->DropPending = true;
}

void EverQuestMod::UpdateCreatureAgroZBlock(Creature* creature, uint32 diff)
{
    if (creature == nullptr)
        return;

    // Only creatures that actually tripped the rule ever carry this state, so the normal path costs one lookup
    EverQuestCreatureAgroZBlockState* state = creature->CustomData.Get<EverQuestCreatureAgroZBlockState>(EQ_CREATURE_CUSTOMDATA_AGROZBLOCK);
    if (state == nullptr)
        return;

    // Release the post-block re-agro suppression when it runs out
    if (state->SuppressRemainingMS > 0)
    {
        if (state->SuppressRemainingMS <= diff)
        {
            state->SuppressRemainingMS = 0;
            if (state->RestoreAggressiveReactState == true)
            {
                creature->SetReactState(REACT_AGGRESSIVE);
                state->RestoreAggressiveReactState = false;
            }
        }
        else
            state->SuppressRemainingMS -= diff;
    }

    if (state->DropPending == false)
        return;
    state->DropPending = false;

    if (creature->IsAlive() == false || creature->IsInCombat() == false)
        return;
    if (creature->IsAIEnabled == false || creature->AI() == nullptr)
        return;

    // Re-verify from scratch, since a tick has passed since the engage and the situation may have changed.
    // Resolving the GUID rather than holding a pointer keeps a despawned or deleted victim from being touched
    Unit* victim = ObjectAccessor::GetUnit(*creature, state->BlockedVictimGUID);
    if (victim == nullptr || victim->IsAlive() == false)
        return;
    if (IsBlockedByAgroZDistance(creature, victim, GetMaxAgroZDistanceForMap(creature->GetMapId())) == false)
        return;
    if (victim->GetVictim() == creature)
        return;
    if (creature->GetThreatMgr().GetThreat(victim) > 0.0f)
        return;

    // Every write to the state happens before the combat drop below.  Dropping combat can despawn a temporary summon,
    // which runs OnCreatureRemoveWorld and erases this creature's CustomData, so 'state' must not be touched afterward.
    // Holding the creature defensive briefly keeps the same out-of-range unit from re-triggering proximity agro on the
    // very next relocation tick.  Defensive still fights back when attacked, so this never makes a creature passive to a real attack
    if (creature->HasReactState(REACT_AGGRESSIVE) == true)
    {
        state->RestoreAggressiveReactState = true;
        creature->SetReactState(REACT_DEFENSIVE);
    }
    state->SuppressRemainingMS = EQ_AGRO_Z_BLOCK_SUPPRESS_MS;
    state = nullptr;

    creature->GetThreatMgr().ClearThreat(victim);

    // Anything else still on the threat list keeps the fight going, otherwise the creature heads home
    if (creature->GetThreatMgr().IsThreatListEmpty(true) == true)
        creature->AI()->EnterEvadeMode(CreatureAI::EVADE_REASON_OTHER);
}

void EverQuestMod::RemoveCreatureAgroZBlockState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_AGROZBLOCK);
}

bool EverQuestMod::ShouldBlockCreatureInitialAgroOnPet(Unit const* unit, Unit const* target)
{
    if (ConfigPetDisableInitialCreatureAgro == false)
        return false;
    if (unit == nullptr || target == nullptr || unit == target)
        return false;

    // Only player owned creatures are protected (pets, guardians, charmed creatures), never players themselves
    if (target->IsControlledByPlayer() == false || target->IsCreature() == false)
        return false;

    // Only creatures that aren't themselves player owned ever have their reaction changed
    if (unit->IsCreature() == false || unit->IsControlledByPlayer() == true)
        return false;

    uint32 mapID = unit->GetMapId();
    if (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax)
        return false;

    // Fighting pets should still be allowed
    if (unit->IsEngagedBy(target) == true)
        return false;
    if (unit->GetVictim() == target)
        return false;
    if (target->getAttackerForHelper() != nullptr)
        return false;

    return true;
}

// WoW doesn't have neutral creatures hit by AoE fight back, but EQ should
void EverQuestMod::ProcessCreatureRetaliationOnDamage(Unit* attacker, Unit* victim)
{
    if (attacker == nullptr || victim == nullptr || attacker == victim)
        return;
    Creature* creature = victim->ToCreature();
    if (creature == nullptr)
        return;
    uint32 mapID = creature->GetMapId();
    if (mapID < ConfigSystemMapDBCIDMin || mapID > ConfigSystemMapDBCIDMax)
        return;
    if (creature->HasUnitFlag(UNIT_FLAG_PLAYER_CONTROLLED) == true)
        return;
    if (attacker->HasUnitFlag(UNIT_FLAG_PLAYER_CONTROLLED) == false)
        return;
    if (creature->IsAlive() == false || creature->IsAIEnabled == false || creature->GetVictim() != nullptr)
        return;
    if (creature->IsCharmed() == true || creature->IsInEvadeMode() == true)
        return;
    if (creature->HasReactState(REACT_PASSIVE) == true)
        return;
    if (creature->CanCreatureAttack(attacker) == false)
        return;
    creature->AI()->AttackStart(attacker);
}

void EverQuestMod::RemoveCreatureCrowdControlAurasFromPlayersOnDeath(Creature* deadCreature)
{
    if (deadCreature == nullptr)
        return;

    // Pets and charmed creatures cast under player control, so their crowd control follows the player rules instead
    if (deadCreature->IsPet() == true || deadCreature->IsControlledByPlayer() == true)
        return;

    // Charm and possess are left out since the core already breaks those through RemoveAllControlled on the death state change
    static const AuraType crowdControlAuraTypes[] =
    {
        SPELL_AURA_MOD_ROOT,
        SPELL_AURA_MOD_STUN,
        SPELL_AURA_MOD_FEAR,
        SPELL_AURA_MOD_CONFUSE,
        SPELL_AURA_MOD_PACIFY,
        SPELL_AURA_MOD_SILENCE,
        SPELL_AURA_MOD_PACIFY_SILENCE,
        SPELL_AURA_MOD_DECREASE_SPEED
    };

    ObjectGuid deadCreatureGUID = deadCreature->GetGUID();
    Map::PlayerList const& mapPlayers = deadCreature->GetMap()->GetPlayers();
    for (Map::PlayerList::const_iterator playerIter = mapPlayers.begin(); playerIter != mapPlayers.end(); ++playerIter)
    {
        Player* mapPlayer = playerIter->GetSource();
        if (mapPlayer == nullptr || mapPlayer->IsInWorld() == false)
            continue;
        for (AuraType curAuraType : crowdControlAuraTypes)
        {
            if (mapPlayer->HasAuraTypeWithCaster(curAuraType, deadCreatureGUID) == false)
                continue;
            mapPlayer->RemoveAurasByType(curAuraType, deadCreatureGUID);
        }
    }
}

void EverQuestMod::UpdateCreatureScaledSocialAggro(Creature* creature, uint32 diff)
{
    if (creature == nullptr)
        return;

    float scale = 1.0f;
    float maxAgroZDistance = -1.0f;
    bool isOverrideCreature = IsSocialAggroOverrideNeededForCreature(creature, scale, maxAgroZDistance);
    bool isFightingFreely = creature->IsAlive() == true && creature->IsInCombat() == true && creature->IsPet() == false && creature->IsControlledByPlayer() == false;
    EverQuestCreatureSocialAggroState* existingState = creature->CustomData.Get<EverQuestCreatureSocialAggroState>(EQ_CREATURE_CUSTOMDATA_SOCIALAGGRO);
    bool isHarmonyTakeover = existingState != nullptr && existingState->IsHarmonyTakeover == true;

    // A creature that was already fighting when something got lulled has its calls taken over from here on
    if (isOverrideCreature == false && isHarmonyTakeover == false && isFightingFreely == true && IsHarmonySocialAggroTakeoverNeeded(creature) == true)
    {
        existingState = creature->CustomData.GetDefault<EverQuestCreatureSocialAggroState>(EQ_CREATURE_CUSTOMDATA_SOCIALAGGRO);
        existingState->IsHarmonyTakeover = true;
        existingState->RecallTimerMS = sWorld->getIntConfig(CONFIG_CREATURE_FAMILY_ASSISTANCE_PERIOD);
        isHarmonyTakeover = true;
    }

    bool eligible = (isOverrideCreature == true || isHarmonyTakeover == true) && isFightingFreely == true;
    Unit* victim = creature->GetVictim();
    if (victim == nullptr || victim->IsAlive() == false)
        eligible = false;

    if (eligible == false)
    {
        // A takeover lasts the rest of the fight, since the core's own periodic call stays switched off for it
        if (isHarmonyTakeover == true && isFightingFreely == true)
            return;
        RemoveCreatureSocialAggroState(creature);
        return;
    }

    // Stop the engine's full-radius periodic re-call (its block is skipped when the timer is zero)
    creature->SetAssistanceTimer(0);

    // Honor the disabled-periodic config (0) the same way the core does
    uint32 periodMS = sWorld->getIntConfig(CONFIG_CREATURE_FAMILY_ASSISTANCE_PERIOD);
    if (periodMS == 0)
    {
        RemoveCreatureSocialAggroState(creature);
        return;
    }

    EverQuestCreatureSocialAggroState* state = creature->CustomData.GetDefault<EverQuestCreatureSocialAggroState>(EQ_CREATURE_CUSTOMDATA_SOCIALAGGRO);
    if (state->RecallTimerMS <= diff)
    {
        DoScaledSocialAggroSearch(creature, victim, scale, maxAgroZDistance);
        state->RecallTimerMS = periodMS;
    }
    else
        state->RecallTimerMS -= diff;
}

void EverQuestMod::StoreCreatureAggroPosition(Creature* creature)
{
    EverQuestCreatureAggroPositionState* state = creature->CustomData.GetDefault<EverQuestCreatureAggroPositionState>(EQ_CREATURE_CUSTOMDATA_AGGROPOSITION);
    state->X = creature->GetPositionX();
    state->Y = creature->GetPositionY();
    state->Z = creature->GetPositionZ();
    state->Orientation = creature->GetOrientation();
    state->HasPosition = true;
}

void EverQuestMod::RemoveCreatureAggroPositionState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_AGGROPOSITION);
}

void EverQuestMod::TeleportCreatureToLastAggroPosition(Creature* creature, uint32 gateSpellID)
{
    if (creature == nullptr)
        return;
    if (creature->IsAlive() == false)
        return;
    if (creature->IsPet() == true || creature->IsControlledByPlayer() == true)
        return;

    EverQuestCreatureAggroPositionState* state = creature->CustomData.Get<EverQuestCreatureAggroPositionState>(EQ_CREATURE_CUSTOMDATA_AGGROPOSITION);
    if (state == nullptr || state->HasPosition == false)
        return;

    // The gate tether aura only has meaning for players
    creature->RemoveAurasDueToSpell(gateSpellID);
    creature->NearTeleportTo(state->X, state->Y, state->Z, state->Orientation);
}

// Reference is EQMacEmu/TAKP Mob::TryBashKickStun
bool EverQuestMod::RollBashKickStunLands(Unit* attacker, Unit* defender)
{
    if (attacker == nullptr || defender == nullptr)
        return false;

    // The thresholds are EQ's, so they take a stretched Luclin creature's EQ level
    int attackerLevel = (int)GetLevelForEQRules(attacker);
    int defenderLevel = (int)GetLevelForEQRules(defender);

    // NPC defenders above the base immunity level can never be stunned by bash/kick (raid-tier mobs)
    // TODO: Make this a config in case the world gets scaled to 80
    if (defender->IsCreature() == true && defenderLevel > EQ_BASHKICKSTUN_NPC_IMMUNE_ABOVE_LEVEL)
        return false;

    // Base chance, lowered slightly once the attacker is above level 60 (matches TAKP)
    int stunChance = EQ_BASHKICKSTUN_BASE_CHANCE;
    if (attackerLevel > 60)
        stunChance = EQ_BASHKICKSTUN_BASE_CHANCE_ABOVE_LEVEL_60;

    // Scale by the level.  The gap goes by WOW levels, as a player's level and a stretched creature's EQ level aren't on one scale
    int levelDiff = (int)attacker->GetLevel() - (int)defender->GetLevel();
    if (levelDiff < 0)
        stunChance -= (levelDiff * levelDiff) / 2;
    else
        stunChance += (levelDiff * levelDiff) / 2;

    if (stunChance < EQ_BASHKICKSTUN_MIN_CHANCE)
        stunChance = EQ_BASHKICKSTUN_MIN_CHANCE;

    return ((int)urand(0, 99) < stunChance);
}

bool EverQuestMod::ShouldSuppressBashKickStunOnDefender(uint32 spellID, Unit* defender)
{
    if (defender == nullptr)
        return false;
    if (ConfigCombatSkillsDisableBashKickStunOnPlayers == false)
        return false;
    if (defender->IsPlayer() == false)
        return false;
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return false;
    if (IsSpellAnEQSpell(spellID) == false)
        return false;
    return GetSpellDataForSpellID(spellID).StunUsesBashKickChance;
}

bool EverQuestMod::ShouldStripBashKickStunBeforeItLands(uint32 spellID, Unit* defender)
{
    if (ConfigCombatSkillsDisabledBashKickStunInterruptsPlayerCast == true)
        return false;
    return ShouldSuppressBashKickStunOnDefender(spellID, defender);
}
