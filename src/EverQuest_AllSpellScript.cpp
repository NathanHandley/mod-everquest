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

#include "Configuration/Config.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"
#include "Chat.h"
#include "Creature.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "SpellMgr.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "ThreatManager.h"
#include "Unit.h"

#include "EverQuest.h"

#include <algorithm>
#include <unordered_map>
#include <vector>

using namespace std;

class EverQuest_AllSpellScript: public AllSpellScript
{
public:
    EverQuest_AllSpellScript() : AllSpellScript("EverQuest_AllSpellScript") {}

    struct PendingSpellFailure
    {
        uint32 FailableType = EQ_SPELLFAILABLETYPE_NONE;
        std::vector<ObjectGuid> FeignDeathThreatenerGUIDs;
    };

    uint32 GetEffectFailChance(Unit* caster, SpellInfo const* spellInfo)
    {
        if (EverQuest->IsEnabled == false)
            return 0;
        if (caster == nullptr || spellInfo == nullptr)
            return 0;
        if (caster->IsPlayer() == false)
            return 0;
        if (spellInfo->World != MW_WORLD_NORRATH)
            return 0;
        if (EverQuest->IsSpellAnEQSpell(spellInfo->Id) == false)
            return 0;
        return EverQuest->GetSpellDataForSpellID(spellInfo->Id).EffectFailChancePercent;
    }

    bool CanPrepare(Spell* spell, SpellCastTargets const* targets, AuraEffect const* /*triggeredByAura*/) override
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // A creature doesn't cast a banish at players at all (EverQuest.Spells.CreatureBanishEnabled), whether from its spell list, a script or a hit proc
        if (EverQuest->IsCreatureBanishCast(spell, targets) == true)
            return false;
        return true;
    }

    void OnSpellIgnoreMinRange(Spell* spell, bool& ignoreMinRange) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Research 36-X6: the EverQuest AA Ranger's Focus lets ranged attacks be made in melee
        EverQuestAA->HandleRangersFocusIgnoreMinRange(spell, ignoreMinRange);
    }

    // Research 36-X3 (D1729): Desperate Casting, a harmful ability below the health threshold costs no power and no runes
    void OnSpellCalcPowerCost(Spell* spell, int32& powerCost) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        // T1555: first, so what the keystones do to a cost (paid with health, nothing at all) they do to the doubled one
        EverQuestAA->HandleMassGroupBuffCost(spell, powerCost);
        EverQuestMeta->ModifyPowerCost(spell, powerCost);
        EverQuestMetaKeys::ModifyPowerCost(spell, powerCost);
    }

    // T1555: Mass Group Buff
    void OnSpellAreaTargets(Spell* spell, std::list<WorldObject*>& targets, SpellEffIndex effIndex) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuestAA->AddMassGroupBuffTargets(spell, targets, uint8(effIndex));
    }

    // T1314: Reckless Swings
    void OnSpellDirectDamageDealt(Spell* spell, Unit* target, SpellNonMeleeDamage const& damageInfo) override
    {
        if (EverQuest->IsEnabled == false || spell == nullptr || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
            return;
        EverQuestMetaKeys::HandleSpellDamageDealt(spell->GetCaster()->ToPlayer(), spell, target, damageInfo);
    }

    void OnSpellIgnoreRuneCost(Spell* spell, bool& ignore) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuestMeta->ModifyRuneCost(spell, ignore);
    }

    void OnSpellCheckCast(Spell* spell, bool strict, SpellCastResult& res) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (res != SPELL_CAST_OK)
            return;
        if (spell == nullptr || spell->GetCaster() == nullptr)
            return;

        // EverQuest AA (34-A5 group C): Piercing Backstab from behind without Chaotic Stab, Bash with a shield (or a two-hander with 2 Hand Bash)
        if (spell->GetCaster()->IsPlayer() == true && EverQuestAA->CheckAACombatSkillCast(spell->GetCaster()->ToPlayer(), spell, res) == true)
            return;

        // EQ cast time (worn focus, bard song rule): the helper and the instant flag have to be set up before the core works the cast time out (strict check only)
        if (spell->GetCaster()->IsPlayer() == true)
            EverQuest->ApplyEQCastTimeOnCheckCast(spell->GetCaster()->ToPlayer(), spell, strict);

        // T1314: the keystones of stats 64-77 (cast time changes, refusals), before Battlemage makes the cast instant
        if (spell->GetCaster()->IsPlayer() == true)
        {
            EverQuestMetaKeys::CheckCast(spell->GetCaster()->ToPlayer(), spell, strict, res);
            if (res != SPELL_CAST_OK)
                return;
        }

        // Research 36-X3: the Meta keystone mechanics (Lucky Strike's crit share, Elemental Balance's price, Battlemage's instant cast), after the cast time
        if (spell->GetCaster()->IsPlayer() == true)
            EverQuestMeta->HandleCheckCast(spell->GetCaster()->ToPlayer(), spell, strict);

        // EQ horses keep to outdoor EQ zones, and nothing outdoor only is cast in an indoor one
        if (spell->GetCaster()->IsPlayer() == true && EverQuest->HandleEQMountOnCheckCast(spell->GetCaster()->ToPlayer(), spell, res) == true)
            return;

        // Crouch is a toggle, and nothing else can be cast while crouched
        if (spell->GetCaster()->IsPlayer() == true && EverQuest->HandleCrouchOnCheckCast(spell->GetCaster()->ToPlayer(), spell, res) == true)
            return;

        // Research 36-X6: the hand-built EverQuest AAs.  Casting Ranger's Focus or Intensified Skyfall while it is up turns it off (after Crouch's refusal, which
        // must not take it off), and Shadow Exchange needs a pet in reach
        if (spell->GetCaster()->IsPlayer() == true && EverQuestAA->HandleHandBuiltCheckCast(spell->GetCaster()->ToPlayer(), spell, res) == true)
            return;

        // Research 36-X3: a cast Battlemage made instant only reaches melee range (Grid v2)
        if (spell->GetCaster()->IsPlayer() == true && EverQuestMeta->HandleCheckCastRange(spell->GetCaster()->ToPlayer(), spell, strict, res) == true)
            return;

        // A character that turned casting on the move off cannot start one of those casts while moving
        if (strict == true && spell->GetCaster()->IsPlayer() == true && EverQuest->IsMovementCastStartBlockedForPlayer(spell->GetCaster()->ToPlayer(), spell) == true)
        {
            res = SPELL_FAILED_MOVING;
            return;
        }

        // Creature-cast charms follow extra limit rules
        Unit* target = spell->m_targets.GetUnitTarget();
        Unit* casterUnit = spell->GetCaster()->ToUnit();
        if (EverQuest->IsCreatureCharmBlockedByCharmLimits(spell->GetSpellInfo()->Id, target, casterUnit) == true)
        {
            res = SPELL_FAILED_DONT_REPORT;
            return;
        }

        // Summoning a player needs another living player as the target
        if (EverQuest->IsSummonPlayerSpellBlockedByTarget(spell->GetSpellInfo()->Id, target, casterUnit) == true)
        {
            res = SPELL_FAILED_BAD_TARGETS;
            return;
        }

        // A zone that takes a key refuses anyone summoned in without one, and the caster is the one who needs to hear why
        std::string requiredKeyDeniedMessage;
        if (EverQuest->IsSummonPlayerSpellBlockedByRequiredKey(spell->GetSpellInfo(), target, casterUnit, requiredKeyDeniedMessage) == true)
        {
            if (spell->IsMWDryCheck() == true) // CoH-Q3
                EverQuest->LogQuietSpellCheck(spell->GetCaster()->ToPlayer(), spell->GetSpellInfo()->Id, "the target has no key to the zone it would be summoned into");
            else if (spell->GetCaster()->IsPlayer() == true)
                ChatHandler(spell->GetCaster()->ToPlayer()->GetSession()).PSendSysMessage(requiredKeyDeniedMessage);
            // CUSTOM_ERROR with custom id 0, not DONT_REPORT: the client clears its start recovery lockout for every reason but DONT_REPORT, and id 0 has no
            // client text (never add SPELL_FAILED_CUSTOM_ERROR_0 to GlobalStrings.lua), so the chat line stays the only message
            res = SPELL_FAILED_CUSTOM_ERROR;
            return;
        }

        // Disciplines have their own rules for when they can start
        if (spell->GetCaster()->IsPlayer() == true && EverQuest->HandleDisciplineOnCheckCast(spell->GetCaster()->ToPlayer(), spell, res) == true)
            return;

        // EverQuest combat skills (research 38-B): the skill has to be usable, and Disarm needs an armed EQ creature
        if (spell->GetCaster()->IsPlayer() == true && EverQuest->HandleCombatSkillOnCheckCast(spell->GetCaster()->ToPlayer(), spell, strict, res) == true)
            return;

        // EQ's destroy spells only work on creatures.  The level limit is applied as the spell hits, as TAKP's is
        if (EverQuest->IsDestroySpellBlockedByTarget(spell->GetSpellInfo(), target) == true)
        {
            res = SPELL_FAILED_BAD_TARGETS;
            return;
        }

        // Some zones hold everyone to the ground
        Unit* levitationTarget = (target != nullptr) ? target : casterUnit;
        if (EverQuest->IsLevitationBlockedByZone(spell->GetSpellInfo(), levitationTarget) == true)
        {
            if (spell->IsMWDryCheck() == true) // CoH-Q3
                EverQuest->LogQuietSpellCheck(spell->GetCaster()->ToPlayer(), spell->GetSpellInfo()->Id, "the zone allows no levitation");
            else if (spell->GetCaster()->IsPlayer() == true)
                ChatHandler(spell->GetCaster()->ToPlayer()->GetSession()).PSendSysMessage("You can't levitate in this zone.");
            res = SPELL_FAILED_CUSTOM_ERROR; // Custom id 0: clears the client's start recovery lockout (DONT_REPORT doesn't), no client text; the chat line says why
            return;
        }

        // Levitation on top of an object illusion form crashes the client, so it is refused while the form is up
        if (EverQuest->IsLevitationBlockedByIllusionObjectForm(spell->GetSpellInfo(), levitationTarget) == true)
        {
            if (spell->IsMWDryCheck() == true) // CoH-Q3
                EverQuest->LogQuietSpellCheck(spell->GetCaster()->ToPlayer(), spell->GetSpellInfo()->Id, levitationTarget == spell->GetCaster() ?
                    "no levitation while the caster is in the form of an object" : "no levitation while the target is in the form of an object");
            else if (spell->GetCaster()->IsPlayer() == true)
            {
                if (levitationTarget == spell->GetCaster())
                    ChatHandler(spell->GetCaster()->ToPlayer()->GetSession()).PSendSysMessage("You cannot levitate while in the form of an object.");
                else
                    ChatHandler(spell->GetCaster()->ToPlayer()->GetSession()).PSendSysMessage("Your target cannot levitate while in the form of an object.");
            }
            res = SPELL_FAILED_CUSTOM_ERROR; // Custom id 0: clears the client's start recovery lockout (DONT_REPORT doesn't), no client text; the chat line says why
            return;
        }

        // Enforce buff restriction up front to avoid mana/cooldown triggers
        if (target == nullptr)
            return;
        if (EverQuest->IsSpellBlockedByMinTargetLevel(spell->GetSpellInfo()->Id, target, casterUnit, spell->m_CastItem != nullptr) == true)
            res = SPELL_FAILED_LOWLEVEL;
        else if (EverQuest->IsSpellBlockedByMaxCreatureTargetLevel(spell->GetSpellInfo()->Id, target, casterUnit) == true)
            res = SPELL_FAILED_HIGHLEVEL;
        else if (EverQuest->IsSpellBlockedOnRaidBossTarget(spell->GetSpellInfo()->Id, target, casterUnit) == true)
            res = SPELL_FAILED_IMMUNE;

        // T1627: Mana Burn and Life Burn set their damage, once nothing refuses them
        if (res == SPELL_CAST_OK && spell->GetCaster()->IsPlayer() == true)
            EverQuestAA->HandleBurnDamage(spell->GetCaster()->ToPlayer(), spell);
    }

    void OnScaleAuraUnitAdd(Spell* spell, Unit* target, uint32 effectMask, bool /*checkIfValid*/, bool /*implicit*/, uint32 /*auraScaleMask*/, TargetInfo& targetInfo) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (spell == nullptr || target == nullptr)
            return;
        SpellInfo const* spellInfo = spell->GetSpellInfo();
        if (spellInfo == nullptr)
            return;

        // A flagged ally an unflagged player's group spell or bard song only swept over is passed by, and marking the target processed makes the core skip it without a miss message
        if (EverQuest->IsFriendlySpellTargetSkippedToAvoidPvPFlag(spell, target) == true)
        {
            targetInfo.processed = true;
            return;
        }

        // An object illusion form and levitation crash the client the instant they overlap, so neither is ever allowed to land together
        if (EverQuest->IsLevitationBlockedByIllusionObjectForm(spellInfo, target) == true)
        {
            uint32 levitationEffectMask = 0;
            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                if (spellInfo->Effects[i].Effect != SPELL_EFFECT_APPLY_AURA)
                    continue;
                if (spellInfo->Effects[i].ApplyAuraName == SPELL_AURA_HOVER || spellInfo->Effects[i].ApplyAuraName == SPELL_AURA_FEATHER_FALL
                    || spellInfo->Effects[i].ApplyAuraName == SPELL_AURA_WATER_WALK)
                    levitationEffectMask |= (1u << i);
            }
            targetInfo.effectMask = targetInfo.effectMask & ~levitationEffectMask;
        }
        if (EverQuest->IsIllusionObjectFormBlockedByLevitation(spellInfo->Id, target) == true)
            targetInfo.effectMask = 0;

        // A charm a player put on a creature is never stripped by an ally dispel sweeping over it (Tremor Totem and the like)
        uint32 charmProtectedEffectMask = EverQuest->GetCharmProtectedDispelEffectMaskForTarget(spellInfo, target);
        if (charmProtectedEffectMask != 0)
            targetInfo.effectMask = targetInfo.effectMask & ~charmProtectedEffectMask;

        // An EverQuest boss ignores interrupts, unless it is in the middle of a heal
        uint32 bossInterruptProtectedEffectMask = EverQuest->GetBossInterruptProtectedEffectMaskForTarget(spellInfo, target);
        if (bossInterruptProtectedEffectMask != 0)
            targetInfo.effectMask = targetInfo.effectMask & ~bossInterruptProtectedEffectMask;

        // A player recently put under a creature's stun, fear, charm or mesmerize by an ability that does more than that is immune to more of it for a while
        bool isWholeSpellLossOfControlImmune = false;
        uint32 lossOfControlImmuneEffectMask = EverQuest->GetCreatureLossOfControlImmuneEffectMaskForTarget(spell, target, isWholeSpellLossOfControlImmune);
        if (lossOfControlImmuneEffectMask != 0)
        {
            // Every effect adds the target on its own, so only the call carrying the first immune effect reports
            uint32 firstImmuneEffectBit = lossOfControlImmuneEffectMask & (~lossOfControlImmuneEffectMask + 1);
            if (isWholeSpellLossOfControlImmune == true && (effectMask & firstImmuneEffectBit) != 0 && spell->GetOriginalCaster() != nullptr)
                spell->GetOriginalCaster()->SendSpellMiss(target, spellInfo->Id, SPELL_MISS_IMMUNE);
            targetInfo.effectMask = targetInfo.effectMask & ~lossOfControlImmuneEffectMask;
        }

        // An EverQuest boss is never silenced
        uint32 bossSilenceProtectedEffectMask = EverQuest->GetBossSilenceProtectedEffectMaskForTarget(spellInfo, target);
        if (bossSilenceProtectedEffectMask != 0)
            targetInfo.effectMask = targetInfo.effectMask & ~bossSilenceProtectedEffectMask;

        // A WoW stun is held to the same level rule the EverQuest stun spells already follow
        uint32 creatureStunProtectedEffectMask = EverQuest->GetCreatureStunProtectedEffectMaskForTarget(spellInfo, target, spell->GetCaster()->ToUnit());
        if (creatureStunProtectedEffectMask != 0)
            targetInfo.effectMask = targetInfo.effectMask & ~creatureStunProtectedEffectMask;

        // Chained crowd control a player is already diminished to immune against never lands, so it cannot interrupt a cast
        uint32 pvpImmuneEffectMask = EverQuest->GetPvPChainedCrowdControlImmuneEffectMaskForTarget(spell, target);
        if (pvpImmuneEffectMask != 0)
        {
            // Every effect adds the target on its own, so only the call carrying the first aura effect reports
            uint32 firstImmuneEffectBit = pvpImmuneEffectMask & (~pvpImmuneEffectMask + 1);
            if ((effectMask & firstImmuneEffectBit) != 0 && spell->GetOriginalCaster() != nullptr)
                spell->GetOriginalCaster()->SendSpellMiss(target, spellInfo->Id, SPELL_MISS_IMMUNE);
            targetInfo.effectMask = targetInfo.effectMask & ~pvpImmuneEffectMask;
        }

        // EverQuest charms have no hold on players in pvp
        uint32 pvpCharmImmuneEffectMask = EverQuest->GetPvPEQCharmImmuneEffectMaskForTarget(spell, target);
        if (pvpCharmImmuneEffectMask != 0)
        {
            uint32 firstImmuneEffectBit = pvpCharmImmuneEffectMask & (~pvpCharmImmuneEffectMask + 1);
            Unit* immuneReportCaster = (spell->GetOriginalCaster() != nullptr) ? spell->GetOriginalCaster() : spell->GetCaster()->ToUnit();
            if ((effectMask & firstImmuneEffectBit) != 0 && immuneReportCaster != nullptr)
                immuneReportCaster->SendSpellMiss(target, spellInfo->Id, SPELL_MISS_IMMUNE);
            targetInfo.effectMask = targetInfo.effectMask & ~pvpCharmImmuneEffectMask;
        }

        // An EverQuest combat skill's stun that may not land (Dragon Punch without Silentfist, research 38-B; Hard Kick from anyone but a Warrior of 55 or more, or on a
        // target already holding its Forbearance, 38-K) never lands, so it neither stuns nor casts Forbearance.  Before the Bash/Kick strip below, which returns
        // early for most targets
        uint32 combatSkillStunEffectMask = EverQuest->GetEQCombatSkillStunEffectMaskToStrip(spellInfo, spell->GetCaster()->ToUnit(), target);
        if (combatSkillStunEffectMask != 0)
            targetInfo.effectMask = targetInfo.effectMask & ~combatSkillStunEffectMask;

        if (EverQuest->ShouldStripBashKickStunBeforeItLands(spellInfo->Id, target) == false)
            return;

        uint32 stunEffectMask = 0;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spellInfo->Effects[i].Effect == SPELL_EFFECT_APPLY_AURA && spellInfo->Effects[i].ApplyAuraName == SPELL_AURA_MOD_STUN)
                stunEffectMask |= (1u << i);
        if (stunEffectMask == 0)
            return;
        targetInfo.effectMask = targetInfo.effectMask & ~stunEffectMask;
    }

    // T1555: Poison Mastery.  After the core and every other rule of ours worked the time out
    void OnSpellCalcCastTime(Spell* spell, int32& castTime) override
    {
        if (EverQuest->IsEnabled == false || spell == nullptr || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
            return;
        EverQuestAA->ApplyPoisonMasteryCastTime(spell->GetCaster()->ToPlayer(), spell->GetSpellInfo(), castTime);
    }

    void OnSpellPrepare(Spell* spell, Unit* caster, SpellInfo const* spellInfo) override
    {
        // EQ targeted area spells land around the target where it is when the cast completes, so a pack that follows the caster
        // during the cast is still caught around its target
        if (EverQuest->IsEnabled == true && spell != nullptr && spellInfo != nullptr
            && spellInfo->World == MW_WORLD_NORRATH)
            spell->SetDstFollowsExplicitTarget(true);

        // A cast started while already moving pays for it in movement speed until the cast ends
        if (EverQuest->IsEnabled == true && caster != nullptr && caster->IsPlayer() == true)
            EverQuest->ApplyMovementCastSnareForPlayer(caster->ToPlayer(), spell);

        // EQ cast time: the cast time is locked in now, so the helper is done
        if (EverQuest->IsEnabled == true && caster != nullptr && caster->IsPlayer() == true)
            EverQuest->FinishEQCastTimeOnPrepare(caster->ToPlayer(), spell);

        uint32 failChancePercent = GetEffectFailChance(caster, spellInfo);
        if (failChancePercent == 0)
            return;

        // Clear any stale pending failure from a previous failure
        {
            std::lock_guard<std::mutex> lock(PendingSpellFailuresMutex);
            PendingSpellFailuresByCasterGUID.erase(caster->GetGUID());
        }

        if (roll_chance_i((int)failChancePercent) == false)
            return; // Behave normally

        PendingSpellFailure pendingFailure;
        pendingFailure.FailableType = EverQuest->GetSpellDataForSpellID(spellInfo->Id).EffectFailableType;
        switch (pendingFailure.FailableType)
        {
            case EQ_SPELLFAILABLETYPE_FEIGNDEATH:
                // The core feign aura will wipe our threat on apply, so remember who is attacking now
                for (auto const& threatenerPair : caster->GetThreatMgr().GetThreatenedByMeList())
                    pendingFailure.FeignDeathThreatenerGUIDs.push_back(threatenerPair.first);
                break;
            default:
                break;
        }
        std::lock_guard<std::mutex> lock(PendingSpellFailuresMutex);
        PendingSpellFailuresByCasterGUID[caster->GetGUID()] = std::move(pendingFailure);
    }

    void OnSpellCastCancel(Spell* spell, Unit* caster, SpellInfo const* spellInfo, bool /*bySelf*/) override
    {
        if (caster == nullptr)
            return;

        // A cast that never finished still lifts the slow it brought on
        if (EverQuest->IsEnabled == true && caster->IsPlayer() == true && spellInfo != nullptr && spell != nullptr && spell->IsTriggered() == false
            && EverQuest->IsMovementCastSnareSpell(spellInfo->Id) == true)
            EverQuest->ClearMovementCastSnareForPlayer(caster->ToPlayer());

        // EQ cast time: a cancelled cast keeps no adjustment
        if (EverQuest->IsEnabled == true && caster->IsPlayer() == true && spell != nullptr)
            EverQuest->HandleEQCastTimeOnCancel(caster->ToPlayer(), spell);
        if (EverQuest->IsEnabled == true && caster->IsPlayer() == true && spell != nullptr)
            EverQuestMeta->HandleSpellCastCancel(caster->ToPlayer(), spell);

        std::lock_guard<std::mutex> lock(PendingSpellFailuresMutex);
        PendingSpellFailuresByCasterGUID.erase(caster->GetGUID());
    }

    void ApplySpellFailure(Player* player, uint32 spellID, PendingSpellFailure const& pendingFailure)
    {
        switch (pendingFailure.FailableType)
        {
            case EQ_SPELLFAILABLETYPE_FEIGNDEATH:
                ApplyFeignDeathFailure(player, spellID, pendingFailure.FeignDeathThreatenerGUIDs);
                break;
            default:
                break;
        }
    }

    void ApplyFeignDeathFailure(Player* player, uint32 spellID, std::vector<ObjectGuid> const& threatenerGUIDs)
    {
        if (player == nullptr)
            return;

        player->RemoveAurasDueToSpell(spellID);

        for (ObjectGuid const& threatenerGUID : threatenerGUIDs)
        {
            Creature* threatener = ObjectAccessor::GetCreature(*player, threatenerGUID);
            if (threatener == nullptr || threatener->IsAlive() == false)
                continue;
            threatener->EngageWithTarget(player);
        }

        // Show the failure as an emote to the player and everyone nearby
        WorldPacket failMessageData;
        ChatHandler::BuildChatPacket(failMessageData, CHAT_MSG_EMOTE, LANG_UNIVERSAL, player, player, "tries to feign death, but fails!");
        player->SendMessageToSet(&failMessageData, true);
    }

    void OnCalcMaxDuration(Aura const* aura, int32& maxDuration) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        if (aura == nullptr)
            return;

        CalculateEQSpellMaxDuration(aura, maxDuration);

        // A worn focus lengthens the caster's spells, except an intensifying ("Splurt") one, as TAKP's ApplyDurationFocus skips those: their ramp is worked out over
        // the EQ duration
        if (maxDuration > 0 && aura->GetCaster() != nullptr && aura->GetCaster()->IsPlayer() == true && IsIntensifyingSpell(aura->GetId()) == false)
        {
            uint32 focusPercent = EverQuestAA->GetDurationFocusPercent(aura->GetCaster()->ToPlayer(), aura->GetSpellInfo());
            if (focusPercent != 0)
                maxDuration += int32(float(maxDuration) * float(focusPercent) / 100.0f);
        }

        // Crowd control between players is capped
        EverQuest->ApplyPvPCrowdControlRulesToAuraMaxDuration(aura, maxDuration);
    }

    // The converter marks an EQ intensifying formula effect with the ramp it starts at
    static bool IsIntensifyingSpell(uint32 spellID)
    {
        for (uint8 effectIndex = EFFECT_0; effectIndex < MAX_SPELL_EFFECTS; effectIndex++)
        {
            if (EverQuest->GetSpellIntensifyingRampStartMultiplier(spellID, effectIndex) != 0.0f)
                return true;
        }
        return false;
    }

    void CalculateEQSpellMaxDuration(Aura const* aura, int32& maxDuration)
    {
        // Skip any non EQ spells
        uint32 spellID = aura->GetId();
        if (EverQuest->IsSpellIDAnEQSpellID(spellID) == false)
            return;
        if (EverQuest->IsSpellAnEQSpell(spellID) == false)
            return;

        // Only work with spells that have a caster
        Unit* caster = aura->GetCaster();
        if (!caster)
            return;

        // Skip any EQ spells with no duration
        const EverQuestSpell& curSpell = EverQuest->GetSpellDataForSpellID(spellID);
        if (curSpell.AuraDurationMaxInMS == 0)
            return;

        // Calculate the duration
        if (curSpell.AuraDurationBaseInMS == curSpell.AuraDurationMaxInMS)
        {
            maxDuration = curSpell.AuraDurationMaxInMS;
            return;
        }
        // 34-A5 group D: Jam Fest's levels for a bard song or its pulses (0 for any other spell, Lane Core's C2)
        uint8 casterLevel = uint8(std::min<uint32>(uint32(EverQuest->GetLevelForEQRules(caster)) + EverQuestAA->GetAASongLevels(caster, spellID), 255));
        if (casterLevel < curSpell.AuraDurationCalcMinLevel)
        {
            maxDuration = curSpell.AuraDurationBaseInMS;
            return;
        }
        else if (casterLevel > curSpell.AuraDurationCalcMaxLevel)
        {
            maxDuration = curSpell.AuraDurationMaxInMS;
            return;
        }
        else if (curSpell.AuraDurationAddPerLevelInMS == 0)
        {
            maxDuration = curSpell.AuraDurationMaxInMS;
            return;
        }
        else
        {
            uint32 levelDiff = (uint32)casterLevel - curSpell.AuraDurationCalcMinLevel;
            maxDuration = (int32)(curSpell.AuraDurationBaseInMS + (curSpell.AuraDurationAddPerLevelInMS * levelDiff));
            return;
        }
    }

    using AllSpellScript::OnDummyEffect;
    void OnDummyEffect(WorldObject* caster, uint32 spellID, SpellEffIndex /*effIndex*/, Creature* creatureTarget) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // EverQuest Disarm (research 38-B): TAKP's chance roll as it lands on a creature
        EverQuest->HandleCombatSkillDisarmOnDummyEffect(caster, spellID, creatureTarget);
    }

    void OnAfterSpellHitResult(Spell* spell, Unit* target, TargetInfo& targetInfo) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // An enraged creature ripostes an on next swing ability aimed at it, the same as the swing the ability replaced
        if (EverQuest->IsSpellRipostedByCreatureEnrage(spell, target, targetInfo.missCondition) == true)
            targetInfo.missCondition = SPELL_MISS_PARRY;

        // Research 38-D: Thunderkick and Silentfist help their Monk attack hit.  Before Block Body and Riposte below, which a Silentfist punch never reaches: a
        // Riposte would queue its counter swing for an attack that lands
        SpellMissInfo missCondition = SpellMissInfo(targetInfo.missCondition); // A bit field, so it goes in and comes back by value
        bool isNeverAvoided = EverQuest->HandleDisciplineOnSpellHitResult(spell, target, missCondition);

        // Research 38-P (D3821): a landed melee spell, any caster's, at a Block Body or Riposte holder (a player, so never the creature above)
        if (isNeverAvoided == false)
            missCondition = EverQuest->HandleCombatSkillsOnSpellHitResult(spell, target, missCondition);
        targetInfo.missCondition = missCondition;
    }

    // Auras with a full duration over 20 seconds (or none at all) come off first, so short refreshing ones like Replenishment and bard song ticks don't soak up the dispels.
    // This is the duration the aura was applied with, not the time left.  It can't come from the SpellInfo since EQ spells all use the infinite placeholder duration there,
    // and get their real duration from CalculateEQSpellMaxDuration
    static bool IsLongDispelAura(Aura const* aura)
    {
        int32 fullDurationInMS = aura->GetMaxDuration();
        return fullDurationInMS < 0 || fullDurationInMS > 20000;
    }

    static bool IsEQDispelChargeRemovedBefore(std::pair<Aura*, uint8> const& left, std::pair<Aura*, uint8> const& right)
    {
        bool isLeftLong = IsLongDispelAura(left.first);
        bool isRightLong = IsLongDispelAura(right.first);
        if (isLeftLong != isRightLong)
            return isLeftLong;
        return left.first->GetApplySequence() > right.first->GetApplySequence();
    }

    void OnDispelSelection(Spell* spell, Unit* /*target*/, DispelChargesList& dispelList, bool& inListOrder) override
    {
        if (EverQuest->IsEnabled == false || spell == nullptr)
            return;

        // EQ dispels take buffs off newest first (last in, first out), going through the long buffs before any short ones
        uint32 spellID = spell->GetSpellInfo()->Id;
        if (EverQuest->IsSpellIDAnEQSpellID(spellID) == false)
            return;
        dispelList.sort(IsEQDispelChargeRemovedBefore);
        inListOrder = true;
    }

    void OnSpellCast(Spell* spell, Unit* caster , SpellInfo const* spellInfo, bool /*skipCheck*/) override
    {
        if (spell == nullptr)
            return;

        // This was added to fix a crash associated with consuming the last stack of a throwing weapon when a throwing skillup occurred. The actual issue is upstream in
        // the AzerothCore code specifically Player::UpdateWeaponSkill which was referencing an invalid pointer.
        spell->m_weaponItem = nullptr;

        if (EverQuest->IsEnabled == false)
            return;

        // A discipline sets its own reuse by level
        if (caster != nullptr && caster->IsPlayer() == true && spellInfo != nullptr)
            EverQuest->HandleDisciplineCast(caster->ToPlayer(), spellInfo);

        // EverQuest AA (34-A5 group C): Bash casts are counted, and Rapid Feign shortens the cooldown the core just started
        if (caster != nullptr && caster->IsPlayer() == true && spellInfo != nullptr)
            EverQuestAA->OnAACombatSkillCast(caster->ToPlayer(), spell, spellInfo);

        // T1555: Improved Lay on Hands cuts that spell's reuse
        if (caster != nullptr && caster->IsPlayer() == true && spellInfo != nullptr)
            EverQuestAA->ApplyAALayOnHandsReuse(caster->ToPlayer(), spellInfo);

        // T1555: Mass Group Buff's one group buff is out
        if (caster != nullptr && caster->IsPlayer() == true)
            EverQuestAA->HandleMassGroupBuffCast(caster->ToPlayer(), spell);

        // T1392: a taunt puts the player's other classes' taunts on its cooldown
        if (caster != nullptr && caster->IsPlayer() == true && spellInfo != nullptr)
            EverQuest->ShareTauntCooldownOnSpellCast(caster->ToPlayer(), spellInfo);

        // T1627: Mana Burn and Life Burn take their cost
        if (caster != nullptr && caster->IsPlayer() == true)
            EverQuestAA->HandleBurnCast(caster->ToPlayer(), spell);

        // Research 36-X6: the EverQuest AA Shadow Exchange trades places with the pet.  T1555: a Dire Charm that did not take hold costs no reuse time
        bool startsReuse = true;
        if (caster != nullptr && caster->IsPlayer() == true && spellInfo != nullptr)
            startsReuse = EverQuestAA->HandleHandBuiltCast(caster->ToPlayer(), spellInfo->Id);

        // Research 34 (34-A3 C4, D1631, 13.L10): an EverQuest AA spell the module granted gets the catalog's reuse as its cooldown
        if (startsReuse == true && caster != nullptr && caster->IsPlayer() == true && spellInfo != nullptr)
            EverQuestAA->ApplyAASpellReuse(caster->ToPlayer(), spellInfo->Id);

        // The secondary class change cast running its full time is seen by the core's class switch engine itself (Spell::cast, stage 3a-2)

        // Give back the swing time the core just reset away.  This runs before the EverQuest spell checks below, since WoW spells can be configured for it too
        EverQuest->RestoreSwingTimersAfterSpellCast(caster, spell);

        // The counter swing of an enraged creature that riposted this on next swing ability (WoW spells)
        EverQuest->HandleCreatureEnrageRiposteOnSpellCast(spell, caster);

        // The casting slow lifts the moment the cast lands.  This is above the EverQuest spell checks below, since the WoW class spells can carry it too
        if (caster != nullptr && caster->IsPlayer() == true && spellInfo != nullptr && spell->IsTriggered() == false && EverQuest->IsMovementCastSnareSpell(spellInfo->Id) == true)
            EverQuest->ClearMovementCastSnareForPlayer(caster->ToPlayer());

        // EQ cast time: the helper comes off.  Above the EQ spell checks since WoW spells count too
        if (caster != nullptr && caster->IsPlayer() == true)
            EverQuest->HandleEQCastTimeOnCast(caster->ToPlayer(), spell);

        // Research 36-X3: Lucky Strike's crit share ends, Battlemage's added cooldown, Elemental Balance spends and builds
        if (caster != nullptr && caster->IsPlayer() == true)
        {
            EverQuestMeta->HandleSpellCast(caster->ToPlayer(), spell);
            EverQuestMetaKeys::SpellCast(caster->ToPlayer(), spell);
        }

        // Death Knight talents that also reach EverQuest spells (runic power, runes, diseases and Bloodworms)
        if (caster != nullptr && caster->IsPlayer() == true)
            EverQuest->HandleEQDeathKnightTalentsOnSpellCast(caster->ToPlayer(), spell);

        // Verify it's an EQ spell that is mapped
        if (spellInfo == nullptr)
            return;
        if (spellInfo->World != MW_WORLD_NORRATH)
            return;

        // Shadow Step and Reclaim Energy act here rather than in OnPlayerSpellCast, which the core calls before the cast's last check and before it takes the
        // mana and reagents, so a cast that fails there would still have moved the caster or taken the pet
        if (caster != nullptr && caster->IsPlayer() == true)
        {
            Player* player = caster->ToPlayer();
            for (uint8 effectIndex = EFFECT_0; effectIndex < MAX_SPELL_EFFECTS; effectIndex++)
            {
                if (spellInfo->Effects[effectIndex].Effect == SPELL_EFFECT_DUMMY && spellInfo->Effects[effectIndex].MiscValue == EQ_SPELLDUMMYTYPE_SHADOWSTEP)
                {
                    EverQuest->ShadowStepPlayer(player);
                    break;
                }
            }
            if ((spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_DUMMY || (spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_APPLY_AURA && spellInfo->Effects[EFFECT_0].ApplyAuraName == SPELL_AURA_DUMMY))
                && spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_RECLAIMPET)
                EverQuest->ReclaimPetForPlayer(player, spellInfo);
            EverQuest->NotePetSummonMana(player, spell);
        }

        if (EverQuest->IsSpellAnEQSpell(spellInfo->Id) == false)
            return;
        EverQuestSpell curSpell = EverQuest->GetSpellDataForSpellID(spellInfo->Id);

        // Dragon breaths are instant like EQ, and an instant cast would mirror the breath onto the target, so the converter leaves it out of the spell's
        // own visual and it is played on the breathing creature here.  Player casters are skipped outright so the breath can never show on a player
        if (curSpell.CasterVisualKitID != 0 && caster != nullptr && caster->IsPlayer() == false)
            caster->SendPlaySpellVisual(curSpell.CasterVisualKitID);

        // A game object cast has no unit caster, and everything below acts on the caster
        if (caster == nullptr)
            return;

        // Creatures casting gate return to where they last gained aggro
        if (caster->IsCreature() == true && spell->IsTriggered() == false
            && (spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_DUMMY || (spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_APPLY_AURA && spellInfo->Effects[EFFECT_0].ApplyAuraName == SPELL_AURA_DUMMY))
            && spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_GATE)
        {
            EverQuest->TeleportCreatureToLastAggroPosition(caster->ToCreature(), spellInfo->Id);
        }

        // Handle a rolled effect failure (decided at cast start in OnSpellPrepare). Pull the entry out under the
        // lock, then apply it after release since applying casts/engages targets
        if (caster->IsPlayer())
        {
            bool hasPendingFailure = false;
            PendingSpellFailure pendingFailure;
            {
                std::lock_guard<std::mutex> lock(PendingSpellFailuresMutex);
                std::unordered_map<ObjectGuid, PendingSpellFailure>::iterator pendingFailureItr = PendingSpellFailuresByCasterGUID.find(caster->GetGUID());
                if (pendingFailureItr != PendingSpellFailuresByCasterGUID.end())
                {
                    hasPendingFailure = true;
                    pendingFailure = std::move(pendingFailureItr->second);
                    PendingSpellFailuresByCasterGUID.erase(pendingFailureItr);
                }
            }
            if (hasPendingFailure == true)
                ApplySpellFailure(caster->ToPlayer(), spellInfo->Id, pendingFailure);
        }

        // Handle any recourse
        if (curSpell.RecourseSpellID != 0)
        {
            const SpellInfo* recourseSpellInfo = sSpellMgr->GetSpellInfo(curSpell.RecourseSpellID);
            if (recourseSpellInfo == nullptr)
                return;

            // Calculate the target
            Unit* target = nullptr;
            if (recourseSpellInfo->Targets & TARGET_FLAG_UNIT)
            {
                target = spell->m_targets.GetUnitTarget();
                if (!target)
                    target = caster;
            }
            else if (recourseSpellInfo->Targets & TARGET_FLAG_DEST_LOCATION)
            {
                if (WorldLocation const* dest = spell->m_targets.GetDstPos())
                {
                    caster->CastSpell(dest->GetPositionX(), dest->GetPositionY(), dest->GetPositionZ(), curSpell.RecourseSpellID, true);
                    return;
                }
                else
                {
                    caster->CastSpell(caster->GetPositionX(), caster->GetPositionY(), caster->GetPositionZ(), curSpell.RecourseSpellID, true);
                    return;
                }
            }
            else
                target = caster;

            // Cast on the target
            if (target)
                caster->CastSpell(target, curSpell.RecourseSpellID, true);
        }       
    }

private:
    // Casts process on parallel map update threads, so guard this shared map
    std::mutex PendingSpellFailuresMutex;
    std::unordered_map<ObjectGuid, PendingSpellFailure> PendingSpellFailuresByCasterGUID;
};

void AddEverQuestAllSpellScripts()
{
    new EverQuest_AllSpellScript();
}
