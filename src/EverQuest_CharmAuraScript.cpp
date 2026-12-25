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
#include "MotionMaster.h"
#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

using namespace std;

#define DIRE_CHARM_WALK_HOME_YARDS 200.0f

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

    // T1555, Dire Charm: a creature that is let go goes back to its place, when it fights nobody (any more).  Its charmer may have led it across the
    // whole map, so from far away it is put there instead of running all the way, out of everyone's reach
    static void SendHome(Creature* creature)
    {
        if (creature->IsInWorld() == false || creature->IsAlive() == false || creature->IsCharmed() == true || creature->AI() == nullptr)
            return;
        if (creature->IsInCombat() == true && creature->IsInEvadeMode() == false)
        {
            creature->m_Events.AddEventAtOffset([creature]() { SendHome(creature); }, 2s);
            return;
        }
        Position const home = creature->GetHomePosition();
        bool const isFar = creature->GetExactDist(&home) > DIRE_CHARM_WALK_HOME_YARDS;
        if (isFar == true)
            creature->NearTeleportTo(home.GetPositionX(), home.GetPositionY(), home.GetPositionZ(), home.GetOrientation());
        if (creature->IsInEvadeMode() == false)
            creature->AI()->EnterEvadeMode();
        else if (isFar == true)
            creature->GetMotionMaster()->MoveTargetedHome();    // The way it had begun was from the old place
    }

    // A moment later, as the core gives it back its own AI first
    void HandleAfterRemove(AuraEffect const* /*aurEff*/, AuraEffectHandleModes /*mode*/)
    {
        if (EverQuest->IsEnabled == false || EverQuestAA->IsDireCharmSpell(GetId()) == false)
            return;
        Creature* creature = GetTarget() != nullptr ? GetTarget()->ToCreature() : nullptr;
        if (creature == nullptr || creature->IsInWorld() == false || creature->IsAlive() == false)
            return;
        creature->m_Events.AddEventAtOffset([creature]() { SendHome(creature); }, 1s);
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
