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

// MergedWorlds EverQuest AA 128, Mass Group Buff (T1555).  "Your next group buff affects everyone within its radius, at twice its mana cost, and your
// damage, healing and absorbs are increased by 30% for 20 seconds."  The button's spell is filled in by ShapeButtonSpell: two auras for damage and
// healing, and a third whose amount is 1 as long as the group buff is still to come.
//
// Who is reached besides the group: every other player in the radius whom the caster could cast the same spell on alone (the core's own check: friendly,
// in no duel, alive, in sight for the caster), with these limits for strangers, who can't be asked: nobody of the other faction outside the raid, and
// nobody flagged for PvP (or for free-for-all PvP) while the caster isn't, whatever EverQuest.Spells.UnflaggedCasterSkipsPvPAllies says.  Their pets are
// left out.  Levels follow the single cast's rule (IsSpellBlockedByMinTargetLevel), and a stronger buff of the same group stays (the core's spell groups).
// Not a group buff here: songs, a spell that changes the shape of those it lands on or hides them, one cast by an item or by another spell

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Cell.h"
#include "CellImpl.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Log.h"
#include "Player.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"

#include <algorithm>
#include <list>
#include <vector>

namespace
{
    constexpr int32 MASS_GROUP_BUFF_ABSORB_PERCENT = 30;
    constexpr uint32 POWER_WORD_SHIELD_SPELL_ID = 17;       // Its first rank
    // Absorbs worked out from a heal (Divine Aegis, Val'anyr's Protection of Ancient Kings, Scarab Brooch's Persistent Shield)
    constexpr uint32 ABSORB_SPELL_IDS_FROM_HEALS[] = { 47753, 64413, 26470 };
    // The nearest ones: a full raid's worth and more, so that a crowded town square is no heavier than a raid's own buff
    constexpr size_t MASS_GROUP_BUFF_MAX_STRANGERS = 60;

    // The button's mark on the player while the next group buff is waited for
    AuraEffect* GetWaitingMark(Player* player, uint32 buttonSpellID)
    {
        if (buttonSpellID == 0)
            return nullptr;
        AuraEffect* mark = player->GetAuraEffect(buttonSpellID, EQ_AA_MASS_GROUP_BUFF_WAITING_EFFECT, player->GetGUID());
        return mark != nullptr && mark->GetAmount() > 0 ? mark : nullptr;
    }
}

bool EverQuestAAMod::IsMassGroupBuffSpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr || spellInfo->World != MW_WORLD_NORRATH || spellInfo->IsPositive() == false || spellInfo->IsPassive() == true)
        return false;
    if (EverQuest->IsSpellAnEQSpell(spellInfo->Id) == false || EverQuest->IsSpellAnEQBardSong(spellInfo->Id) == true)
        return false;
    if (EverQuest->GetSpellDataForSpellID(spellInfo->Id).IllusionFormEQRaceID != 0)
        return false;
    bool isBuffForGroup = false;
    for (SpellEffectInfo const& effect : spellInfo->Effects)
    {
        if (effect.IsEffect() == false)
            continue;
        // A buff, a heal beside one, or the marks EverQuest spells carry; a group's teleport or summoning is none
        if (effect.Effect != SPELL_EFFECT_APPLY_AURA && effect.Effect != SPELL_EFFECT_HEAL && effect.Effect != SPELL_EFFECT_DUMMY)
            return false;
        if (effect.Effect == SPELL_EFFECT_DUMMY && effect.MiscValue == EQ_SPELLDUMMYTYPE_ILLUSIONPARENT)
            return false;
        if (effect.Effect != SPELL_EFFECT_APPLY_AURA)
            continue;
        if (effect.ApplyAuraName == SPELL_AURA_TRANSFORM || effect.ApplyAuraName == SPELL_AURA_MOD_SHAPESHIFT || effect.ApplyAuraName == SPELL_AURA_MOD_INVISIBILITY
            || effect.ApplyAuraName == SPELL_AURA_MOD_STEALTH)
            return false;
        if (effect.TargetA.GetTarget() == TARGET_UNIT_CASTER_AREA_PARTY)
            isBuffForGroup = true;
    }
    return isBuffForGroup;
}

// For every cast that costs something, as its preparation begins, and for a dry check, which gets the same answer and notes nothing
void EverQuestAAMod::HandleMassGroupBuffCost(Spell const* spell, int32& powerCost)
{
    if (Active == false || Catalog.MassGroupBuffSpellID == 0 || spell == nullptr || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
        return;
    Player* player = spell->GetCaster()->ToPlayer();
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    bool const isWide = GetWaitingMark(player, Catalog.MassGroupBuffSpellID) != nullptr && spell->IsTriggered() == false && spell->IsMWAutoFired() == false
        && spell->m_CastItem == nullptr && spellInfo->PowerType == POWER_MANA && IsMassGroupBuffSpell(spellInfo) == true
        && std::find(std::begin(Catalog.WarcrySpellIDs), std::end(Catalog.WarcrySpellIDs), spellInfo->Id) == std::end(Catalog.WarcrySpellIDs);
    if (isWide == true)
        powerCost *= 2;
    if (spell->IsMWDryCheck() == true)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (isWide == true)
    {
        state->MassGroupBuffCast = spell;
        state->MassGroupBuffCastSpellID = spellInfo->Id;
    }
    else if (state->MassGroupBuffCast == spell) // An earlier cast that never went off, whose place in memory this one has
        state->MassGroupBuffCast = nullptr;
}

void EverQuestAAMod::AddMassGroupBuffTargets(Spell* spell, std::list<WorldObject*>& targets, uint8 effectIndex)
{
    if (Active == false || Catalog.MassGroupBuffSpellID == 0 || spell == nullptr || effectIndex >= MAX_SPELL_EFFECTS || spell->m_CastItem != nullptr
        || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
        return;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo->Effects[effectIndex].TargetA.GetTarget() != TARGET_UNIT_CASTER_AREA_PARTY)
        return;
    Player* player = spell->GetCaster()->ToPlayer();
    EverQuestAAPlayerState const* state = GetPlayerState(player);
    if (state->MassGroupBuffCast != spell || state->MassGroupBuffCastSpellID != spellInfo->Id)
        return;

    // The group's own radius, as Spell::SelectImplicitAreaTargets has it
    float const radius = spellInfo->Effects[effectIndex].CalcRadius(player) * spell->GetSpellValue()->RadiusMod + player->GetLeewayBonusRadius();
    std::list<WorldObject*> found;
    Acore::WorldObjectSpellAreaTargetCheck check(radius, player, player, player, spellInfo, TARGET_CHECK_ALLY, nullptr);
    Acore::WorldObjectListSearcher<Acore::WorldObjectSpellAreaTargetCheck> searcher(player, found, check, GRID_MAP_TYPE_MASK_PLAYER);
    Cell::VisitObjects(player, searcher, radius);

    std::vector<Player*> strangers;
    for (WorldObject* object : found)
    {
        Player* stranger = object->ToPlayer();
        if (stranger == nullptr || stranger == player || std::find(targets.begin(), targets.end(), object) != targets.end())
            continue;
        if (player->IsFriendlyTo(stranger) == false || player->CanSeeOrDetect(stranger) == false)
            continue;
        if (stranger->GetTeamId() != player->GetTeamId() && player->IsInSameRaidWith(stranger) == false)
            continue;
        if (player->IsPvP() == false && (stranger->IsPvP() == true || stranger->HasUnitState(UNIT_STATE_ATTACK_PLAYER) == true))
            continue;
        if (player->IsFFAPvP() == false && stranger->IsFFAPvP() == true)
            continue;
        if (EverQuest->IsSpellBlockedByMinTargetLevel(spellInfo->Id, stranger, player, false) == true)
            continue;
        strangers.push_back(stranger);
    }
    size_t const inRadius = strangers.size();
    if (inRadius > MASS_GROUP_BUFF_MAX_STRANGERS)
    {
        std::nth_element(strangers.begin(), strangers.begin() + MASS_GROUP_BUFF_MAX_STRANGERS, strangers.end(), [player](Player const* left, Player const* right)
        {
            return player->GetExactDistSq(left) < player->GetExactDistSq(right);
        });
        strangers.resize(MASS_GROUP_BUFF_MAX_STRANGERS);
    }
    targets.insert(targets.end(), strangers.begin(), strangers.end());
    LOG_DEBUG(EQ_AA_LOG_CATEGORY, "Mass Group Buff: {}'s {} reaches {} of {} others within {:.1f} yards", player->GetName(), spellInfo->Id, strangers.size(), inRadius, radius);
}

void EverQuestAAMod::HandleMassGroupBuffCast(Player* player, Spell const* spell)
{
    if (Active == false || Catalog.MassGroupBuffSpellID == 0 || player == nullptr || spell == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->MassGroupBuffCast != spell)
        return;
    state->MassGroupBuffCast = nullptr;
    if (AuraEffect* mark = GetWaitingMark(player, Catalog.MassGroupBuffSpellID))
        mark->SetAmount(0);
}

void EverQuestAAMod::HandleMassGroupBuffAbsorb(Unit* unit, Aura* aura) const
{
    if (Active == false || Catalog.MassGroupBuffSpellID == 0 || unit == nullptr || aura == nullptr || aura->IsRemoved() == true || aura->GetType() != UNIT_AURA_TYPE)
        return;
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    if (spellInfo->HasAura(SPELL_AURA_SCHOOL_ABSORB) == false && spellInfo->HasAura(SPELL_AURA_MANA_SHIELD) == false)
        return;
    // Only as it is cast, or cast again: a login loads what is left of it, which is no new absorb
    if (spellInfo->IsPassive() == true || unit->IsInWorld() == false || aura->GetOwner() != unit || aura->GetDuration() != aura->GetMaxDuration())
        return;
    // A City of Heroes shield's amount is mod-cityofheroes's own: held to the class's limit, and what is left of the last one added
    if (spellInfo->World == MW_WORLD_PRIMAL_EARTH)
        return;
    // The core's own script for Power Word: Shield counts a bonus to healing already (Focused Power), so the button's too
    if (spellInfo->GetFirstRankSpell()->Id == POWER_WORD_SHIELD_SPELL_ID)
        return;
    // The heal these come from has the button's bonus already, and Divine Aegis adds what is left of the last one, which would be raised with every heal
    if (std::find(std::begin(ABSORB_SPELL_IDS_FROM_HEALS), std::end(ABSORB_SPELL_IDS_FROM_HEALS), spellInfo->Id) != std::end(ABSORB_SPELL_IDS_FROM_HEALS))
        return;
    Unit const* caster = aura->GetCaster();
    if (caster == nullptr || caster->IsPlayer() == false || caster->HasAura(Catalog.MassGroupBuffSpellID, caster->GetGUID()) == false)
        return;
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        AuraEffect* effect = aura->GetEffect(effectIndex);
        if (effect == nullptr || (effect->GetAuraType() != SPELL_AURA_SCHOOL_ABSORB && effect->GetAuraType() != SPELL_AURA_MANA_SHIELD) || effect->GetAmount() <= 0)
            continue;
        effect->SetAmount(effect->GetAmount() + CalculatePct(effect->GetAmount(), MASS_GROUP_BUFF_ABSORB_PERCENT));
    }
}
