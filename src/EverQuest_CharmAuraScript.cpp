//  Author: Nathan Handley (nathanhandley@protonmail.com)
//  Copyright (c) 2026 Nathan Handley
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

#include "CombatManager.h"
#include "ScriptMgr.h"
#include "SpellAuraEffects.h"
#include "SpellScript.h"
#include "Unit.h"

#include "Creature.h"
#include "CreatureAI.h"
#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

using namespace std;

class EverQuest_CharmAuraScript: public AuraScript
{
    PrepareAuraScript(EverQuest_CharmAuraScript);

    void HandleAfterApply(AuraEffect const* /*aurEff*/, AuraEffectHandleModes /*mode*/)
    {
        if (EverQuest->IsEnabled == false)
            return;

        Unit* target = GetTarget();
        if (target == nullptr)
            return;

        target->GetCombatManager().RevalidateCombat();

        if (Unit* caster = GetCaster())
            caster->GetCombatManager().RevalidateCombat();
    }

    // T1555, Dire Charm: a creature that is let go far from its place and fights nobody (its charmer died, or let it go) walks back to it.  One that fights
    // goes home when the fight ends, as always.  A moment later, as the core gives it back its own AI first
    void HandleAfterRemove(AuraEffect const* /*aurEff*/, AuraEffectHandleModes /*mode*/)
    {
        if (EverQuest->IsEnabled == false || EverQuestAA->IsDireCharmSpell(GetId()) == false)
            return;
        Creature* creature = GetTarget() != nullptr ? GetTarget()->ToCreature() : nullptr;
        if (creature == nullptr || creature->IsInWorld() == false || creature->IsAlive() == false)
            return;
        creature->m_Events.AddEventAtOffset([creature]()
        {
            if (creature->IsInWorld() == true && creature->IsAlive() == true && creature->IsCharmed() == false && creature->IsInCombat() == false
                && creature->IsInEvadeMode() == false && creature->AI() != nullptr)
                creature->AI()->EnterEvadeMode();
        }, 1s);
    }

    void Register() override
    {
        AfterEffectRemove += AuraEffectRemoveFn(EverQuest_CharmAuraScript::HandleAfterRemove, EFFECT_FIRST_FOUND, SPELL_AURA_MOD_CHARM, AURA_EFFECT_HANDLE_REAL);
        AfterEffectApply += AuraEffectApplyFn(EverQuest_CharmAuraScript::HandleAfterApply, EFFECT_FIRST_FOUND, SPELL_AURA_MOD_CHARM, AURA_EFFECT_HANDLE_REAL);
    }
};

void AddEverQuestCharmAuraScripts()
{
    RegisterSpellScript(EverQuest_CharmAuraScript);
}
