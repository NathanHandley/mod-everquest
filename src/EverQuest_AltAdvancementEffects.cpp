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

// MergedWorlds EverQuest AA (research 34; 34-A3 C4, Lane CoH; scratch\lane\34A3-PLAN.md 3.4 and 13.H3, 13.L5, 13.L10): the temporary spells of
// the active abilities in effect (D1630, D1633) and the carrier auras of the passive ones (D1627), both worked out from the ranks in effect
// (D1982; across the seated classes an ability with a spell counts once at the highest rank, D1620a, and a passive one once per class, each at
// its own rank, T1447).  Nothing here writes to the database (D1624): the spells are learned as
// temporary spells and the carriers are derived, so a relog or a class switch puts them on again from the module's tables.  Each call runs on the
// thread that owns the player (its map thread, the world thread at the login load, a command, or the class switch reload): no lock

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Log.h"
#include "MWClasses.h"
#include "Player.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "WorldPacket.h"
#include "WorldSession.h"

#include <algorithm>
#include <limits>
#include <set>
#include <tuple>

namespace
{
    bool IsAAKindWithSpell(uint8 kind)
    {
        return kind == EQ_AA_KIND_ACTIVE || kind == EQ_AA_KIND_ACTIVE_SCRIPT || kind == EQ_AA_KIND_ACTIVE_TOGGLE;
    }

    // The spells of the active ranks in effect: spell id -> (aa_id, rank).  Only the rank in effect has its spell, so a lower rank's spell is
    // not wanted once a higher one is in effect.  Spell 0 grants nothing (P-D4)
    void CollectWantedAASpells(EverQuestAACatalog const& catalog, std::map<uint16, uint8> const& effectiveRanks, std::map<uint32, std::pair<uint16, uint8>>& wanted)
    {
        wanted.clear();
        for (auto const& effectivePair : effectiveRanks)
        {
            EverQuestAAAbility const* ability = catalog.GetAbility(effectivePair.first);
            if (ability == nullptr || ability->Live == false || IsAAKindWithSpell(ability->Kind) == false)
                continue;
            EverQuestAARank const* rank = catalog.GetRank(effectivePair.first, effectivePair.second);
            if (rank == nullptr || rank->SpellID == 0 || sSpellMgr->GetSpellInfo(rank->SpellID) == nullptr || catalog.SkippedActiveSpellIDs.count(rank->SpellID) != 0)
                continue;   // C4 review L3: a spell with a learn-spell effect is a catalog finding, never granted
            wanted.emplace(rank->SpellID, std::make_pair(effectivePair.first, effectivePair.second));
        }
    }

    // T1447 (Nathan "They should add up and stack"): the ranks whose passive effects count, by aa_id.  The same passive ability of two or three
    // seated classes is here once per class, each at the class's own rank, so its effects add up.  An ability with a spell is here once, at the
    // highest rank.  With one class seated this is the effective ranks as they are
    void CollectRanksForEffects(EverQuestAACatalog const& catalog, std::map<uint8, std::map<uint16, uint8>> const& classRanks, std::map<uint16, uint8> const& effectiveRanks,
        std::vector<std::pair<uint16, uint8>>& ranksForEffects)
    {
        ranksForEffects.clear();
        for (auto const& effectivePair : effectiveRanks)
        {
            EverQuestAAAbility const* ability = catalog.GetAbility(effectivePair.first);
            if (ability == nullptr || IsAAKindWithSpell(ability->Kind) == true)
            {
                ranksForEffects.push_back(effectivePair);
                continue;
            }
            for (auto const& classPair : classRanks)
            {
                auto rankIt = classPair.second.find(effectivePair.first);
                if (rankIt != classPair.second.end())
                    ranksForEffects.push_back(*rankIt);
            }
        }
    }

    // D1627: per carrier, the sum over the ranks that count (CollectRanksForEffects) of their aura effect values (each rank row holds its own
    // total, so ranks below it are not added)
    // T1627: Return Kick's parry is a percent and has its own effect on the carrier, whose first one is a rating (Double Riposte's)
    void CollectCarrierAmounts(EverQuestAACatalog const& catalog, std::vector<std::pair<uint16, uint8>> const& ranksForEffects, std::map<uint32, int32>& amounts,
        int32& returnKickParryPercent)
    {
        amounts.clear();
        returnKickParryPercent = 0;
        for (auto const& effectivePair : ranksForEffects)
        {
            EverQuestAAAbility const* ability = catalog.GetAbility(effectivePair.first);
            if (ability == nullptr || ability->Live == false)
                continue;
            for (auto effectIt = catalog.Effects.lower_bound(std::make_tuple(effectivePair.first, effectivePair.second, uint8(0)));
                effectIt != catalog.Effects.end() && std::get<0>(effectIt->first) == effectivePair.first && std::get<1>(effectIt->first) == effectivePair.second; ++effectIt)
            {
                EverQuestAAEffect const& effect = effectIt->second;
                if (effect.Kind != EQ_AA_EFFECT_KIND_AURA || effect.Carrier == 0 || catalog.CarrierSpellIDs.count(effect.Carrier) == 0)
                    continue;
                if (effect.AAID == EQ_AA_RETURN_KICK && effect.Carrier == catalog.ReturnKickCarrierSpellID)
                {
                    returnKickParryPercent += effect.Value;
                    continue;
                }
                int64 sum = int64(amounts[effect.Carrier]) + int64(effect.Value);
                amounts[effect.Carrier] = int32(std::clamp<int64>(sum, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max()));
            }
        }
    }

    bool CanRefreshEffectsFor(Player* player)
    {
        return player != nullptr && player->IsInWorld() == true && player->GetSession() != nullptr && player->GetSession()->PlayerLogout() == false;
    }
}

// 13.H3: grant the wanted spells the character does not have: never one it knows already, never a gated class spell (the class spell gate would
// adopt or drop it); each skip logged once a login.  Returns the count granted
static uint32 GrantWantedAASpells(Player* player, EverQuestAAPlayerState* state, std::map<uint32, std::pair<uint16, uint8>> const& wanted)
{
    uint32 granted = 0;
    for (auto const& wantedPair : wanted)
    {
        uint32 spellID = wantedPair.first;
        if (state->GrantedSpellIDs.count(spellID) != 0)
        {
            if (player->HasSpell(spellID) == true)
                continue;
            state->GrantedSpellIDs.erase(spellID);  // C4 review L2: taken off by something else (a GM .unlearn): granted again below
        }
        bool known = player->HasSpell(spellID);
        if (known == true || sMWClassMgr->IsGatedSpell(spellID) == true)
        {
            if (state->SkippedSpellsLogged.insert(spellID).second == true)
                LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): spell {} of ability {} rank {} not granted: {}", player->GetName(), player->GetGUID().GetCounter(),
                    spellID, wantedPair.second.first, uint32(wantedPair.second.second), known == true ? "the character knows it already" : "a class spell gate owns it");
            continue;
        }
        player->learnSpell(spellID, true);
        if (player->HasSpell(spellID) == false)
        {
            if (state->SkippedSpellsLogged.insert(spellID).second == true)
                LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): spell {} of ability {} rank {} not granted: the core did not take it", player->GetName(),
                    player->GetGUID().GetCounter(), spellID, wantedPair.second.first, uint32(wantedPair.second.second));
            continue;
        }
        state->GrantedSpellIDs.insert(spellID);
        ++granted;
    }
    return granted;
}

void EverQuestAAMod::RebuildAASpellsAtLoad(Player* player)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return;
    // 13.H3 step 1 and 2: a no-op today (a new Player at login; the switch reload clears m_spells before this), kept so a tracked spell is never
    // orphaned if a reload ever keeps temporaries
    bool sendPacket = player->IsInWorld();
    for (uint32 spellID : state->GrantedSpellIDs)
        player->removeSpell(spellID, SPEC_MASK_ALL, true, sendPacket);
    state->GrantedSpellIDs.clear();
    // Step 3: the grant pass, for the classes seated now
    std::map<uint16, uint8> effectiveRanks;
    ComputeEffectiveRanks(player, effectiveRanks);
    std::map<uint32, std::pair<uint16, uint8>> wanted;
    CollectWantedAASpells(Catalog, effectiveRanks, wanted);
    uint32 granted = GrantWantedAASpells(player, state, wanted);
    if (granted != 0)
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): load: {} temporary spells granted", player->GetName(), player->GetGUID().GetCounter(), granted);
}

void EverQuestAAMod::RefreshAAEffects(Player* player, char const* why)
{
    if (Active == false || CanRefreshEffectsFor(player) == false)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return;
    // C5: every rank-changing path (buy, GM learn, the paid, GM and free resets) and every level or class change runs this: the state is pushed
    MarkAAStateChanged(player);
    std::map<uint16, uint8> effectiveRanks;
    ComputeEffectiveRanks(player, effectiveRanks);
    std::map<uint8, std::map<uint16, uint8>> classRanks;
    ComputeClassRanksInEffect(player, classRanks);
    std::vector<std::pair<uint16, uint8>> ranksForEffects;
    CollectRanksForEffects(Catalog, classRanks, effectiveRanks, ranksForEffects);

    // 34-A4 (D1628): the focus blocks of the ranks in effect, for the focus lookup (memory only, like the carriers).  T1447: the same block of
    // several classes' ranks side by side, as GetFocusBreakdownForPlayer adds those up
    std::vector<EverQuestAAFocus const*> const focusesBefore = std::move(state->Focuses);
    state->Focuses.clear();
    for (auto const& effectivePair : ranksForEffects)
    {
        auto focusIt = Catalog.FocusesByAAIDAndRank.find(effectivePair);
        if (focusIt == Catalog.FocusesByAAIDAndRank.end())
            continue;
        for (EverQuestAAFocus const& focus : focusIt->second)
            state->Focuses.push_back(&focus);
    }
    std::stable_sort(state->Focuses.begin(), state->Focuses.end(), [](EverQuestAAFocus const* left, EverQuestAAFocus const* right)
    {
        return std::tie(left->AAID, left->Block) < std::tie(right->AAID, right->Block);
    });

    // T1555: Poison Mastery has no effect row.  One class has it, so its rank is the character's
    auto poisonIt = effectiveRanks.find(EQ_AA_POISON_MASTERY);
    EverQuestAAAbility const* poisonAbility = Catalog.GetAbility(EQ_AA_POISON_MASTERY);
    state->PoisonMasteryRank = poisonIt != effectiveRanks.end() && poisonAbility != nullptr && poisonAbility->Live == true ? poisonIt->second : 0;

    // 34-A5 (D1629): the script values of the ranks that count, per handled SPA (each rank row holds its own total, as the carriers' do)
    std::map<uint16, int32> scriptValues;
    std::map<int32, int32> instrumentValues;
    std::map<int32, int32> doubleRiposteValues;
    for (auto const& effectivePair : ranksForEffects)
    {
        EverQuestAAAbility const* ability = Catalog.GetAbility(effectivePair.first);
        if (ability == nullptr || ability->Live == false || (ability->Kind != EQ_AA_KIND_SCRIPT && ability->Kind != EQ_AA_KIND_ACTIVE_SCRIPT))
            continue;
        for (auto effectIt = Catalog.Effects.lower_bound(std::make_tuple(effectivePair.first, effectivePair.second, uint8(0)));
            effectIt != Catalog.Effects.end() && std::get<0>(effectIt->first) == effectivePair.first && std::get<1>(effectIt->first) == effectivePair.second; ++effectIt)
        {
            EverQuestAAEffect const& effect = effectIt->second;
            if (effect.Kind != EQ_AA_EFFECT_KIND_SCRIPT || effect.Carrier != 0 || IsScriptSPAHandled(effect.SPA) == false)
                continue;
            // Group D (Lane Core's C1): an SPA 260 row counts for its own instrument type only, so it goes into InstrumentValues and never
            // into ScriptValues (Instrument Mastery's four types and Singing Mastery would sum there into a value no song has)
            if (effect.SPA == EQ_AA_SPA_SCRIPT_INSTRUMENT_MOD)
            {
                int64 instrumentSum = int64(instrumentValues[effect.Misc]) + int64(effect.Value);
                instrumentValues[effect.Misc] = int32(std::clamp<int64>(instrumentSum, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max()));
                continue;
            }
            // Research 38-P: an SPA 224 row counts for its own base2 only (a second counter swing, or Return Kick's Flying Kick), so it goes into
            // DoubleRiposteValues and never into ScriptValues
            if (effect.SPA == EQ_AA_SPA_SCRIPT_GIVE_DOUBLE_RIPOSTE)
            {
                int64 doubleRiposteSum = int64(doubleRiposteValues[effect.Misc]) + int64(effect.Value);
                doubleRiposteValues[effect.Misc] = int32(std::clamp<int64>(doubleRiposteSum, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max()));
                continue;
            }
            // T1447: a highest level, not an amount: the higher one counts, two classes never reach twice the level
            if (effect.SPA == EQ_AA_SPA_SCRIPT_FINISHING_BLOW_LEVEL)
            {
                scriptValues[effect.SPA] = std::max(scriptValues[effect.SPA], effect.Value);
                continue;
            }
            // T1555, Acrobatics: a second class takes its share of what is left (50 and 50 give 75), the cast time's rule from T1447, as two full
            // ranks added up would end all falling damage.  Rounded down to a whole percent
            if (effect.SPA == EQ_AA_SPA_SCRIPT_REDUCE_FALL_DAMAGE)
            {
                int32 left = (100 - scriptValues[effect.SPA]) * (100 - std::clamp<int32>(effect.Value, 0, 100));
                scriptValues[effect.SPA] = 100 - (left + 99) / 100;
                continue;
            }
            int64 sum = int64(scriptValues[effect.SPA]) + int64(effect.Value);
            scriptValues[effect.SPA] = int32(std::clamp<int64>(sum, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max()));
        }
    }
    bool const scriptValuesChanged = scriptValues != state->ScriptValues || instrumentValues != state->InstrumentValues ||
        doubleRiposteValues != state->DoubleRiposteValues;
    state->ScriptValues = std::move(scriptValues);
    state->InstrumentValues = std::move(instrumentValues);
    state->DoubleRiposteValues = std::move(doubleRiposteValues);

    // Spells: take back what this module granted and is no longer wanted (a lower rank under a higher one, a class unseated, a reset, a held
    // rank), then grant the rest (13.H3)
    std::map<uint32, std::pair<uint16, uint8>> wanted;
    CollectWantedAASpells(Catalog, effectiveRanks, wanted);
    uint32 takenBack = 0;
    for (auto spellIt = state->GrantedSpellIDs.begin(); spellIt != state->GrantedSpellIDs.end();)
    {
        if (wanted.count(*spellIt) != 0)
        {
            ++spellIt;
            continue;
        }
        player->removeSpell(*spellIt, SPEC_MASK_ALL, true);
        spellIt = state->GrantedSpellIDs.erase(spellIt);
        ++takenBack;
    }
    uint32 granted = GrantWantedAASpells(player, state, wanted);

    // 36-X6: a toggle aura whose rank is not in effect comes off.  The take-back above cannot see all of them: a login and a class switch rebuild
    // GrantedSpellIDs for the classes seated now, while an aura saved or parked with its toggle on comes back by itself.  The toggles' readers test the
    // aura alone, so this pass is what keeps them right
    for (uint32 toggleSpellID : Catalog.ToggleSpellIDs)
    {
        if (wanted.count(toggleSpellID) != 0 || player->HasAura(toggleSpellID) == false)
            continue;
        player->RemoveAurasDueToSpell(toggleSpellID);
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): effects at {}: toggle aura {} taken off (its rank is not in effect)", player->GetName(),
            player->GetGUID().GetCounter(), why, toggleSpellID);
    }

    // Carriers (D1627, 13.L5): every carrier of the catalog, so one whose sum fell to 0 (a reset, a held rank, a class unseated) comes off.
    // The aura there: its amount changed on effect 0; absent: added once, then the amount; a sum of 0: taken off.  The custom amount is kept
    // from the core's recalculation
    std::map<uint32, int32> amounts;
    int32 returnKickParryPercent = 0;
    CollectCarrierAmounts(Catalog, ranksForEffects, amounts, returnKickParryPercent);
    uint32 carrierChanges = 0;
    for (uint32 carrierID : Catalog.CarrierSpellIDs)
    {
        auto amountIt = amounts.find(carrierID);
        int32 amount = amountIt != amounts.end() ? amountIt->second : 0;
        Aura* aura = player->GetAura(carrierID, player->GetGUID());
        int32 parryPercent = carrierID == Catalog.ReturnKickCarrierSpellID ? returnKickParryPercent : 0;
        if (amount == 0 && parryPercent == 0)
        {
            if (aura != nullptr)
            {
                player->RemoveAura(aura);
                ++carrierChanges;
            }
            continue;
        }
        // Return Kick's parry effect is there only with Return Kick: the core lets whoever has such an effect parry, even with an amount of 0, and Double
        // Riposte's owners use the same carrier.  So the carrier goes on anew when that changes
        bool const isReturnKickCarrier = Catalog.ReturnKickCarrierSpellID != 0 && carrierID == Catalog.ReturnKickCarrierSpellID;
        if (aura != nullptr && isReturnKickCarrier == true && (aura->GetEffect(EFFECT_1) != nullptr) != (parryPercent != 0))
        {
            player->RemoveAura(aura);
            aura = nullptr;
        }
        if (aura == nullptr)
        {
            if (isReturnKickCarrier == true)
                aura = player->AddAura(sSpellMgr->GetSpellInfo(carrierID), parryPercent != 0 ? (1 << EFFECT_0) | (1 << EFFECT_1) : 1 << EFFECT_0, player);
            else
                aura = player->AddAura(carrierID, player);
            if (aura == nullptr)
            {
                LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): carrier {} could not be put on (amount {})", player->GetName(), player->GetGUID().GetCounter(),
                    carrierID, amount != 0 ? amount : parryPercent);
                continue;
            }
            ++carrierChanges;
        }
        AuraEffect* effect = aura->GetEffect(EFFECT_0);
        if (effect == nullptr)
            continue;
        effect->SetCanBeRecalculated(false);
        if (effect->GetAmount() != amount)
        {
            effect->ChangeAmount(amount);
            ++carrierChanges;
        }
        AuraEffect* parryEffect = isReturnKickCarrier == true ? aura->GetEffect(EFFECT_1) : nullptr;
        if (parryEffect == nullptr)
            continue;
        parryEffect->SetCanBeRecalculated(false);
        if (parryEffect->GetAmount() != parryPercent)
        {
            parryEffect->ChangeAmount(parryPercent);
            ++carrierChanges;
        }
    }

    if (granted != 0 || takenBack != 0 || carrierChanges != 0 || focusesBefore != state->Focuses || scriptValuesChanged == true)
    {
        std::string scriptText;
        for (auto const& valuePair : state->ScriptValues)
            scriptText += fmt::format(" {}={}", valuePair.first, valuePair.second);
        for (auto const& instrumentPair : state->InstrumentValues)
            scriptText += fmt::format(" 260/{}={}", instrumentPair.first, instrumentPair.second);
        for (auto const& valuePair : state->DoubleRiposteValues)
            scriptText += fmt::format(" 224/{}={}", valuePair.first, valuePair.second);
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): effects at {}: {} spells granted, {} spells taken back, {} carrier changes, {} focus blocks, script values{}",
            player->GetName(), player->GetGUID().GetCounter(), why, granted, takenBack, carrierChanges, state->Focuses.size(), scriptText.empty() == true ? std::string(" none") : scriptText);
    }
}

void EverQuestAAMod::ApplyAASpellReuse(Player* player, uint32 spellID)
{
    if (Active == false || player == nullptr)
        return;
    // C4 review L4: the catalog first, so a cast of any other spell creates no AA state
    auto reuseIt = Catalog.ActiveSpellReuseSeconds.find(spellID);
    if (reuseIt == Catalog.ActiveSpellReuseSeconds.end() || reuseIt->second == 0)
        return;     // No reuse in the catalog: the spell's own cooldown stays
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->GrantedSpellIDs.count(spellID) == 0)
        return;     // Not this module's grant.  AA spells must not be taught elsewhere (13.H3; .eqaa check reports one that is), so this is a fallback
    uint32 reuseInMS = std::min<uint32>(reuseIt->second, 0xFFFFFFFFu / IN_MILLISECONDS) * IN_MILLISECONDS;
    player->AddSpellCooldown(spellID, 0, reuseInMS);
    if (player->GetSession() != nullptr)
    {
        WorldPacket cooldownPacket;
        player->BuildCooldownPacket(cooldownPacket, SPELL_COOLDOWN_FLAG_NONE, spellID, reuseInMS);
        player->SendDirectMessage(&cooldownPacket);
    }
}

void EverQuestAAMod::AddCarrierSpellIDs(std::unordered_set<uint32>& spellIDs) const
{
    if (Active == false)
        return;
    spellIDs.insert(Catalog.CarrierSpellIDs.begin(), Catalog.CarrierSpellIDs.end());
}

void EverQuestAAMod::BuildEffectStateLines(Player* player, std::vector<std::string>& lines)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    // 13.H3 (the check before R9): every active spell of the seated classes' slots, known or not, and whether this module granted it
    std::set<uint32> spellIDs;
    for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
    {
        uint8 eqClass = GetSlotEQClass(player, slot);
        if (eqClass == 0 || eqClass > EQ_AA_HIGHEST_EQCLASS)
            continue;
        for (EverQuestAATreeSlot const& slotRow : Catalog.SlotsByClass[eqClass])
        {
            EverQuestAAAbility const* ability = Catalog.GetAbility(slotRow.AAID);
            if (ability == nullptr || IsAAKindWithSpell(ability->Kind) == false)
                continue;
            for (uint8 rank = 1; rank <= ability->Ranks; ++rank)
            {
                EverQuestAARank const* rankRow = Catalog.GetRank(slotRow.AAID, rank);
                if (rankRow != nullptr && rankRow->SpellID != 0)
                    spellIDs.insert(rankRow->SpellID);
            }
        }
    }
    std::string spellText;
    for (uint32 spellID : spellIDs)
        spellText += fmt::format(" {} {}{};", spellID, player->HasSpell(spellID) == true ? "known" : "not known",
            state->GrantedSpellIDs.count(spellID) != 0 ? " (granted)" : "");
    lines.push_back(fmt::format("active spells:{}", spellText.empty() == true ? std::string(" none") : spellText));
    // D1627: each carrier's amount as it is on the character (effect 0), not as worked out
    std::string carrierText;
    for (uint32 carrierID : Catalog.CarrierSpellIDs)
    {
        Aura* aura = player->GetAura(carrierID, player->GetGUID());
        AuraEffect* effect = aura != nullptr ? aura->GetEffect(EFFECT_0) : nullptr;
        carrierText += aura == nullptr ? fmt::format(" {}=none", carrierID) : fmt::format(" {}={}", carrierID, effect != nullptr ? effect->GetAmount() : 0);
        AuraEffect* parryEffect = aura != nullptr && carrierID == Catalog.ReturnKickCarrierSpellID ? aura->GetEffect(EFFECT_1) : nullptr;
        if (parryEffect != nullptr)
            carrierText += fmt::format(" (Return Kick +{}% parry)", parryEffect->GetAmount());
    }
    lines.push_back(fmt::format("carriers on the character:{}", carrierText.empty() == true ? std::string(" none") : carrierText));
}
