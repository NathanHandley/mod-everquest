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

// MergedWorlds EverQuest AA 193, Act of Valor (T1555): "Gives 50% of your current health to a group member without killing you, then reduces the damage you
// take by 30% for 15 seconds."  EverQuest's own gave all of it and killed the Paladin.
// The button asks the client for no target (its spell has no effect in EverQuest's data, so the converter writes one empty effect): the group member is
// the player's selected one, checked here.  The 30% are the button's own aura, filled in by ShapeButtonSpell.  A refused press costs no reuse time

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Player.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "ThreatManager.h"
#include "Unit.h"

namespace
{
    constexpr float ACT_OF_VALOR_RANGE_IN_YARDS = 40.0f; // As Lay on Hands
}

// The group member who gets the health, or nullptr with the reason
Player* EverQuestAAMod::GetActOfValorTarget(Player* player, SpellCastResult& res) const
{
    Unit* selected = player->GetSelectedUnit();
    Player* target = selected != nullptr ? selected->ToPlayer() : nullptr;
    if (target == nullptr || target == player || player->IsFriendlyTo(target) == false)
        res = SPELL_FAILED_BAD_TARGETS;
    else if (player->IsInSameGroupWith(target) == false)
        res = SPELL_FAILED_TARGET_NOT_IN_PARTY;
    else if (target->IsAlive() == false)
        res = SPELL_FAILED_TARGETS_DEAD;
    else if (target->IsFullHealth() == true)
        res = SPELL_FAILED_ALREADY_AT_FULL_HEALTH;
    else if (player->IsWithinCombatRange(target, ACT_OF_VALOR_RANGE_IN_YARDS) == false)
        res = SPELL_FAILED_OUT_OF_RANGE;
    else if (player->IsWithinLOSInMap(target) == false)
        res = SPELL_FAILED_LINE_OF_SIGHT;
    else
    {
        res = SPELL_CAST_OK;
        return target;
    }
    return nullptr;
}

// OnSpellCheckCast of the button.  True when refused (res set)
bool EverQuestAAMod::HandleActOfValorCheckCast(Player* player, SpellCastResult& res)
{
    if (IsAASpellGranted(player, Catalog.ActOfValorSpellID) == false)
    {
        res = SPELL_FAILED_SPELL_UNAVAILABLE;
        return true;
    }
    return GetActOfValorTarget(player, res) == nullptr;
}

// OnSpellCast of the button.  True when the health was given
bool EverQuestAAMod::HandleActOfValorCast(Player* player)
{
    SpellCastResult res = SPELL_CAST_OK;
    Player* target = GetActOfValorTarget(player, res);
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(Catalog.ActOfValorSpellID);
    if (target == nullptr || spellInfo == nullptr)
        return false;
    // Half of an odd number is rounded down, so at least 1 is left
    uint32 const health = player->GetHealth() / 2;

    // A cost and no damage: nothing answers it, and it interrupts no cast
    player->ModifyHealth(-int32(health));
    HealInfo healInfo(player, target, health, spellInfo, spellInfo->GetSchoolMask());
    int32 const gain = player->HealBySpell(healInfo);

    // As for every heal the core lands itself: whoever helps a fighter is in the fight, with half the healing as threat
    if (target->IsInCombat() == true)
        player->SetInCombatWith(target);
    if (gain > 0)
        target->GetThreatMgr().ForwardThreatForAssistingMe(player, float(gain) * 0.5f, spellInfo);
    if (target->IsPvP() == true && player->duel == nullptr)
        player->UpdatePvP(true);
    LOG_DEBUG(EQ_AA_LOG_CATEGORY, "Act of Valor: {} gives {} health to {}, who gets {}", player->GetName(), health, target->GetName(), gain);
    return true;
}
