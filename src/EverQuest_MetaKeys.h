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

// MW-DEV T1314: the 14 Meta keystones of stats 64-77 on the core path (WoW and EverQuest).  Design: lanes' note lanecore-DESIGN-KEYS14
// - Four groups, one file and one owner each (EverQuest_MetaKeysCast, Melee, Link, Pet).  A group overrides only the hooks it needs; every hook here is
//   already called, so no group edits a shared place
// - Held: EverQuestMeta->HasMechanic(player, stat).  Numbers and spell ids come from the converter's MetaMech<Name>* rows through LoadRow
// - A game form (Ragnarok, City of Heroes) runs its own combat.  The hooks run for it too, so a group asks EverQuestMetaMod::IsInGameForm itself
// - The groups run in the order Melee, Cast, Link, Pet: the hit's own rules, then damage done, and Exchange Suffering's redirect last
// - Damage or healing a keystone makes goes inside an EverQuestMetaKeysScope, and while one is open on this thread no group is called
// Threads: LoadRow on the world thread at startup; everything else on the unit's map thread, several maps at once, so no per-player state in a member
#ifndef EVERQUEST_METAKEYS_H
#define EVERQUEST_METAKEYS_H

#include "Common.h"
#include "SharedDefines.h"
#include <string>
#include <unordered_set>
#include <vector>

enum WeaponAttackType : uint8;
class Player;
class Spell;
class SpellInfo;
class Unit;
struct SpellNonMeleeDamage;

class EverQuestMetaKeysGroup
{
public:
    virtual ~EverQuestMetaKeysGroup() = default;

    // One row of this or another group, "MetaMech" left off (BloodPactPercent); a group keeps what it knows
    virtual void LoadRow(std::string const& /*name*/, int32 /*value*/) { }
    // The auras the group puts on by itself: a class switch never parks them
    virtual void AddDerivedAuraSpellIDs(std::unordered_set<uint32>& /*spellIDs*/) const { }
    virtual void Update(Player* /*player*/, uint32 /*diffInMS*/) { }
    // After the EverQuest cast time, before Battlemage makes it instant.  A result other than SPELL_CAST_OK refuses the cast
    virtual void CheckCast(Player* /*player*/, Spell* /*spell*/, bool /*strict*/, SpellCastResult& /*result*/) { }
    virtual void SpellCast(Player* /*player*/, Spell* /*spell*/) { }
    // After Desperate Casting: a cost of 0 stays free
    virtual void ModifyPowerCost(Spell* /*spell*/, int32& /*powerCost*/) { }
    // A spell's direct damage was dealt: armor, crit, block and absorbs are in the number, and its procs ran.  The target may be dead
    virtual void HandleSpellDamageDealt(Player* /*player*/, Spell* /*spell*/, Unit* /*target*/, SpellNonMeleeDamage const& /*damageInfo*/) { }
    // The last word on a melee or ranged swing's roll, in hundredths of a percent.  An enraged creature's riposte comes as a parry of 30000
    virtual void ModifyMeleeRoll(Unit const* /*attacker*/, Unit const* /*victim*/, WeaponAttackType /*attType*/, int32& /*critChance*/, int32& /*missChance*/,
        int32& /*dodgeChance*/, int32& /*parryChance*/, int32& /*blockChance*/) { }
    virtual void ModifyMeleeDamage(Unit* /*target*/, Unit* /*attacker*/, uint32& /*damage*/) { }
    // Not called for a spell whose damage is fixed (a life-for-mana spell)
    virtual void ModifySpellDamage(Unit* /*target*/, Unit* /*attacker*/, int32& /*damage*/, SpellInfo const* /*spellInfo*/) { }
    virtual void ModifyPeriodicDamage(Unit* /*target*/, Unit* /*attacker*/, uint32& /*damage*/, SpellInfo const* /*spellInfo*/) { }
    // The core hands these two over swapped on a direct heal (the caster as 'target'): see EverQuest_UnitScript.cpp's ModifyHealReceived
    virtual void ModifyHeal(Unit* /*target*/, Unit* /*healer*/, uint32& /*heal*/, SpellInfo const* /*spellInfo*/) { }
    // Unit::DealDamage's hook, for every engine's damage
    virtual void HandleDamage(Unit* /*attacker*/, Unit* /*victim*/, uint32& /*damage*/) { }
    // The end of Unit::Kill
    virtual void HandleUnitDeath(Unit* /*unit*/, Unit* /*killer*/) { }
    // .eqmeta (GM): a held keystone's state and counters
    virtual void BuildStateLines(Player* /*player*/, std::vector<std::string>& /*lines*/) { }
};

EverQuestMetaKeysGroup* GetEverQuestMetaKeysMelee();   // 64 Blood Pact, 66 Reckless Swings, 68 Careful Strikes
EverQuestMetaKeysGroup* GetEverQuestMetaKeysCast();    // 67 Channeler's Focus, 69 Mindful Steps, 70 Astral Oscillation, 74 All for Others
EverQuestMetaKeysGroup* GetEverQuestMetaKeysLink();    // 71 Spreading Misery, 73 Protective Inheritance, 75 Life Splash, 77 Identity Symbiosis
EverQuestMetaKeysGroup* GetEverQuestMetaKeysPet();     // 65 Focused Commander, 72 Puppetmaster, 76 Exchange Suffering

class EverQuestMetaKeysScope
{
public:
    EverQuestMetaKeysScope();
    ~EverQuestMetaKeysScope();
    EverQuestMetaKeysScope(EverQuestMetaKeysScope const&) = delete;
    EverQuestMetaKeysScope& operator=(EverQuestMetaKeysScope const&) = delete;
    static bool IsOpen();
};

// The callers' side: each runs the four groups in order, and nothing before the MetaMech rows are loaded
namespace EverQuestMetaKeys
{
    void LoadRow(std::string const& name, int32 value);
    void AddDerivedAuraSpellIDs(std::unordered_set<uint32>& spellIDs);
    void Update(Player* player, uint32 diffInMS);
    void CheckCast(Player* player, Spell* spell, bool strict, SpellCastResult& result);
    void SpellCast(Player* player, Spell* spell);
    void ModifyPowerCost(Spell* spell, int32& powerCost);
    void HandleSpellDamageDealt(Player* player, Spell* spell, Unit* target, SpellNonMeleeDamage const& damageInfo);
    void ModifyMeleeRoll(Unit const* attacker, Unit const* victim, WeaponAttackType attType, int32& critChance, int32& missChance, int32& dodgeChance,
        int32& parryChance, int32& blockChance);
    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage);
    void ModifySpellDamage(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    void ModifyPeriodicDamage(Unit* target, Unit* attacker, uint32& damage, SpellInfo const* spellInfo);
    void ModifyHeal(Unit* target, Unit* healer, uint32& heal, SpellInfo const* spellInfo);
    void HandleDamage(Unit* attacker, Unit* victim, uint32& damage);
    void HandleUnitDeath(Unit* unit, Unit* killer);
    void BuildStateLines(Player* player, std::vector<std::string>& lines);
}

#endif
