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

// MergedWorlds EverQuest AA (34-A3 C1): each player's AA state, from mod_everquest_character_aa and mod_everquest_character_aa_rank (research 34
// section 9.1).  Read once at login (a blocking read in OnPlayerLoadFromDB, after the login holder, which is queued after the logout save, so it
// never sees stale rows: CharacterDatabase.WorkerThreads is 1).  Written only as whole-row upserts with absolute values (13.M3), so a write that
// lands twice, or in a transaction it did not expect (SaveGoldToDB also calls OnPlayerSaveCharacterValues), is harmless

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "Player.h"

#include <set>

namespace
{
    // The wire's slot numbering (0x578, spec 10.1): 0 not seated, 1 Primary, 2 Secondary, 3 Bonus, 4 dormant
    uint8 GetAAWireSlotForEQClass(Player* player, uint8 eqClass, uint8& coreSlot)
    {
        coreSlot = MAX_MW_CLASS_SLOTS;
        for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
        {
            MWActiveClass const& active = player->GetClassSet().slots[slot];
            if (active.IsSet() == true && active.cls.world == MW_WORLD_NORRATH && active.cls.id == eqClass)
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

    char const* GetAAWireSlotText(uint8 wireSlot)
    {
        switch (wireSlot)
        {
            case 1: return "Primary";
            case 2: return "Secondary";
            case 3: return "Bonus";
            case 4: return "dormant";
            default: return "not seated";
        }
    }
}

EverQuestAAPlayerState* EverQuestAAMod::GetPlayerState(Player* player)
{
    return player->CustomData.GetDefault<EverQuestAAPlayerState>(EQ_PLAYER_CUSTOMDATA_AA);
}

// OnPlayerLoadFromDB (the login; the world thread).  Only while AA is on, so a server without the catalog adds no query to a login
void EverQuestAAMod::LoadPlayerState(Player* player)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    state->Classes.clear();
    state->Loaded = false;
    uint32 playerGUID = player->GetGUID().GetCounter();

    if (QueryResult result = CharacterDatabase.Query("SELECT `class_key`, `eqclass`, `level_seen`, `level_points`, `aa_points`, `aa_xp`, `gm_points`, `reset_cost`, `reset_time`, "
        "`reset_count`, `catalog_version`, `tree_version`, `flags` FROM `mod_everquest_character_aa` WHERE `guid` = {} ORDER BY `class_key`", playerGUID))
    {
        do
        {
            Field* fields = result->Fetch();
            EverQuestAAClassState classState;
            classState.ClassKey = fields[0].Get<uint32>();
            classState.EQClass = fields[1].Get<uint8>();
            classState.LevelSeen = fields[2].Get<uint8>();
            classState.LevelPoints = fields[3].Get<uint16>();
            classState.AAPoints = fields[4].Get<uint32>();
            classState.AAXP = fields[5].Get<uint32>();
            classState.GMPoints = fields[6].Get<int32>();
            classState.ResetCost = fields[7].Get<uint32>();
            classState.ResetTime = fields[8].Get<uint32>();
            classState.ResetCount = fields[9].Get<uint16>();
            classState.CatalogVersion = fields[10].Get<uint32>();
            classState.TreeVersion = fields[11].Get<uint32>();
            classState.Flags = fields[12].Get<uint32>();
            state->Classes[classState.ClassKey] = classState;
        } while (result->NextRow());
    }

    uint32 orphanRankCount = 0;
    if (QueryResult result = CharacterDatabase.Query("SELECT `class_key`, `aa_id`, `rank`, `seq`, `level_taken`, `taken_at` FROM `mod_everquest_character_aa_rank` "
        "WHERE `guid` = {} ORDER BY `class_key`, `seq`", playerGUID))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 classKey = fields[0].Get<uint32>();
            auto classIt = state->Classes.find(classKey);
            if (classIt == state->Classes.end())
            {
                // A rank row with no state row: kept in the table untouched (a reset or .eqaa reset clears it), not counted here
                ++orphanRankCount;
                continue;
            }
            EverQuestAARankRow rankRow;
            rankRow.AAID = fields[1].Get<uint16>();
            rankRow.Rank = fields[2].Get<uint8>();
            rankRow.Seq = fields[3].Get<uint32>();
            rankRow.LevelTaken = fields[4].Get<uint8>();
            rankRow.TakenAt = fields[5].Get<uint32>();
            classIt->second.Ranks.push_back(rankRow);
        } while (result->NextRow());
    }
    if (orphanRankCount != 0)
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) has {} rank rows with no state row; they are left as they are", player->GetName(), playerGUID, orphanRankCount);
    state->Loaded = true;
    MoveBonusEarningsToBonusAccount(player, state);
}

// T1532 (Nathan, 2026-12-24): a Bonus has an account of its own.  Before that it earned and bought in the class's own one.  AA experience is earned only at the
// top, so an account that never got a point for a level of its own (level_seen 1, no level points) can only have been earned in as the Bonus: it becomes the
// Bonus's, and the class's own starts empty.  An account with points of its own levels cannot be split (a rank does not say which point paid for it) and
// stays whole with the class; so does one with a GM's points beside a class record.  Once: afterwards the Bonus's account exists.  Everything in one transaction
void EverQuestAAMod::MoveBonusEarningsToBonusAccount(Player* player, EverQuestAAPlayerState* state)
{
    uint32 playerGUID = player->GetGUID().GetCounter();
    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
    {
        uint32 ownKey = GetAccountKey(MW_CLASS_SLOT_PRIMARY, eqClass);
        uint32 bonusKey = GetAccountKey(MW_CLASS_SLOT_BONUS, eqClass);
        auto ownIt = state->Classes.find(ownKey);
        if (ownIt == state->Classes.end() || state->Classes.count(bonusKey) != 0)
            continue;
        EverQuestAAClassState const& own = ownIt->second;
        if (own.LevelSeen > 1 || own.LevelPoints != 0)
            continue;
        if (own.AAPoints == 0 && own.AAXP == 0 && own.GMPoints == 0 && own.Ranks.empty() == true)
            continue;
        if (own.GMPoints != 0 && player->GetClassRecord(MW_WORLD_NORRATH, eqClass) != nullptr)
            continue;
        EverQuestAAClassState bonus = own;
        bonus.ClassKey = bonusKey;
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        trans->Append("DELETE FROM `mod_everquest_character_aa_rank` WHERE `guid` = {} AND `class_key` IN ({}, {})", playerGUID, ownKey, bonusKey);
        trans->Append("DELETE FROM `mod_everquest_character_aa` WHERE `guid` = {} AND `class_key` = {}", playerGUID, ownKey);
        AppendClassStateUpsert(trans, playerGUID, bonus);
        for (EverQuestAARankRow const& rankRow : bonus.Ranks)
            AppendRankUpsert(trans, playerGUID, bonusKey, rankRow);
        CharacterDatabase.CommitTransaction(trans);
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): earned only as the Bonus: account {} is now {} ({} AA points, aa_xp {}, {} ranks)", player->GetName(),
            playerGUID, GetEQClassStringFromID(eqClass), uint32(eqClass), ownKey, bonusKey, bonus.AAPoints, bonus.AAXP, bonus.Ranks.size());
        state->Classes.erase(ownIt);
        state->Classes.emplace(bonusKey, bonus);
    }
}

void EverQuestAAMod::AppendClassStateUpsert(CharacterDatabaseTransaction trans, uint32 playerGUID, EverQuestAAClassState const& state)
{
    trans->Append("INSERT INTO `mod_everquest_character_aa` (`guid`, `class_key`, `eqclass`, `level_seen`, `level_points`, `aa_points`, `aa_xp`, `gm_points`, `reset_cost`, "
        "`reset_time`, `reset_count`, `catalog_version`, `tree_version`, `flags`) VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}) "
        "ON DUPLICATE KEY UPDATE `eqclass` = {}, `level_seen` = {}, `level_points` = {}, `aa_points` = {}, `aa_xp` = {}, `gm_points` = {}, `reset_cost` = {}, "
        "`reset_time` = {}, `reset_count` = {}, `catalog_version` = {}, `tree_version` = {}, `flags` = {}",
        playerGUID, state.ClassKey, uint32(state.EQClass), uint32(state.LevelSeen), uint32(state.LevelPoints), state.AAPoints, state.AAXP, state.GMPoints, state.ResetCost,
        state.ResetTime, uint32(state.ResetCount), state.CatalogVersion, state.TreeVersion, state.Flags,
        uint32(state.EQClass), uint32(state.LevelSeen), uint32(state.LevelPoints), state.AAPoints, state.AAXP, state.GMPoints, state.ResetCost,
        state.ResetTime, uint32(state.ResetCount), state.CatalogVersion, state.TreeVersion, state.Flags);
}

void EverQuestAAMod::AppendRankUpsert(CharacterDatabaseTransaction trans, uint32 playerGUID, uint32 classKey, EverQuestAARankRow const& rankRow)
{
    trans->Append("INSERT INTO `mod_everquest_character_aa_rank` (`guid`, `class_key`, `aa_id`, `rank`, `seq`, `level_taken`, `taken_at`) VALUES ({}, {}, {}, {}, {}, {}, {}) "
        "ON DUPLICATE KEY UPDATE `seq` = {}, `level_taken` = {}, `taken_at` = {}",
        playerGUID, classKey, uint32(rankRow.AAID), uint32(rankRow.Rank), rankRow.Seq, uint32(rankRow.LevelTaken), rankRow.TakenAt,
        rankRow.Seq, uint32(rankRow.LevelTaken), rankRow.TakenAt);
}

// OnPlayerSaveCharacterValues: the character save, and every SaveGoldToDB (a paid reset's own transaction, mail, auction, trade).  Each dirty
// class state is appended as a whole-row upsert, then marked clean (13.M3).  Nothing marks a state dirty before C2
void EverQuestAAMod::AppendPlayerStateSave(Player* player, CharacterDatabaseTransaction trans)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = player->CustomData.Get<EverQuestAAPlayerState>(EQ_PLAYER_CUSTOMDATA_AA);
    if (state == nullptr || state->Loaded == false)
        return;
    uint32 playerGUID = player->GetGUID().GetCounter();
    for (auto& classPair : state->Classes)
    {
        if (classPair.second.Dirty == false)
            continue;
        AppendClassStateUpsert(trans, playerGUID, classPair.second);
        classPair.second.Dirty = false;
    }
}

// Appended to the core's final delete transaction (EverQuestMod::AppendPlayerDeleteStatements), whether AA is on or not: rows written while it was
// on go with the character.  Each DELETE on its own, when its table and guid column exist (13.L1, review M2), so a delete transaction never
// carries a 1146 and never leaves one table's rows behind because the other table is missing
void EverQuestAAMod::AppendPlayerDeleteStatements(CharacterDatabaseTransaction trans, uint32 playerGUID)
{
    if (CanDeleteFromCharacterTable(1) == true)
        trans->Append("DELETE FROM `mod_everquest_character_aa_rank` WHERE `guid` = {}", playerGUID);
    if (CanDeleteFromCharacterTable(0) == true)
        trans->Append("DELETE FROM `mod_everquest_character_aa` WHERE `guid` = {}", playerGUID);
}

// GM .eqaa state: every EverQuest class of the character (its records, the seated classes and any stored AA row), with what is stored for it.
// Memory only; the world thread
void EverQuestAAMod::BuildStateLines(Player* player, std::vector<std::string>& lines)
{
    lines.push_back(fmt::format("EverQuest AA for {}: {}", player->GetName(), Active == true ? std::string("on") : "off: " + OffReason));
    if (Active == false)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    lines.push_back(fmt::format("state {}; the client has {}asked this session; {} temporary AA spells granted",
        state->Loaded == true ? "loaded" : "not loaded", state->ClientAsked == true ? "" : "not ", state->GrantedSpellIDs.size()));

    std::set<uint8> eqClasses;
    for (MWClassRecordRow const& row : player->GetClassSet().records)
        if (row.world == MW_WORLD_NORRATH && row.classId >= 1 && row.classId <= EQ_AA_HIGHEST_EQCLASS)
            eqClasses.insert(uint8(row.classId));
    for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
    {
        MWActiveClass const& active = player->GetClassSet().slots[slot];
        if (active.IsSet() == true && active.cls.world == MW_WORLD_NORRATH && active.cls.id >= 1 && active.cls.id <= EQ_AA_HIGHEST_EQCLASS)
            eqClasses.insert(uint8(active.cls.id));
    }
    for (auto const& classPair : state->Classes)
        if (classPair.second.EQClass >= 1 && classPair.second.EQClass <= EQ_AA_HIGHEST_EQCLASS)
            eqClasses.insert(classPair.second.EQClass);
    if (eqClasses.empty() == true)
    {
        lines.push_back("no EverQuest class");
        return;
    }

    for (uint8 eqClass : eqClasses)
    {
        uint8 coreSlot = MAX_MW_CLASS_SLOTS;
        uint8 wireSlot = GetAAWireSlotForEQClass(player, eqClass, coreSlot);
        MWClassRecordRow const* record = player->GetClassRecord(MW_WORLD_NORRATH, eqClass);
        std::string levelText = record != nullptr ? fmt::format("record level {} peak {}", uint32(record->level), uint32(record->peakLevel)) : std::string("no class record");
        if (coreSlot < MAX_MW_CLASS_SLOTS)
            levelText += fmt::format(", played level {} (real {})", uint32(player->GetClassSpellGateLevel(coreSlot)), uint32(player->GetClassRealLevel(coreSlot)));
        lines.push_back(fmt::format("{} ({}), class_key {}: {}; {}; {}", GetEQClassStringFromID(eqClass), uint32(eqClass), GetAccountKeyForEQClass(player, eqClass), GetAAWireSlotText(wireSlot), levelText,
            EverQuestAA->GetCatalog().HasTrees(eqClass) == true ? fmt::format("treeVersion now {:08X}", EverQuestAA->GetCatalog().TreeVersionByClass[eqClass]) : std::string("no trees")));

        // T1532: the account in use (the seat's, else the class's own), then the class's other one when there is one
        uint32 seatedKey = GetAccountKeyForEQClass(player, eqClass);
        uint32 otherKey = GetAccountKey(IsBonusAccountKey(seatedKey) == true ? uint8(MW_CLASS_SLOT_PRIMARY) : uint8(MW_CLASS_SLOT_BONUS), eqClass);
        for (uint32 classKey : { seatedKey, otherKey })
        {
            if (classKey == otherKey)
            {
                if (state->Classes.count(otherKey) == 0)
                    continue;
                lines.push_back(fmt::format("{} ({}), class_key {}: {}", GetEQClassStringFromID(eqClass), uint32(eqClass), otherKey,
                    IsBonusAccountKey(otherKey) == true ? "its account as the Bonus, not in use" : "the class's own account, not in use"));
            }
            auto classIt = state->Classes.find(classKey);
            if (classIt == state->Classes.end())
            {
                lines.push_back("  no AA row yet (the first level-point sync makes it)");
                continue;
            }
            EverQuestAAClassState const& classState = classIt->second;
            lines.push_back(fmt::format("  level_seen {}, points: level {} + aa {} + gm {} - ranks {} = unspent {}; aa_xp {}; flags {}{}",
                uint32(classState.LevelSeen), uint32(classState.LevelPoints), classState.AAPoints, classState.GMPoints, classState.Ranks.size(), classState.GetUnspentPoints(),
                classState.AAXP, classState.Flags, classState.Dirty == true ? " (not saved yet)" : ""));
            lines.push_back(fmt::format("  paid resets {} (last cost {} copper at {}); catalog_version {:08X}, tree_version {:08X}", uint32(classState.ResetCount), classState.ResetCost,
                classState.ResetTime, classState.CatalogVersion, classState.TreeVersion));
            // C3 (D1982): the ranks in effect in the class's slot (none when it is not seated as the Primary, the Secondary or the Bonus)
            uint8 buyingSlot = classKey == seatedKey ? GetBuyingSlotForEQClass(player, eqClass) : uint8(MAX_MW_CLASS_SLOTS);
            std::map<uint16, uint8> liveRanks;
            uint16 budget = 0;
            ComputeRanksInEffect(player, classState, buyingSlot, liveRanks, budget);
            std::string liveText;
            for (auto const& livePair : liveRanks)
                liveText += fmt::format(" {}:{}", livePair.first, uint32(livePair.second));
            lines.push_back(fmt::format("  in effect (budget {}):{}", buyingSlot == MAX_MW_CLASS_SLOTS ? std::string("not seated") :
                (budget == EQ_AA_BUDGET_ALL ? std::string("all") : std::to_string(budget)), liveText.empty() == true ? std::string(" none") : liveText));
            for (EverQuestAARankRow const& rankRow : classState.Ranks)
            {
                EverQuestAAAbility const* ability = EverQuestAA->GetCatalog().GetAbility(rankRow.AAID);
                lines.push_back(fmt::format("  seq {}: {} ({}) rank {}, taken at level {}", rankRow.Seq, rankRow.AAID,
                    ability != nullptr && ability->HasText == true ? ability->Name : std::string("not in the catalog"), uint32(rankRow.Rank), uint32(rankRow.LevelTaken)));
            }
        }
    }
    // C4 (13.H3, D1627): the active spells and the carriers on the character
    BuildEffectStateLines(player, lines);
}
