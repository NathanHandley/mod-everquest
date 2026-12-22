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

// EQ cast time: the worn cast time focus (the AA cast time focus arrives with it, through GetItemFocusPercentForPlayer), the bard song rule, and the
// cast speed helper aura that carries them.  Research 36-X2 (A2) moved these out of the retired class aura cast adjustments
// (EverQuest_ClassAuras.cpp, ApplyClassAuraCastAdjustmentsOnCheckCast and the prepare, cancel, clear and cast hooks after it) with the same
// behavior, and without the class parts, which were inert since 36-X1's convert.  The instant flag is reset at the strict check, the prepare and a
// cancel, which the Meta mechanic 28 (EverQuest_MetaMechanics.cpp, HandleCheckCast) relies on.  The helper is a class switch derived aura
// (EverQuest_ClassHandler.cpp, AddClassSwitchDerivedAuras), so a switch never parks it.  Threads: the player's map thread

#include "Player.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "EverQuest.h"
#include <cmath>

using namespace std;

// The two spells left of the retired class aura id range (D1741), the helper itself and Vah Shir Instincts, are not adjusted, as when the class
// aura range test (IsClassAuraSpell) covered them
static bool IsEQCastTimeKeptClassAuraSpell(uint32 spellID)
{
    if (spellID == 0)
        return false;
    return spellID == EverQuest->ConfigSystemCastSpeedHelperSpellID || spellID == EverQuest->ConfigSystemVahShirInstinctsSpellID;
}

void EverQuestMod::ApplyEQCastTimeOnCheckCast(Player* player, Spell* spell, bool strict)
{
    if (player == nullptr || spell == nullptr)
        return;

    // The held autorepeat spell (Auto Shot) is checked again before every shot (Unit::_UpdateAutoRepeatSpell), and Auto Shot keeps firing through casts that
    // do not reset combat timers.  Going on would wipe that cast's adjustments before it could spend them
    if (spell->GetSpellInfo() != nullptr && spell->GetSpellInfo()->HasAttribute(SPELL_ATTR2_AUTO_REPEAT) == true)
        return;

    // Only the strict check, before the core works out the cast time
    if (strict == false)
        return;
    if (spell->IsTriggered() == true || player->IsInWorld() == false)
        return;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr)
        return;

    // Every non-triggered cast check starts from a clean slate, so a check that failed after this point can never leave an adjustment behind
    player->SetInstantCast(false);
    uint32 helperSpellID = ConfigSystemCastSpeedHelperSpellID;
    if (helperSpellID != 0 && player->HasAura(helperSpellID) == true)
        player->RemoveAurasDueToSpell(helperSpellID);

    // A game identity form (MergedWorlds' Ragnarok Online form) puts the character's class away: only the worn focus, which is no class's
    if (sScriptMgr->OnPlayerCanUseClassAbilities(player) == false)
    {
        // TAKP gives an item's cast no cast time focus
        if (spell->m_CastItem == nullptr && IsSpellAnEQBardSong(spellInfo->Id) == false && spellInfo->CalcCastTime() > 0)
        {
            uint32 focusPercent = GetItemFocusPercentForPlayer(player, EQ_ITEM_FOCUS_TYPE_CAST_TIME, spellInfo);
            if (focusPercent > 0)
                ApplyCastSpeedHelperToPlayer(player, helperSpellID, (100.0f - (float)focusPercent) / 100.0f);
        }
        return;
    }
    if (IsEQCastTimeKeptClassAuraSpell(spellInfo->Id) == true)
        return;

    uint32 baseCastTimeInMS = spellInfo->CalcCastTime();
    float castTimeMultiplier = 1.0f;
    uint32 castTimeReductionPercent = 0;
    bool isBardSong = IsSpellAnEQBardSong(spellInfo->Id);

    // A worn focus shortens the cast, though not an item's (TAKP gives those no cast time focus)
    if (isBardSong == false && baseCastTimeInMS > 0 && spell->m_CastItem == nullptr)
        castTimeReductionPercent += GetItemFocusPercentForPlayer(player, EQ_ITEM_FOCUS_TYPE_CAST_TIME, spellInfo);

    // Bard, a song's cast time never changes
    if (isBardSong == true && baseCastTimeInMS > 0)
    {
        uint32 currentCastTimeInMS = spellInfo->CalcCastTime(player, spell);
        if (currentCastTimeInMS > 0 && currentCastTimeInMS != baseCastTimeInMS)
            castTimeMultiplier = (float)baseCastTimeInMS / (float)currentCastTimeInMS;
    }

    // A cut of 100% or more makes the cast instant
    if (castTimeReductionPercent >= 100)
        player->SetInstantCast(true);
    else if (castTimeReductionPercent > 0)
        castTimeMultiplier *= (100.0f - (float)castTimeReductionPercent) / 100.0f;
    ApplyCastSpeedHelperToPlayer(player, helperSpellID, castTimeMultiplier);
}

void EverQuestMod::ApplyCastSpeedHelperToPlayer(Player* player, uint32 helperSpellID, float castTimeMultiplier)
{
    if (helperSpellID == 0)
        return;
    if (castTimeMultiplier <= 0.0f || std::fabs(castTimeMultiplier - 1.0f) < 0.001f)
        return;
    SpellInfo const* helperSpellInfo = sSpellMgr->GetSpellInfo(helperSpellID);
    if (helperSpellInfo == nullptr)
        return;

    // The helper's amounts are handed in at creation, found by effect type so the converter's effect order is not assumed.  Any cost modifier effect the helper carries is left at zero,
    // since the cast being prepared has already been priced
    int32 baseAmounts[MAX_SPELL_EFFECTS] = { 0, 0, 0 };
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (helperSpellInfo->Effects[i].ApplyAuraName == SPELL_AURA_MOD_CASTING_SPEED_NOT_STACK)
        {
            // A positive amount divides the cast speed and a negative one multiplies it (Unit::ApplyCastTimePercentMod), so each direction has its own formula
            if (castTimeMultiplier < 1.0f)
                baseAmounts[i] = (int32)std::lround(100.0f * ((1.0f / castTimeMultiplier) - 1.0f));
            else
                baseAmounts[i] = -(int32)std::lround(100.0f * (castTimeMultiplier - 1.0f));
        }
    }
    Aura* helperAura = Aura::TryRefreshStackOrCreate(helperSpellInfo, MAX_EFFECT_MASK, player, player, baseAmounts);
    if (helperAura != nullptr)
        helperAura->ApplyForTargets();
}

// The cast time is locked in once the cast is prepared, so the helper has done its work
void EverQuestMod::FinishEQCastTimeOnPrepare(Player* player, Spell* spell)
{
    if (player == nullptr || spell == nullptr)
        return;
    if (spell->IsTriggered() == true)
        return;
    player->SetInstantCast(false);
    uint32 helperSpellID = ConfigSystemCastSpeedHelperSpellID;
    if (helperSpellID == 0)
        return;
    Aura* helperAura = player->GetAura(helperSpellID);
    if (helperAura == nullptr)
        return;
    player->RemoveAurasDueToSpell(helperSpellID);
}

// A cancelled cast keeps no adjustment
void EverQuestMod::HandleEQCastTimeOnCancel(Player* player, Spell* spell)
{
    if (player == nullptr || spell == nullptr)
        return;
    if (spell->IsTriggered() == true)
        return;
    player->SetInstantCast(false);
    ClearEQCastTimeForPlayer(player);
}

// Login, logout, a Norrath class leaving the set and the class switch's end
void EverQuestMod::ClearEQCastTimeForPlayer(Player* player)
{
    if (player == nullptr)
        return;
    player->SetInstantCast(false);
    uint32 helperSpellID = ConfigSystemCastSpeedHelperSpellID;
    if (helperSpellID != 0 && player->HasAura(helperSpellID) == true)
        player->RemoveAurasDueToSpell(helperSpellID);
}

// Only the helper comes off at the cast (the instant flag is reset at the prepare and a cancel)
void EverQuestMod::HandleEQCastTimeOnCast(Player* player, Spell* spell)
{
    if (player == nullptr || spell == nullptr)
        return;
    if (spell->IsTriggered() == true)
        return;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr)
        return;
    if (IsEQCastTimeKeptClassAuraSpell(spellInfo->Id) == true)
        return;
    uint32 helperSpellID = ConfigSystemCastSpeedHelperSpellID;
    if (helperSpellID != 0 && player->HasAura(helperSpellID) == true)
        player->RemoveAurasDueToSpell(helperSpellID);
}
