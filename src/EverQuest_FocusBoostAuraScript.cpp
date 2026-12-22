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

#include "ScriptMgr.h"
#include "SpellAuras.h"
#include "SpellAuraEffects.h"
#include "SpellScript.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

using namespace std;

class EverQuest_FocusBoostAuraScript: public AuraScript
{
    PrepareAuraScript(EverQuest_FocusBoostAuraScript);

    void CalculateAmount(AuraEffect const* aurEff, int32& amount, bool& /*canBeRecalculated*/)
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Invalid casters need to be skipped
        Unit* caster = AuraScript::GetCaster();
        if (caster == nullptr)
            return;

        // Only EQ spells
        uint32 spellID = GetId();
        if (EverQuest->IsSpellAnEQSpell(spellID) == false)
            return;

        // 34-A5 group D: Jam Fest's levels on a song's level-scaled amount, before any boost (0 for every spell but a song with the AA)
        amount += EverQuestAA->GetAASongLevelAmount(caster, GetSpellInfo(), aurEff->GetEffIndex());

        // Bard focus effect needs to come last on spell power scaled effects
        AuraType auraType = aurEff->GetAuraType();
        if (auraType == SPELL_AURA_PERIODIC_DAMAGE || auraType == SPELL_AURA_PERIODIC_DAMAGE_PERCENT ||
            auraType == SPELL_AURA_PERIODIC_LEECH || auraType == SPELL_AURA_PERIODIC_HEAL)
            return;

        // A memory blur chance and a lull's assist radius aren't strengths, and a bigger lull radius would only make the song worse
        if (auraType == SPELL_AURA_DUMMY && (aurEff->GetMiscValue() == EQ_SPELLDUMMYTYPE_WIPEHATELIST || aurEff->GetMiscValue() == EQ_SPELLDUMMYTYPE_HARMONY))
            return;

        // An amplification boosts the other sung songs, never itself
        if (auraType == SPELL_AURA_DUMMY && aurEff->GetMiscValue() == EQ_SPELLDUMMYTYPE_BARDSINGINGAMPLIFICATION)
            return;

        // Nor is a lull's aggro radius, which the lull script works out on its own
        if (auraType == SPELL_AURA_MOD_DETECT_RANGE)
            return;

        uint32 boostPercent = EverQuest->CalculateSpellFocusBoostValue(caster, spellID);

        // Always round up
        if (boostPercent != 0)
            amount = int32(std::ceil((float)amount * (1.0f + (float)boostPercent / 100.0f)));
    }

    void Register() override
    {
        DoEffectCalcAmount += AuraEffectCalcAmountFn(EverQuest_FocusBoostAuraScript::CalculateAmount, EFFECT_ALL, SPELL_AURA_ANY);
    }
};

void AddEverQuestFocusBoostAuraScripts()
{
    RegisterSpellScript(EverQuest_FocusBoostAuraScript);
}
