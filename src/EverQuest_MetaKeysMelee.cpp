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

// MW-DEV T1314: the Meta keystones 64 Blood Pact, 66 Reckless Swings, 68 Careful Strikes, on the core path.  See EverQuest_MetaKeys.h

// The rules and the numbers' use are the core's (MWMetaMelee.h), shared with mod-rowow and mod-cityofheroes.  68 needs nothing here: the core's roll, spell hit,
// block, armor and crit chance ask it themselves, and Lucky Strike is off for its holder in EverQuestMetaMod::HasMechanic (the ready buff is the state every
// engine reads, so that is off in all of them)

#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"
#include "Log.h"
#include "MWMetaMelee.h"
#include "Player.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "StringFormat.h"
#include "Unit.h"

class EverQuestMetaKeysMeleeGroup : public EverQuestMetaKeysGroup
{
public:
    // 64: every cast's cost, in the City of Heroes form too (its endurance is a core power, and its own hook on the cost ran before this one).  Ragnarok's SP
    // never comes here
    void ModifyPowerCost(Spell* spell, int32& powerCost) override
    {
        if (powerCost <= 0 || spell == nullptr || spell->GetSpellInfo() == nullptr || spell->GetCaster() == nullptr)
            return;
        Unit* caster = spell->GetCaster()->ToUnit();
        if (caster == nullptr || MWMetaMelee::HoldsBloodPact(caster) == false)
            return;
        Powers power = caster->GetSpellPowerType(spell->GetSpellInfo());
        uint32 healthCost = MWMetaMelee::GetHealthCost(caster, power, uint32(powerCost));
        if (healthCost == 0)
            return;
        LOG_DEBUG(EQ_META_LOG_CATEGORY, "Blood Pact: {} spell {}: {} of power {} is {} HP (has {})", caster->GetName(), spell->GetSpellInfo()->Id, powerCost,
            uint32(power), healthCost, caster->GetHealth());
        spell->SetMWHealthCost(healthCost);
        powerCost = 0;
    }

    // 66 on the core path.  The City of Heroes form's powers are mod-cityofheroes', which knows its melee powers
    void HandleSpellDamageDealt(Player* player, Spell* spell, Unit* target, SpellNonMeleeDamage const& damageInfo) override
    {
        if (damageInfo.damage == 0 || target == nullptr || target == player || EverQuestMetaMod::IsInGameForm(player) == true)
            return;
        if (MWMetaMelee::HoldsRecklessSwings(player) == false || MWMetaMelee::IsSingleTargetMeleeAbility(spell) == false)
            return;
        MWMetaMelee::DealRecklessSwing(player, target->GetGUID(), damageInfo.damage, SpellSchoolMask(damageInfo.schoolMask));
    }

    void BuildStateLines(Player* player, std::vector<std::string>& lines) override
    {
        lines.push_back(Acore::StringFormat("64 Blood Pact={}, 66 Reckless Swings={}, 68 Careful Strikes={}", MWMetaMelee::HoldsBloodPact(player) == true ? 1 : 0,
            MWMetaMelee::HoldsRecklessSwings(player) == true ? 1 : 0, MWMetaMelee::HoldsCarefulStrikes(player) == true ? 1 : 0));
    }
};

EverQuestMetaKeysGroup* GetEverQuestMetaKeysMelee()
{
    static EverQuestMetaKeysMeleeGroup group;
    return &group;
}
