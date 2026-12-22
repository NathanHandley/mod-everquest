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

// MW-DEV T1314: the Meta keystones 65 Focused Commander, 72 Puppetmaster, 76 Exchange Suffering.  See EverQuest_MetaKeys.h
// All three are the core's (MWMetaPetKeys.h): the damage exchange sits in Unit::DealDamage, the second charm in Unit::SetCharmedBy and the refused commands in
// the pet handlers, so they answer in every game form too.  Here only: the numbers, the tick, and the berserk's aura script

#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"
#include "MWMetaPetKeys.h"
#include "ScriptMgr.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellScript.h"

class EverQuestMetaKeysPetGroup : public EverQuestMetaKeysGroup
{
public:
    void LoadRow(std::string const& name, int32 value) override { MWMetaPetKeys::LoadRow(name, value); }
    void Update(Player* player, uint32 diffInMS) override { MWMetaPetKeys::Update(player, diffInMS); }
    void BuildStateLines(Player* player, std::vector<std::string>& lines) override { MWMetaPetKeys::BuildStateLines(player, lines); }
};

// 72: the berserk of a creature that broke or was released from a holder's charm.  The spell is a dummy aura of 20 s; its damage is MWMetaPetKeys's factor
class EverQuest_MetaPuppetmasterBerserkAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_MetaPuppetmasterBerserkAuraScript);

    void HandleApply(AuraEffect const* /*aurEff*/, AuraEffectHandleModes /*mode*/)
    {
        MWMetaPetKeys::SetBerserk(GetTarget(), true);
    }

    void HandleRemove(AuraEffect const* /*aurEff*/, AuraEffectHandleModes /*mode*/)
    {
        MWMetaPetKeys::SetBerserk(GetTarget(), false);
    }

    void Register() override
    {
        AfterEffectApply += AuraEffectApplyFn(EverQuest_MetaPuppetmasterBerserkAuraScript::HandleApply, EFFECT_0, SPELL_AURA_DUMMY, AURA_EFFECT_HANDLE_REAL);
        AfterEffectRemove += AuraEffectRemoveFn(EverQuest_MetaPuppetmasterBerserkAuraScript::HandleRemove, EFFECT_0, SPELL_AURA_DUMMY, AURA_EFFECT_HANDLE_REAL);
    }
};

void AddEverQuestMetaKeysPetScripts()
{
    RegisterSpellScript(EverQuest_MetaPuppetmasterBerserkAuraScript);
}

EverQuestMetaKeysGroup* GetEverQuestMetaKeysPet()
{
    static EverQuestMetaKeysPetGroup group;
    return &group;
}
