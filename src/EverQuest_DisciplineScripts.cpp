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

// The discipline aura scripts (NextStrike, Leech, CripplingBlow).  Research 36-X2 (A4) moved them unchanged out of EverQuest_ClassAuraScripts.cpp,
// which the class aura removal deletes; the disciplines are kept (research 36 D1702)

#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "SpellScript.h"
#include "Unit.h"
#include "WorldPacket.h"
#include "EverQuest.h"
#include <algorithm>
#include <limits>

using namespace std;

// A discipline waiting on the next melee strike: the strike has its bonus by the time this fires, so it can go
class EverQuest_DisciplineNextStrikeAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_DisciplineNextStrikeAuraScript);

    void HandleProc(ProcEventInfo& /*eventInfo*/)
    {
        PreventDefaultAction();
        Remove();
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_DisciplineNextStrikeAuraScript::HandleProc);
    }
};

// Leechcurse heals for all the melee damage its holder deals
class EverQuest_DisciplineLeechAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_DisciplineLeechAuraScript);

    void HandleProc(ProcEventInfo& eventInfo)
    {
        PreventDefaultAction();
        DamageInfo* damageInfo = eventInfo.GetDamageInfo();
        if (damageInfo == nullptr || damageInfo->GetDamage() == 0)
            return;
        HealInfo healInfo(GetTarget(), GetTarget(), damageInfo->GetDamage(), GetSpellInfo(), GetSpellInfo()->GetSchoolMask());
        GetTarget()->HealBySpell(healInfo);
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_DisciplineLeechAuraScript::HandleProc);
    }
};

// Holyforge: a share of melee crits are crippling blows, which hit harder and stagger the target out of its cast (TAKP attack.cpp, CrippBlowChance).  The
// crit has already landed when this fires, so the rest of the blow's damage follows it under the discipline's name
class EverQuest_DisciplineCripplingBlowAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_DisciplineCripplingBlowAuraScript);

    void HandleProc(ProcEventInfo& eventInfo)
    {
        PreventDefaultAction();
        DamageInfo* damageInfo = eventInfo.GetDamageInfo();
        Unit* attacker = GetTarget();
        Unit* victim = eventInfo.GetActionTarget();
        if (damageInfo == nullptr || damageInfo->GetDamage() == 0 || attacker == nullptr || victim == nullptr || victim->IsAlive() == false)
            return;
        int32 chancePercent = 0;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (GetSpellInfo()->Effects[i].ApplyAuraName == SPELL_AURA_DUMMY && GetEffect(i) != nullptr)
                chancePercent = GetEffect(i)->GetAmount();
        }
        if (chancePercent <= 0 || roll_chance_i(chancePercent) == false)
            return;

        // The stagger first, as the damage can kill
        if (victim->IsCreature() == true && victim->GetLevel() <= EQ_DISCIPLINE_CRIPPLING_BLOW_STAGGER_MAX_LEVEL
            && victim->ToCreature()->HasMechanicTemplateImmunity(1ULL << MECHANIC_STUN) == false && roll_chance_i(EQ_DISCIPLINE_CRIPPLING_BLOW_STAGGER_PERCENT) == true)
        {
            victim->InterruptNonMeleeSpells(false);
            victim->TextEmote(victim->GetName() + " staggers.", nullptr);
        }

        uint32 extraDamage = damageInfo->GetDamage() * EQ_DISCIPLINE_CRIPPLING_BLOW_EXTRA_NUMERATOR / EQ_DISCIPLINE_CRIPPLING_BLOW_EXTRA_DENOMINATOR;
        if (extraDamage == 0)
            return;
        attacker->SendSpellNonMeleeDamageLog(victim, GetSpellInfo(), extraDamage, SPELL_SCHOOL_MASK_NORMAL, 0, 0, true, 0, true);
        Unit::DealDamage(attacker, victim, extraDamage, nullptr, SPELL_DIRECT_DAMAGE, SPELL_SCHOOL_MASK_NORMAL, GetSpellInfo(), false);
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_DisciplineCripplingBlowAuraScript::HandleProc);
    }
};

void AddEverQuestDisciplineScripts()
{
    RegisterSpellScript(EverQuest_DisciplineNextStrikeAuraScript);
    RegisterSpellScript(EverQuest_DisciplineLeechAuraScript);
    RegisterSpellScript(EverQuest_DisciplineCripplingBlowAuraScript);
}
