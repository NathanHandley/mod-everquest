//  Author: Nathan Handley (nathanhandley@protonmail.com)
//  Copyright (c) 2025 Nathan Handley
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <http://www.gnu.org/licenses/>.

// MW-DEV research 36-X3: the Meta keystone mechanics on the core path (WoW and EverQuest spells, WoW melee), for any character that holds the node,
// whatever its classes (research 36 D1706, O-120).  Seven mechanics (stats 20, 22, 25, 26, 28, 29, 31; Nathan's T1192 dropped 21, 23, 27 and 30), each
// built to Grid v2's node text (data/sql/mw/meta/node_text.csv; the Integrator's readings of 2026-12-18).  The code is moved from the retired class
// auras (research 36 D1712), not rewritten; 36-X2 deleted what was left there.
// - Held: Player::GetMetaBonus(stat) > 0 (the live layout, research 30 D1757).  Numbers and spell ids come from the converter's MetaMech* rows in
//   mod_everquest_systemconfigs, read once at startup into the core's MWMetaMechanics registry (D1707), which mod-rowow (36-X10) and
//   mod-cityofheroes (36-X11) read too.  No rows (an older convert): every mechanic is off, with one INFO line.
// - A game form (Ragnarok, City of Heroes) runs its own combat: there the form's module runs 20, 25, 26, 28 and 29 (36-X10, 36-X11), so this file
//   leaves those alone while a form is on.  22 (the core OnDamage, D1718) and 31 (the core power and rune cost hooks, D1729) run for every body, and
//   so do the derived auras (the carriers, the Lucky Strike ready buff and its clock, the Desperate Casting marker), which the forms keep (D1708).
// Threads: the load and the registry fill on the world thread at startup; everything else on the player's map thread
#ifndef EVERQUEST_METAMECHANICS_H
#define EVERQUEST_METAMECHANICS_H

#include "Common.h"
#include "DataMap.h"
#include "MWMeta.h"
#include "SharedDefines.h"
#include <string>
#include <unordered_set>
#include <vector>

class Aura;
class ChatHandler;
class Creature;
class Player;
class ProcEventInfo;
class Spell;
class SpellInfo;
class Unit;
struct Position;

#define EQ_PLAYER_CUSTOMDATA_METAMECH "EQMetaMech"
#define EQ_META_LOG_CATEGORY "module.everquest.meta"

enum EverQuestMetaElement : uint8
{
    EQ_META_ELEMENT_FIRE    = 0,
    EQ_META_ELEMENT_COLD    = 1,
    EQ_META_ELEMENT_NATURE  = 2,
    EQ_META_ELEMENT_SHADOW  = 3,
    EQ_META_ELEMENT_ARCANE  = 4,
    EQ_META_ELEMENT_HOLY    = 5,
    EQ_META_ELEMENT_COUNT   = 6,
    EQ_META_ELEMENT_NONE    = 255
};

// What the GM view counts, per player and login
enum EverQuestMetaCounter : uint8
{
    EQ_META_COUNTER_BALANCE_BUILT = 0,
    EQ_META_COUNTER_BALANCE_SPENT,
    EQ_META_COUNTER_COMPANION_BLASTS,
    EQ_META_COUNTER_COMPANION_BLAST_DAMAGE,
    EQ_META_COUNTER_RETRIBUTIVE_HITS,
    EQ_META_COUNTER_LUCKY_STRIKES,
    EQ_META_COUNTER_CLOSE_QUARTERS_CASTS,
    EQ_META_COUNTER_CLOSE_QUARTERS_RANGE_STOPS,
    EQ_META_COUNTER_WOUNDS_EXTENDED,
    EQ_META_COUNTER_DESPERATE_CASTS,
    EQ_META_COUNTER_FORM_SKIPS,
    EQ_META_COUNTER_COUNT
};

// A priced Elemental Balance payout that outlives its cast: a rain's later waves, a channel's ticks, or the hit of a spell still flying when an Ability
// Link's partner is priced (IsFlight)
struct EverQuestMetaBalancePayout
{
    uint32 SpellID = 0;
    uint32 Percent = 0;
    uint64 CastAtMS = 0;
    uint32 WindowInMS = 0;
    bool IsFlight = false;
};

class EverQuestMetaPlayerState : public DataMap::Base
{
public:
    uint32 DerivedTimerMS = 0;
    // 26: the ready buff is the state; the clock starts when it goes, whoever took it off (36-X10 takes it off in the Ragnarok form)
    bool LuckyStrikeHadReady = false;
    uint64 LuckyStrikeReadyAtMS = 0;
    // 20: what the cast in progress is worth, set at the check cast and spent at the cast
    uint32 BalancePendingSpellID = 0;
    uint32 BalancePendingPercent = 0;
    uint64 BalancePendingAtMS = 0;
    uint8 BalancePendingGrantElement = EQ_META_ELEMENT_NONE;
    std::vector<EverQuestMetaBalancePayout> BalancePayouts;
    // 28: the cast the carrier made instant, held to melee range and given its added cooldown
    uint32 CloseQuartersPendingSpellID = 0;
    bool CloseQuartersPendingIsStock = false;
    uint64 Counters[EQ_META_COUNTER_COUNT] = { };
};

class EverQuestMetaMod
{
private:
    EverQuestMetaMod() { }

    bool Loaded = false;
    uint32 RowCount = 0;
    // The numbers, cached from the rows at startup (the registry holds the same)
    uint32 BalanceDamagePercentPerStack = 10;
    uint32 BalanceSpellIDs[EQ_META_ELEMENT_COUNT] = { };
    uint32 CompanionRadiusInYards = 10;
    uint32 CompanionHealthThresholdPercent = 50;
    uint32 CompanionBlastSpellID = 0;
    uint32 RetributiveDamagePercent = 40;
    uint32 RetributiveArcInDegrees = 180;
    uint32 RetributiveCarrierSpellID = 0;
    uint32 RetributiveHolySpellID = 0;
    uint32 LuckyStrikeCritPercent = 100;
    uint32 LuckyStrikeCooldownInMS = 12000;
    uint32 LuckyStrikeCarrierSpellID = 0;
    uint32 LuckyStrikeReadySpellID = 0;
    uint32 LuckyStrikeHelperSpellID = 0;
    bool CloseQuartersEnabled = false;
    uint32 CloseQuartersCooldownFromBaseCastTimePercent = 150;
    uint32 CloseQuartersCarrierSpellID = 0;
    uint32 CloseQuartersManaSpellID = 0;
    uint32 CloseQuartersSpellFamilyID = 0;
    uint32 CloseQuartersSpellFamilyFlag = 0;
    uint32 WoundsExtendInMS = 3000;
    uint32 WoundsPriorityConsumedInMS = 3000;
    uint32 DesperateHealthPercent = 20;
    uint32 DesperateMarkerSpellID = 0;
    // The rows as read, kept for the registry fill (name, value)
    std::vector<std::pair<std::string, int32>> Rows;

    EverQuestMetaPlayerState* GetState(Player* player);
    void SetDerivedAura(Player* player, uint32 spellID, bool shouldHave);
    void UpdateLuckyStrike(Player* player, EverQuestMetaPlayerState* state);
    uint8 GetBalanceElement(SpellInfo const* spellInfo) const;
    bool IsBalanceSpell(SpellInfo const* spellInfo) const;
    uint32 GetBalanceBonusPercent(Player* player, uint8 castElement) const;
    void PriceBalance(Player* player, SpellInfo const* spellInfo);
    void SpendBalance(Player* player, SpellInfo const* spellInfo, EverQuestMetaPlayerState* state);
    bool IsCloseQuartersSpell(SpellInfo const* spellInfo) const;
    bool IsCloseQuartersStockSpell(SpellInfo const* spellInfo) const;
    bool HasCloseQuarters(Player const* player) const;
    void ApplyCloseQuartersCooldown(Player* player, Spell* spell, SpellInfo const* spellInfo);
    void ExtendWounds(Player* player, Unit* victim);
    bool IsDesperate(Player* player, SpellInfo const* spellInfo) const;
    Player* GetCompanionOwner(Creature* creature) const;

public:
    static EverQuestMetaMod* instance();

    // Startup (LoadConfigurationSystemDataFromDB): true when the key is a MetaMech* row, kept for FillRegistry
    bool HandleSystemConfigRow(std::string const& key, std::string const& value);
    // Startup, after the rows: the numbers cached, the core registry filled (Clear, then SetParam and AddMechanicSpell), one INFO line
    void FillRegistry();
    bool IsLoaded() const { return Loaded; }

    static bool IsInGameForm(Player const* player);
    bool HasMechanic(Player const* player, MWMetaStat stat) const;
    // The class switch's derived auras (the carriers, the ready buff, the marker): never parked, the update puts them back
    void AddDerivedAuraSpellIDs(std::unordered_set<uint32>& spellIDs) const;

    // Hooks (the map thread)
    void UpdateForPlayer(Player* player, uint32 diffInMS);
    void HandleCheckCast(Player* player, Spell* spell, bool strict);
    bool HandleCheckCastRange(Player* player, Spell* spell, bool strict, SpellCastResult& result);
    void HandleSpellCast(Player* player, Spell* spell);
    // T1310: Battlemage for an Ability Link's partner, which the hooks above leave alone as a triggered cast.  The core asks at the press and at the finish
    // (MWLinkPartnerHooks): is it instant and held to melee range, is the target (or the place) in that range, and the added cooldown once it went
    bool IsCloseQuartersLinkSpell(Player* player, SpellInfo const* spellInfo) const;
    bool IsInCloseQuartersRange(Player* player, Unit* target, Position const* place) const;
    void AddCloseQuartersCooldown(Player* player, SpellInfo const* spellInfo);
    // T1310 (Nathan: linked abilities count for Elemental Balance): the partner is priced, spends and builds as if it had been pressed right after the trigger
    void HandleLinkPartnerCastStart(Player* player, uint32 triggerSpellID, SpellInfo const* spellInfo);
    void HandleLinkPartnerCastEnd(Player* player, SpellInfo const* spellInfo, bool went);
    void HandleSpellCastCancel(Player* player, Spell* spell);
    void ModifyDirectSpellDamage(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    void ModifyPeriodicDamage(Unit* target, Unit* attacker, uint32& damage, SpellInfo const* spellInfo);
    void HandleMeleeStrike(Unit* attacker, Unit* victim);
    void HandleDamage(Unit* attacker, Unit* victim, uint32& damage);
    void ModifyPowerCost(Spell* spell, int32& powerCost);
    void ModifyRuneCost(Spell* spell, bool& ignore);

    // The carrier scripts
    void HandleRetributiveBlockProc(Player* player, ProcEventInfo& eventInfo);
    float GetRetributiveArcInRadians() const;
    void HandleLuckyStrikeProc(Player* player, ProcEventInfo& eventInfo);
    void HandleCloseQuartersProc(Player* player);

    // .eqmeta (GM): the registry, the held mechanics and this login's counters
    void BuildStateLines(Player* player, std::vector<std::string>& lines);
};

#define EverQuestMeta EverQuestMetaMod::instance()

void AddEverQuestMetaMechanicScripts();

#endif
