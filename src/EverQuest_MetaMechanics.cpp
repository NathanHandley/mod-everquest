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

// MW-DEV research 36-X3: the Meta keystone mechanics on the core path.  See EverQuest_MetaMechanics.h for the rules every function here keeps

#include "EverQuest_MetaMechanics.h"
#include "EverQuest.h"
#include "EverQuest_MetaKeys.h"
#include "Chat.h"
#include "GameTime.h"
#include "Log.h"
#include "MWAbilityLink.h"
#include "MWClasses.h"
#include "MWMetaMelee.h"
#include "MWMetaMgr.h"
#include "Pet.h"
#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "SpellScript.h"
#include "SpellScriptLoader.h"
#include "TemporarySummon.h"
#include <algorithm>

// How long after a cast is priced its damage can still be paid that price (a spell still flying to its target)
static const uint32 EQ_META_BALANCE_PAYOUT_WINDOW_IN_MS = 5000;
// How often the derived auras (carriers, marker) are checked against the vector.  The Lucky Strike clock is checked every update
static const uint32 EQ_META_DERIVED_AURA_INTERVAL_MS = 250;

static char const* const EQ_META_COUNTER_NAMES[EQ_META_COUNTER_COUNT] =
{
    "balance stacks built", "balance spends", "companion blasts", "companion blast damage", "retributive hits", "lucky strikes",
    "close-quarters casts", "close-quarters range stops", "wounds extended", "desperate casts", "form skips"
};

// Which stat a row belongs to, from the mechanic its name starts with ("MetaMech" left off)
static MWMetaStat GetStatForRowName(std::string const& name)
{
    static std::pair<char const*, MWMetaStat> const prefixes[] =
    {
        { "ElementalBalance", MW_META_STAT_ELEMENTAL_BALANCE }, { "InstableCompanion", MW_META_STAT_UNSTABLE_COMPANION },
        { "RetributiveBlock", MW_META_STAT_RETRIBUTIVE_BLOCK }, { "LuckyStrike", MW_META_STAT_LUCKY_STRIKE },
        { "CloseQuarters", MW_META_STAT_CLOSE_QUARTERS_CASTING }, { "LingeringWounds", MW_META_STAT_LINGERING_WOUNDS },
        { "DesperateCasting", MW_META_STAT_DESPERATE_CASTING },
        // T1314 (EverQuest_MetaKeys.h).  68's constant keeps the node's first name
        { "BloodPact", MW_META_STAT_BLOOD_PACT }, { "FocusedCommander", MW_META_STAT_FOCUSED_COMMANDER },
        { "RecklessSwings", MW_META_STAT_RECKLESS_SWINGS }, { "ChannelersFocus", MW_META_STAT_CHANNELERS_FOCUS },
        { "CarefulStrikes", MW_META_STAT_LOCK_IN }, { "MindfulSteps", MW_META_STAT_MINDFUL_STEPS },
        { "AstralOscillation", MW_META_STAT_ASTRAL_OSCILLATION }, { "SpreadingMisery", MW_META_STAT_SPREADING_MISERY },
        { "Puppetmaster", MW_META_STAT_PUPPETMASTER }, { "ProtectiveInheritance", MW_META_STAT_PROTECTIVE_INHERITANCE },
        { "AllForOthers", MW_META_STAT_ALL_FOR_OTHERS }, { "LifeSplash", MW_META_STAT_LIFE_SPLASH },
        { "ExchangeSuffering", MW_META_STAT_EXCHANGE_SUFFERING }, { "IdentitySymbiosis", MW_META_STAT_IDENTITY_SYMBIOSIS }
    };
    for (auto const& prefix : prefixes)
        if (name.compare(0, strlen(prefix.first), prefix.first) == 0)
            return prefix.second;
    return MW_META_STAT_COUNT;
}

static bool IsPeriodicDamageAuraType(AuraType auraType)
{
    return auraType == SPELL_AURA_PERIODIC_DAMAGE || auraType == SPELL_AURA_PERIODIC_LEECH || auraType == SPELL_AURA_PERIODIC_DAMAGE_PERCENT;
}

static bool IsPeriodicDamageAura(Aura* aura)
{
    return aura->HasEffectType(SPELL_AURA_PERIODIC_DAMAGE) == true || aura->HasEffectType(SPELL_AURA_PERIODIC_LEECH) == true || aura->HasEffectType(SPELL_AURA_PERIODIC_DAMAGE_PERCENT) == true;
}

// In EverQuest_IntensifyingPeriodicAuraScript.cpp
void NoteEverQuestIntensifyingPeriodicTicksRestarting(AuraEffect const* auraEffect);

// Moved from the Shaman class aura (EverQuest_ClassAuras.cpp): the core stops ticking an effect once it has ticked as often as the duration it landed with
// allows, so time given back past that point would show on the icon and deal nothing.  When the remaining time holds more ticks than the count has left,
// the count restarts; otherwise it is left alone, since ticks that count up (Curse of Agony, intensifying effects) read it
static void RestartPeriodicDamageTicksIfOutOfCount(Aura* aura)
{
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        AuraEffect* auraEffect = aura->GetEffect(effectIndex);
        if (auraEffect == nullptr || auraEffect->IsPeriodic() == false || auraEffect->GetAmplitude() <= 0 || IsPeriodicDamageAuraType(auraEffect->GetAuraType()) == false)
            continue;
        int32 ticksLeftInTime = 0;
        if (aura->GetDuration() >= auraEffect->GetPeriodicTimer())
            ticksLeftInTime = 1 + (aura->GetDuration() - auraEffect->GetPeriodicTimer()) / auraEffect->GetAmplitude();
        int32 ticksLeftInCount = auraEffect->GetTotalTicks() - (int32)auraEffect->GetTickNumber();
        if (ticksLeftInTime <= ticksLeftInCount)
            continue;
        NoteEverQuestIntensifyingPeriodicTicksRestarting(auraEffect);
        auraEffect->ResetTicks();
    }
}

static bool IsPeriodicTickProc(ProcEventInfo& eventInfo)
{
    return (eventInfo.GetTypeMask() & PERIODIC_PROC_FLAG_MASK) != 0;
}

EverQuestMetaMod* EverQuestMetaMod::instance()
{
    static EverQuestMetaMod instance;
    return &instance;
}

bool EverQuestMetaMod::HandleSystemConfigRow(std::string const& key, std::string const& value)
{
    if (key.compare(0, 8, "MetaMech") != 0)
        return false;
    Rows.emplace_back(key, (int32)atoi(value.c_str()));
    return true;
}

void EverQuestMetaMod::FillRegistry()
{
    MWMetaMechanics::Clear();
    Loaded = false;
    RowCount = 0;
    if (Rows.empty())
    {
        LOG_INFO(EQ_META_LOG_CATEGORY, "EverQuest Meta mechanics off: mod_everquest_systemconfigs has no MetaMech rows (a convert from before 36-X3), so every keystone mechanic reads as not held");
        return;
    }
    uint32 unknownRows = 0;
    for (auto const& row : Rows)
    {
        std::string name = row.first.substr(8);
        int32 value = row.second;
        MWMetaStat stat = GetStatForRowName(name);
        if (stat == MW_META_STAT_COUNT)
        {
            ++unknownRows;
            LOG_INFO(EQ_META_LOG_CATEGORY, "EverQuest Meta mechanics: row {} names no live mechanic, so it is left out", row.first);
            continue;
        }
        MWMetaMechanics::SetParam(uint8(stat), row.first, value);
        ++RowCount;
        bool isSpellID = name.size() > 7 && name.compare(name.size() - 7, 7, "SpellId") == 0;
        if (isSpellID == true && value > 0)
            MWMetaMechanics::AddMechanicSpell(uint32(value), uint8(stat));
        EverQuestMetaKeys::LoadRow(name, value);

        uint32 number = value > 0 ? uint32(value) : 0;
        if (name == "ElementalBalanceDamagePercentPerStack") BalanceDamagePercentPerStack = number;
        else if (name == "ElementalBalanceFireSpellId") BalanceSpellIDs[EQ_META_ELEMENT_FIRE] = number;
        else if (name == "ElementalBalanceColdSpellId") BalanceSpellIDs[EQ_META_ELEMENT_COLD] = number;
        else if (name == "ElementalBalanceNatureSpellId") BalanceSpellIDs[EQ_META_ELEMENT_NATURE] = number;
        else if (name == "ElementalBalanceShadowSpellId") BalanceSpellIDs[EQ_META_ELEMENT_SHADOW] = number;
        else if (name == "ElementalBalanceArcaneSpellId") BalanceSpellIDs[EQ_META_ELEMENT_ARCANE] = number;
        else if (name == "ElementalBalanceHolySpellId") BalanceSpellIDs[EQ_META_ELEMENT_HOLY] = number;
        else if (name == "InstableCompanionRadiusInYards") CompanionRadiusInYards = number;
        else if (name == "InstableCompanionHealthThresholdPercent") CompanionHealthThresholdPercent = std::min<uint32>(number, 100);
        else if (name == "InstableCompanionBlastSpellId") CompanionBlastSpellID = number;
        else if (name == "RetributiveBlockDamagePercent") RetributiveDamagePercent = number;
        else if (name == "RetributiveBlockArcInDegrees") RetributiveArcInDegrees = std::min<uint32>(number, 360);
        else if (name == "RetributiveBlockCarrierSpellId") RetributiveCarrierSpellID = number;
        else if (name == "RetributiveBlockHolySpellId") RetributiveHolySpellID = number;
        else if (name == "LuckyStrikeCritPercent") LuckyStrikeCritPercent = number;
        else if (name == "LuckyStrikeCooldownInMS") LuckyStrikeCooldownInMS = number;
        else if (name == "LuckyStrikeCarrierSpellId") LuckyStrikeCarrierSpellID = number;
        else if (name == "LuckyStrikeReadySpellId") LuckyStrikeReadySpellID = number;
        else if (name == "LuckyStrikeHelperSpellId") LuckyStrikeHelperSpellID = number;
        else if (name == "CloseQuartersEnabled") CloseQuartersEnabled = number != 0;
        else if (name == "CloseQuartersCooldownFromBaseCastTimePercent") CloseQuartersCooldownFromBaseCastTimePercent = number;
        else if (name == "CloseQuartersCarrierSpellId") CloseQuartersCarrierSpellID = number;
        else if (name == "CloseQuartersManaSpellId") CloseQuartersManaSpellID = number;
        else if (name == "CloseQuartersSpellFamilyID") CloseQuartersSpellFamilyID = number;
        else if (name == "CloseQuartersSpellFamilyFlag") CloseQuartersSpellFamilyFlag = uint32(row.second);
        else if (name == "LingeringWoundsExtendInMS") WoundsExtendInMS = number;
        else if (name == "LingeringWoundsPriorityConsumedInMS") WoundsPriorityConsumedInMS = number;
        else if (name == "DesperateCastingHealthPercent") DesperateHealthPercent = std::min<uint32>(number, 100);
        else if (name == "DesperateCastingMarkerSpellId") DesperateMarkerSpellID = number;
    }
    Loaded = true;
    LOG_INFO(EQ_META_LOG_CATEGORY, "EverQuest Meta mechanics on: {} MetaMech rows in the registry ({} spells), {} left out; Lucky Strike {} ms, Desperate Casting below {}%",
        RowCount, MWMetaMechanics::GetSpellCount(), unknownRows, LuckyStrikeCooldownInMS, DesperateHealthPercent);
}

bool EverQuestMetaMod::IsInGameForm(Player const* player)
{
    return player != nullptr && player->GetGameFormWorld() != MW_CLASS_WORLD_NONE;
}

bool EverQuestMetaMod::HasMechanic(Player const* player, MWMetaStat stat) const
{
    // T1314, 68 Careful Strikes: Lucky Strike does nothing at all for its holder.  Its ready buff goes with this, which the forms' engines read too
    if (stat == MW_META_STAT_LUCKY_STRIKE && MWMetaMelee::HoldsCarefulStrikes(player) == true)
        return false;
    return Loaded == true && player != nullptr && player->GetMetaBonus(stat) > 0.0f;
}

EverQuestMetaPlayerState* EverQuestMetaMod::GetState(Player* player)
{
    return player->CustomData.GetDefault<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
}

void EverQuestMetaMod::AddDerivedAuraSpellIDs(std::unordered_set<uint32>& spellIDs) const
{
    for (uint32 spellID : { RetributiveCarrierSpellID, LuckyStrikeCarrierSpellID, LuckyStrikeReadySpellID, CloseQuartersCarrierSpellID, DesperateMarkerSpellID })
        if (spellID != 0)
            spellIDs.insert(spellID);
    EverQuestMetaKeys::AddDerivedAuraSpellIDs(spellIDs);
}

void EverQuestMetaMod::SetDerivedAura(Player* player, uint32 spellID, bool shouldHave)
{
    if (spellID == 0)
        return;
    bool hasAura = player->HasAura(spellID);
    if (shouldHave == true && hasAura == false)
        player->AddAura(spellID, player);
    else if (shouldHave == false && hasAura == true)
        player->RemoveAurasDueToSpell(spellID);
}

// 26: the ready buff is the one state.  Whoever takes it off (a forced crit here, mod-rowow's in the Ragnarok form, death) starts the cooldown, seen as
// "had it at the last update, not now", and it comes back once the cooldown is over
void EverQuestMetaMod::UpdateLuckyStrike(Player* player, EverQuestMetaPlayerState* state)
{
    if (LuckyStrikeReadySpellID == 0)
        return;
    bool hasReady = player->HasAura(LuckyStrikeReadySpellID);
    uint64 nowMS = GameTime::GetGameTimeMS().count();
    if (state->LuckyStrikeHadReady == true && hasReady == false)
        state->LuckyStrikeReadyAtMS = nowMS + LuckyStrikeCooldownInMS;
    bool isHeld = HasMechanic(player, MW_META_STAT_LUCKY_STRIKE) == true && player->IsAlive() == true;
    if (isHeld == false)
    {
        if (hasReady == true)
            player->RemoveAurasDueToSpell(LuckyStrikeReadySpellID);
        state->LuckyStrikeHadReady = false;
        return;
    }
    if (hasReady == false && nowMS >= state->LuckyStrikeReadyAtMS)
    {
        player->AddAura(LuckyStrikeReadySpellID, player);
        hasReady = player->HasAura(LuckyStrikeReadySpellID);
    }
    state->LuckyStrikeHadReady = hasReady;
}

void EverQuestMetaMod::UpdateForPlayer(Player* player, uint32 diffInMS)
{
    if (Loaded == false || player == nullptr || player->IsInWorld() == false)
        return;
    EverQuestMetaPlayerState* state = GetState(player);
    UpdateLuckyStrike(player, state);
    state->DerivedTimerMS += diffInMS;
    if (state->DerivedTimerMS < EQ_META_DERIVED_AURA_INTERVAL_MS)
        return;
    state->DerivedTimerMS = 0;
    bool isAlive = player->IsAlive();
    SetDerivedAura(player, RetributiveCarrierSpellID, isAlive == true && HasMechanic(player, MW_META_STAT_RETRIBUTIVE_BLOCK) == true);
    SetDerivedAura(player, LuckyStrikeCarrierSpellID, isAlive == true && HasMechanic(player, MW_META_STAT_LUCKY_STRIKE) == true);
    SetDerivedAura(player, CloseQuartersCarrierSpellID, isAlive == true && CloseQuartersEnabled == true && HasMechanic(player, MW_META_STAT_CLOSE_QUARTERS_CASTING) == true);
    SetDerivedAura(player, DesperateMarkerSpellID, isAlive == true && HasMechanic(player, MW_META_STAT_DESPERATE_CASTING) == true
        && player->GetHealthPct() < (float)DesperateHealthPercent);
    // Stacks the node no longer backs go with it
    if (HasMechanic(player, MW_META_STAT_ELEMENTAL_BALANCE) == false)
        for (uint32 balanceSpellID : BalanceSpellIDs)
            if (balanceSpellID != 0 && player->HasAura(balanceSpellID) == true)
                player->RemoveAurasDueToSpell(balanceSpellID);
}

// 20 (Grid v2): non-physical damage of one school, direct or area (a channel's ticks count, a plain damage over time does not)
uint8 EverQuestMetaMod::GetBalanceElement(SpellInfo const* spellInfo) const
{
    switch (spellInfo->GetSchoolMask())
    {
        case SPELL_SCHOOL_MASK_FIRE: return EQ_META_ELEMENT_FIRE;
        case SPELL_SCHOOL_MASK_FROST: return EQ_META_ELEMENT_COLD;
        case SPELL_SCHOOL_MASK_NATURE: return EQ_META_ELEMENT_NATURE;
        case SPELL_SCHOOL_MASK_SHADOW: return EQ_META_ELEMENT_SHADOW;
        case SPELL_SCHOOL_MASK_ARCANE: return EQ_META_ELEMENT_ARCANE;
        case SPELL_SCHOOL_MASK_HOLY: return EQ_META_ELEMENT_HOLY;
        default: return EQ_META_ELEMENT_NONE;
    }
}

bool EverQuestMetaMod::IsBalanceSpell(SpellInfo const* spellInfo) const
{
    if (spellInfo->IsPositive() == true || spellInfo->IsPassive() == true || MWMetaMechanics::IsMechanicSpell(spellInfo->Id) == true)
        return false;
    if (spellInfo->HasEffect(SPELL_EFFECT_SCHOOL_DAMAGE) == true)
        return true;
    return spellInfo->IsChanneled() == true && (spellInfo->HasAura(SPELL_AURA_PERIODIC_DAMAGE) == true || spellInfo->HasAura(SPELL_AURA_PERIODIC_LEECH) == true);
}

uint32 EverQuestMetaMod::GetBalanceBonusPercent(Player* player, uint8 castElement) const
{
    uint32 stackCount = 0;
    for (uint8 element = 0; element < EQ_META_ELEMENT_COUNT; ++element)
    {
        if (element == castElement || BalanceSpellIDs[element] == 0)
            continue;
        if (Aura* balance = player->GetAura(BalanceSpellIDs[element], player->GetGUID()))
            stackCount += balance->GetStackAmount();
    }
    return stackCount * BalanceDamagePercentPerStack;
}

// What the cast is worth is settled before it resolves, because an instant spell has dealt its damage by the time the cast hook runs.  A spell that
// takes no part leaves the last pricing alone, so one still flying to its target can be paid when it lands
void EverQuestMetaMod::PriceBalance(Player* player, SpellInfo const* spellInfo)
{
    if (HasMechanic(player, MW_META_STAT_ELEMENTAL_BALANCE) == false || IsBalanceSpell(spellInfo) == false)
        return;
    uint8 castElement = GetBalanceElement(spellInfo);
    if (castElement == EQ_META_ELEMENT_NONE)
        return;
    EverQuestMetaPlayerState* state = GetState(player);
    // A new cast of a spell is paid its own price, never what an earlier one was kept at for its flight
    std::vector<EverQuestMetaBalancePayout>& payouts = state->BalancePayouts;
    payouts.erase(std::remove_if(payouts.begin(), payouts.end(), [&](EverQuestMetaBalancePayout const& payout)
        { return payout.IsFlight == true && payout.SpellID == spellInfo->Id; }), payouts.end());
    state->BalancePendingSpellID = spellInfo->Id;
    state->BalancePendingPercent = GetBalanceBonusPercent(player, castElement);
    state->BalancePendingAtMS = GameTime::GetGameTimeMS().count();
    state->BalancePendingGrantElement = castElement;
}

// The cast went through: what it was priced against is spent now (the boosted cast consumes every stack, Grid v2), a rain's later waves and a channel's
// ticks keep the price for as long as they last, and the cast builds one stack of its own school
void EverQuestMetaMod::SpendBalance(Player* player, SpellInfo const* spellInfo, EverQuestMetaPlayerState* state)
{
    if (state->BalancePendingSpellID != spellInfo->Id || HasMechanic(player, MW_META_STAT_ELEMENTAL_BALANCE) == false)
        return;
    uint8 castElement = GetBalanceElement(spellInfo);
    if (castElement == EQ_META_ELEMENT_NONE)
        return;
    uint64 nowMS = GameTime::GetGameTimeMS().count();
    uint32 percent = state->BalancePendingPercent;
    uint32 payoutSpellID = 0;
    uint32 windowInMS = 0;
    uint32 cloudDurationInMS = 0;
    uint32 waveSpellID = EverQuest->GetRainWaveSpellID(spellInfo->Id, cloudDurationInMS);
    if (waveSpellID != 0)
    {
        payoutSpellID = waveSpellID;
        windowInMS = cloudDurationInMS + EQ_META_BALANCE_PAYOUT_WINDOW_IN_MS;
    }
    else if (spellInfo->IsChanneled() == true)
    {
        payoutSpellID = spellInfo->Id;
        windowInMS = uint32(std::max(spellInfo->GetMaxDuration(), 0)) + EQ_META_BALANCE_PAYOUT_WINDOW_IN_MS;
    }
    std::vector<EverQuestMetaBalancePayout>& payouts = state->BalancePayouts;
    payouts.erase(std::remove_if(payouts.begin(), payouts.end(), [&](EverQuestMetaBalancePayout const& payout)
        { return (payout.SpellID == payoutSpellID && percent != 0) || nowMS - payout.CastAtMS > payout.WindowInMS; }), payouts.end());
    if (payoutSpellID != 0 && percent != 0)
        payouts.push_back({ payoutSpellID, percent, nowMS, windowInMS });
    if (percent != 0)
    {
        ++state->Counters[EQ_META_COUNTER_BALANCE_SPENT];
        for (uint8 element = 0; element < EQ_META_ELEMENT_COUNT; ++element)
            if (element != castElement && BalanceSpellIDs[element] != 0 && player->HasAura(BalanceSpellIDs[element]) == true)
                player->RemoveAurasDueToSpell(BalanceSpellIDs[element]);
    }
    if (state->BalancePendingGrantElement == castElement && BalanceSpellIDs[castElement] != 0)
    {
        state->BalancePendingGrantElement = EQ_META_ELEMENT_NONE;
        player->CastSpell(player, BalanceSpellIDs[castElement], true);
        ++state->Counters[EQ_META_COUNTER_BALANCE_BUILT];
    }
}

// 28: the converter marks every player-learned offensive EverQuest spell with a cast time (the private family and flag), which the carrier's spell mod
// makes instant
bool EverQuestMetaMod::IsCloseQuartersSpell(SpellInfo const* spellInfo) const
{
    if (spellInfo == nullptr || CloseQuartersSpellFamilyFlag == 0 || CloseQuartersSpellFamilyID == 0)
        return false;
    return spellInfo->SpellFamilyName == CloseQuartersSpellFamilyID && (spellInfo->SpellFamilyFlags[2] & CloseQuartersSpellFamilyFlag) != 0;
}

// A stock WoW spell (below the converter's spell range) that is harmful magic with a real cast.  Channels are left out since their time is not a cast to
// skip, and so is anything with a minimum range, which the melee range cap would leave with no range to be cast from.  The client's link window has a copy
// (MWAbilityLink_Scripts.cpp, IsBattlemageStockSpell): change both together
bool EverQuestMetaMod::IsCloseQuartersStockSpell(SpellInfo const* spellInfo) const
{
    if (spellInfo == nullptr || EverQuest->ConfigSystemSpellDBCIDMin == 0 || spellInfo->Id >= EverQuest->ConfigSystemSpellDBCIDMin)
        return false;
    if (spellInfo->DmgClass != SPELL_DAMAGE_CLASS_MAGIC || spellInfo->IsPositive() == true || spellInfo->IsChanneled() == true || spellInfo->IsPassive() == true
        || spellInfo->HasAttribute(SPELL_ATTR2_AUTO_REPEAT) == true)
        return false;
    if (spellInfo->CalcCastTime() == 0 || spellInfo->GetMinRange(false) > 0.0f)
        return false;
    return true;
}

bool EverQuestMetaMod::HasCloseQuarters(Player const* player) const
{
    return CloseQuartersCarrierSpellID != 0 && player->HasAura(CloseQuartersCarrierSpellID) == true && HasMechanic(player, MW_META_STAT_CLOSE_QUARTERS_CASTING) == true;
}

// T1310 (Nathan: Battlemage holds for a linked ability too): the same test as HandleCheckCast's, on the spell alone.  The core has taken the instant mark of
// the trigger's own cast off, so a cast time of 0 here is something else's work (Nightfall) and is left to that
bool EverQuestMetaMod::IsCloseQuartersLinkSpell(Player* player, SpellInfo const* spellInfo) const
{
    if (Loaded == false || player == nullptr || spellInfo == nullptr || player->IsInWorld() == false || IsInGameForm(player) == true || HasCloseQuarters(player) == false)
        return false;
    if (IsCloseQuartersSpell(spellInfo) == true)
        return true;
    return IsCloseQuartersStockSpell(spellInfo) == true && spellInfo->CalcCastTime(player) > 0;
}

// Runs after the EQ cast time (ApplyEQCastTimeOnCheckCast, EverQuest_CastAdjustments.cpp), which starts every strict check from a clean instant flag
void EverQuestMetaMod::HandleCheckCast(Player* player, Spell* spell, bool strict)
{
    if (Loaded == false || player == nullptr || spell == nullptr || spell->GetSpellInfo() == nullptr || player->IsInWorld() == false)
        return;
    // CoH-Q3: a dry check (29-L C6) of a linked partner comes between the trigger's own check, which put the helper below on, and its cast: nothing here may
    // run for it (this never changes the check's answer)
    if (spell->IsMWDryCheck() == true)
        return;
    SpellInfo const* spellInfo = spell->GetSpellInfo();

    // 26: the helper (the crit share) is put on for each check of a cast while the ready buff is up, and taken off at the cast
    if (LuckyStrikeHelperSpellID != 0 && player->HasAura(LuckyStrikeHelperSpellID) == true)
        player->RemoveAurasDueToSpell(LuckyStrikeHelperSpellID);
    if (IsInGameForm(player) == true || spell->IsTriggered() == true)
        return;
    if (LuckyStrikeHelperSpellID != 0 && LuckyStrikeReadySpellID != 0 && spellInfo->IsPassive() == false && spellInfo->HasAttribute(SPELL_ATTR2_AUTO_REPEAT) == false
        && MWMetaMechanics::IsMechanicSpell(spellInfo->Id) == false && player->HasAura(LuckyStrikeReadySpellID) == true
        && HasMechanic(player, MW_META_STAT_LUCKY_STRIKE) == true)
        player->AddAura(LuckyStrikeHelperSpellID, player);

    // The held autorepeat spell (Auto Shot) is checked before every shot; going on would wipe the pricing of the cast in progress
    if (spellInfo->HasAttribute(SPELL_ATTR2_AUTO_REPEAT) == true)
        return;

    // 20: priced at every check, so a long cast is priced again just before it goes off, against the stacks still up then
    PriceBalance(player, spellInfo);
    if (strict == false)
        return;

    // 28: EverQuest spells are made instant by the carrier's spell mod; a stock WoW spell has no mark to aim one at, so it is made instant here.  Either
    // way the cast is remembered, so HandleCheckCastRange holds it to melee range and it picks up the added cooldown when it goes off
    EverQuestMetaPlayerState* state = GetState(player);
    state->CloseQuartersPendingSpellID = 0;
    state->CloseQuartersPendingIsStock = false;
    if (HasCloseQuarters(player) == false)
        return;
    if (IsCloseQuartersSpell(spellInfo) == true)
        state->CloseQuartersPendingSpellID = spellInfo->Id;
    // A cast something else already made instant (Nightfall, Presence of Mind) is left to that, so it neither wastes the proc nor picks up the added cooldown
    else if (spell->m_CastItem == nullptr && IsCloseQuartersStockSpell(spellInfo) == true && spellInfo->CalcCastTime(player, spell) > 0)
    {
        player->SetInstantCast(true);
        state->CloseQuartersPendingSpellID = spellInfo->Id;
        state->CloseQuartersPendingIsStock = true;
    }
}

// 28 (Grid v2: "their max range becomes melee range"): measured the way Spell::CheckRange measures a melee range spell like Bash (5 yards less twice the
// minimum melee reach, or less it once while leeway applies, on top of the melee range between the two).  Only the strict check, since these casts are instant
bool EverQuestMetaMod::IsInCloseQuartersRange(Player* player, Unit* target, Position const* place) const
{
    if (target != nullptr && target != player)
    {
        float meleeReach = NOMINAL_MELEE_RANGE - (player->GetLeewayBonusRange(target) > 0.0f ? MIN_MELEE_REACH : 2.0f * MIN_MELEE_REACH);
        return player->IsWithinMeleeRange(target, std::max(meleeReach, 0.0f));
    }
    return place == nullptr || player->IsWithinDist3d(place, NOMINAL_MELEE_RANGE + player->GetLeewayBonusRadius());
}

// The trigger's, or any cast's of its own; a link's partner is asked for by the core (IsInCloseQuartersRange)
bool EverQuestMetaMod::HandleCheckCastRange(Player* player, Spell* spell, bool strict, SpellCastResult& result)
{
    if (Loaded == false || strict == false || player == nullptr || spell == nullptr || spell->IsTriggered() == true || spell->GetSpellInfo() == nullptr)
        return false;
    EverQuestMetaPlayerState* state = player->CustomData.Get<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
    if (state == nullptr || state->CloseQuartersPendingSpellID == 0 || state->CloseQuartersPendingSpellID != spell->GetSpellInfo()->Id)
        return false;
    bool const hasPlace = spell->m_targets.HasDst() == true && spell->m_targets.HasTraj() == false;
    if (IsInCloseQuartersRange(player, spell->m_targets.GetUnitTarget(), hasPlace == true ? spell->m_targets.GetDstPos() : nullptr) == true)
        return false;
    if (state->CloseQuartersPendingIsStock == true)
        player->SetInstantCast(false);
    state->CloseQuartersPendingSpellID = 0;
    state->CloseQuartersPendingIsStock = false;
    ++state->Counters[EQ_META_COUNTER_CLOSE_QUARTERS_RANGE_STOPS];
    result = SPELL_FAILED_OUT_OF_RANGE;
    return true;
}

// 28: the spell's own cooldown plus a share of its base cast time (the unhasted one, so haste never shortens it).  The core has started the spell's own
// cooldown by now (Spell::SendSpellCooldown runs ahead of the cast hook), and this lengthens it
void EverQuestMetaMod::ApplyCloseQuartersCooldown(Player* player, Spell* spell, SpellInfo const* spellInfo)
{
    if (spell->m_CastItem != nullptr || HasMechanic(player, MW_META_STAT_CLOSE_QUARTERS_CASTING) == false)
        return;
    // T1310: a link's trigger that was instant at its press and was cast for a slower partner's joint time was made instant all the same
    if (spell->GetCastTime() != 0 && MWAbilityLink::WasInstantAtPress(spell) == false)
        return;
    AddCloseQuartersCooldown(player, spellInfo);
}

void EverQuestMetaMod::AddCloseQuartersCooldown(Player* player, SpellInfo const* spellInfo)
{
    if (Loaded == false || player == nullptr || spellInfo == nullptr)
        return;
    uint32 baseCastTimeInMS = spellInfo->CalcCastTime();
    if (baseCastTimeInMS == 0)
        return;
    uint32 cooldownInMS = (uint32)(((uint64)baseCastTimeInMS * CloseQuartersCooldownFromBaseCastTimePercent) / 100);
    SpellCooldowns::iterator cooldownItr = player->GetSpellCooldownMap().find(spellInfo->Id);
    uint32 nowMS = (uint32)GameTime::GetGameTimeMS().count();
    bool hasCooldownEntry = cooldownItr != player->GetSpellCooldownMap().end();
    if (hasCooldownEntry == true && cooldownItr->second.end > nowMS)
        cooldownInMS += cooldownItr->second.end - nowMS;
    if (cooldownInMS == 0)
        return;
    if (hasCooldownEntry == true)
    {
        cooldownItr->second.end = nowMS + cooldownInMS;
        cooldownItr->second.maxduration = cooldownInMS;
    }
    else
        player->AddSpellCooldown(spellInfo->Id, 0, cooldownInMS);
    WorldPacket cooldownPacket;
    player->BuildCooldownPacket(cooldownPacket, SPELL_COOLDOWN_FLAG_NONE, spellInfo->Id, cooldownInMS);
    player->SendDirectMessage(&cooldownPacket);
    ++GetState(player)->Counters[EQ_META_COUNTER_CLOSE_QUARTERS_CASTS];
}

void EverQuestMetaMod::HandleSpellCast(Player* player, Spell* spell)
{
    if (Loaded == false || player == nullptr || spell == nullptr)
        return;
    // 26: the crit share ends with the cast it was put on for (its criticals were rolled before this hook)
    if (LuckyStrikeHelperSpellID != 0 && player->HasAura(LuckyStrikeHelperSpellID) == true)
        player->RemoveAurasDueToSpell(LuckyStrikeHelperSpellID);
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spell->IsTriggered() == true || spellInfo == nullptr)
        return;
    EverQuestMetaPlayerState* state = player->CustomData.Get<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
    if (state == nullptr)
        return;
    if (state->CloseQuartersPendingSpellID != 0 && state->CloseQuartersPendingSpellID == spellInfo->Id)
    {
        if (state->CloseQuartersPendingIsStock == true)
            player->SetInstantCast(false);
        state->CloseQuartersPendingSpellID = 0;
        state->CloseQuartersPendingIsStock = false;
        ApplyCloseQuartersCooldown(player, spell, spellInfo);
    }
    if (IsInGameForm(player) == true)
        return;
    SpendBalance(player, spellInfo, state);
}

// The link casts its partner before HandleSpellCast has seen the trigger, and there is one pricing: the trigger spends and builds first, its price is kept
// for a hit still on its way, and only then is the partner priced.  A partner that takes no part leaves all of it to HandleSpellCast, as without a link
void EverQuestMetaMod::HandleLinkPartnerCastStart(Player* player, uint32 triggerSpellID, SpellInfo const* spellInfo)
{
    if (Loaded == false || player == nullptr || spellInfo == nullptr || IsInGameForm(player) == true || HasMechanic(player, MW_META_STAT_ELEMENTAL_BALANCE) == false)
        return;
    if (IsBalanceSpell(spellInfo) == false || GetBalanceElement(spellInfo) == EQ_META_ELEMENT_NONE)
        return;
    EverQuestMetaPlayerState* state = GetState(player);
    uint64 nowMS = GameTime::GetGameTimeMS().count();
    SpellInfo const* triggerInfo = sSpellMgr->GetSpellInfo(triggerSpellID);
    // Spent already when its grant is gone
    if (triggerInfo != nullptr && state->BalancePendingSpellID == triggerSpellID && state->BalancePendingGrantElement != EQ_META_ELEMENT_NONE)
        SpendBalance(player, triggerInfo, state);
    uint32 triggerPercent = state->BalancePendingSpellID == triggerSpellID ? state->BalancePendingPercent : 0;
    if (state->BalancePendingSpellID != 0 && state->BalancePendingPercent != 0 && nowMS - state->BalancePendingAtMS <= EQ_META_BALANCE_PAYOUT_WINDOW_IN_MS)
        state->BalancePayouts.push_back({ state->BalancePendingSpellID, state->BalancePendingPercent, state->BalancePendingAtMS, EQ_META_BALANCE_PAYOUT_WINDOW_IN_MS, true });
    PriceBalance(player, spellInfo);
    LOG_INFO(EQ_META_LOG_CATEGORY, "Elemental Balance: link of {} ({}): trigger {} at {}%, partner {} at {}%", player->GetName(), player->GetGUID().GetCounter(),
        triggerSpellID, triggerPercent, spellInfo->Id, state->BalancePendingPercent);
}

void EverQuestMetaMod::HandleLinkPartnerCastEnd(Player* player, SpellInfo const* spellInfo, bool went)
{
    if (Loaded == false || player == nullptr || spellInfo == nullptr)
        return;
    EverQuestMetaPlayerState* state = player->CustomData.Get<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
    if (state == nullptr || state->BalancePendingSpellID != spellInfo->Id || IsInGameForm(player) == true)
        return;
    if (went == true)
    {
        SpendBalance(player, spellInfo, state);
        return;
    }
    state->BalancePendingSpellID = 0;
    state->BalancePendingPercent = 0;
    state->BalancePendingGrantElement = EQ_META_ELEMENT_NONE;
}

void EverQuestMetaMod::HandleSpellCastCancel(Player* player, Spell* spell)
{
    if (Loaded == false || player == nullptr || spell == nullptr)
        return;
    if (LuckyStrikeHelperSpellID != 0 && player->HasAura(LuckyStrikeHelperSpellID) == true)
        player->RemoveAurasDueToSpell(LuckyStrikeHelperSpellID);
    EverQuestMetaPlayerState* state = player->CustomData.Get<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
    if (state == nullptr || spell->GetSpellInfo() == nullptr || state->CloseQuartersPendingSpellID != spell->GetSpellInfo()->Id)
        return;
    if (state->CloseQuartersPendingIsStock == true)
        player->SetInstantCast(false);
    state->CloseQuartersPendingSpellID = 0;
    state->CloseQuartersPendingIsStock = false;
}

// 29 (Grid v2 "Continued Suffering"): one of the attacker's own damage over time effects on the victim gains time.  Effects that have used at least the
// priority time come first, then the one soonest to expire; the remaining time never goes past the duration the effect landed with.  Channels are left
// out (the channel ends them on its own schedule), and so are effects already at their full time
void EverQuestMetaMod::ExtendWounds(Player* player, Unit* victim)
{
    if (WoundsExtendInMS == 0 || HasMechanic(player, MW_META_STAT_LINGERING_WOUNDS) == false)
        return;
    ObjectGuid playerGUID = player->GetGUID();
    Aura* soonestPriority = nullptr;
    Aura* soonestAny = nullptr;
    for (auto const& auraPair : victim->GetAppliedAuras())
    {
        Aura* aura = auraPair.second->GetBase();
        if (aura == nullptr || aura->IsRemoved() == true || aura->GetCasterGUID() != playerGUID || aura->IsPermanent() == true)
            continue;
        if (aura->GetSpellInfo()->IsChanneled() == true || IsPeriodicDamageAura(aura) == false || aura->GetDuration() >= aura->GetMaxDuration())
            continue;
        if (soonestAny == nullptr || aura->GetDuration() < soonestAny->GetDuration())
            soonestAny = aura;
        if (uint32(aura->GetMaxDuration() - aura->GetDuration()) >= WoundsPriorityConsumedInMS
            && (soonestPriority == nullptr || aura->GetDuration() < soonestPriority->GetDuration()))
            soonestPriority = aura;
    }
    Aura* chosen = soonestPriority != nullptr ? soonestPriority : soonestAny;
    if (chosen == nullptr)
        return;
    chosen->SetDuration(std::min(chosen->GetDuration() + int32(WoundsExtendInMS), chosen->GetMaxDuration()));
    RestartPeriodicDamageTicksIfOutOfCount(chosen);
    chosen->SetNeedClientUpdateForTargets();
    ++GetState(player)->Counters[EQ_META_COUNTER_WOUNDS_EXTENDED];
}

// Direct spell damage (ModifySpellDamageTaken): 20's payout, and 29 for a physical single-target ability or ranged autoattack
void EverQuestMetaMod::ModifyDirectSpellDamage(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo)
{
    if (Loaded == false || target == nullptr || attacker == nullptr || spellInfo == nullptr || damage <= 0 || attacker->IsPlayer() == false)
        return;
    Player* player = attacker->ToPlayer();
    if (IsInGameForm(player) == true)
    {
        if (HasMechanic(player, MW_META_STAT_ELEMENTAL_BALANCE) == true || HasMechanic(player, MW_META_STAT_LINGERING_WOUNDS) == true)
            ++GetState(player)->Counters[EQ_META_COUNTER_FORM_SKIPS];
        return;
    }
    EverQuestMetaPlayerState* state = player->CustomData.Get<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
    if (state != nullptr && HasMechanic(player, MW_META_STAT_ELEMENTAL_BALANCE) == true)
    {
        uint64 nowMS = GameTime::GetGameTimeMS().count();
        uint32 bonusPercent = 0;
        if (state->BalancePendingPercent != 0 && state->BalancePendingSpellID == spellInfo->Id && nowMS - state->BalancePendingAtMS <= EQ_META_BALANCE_PAYOUT_WINDOW_IN_MS)
            bonusPercent = state->BalancePendingPercent;
        else
        {
            for (EverQuestMetaBalancePayout const& payout : state->BalancePayouts)
            {
                if (payout.SpellID != spellInfo->Id || nowMS - payout.CastAtMS > payout.WindowInMS)
                    continue;
                bonusPercent = payout.Percent;
                break;
            }
        }
        if (bonusPercent != 0)
            damage += (damage * (int32)bonusPercent) / 100;
    }
    if ((spellInfo->DmgClass == SPELL_DAMAGE_CLASS_MELEE || spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED) && (spellInfo->GetSchoolMask() & SPELL_SCHOOL_MASK_NORMAL) != 0
        && spellInfo->IsAffectingArea() == false)
        ExtendWounds(player, target);
}

// A channel's ticks are paid what its cast was priced (20)
void EverQuestMetaMod::ModifyPeriodicDamage(Unit* /*target*/, Unit* attacker, uint32& damage, SpellInfo const* spellInfo)
{
    if (Loaded == false || attacker == nullptr || spellInfo == nullptr || damage == 0 || attacker->IsPlayer() == false || spellInfo->IsChanneled() == false)
        return;
    Player* player = attacker->ToPlayer();
    if (IsInGameForm(player) == true || HasMechanic(player, MW_META_STAT_ELEMENTAL_BALANCE) == false)
        return;
    EverQuestMetaPlayerState* state = player->CustomData.Get<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
    if (state == nullptr)
        return;
    uint64 nowMS = GameTime::GetGameTimeMS().count();
    for (EverQuestMetaBalancePayout const& payout : state->BalancePayouts)
    {
        if (payout.SpellID != spellInfo->Id || nowMS - payout.CastAtMS > payout.WindowInMS)
            continue;
        damage += (damage * payout.Percent) / 100;
        return;
    }
}

// A landed melee autoattack (DealDamage, DIRECT_DAMAGE): 29
void EverQuestMetaMod::HandleMeleeStrike(Unit* attacker, Unit* victim)
{
    if (Loaded == false || attacker == nullptr || victim == nullptr || attacker->IsPlayer() == false)
        return;
    Player* player = attacker->ToPlayer();
    if (IsInGameForm(player) == true)
        return;
    ExtendWounds(player, victim);
}

// 22: whose companion a creature is.  A pet or guardian the player owns (not a totem), or a module's creature the player summoned that a world handler
// calls the player's pet (Player::IsModulePet: a homunculus, a mercenary, a henchman; not a taming pet, CQ20).  A charmed creature never counts (D1730)
Player* EverQuestMetaMod::GetCompanionOwner(Creature* creature) const
{
    if (creature->IsCharmed() == true || creature->IsTotem() == true)
        return nullptr;
    if (creature->IsPet() == true || creature->IsGuardian() == true)
    {
        Unit* owner = creature->GetOwner();
        if (owner != nullptr && owner->IsPlayer() == true)
            return owner->ToPlayer();
    }
    if (TempSummon* summon = creature->ToTempSummon())
    {
        Unit* summoner = summon->GetSummonerUnit();
        if (summoner != nullptr && summoner->IsPlayer() == true && summoner->ToPlayer()->IsModulePet(creature) == true)
            return summoner->ToPlayer();
    }
    return nullptr;
}

// 22 "Unstable Companion" (research text, D33; D1718): when one of the player's pets falls to the threshold or below it drops to 1 health, and the health it
// gave up deals Arcane damage to the enemies near it.  It rearms once the pet is back at the threshold or more: a pet is armed exactly when its health
// before the hit is at the threshold or more (health only falls through damage), so no per-pet state is kept.  A hit that kills outright does not trigger
// (CQ19).  Runs for every engine, since Ragnarok and City of Heroes damage reach the core here too
void EverQuestMetaMod::HandleDamage(Unit* attacker, Unit* victim, uint32& damage)
{
    if (Loaded == false || CompanionBlastSpellID == 0 || damage == 0 || victim == nullptr || victim->IsCreature() == false || victim->IsAlive() == false)
        return;
    Creature* companion = victim->ToCreature();
    Player* owner = GetCompanionOwner(companion);
    if (owner == nullptr || HasMechanic(owner, MW_META_STAT_UNSTABLE_COMPANION) == false)
        return;
    uint32 health = companion->GetHealth();
    uint32 threshold = uint32((uint64(companion->GetMaxHealth()) * CompanionHealthThresholdPercent) / 100);
    if (health < threshold || damage >= health)
        return;
    uint32 healthAfter = health - damage;
    if (healthAfter > threshold || healthAfter <= 1)
        return;
    int32 givenUp = int32(healthAfter - 1);
    damage = health - 1;
    if (owner->IsInWorld() == false || owner->GetMap() != companion->GetMap())
        return;
    owner->CastCustomSpell(companion, CompanionBlastSpellID, &givenUp, nullptr, nullptr, true);
    EverQuestMetaPlayerState* state = GetState(owner);
    ++state->Counters[EQ_META_COUNTER_COMPANION_BLASTS];
    state->Counters[EQ_META_COUNTER_COMPANION_BLAST_DAMAGE] += uint64(givenUp);
    (void)attacker;
}

// 31 "Desperate Casting" (Grid v2 text, D33; R1.7): below the health threshold a harmful ability costs none of its power (mana, rage, energy, focus,
// runic power, City of Heroes endurance) and no runes.  Health costs are still paid, and so are reagents (not a power).  Every body: the core's cost
// hooks are the forms' too (Ragnarok's SP is mod-rowow's, 36-X10)
bool EverQuestMetaMod::IsDesperate(Player* player, SpellInfo const* spellInfo) const
{
    return spellInfo != nullptr && spellInfo->IsPositive() == false && spellInfo->IsPassive() == false && HasMechanic(player, MW_META_STAT_DESPERATE_CASTING) == true
        && player->IsAlive() == true && player->GetHealthPct() < (float)DesperateHealthPercent;
}

void EverQuestMetaMod::ModifyPowerCost(Spell* spell, int32& powerCost)
{
    if (Loaded == false || powerCost <= 0 || spell == nullptr || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
        return;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr || spellInfo->PowerType == POWER_HEALTH)
        return;
    Player* player = spell->GetCaster()->ToPlayer();
    if (IsDesperate(player, spellInfo) == false)
        return;
    powerCost = 0;
    if (spell->IsMWDryCheck() == false) // CoH-Q3: a dry check is no cast
        ++GetState(player)->Counters[EQ_META_COUNTER_DESPERATE_CASTS];
}

void EverQuestMetaMod::ModifyRuneCost(Spell* spell, bool& ignore)
{
    if (Loaded == false || ignore == true || spell == nullptr || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
        return;
    if (IsDesperate(spell->GetCaster()->ToPlayer(), spell->GetSpellInfo()) == true)
        ignore = true;
}

// 25 "Retributive Block" (Grid v2): a share of the blocked damage back as Holy damage to the targets in front of the blocker within the radius (the
// holy spell's area, cut to the front arc by its script)
void EverQuestMetaMod::HandleRetributiveBlockProc(Player* player, ProcEventInfo& eventInfo)
{
    if (Loaded == false || RetributiveHolySpellID == 0 || HasMechanic(player, MW_META_STAT_RETRIBUTIVE_BLOCK) == false)
        return;
    if (IsInGameForm(player) == true)
    {
        ++GetState(player)->Counters[EQ_META_COUNTER_FORM_SKIPS];
        return;
    }
    if ((eventInfo.GetHitMask() & (PROC_HIT_BLOCK | PROC_HIT_FULL_BLOCK)) == 0)
        return;
    DamageInfo* damageInfo = eventInfo.GetDamageInfo();
    if (damageInfo == nullptr || damageInfo->GetBlock() == 0)
        return;
    int32 damageAmount = (int32)(((uint64)damageInfo->GetBlock() * (uint64)RetributiveDamagePercent) / 100);
    if (damageAmount <= 0 || player->IsInWorld() == false)
        return;
    player->CastCustomSpell(player, RetributiveHolySpellID, &damageAmount, nullptr, nullptr, true);
    ++GetState(player)->Counters[EQ_META_COUNTER_RETRIBUTIVE_HITS];
}

float EverQuestMetaMod::GetRetributiveArcInRadians() const
{
    return float(RetributiveArcInDegrees) * float(M_PI) / 180.0f;
}

// 26 "Lucky Strike" (Grid v2): the next ability that can crit and would not have becomes a crit, every strike of that one cast (the helper's crit share
// stays up until the cast hook).  Spent only on a crit the helper forced: the crit is re-rolled at the player's own chance without the helper, and a crit
// that roll gives counts as natural, which leaves the ready buff up.  No autoattacks
void EverQuestMetaMod::HandleLuckyStrikeProc(Player* player, ProcEventInfo& eventInfo)
{
    if (Loaded == false || LuckyStrikeReadySpellID == 0 || HasMechanic(player, MW_META_STAT_LUCKY_STRIKE) == false)
        return;
    if (IsInGameForm(player) == true)
        return;
    if ((eventInfo.GetHitMask() & PROC_HIT_CRITICAL) == 0)
        return;
    if ((eventInfo.GetTypeMask() & (PROC_FLAG_DONE_MELEE_AUTO_ATTACK | PROC_FLAG_DONE_RANGED_AUTO_ATTACK)) != 0)
        return;
    SpellInfo const* spellInfo = eventInfo.GetSpellInfo();
    if (spellInfo == nullptr || spellInfo->HasAttribute(SPELL_ATTR2_AUTO_REPEAT) == true || player->HasAura(LuckyStrikeReadySpellID) == false)
        return;
    // The helper may already be gone (the cast hook takes it off, and a spell that travels lands after it), so its share comes off the re-roll only while it is up
    DamageInfo* damageInfo = eventInfo.GetDamageInfo();
    WeaponAttackType attackType = damageInfo != nullptr ? damageInfo->GetAttackType() : BASE_ATTACK;
    float ownCritChance = player->SpellDoneCritChance(eventInfo.GetProcTarget(), spellInfo, eventInfo.GetSchoolMask(), attackType, false);
    if (LuckyStrikeHelperSpellID != 0 && player->HasAura(LuckyStrikeHelperSpellID) == true)
        ownCritChance -= (float)LuckyStrikeCritPercent;
    if (ownCritChance > 0.0f && roll_chance_f(ownCritChance) == true)
        return;
    player->RemoveAurasDueToSpell(LuckyStrikeReadySpellID);
    ++GetState(player)->Counters[EQ_META_COUNTER_LUCKY_STRIKES];
}

// 28 (Grid v2 "Battlemage"): every landed melee autoattack restores a share of maximum mana (the mana spell carries the amount and the visual)
void EverQuestMetaMod::HandleCloseQuartersProc(Player* player)
{
    if (Loaded == false || CloseQuartersManaSpellID == 0 || HasMechanic(player, MW_META_STAT_CLOSE_QUARTERS_CASTING) == false || IsInGameForm(player) == true)
        return;
    // Nothing to hand back to a full pool (or to a character with no mana), so the visual only plays for a real gain
    if (player->GetMaxPower(POWER_MANA) == 0 || player->GetPower(POWER_MANA) >= player->GetMaxPower(POWER_MANA))
        return;
    player->CastSpell(player, CloseQuartersManaSpellID, true);
}

void EverQuestMetaMod::BuildStateLines(Player* player, std::vector<std::string>& lines)
{
    lines.push_back(Acore::StringFormat("EverQuest Meta mechanics {}: {} registry rows, {} mechanic spells", Loaded == true ? "on" : "off", RowCount, MWMetaMechanics::GetSpellCount()));
    if (player == nullptr)
        return;
    static std::pair<MWMetaStat, char const*> const mechanics[] =
    {
        { MW_META_STAT_ELEMENTAL_BALANCE, "20 Elemental Balance" }, { MW_META_STAT_UNSTABLE_COMPANION, "22 Unstable Companion" },
        { MW_META_STAT_RETRIBUTIVE_BLOCK, "25 Retributive Block" }, { MW_META_STAT_LUCKY_STRIKE, "26 Lucky Strike" },
        { MW_META_STAT_CLOSE_QUARTERS_CASTING, "28 Battlemage" }, { MW_META_STAT_LINGERING_WOUNDS, "29 Continued Suffering" },
        { MW_META_STAT_DESPERATE_CASTING, "31 Desperate Casting" }
    };
    std::string held;
    for (auto const& mechanic : mechanics)
        held += Acore::StringFormat("{}{}={}", held.empty() == true ? "" : ", ", mechanic.second, player->GetMetaBonus(mechanic.first));
    lines.push_back(Acore::StringFormat("{}: {} (game form {})", player->GetName(), held, IsInGameForm(player) == true ? "on" : "off"));
    EverQuestMetaPlayerState* state = player->CustomData.Get<EverQuestMetaPlayerState>(EQ_PLAYER_CUSTOMDATA_METAMECH);
    std::string counters;
    for (uint8 i = 0; i < EQ_META_COUNTER_COUNT; ++i)
        counters += Acore::StringFormat("{}{} {}", i == 0 ? "" : ", ", EQ_META_COUNTER_NAMES[i], state != nullptr ? state->Counters[i] : 0);
    lines.push_back(Acore::StringFormat("this login: {}", counters));
    if (LuckyStrikeReadySpellID != 0 && state != nullptr)
    {
        uint64 nowMS = GameTime::GetGameTimeMS().count();
        lines.push_back(Acore::StringFormat("Lucky Strike ready {}, next in {} ms", player->HasAura(LuckyStrikeReadySpellID) == true ? "yes" : "no",
            state->LuckyStrikeReadyAtMS > nowMS ? state->LuckyStrikeReadyAtMS - nowMS : 0));
    }
    EverQuestMetaKeys::BuildStateLines(player, lines);
}

// The carriers' scripts (spell_script_names rows the converter writes from each template's AttachedAuraScriptName)
class EverQuest_MetaRetributiveBlockAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_MetaRetributiveBlockAuraScript);

    void HandleProc(ProcEventInfo& eventInfo)
    {
        PreventDefaultAction();
        if (IsPeriodicTickProc(eventInfo) == true)
            return;
        Unit* owner = GetTarget();
        if (owner == nullptr || owner->IsPlayer() == false || owner->IsAlive() == false)
            return;
        EverQuestMeta->HandleRetributiveBlockProc(owner->ToPlayer(), eventInfo);
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_MetaRetributiveBlockAuraScript::HandleProc);
    }
};

// The holy damage reaches only the targets in the arc in front of the blocker (Grid v2 "targets in front of you")
class EverQuest_MetaRetributiveBlockHolySpellScript : public SpellScript
{
    PrepareSpellScript(EverQuest_MetaRetributiveBlockHolySpellScript);

    void FilterTargets(std::list<WorldObject*>& targets)
    {
        Unit* caster = GetCaster();
        if (caster == nullptr)
            return;
        float arc = EverQuestMeta->GetRetributiveArcInRadians();
        if (arc >= 2.0f * float(M_PI))
            return;
        targets.remove_if([caster, arc](WorldObject* target) { return caster->HasInArc(arc, target) == false; });
    }

    void Register() override
    {
        OnObjectAreaTargetSelect += SpellObjectAreaTargetSelectFn(EverQuest_MetaRetributiveBlockHolySpellScript::FilterTargets, EFFECT_0, TARGET_UNIT_SRC_AREA_ENEMY);
    }
};

class EverQuest_MetaLuckyStrikeAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_MetaLuckyStrikeAuraScript);

    void HandleProc(ProcEventInfo& eventInfo)
    {
        PreventDefaultAction();
        if (IsPeriodicTickProc(eventInfo) == true)
            return;
        Unit* owner = GetTarget();
        if (owner == nullptr || owner->IsPlayer() == false || owner->IsAlive() == false)
            return;
        EverQuestMeta->HandleLuckyStrikeProc(owner->ToPlayer(), eventInfo);
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_MetaLuckyStrikeAuraScript::HandleProc);
    }
};

class EverQuest_MetaCloseQuartersAuraScript : public AuraScript
{
    PrepareAuraScript(EverQuest_MetaCloseQuartersAuraScript);

    void HandleProc(ProcEventInfo& eventInfo)
    {
        PreventDefaultAction();
        if (IsPeriodicTickProc(eventInfo) == true)
            return;
        Unit* owner = GetTarget();
        if (owner == nullptr || owner->IsPlayer() == false || owner->IsAlive() == false)
            return;
        EverQuestMeta->HandleCloseQuartersProc(owner->ToPlayer());
    }

    void Register() override
    {
        OnProc += AuraProcFn(EverQuest_MetaCloseQuartersAuraScript::HandleProc);
    }
};

void AddEverQuestMetaMechanicScripts()
{
    RegisterSpellScript(EverQuest_MetaRetributiveBlockAuraScript);
    RegisterSpellScript(EverQuest_MetaRetributiveBlockHolySpellScript);
    RegisterSpellScript(EverQuest_MetaLuckyStrikeAuraScript);
    RegisterSpellScript(EverQuest_MetaCloseQuartersAuraScript);
}
