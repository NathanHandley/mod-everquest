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

static bool IsClassAuraPeriodicTickProc(ProcEventInfo& eventInfo)
{
    return (eventInfo.GetTypeMask() & PERIODIC_PROC_FLAG_MASK) != 0;
}

// Abilities like Heroic Strike, Maul and Raptor Strike are queued onto the next autoattack and take the place of that swing rather than landing alongside it, so the swing
// they consumed never reaches the melee autoattack proc.  Those land on the melee damage class flag instead, and are taken so the monk still gets the extra swings behind them
static bool IsClassAuraMonkSwingReplacingAbilityProc(ProcEventInfo& eventInfo)
{
    if ((eventInfo.GetTypeMask() & PROC_FLAG_DONE_SPELL_MELEE_DMG_CLASS) == 0)
        return false;
    SpellInfo const* spellInfo = eventInfo.GetSpellInfo();
    if (spellInfo == nullptr)
        return false;
    return spellInfo->HasAttribute(SPELL_ATTR0_ON_NEXT_SWING_NO_DAMAGE) == true || spellInfo->HasAttribute(SPELL_ATTR0_ON_NEXT_SWING) == true;
}

// Monk "Agile Fighter": the proc row on the armor aura already rolled the double attack, and in light armor some of those become a triple.
static void DoClassAuraMonkDoubleAttack(Unit* monk, ProcEventInfo& eventInfo, uint32 armorAuraSpellID, uint32 tripleChancePercent)
{
    if (EverQuest->IsClassAuraSystemEnabled() == false || IsClassAuraPeriodicTickProc(eventInfo) == true)
        return;
    if (monk != nullptr && monk->IsPlayer() == true && EverQuest->GetEQSkillValue(monk->ToPlayer(), EQ_SKILL_ID_DOUBLE_ATTACK) > 0) // 38-P D3843a: 36-X2 B deletes (the real Double Attack, no stand-in)
        return;
    if (monk == nullptr || monk->IsPlayer() == false || monk->IsAlive() == false)
        return;
    // The proc row also catches every other melee ability, which swings on its own and leaves the autoattack alone, so only real swings roll here
    if ((eventInfo.GetTypeMask() & PROC_FLAG_DONE_MELEE_AUTO_ATTACK) == 0 && IsClassAuraMonkSwingReplacingAbilityProc(eventInfo) == false)
        return;
    // A swing that is itself an extra attack (ours or any other extra attack effect) never chains
    if (monk->GetLastExtraAttackSpell() != 0)
        return;
    Unit* victim = eventInfo.GetProcTarget();
    if (victim == nullptr || victim->IsAlive() == false)
        return;
    // A swing replacing ability that also strikes nearby enemies (Cleave) procs once per enemy hit, but it still only consumed the one swing, so only the enemy that swing
    // was aimed at rolls
    if ((eventInfo.GetTypeMask() & PROC_FLAG_DONE_MELEE_AUTO_ATTACK) == 0)
    {
        Spell const* procSpell = eventInfo.GetProcSpell();
        if (procSpell != nullptr && procSpell->m_targets.GetUnitTargetGUID().IsEmpty() == false && procSpell->m_targets.GetUnitTargetGUID() != victim->GetGUID())
            return;
    }
    int32 extraAttackCount = 1;
    if (tripleChancePercent > 0 && roll_chance_i((int32)tripleChancePercent) == true)
        extraAttackCount = 2;
    // The extra swings are aimed at whoever the core last recorded damage against, which an ability that was fully absorbed never sets, so it is pinned to the proc target here
    monk->SetLastDamagedTargetGuid(victim->GetGUID());
    // Queued the same way an extra attack effect would, with the armor aura standing in as the source, so the swings drain next update and never chain into more
    monk->AddExtraAttacks((uint32)extraAttackCount);
    monk->SetLastExtraAttackSpell(armorAuraSpellID);
    // The combat log line an extra attack effect sends, credited to the armor aura so it reads "gains 1 extra attack through Unburdened Agility"
    WorldPacket data(SMSG_SPELLLOGEXECUTE, 8 + 4 + 4 + 4 + 4 + 8 + 4);
    data << monk->GetPackGUID();
    data << uint32(armorAuraSpellID);
    data << uint32(1);                                  // Effect count
    data << uint32(SPELL_EFFECT_ADD_EXTRA_ATTACKS);
    data << uint32(1);                                  // Target count for this effect (Spell::InitEffectExecuteData always leads with it)
    data << monk->GetPackGUID();
    data << uint32(extraAttackCount);
    monk->SendMessageToSet(&data, true);
}

class EverQuest_ClassAuraMonkLightArmorAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_ClassAuraMonkLightArmorAuraScript);

    void HandleProc(ProcEventInfo& eventInfo)
    {
        PreventDefaultAction();
        DoClassAuraMonkDoubleAttack(GetTarget(), eventInfo, GetId(), EverQuest->ConfigSystemClassAuraMonkDoubleToTripleAttackChancePercent);
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_ClassAuraMonkLightArmorAuraScript::HandleProc);
    }
};

class EverQuest_ClassAuraMonkHeavyArmorAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_ClassAuraMonkHeavyArmorAuraScript);

    void HandleProc(ProcEventInfo& eventInfo)
    {
        PreventDefaultAction();
        DoClassAuraMonkDoubleAttack(GetTarget(), eventInfo, GetId(), 0);
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_ClassAuraMonkHeavyArmorAuraScript::HandleProc);
    }
};

void AddEverQuestClassAuraScripts()
{
    // MW-DEV research 36 (36-X1) retired the EQ class auras, and 36-X2 removed their scripts.  The two Monk armor scripts above are not registered (no spell
    // is bound to them); they stay until 36-X2 B with the double attack they call.  The discipline scripts are in EverQuest_DisciplineScripts.cpp
}
