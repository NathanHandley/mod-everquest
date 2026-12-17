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

// MergedWorlds EverQuest AA (research 34 D1628; 34-A4, Lane CoH; scratch\lane\34a4\PLAN.md): the `focus` abilities as a focus source beside the
// worn items.  At startup each live focus ability's ranks are cut into blocks (a focus SPA, then the limit SPAs after it, up to the next focus
// SPA) and each block is translated into the item focus engine's record by the rules of the converter's Tools\SoL\gen_item_focus.py, with the
// value taken as it is (the groomed AA values are WoW numbers: no item balance scale, no item cap).  A block that cannot be translated is left
// out and becomes a catalog finding (P-D4), never a focus that reaches spells EverQuest's would not.  RefreshAAEffects keeps the player's list;
// EverQuestMod::GetFocusBreakdownForPlayer reads it

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "Player.h"
#include "SpellInfo.h"
#include "SpellMgr.h"

#include <algorithm>
#include <cstdlib>

namespace
{
    // gen_item_focus.py's FOCUS_EFFECTS, plus the two SPAs only AA abilities use: 302 (a spell damage focus, Soul Abrasion) and 114 (EQ's aggro
    // bonus, Spell Casting Subtlety: a hate focus on every spell, songs included)
    constexpr uint16 SPA_HATE_AGGRO_BONUS = 114;
    constexpr uint16 SPA_HATE_FOCUS = 130;

    uint32 GetFocusTypeForSPA(uint16 spa)
    {
        switch (spa)
        {
            case 124: case 302: return EQ_ITEM_FOCUS_TYPE_DAMAGE;
            case 125: return EQ_ITEM_FOCUS_TYPE_HEALING;
            case 127: return EQ_ITEM_FOCUS_TYPE_CAST_TIME;
            case 128: return EQ_ITEM_FOCUS_TYPE_DURATION;
            case 129: return EQ_ITEM_FOCUS_TYPE_RANGE;
            case 131: return EQ_ITEM_FOCUS_TYPE_REAGENT;
            case 132: return EQ_ITEM_FOCUS_TYPE_MANA_COST;
            case SPA_HATE_FOCUS: case SPA_HATE_AGGRO_BONUS: return EQ_ITEM_FOCUS_TYPE_HATE_INCREASE;   // A negative value: the decrease
            default: return 0;
        }
    }

    // The limit SPAs (gen_item_focus.py's KNOWN_LIMITS, plus 385, the spell group)
    constexpr uint16 SPA_LIMIT_MAX_LEVEL = 134;
    constexpr uint16 SPA_LIMIT_RESIST = 135;
    constexpr uint16 SPA_LIMIT_TARGET = 136;
    constexpr uint16 SPA_LIMIT_EFFECT = 137;
    constexpr uint16 SPA_LIMIT_SPELL_TYPE = 138;
    constexpr uint16 SPA_LIMIT_SPELL = 139;
    constexpr uint16 SPA_LIMIT_MIN_DURATION = 140;
    constexpr uint16 SPA_LIMIT_INSTANT = 141;
    constexpr uint16 SPA_LIMIT_MIN_CAST = 143;
    constexpr uint16 SPA_LIMIT_SPELL_GROUP = 385;
    constexpr uint32 MS_PER_TICK = 6000;

    // gen_item_focus.py's TARGET_TRAITS and EFFECT_TRAITS (the converter's SpellFocusTraits); 0 for one with no trait
    uint32 GetTargetTrait(int32 targetType)
    {
        switch (targetType)
        {
            case 2: case 4: case 8: case 17: case 18: return 1;     // An area target
            case 6: return EQ_SPELL_FOCUS_TRAIT_SELF_TARGET;
            default: return 0;
        }
    }

    // 0 (the current hit points effect) is a real limit, so "none" is returned through found
    uint32 GetEffectTrait(int32 effect, bool& found)
    {
        found = true;
        switch (effect)
        {
            case 0: return 4;
            case 33: return 8;
            case 71: return 16;
            case 36: return 32;
            case 147: return 64;
            case 101: return 128;
            case 40: return 256;
            case 32: return 512;
            case 22: return 1024;
            case 88: return EQ_SPELL_FOCUS_TRAIT_SUCCOR_EFFECT;
            case 82: return EQ_SPELL_FOCUS_TRAIT_SUMMON_PLAYER_EFFECT;
            case 152: return EQ_SPELL_FOCUS_TRAIT_TEMPORARY_PET_EFFECT;
            default: found = false; return 0;
        }
    }

    char const* GetFocusTypeText(uint32 focusType)
    {
        switch (focusType)
        {
            case EQ_ITEM_FOCUS_TYPE_DAMAGE: return "damage";
            case EQ_ITEM_FOCUS_TYPE_HEALING: return "healing";
            case EQ_ITEM_FOCUS_TYPE_CAST_TIME: return "cast time";
            case EQ_ITEM_FOCUS_TYPE_DURATION: return "duration";
            case EQ_ITEM_FOCUS_TYPE_MANA_COST: return "mana cost";
            case EQ_ITEM_FOCUS_TYPE_RANGE: return "range";
            case EQ_ITEM_FOCUS_TYPE_REAGENT: return "reagent";
            case EQ_ITEM_FOCUS_TYPE_HATE_INCREASE: return "hate increase";
            case EQ_ITEM_FOCUS_TYPE_HATE_DECREASE: return "hate decrease";
            default: return "?";
        }
    }

    // One block's limit onto its record; false (with why) when the engine has no way to hold it
    bool ApplyLimit(EverQuestAACatalog const& catalog, EverQuestItemFocus& focus, uint16 spa, int32 value, std::string& why)
    {
        switch (spa)
        {
            case SPA_LIMIT_MAX_LEVEL:
                focus.MaxSpellLevel = uint32(std::max<int32>(value, 0));
                return true;
            case SPA_LIMIT_RESIST:
                if (value < 0)
                {
                    why = fmt::format("it excludes resist type {}, which a focus record has no field for", -value);
                    return false;
                }
                if (value > 0)
                    focus.ResistType = uint32(value);
                return true;
            case SPA_LIMIT_SPELL_TYPE:
                focus.SpellType = value == 1 ? 2 : 1;       // EQ's 0 is detrimental only and 1 is beneficial only
                return true;
            case SPA_LIMIT_MIN_DURATION:
                focus.MinDurationInMS = uint32(std::max<int32>(value, 0)) * MS_PER_TICK;
                return true;
            case SPA_LIMIT_INSTANT:
                focus.InstantType = value == 1 ? 1 : 2;
                return true;
            case SPA_LIMIT_MIN_CAST:
                focus.MinCastTimeInMS = uint32(std::max<int32>(value, 0));
                return true;
            case SPA_LIMIT_TARGET:
            {
                uint32 trait = GetTargetTrait(std::abs(value));
                if (trait == 0)
                {
                    why = fmt::format("its target limit {} has no trait", value);
                    return false;
                }
                (value < 0 ? focus.ExcludedTraits : focus.RequiredTraits) |= trait;
                return true;
            }
            case SPA_LIMIT_EFFECT:
            {
                bool found = false;
                uint32 trait = GetEffectTrait(std::abs(value), found);
                if (found == false)
                {
                    why = fmt::format("its effect limit {} has no trait", value);
                    return false;
                }
                (value < 0 ? focus.ExcludedTraits : focus.RequiredTraits) |= trait;
                return true;
            }
            case SPA_LIMIT_SPELL:
                if (value == 0)
                    return true;
                (value < 0 ? focus.ExcludedEQSpellIDs : focus.RequiredEQSpellIDs).push_back(uint32(std::abs(value)));
                return true;
            case SPA_LIMIT_SPELL_GROUP:
            {
                if (value == 0)
                    return true;
                auto groupIt = catalog.SpellGroupMembers.find(uint32(std::abs(value)));
                if (groupIt == catalog.SpellGroupMembers.end() || groupIt->second.empty() == true)
                {
                    // As TAKP: excluding a group with no member excludes nothing.  Requiring one reaches no spell, so the block is a finding
                    if (value < 0)
                        return true;
                    why = catalog.SpellGroupTablePresent == true ? fmt::format("its required spell group {} has no member", value)
                        : fmt::format("it requires spell group {} and mod_everquest_aa_spell_group is absent", value);
                    return false;
                }
                std::vector<uint32>& list = value < 0 ? focus.ExcludedEQSpellIDs : focus.RequiredEQSpellIDs;
                list.insert(list.end(), groupIt->second.begin(), groupIt->second.end());
                return true;
            }
            default:
                why = fmt::format("SPA {} is neither a focus nor a limit this module translates", spa);
                return false;
        }
    }
}

// Startup, LoadCatalog (the world thread).  Optional: absent leaves SpellGroupTablePresent false, never turns AA off
void EverQuestAAMod::LoadSpellGroups()
{
    Catalog.SpellGroupMembers.clear();
    Catalog.SpellGroupTablePresent = false;
    QueryResult tableResult = WorldDatabase.Query("SELECT COUNT(*) FROM `information_schema`.`COLUMNS` WHERE `TABLE_SCHEMA` = DATABASE() AND "
        "`TABLE_NAME` = 'mod_everquest_aa_spell_group' AND `COLUMN_NAME` IN ('spell_group', 'eq_spell_id')");
    if (tableResult == nullptr || tableResult->Fetch()[0].Get<uint64>() != 2)
        return;
    Catalog.SpellGroupTablePresent = true;
    if (QueryResult result = WorldDatabase.Query("SELECT `spell_group`, `eq_spell_id` FROM `mod_everquest_aa_spell_group` ORDER BY `spell_group`, `eq_spell_id`"))
    {
        do
        {
            Field* fields = result->Fetch();
            Catalog.SpellGroupMembers[fields[0].Get<uint32>()].push_back(fields[1].Get<uint32>());
        } while (result->NextRow());
    }
}

// D28: optional like the spell groups; absent, an AA focus's minimum cast time reads the capped cast time as an item's does
void EverQuestAAMod::LoadSpellCastTimes()
{
    Catalog.UncappedCastTimeBySpellID.clear();
    Catalog.SpellCastTimeTablePresent = false;
    QueryResult tableResult = WorldDatabase.Query("SELECT COUNT(*) FROM `information_schema`.`COLUMNS` WHERE `TABLE_SCHEMA` = DATABASE() AND "
        "`TABLE_NAME` = 'mod_everquest_aa_spell_cast_time' AND `COLUMN_NAME` IN ('spell_id', 'uncapped_cast_ms')");
    if (tableResult == nullptr || tableResult->Fetch()[0].Get<uint64>() != 2)
        return;
    Catalog.SpellCastTimeTablePresent = true;
    if (QueryResult result = WorldDatabase.Query("SELECT `spell_id`, `uncapped_cast_ms` FROM `mod_everquest_aa_spell_cast_time`"))
    {
        do
        {
            Field* fields = result->Fetch();
            Catalog.UncappedCastTimeBySpellID[fields[0].Get<uint32>()] = fields[1].Get<uint32>();
        } while (result->NextRow());
    }
}

uint32 EverQuestAAMod::GetUncappedCastTimeInMS(uint32 spellID) const
{
    if (Active == false)
        return 0;
    auto castIt = Catalog.UncappedCastTimeBySpellID.find(spellID);
    return castIt != Catalog.UncappedCastTimeBySpellID.end() ? castIt->second : 0;
}

// Startup, after LoadCatalogRows (Live is set) and before BuildCatalogFindings
void EverQuestAAMod::BuildCatalogFocuses()
{
    Catalog.FocusesByAAIDAndRank.clear();
    Catalog.FocusBlockCount = 0;
    Catalog.FocusBlockSkipCount = 0;
    for (auto const& abilityPair : Catalog.Abilities)
    {
        EverQuestAAAbility const& ability = abilityPair.second;
        if (ability.Live == false)
            continue;
        for (uint8 rank = 1; rank <= ability.Ranks; ++rank)
        {
            std::vector<EverQuestAAFocus> blocks;
            bool blockValid = false;
            std::string blockWhy;
            auto closeBlock = [&]()
            {
                if (blocks.empty() == true)
                    return;
                EverQuestAAFocus& last = blocks.back();
                if (blockValid == true && last.Focus.Percent != 0)
                {
                    ++Catalog.FocusBlockCount;
                    return;
                }
                ++Catalog.FocusBlockSkipCount;
                Catalog.Findings.push_back(fmt::format("ability {} ({}) rank {}: focus block {} (SPA {}) is not used: {}", ability.ID, ability.Name, uint32(rank),
                    uint32(last.Block), last.SourceSPA, blockValid == false ? blockWhy : std::string("its value is 0")));
                blocks.pop_back();
            };
            uint8 blockNumber = 0;
            for (auto effectIt = Catalog.Effects.lower_bound(std::make_tuple(ability.ID, rank, uint8(0)));
                effectIt != Catalog.Effects.end() && std::get<0>(effectIt->first) == ability.ID && std::get<1>(effectIt->first) == rank; ++effectIt)
            {
                EverQuestAAEffect const& effect = effectIt->second;
                if (effect.Kind != EQ_AA_EFFECT_KIND_FOCUS)
                    continue;
                if (uint32 focusType = GetFocusTypeForSPA(effect.SPA))
                {
                    closeBlock();
                    EverQuestAAFocus block;
                    block.AAID = ability.ID;
                    block.Rank = rank;
                    block.Block = ++blockNumber;
                    block.SourceSPA = effect.SPA;
                    block.IgnoresSongGate = effect.SPA == SPA_HATE_AGGRO_BONUS;
                    block.Focus.FocusType = focusType;
                    if ((effect.SPA == SPA_HATE_FOCUS || effect.SPA == SPA_HATE_AGGRO_BONUS) && effect.Value < 0)
                        block.Focus.FocusType = EQ_ITEM_FOCUS_TYPE_HATE_DECREASE;
                    block.Focus.Percent = uint32(std::abs(effect.Value));
                    blocks.push_back(std::move(block));
                    blockValid = true;
                    blockWhy.clear();
                    continue;
                }
                if (blocks.empty() == true)
                {
                    Catalog.Findings.push_back(fmt::format("ability {} ({}) rank {}: slot {} (SPA {}) is a limit before any focus effect", ability.ID, ability.Name,
                        uint32(rank), uint32(effect.Slot), effect.SPA));
                    continue;
                }
                if (blockValid == true && ApplyLimit(Catalog, blocks.back().Focus, effect.SPA, effect.Value, blockWhy) == false)
                    blockValid = false;
            }
            closeBlock();
            if (blocks.empty() == false)
                Catalog.FocusesByAAIDAndRank[std::make_pair(ability.ID, rank)] = std::move(blocks);
        }
    }
}

std::vector<EverQuestAAFocus const*> const* EverQuestAAMod::GetPlayerFocuses(Player* player)
{
    if (Active == false || player == nullptr)
        return nullptr;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return nullptr;
    return &state->Focuses;
}

void EverQuestAAMod::BuildFocusLines(Player* player, uint32 spellID, std::vector<std::string>& lines)
{
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
    if (spellInfo == nullptr)
    {
        lines.push_back(fmt::format("No spell {}", spellID));
        return;
    }
    EverQuestSpell const& spellData = EverQuest->GetSpellDataForSpellID(spellID);
    lines.push_back(fmt::format("Foci of {} for spell {} ({}; EQ spell {}, traits 0x{:X}); rule: {}; AA {}", player->GetName(), spellID, spellInfo->SpellName[0],
        spellData.EQSpellID, spellData.FocusTraits, EQ_AA_FOCUS_ADDS_TO_ITEM_FOCUS != 0 ? "sum (item + AA)" : "best-of (item or AA)",
        Active == true ? std::string("on") : "off: " + OffReason));
    std::vector<EverQuestAAFocus const*> const* aaFocuses = GetPlayerFocuses(player);
    lines.push_back(fmt::format("AA focus blocks in effect: {}", aaFocuses != nullptr ? aaFocuses->size() : 0));
    uint32 uncappedCastTime = GetUncappedCastTimeInMS(spellID);
    lines.push_back(fmt::format("cast time {} ms{}", spellInfo != nullptr ? std::max<int32>(spellInfo->CalcCastTime(), 0) : 0,
        uncappedCastTime != 0 ? fmt::format(", {} ms before the buff cap (an AA minimum cast time reads this, D28)", uncappedCastTime) : std::string("")));
    if (aaFocuses != nullptr)
        for (EverQuestAAFocus const* aaFocus : *aaFocuses)
            lines.push_back(fmt::format("  ability {} rank {} block {}: {} {}%", aaFocus->AAID, uint32(aaFocus->Rank), uint32(aaFocus->Block),
                GetFocusTypeText(aaFocus->Focus.FocusType), aaFocus->Focus.Percent));
    for (uint32 focusType = EQ_ITEM_FOCUS_TYPE_DAMAGE; focusType <= EQ_ITEM_FOCUS_TYPE_HATE_DECREASE; ++focusType)
    {
        EverQuestMod::FocusBreakdown breakdown;
        EverQuest->GetFocusBreakdownForPlayer(player, focusType, spellInfo, breakdown);
        if (breakdown.Skipped != nullptr)
        {
            lines.push_back(fmt::format("FOCUS type={} ({}) result=0 none: {}", focusType, GetFocusTypeText(focusType), breakdown.Skipped));
            continue;
        }
        lines.push_back(fmt::format("FOCUS type={} ({}) item={} (entry {}) aa={} (ability {} rank {}) result={}", focusType, GetFocusTypeText(focusType),
            breakdown.ItemPercent, breakdown.ItemTemplateID, breakdown.AAPercent, breakdown.AAID, uint32(breakdown.AARank), breakdown.Percent));
    }
}
