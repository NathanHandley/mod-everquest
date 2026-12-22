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

// MW-DEV T1314: runs the four keystone groups.  See EverQuest_MetaKeys.h

#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"
#include "MWMetaLink.h"
#include "MWMetaMelee.h"
#include "MWMetaPetKeys.h"
#include <array>

static thread_local uint32 OpenScopes = 0;

EverQuestMetaKeysScope::EverQuestMetaKeysScope() { ++OpenScopes; MWMetaPetKeys::HoldRedirect(true); } // 76 sits in the core: it leaves this damage too
EverQuestMetaKeysScope::~EverQuestMetaKeysScope() { --OpenScopes; MWMetaPetKeys::HoldRedirect(false); }
// The core keeps marks of its own for what the Link group (MWMetaLink) heals and copies, for Reckless Swings (MWMetaMelee) and for what Exchange
// Suffering moves (MWMetaPetKeys), in every engine
bool EverQuestMetaKeysScope::IsOpen()
{
    return OpenScopes != 0 || MWMetaLink::IsApplying() == true || MWMetaMelee::DamageScope::IsOpen() == true || MWMetaPetKeys::IsRedirecting() == true;
}

static std::array<EverQuestMetaKeysGroup*, 4> const& GetGroups()
{
    static std::array<EverQuestMetaKeysGroup*, 4> const groups =
        { GetEverQuestMetaKeysMelee(), GetEverQuestMetaKeysCast(), GetEverQuestMetaKeysLink(), GetEverQuestMetaKeysPet() };
    return groups;
}

static bool CanRun()
{
    return EverQuestMeta->IsLoaded() == true && EverQuestMetaKeysScope::IsOpen() == false;
}

void EverQuestMetaKeys::LoadRow(std::string const& name, int32 value)
{
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->LoadRow(name, value);
}

void EverQuestMetaKeys::AddDerivedAuraSpellIDs(std::unordered_set<uint32>& spellIDs)
{
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->AddDerivedAuraSpellIDs(spellIDs);
}

void EverQuestMetaKeys::CheckCast(Player* player, Spell* spell, bool strict, SpellCastResult& result)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
    {
        group->CheckCast(player, spell, strict, result);
        if (result != SPELL_CAST_OK)
            return;
    }
}

void EverQuestMetaKeys::BuildStateLines(Player* player, std::vector<std::string>& lines)
{
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->BuildStateLines(player, lines);
}

void EverQuestMetaKeys::Update(Player* player, uint32 diffInMS)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->Update(player, diffInMS);
}

void EverQuestMetaKeys::SpellCast(Player* player, Spell* spell)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->SpellCast(player, spell);
}

void EverQuestMetaKeys::ModifyPowerCost(Spell* spell, int32& powerCost)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->ModifyPowerCost(spell, powerCost);
}

void EverQuestMetaKeys::HandleSpellDamageDealt(Player* player, Spell* spell, Unit* target, SpellNonMeleeDamage const& damageInfo)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->HandleSpellDamageDealt(player, spell, target, damageInfo);
}

void EverQuestMetaKeys::ModifyMeleeRoll(Unit const* attacker, Unit const* victim, WeaponAttackType attType, int32& critChance, int32& missChance,
    int32& dodgeChance, int32& parryChance, int32& blockChance)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->ModifyMeleeRoll(attacker, victim, attType, critChance, missChance, dodgeChance, parryChance, blockChance);
}

void EverQuestMetaKeys::ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->ModifyMeleeDamage(target, attacker, damage);
}

void EverQuestMetaKeys::ModifySpellDamage(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->ModifySpellDamage(target, attacker, damage, spellInfo);
}

void EverQuestMetaKeys::ModifyPeriodicDamage(Unit* target, Unit* attacker, uint32& damage, SpellInfo const* spellInfo)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->ModifyPeriodicDamage(target, attacker, damage, spellInfo);
}

void EverQuestMetaKeys::ModifyHeal(Unit* target, Unit* healer, uint32& heal, SpellInfo const* spellInfo)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->ModifyHeal(target, healer, heal, spellInfo);
}

void EverQuestMetaKeys::HandleDamage(Unit* attacker, Unit* victim, uint32& damage)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->HandleDamage(attacker, victim, damage);
}

void EverQuestMetaKeys::HandleUnitDeath(Unit* unit, Unit* killer)
{
    if (CanRun() == false)
        return;
    for (EverQuestMetaKeysGroup* group : GetGroups())
        group->HandleUnitDeath(unit, killer);
}
