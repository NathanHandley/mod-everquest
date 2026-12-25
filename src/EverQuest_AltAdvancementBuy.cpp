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

// MergedWorlds EverQuest AA (34-A3 C3): buying and the ranks in effect (research 34 sections 6, 6a and 7.2; scratch\lane\34A3-PLAN.md 3.3 and 13).
// - D1981: a set of ranks is checked in staged order on a scratch copy (the ability live and slotted for the class, the next rank, the tier open by
//   the points spent in that tree, the prerequisite held, one point each, alive and out of combat and not in a battleground or arena, the class
//   seated as the Primary, the Secondary or the Bonus).  One failure applies nothing.  No level is checked (D1972).
// - Every rank costs 1 point (D1850); unspent = level + aa + gm points - ranks held (worked out, never stored).
// - D1982: ranks in effect by the played level, in seq order; D1620a: an ability on two seated classes counts once, at the higher rank.
// - With AA off nothing here acts.  The world thread only (.eqaa; 0x57B in C5, PROCESS_THREADUNSAFE); memory first, then one async transaction

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Chat.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "Player.h"
#include "WorldSession.h"

#include <algorithm>
#include <limits>

namespace
{
    // Player lines (spec 10.4), in one place
    char const* const EQ_AA_TEXT_GAINED_ABILITY = "You have gained the ability {} (rank {}).";
    char const* const EQ_AA_TEXT_HELD_RANK = "{} rank {} is held until your {} plays at level {}.";

    std::string GetAbilityName(uint16 aaID)
    {
        EverQuestAAAbility const* ability = EverQuestAA->GetCatalog().GetAbility(aaID);
        if (ability != nullptr && ability->HasText == true && ability->Name.empty() == false)
            return ability->Name;
        return fmt::format("ability {}", aaID);
    }

    uint8 GetHeldRank(std::vector<EverQuestAARankRow> const& rows, uint16 aaID)
    {
        uint8 held = 0;
        for (EverQuestAARankRow const& row : rows)
            if (row.AAID == aaID)
                held = std::max(held, row.Rank);
        return held;
    }
}

uint8 EverQuestAAMod::GetBuyingSlotForEQClass(Player* player, uint8 eqClass)
{
    if (eqClass == 0)
        return MAX_MW_CLASS_SLOTS;
    for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
        if (GetSlotEQClass(player, slot) == eqClass && player->IsClassLent(slot) == false)
            return slot;
    return MAX_MW_CLASS_SLOTS;
}

uint32 EverQuestAAMod::GetAccountKey(uint8 slot, uint8 eqClass)
{
    return slot == MW_CLASS_SLOT_BONUS ? EQ_AA_BONUS_ACCOUNT_OFFSET + uint32(eqClass) : uint32(eqClass);
}

uint32 EverQuestAAMod::GetAccountKeyForEQClass(Player* player, uint8 eqClass)
{
    bool isBonus = eqClass != 0 && GetSlotEQClass(player, MW_CLASS_SLOT_BONUS) == eqClass;
    return GetAccountKey(isBonus == true ? uint8(MW_CLASS_SLOT_BONUS) : uint8(MW_CLASS_SLOT_PRIMARY), eqClass);
}

uint32 EverQuestAAMod::GetAccountKeyForGMNumber(Player* player, uint8 number, uint8& eqClass)
{
    if (number > EQ_AA_GM_OWN_ACCOUNT_OFFSET && number <= EQ_AA_GM_OWN_ACCOUNT_OFFSET + EQ_AA_HIGHEST_EQCLASS)
    {
        eqClass = uint8(number - EQ_AA_GM_OWN_ACCOUNT_OFFSET);
        return GetAccountKey(MW_CLASS_SLOT_PRIMARY, eqClass);
    }
    if (number > EQ_AA_BONUS_ACCOUNT_OFFSET && number <= EQ_AA_BONUS_ACCOUNT_OFFSET + EQ_AA_HIGHEST_EQCLASS)
    {
        eqClass = uint8(number - EQ_AA_BONUS_ACCOUNT_OFFSET);
        return GetAccountKey(MW_CLASS_SLOT_BONUS, eqClass);
    }
    eqClass = number;
    return GetAccountKeyForEQClass(player, eqClass);
}

uint8 EverQuestAAMod::ApplyAARankSet(Player* player, uint8 eqClass, std::vector<EverQuestAARankRequest> const& ranks, bool force, std::string& message)
{
    if (Active == false || player == nullptr)
    {
        message = "EverQuest AA is off: " + OffReason;
        return EQ_AA_APPLY_DISABLED;
    }
    if (eqClass < 1 || eqClass > EQ_AA_HIGHEST_EQCLASS || Catalog.HasTrees(eqClass) == false)
    {
        message = fmt::format("EverQuest class {} has no alternate abilities", uint32(eqClass));
        return EQ_AA_APPLY_DISABLED;
    }
    if (ranks.empty() == true)
    {
        message = "no rank was asked for";
        return EQ_AA_APPLY_NOT_NEXT_RANK;
    }
    std::string className = GetEQClassStringFromID(eqClass);
    uint8 slot = GetBuyingSlotForEQClass(player, eqClass);
    SyncAALevelPoints(player, "buy");
    EverQuestAAPlayerState* state = GetPlayerState(player);
    auto classIt = state->Classes.find(GetAccountKeyForEQClass(player, eqClass));     // T1532
    bool hasRecord = state->Loaded == true && classIt != state->Classes.end();

    // D1981's staged order (review L1): the per-rank tests (live with a slot, next rank, tier, prerequisite, points) first, then alive and out
    // of combat, then seated, so the result code is the spec's.  The scratch copy: every bought rank counts for tiers and prerequisites, held
    // or not (D1982).  With no record the set is checked against no ranks and no points
    std::vector<EverQuestAARankRow> scratch;
    int64 unspent = 0;
    if (hasRecord == true)
    {
        scratch = classIt->second.Ranks;
        unspent = classIt->second.GetUnspentPoints();
    }
    uint32 nextSeq = 1;
    for (EverQuestAARankRow const& row : scratch)
        nextSeq = std::max(nextSeq, row.Seq + 1);
    uint8 levelTaken = slot != MAX_MW_CLASS_SLOTS ? player->GetClassSpellGateLevel(slot) : 0;
    uint32 now = uint32(GameTime::GetGameTime().count());
    std::vector<EverQuestAARankRow> added;

    for (EverQuestAARankRequest const& request : ranks)
    {
        std::string abilityName = GetAbilityName(request.AAID);
        EverQuestAAAbility const* ability = Catalog.GetAbility(request.AAID);
        EverQuestAATreeSlot const* slotRow = Catalog.GetSlot(eqClass, request.AAID);
        if (ability == nullptr || slotRow == nullptr)
        {
            message = fmt::format("{} is not an alternate ability of the {}.", abilityName, className);
            return EQ_AA_APPLY_DISABLED;
        }
        if (force == false && Catalog.IsSlotLive(*slotRow) == false)
        {
            if (ability->Enabled == false)
                message = fmt::format("{} is disabled.", abilityName);
            else if (ability->NotYetAvailable == true && ability->Live == false)
                message = fmt::format("{} is not yet available.", abilityName);
            else if (ability->Live == false)
                message = fmt::format("{} is not available in this era.", abilityName);
            else
                message = fmt::format("{} cannot be learned while its tree's data is being repaired.", abilityName);
            return EQ_AA_APPLY_DISABLED;
        }
        if (force == false && Catalog.IsNotForSale(request.AAID) == true)     // T1554
        {
            message = fmt::format("{} is not yet available.", abilityName);
            return EQ_AA_APPLY_DISABLED;
        }
        uint8 held = GetHeldRank(scratch, request.AAID);
        if (held >= ability->Ranks)
        {
            message = fmt::format("You already have the highest rank of {} ({}).", abilityName, uint32(ability->Ranks));
            return EQ_AA_APPLY_NOT_NEXT_RANK;
        }
        if (request.Rank != held + 1)
        {
            message = fmt::format("{} rank {} is not the next rank (you have rank {}).", abilityName, uint32(request.Rank), uint32(held));
            return EQ_AA_APPLY_NOT_NEXT_RANK;
        }
        if (force == false)
        {
            // D1975: tier T opens after tier_points x (T - 1) points spent in that tree
            EverQuestAATree const* tree = Catalog.GetTree(eqClass, slotRow->Tree);
            uint32 needed = tree != nullptr ? uint32(tree->TierPoints) * uint32(std::max<uint8>(slotRow->Tier, 1) - 1) : 0;
            uint32 spent = 0;
            for (EverQuestAARankRow const& row : scratch)
            {
                EverQuestAATreeSlot const* heldSlot = Catalog.GetSlot(eqClass, row.AAID);
                if (heldSlot != nullptr && heldSlot->Tree == slotRow->Tree)
                    ++spent;
            }
            if (spent < needed)
            {
                message = fmt::format("{} needs {} points spent in the {} tree; you have spent {}.", abilityName, needed,
                    tree != nullptr ? tree->Name : std::to_string(uint32(slotRow->Tree)), spent);
                return EQ_AA_APPLY_TIER;
            }
            // D1977: the slot's prerequisite
            if (Catalog.GetPrereqToBuy(*slotRow) != 0 && GetHeldRank(scratch, slotRow->PrereqAAID) < slotRow->PrereqRanks)
            {
                message = fmt::format("{} requires {} rank {}.", abilityName, GetAbilityName(slotRow->PrereqAAID), uint32(slotRow->PrereqRanks));
                return EQ_AA_APPLY_PREREQUISITE;
            }
            if (unspent < 1)
            {
                if (hasRecord == false)
                    message = fmt::format("Your {} has no ability points yet.", className);
                else
                    message = fmt::format("You do not have enough ability points for {} (rank {}).", abilityName, uint32(request.Rank));
                return EQ_AA_APPLY_POINTS;
            }
        }
        EverQuestAARankRow row;
        row.AAID = request.AAID;
        row.Rank = request.Rank;
        row.Seq = nextSeq++;
        row.LevelTaken = levelTaken;
        row.TakenAt = now;
        scratch.push_back(row);
        added.push_back(row);
        --unspent;
    }
    if (force == false)
    {
        if (player->IsAlive() == false || player->IsInCombat() == true || player->InBattleground() == true || player->InArena() == true)
        {
            message = "You can only learn alternate abilities while alive, out of combat, and outside battlegrounds and arenas.";
            return EQ_AA_APPLY_COMBAT;
        }
    }
    if (slot == MAX_MW_CLASS_SLOTS)
    {
        message = fmt::format("Your {} is not seated as your Primary, Secondary or Bonus class.", className);
        return EQ_AA_APPLY_NOT_SEATED;
    }
    if (hasRecord == false)
    {
        message = fmt::format("Your {} has no ability points yet.", className);
        return EQ_AA_APPLY_POINTS;
    }
    EverQuestAAClassState& classState = classIt->second;
    // Review L6: a GM's force never drives unspent below 0.  The shortfall is added to gm_points (the same whole-row upsert below), so the
    // forced ranks carry their own points
    if (unspent < 0)
        classState.GMPoints = int32(std::min<int64>(int64(classState.GMPoints) - unspent, int64(std::numeric_limits<int32>::max())));

    // Applied: memory first, then one transaction (the rank rows and the whole state row, 13.M3)
    if (classState.Ranks.empty() == true)
    {
        // A record with no ranks takes the current layout (D1983)
        classState.TreeVersion = Catalog.TreeVersionByClass[eqClass];
        classState.CatalogVersion = Catalog.CatalogVersion;
    }
    classState.Ranks = scratch;
    uint32 playerGUID = player->GetGUID().GetCounter();
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    for (EverQuestAARankRow const& row : added)
        AppendRankUpsert(trans, playerGUID, classState.ClassKey, row);
    AppendClassStateUpsert(trans, playerGUID, classState);
    CharacterDatabase.CommitTransaction(trans);
    classState.Dirty = false;
    player->MarkProgressionSummaryDirty();

    bool canSend = player->GetSession() != nullptr && player->GetSession()->PlayerLogout() == false;
    for (EverQuestAARankRow const& row : added)
    {
        if (canSend == true)
            ChatHandler(player->GetSession()).PSendSysMessage(EQ_AA_TEXT_GAINED_ABILITY, GetAbilityName(row.AAID), uint32(row.Rank));
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): learned {} rank {} (seq {}, level {}){}", player->GetName(), playerGUID, className,
            uint32(eqClass), row.AAID, uint32(row.Rank), row.Seq, uint32(row.LevelTaken), force == true ? " by a GM's force" : "");
    }
    // C4 (D1630, D1627): the new ranks' spells and carriers (a buy and a GM learn)
    RefreshAAEffects(player, force == true ? "a GM learn" : "a buy");
    message = fmt::format("{} ranks learned; {} unspent", added.size(), classState.GetUnspentPoints());
    return EQ_AA_APPLY_OK;
}

// D1982.  budget: EQ_AA_BUDGET_ALL when the played level reaches level_seen (or the class is not seated: then nothing is in effect and the budget
// is 0); else played level - 1 points in effect, the ranks taken in seq order
void EverQuestAAMod::ComputeRanksInEffect(Player* player, EverQuestAAClassState const& classState, uint8 coreSlot, std::map<uint16, uint8>& liveRanks, uint16& budget,
    std::vector<std::pair<EverQuestAARankRow, uint8>>* heldRows)
{
    liveRanks.clear();
    budget = 0;
    if (Active == false || player == nullptr || coreSlot >= MAX_MW_CLASS_SLOTS)
        return;
    uint8 playedLevel = player->GetClassSpellGateLevel(coreSlot);
    budget = playedLevel >= classState.LevelSeen ? uint16(EQ_AA_BUDGET_ALL) : uint16(std::max<uint8>(playedLevel, 1) - 1);
    uint32 counted = 0;
    // Rows are kept in seq order (the load's ORDER BY, and a buy appends)
    for (EverQuestAARankRow const& row : classState.Ranks)
    {
        EverQuestAATreeSlot const* slotRow = Catalog.GetSlot(classState.EQClass, row.AAID);
        if (slotRow == nullptr || Catalog.IsSlotLive(*slotRow) == false)
            continue;   // Not in effect, no budget used (13.X)
        ++counted;
        if (budget != EQ_AA_BUDGET_ALL && counted > budget)
        {
            if (heldRows != nullptr)
                heldRows->push_back(std::make_pair(row, uint8(std::min<uint32>(std::min<uint32>(counted + 1, uint32(classState.LevelSeen)), 255))));
            continue;
        }
        uint8& live = liveRanks[row.AAID];
        live = std::max(live, row.Rank);
    }
}

void EverQuestAAMod::ComputeClassRanksInEffect(Player* player, std::map<uint8, std::map<uint16, uint8>>& classRanks)
{
    classRanks.clear();
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return;
    for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
    {
        uint8 eqClass = GetSlotEQClass(player, slot);
        if (eqClass == 0 || player->IsClassLent(slot) == true)
            continue;
        auto classIt = state->Classes.find(GetAccountKey(slot, eqClass));     // T1532
        if (classIt == state->Classes.end())
            continue;
        std::map<uint16, uint8> liveRanks;
        uint16 budget = 0;
        ComputeRanksInEffect(player, classIt->second, slot, liveRanks, budget);
        std::map<uint16, uint8>& ranksOfClass = classRanks[eqClass];
        for (auto const& livePair : liveRanks)
        {
            uint8& rank = ranksOfClass[livePair.first];
            rank = std::max(rank, livePair.second);
        }
    }
}

void EverQuestAAMod::ComputeEffectiveRanks(Player* player, std::map<uint16, uint8>& effectiveRanks)
{
    effectiveRanks.clear();
    std::map<uint8, std::map<uint16, uint8>> classRanks;
    ComputeClassRanksInEffect(player, classRanks);
    for (auto const& classPair : classRanks)
    {
        for (auto const& rankPair : classPair.second)
        {
            uint8& effective = effectiveRanks[rankPair.first];
            effective = std::max(effective, rankPair.second);
        }
    }
}

void EverQuestAAMod::SendHeldRankLines(Player* player)
{
    if (Active == false || player == nullptr || player->GetSession() == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false || state->HeldLineShown == true)
        return;
    for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
    {
        uint8 eqClass = GetSlotEQClass(player, slot);
        if (eqClass == 0 || player->IsClassLent(slot) == true)
            continue;
        auto classIt = state->Classes.find(GetAccountKey(slot, eqClass));     // T1532
        if (classIt == state->Classes.end())
            continue;
        std::map<uint16, uint8> liveRanks;
        uint16 budget = 0;
        std::vector<std::pair<EverQuestAARankRow, uint8>> heldRows;
        ComputeRanksInEffect(player, classIt->second, slot, liveRanks, budget, &heldRows);
        for (auto const& heldPair : heldRows)
        {
            ChatHandler(player->GetSession()).PSendSysMessage(EQ_AA_TEXT_HELD_RANK, GetAbilityName(heldPair.first.AAID), uint32(heldPair.first.Rank),
                GetEQClassStringFromID(eqClass), uint32(heldPair.second));
            state->HeldLineShown = true;
        }
    }
}

// .eqaa learn <eqclass> <aa> [rank] [force]
void EverQuestAAMod::GMLearn(Player* player, uint8 eqClass, uint16 aaID, uint8 toRank, bool force, std::vector<std::string>& lines)
{
    if (Active == false)
    {
        lines.push_back("EverQuest AA is off: " + OffReason);
        return;
    }
    uint8 held = 0;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    auto classIt = state->Classes.find(GetAccountKeyForEQClass(player, eqClass));     // T1532: as the buy below
    if (classIt != state->Classes.end())
        held = GetHeldRank(classIt->second.Ranks, aaID);
    std::vector<EverQuestAARankRequest> request;
    uint8 lastRank = toRank == 0 ? uint8(held + 1) : toRank;
    if (lastRank <= held)
        request.push_back({ aaID, lastRank });     // Refused as not the next rank, or as the highest rank held
    for (uint32 rank = uint32(held) + 1; rank <= uint32(lastRank); ++rank)
        request.push_back({ aaID, uint8(rank) });
    std::string message;
    uint8 result = ApplyAARankSet(player, eqClass, request, force, message);
    lines.push_back(fmt::format("{} {}: learn {} up to rank {}: result {}: {}", player->GetName(), GetEQClassStringFromID(eqClass), aaID, uint32(lastRank),
        uint32(result), message));
}
