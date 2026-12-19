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

// MergedWorlds EverQuest AA (research 34 D1629; 34-A5, Lane CoH; scratch\lane\34a5\PLAN.md): the `script` and `active-script` abilities.  Each
// handler reads the SPAs it covers from the effect rows of the ranks in effect (mod_everquest_aa_effect kind 3), summed per SPA by
// RefreshAAEffects into the player's script values.  An ability any of whose effects no handler reads (or that has no effect row) is not yet
// available: a catalog finding, and with EverQuest.AA.SellUnhandledScripts 0 it is withheld, not live, so it cannot be bought and the ranks a
// character already holds are kept and do nothing (no refund: a free reset looks at `enabled` only).
//
// Group A (the first commit): periodic regeneration.  SPA 0 gives value x 0.01% of max health and SPA 15 value x 0.01% of max mana every 5 s, in
// and out of combat, as AltAdvancementCarriers.csv states for Innate Regeneration, Natural Healing, Mental Clarity and Body and Mind Rejuvenation
// (whole-percent WoW auras cannot hold these amounts)

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Log.h"
#include "Player.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"

#include <algorithm>

namespace
{
    constexpr uint16 SPA_SCRIPT_HEALTH_REGENERATION = 0;     // value x 0.01% of max health a tick
    constexpr uint16 SPA_SCRIPT_MANA_REGENERATION   = 15;    // value x 0.01% of max mana a tick
    constexpr uint32 SCRIPT_REGENERATION_TICK_MS    = 5000;
    constexpr int64  SCRIPT_REGENERATION_SCALE      = 10000; // value / 10000 of the maximum

    // A tick's gain: at least 1 while the value is above 0, so a small maximum still regenerates
    int32 GetRegenerationGain(uint32 maximum, int32 value)
    {
        if (value <= 0 || maximum == 0)
            return 0;
        int64 gain = int64(maximum) * int64(value) / SCRIPT_REGENERATION_SCALE;
        return int32(std::clamp<int64>(gain, 1, int64(maximum)));
    }
}

bool EverQuestAAMod::IsScriptSPAHandled(uint16 spa)
{
    switch (spa)
    {
        case SPA_SCRIPT_HEALTH_REGENERATION:
        case SPA_SCRIPT_MANA_REGENERATION:
        case EQ_AA_SPA_SCRIPT_IMPROVED_RECLAIM_ENERGY:
            return true;
        default:
            return IsMeleeScriptSPA(spa);   // group C
    }
}

void EverQuestAAMod::MarkUnhandledAbilities()
{
    bool sellUnhandled = EverQuest->ConfigAASellUnhandledScripts;

    // Group B: Healing Gift's carrier (SPA 274, a crit chance spell modifier) reaches heals only
    Catalog.HealOnlyModifierCarrierSpellIDs.clear();
    for (auto const& effectPair : Catalog.Effects)
        if (effectPair.second.SPA == EQ_AA_SPA_HEAL_CRIT_CHANCE && effectPair.second.Kind == EQ_AA_EFFECT_KIND_AURA && effectPair.second.Carrier != 0)
            Catalog.HealOnlyModifierCarrierSpellIDs.insert(effectPair.second.Carrier);
    for (auto& abilityPair : Catalog.Abilities)
    {
        EverQuestAAAbility& ability = abilityPair.second;
        if (ability.Kind != EQ_AA_KIND_SCRIPT && ability.Kind != EQ_AA_KIND_ACTIVE_SCRIPT)
            continue;
        // Every effect row of every rank must be in effect: a carrier row (kind 1, put on by the carrier pass whatever the ability's kind), or a
        // script row (kind 3, no carrier) whose SPA a handler reads
        uint32 rows = 0;
        bool handled = true;
        for (auto effectIt = Catalog.Effects.lower_bound(std::make_tuple(ability.ID, uint8(0), uint8(0)));
            effectIt != Catalog.Effects.end() && std::get<0>(effectIt->first) == ability.ID; ++effectIt)
        {
            EverQuestAAEffect const& effect = effectIt->second;
            ++rows;
            bool carrierRow = effect.Kind == EQ_AA_EFFECT_KIND_AURA && effect.Carrier != 0;
            bool scriptRow = effect.Kind == EQ_AA_EFFECT_KIND_SCRIPT && effect.Carrier == 0 && IsScriptSPAHandled(effect.SPA) == true;
            if (carrierRow == false && scriptRow == false)
                handled = false;
        }
        if (ability.Kind == EQ_AA_KIND_ACTIVE_SCRIPT)
            handled = false;    // No active-script handler yet (Area Taunt: group C; Dire Charm has no data, 34-A9)
        ability.NotYetAvailable = rows == 0 || handled == false;
        if (ability.NotYetAvailable == false)
        {
            ++Catalog.ScriptHandledCount;
            continue;
        }
        ++Catalog.ScriptUnhandledCount;
        if (sellUnhandled == false && ability.Live == true)
        {
            ability.Live = false;
            ++Catalog.ScriptWithheldCount;
        }
    }
}

bool EverQuestAAMod::IsHealOnlyModifierCarrier(uint32 spellID) const
{
    return Catalog.HealOnlyModifierCarrierSpellIDs.empty() == false && Catalog.HealOnlyModifierCarrierSpellIDs.count(spellID) != 0;
}

// A heal: a direct or periodic heal, and no damage (a lifetap's crit stays its own)
bool EverQuestAAMod::IsSpellAHealForModifierCarrier(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;
    bool heals = false;
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        SpellEffectInfo const& effect = spellInfo->Effects[effectIndex];
        if (effect.Effect == SPELL_EFFECT_HEAL || (effect.Effect == SPELL_EFFECT_APPLY_AURA && effect.ApplyAuraName == SPELL_AURA_PERIODIC_HEAL))
            heals = true;
        if (effect.Effect == SPELL_EFFECT_SCHOOL_DAMAGE || effect.Effect == SPELL_EFFECT_HEALTH_LEECH || effect.Effect == SPELL_EFFECT_WEAPON_DAMAGE
            || (effect.Effect == SPELL_EFFECT_APPLY_AURA && (effect.ApplyAuraName == SPELL_AURA_PERIODIC_DAMAGE || effect.ApplyAuraName == SPELL_AURA_PERIODIC_LEECH)))
            return false;
    }
    return heals;
}

int32 EverQuestAAMod::GetPlayerScriptValue(Player* player, uint16 spa)
{
    if (Active == false || player == nullptr)
        return 0;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return 0;
    auto valueIt = state->ScriptValues.find(spa);
    return valueIt != state->ScriptValues.end() ? valueIt->second : 0;
}

void EverQuestAAMod::UpdateAAScriptsForPlayer(Player* player, uint32 diff)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false || state->ScriptValues.empty() == true)
    {
        state->RegenTimerMS = 0;
        return;
    }
    state->RegenTimerMS += diff;
    if (state->RegenTimerMS < SCRIPT_REGENERATION_TICK_MS)
        return;
    state->RegenTimerMS -= SCRIPT_REGENERATION_TICK_MS;
    if (state->RegenTimerMS >= SCRIPT_REGENERATION_TICK_MS)
        state->RegenTimerMS = 0;    // A long stall gives one tick, never a burst
    if (player->IsAlive() == false)
        return;

    int32 healthGain = 0;
    int32 manaGain = 0;
    auto healthIt = state->ScriptValues.find(SPA_SCRIPT_HEALTH_REGENERATION);
    if (healthIt != state->ScriptValues.end() && player->GetHealth() < player->GetMaxHealth())
    {
        healthGain = GetRegenerationGain(player->GetMaxHealth(), healthIt->second);
        healthGain = int32(std::min<uint64>(uint64(healthGain), uint64(player->GetMaxHealth() - player->GetHealth())));
        if (healthGain > 0)
            player->ModifyHealth(healthGain);
    }
    auto manaIt = state->ScriptValues.find(SPA_SCRIPT_MANA_REGENERATION);
    uint32 maxMana = player->GetMaxPower(POWER_MANA);
    if (manaIt != state->ScriptValues.end() && maxMana != 0 && player->GetPower(POWER_MANA) < maxMana)
    {
        manaGain = GetRegenerationGain(maxMana, manaIt->second);
        manaGain = std::min<int32>(manaGain, int32(maxMana - player->GetPower(POWER_MANA)));
        if (manaGain > 0)
            player->ModifyPower(POWER_MANA, manaGain);
    }
    if (healthGain > 0 || manaGain > 0)
    {
        ++state->RegenTicks;
        state->LastRegenHealth = healthGain;
        state->LastRegenMana = manaGain;
    }
}

void EverQuestAAMod::BuildScriptLines(Player* player, std::vector<std::string>& lines)
{
    lines.push_back(fmt::format("Script abilities (34-A5): catalog {} handled, {} not yet available ({}); handled SPAs: 0 (health regeneration), 15 (mana regeneration), 241 (Improved Reclaim Energy), group C: 226 253 227 275 278 279 282 288 301 440",
        Catalog.ScriptHandledCount, Catalog.ScriptUnhandledCount,
        EverQuest->ConfigAASellUnhandledScripts == true ? std::string("still sold: EverQuest.AA.SellUnhandledScripts 1")
            : fmt::format("{} withheld: EverQuest.AA.SellUnhandledScripts 0", Catalog.ScriptWithheldCount)));
    if (Active == false || player == nullptr)
    {
        lines.push_back("AA is off");
        return;
    }
    EverQuestAAPlayerState* state = GetPlayerState(player);
    std::string valueText;
    for (auto const& valuePair : state->ScriptValues)
        valueText += fmt::format(" spa {}={};", valuePair.first, valuePair.second);
    lines.push_back(fmt::format("{}: script values:{}", player->GetName(), valueText.empty() == true ? std::string(" none") : valueText));
    lines.push_back(fmt::format("{}: regeneration ticks this login {}, last +{} health +{} mana; max health {}, max mana {}", player->GetName(), state->RegenTicks,
        state->LastRegenHealth, state->LastRegenMana, player->GetMaxHealth(), player->GetMaxPower(POWER_MANA)));
    // Group B, read where the core reads it: the pushback reduction (Spell::Delayed), the damage multiplier against undead (MeleeDamageBonusDone,
    // SpellDamageBonusDone) and the reclaim cap (ReclaimPetForPlayer)
    lines.push_back(fmt::format("{}: group B: pushback reduction {}%; damage against undead x{:.2f}, against beasts x{:.2f}; reclaim energy cap {}%", player->GetName(),
        player->GetTotalAuraModifier(SPELL_AURA_REDUCE_PUSHBACK),
        player->GetTotalAuraMultiplierByMiscMask(SPELL_AURA_MOD_DAMAGE_DONE_VERSUS, 1u << (CREATURE_TYPE_UNDEAD - 1)),
        player->GetTotalAuraMultiplierByMiscMask(SPELL_AURA_MOD_DAMAGE_DONE_VERSUS, 1u << (CREATURE_TYPE_BEAST - 1)),
        std::max<int32>(EQ_RECLAIM_PET_MAX_MANA_RETURN_PERCENT, GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_IMPROVED_RECLAIM_ENERGY))));
    lines.push_back(fmt::format("{}: group C this login: finishing blows {}; flurry rounds {} of {} swings ({} extra attacks); dragon punch knockbacks {}; superior mends {}; "
        "feign death cooldown cuts {} (last {} ms cut by {} ms); off-hand damage +{}%; bandage kept through damage {}; bash allowed {} with a shield, {} with a two-hander, turned away {}, cast {} (last at {}), damage events {}; channeling {}", player->GetName(), state->FinishingBlows, state->FlurryRounds, state->FlurryChances, state->FlurryExtraAttacks,
        state->DragonPunchKnockbacks, state->SuperiorMends, state->FeignCooldownCuts, state->LastFeignCooldownMS, state->LastFeignCooldownCutMS,
        player->GetTotalAuraModifier(SPELL_AURA_MOD_OFFHAND_DAMAGE_PCT), state->BandageDamageKept, state->BashShieldAllowed, state->BashTwoHandAllowed, state->BashRefused, state->BashCast, state->LastBashTarget.empty() == true ? "none" : state->LastBashTarget, state->BashDamageEvents,
        player->GetCurrentSpell(CURRENT_CHANNELED_SPELL) != nullptr ? player->GetCurrentSpell(CURRENT_CHANNELED_SPELL)->GetSpellInfo()->Id : 0));
}

// Group B (Healing Gift): a spell's crit chance for the player, from the core's own SpellDoneCritChance (its spell modifiers included, so a heal-only
// modifier carrier shows on a heal and not on a damage spell)
void EverQuestAAMod::BuildCritLines(Player* player, uint32 spellID, std::vector<std::string>& lines)
{
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
    if (player == nullptr || spellInfo == nullptr)
    {
        lines.push_back(fmt::format("spell {}: no such spell", spellID));
        return;
    }
    float critChance = player->SpellDoneCritChance(nullptr, spellInfo, spellInfo->GetSchoolMask(), BASE_ATTACK, false);
    lines.push_back(fmt::format("{}: crit chance of {} ({}): {:.2f}%; a heal Healing Gift reaches: {}", player->GetName(), spellID, spellInfo->SpellName[0],
        critChance, IsSpellAHealForModifierCarrier(spellInfo) == true ? "yes" : "no"));
}
