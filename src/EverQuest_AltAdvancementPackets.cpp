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

// MergedWorlds EverQuest AA (34-A3 C5, Lane CoH): the wire to 34-A6's client half (research 34 sections 10.1-10.3; scratch\lane\34A3-SHARED-TEXT.md,
// 34A3-PLAN.md 3.5 and 13.H1, 13.M6, 13.L3).  All little endian.
// - SMSG_MW_EQ_AA_STATE (0x578) is always version 2: spec 10.1's version 1 fields in place, then the 12-byte apply echo (uint8 echoFlags, uint32
//   echoStateSeq, uint16 echoEqClass, uint8 echoResult, uint32 echoApplyId).  stateSeq rises with every state sent.
// - Nothing is pushed before the client's first 0x57A this session (13.M6); after it, a change marked here goes out at the next OnPlayerUpdate (an
//   aa_xp-only change at most once every 5 s).  Answers always go at once: a 0x57A what 0 gets one state with echoFlags 0, what 1/2 the whole
//   catalog (0x579 pages, parts 0-4 in order; no stream stays open, so "continue" starts from the beginning), and every 0x57B that can be read
//   gets exactly one state with echoFlags 1 (busy 8 and stale 7 included), in arrival order.
// - With AA off (no catalog, a rejected catalog, or EverQuest.AA.Enable 0) nothing is pushed; a 0x57A or 0x57B is answered with one state with
//   flag 2 and no classes (a 0x57B's echo carries result 10).
// - A 0x57A/0x57B that cannot be read gets no answer (34-A6 gives it up after 10 s by its applyId) and one INFO line a login.
// - Review M1: more than 4 0x57B in one second from a session: the rest are dropped unanswered before any read (34-A6 gives them up after
//   10 s), with one INFO line a login.  Applies are spaced 0.8 s (else busy 8), under the client's own 1 s.
// - Review L3: AA counts as on for the wire only with the catalog active and EverQuest.Enable (IsWireOn), for pushes and answers alike.
// - Threads: the reads on the world thread (PROCESS_THREADUNSAFE); the pushes from OnPlayerUpdate on the map thread; the two never run together

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Chat.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWProgression.h"
#include "MWWorlds.h"
#include "Opcodes.h"
#include "Player.h"
#include "Timer.h"
#include "WorldPacket.h"
#include "WorldSession.h"

#include <algorithm>
#include <limits>

namespace
{
    constexpr size_t EQ_AA_WIRE_STRING_MAX = 4000;      // 34-A6 reads each string into 4096 bytes
    constexpr size_t EQ_AA_CATALOG_PAGE_HEADER = 10;    // version, catalogVersion, part, index, total
    constexpr size_t EQ_AA_APPLY_FIXED_BYTES = 13;      // version, catalogVersion, stateSeq, eqClass, op, count

    void PutU8(std::vector<uint8>& out, uint8 value) { out.push_back(value); }
    void PutU16(std::vector<uint8>& out, uint16 value) { out.push_back(uint8(value & 0xFF)); out.push_back(uint8(value >> 8)); }
    void PutU32(std::vector<uint8>& out, uint32 value)
    {
        for (uint8 shift = 0; shift < 32; shift += 8)
            out.push_back(uint8((value >> shift) & 0xFF));
    }
    // A C string, cut to what the client reads (never inside a UTF-8 sequence)
    void PutString(std::vector<uint8>& out, std::string const& text)
    {
        size_t length = std::min(text.size(), EQ_AA_WIRE_STRING_MAX);
        if (length < text.size())
            while (length > 0 && (uint8(text[length]) & 0xC0) == 0x80)
                --length;
        for (size_t i = 0; i < length; ++i)
            if (text[i] != '\0')
                out.push_back(uint8(text[i]));
        out.push_back(0);
    }

    bool CanSendAAPacketTo(Player* player)
    {
        return player != nullptr && player->IsInWorld() == true && player->GetSession() != nullptr && player->GetSession()->PlayerLogout() == false;
    }

    // The wire slot (0 not seated, 1 Primary, 2 Secondary, 3 Bonus, 4 dormant) and the core slot (MAX_MW_CLASS_SLOTS when not seated)
    uint8 GetAAStateWireSlot(Player* player, uint8 eqClass, uint8& coreSlot)
    {
        coreSlot = MAX_MW_CLASS_SLOTS;
        for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
        {
            if (EverQuestAAMod::GetSlotEQClass(player, slot) == eqClass)
            {
                coreSlot = slot;
                return uint8(slot + 1);
            }
        }
        for (MWClassRecordRow const& row : player->GetClassSet().records)
            if (row.world == MW_WORLD_NORRATH && row.classId == eqClass && player->IsClassRecordDormant(row) == true)
                return 4;
        return 0;
    }

    uint8 GetHeldRankOf(std::vector<EverQuestAARankRow> const& rows, uint16 aaID)
    {
        uint8 held = 0;
        for (EverQuestAARankRow const& row : rows)
            if (row.AAID == aaID)
                held = std::max(held, row.Rank);
        return held;
    }

    // The EverQuest classes a state lists, each once: the seated ones in slot order, then every AA row and every dormant record, by class.  T1532: a Bonus's
    // account is listed only while the class is the Bonus (the seats above); its block is the seated account's
    std::vector<uint8> ListAAStateClasses(Player* player, EverQuestAAPlayerState const* state, EverQuestAACatalog const& catalog)
    {
        std::vector<uint8> listed;
        auto add = [&listed, &catalog](uint8 eqClass)
        {
            if (eqClass >= 1 && eqClass <= EQ_AA_HIGHEST_EQCLASS && catalog.HasTrees(eqClass) == true && std::find(listed.begin(), listed.end(), eqClass) == listed.end())
                listed.push_back(eqClass);
        };
        for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
            add(EverQuestAAMod::GetSlotEQClass(player, slot));
        std::set<uint8> rest;
        for (auto const& classPair : state->Classes)
            if (EverQuestAAMod::IsBonusAccountKey(classPair.first) == false && classPair.second.EQClass >= 1 && classPair.second.EQClass <= EQ_AA_HIGHEST_EQCLASS)
                rest.insert(classPair.second.EQClass);
        for (MWClassRecordRow const& row : player->GetClassSet().records)
            if (row.world == MW_WORLD_NORRATH && row.classId >= 1 && row.classId <= EQ_AA_HIGHEST_EQCLASS)
                rest.insert(uint8(row.classId));
        for (uint8 eqClass : rest)
            add(eqClass);
        return listed;
    }

    bool CanBuyNow(Player* player)
    {
        return player->IsAlive() == true && player->IsInCombat() == false && player->InBattleground() == false && player->InArena() == false;
    }
}

// D1981 without the points: some live slot of the class whose next rank is open by tier and prerequisite (seated and alive are the caller's)
static bool HasRankOpenToBuy(EverQuestAACatalog const& catalog, uint8 eqClass, std::vector<EverQuestAARankRow> const& rows)
{
    uint32 spentByTree[EQ_AA_TREES_PER_CLASS + 1] = { };
    for (EverQuestAARankRow const& row : rows)
    {
        EverQuestAATreeSlot const* heldSlot = catalog.GetSlot(eqClass, row.AAID);
        if (heldSlot != nullptr && heldSlot->Tree >= 1 && heldSlot->Tree <= EQ_AA_TREES_PER_CLASS)
            ++spentByTree[heldSlot->Tree];
    }
    for (EverQuestAATreeSlot const& slotRow : catalog.SlotsByClass[eqClass])
    {
        if (catalog.IsSlotLive(slotRow) == false || catalog.IsNotForSale(slotRow.AAID) == true)
            continue;
        EverQuestAAAbility const* ability = catalog.GetAbility(slotRow.AAID);
        if (ability == nullptr || GetHeldRankOf(rows, slotRow.AAID) >= ability->Ranks)
            continue;
        EverQuestAATree const* tree = catalog.GetTree(eqClass, slotRow.Tree);
        uint32 needed = tree != nullptr ? uint32(tree->TierPoints) * uint32(std::max<uint8>(slotRow.Tier, 1) - 1) : 0;
        uint32 spent = slotRow.Tree >= 1 && slotRow.Tree <= EQ_AA_TREES_PER_CLASS ? spentByTree[slotRow.Tree] : 0;
        if (spent < needed)
            continue;
        if (catalog.GetPrereqToBuy(slotRow) != 0 && GetHeldRankOf(rows, slotRow.PrereqAAID) < slotRow.PrereqRanks)
            continue;
        return true;
    }
    return false;
}

bool EverQuestAAMod::IsWireOn() const
{
    return Active == true && EverQuest->IsEnabled == true;
}

void EverQuestAAMod::MarkAAStateChanged(Player* player, bool experienceOnly)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (experienceOnly == true)
        state->ExperiencePushPending = true;
    else
        state->PushPending = true;
}

void EverQuestAAMod::UpdateAAStateSends(Player* player)
{
    if (IsWireOn() == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->ClientAsked == false || (state->PushPending == false && state->ExperiencePushPending == false))
        return;
    if (state->PushPending == false && getMSTimeDiff(state->LastStateSentMS, getMSTime()) < EQ_AA_EXPERIENCE_PUSH_SPACING_MS)
        return;
    if (CanSendAAPacketTo(player) == false)
        return;
    SendAAState(player, EverQuestAAStateEcho());
}

// One class block of spec 10.1, appended to out
bool EverQuestAAMod::AppendStateClassBlock(Player* player, EverQuestAAPlayerState* state, uint8 eqClass, std::vector<uint8>& out, uint16* unspentOut,
    bool* canBuyRankOut)
{
    if (Catalog.HasTrees(eqClass) == false)
        return false;
    uint8 coreSlot = MAX_MW_CLASS_SLOTS;
    uint8 wireSlot = GetAAStateWireSlot(player, eqClass, coreSlot);
    auto classIt = state->Classes.find(GetAccountKeyForEQClass(player, eqClass));     // T1532: the seated account, else the class's own
    EverQuestAAClassState const* classState = classIt != state->Classes.end() ? &classIt->second : nullptr;
    static std::vector<EverQuestAARankRow> const noRanks;
    std::vector<EverQuestAARankRow> const& rows = classState != nullptr ? classState->Ranks : noRanks;
    uint8 buyingSlot = GetBuyingSlotForEQClass(player, eqClass);
    MWClassRecordRow const* record = player->GetClassRecord(MW_WORLD_NORRATH, eqClass);

    uint8 playedLevel = 0;
    if (coreSlot < MAX_MW_CLASS_SLOTS)
        playedLevel = player->GetClassSpellGateLevel(coreSlot);
    else if (record != nullptr)
        playedLevel = uint8(std::min<uint32>(record->level, 255));

    int64 unspent = classState != nullptr ? std::clamp<int64>(classState->GetUnspentPoints(), 0, 0xFFFF) : 0;
    bool earningSlot = coreSlot == MW_CLASS_SLOT_PRIMARY || coreSlot == MW_CLASS_SLOT_SECONDARY || coreSlot == MW_CLASS_SLOT_BONUS;   // The Bonus earns (answer 7)
    uint8 classFlags = 0;
    if (earningSlot == true && IsClassAtAATop(player, coreSlot) == true)
        classFlags |= 1;
    if (EverQuest->ConfigAAMaxUnspentPoints > 0 && classState != nullptr && classState->GetUnspentPoints() >= int64(EverQuest->ConfigAAMaxUnspentPoints))
        classFlags |= 2;
    if (earningSlot == true && WillCreditAA(player, coreSlot, nullptr) == true)
        classFlags |= 4;
    // The summary reads the rank test without alive/out of combat: it is rebuilt only when marked, so a badge built in combat would stay off
    bool rankOpen = buyingSlot != MAX_MW_CLASS_SLOTS && HasRankOpenToBuy(Catalog, eqClass, rows) == true;
    if (buyingSlot != MAX_MW_CLASS_SLOTS)
        classFlags |= 8;
    if (rankOpen == true && CanBuyNow(player) == true)
        classFlags |= 16;

    uint16 spent[EQ_AA_TREES_PER_CLASS] = { };
    for (EverQuestAARankRow const& row : rows)
    {
        EverQuestAATreeSlot const* heldSlot = Catalog.GetSlot(eqClass, row.AAID);
        if (heldSlot != nullptr && heldSlot->Tree >= 1 && heldSlot->Tree <= EQ_AA_TREES_PER_CLASS && spent[heldSlot->Tree - 1] < 0xFFFF)
            ++spent[heldSlot->Tree - 1];
    }
    std::map<uint16, uint8> liveRanks;
    uint16 budget = 0;
    if (classState != nullptr && buyingSlot != MAX_MW_CLASS_SLOTS)
        ComputeRanksInEffect(player, *classState, buyingSlot, liveRanks, budget);
    std::map<uint16, uint8> heldRanks;
    for (EverQuestAARankRow const& row : rows)
    {
        uint8& held = heldRanks[row.AAID];
        held = std::max(held, row.Rank);
    }

    PutU16(out, eqClass);
    PutU32(out, uint32(eqClass));   // The class key of an EverQuest class is its class id (research 34 9.1), for a Bonus's account too: the page finds its row by it
    PutU8(out, wireSlot);
    PutU8(out, playedLevel);
    PutU8(out, classFlags);
    PutU32(out, classState != nullptr ? classState->AAXP : 0);
    PutU32(out, earningSlot == true ? GetAAPointPrice(player, coreSlot) : 0);
    PutU16(out, classState != nullptr ? classState->LevelPoints : 0);
    PutU16(out, classState != nullptr ? uint16(std::min<uint32>(classState->AAPoints, 0xFFFF)) : 0);
    PutU16(out, classState != nullptr ? uint16(int16(std::clamp<int32>(classState->GMPoints, std::numeric_limits<int16>::min(), std::numeric_limits<int16>::max()))) : 0);
    PutU16(out, uint16(unspent));
    for (uint16 treeSpent : spent)
        PutU16(out, treeSpent);
    PutU16(out, budget);
    uint16 heldCount = uint16(std::min<size_t>(heldRanks.size(), 0xFFFF));
    PutU16(out, heldCount);
    uint16 written = 0;
    for (auto const& heldPair : heldRanks)
    {
        if (written++ == heldCount)
            break;
        auto liveIt = liveRanks.find(heldPair.first);
        PutU16(out, heldPair.first);
        PutU8(out, heldPair.second);
        PutU8(out, liveIt != liveRanks.end() ? liveIt->second : 0);
    }
    if (unspentOut != nullptr)
        *unspentOut = uint16(unspent);
    if (canBuyRankOut != nullptr)
        *canBuyRankOut = rankOpen;
    return true;
}

void EverQuestAAMod::SendAAState(Player* player, EverQuestAAStateEcho const& echo)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    state->StateSeq = state->StateSeq == std::numeric_limits<uint32>::max() ? 1 : state->StateSeq + 1;

    std::vector<uint8> blocks;
    uint8 classCount = 0;
    bool wireOn = IsWireOn();
    if (wireOn == true && state->Loaded == true)
    {
        for (uint8 eqClass : ListAAStateClasses(player, state, Catalog))
            if (AppendStateClassBlock(player, state, eqClass, blocks) == true)
                ++classCount;
    }

    std::vector<uint8> body;
    body.reserve(13 + blocks.size() + 12);
    PutU8(body, EQ_AA_STATE_VERSION);
    PutU32(body, wireOn == true ? Catalog.CatalogVersion : 0);
    PutU32(body, state->StateSeq);
    PutU8(body, wireOn == false ? 2 : (CanBuyNow(player) == true ? 1 : 0));
    PutU8(body, state->LastResult);
    PutU8(body, classCount);
    body.insert(body.end(), blocks.begin(), blocks.end());
    PutU8(body, echo.Flags);
    PutU32(body, echo.StateSeq);
    PutU16(body, echo.EQClass);
    PutU8(body, echo.Result);
    PutU32(body, echo.ApplyID);

    WorldPacket data(SMSG_MW_EQ_AA_STATE, body.size());
    data.append(body.data(), body.size());
    player->GetSession()->SendPacket(&data);
    state->PushPending = false;
    state->ExperiencePushPending = false;
    state->LastStateSentMS = getMSTime();
}

// Spec 10.2: live rows only.  Part 0 holds every ability of a live era that is enabled or has a slot; enabled is 0 for one that is not live, or
// whose every slot is in a rejected tree (13.X: drawn gray).  Part 1 the active kinds' ranks with a spell, part 2 the strings of part 0's
// abilities, part 3 every tree, part 4 every slot of part 0's abilities in (class, tree, tier, column) order
void EverQuestAAMod::BuildCatalogPages()
{
    CatalogPages.clear();
    CatalogPagesBuilt = true;
    std::set<uint16> slotted;
    std::set<uint16> slottedLive;
    for (auto const& slotPair : Catalog.Slots)
    {
        slotted.insert(slotPair.second.AAID);
        if (Catalog.IsTreeRejected(slotPair.second.EQClass, slotPair.second.Tree) == false)
            slottedLive.insert(slotPair.second.AAID);
    }
    std::set<uint16> sent;
    std::vector<std::vector<uint8>> items[5];
    for (auto const& abilityPair : Catalog.Abilities)
    {
        EverQuestAAAbility const& ability = abilityPair.second;
        bool eraLive = Catalog.EffectiveMaxExpansionID < 0 || int32(ability.MinExpansion) <= Catalog.EffectiveMaxExpansionID;
        if (eraLive == false || (ability.Enabled == false && slotted.count(ability.ID) == 0))
            continue;
        sent.insert(ability.ID);
        bool enabled = ability.Live == true && (slotted.count(ability.ID) == 0 || slottedLive.count(ability.ID) != 0);
        std::vector<uint8> item;
        PutU16(item, ability.ID);
        PutU8(item, ability.Tab);
        PutU16(item, uint16(ability.ClassMask & 0xFFFF));
        PutU8(item, ability.Ranks);
        PutU8(item, ability.Kind);
        PutU8(item, enabled == true ? 1 : 0);
        PutU16(item, ability.Sort);
        items[0].push_back(std::move(item));

        std::vector<uint8> text;
        PutU16(text, ability.ID);
        PutString(text, ability.Icon);
        PutString(text, ability.HasText == true ? ability.Name : std::string());
        PutString(text, ability.HasText == true ? ability.Description : std::string());
        items[2].push_back(std::move(text));
    }
    for (auto const& rankPair : Catalog.Ranks)
    {
        EverQuestAARank const& rank = rankPair.second;
        EverQuestAAAbility const* ability = Catalog.GetAbility(rank.AAID);
        if (ability == nullptr || sent.count(rank.AAID) == 0 || rank.SpellID == 0 ||
            (ability->Kind != EQ_AA_KIND_ACTIVE && ability->Kind != EQ_AA_KIND_ACTIVE_SCRIPT && ability->Kind != EQ_AA_KIND_ACTIVE_TOGGLE))
            continue;
        std::vector<uint8> item;
        PutU16(item, rank.AAID);
        PutU8(item, rank.Rank);
        PutU32(item, rank.SpellID);
        PutU32(item, rank.ReuseSeconds);
        items[1].push_back(std::move(item));
    }
    for (auto const& treePair : Catalog.Trees)
    {
        EverQuestAATree const& tree = treePair.second;
        std::vector<uint8> item;
        PutU8(item, tree.EQClass);
        PutU8(item, tree.Tree);
        PutU8(item, tree.TierPoints);
        PutU8(item, tree.Tiers);
        PutString(item, tree.Name);
        PutString(item, tree.Background);
        items[3].push_back(std::move(item));
    }
    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
    {
        for (EverQuestAATreeSlot const& slotRow : Catalog.SlotsByClass[eqClass])
        {
            if (sent.count(slotRow.AAID) == 0)
                continue;
            std::vector<uint8> item;
            PutU8(item, slotRow.EQClass);
            PutU16(item, slotRow.AAID);
            PutU8(item, slotRow.Tree);
            PutU8(item, slotRow.Tier);
            PutU8(item, slotRow.Column);
            uint16 prereqAAID = Catalog.GetPrereqToBuy(slotRow);    // T1554: none that is not for sale, or the client would not let its slot be picked
            PutU16(item, prereqAAID);
            PutU8(item, prereqAAID != 0 ? slotRow.PrereqRanks : 0);
            items[4].push_back(std::move(item));
        }
    }

    size_t bytes = 0;
    for (uint8 part = 0; part < 5; ++part)
    {
        uint16 total = uint16(std::min<size_t>(items[part].size(), 0xFFFF));
        uint16 index = 0;
        do
        {
            // A part with no items still sends one page, so the client learns its total of 0
            std::vector<uint8> page;
            PutU8(page, EQ_AA_CATALOG_VERSION);
            PutU32(page, Catalog.CatalogVersion);
            PutU8(page, part);
            PutU16(page, index);
            PutU16(page, total);
            while (index < total && (page.size() == EQ_AA_CATALOG_PAGE_HEADER || page.size() + items[part][index].size() <= EQ_AA_CATALOG_PAGE_BYTES))
            {
                page.insert(page.end(), items[part][index].begin(), items[part][index].end());
                ++index;
            }
            bytes += page.size();
            CatalogPages.push_back(std::move(page));
        } while (index < total);
    }
    LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: catalog {:08X} pages built: {} pages, {} bytes (abilities {}, active ranks {}, strings {}, trees {}, slots {})",
        Catalog.CatalogVersion, CatalogPages.size(), bytes, items[0].size(), items[1].size(), items[2].size(), items[3].size(), items[4].size());
}

void EverQuestAAMod::HandleAAPacket(Player* player, WorldPacket& packet)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    uint16 opcode = uint16(packet.GetOpcode());
    size_t left = packet.size() > packet.rpos() ? packet.size() - packet.rpos() : 0;
    auto unreadable = [&]()
    {
        if (state->ShortMessageLogged == true)
            return;
        state->ShortMessageLogged = true;
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): opcode 0x{:X} with {} bytes could not be read; not answered (one line a login)", player->GetName(),
            player->GetGUID().GetCounter(), opcode, left);
    };
    uint32 now = getMSTime();

    if (opcode == CMSG_MW_EQ_AA_REQUEST)
    {
        if (left < 1)
        {
            unreadable();
            return;
        }
        uint8 what = 0;
        packet >> what;
        state->ClientAsked = true;  // 13.M6: pushes start now
        if (what == 0)
        {
            if (state->StateRequestSeen == true && getMSTimeDiff(state->LastStateRequestMS, now) < EQ_AA_STATE_REQUEST_SPACING_MS)
                return;
            state->StateRequestSeen = true;
            state->LastStateRequestMS = now;
            SendAAState(player, EverQuestAAStateEcho());
        }
        else if (what == 1 || what == 2)
        {
            if (state->CatalogStreamSeen == true && getMSTimeDiff(state->LastCatalogStreamMS, now) < EQ_AA_CATALOG_STREAM_SPACING_MS)
                return;
            state->CatalogStreamSeen = true;
            state->LastCatalogStreamMS = now;
            if (IsWireOn() == false)
            {
                SendAAState(player, EverQuestAAStateEcho());
                return;
            }
            if (CatalogPagesBuilt == false)
                BuildCatalogPages();
            for (std::vector<uint8> const& page : CatalogPages)
            {
                WorldPacket data(SMSG_MW_EQ_AA_CATALOG, page.size());
                data.append(page.data(), page.size());
                player->GetSession()->SendPacket(&data);
            }
        }
        return;
    }

    if (opcode != CMSG_MW_EQ_AA_APPLY)
        return;

    // Review M1: the hard cap, counted before anything past the opcode is read; the excess gets no answer
    if (state->ApplyFloodCount == 0 || getMSTimeDiff(state->ApplyFloodWindowMS, now) >= EQ_AA_APPLY_FLOOD_WINDOW_MS)
    {
        state->ApplyFloodWindowMS = now;
        state->ApplyFloodCount = 0;
    }
    if (state->ApplyFloodCount >= EQ_AA_APPLY_FLOOD_MAX)
    {
        if (state->ApplyFloodLogged == false)
        {
            state->ApplyFloodLogged = true;
            LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}): more than {} applies in one second; the rest dropped unanswered (one line a login)",
                player->GetName(), player->GetGUID().GetCounter(), EQ_AA_APPLY_FLOOD_MAX);
        }
        return;
    }
    ++state->ApplyFloodCount;

    // 13.H1 and 13.L3: the version 1 part first, every read after its bytes are known to be there
    if (left < EQ_AA_APPLY_FIXED_BYTES)
    {
        unreadable();
        return;
    }
    uint8 version = 0;
    uint32 catalogVersion = 0;
    uint32 stateSeq = 0;
    uint16 eqClass = 0;
    uint8 op = 0;
    uint8 count = 0;
    packet >> version >> catalogVersion >> stateSeq >> eqClass >> op >> count;
    if (version == 0 || left - EQ_AA_APPLY_FIXED_BYTES < size_t(count) * 3)
    {
        unreadable();
        return;
    }
    std::vector<EverQuestAARankRequest> ranks;
    ranks.reserve(count);
    for (uint8 i = 0; i < count; ++i)
    {
        EverQuestAARankRequest request;
        packet >> request.AAID >> request.Rank;
        ranks.push_back(request);
    }
    uint32 applyID = 0;
    if (version >= 2 && packet.size() - packet.rpos() >= 4)
        packet >> applyID;  // A version 2 apply cut before its applyId is read as version 1 (applyId 0)

    EverQuestAAStateEcho echo;
    echo.Flags = 1;
    echo.StateSeq = stateSeq;
    echo.EQClass = eqClass;
    echo.ApplyID = applyID;
    std::string message;
    bool wireOn = IsWireOn();
    if (wireOn == false)
        echo.Result = EQ_AA_APPLY_DISABLED;
    else if (catalogVersion != Catalog.CatalogVersion)
        echo.Result = EQ_AA_APPLY_STALE;
    else if (state->ApplySeen == true && getMSTimeDiff(state->LastApplyMS, now) < EQ_AA_APPLY_SPACING_MS)
        echo.Result = EQ_AA_APPLY_BUSY;
    else
    {
        state->ApplySeen = true;
        state->LastApplyMS = now;
        if (op != 0 || ranks.empty() == true)
            echo.Result = EQ_AA_APPLY_NOT_NEXT_RANK;
        else if (eqClass < 1 || eqClass > EQ_AA_HIGHEST_EQCLASS)
            echo.Result = EQ_AA_APPLY_DISABLED;     // Before the uint8 the buy takes
        else
            echo.Result = ApplyAARankSet(player, uint8(eqClass), ranks, false, message);
    }
    // A refusal the buy explained goes to the player as its system line (a buy's own lines were sent by it)
    if (echo.Result != EQ_AA_APPLY_OK && message.empty() == false && CanSendAAPacketTo(player) == true)
        ChatHandler(player->GetSession()).SendSysMessage(message);
    if (wireOn == true)
        state->LastResult = echo.Result;
    SendAAState(player, echo);
}

// D1871 (research 35's kind 4): count = unspent; CAN_SPEND and ADDS_TO_TOTAL only with a point and a rank open to buy (seated, tier and
// prerequisite; not the alive/combat part of classFlags 16)
void EverQuestAAMod::AddAAProgressionSummary(Player* player, MWProgressionSummary& summary)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return;
    for (uint8 eqClass : ListAAStateClasses(player, state, Catalog))
    {
        std::vector<uint8> scratch;
        uint16 unspent = 0;
        bool canBuyRank = false;
        if (AppendStateClassBlock(player, state, eqClass, scratch, &unspent, &canBuyRank) == false)
            continue;
        uint8 coreSlot = MAX_MW_CLASS_SLOTS;
        uint8 wireSlot = GetAAStateWireSlot(player, eqClass, coreSlot);
        MWProgressionClass* row = summary.FindClass(MW_WORLD_NORRATH, uint32(eqClass));
        if (wireSlot == MW_PROGRESSION_SLOT_DORMANT && row == nullptr)
        {
            MWClassRecordRow const* record = player->GetClassRecord(MW_WORLD_NORRATH, eqClass);
            MWProgressionClass dormant;
            dormant.world = MW_WORLD_NORRATH;
            dormant.classKey = uint32(eqClass);
            dormant.slot = MW_PROGRESSION_SLOT_DORMANT;
            dormant.level = record != nullptr ? uint8(std::min<uint32>(record->level, 255)) : 0;
            dormant.playedLevel = dormant.level;
            summary.classes.push_back(dormant);
            row = &summary.classes.back();
        }
        if (row == nullptr || wireSlot == 0)
            continue;
        MWProgressionSystem& system = row->GetOrAddSystem(MW_PROGRESSION_KIND_EVERQUEST_AA);
        system.count = unspent;
        if (wireSlot == MW_PROGRESSION_SLOT_DORMANT)
            system.flags = MW_PROGRESSION_FLAG_READ_ONLY;
        else
            system.flags = canBuyRank == true && unspent > 0 ? uint8(MW_PROGRESSION_FLAG_CAN_SPEND | MW_PROGRESSION_FLAG_ADDS_TO_TOTAL) : 0;
    }
}
