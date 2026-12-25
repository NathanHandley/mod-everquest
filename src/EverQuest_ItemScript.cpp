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

#include "Item.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellScript.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

using namespace std;

class EverQuest_ItemScript : public ItemScript
{
public:
    EverQuest_ItemScript() : ItemScript("EverQuest_ItemScript") {}

    bool OnCastItemCombatSpell(Player* player, Unit* victim, SpellInfo const* spellInfo, Item* /*item*/) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        if (spellInfo->World != MW_WORLD_NORRATH)
            return true;

        EverQuest->CastWeaponProcSpell(player, victim, spellInfo->Id);
        return false;
    }
};

class EverQuest_AllItemScript : public AllItemScript
{
public:
    EverQuest_AllItemScript() : AllItemScript("EverQuest_AllItemScript") {}

    bool CanItemRemove(Player* player, Item* item) override
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // A transform destroys the old version of the item, and this is the last moment its enchantment can still be read off it
        EverQuest->RememberItemEnchantForTransformedItem(player, item);

        // Returning true lets the core carry on and destroy the item
        return true;
    }
};

// Slotshift Transform targets an item in the bags like Disenchant does, and turns it into the version of it worn in the next slot
class EverQuest_SlotshiftTransformSpellScript : public SpellScript
{
    PrepareSpellScript(EverQuest_SlotshiftTransformSpellScript);

    SpellCastResult CheckCast()
    {
        // A refusal of the player's own cast never goes back as DONT_REPORT: the client clears its start recovery lockout for every reason but that one
        if (EverQuest->IsEnabled == false)
            return SPELL_FAILED_SPELL_UNAVAILABLE;
        Player* player = GetCaster() != nullptr ? GetCaster()->ToPlayer() : nullptr;
        if (player == nullptr)
            return SPELL_FAILED_DONT_REPORT;
        // CUSTOM_ERROR with custom id 0 has no client text (never add SPELL_FAILED_CUSTOM_ERROR_0 to GlobalStrings.lua), so the chat line it sent stays the only message
        if (EverQuest->CanPlayerSlotshiftItem(player, GetExplTargetItem(), true) == false)
            return SPELL_FAILED_CUSTOM_ERROR;
        return SPELL_CAST_OK;
    }

    void HandleSlotshiftTransform(SpellEffIndex /*effIndex*/)
    {
        Player* player = GetCaster() != nullptr ? GetCaster()->ToPlayer() : nullptr;
        if (player == nullptr)
            return;
        EverQuest->SlotshiftItemForPlayer(player, GetExplTargetItem(), GetSpell());
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(EverQuest_SlotshiftTransformSpellScript::CheckCast);
        OnEffectHit += SpellEffectFn(EverQuest_SlotshiftTransformSpellScript::HandleSlotshiftTransform, EFFECT_0, SPELL_EFFECT_DUMMY);
    }
};

// T1555, Flesh to Bone (EverQuest AA 186) targets an item in the bags the same way, and turns the whole stack into Bone Chips
class EverQuest_FleshToBoneSpellScript : public SpellScript
{
    PrepareSpellScript(EverQuest_FleshToBoneSpellScript);

    SpellCastResult CheckCast()
    {
        Player* player = GetCaster() != nullptr ? GetCaster()->ToPlayer() : nullptr;
        if (EverQuest->IsEnabled == false || player == nullptr)
            return SPELL_FAILED_SPELL_UNAVAILABLE;
        return EverQuestAA->CheckFleshToBone(player, GetExplTargetItem(), GetSpellInfo()->Id, GetSpell()->IsMWDryCheck() == false);
    }

    void HandleFleshToBone(SpellEffIndex /*effIndex*/)
    {
        if (Player* player = GetCaster() != nullptr ? GetCaster()->ToPlayer() : nullptr)
            EverQuestAA->HandleFleshToBone(player, GetExplTargetItem(), GetSpell());
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(EverQuest_FleshToBoneSpellScript::CheckCast);
        OnEffectHit += SpellEffectFn(EverQuest_FleshToBoneSpellScript::HandleFleshToBone, EFFECT_0, SPELL_EFFECT_DUMMY);
    }
};

void AddEverQuestItemScripts()
{
    new EverQuest_ItemScript();
    new EverQuest_AllItemScript();
    RegisterSpellScript(EverQuest_SlotshiftTransformSpellScript);
    RegisterSpellScript(EverQuest_FleshToBoneSpellScript);
}
