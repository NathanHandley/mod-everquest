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

#include "Chat.h"
#include "Player.h"
#include "Unit.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_MetaMechanics.h"
#include "EverQuest_SpellTalentAlignment.h"

#include <cmath>

using namespace std;

// A heal over time can never take a worn heal focus, as TAKP never focuses a heal over time tick.  The core ticks both of these auras through
// ModifyHealReceived, so a spell with either is never focused, its direct part included (a worn heal focus only covers instant spells in any case)
static bool CanHealSpellTakeItemFocus(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;
    return spellInfo->HasAura(SPELL_AURA_PERIODIC_HEAL) == false && spellInfo->HasAura(SPELL_AURA_OBS_MOD_HEALTH) == false;
}

// The melee swing being worked out on this thread.  ModifyMeleeDamage isn't told which hand swung, so the swing's start records it, and the
// weapon's bane goes on once per swing (the core calls ModifyMeleeDamage again for a weapon's second damage entry)
static thread_local WeaponAttackType BanePendingAttackType = BASE_ATTACK;
static thread_local bool IsBanePending = false;

class EverQuest_UnitScript : public UnitScript
{
public:
    EverQuest_UnitScript() : UnitScript("EverQuest_UnitScript") {}

    bool OnCalculateMeleeDamage(Unit* /*attacker*/, Unit* /*victim*/, CalcDamageInfo* damageInfo) override
    {
        IsBanePending = damageInfo != nullptr;
        if (damageInfo != nullptr)
            BanePendingAttackType = damageInfo->attackType;
        return false; // Records only, the core works out the swing
    }

    // Research 38-P (CORE-QUEUE 8n's seam): a white swing's rolled outcome, before the core applies it.  Block Body and Riposte at a holder, Double
    // Attack for a holder's own swing (EverQuest_CombatSkills.cpp, where the accepted limits are: 8n's N5 script-calculated swings never come here,
    // Lane Core's N1 Dancing Rune Weapon mirror swings do)
    void OnAfterRollMeleeOutcome(Unit* attacker, Unit* victim, WeaponAttackType attType, MeleeHitOutcome& outcome, uint8& mwOutcomeFlags) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->HandleCombatSkillsOnMeleeOutcome(attacker, victim, attType, outcome, mwOutcomeFlags);
    }

    bool TryHandleBashKickStunChance(Unit* defender, Aura* aura)
    {
        if (defender == nullptr || aura == nullptr)
            return false;

        uint32 spellID = aura->GetId();
        if (EverQuest->IsSpellIDAnEQSpellID(spellID) == false)
            return false;
        if (EverQuest->IsSpellAnEQSpell(spellID) == false)
            return false;
        const EverQuestSpell& curSpell = EverQuest->GetSpellDataForSpellID(spellID);
        if (curSpell.StunUsesBashKickChance == false)
            return false;

        if (EverQuest->ShouldSuppressBashKickStunOnDefender(spellID, defender) == true)
        {
            defender->RemoveAura(aura);
            return true;
        }

        Unit* attacker = aura->GetCaster();
        if (attacker == nullptr)
            return true;

        if (attacker->isSpellBlocked(defender, aura->GetSpellInfo(), BASE_ATTACK) == true)
        {
            defender->RemoveAura(aura);
            return true;
        }

        if (EverQuest->RollBashKickStunLands(attacker, defender) == false)
        {
            defender->RemoveAura(aura);
            return true;
        }

        if (curSpell.SpellIDCastOnTargetWhenStunLands != 0)
            attacker->CastSpell(defender, curSpell.SpellIDCastOnTargetWhenStunLands, true);
        return true;
    }

    // Unprovoked creature agro onto an idle player owned pet is suppressed by making the creature read the pet as neutral
    [[nodiscard]] bool IfNormalReaction(Unit const* unit, Unit const* target, ReputationRank& repRank) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        if (EverQuest->ShouldBlockCreatureInitialAgroOnPet(unit, target) == false)
            return true;
        repRank = REP_NEUTRAL;
        return false;
    }

    void OnDamage(Unit* attacker, Unit* victim, uint32& damage) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->ProcessCreatureRetaliationOnDamage(attacker, victim);

        // Class auras: a shadow knight stores a share of the damage they take for Blood Debt
        EverQuest->HandleClassAuraShadowKnightBloodDebtOnDamage(attacker, victim, damage);

        // Divine Intervention and Death Pact
        EverQuest->HandleDeathSaveOnDamage(attacker, victim, damage);

        // Research 36-X3: Unstable Companion, a pet of a holder that falls to half health drops to 1 and blasts what is near it (every engine's damage)
        EverQuestMeta->HandleDamage(attacker, victim, damage);
    }

    void OnUnitUpdate(Unit* unit, uint32 /*diff*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // A mana drain tick strips a mesmerize with no hook of its own, so note where the drains on a mesmerized unit stand before they tick
        EverQuest->SnapshotMesmerizeDrainTicksOnUnitUpdate(unit);
    }

    void OnUnitEnterCombat(Unit* unit, Unit* victim) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (unit == nullptr || victim == nullptr)
            return;
        Creature* creature = unit->ToCreature();
        if (creature == nullptr)
            return;

        // Record (do not act on) a zone vertical agro violation before the social call, so a blocked pull does not seed a chain
        EverQuest->MarkCreatureAgroZBlockOnEngage(creature, victim);

        EverQuest->ApplyScaledCreatureSocialAggroOnEngage(creature, victim);

        // Enter combat emotes skip pets (like TAKP's EnterCombat DoNPCEmote)
        if (creature->IsPet() == false && creature->IsControlledByPlayer() == false)
            EverQuest->DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ENTERCOMBAT, victim);

        uint32 mapID = creature->GetMapId();
        if (mapID >= EverQuest->ConfigSystemMapDBCIDMin && mapID <= EverQuest->ConfigSystemMapDBCIDMax)
        {
            EverQuest->StoreCreatureAggroPosition(creature);
            EverQuest->ProcessKillSpawnsForCreatureEvent(creature, victim, EQ_KILLSPAWN_TRIGGER_COMBAT);
        }
    }

    void OnUnitDeath(Unit* unit, Unit* killer) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (unit == nullptr)
            return;

        // Unit::Kill calls this last, after every kill reward has been paid, so the last rewarded member's reputation watch ends here
        EverQuest->DisarmAdventurerKillReputationWatch();

        EverQuest->ClearPvPSnareDiminishingReturnState(unit);

        // The killer is only knowable here, and the corpse flag the core leaves behind cannot tell a real player kill from a self inflicted one, so record which it was before the experience loss at spirit release has to decide
        if (Player* deadPlayer = unit->ToPlayer())
        {
            EverQuest->RecordDeathKillerKindForPlayer(deadPlayer, killer);
            return;
        }

        Creature* creature = unit->ToCreature();
        if (creature == nullptr)
            return;
        uint32 mapID = creature->GetMapId();
        if (mapID < EverQuest->ConfigSystemMapDBCIDMin || mapID > EverQuest->ConfigSystemMapDBCIDMax)
            return;

        EverQuest->BindRaidInstanceOnCreatureKill(creature, killer);
        EverQuest->QueueWorldBossKillAnnouncement(creature, killer);

        // TAKP fires 'OnDeath' at death and 'AfterDeath' right after the corpse forms, so both fire here in order
        EverQuest->DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONDEATH, killer);
        EverQuest->DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_AFTERDEATH, killer);
        if (killer != nullptr && killer != unit && killer->IsCreature() == true)
        {
            Creature* killerCreature = killer->ToCreature();
            if (killerCreature->IsPet() == false && killerCreature->IsControlledByPlayer() == false)
                EverQuest->DoCreatureEmoteEvent(killerCreature, EQ_CREATURE_EMOTE_EVENT_KILLEDNPC, creature);
        }

        EverQuest->RemoveCreatureCrowdControlAurasFromPlayersOnDeath(creature);

        // The respawn is rolled first, as a persistent despawn row holds a raid gate down until exactly this creature's respawn
        EverQuest->ApplyRaidBossRespawnVariance(creature);
        EverQuest->ProcessKillSpawnsForCreatureEvent(creature, killer, EQ_KILLSPAWN_TRIGGER_DEATH);
        EverQuest->ProcessTriggeredQuestKillSpawnsForCreatureDeath(creature, killer);
        EverQuest->ProcessCycleSpawnForCreatureDeath(creature);
    }

    void OnUnitEnterEvadeMode(Unit* unit, uint8 /*evadeReason*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (unit == nullptr)
            return;
        Creature* creature = unit->ToCreature();
        if (creature == nullptr)
            return;
        uint32 mapID = creature->GetMapId();
        if (mapID < EverQuest->ConfigSystemMapDBCIDMin || mapID > EverQuest->ConfigSystemMapDBCIDMax)
            return;

        // Note: SmartAI creatures never trigger this hook (SmartAI::EnterEvadeMode skips CreatureAI::EnterEvadeMode), which is why UpdateCreatureKillSpawnCombatWatch has the evade/ooc timer and kill spawn triggers
        if (creature->IsPet() == false && creature->IsControlledByPlayer() == false)
            EverQuest->DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_LEAVECOMBAT, nullptr);

        // When a creature evades, let the player break charm so they aren't stuck
        Unit* charmed = creature->GetCharm();
        if (charmed == nullptr || charmed->IsPlayer() == false)
            return;
        charmed->RemoveCharmAuras();
    }

    void OnAuraApply(Unit* unit, Aura* aura) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (unit == nullptr || aura == nullptr)
            return;

        // Keep caster snapshotted amounts (spell power, focus, caster level) from being wiped when the character logs out and back in
        EverQuest->PreserveEQAuraAmountsThroughSaveAndLoadOnAuraApply(aura);

        // A purging immunity (PvP trinket, Divine Shield) has already stripped any mesmerize by the time this runs, so this is where it gets named
        EverQuest->ResolvePendingMesmerizeRemovalsOnAuraApply(unit, aura);

        // Crouching stops the swing and any cast, and keeps the player from attacking or casting until they stand
        EverQuest->HandleCrouchAuraApply(unit, aura);

        if (EverQuest->ConfigDazeEnabledInEQZones == false && aura->GetId() == EQ_DAZE_SPELL_ID)
        {
            uint32 mapID = unit->GetMapId();
            if (mapID >= EverQuest->ConfigSystemMapDBCIDMin && mapID <= EverQuest->ConfigSystemMapDBCIDMax)
            {
                unit->RemoveAura(aura);
                return;
            }
        }

        if (TryHandleBashKickStunChance(unit, aura) == true)
            return;

        // An EverQuest charm that got past the strip before landing still has no hold in pvp
        if (EverQuest->IsPvPEQCharmAuraApplication(unit, aura) == true)
        {
            unit->RemoveAura(aura);
            return;
        }

        // Chained crowd control should fall off if it's at limit
        if (EverQuest->HandlePvPChainedCrowdControlDiminishingReturnsOnAuraApply(unit, aura) == true)
        {
            unit->RemoveAura(aura);
            return;
        }

        // Same for snare
        if (EverQuest->HandlePvPSnareDiminishingReturnsOnAuraApply(unit, aura) == true)
        {
            unit->RemoveAura(aura);
            return;
        }

        // Creature stun, fear, charm or mesmerize on a player: start the player's immunity to it, or take it back off if they already are
        if (EverQuest->HandleCreatureLossOfControlOnPlayerAuraApply(unit, aura) == true)
        {
            unit->RemoveAura(aura);
            return;
        }

        EverQuest->TrackEQHasteAurasAndEnforceCapOnAuraApply(unit, aura);

        // Raw attack power buffs do not add together, only the strongest one on the unit applies
        EverQuest->TrackAttackPowerAurasAndEnforceHighestOnlyOnAuraApply(unit, aura);

        // Slows needs to be weaker on boss creatures
        EverQuest->ApplyEQSlowBossReductionOnAuraApply(unit, aura);

        // A class's highest crowd control (no level cap) still doesn't take on raid bosses and minibosses, which chained stuns only meet here
        if (EverQuest->IsSpellBlockedOnRaidBossTarget(aura->GetId(), unit, aura->GetCaster()) == true)
        {
            Unit* ccAuraCaster = aura->GetCaster();
            bool isSilentFailure = EverQuest->IsCastingWeaponProcSpell() == true;
            unit->RemoveAura(aura);
            if (isSilentFailure == false && ccAuraCaster != nullptr && ccAuraCaster->IsPlayer() == true)
                ChatHandler(ccAuraCaster->ToPlayer()->GetSession()).PSendSysMessage("Your target is immune to your spell.");
            return;
        }

        if (EverQuest->IsSpellBlockedByMaxCreatureTargetLevel(aura->GetId(), unit, aura->GetCaster()) == true)
        {
            // Weapon proc stuns (like Holy Shock) fail on nearly every high level creature, so they fail silently.  Check mechanic since mez is also a ModStun aura
            bool isStun = (aura->GetSpellInfo()->GetAllEffectsMechanicMask() & (1ULL << MECHANIC_STUN)) != 0;
            bool isSilentFailure = isStun == true && EverQuest->IsCastingWeaponProcSpell() == true;

            Unit* ccAuraCaster = aura->GetCaster();
            unit->RemoveAura(aura);
            if (isSilentFailure == false && ccAuraCaster != nullptr && ccAuraCaster->IsPlayer() == true)
                ChatHandler(ccAuraCaster->ToPlayer()->GetSession()).PSendSysMessage("Your target is too high of a level for your spell to affect.");
            return;
        }

        // Bard fear songs re-land their fear every pulse, so they diminish against creatures the way the core already diminishes fear against players
        if (EverQuest->ApplyBardSongFearDiminishingReturnsOnAuraApply(unit, aura) == true)
        {
            unit->RemoveAura(aura);
            return;
        }

        // Damage over time stacks per caster, but the rest of what those spells do only counts once
        EverQuest->EnforcePerCasterDoTCopyRulesOnAuraApply(unit, aura);

        // ModFaction (Alliance line) auras landing on creatures grant the caster a temporary reputation bonus with the creature's faction
        if (unit->IsCreature() == true)
            EverQuest->HandleModFactionAuraApplyOnCreature(unit->ToCreature(), aura);

        if (!unit->IsPlayer())
            return;

        Player* player = unit->ToPlayer();
        uint32 spellID = aura->GetId();

        // Last line of defense against a levitating object model, which crashes the client.  
        if (EverQuest->IsLevitationBlockedByIllusionObjectForm(aura->GetSpellInfo(), player) == true || EverQuest->IsIllusionObjectFormBlockedByLevitation(spellID, player) == true)
        {
            player->RemoveAura(aura);
            return;
        }

        // The core transform has already set the illusion model by now, so swap in the gear-matched version
        if (EverQuest->IsIllusionFormSpell(spellID) == true)
            EverQuest->ApplyIllusionGearDisplayOnFormAuraApply(player, spellID);

        // Object based illusion forms (Minor Illusion, Illusion: Tree) copy a real object out of the zone instead of wearing the form's own fallback model
        EverQuest->ApplyIllusionObjectDisplayOnFormAuraApply(player, spellID);

        // Shrink and Grow resize from 1 in the core, so an illusion worn at its own size takes them on right away
        if (EverQuest->IsSpellASizeChangeSpell(aura->GetSpellInfo()) == true)
            EverQuest->RefreshIllusionGearDisplayForPlayer(player);

        // Illusion forms change how factions perceive the player
        if (EverQuest->GetSpellDataForSpellID(spellID).IllusionFormEQRaceID != 0)
            EverQuest->RecalculateTemporaryFactionReactionsForPlayer(player);

        // A Shaman turning Warspirit on gives up the vigor they gave themself by healing
        EverQuest->HandleClassAuraShamanWarspiritApply(player, aura);

        // A Shadow Knight turning Spellsword's Focus on gives up a readied edge
        EverQuest->HandleClassAuraShadowKnightFocusApply(player, aura);

        // A silence landed by anyone else (a player, their pet or a creature) stops this player's oldest running song
        EverQuest->CancelBardSongsOnPvPSilenceAuraApply(player, aura);

        if (EverQuest->IsSpellAnEQBardSong(spellID) == true && EverQuest->ConfigBardMaxConcurrentSongs != 0)
        {
            // Only the lookup needs the lock; the queue itself is only touched by this player's own thread
            deque<uint32>* queue = nullptr;
            {
                std::lock_guard<std::mutex> lock(EverQuest->RuntimeStateMutex);
                queue = &EverQuest->PlayerCasterConcurrentBardSongs[player->GetGUID()];
            }

            // Refresh the cast
            auto it = std::find(queue->begin(), queue->end(), spellID);
            if (it != queue->end())
                queue->erase(it);
            queue->push_back(spellID);

            // Enforce a limit
            while (queue->size() > EverQuest->ConfigBardMaxConcurrentSongs)
            {
                uint32 oldest = queue->front();
                queue->pop_front();
                player->RemoveAurasDueToSpell(oldest);
            }
        }
    }

    void OnAuraRemove(Unit* unit, AuraApplication* aurApp, AuraRemoveMode mode) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (unit == nullptr)
            return;

        if (aurApp != nullptr && aurApp->GetBase() != nullptr)
        {
            EverQuest->UntrackEQHasteAurasAndEnforceCapOnAuraRemove(unit, aurApp->GetBase());
            EverQuest->UntrackAttackPowerAurasAndEnforceHighestOnlyOnAuraRemove(unit, aurApp->GetBase());

            // Losing a copy of a per caster damage over time spell hands its one-time effects to a copy that's left
            EverQuest->EnforcePerCasterDoTCopyRulesOnAuraRemove(unit, aurApp->GetBase());

            // A Shaman turning Warspirit off loses the vigor it built
            EverQuest->HandleClassAuraShamanWarspiritRemove(unit, aurApp->GetBase());

            // A Ranger clicking Ranger's Focus off (rather than casting it off, which the toggle check handles) gets the same Ranger's Reflex and cooldown
            if (mode == AURA_REMOVE_BY_CANCEL && unit->IsPlayer() == true && aurApp->GetBase()->GetId() == EverQuest->GetClassAuraSpellID(EQ_CLASSAURA_SPELL_RANGER_FOCUS))
                EverQuest->HandleClassAuraRangerFocusDeactivate(unit->ToPlayer());

            // Research 36-X6: the same for the EverQuest AA Ranger's Focus
            if (mode == AURA_REMOVE_BY_CANCEL && unit->IsPlayer() == true)
                EverQuestAA->HandleHandBuiltAuraCancel(unit->ToPlayer(), aurApp->GetBase()->GetId());

            // Standing up from a crouch lets the player attack and cast again, and a crouched player stays unable to when a real pacify or silence ends
            EverQuest->HandleCrouchAuraRemove(unit, aurApp->GetBase());

            // Tell whoever cast a mesmerize who broke it, whether by damage, a mana drain, a dispel or a purging immunity
            EverQuest->NotifyCasterOfBrokenMesmerize(unit, aurApp, mode);
        }

        // A fading ModFaction (Alliance line) aura takes the caster's temporary reputation bonus with it
        if (unit->IsCreature() == true && aurApp != nullptr && aurApp->GetBase() != nullptr)
            EverQuest->HandleModFactionAuraRemoveFromCreature(unit->ToCreature(), aurApp);

        if (unit->IsPlayer())
        {
            if (aurApp == nullptr)
                return;
            if (aurApp->GetBase() == nullptr)
                return;

            EverQuest->HandleIllusionFormAuraRemove(unit->ToPlayer(), aurApp->GetBase()->GetId());

            // A parry discipline's stand-in dodge goes with it, and one ending early frees the others' icons
            EverQuest->RemoveDisciplineStandInsOnAuraRemove(unit->ToPlayer(), aurApp->GetBase(), mode);

            // Tell the player which spell a dispel just took off of them, if they asked to be told
            if (mode == AURA_REMOVE_BY_ENEMY_SPELL)
                EverQuest->NotifyPlayerOfDispelledAura(unit->ToPlayer(), aurApp);

            // Leaving a shapeshift form uncovers the illusion, so put the gear-matched illusion display back (the core has already restored the base transform model by this point)
            // Losing Shrink or Grow puts an illusion back at its own size (with any size auras still on)
            if (aurApp->GetBase()->GetSpellInfo() != nullptr && EverQuest->IsSpellASizeChangeSpell(aurApp->GetBase()->GetSpellInfo()) == true)
                EverQuest->RefreshIllusionGearDisplayForPlayer(unit->ToPlayer());

            if (aurApp->GetBase()->GetSpellInfo() != nullptr && aurApp->GetBase()->GetSpellInfo()->HasAura(SPELL_AURA_MOD_SHAPESHIFT) == true)
            {
                EverQuest->RefreshIllusionGearDisplayForPlayer(unit->ToPlayer());
                EverQuest->RefreshIllusionObjectDisplayForPlayer(unit->ToPlayer());
            }

            // Dropping an illusion form restores how factions naturally perceive the player
            if (EverQuest->GetSpellDataForSpellID(aurApp->GetBase()->GetId()).IllusionFormEQRaceID != 0)
                EverQuest->RecalculateTemporaryFactionReactionsForPlayer(unit->ToPlayer());

            if (EverQuest->IsSpellIDAnEQSpellID(aurApp->GetBase()->GetId()) == false)
                return;
            if (aurApp->GetBase()->GetEffect(0) == nullptr)
                return;
            if (aurApp->GetBase()->GetEffect(0)->GetAuraType() != SPELL_AURA_DUMMY && aurApp->GetBase()->GetEffect(0)->GetAuraType() != SPELL_AURA_PERIODIC_DUMMY)
                return;

            // A translocate waits for its aura to run out, then goes where a gate does (and fails as a gate does with no bind in Norrath)
            if (mode == AURA_REMOVE_BY_EXPIRE && aurApp->GetBase()->GetEffect(0)->GetMiscValue() == EQ_SPELLDUMMYTYPE_TRANSLOCATETOBIND)
            {
                EverQuest->SendPlayerToEQBindHome(unit->ToPlayer());
                return;
            }

            // Handle gate and hearthstone recall
            if (mode == AURA_REMOVE_BY_CANCEL && aurApp->GetBase()->GetEffect(0)->GetMiscValue() == EQ_SPELLDUMMYTYPE_GATE)
            {
                EverQuest->SendPlayerToTether(unit->ToPlayer(), EQ_TETHER_TYPE_GATE);
                return;
            }
            if (mode == AURA_REMOVE_BY_CANCEL && aurApp->GetBase()->GetEffect(0)->GetMiscValue() == EQ_SPELLDUMMYTYPE_HEARTHSTONETETHER)
            {
                EverQuest->SendPlayerToTether(unit->ToPlayer(), EQ_TETHER_TYPE_HEARTHSTONE);
                return;
            }

            // Handle bard songs
            uint32 spellID = aurApp->GetBase()->GetId();
            if (EverQuest->IsSpellAnEQBardSong(spellID) == true)
            {
                Player* player = unit->ToPlayer();

                // Concurrence restrict
                if (EverQuest->ConfigBardMaxConcurrentSongs != 0)
                {
                    deque<uint32>* queue = nullptr;
                    {
                        std::lock_guard<std::mutex> lock(EverQuest->RuntimeStateMutex);
                        auto queueIt = EverQuest->PlayerCasterConcurrentBardSongs.find(player->GetGUID());
                        if (queueIt != EverQuest->PlayerCasterConcurrentBardSongs.end())
                            queue = &queueIt->second;
                    }
                    if (queue != nullptr)
                    {
                        auto it = std::find(queue->begin(), queue->end(), spellID);
                        if (it != queue->end())
                            queue->erase(it);
                    }
                }
            }
        }
    }

    void ModifyPeriodicDamageAurasTick(Unit* target, Unit* attacker, uint32& damage, SpellInfo const* spellInfo) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (attacker == nullptr || spellInfo == nullptr)
            return;
        if (damage == 0)
            return;

        uint32 spellID = spellInfo->Id;

        // Research 36-X3: a channel's ticks are paid the Elemental Balance price of its cast
        EverQuestMeta->ModifyPeriodicDamage(target, attacker, damage, spellInfo);

        // A worn focus adds to the caster's periodic damage.  The same hook carries periodic heals, so a spell that does both only counts as damage on a non-friendly target,
        // as with the creature multiplier below
        if (target != nullptr && EverQuestSpellTalentAlignment::DoesSpellInfoDealPeriodicDamage(spellInfo) == true && attacker->IsFriendlyTo(target) == false
            && EverQuest->IsSpellDamageFixed(spellID) == false)
        {
            int32 focusedDamage = int32(damage);
            EverQuest->ApplyItemFocusToSpellAmount(attacker, EQ_ITEM_FOCUS_TYPE_DAMAGE, spellInfo, focusedDamage);
            damage = uint32(focusedDamage);
        }

        // Per creature hand tuned spell damage (bosses mostly).  This hook also carries periodic heal ticks, which must not scale, so the spell has to be a periodic damage one landing on a non-friendly target
        if (target != nullptr && EverQuestSpellTalentAlignment::DoesSpellInfoDealPeriodicDamage(spellInfo) == true && attacker->IsFriendlyTo(target) == false)
        {
            float creatureSpellDamageMultiplier = EverQuest->GetCreatureSpellDamageMultiplier(attacker, spellInfo);
            if (creatureSpellDamageMultiplier != 1.0f)
                damage = uint32(std::round(float(damage) * creatureSpellDamageMultiplier));
        }

        // A life-for-mana spell takes exactly what its tooltip says off its caster, so none of the adds below may touch it
        if (EverQuest->IsSpellDamageFixed(spellID) == true)
            return;

        // Class auras: the Ranger's Compound Injury mark, the Paladin's double damage against undead and demons and the Necromancer's marks (any spell, EQ or WoW)
        EverQuest->ApplyClassAuraPeriodicTickMods(target, attacker, damage, spellInfo);

        if (EverQuest->IsSpellAnEQSpell(spellID) == false)
            return;

        uint32 boostPercent = EverQuest->CalculateSpellFocusBoostValue(attacker, spellID);
        if (boostPercent != 0)
        {
            // Rounding is to match the non-periodic focus boost behavior
            damage = uint32(std::ceil((float)damage * (1.0f + (float)boostPercent / 100.0f)));
        }

        // Also called for periodic heal ticks
        if (EverQuest->ConfigSpellTalentAlignmentEnabled == true && target != nullptr && attacker->IsPlayer() == true && EverQuestSpellTalentAlignment::DoesSpellInfoDealPeriodicDamage(spellInfo) == true)
        {
            // Warlock "Death's Embrace" boosts periodic Shadow damage against low health targets too
            int32 deathsEmbracePercent = GetDeathsEmbraceDamagePercent(target, attacker, spellInfo);
            if (deathsEmbracePercent > 0)
                damage += (damage * uint32(deathsEmbracePercent)) / 100;

            // Warlock "Soul Siphon" boosts the periodic ticks of EverQuest lifetap spells too (the heal follows the damage)
            int32 soulSiphonPercent = GetSoulSiphonDamagePercent(target, attacker, spellInfo);
            if (soulSiphonPercent > 0)
                damage += (damage * uint32(soulSiphonPercent)) / 100;

            // Death Knight "Morbidity" boosts the periodic ticks of EverQuest lifetap spells too (the heal follows the damage)
            int32 morbidityPercent = GetMorbidityDamagePercent(target, attacker, spellInfo);
            if (morbidityPercent > 0)
                damage += (damage * uint32(morbidityPercent)) / 100;

            // Priest "Mind Melt" lets EverQuest Holy and Shadow damage over time spells critically tick (priest talents align to Holy, the Cleric school, and Shadow).  A family 0 spell can never satisfy the aura that normally enables
            // periodic crits, so the roll happens here (the spell school's crit + the talent bonus).  Spells that can not crit (damage a caster deals to itself) never roll
            if ((spellInfo->SchoolMask & (SPELL_SCHOOL_MASK_HOLY | SPELL_SCHOOL_MASK_SHADOW)) != 0 && spellInfo->HasAttribute(SPELL_ATTR2_CANT_CRIT) == false)
            {
                AuraEffect const* mindMeltEffect = attacker->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_PRIEST_MIND_MELT_RANK1, EFFECT_1);
                if (mindMeltEffect != nullptr)
                {
                    uint32 critSchool = (spellInfo->SchoolMask & SPELL_SCHOOL_MASK_SHADOW) != 0 ? uint32(SPELL_SCHOOL_SHADOW) : uint32(SPELL_SCHOOL_HOLY);
                    float critChance = attacker->ToPlayer()->GetFloatValue(static_cast<uint16>(PLAYER_SPELL_CRIT_PERCENTAGE1 + critSchool))
                        + float(mindMeltEffect->GetAmount());
                    if (roll_chance_f(critChance) == true)
                        damage += damage / 2;
                }
            }

            // Warlock "Pandemic" grants EverQuest Shadow damage over time spells the same manual critical ticks, at the player's Shadow crit plus "Malediction"'s bonus, with Pandemic's increased critical damage (the base spell
            // critical bonus of half the damage, raised by Pandemic's percent).  Spells that can not crit never roll
            if ((spellInfo->SchoolMask & SPELL_SCHOOL_MASK_SHADOW) != 0 && spellInfo->HasAttribute(SPELL_ATTR2_CANT_CRIT) == false)
            {
                AuraEffect const* pandemicEffect = attacker->GetAuraEffect(EQ_SPELL_ID_WARLOCK_PANDEMIC, EFFECT_0);
                if (pandemicEffect != nullptr)
                {
                    float critChance = attacker->ToPlayer()->GetFloatValue(static_cast<uint16>(PLAYER_SPELL_CRIT_PERCENTAGE1) + SPELL_SCHOOL_SHADOW);
                    AuraEffect const* maledictionEffect = attacker->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_WARLOCK_MALEDICTION_RANK1, EFFECT_0);
                    if (maledictionEffect != nullptr)
                        critChance += float(maledictionEffect->GetAmount());
                    if (roll_chance_f(critChance) == true)
                    {
                        uint32 criticalBonus = damage / 2;
                        criticalBonus += (criticalBonus * uint32(pandemicEffect->GetAmount())) / 100;
                        damage += criticalBonus;
                    }
                }
            }
        }
    }

    void ModifyHealReceived(Unit* target, Unit* healer, uint32& heal, SpellInfo const* spellInfo) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        ApplyTalentHealingMods(target, healer, heal, spellInfo);

        // 34-A5 group E: First Aid on a bandage's tick, the bandager's value (the core hands the caster over as 'healer' on a periodic heal)
        EverQuestAA->ApplyAAFirstAid(healer, heal, spellInfo);

        // A worn focus adds to the healer's own direct heals.  The core passes the caster as 'target' on a direct heal (Unit::HealBySpell)
        if (CanHealSpellTakeItemFocus(spellInfo) == true)
        {
            int32 focusedHeal = int32(heal);
            EverQuest->ApplyItemFocusToSpellAmount(target, EQ_ITEM_FOCUS_TYPE_HEALING, spellInfo, focusedHeal);
            heal = uint32(focusedHeal);
        }

        // A buff that raises maximum health never heals for more than it raised it, so this comes after everything that grows the heal.  The core hands over the
        // unit doing the healing as 'target'
        EverQuest->ClampHealToSpellMaximumHealthIncrease(target, heal, spellInfo);
    }

    void ApplyTalentHealingMods(Unit* target, Unit* healer, uint32& heal, SpellInfo const* spellInfo)
    {
        if (EverQuest->ConfigSpellTalentAlignmentEnabled == false)
            return;
        if (target == nullptr || healer == nullptr || spellInfo == nullptr || heal == 0)
            return;
        if (EverQuest->IsSpellAnEQSpell(spellInfo->Id) == false)
            return;

        // A fixed heal (Mark of Karn's copy of the Judgement of Light heal) hands back exactly its share of health, so no talent may grow it
        if (EverQuest->IsSpellDamageFixed(spellInfo->Id) == true)
            return;

        // Priest "Improved Vampiric Embrace" also boosts the health returned by EverQuest lifetap spells with only the healing side is boosted here
        if (target->IsPlayer() == true && EverQuestSpellTalentAlignment::DoesSpellInfoLeech(spellInfo) == true)
        {
            AuraEffect const* improvedVampiricEmbraceEffect = target->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_PRIEST_IMPROVED_VAMPIRIC_EMBRACE_RANK1, EFFECT_0);
            if (improvedVampiricEmbraceEffect != nullptr)
                heal += (heal * uint32(improvedVampiricEmbraceEffect->GetAmount())) / 100;
        }

        // For Priest "Improved Flash Heal"
        if (EverQuestSpellTalentAlignment::DoesSpellInfoDealDirectHeal(spellInfo) == true && EverQuestSpellTalentAlignment::DoesSpellInfoDealPeriodicHeal(spellInfo) == false)
        {
            Unit* healCaster = target;
            Unit* healedUnit = healer;
            if (healCaster->IsPlayer() == true && healedUnit->GetHealthPct() <= 50.0f)
            {
                AuraEffect const* improvedFlashHealEffect = healCaster->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_PRIEST_IMPROVED_FLASH_HEAL_RANK1, EFFECT_0);
                if (improvedFlashHealEffect != nullptr && roll_chance_i(improvedFlashHealEffect->GetAmount()) == true)
                    heal += heal / 2;
            }
        }
    }

    uint32 GetEverQuestShadowDoTCountOnTarget(Unit* target, Unit* attacker)
    {
        uint32 shadowDoTCount = 0;
        Unit::AuraApplicationMap const& targetAuraMap = target->GetAppliedAuras();
        for (Unit::AuraApplicationMap::const_iterator iter = targetAuraMap.begin(); iter != targetAuraMap.end(); ++iter)
        {
            if (iter->second == nullptr)
                continue;
            Aura const* aura = iter->second->GetBase();
            if (aura == nullptr || aura->GetCasterGUID() != attacker->GetGUID())
                continue;
            SpellInfo const* auraSpellInfo = aura->GetSpellInfo();
            if (EverQuest->IsSpellAnEQSpell(auraSpellInfo->Id) == false)
                continue;
            if ((auraSpellInfo->SchoolMask & SPELL_SCHOOL_MASK_SHADOW) == 0)
                continue;
            if (EverQuestSpellTalentAlignment::DoesSpellInfoDealPeriodicDamage(auraSpellInfo) == false)
                continue;
            shadowDoTCount++;
        }
        return shadowDoTCount;
    }

    int32 GetSoulSiphonDamagePercent(Unit* target, Unit* attacker, SpellInfo const* spellInfo)
    {
        if (EverQuestSpellTalentAlignment::DoesSpellInfoLeech(spellInfo) == false)
            return 0;
        AuraEffect const* soulSiphonStepEffect = attacker->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_WARLOCK_SOUL_SIPHON_RANK1, EFFECT_0);
        if (soulSiphonStepEffect == nullptr)
            return 0;
        int32 modPercent = int32(GetEverQuestShadowDoTCountOnTarget(target, attacker)) * soulSiphonStepEffect->GetAmount();
        if (modPercent <= 0)
            return 0;
        AuraEffect const* soulSiphonCapEffect = attacker->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_WARLOCK_SOUL_SIPHON_RANK1, EFFECT_1);
        if (soulSiphonCapEffect != nullptr && modPercent > soulSiphonCapEffect->GetAmount())
            modPercent = soulSiphonCapEffect->GetAmount();
        return modPercent;
    }

    // Death Knight "Morbidity" raises Death Coil's damage and healing.  An EverQuest lifetap is the closest match, and its heal is taken from the damage, so raising
    // the damage raises both
    int32 GetMorbidityDamagePercent(Unit* target, Unit* attacker, SpellInfo const* spellInfo)
    {
        if (target == attacker || EverQuestSpellTalentAlignment::DoesSpellInfoLeech(spellInfo) == false)
            return 0;
        AuraEffect const* morbidityEffect = attacker->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_DK_MORBIDITY_RANK1, EFFECT_0);
        if (morbidityEffect == nullptr)
            return 0;
        return morbidityEffect->GetAmount();
    }

    int32 GetDeathsEmbraceDamagePercent(Unit* target, Unit* attacker, SpellInfo const* spellInfo)
    {
        if ((spellInfo->SchoolMask & SPELL_SCHOOL_MASK_SHADOW) == 0)
            return 0;
        // Damage a caster deals to itself (Harmshield, life-for-mana spells) is never boosted
        if (target == attacker)
            return 0;
        if (target->HealthBelowPct(35) == false)
            return 0;
        AuraEffect const* deathsEmbraceEffect = attacker->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_WARLOCK_DEATHS_EMBRACE_RANK1, EFFECT_1);
        if (deathsEmbraceEffect == nullptr)
            return 0;
        return deathsEmbraceEffect->GetAmount();
    }

    void TryApplyBashKickStunForbearanceOnSuppressedStun(Unit* defender, Unit* attacker, SpellInfo const* spellInfo)
    {
        if (EverQuest->ShouldSuppressBashKickStunOnDefender(spellInfo->Id, defender) == false)
            return;
        // A combat skill whose stun never lands (Dragon Punch without Silentfist, research 38-B; Hard Kick from anyone but a Warrior of 55 or more, 38-K) gives no
        // Forbearance either, nor does one that hits a target already holding it (38-K: no refresh, as Bash is refused there)
        if (EverQuest->IsEQCombatSkillStunStripped(spellInfo, attacker) == true || EverQuest->IsEQCombatSkillStunBlockedOnTarget(spellInfo, defender) == true)
            return;
        uint32 forbearanceSpellID = EverQuest->GetSpellDataForSpellID(spellInfo->Id).SpellIDCastOnTargetWhenStunLands;
        if (forbearanceSpellID == 0)
            return;
        attacker->CastSpell(defender, forbearanceSpellID, true);
    }

    // Only fires for direct spell damage, periodic runs through ModifyPeriodicDamageAurasTick above
    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (target == nullptr || attacker == nullptr || spellInfo == nullptr)
            return;

        TryApplyBashKickStunForbearanceOnSuppressedStun(target, attacker, spellInfo);

        // EverQuest combat skills (research 38-B): the optional Flying Kick floor and the "Monk attack landed" call.  Before the fixed damage return below
        EverQuest->ApplyCombatSkillSpellDamageRules(target, attacker, damage, spellInfo);

        // Per creature hand tuned spell damage (bosses mostly)
        if (damage > 0)
        {
            float creatureSpellDamageMultiplier = EverQuest->GetCreatureSpellDamageMultiplier(attacker, spellInfo);
            if (creatureSpellDamageMultiplier != 1.0f)
                damage = int32(std::round(float(damage) * creatureSpellDamageMultiplier));
        }

        // A life-for-mana spell takes exactly what its tooltip says off its caster, so none of the adds below may touch it
        if (EverQuest->IsSpellDamageFixed(spellInfo->Id) == true)
            return;

        // A spell that hits with a weapon carries that weapon's bane damage
        if (damage > 0)
            damage += int32(EverQuest->GetSpellWeaponBaneDamage(attacker, target, spellInfo));

        // A worn focus adds to the caster's own spells
        EverQuest->ApplyItemFocusToSpellAmount(attacker, EQ_ITEM_FOCUS_TYPE_DAMAGE, spellInfo, damage);

        // Class auras: the Ranger's Compound Injury mark, the Paladin's double damage against undead and demons, the Necromancer's marks and the Druid's impaired target bonus (any spell, EQ or WoW)
        EverQuest->ApplyClassAuraDirectSpellDamageMods(target, attacker, damage, spellInfo);

        // EverQuest AA (34-A5 group C): Archery Mastery on a ranged attack, Chaotic Stab's Backstab bonus
        EverQuestAA->ApplyAASpellDamageScripts(target, attacker, damage, spellInfo);
        // Research 36-X3: Elemental Balance's payout, and Continued Suffering for a physical single-target ability or a ranged autoattack
        EverQuestMeta->ModifyDirectSpellDamage(target, attacker, damage, spellInfo);

        // Compound Injury stacks only after the hit above was paid from the stacks already there, same as a melee swing.  Autoshots, abilities and spells, the ranger's or their pet's
        if (damage > 0)
        {
            EverQuest->HandleClassAuraRangerDirectDamage(attacker, target, spellInfo);

            // A Shaman's ranged autoattack (Auto Shot, Shoot, Throw) extends a damage over time effect the same as a melee swing
            if (spellInfo->IsAutoRepeatRangedSpell() == true)
                EverQuest->HandleClassAuraShamanStrike(attacker, target);
        }

        if (EverQuest->ConfigSpellTalentAlignmentEnabled == false)
            return;
        if (damage <= 0)
            return;
        if (attacker->IsPlayer() == false)
            return;
        if (EverQuest->IsSpellAnEQSpell(spellInfo->Id) == false)
            return;

        // Mage "Torment the Weak"
        AuraEffect const* tormentTheWeakEffect = attacker->GetAuraEffectOfRankedSpell(EQ_SPELL_ID_MAGE_TORMENT_THE_WEAK_RANK1, EFFECT_0);
        if (tormentTheWeakEffect != nullptr && target->HasAuraWithMechanic((1 << MECHANIC_SNARE) | (1 << MECHANIC_SLOW_ATTACK)) == true)
            damage += (damage * tormentTheWeakEffect->GetAmount()) / 100;

        // Warlock "Death's Embrace"
        int32 deathsEmbracePercent = GetDeathsEmbraceDamagePercent(target, attacker, spellInfo);
        if (deathsEmbracePercent > 0)
            damage += (damage * deathsEmbracePercent) / 100;

        // Warlock "Soul Siphon"
        int32 soulSiphonPercent = GetSoulSiphonDamagePercent(target, attacker, spellInfo);
        if (soulSiphonPercent > 0)
            damage += (damage * soulSiphonPercent) / 100;

        // Death Knight "Morbidity"
        int32 morbidityPercent = GetMorbidityDamagePercent(target, attacker, spellInfo);
        if (morbidityPercent > 0)
            damage += (damage * morbidityPercent) / 100;
    }

    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (target == nullptr)
            return;
        if (attacker == nullptr)
            return;

        // This swing's hand, and whether it is a creature's off-hand round (swung as BASE_ATTACK), read before the extra attacks below run their own swings on this thread
        WeaponAttackType swingAttackType = BanePendingAttackType;
        bool isOffHandRoundSwing = EverQuest->IsCreatureOffHandRoundInProgress();

        // Some creatures double/triple attack and off-hand attack
        EverQuest->TryDoCreatureEQMeleeExtraAttacks(attacker, target);

        // An enraged creature ripostes frontal melee
        EverQuest->TryDoCreatureEnrageRiposteCounter(target, attacker);

        // Rampage and wild rampage swings can carry a damage percent modifier
        EverQuest->ApplyCreatureCombatAbilityDamageMod(attacker, damage);

        // Open world raid bosses hit harder than their instanced copies
        EverQuest->ApplyWorldBossMeleeDamageMultiplier(attacker, damage);

        // An EverQuest Disarm (research 38-B) cuts a creature's main-hand swings while its debuff holds
        if (isOffHandRoundSwing == false)
            EverQuest->ApplyCombatSkillDisarmMeleeDamageCut(attacker, swingAttackType, damage);

        // A weapon's bane damage against its creature type, which is part of the weapon's damage so the class auras below count it too
        if (IsBanePending == true && damage > 0)
        {
            IsBanePending = false;
            damage += EverQuest->GetWeaponBaneDamage(attacker, target, BanePendingAttackType);
        }

        // Class auras: the Bard's instrument bonus and the Paladin's double damage against undead and demons
        EverQuest->ApplyClassAuraMeleeDamageMods(attacker, target, damage);

        // EverQuest AA (34-A5 group C): Finishing Blow and Flurry on a player's swing
        EverQuestAA->ApplyAAMeleeScripts(attacker, target, swingAttackType, damage);

        // Class auras: a Paladin's full block zeroes the swing, so it has to come after everything else that sizes it
        EverQuest->HandleClassAuraPaladinFullBlockOnMeleeDamage(attacker, target, damage);
    }

    uint32 DealDamage(Unit* attacker, Unit* victim, uint32 damage, DamageEffectType damagetype) override
    {
        if (EverQuest->IsEnabled == false)
            return damage;

        // Further into Unit::DealDamage the core strips damage-breakable auras without saying who did it, so note the attacker of a mesmerized unit for that removal to read
        EverQuest->RecordMesmerizeBreakerOnDamage(attacker, victim, damagetype);

        if (damagetype != DIRECT_DAMAGE || damage == 0 || attacker == nullptr || victim == nullptr)
            return damage;

        // Class auras: a controlled creature's strike (Necromancer mark), a Shaman's swing, and a Ranger's or their pet's swing (Compound Injury)
        EverQuest->HandleClassAuraPetStrike(attacker, victim);
        EverQuest->HandleClassAuraShamanStrike(attacker, victim);
        EverQuest->HandleClassAuraRangerDirectDamage(attacker, victim, nullptr);

        // Research 36-X3: Continued Suffering, a landed melee autoattack
        EverQuestMeta->HandleMeleeStrike(attacker, victim);
        return damage;
    }

    void OnBeforeRollMeleeOutcomeAgainst(Unit const* attacker, Unit const* victim, WeaponAttackType attType,
        int32& /*attackerMaxSkillValueForLevel*/, int32& /*victimMaxSkillValueForLevel*/, int32& /*attackerWeaponSkill*/,
        int32& /*victimDefenseSkill*/, int32& crit_chance, int32& miss_chance, int32& dodge_chance,
        int32& parry_chance, int32& block_chance) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (victim == nullptr || attacker == nullptr)
            return;

        // For enrage, parry all frontal melee (to simulate riposte counterattack)
        if (attType != RANGED_ATTACK && EverQuest->IsCreatureEnragedForRiposte(victim, attacker) == true)
        {
            miss_chance = 0;
            dodge_chance = 0;
            block_chance = 0;
            crit_chance = 0;
            parry_chance = 30000; // This makes parry always win the roll
            return;
        }

        // A discipline's crit chance against this kind of victim
        crit_chance += EverQuest->GetDisciplineMeleeCritChanceBonus(attacker, victim);

        if (victim->IsPlayer() == false)
            return;

        // Class auras: a Paladin's full block (chosen when the swing's damage was sized) and a Warrior's riposte, forced through this roll.  Only the
        // mod's own per-player state is written through the const_cast, plus the roll values this hook exists to change.  A full block wins over a riposte
        bool isPaladinFullBlock = EverQuest->HandleClassAuraPaladinFullBlockOnRoll(const_cast<Unit*>(victim)->ToPlayer(), attacker, block_chance);
        if (attType != RANGED_ATTACK && isPaladinFullBlock == false)
            EverQuest->HandleClassAuraWarriorMeleeAttackedOnRoll(const_cast<Unit*>(victim)->ToPlayer(), attacker, miss_chance, dodge_chance, parry_chance, block_chance, crit_chance);

        // A Bard song no longer folds dodge and parry into miss here: the core keeps a singing Bard's avoidance itself (CORE-QUEUE 8g, answered below)
    }

    // CORE-QUEUE 8g / COH row 35 (T326 b): a player singing an EverQuest Bard song keeps full combat (swings, dodge, parry and block), as EverQuest's
    // Bards fight while they sing.  Asked on every melee swing and avoidance roll that meets a casting unit: the generic spell's state and id only
    bool IsUnitKeepingCombatWhileCasting(Unit const* unit) override
    {
        if (EverQuest->IsEnabled == false || unit == nullptr || unit->IsPlayer() == false)
            return false;
        Spell* currentCast = unit->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (currentCast == nullptr || currentCast->getState() == SPELL_STATE_FINISHED)
            return false;
        return EverQuest->IsSpellAnEQBardSong(currentCast->GetSpellInfo()->Id);
    }

    void OnUnitSetShapeshiftForm(Unit* unit, uint8 form) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (unit == nullptr || unit->IsPlayer() == false)
            return;

        // This runs from Unit::SetShapeshiftForm, immediately ahead of the SetDisplayId that puts the form's own model on
        EverQuest->RecordPreShapeshiftDisplayIDForUnit(unit, form);

        // Entering or leaving bear/dire bear form changes whether equipped shield, mail and plate armor gets multiplied by the form
        EverQuest->RefreshBearFormArmorShiftForPlayer(unit->ToPlayer());
    }

    void OnDisplayIdChange(Unit* unit, uint32 displayId) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (unit != nullptr && unit->IsPlayer() == true)
        {
            uint8 nativeGender = unit->GetByteValue(PLAYER_BYTES_3, PLAYER_BYTES_3_OFFSET_GENDER);
            if (unit->getGender() > GENDER_FEMALE && nativeGender <= GENDER_FEMALE)
                unit->SetByteValue(UNIT_FIELD_BYTES_0, 2, nativeGender); // byte 2 = gender, as Unit::SetDisplayId writes it
        }
        EverQuest->ApplyDruidFormDisplayForPlayerOnDisplayChange(unit, displayId);
    }

    // Records the buffer positions of player visible item fields when value update packets build, so that OnPatchValuesUpdate below can
    // rewrite them for viewers who have WoW gear hidden (.eqhidewowgear)
    bool ShouldTrackValuesUpdatePosByIndex(Unit const* unit, uint8 /*updateType*/, uint16 index) override
    {
        if (index < PLAYER_VISIBLE_ITEM_1_ENTRYID || index > PLAYER_VISIBLE_ITEM_19_ENCHANTMENT)
            return false;
        if (EverQuest->IsEnabled == false)
            return false;
        return unit->IsPlayer();
    }

    // This runs inside player values-update builds on a map thread, and the settings lookups below take RuntimeStateMutex, so code holding that mutex must never
    // synchronously build another player's values update (that is already the mutex's documented no-engine-calls rule). The lookups copy their values out under the
    // lock and never fall back to a database load, so nothing here can stall a map thread on a query or read a record another thread is retiring. The empty() check
    // keeps the common case (health/power ticks, which carry no visible item fields) off the mutex entirely
    // A creature whose gossip flag exists only because it has hail text is switched back to a plain mob for viewers who would rather right click attacked it.  The flag stays on server side, so a viewer who wants the window still gets
    // one - the client is simply told there is nothing to talk to
    void PatchHailTextGossipFlagInValuesUpdate(Unit const* unit, ByteBuffer& valuesUpdateBuf, BuildValuesCachePosPointers& posPointers, Player* target)
    {
        if (posPointers.UnitNPCFlagsPos < 0)
            return;
        Creature const* creature = unit->ToCreature();
        if (creature == nullptr)
            return;
        uint32 npcFlags = valuesUpdateBuf.read<uint32>(uint32(posPointers.UnitNPCFlagsPos));
        if ((npcFlags & UNIT_NPC_FLAG_GOSSIP) == 0)
            return;
        if (EverQuest->IsCreatureGossipOnlyFromHailText(creature->GetEntry()) == false)
            return;

        // A viewer with no cached settings yet (still logging in) gets the default, which is right click to attack
        bool hailWindowOnRightClick = false;
        EverQuest->TryGetHailWindowOnRightClickForPlayer(target, hailWindowOnRightClick);
        if (hailWindowOnRightClick == true)
            return;
        valuesUpdateBuf.put(uint32(posPointers.UnitNPCFlagsPos), uint32(npcFlags & ~UNIT_NPC_FLAG_GOSSIP));
    }

    void OnPatchValuesUpdate(Unit const* unit, ByteBuffer& valuesUpdateBuf, BuildValuesCachePosPointers& posPointers, Player* target) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (target == nullptr || unit == nullptr || unit == target)
            return;
        if (unit->IsCreature() == true)
        {
            PatchHailTextGossipFlagInValuesUpdate(unit, valuesUpdateBuf, posPointers, target);
            return;
        }
        if (posPointers.other.empty() == true)
            return;
        if (unit->IsPlayer() == false)
            return;

        // A viewer with no cached settings yet (still logging in) sees gear untouched rather than blocking the map thread on a load
        bool targetHideWoWGear = false;
        uint8 targetSecondEQClassID = 0;
        if (EverQuest->TryGetGearSwapPlayerState(target, targetHideWoWGear, targetSecondEQClassID) == false)
            return;
        if (targetHideWoWGear == false)
            return;
        EverQuest->PatchVisibleGearFieldsInValuesUpdate(const_cast<Unit*>(unit)->ToPlayer(), valuesUpdateBuf, posPointers);
    }
};

void AddEverQuestUnitScripts()
{
    new EverQuest_UnitScript();
}
