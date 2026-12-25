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

// MergedWorlds EverQuest AA (34-A3 C3): resets (research 34 section 6, D1861-D1863, D1983; scratch\lane\34A3-PLAN.md 3.3, P-D8, P-D9, 13.M3, 13.M8,
// 13.X).  Every reset removes all of a class record's ranks at once (there is no per-rank refund, P-D5); unspent points rise by the ranks removed and
// level_points, aa_points, aa_xp and gm_points are untouched.  Cooldowns are kept (stock spell cooldowns, D1631).
// - Free, at login (D1983): the layout changed (tree_version), or a held ability is absent or disabled, or a held rank is above its ranks.  A
//   rejected tree (13.X) is none of these.  The price track is untouched.
// - Paid, at the class's guildmaster (D1861, D1862): the core's talent reset schedule (Player::GetResetCostFor) on the record's own pair; the money,
//   the rank deletes and the state row in one transaction, the state row before SaveGoldToDB (13.M3).  The world thread (CMSG_GOSSIP_SELECT_OPTION
//   is PROCESS_THREADUNSAFE, 13.M8).
// - GM .eqaa reset: free, the same removal.  With AA off nothing here acts

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Chat.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptedGossip.h"
#include "Trainer.h"
#include "World.h"
#include "WorldSession.h"

namespace
{
    // Player lines (spec 10.4 and 6), in one place
    char const* const EQ_AA_TEXT_FREE_RESET = "Your {}'s alternate abilities were reset because they changed. {} ability points returned.";
    char const* const EQ_AA_TEXT_PAID_RESET = "Your {}'s alternate abilities have been forgotten. {} ability points returned.";
    char const* const EQ_AA_TEXT_GOSSIP_ITEM = "I wish to forget my alternate abilities.";
    // A format fmt::format checks at compile time (GCC needs a constant expression for it; a runtime char const* only builds on MSVC)
    constexpr char const EQ_AA_TEXT_GOSSIP_POPUP[] = "Forget every alternate ability of your {}? You get back {} ability points.";

    // Removes every rank of the record: memory, then the delete by key into the caller's transaction.  Returns the ranks removed
    uint32 AppendRemoveAllRanks(Player* player, EverQuestAAClassState& classState, CharacterDatabaseTransaction trans)
    {
        uint32 removed = uint32(classState.Ranks.size());
        classState.Ranks.clear();
        trans->Append("DELETE FROM `mod_everquest_character_aa_rank` WHERE `guid` = {} AND `class_key` = {}", player->GetGUID().GetCounter(), classState.ClassKey);
        return removed;
    }

    bool CanSendPlayerLine(Player* player)
    {
        return player != nullptr && player->GetSession() != nullptr && player->GetSession()->PlayerLogout() == false;
    }
}

// OnPlayerLogin, after the load and the level-point sync (the session is up for the line)
void EverQuestAAMod::ApplyFreeResets(Player* player)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return;
    uint32 playerGUID = player->GetGUID().GetCounter();
    for (auto& classPair : state->Classes)
    {
        EverQuestAAClassState& classState = classPair.second;
        if (classState.EQClass < 1 || classState.EQClass > EQ_AA_HIGHEST_EQCLASS)
            continue;
        uint32 treeVersion = Catalog.TreeVersionByClass[classState.EQClass];
        if (classState.Ranks.empty() == true)
        {
            // A record with no ranks takes the current versions silently (rides the next save)
            if (classState.TreeVersion != treeVersion || classState.CatalogVersion != Catalog.CatalogVersion)
            {
                classState.TreeVersion = treeVersion;
                classState.CatalogVersion = Catalog.CatalogVersion;
                classState.Dirty = true;
            }
            continue;
        }
        std::string why;
        if (classState.TreeVersion != treeVersion)
            why = fmt::format("layout changed ({:08X} -> {:08X})", classState.TreeVersion, treeVersion);
        else
        {
            for (EverQuestAARankRow const& row : classState.Ranks)
            {
                EverQuestAAAbility const* ability = Catalog.GetAbility(row.AAID);
                if (ability == nullptr)
                    why = fmt::format("ability {} is absent", row.AAID);
                else if (ability->Enabled == false)
                    why = fmt::format("ability {} is off", row.AAID);
                else if (row.Rank > ability->Ranks)
                    why = fmt::format("ability {} rank {} is above its {} ranks", row.AAID, uint32(row.Rank), uint32(ability->Ranks));
                if (why.empty() == false)
                    break;
            }
        }
        if (why.empty() == true)
        {
            if (classState.CatalogVersion != Catalog.CatalogVersion)
            {
                classState.CatalogVersion = Catalog.CatalogVersion;   // A change of values only resets nothing (D1983)
                classState.Dirty = true;
            }
            continue;
        }
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        uint32 removed = AppendRemoveAllRanks(player, classState, trans);
        classState.TreeVersion = treeVersion;
        classState.CatalogVersion = Catalog.CatalogVersion;
        AppendClassStateUpsert(trans, playerGUID, classState);
        CharacterDatabase.CommitTransaction(trans);
        classState.Dirty = false;
        player->MarkProgressionSummaryDirty();
        std::string className = GetEQClassStringFromID(classState.EQClass);
        if (CanSendPlayerLine(player) == true)
            ChatHandler(player->GetSession()).PSendSysMessage(EQ_AA_TEXT_FREE_RESET, className, removed);
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): free reset at login, {}: {} ranks cleared", player->GetName(), playerGUID, className,
            uint32(classState.EQClass), why, removed);
    }
}

uint8 EverQuestAAMod::GetGuildmasterEQClass(Creature* creature)
{
    if (creature == nullptr)
        return 0;
    Trainer::Trainer* trainer = sObjectMgr->GetTrainer(creature->GetEntry());
    if (trainer == nullptr || trainer->GetTrainerType() != Trainer::Type::WorldClass)
        return 0;
    uint32 requirement = trainer->GetTrainerRequirement();
    if ((requirement >> 16) != uint32(MW_WORLD_NORRATH))
        return 0;
    uint32 eqClass = requirement & 0xFFFF;
    return eqClass >= 1 && eqClass <= EQ_AA_HIGHEST_EQCLASS ? uint8(eqClass) : 0;
}

// D1861's tests: AA on, ResetEnable, alive, out of combat, not in a battleground or arena, not in a game identity form, the class seated (Primary,
// Secondary or Bonus) and holding a rank
bool EverQuestAAMod::CanOfferPaidReset(Player* player, uint8 eqClass, std::string* whyNot)
{
    auto refuse = [whyNot](std::string const& text) { if (whyNot != nullptr) *whyNot = text; return false; };
    if (Active == false || player == nullptr || eqClass == 0)
        return refuse("EverQuest AA is off");
    if (EverQuest->ConfigAAResetEnable == false)
        return refuse("The guildmasters do not reset alternate abilities on this server.");
    if (player->IsAlive() == false || player->IsInCombat() == true || player->InBattleground() == true || player->InArena() == true)
        return refuse("You can only forget alternate abilities while alive, out of combat, and outside battlegrounds and arenas.");
    if (EverQuest->IsInGameIdentityForm(player) == true)
        return refuse("You cannot forget alternate abilities in this form.");
    if (GetBuyingSlotForEQClass(player, eqClass) == MAX_MW_CLASS_SLOTS)
        return refuse(fmt::format("Your {} is not seated as your Primary, Secondary or Bonus class.", GetEQClassStringFromID(eqClass)));
    EverQuestAAPlayerState* state = GetPlayerState(player);
    auto classIt = state->Classes.find(GetAccountKeyForEQClass(player, eqClass));     // T1532: the seated account
    if (state->Loaded == false || classIt == state->Classes.end() || classIt->second.Ranks.empty() == true)
        return refuse(fmt::format("Your {} has no alternate abilities to forget.", GetEQClassStringFromID(eqClass)));
    return true;
}

// D1862: the core's schedule on the record's own pair; free with NoResetTalentsCost
uint32 EverQuestAAMod::GetPaidResetPrice(EverQuestAAClassState const& classState) const
{
    if (sWorld->getBoolConfig(CONFIG_NO_RESET_TALENT_COST) == true)
        return 0;
    return Player::GetResetCostFor(classState.ResetCost, time_t(classState.ResetTime));
}

bool EverQuestAAMod::AddPaidResetGossipItem(Player* player, Creature* creature)
{
    uint8 eqClass = GetGuildmasterEQClass(creature);
    if (eqClass == 0 || CanOfferPaidReset(player, eqClass) == false)
        return false;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    EverQuestAAClassState const& classState = state->Classes.find(GetAccountKeyForEQClass(player, eqClass))->second;
    uint32 price = GetPaidResetPrice(classState);
    state->ShownResetClassKey = uint8(classState.ClassKey);
    state->ShownResetPrice = price;
    AddGossipItemFor(player, GOSSIP_ICON_TRAINER, EQ_AA_TEXT_GOSSIP_ITEM, EQ_AA_GOSSIP_SENDER_RESET, uint32(eqClass),
        fmt::format(EQ_AA_TEXT_GOSSIP_POPUP, GetEQClassStringFromID(eqClass), classState.Ranks.size()), price, false);
    return true;
}

void EverQuestAAMod::PerformPaidReset(Player* player, Creature* creature, uint8 eqClass)
{
    if (player == nullptr)
        return;
    CloseGossipMenuFor(player);
    // The menu can be stale: every test again, and the class must still be this guildmaster's
    std::string whyNot;
    if (eqClass == 0 || GetGuildmasterEQClass(creature) != eqClass)
        whyNot = "This guildmaster cannot reset that class.";
    else
        CanOfferPaidReset(player, eqClass, &whyNot);
    if (whyNot.empty() == false)
    {
        ChatHandler(player->GetSession()).SendSysMessage(whyNot);
        return;
    }
    EverQuestAAPlayerState* state = GetPlayerState(player);
    EverQuestAAClassState& classState = state->Classes.find(GetAccountKeyForEQClass(player, eqClass))->second;
    uint32 price = GetPaidResetPrice(classState);
    // Review L4: charge exactly the price the menu showed.  If it changed since (a GM's .eqaa resetprice, a .reload, a month boundary), refuse
    // and show the menu again with the price as it is now
    if (state->ShownResetClassKey != classState.ClassKey || state->ShownResetPrice != price)
    {
        ChatHandler(player->GetSession()).SendSysMessage("The price to forget your alternate abilities has changed. Please look at it again.");
        if (creature != nullptr)
        {
            player->PrepareGossipMenu(creature, creature->GetGossipMenuId(), true);
            AddPaidResetGossipItem(player, creature);
            player->SendPreparedGossip(creature);
        }
        return;
    }
    state->ShownResetClassKey = 0;
    state->ShownResetPrice = 0;
    if (player->HasEnoughMoney(price) == false)
    {
        player->SendBuyError(BUY_ERR_NOT_ENOUGHT_MONEY, creature, 0, 0);   // The money is checked before anything is cleared
        return;
    }

    // Memory first, then one transaction: the rank deletes, the whole state row (before SaveGoldToDB, so the save hook inside it has nothing
    // dirty to add, 13.M3), then the gold
    uint32 playerGUID = player->GetGUID().GetCounter();
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    uint32 removed = AppendRemoveAllRanks(player, classState, trans);
    classState.ResetCost = price;
    classState.ResetTime = uint32(GameTime::GetGameTime().count());
    classState.ResetCount = uint16(std::min<uint32>(uint32(classState.ResetCount) + 1, 0xFFFF));
    classState.TreeVersion = Catalog.TreeVersionByClass[eqClass];
    classState.CatalogVersion = Catalog.CatalogVersion;
    AppendClassStateUpsert(trans, playerGUID, classState);
    classState.Dirty = false;
    if (price > 0)
        player->ModifyMoney(-int32(price));
    player->SaveGoldToDB(trans);
    CharacterDatabase.CommitTransaction(trans);
    player->MarkProgressionSummaryDirty();
    std::string className = GetEQClassStringFromID(eqClass);
    ChatHandler(player->GetSession()).PSendSysMessage(EQ_AA_TEXT_PAID_RESET, className, removed);
    LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): paid reset at {}: {} ranks cleared, price {} copper, resets {}", player->GetName(), playerGUID,
        className, uint32(eqClass), creature != nullptr ? creature->GetEntry() : 0, removed, price, uint32(classState.ResetCount));
    // C4 (spec 6): the class's spells taken back and the carriers worked out again
    RefreshAAEffects(player, "a paid reset");
}

// .eqaa reset <eqclass>: free (D1863); the price track is untouched
void EverQuestAAMod::GMResetRanks(Player* player, uint8 number, std::vector<std::string>& lines)
{
    uint8 eqClass = 0;
    uint32 classKey = GetAccountKeyForGMNumber(player, number, eqClass);
    if (Active == false)
    {
        lines.push_back("EverQuest AA is off: " + OffReason);
        return;
    }
    if (eqClass < 1 || eqClass > EQ_AA_HIGHEST_EQCLASS)   // Review L2: TreeVersionByClass has 16 entries
    {
        lines.push_back(fmt::format("{} is not an EverQuest class number (1-{})", uint32(number), uint32(EQ_AA_HIGHEST_EQCLASS)));
        return;
    }
    EverQuestAAPlayerState* state = GetPlayerState(player);
    auto classIt = state->Classes.find(classKey);
    if (state->Loaded == false || classIt == state->Classes.end())
    {
        lines.push_back(fmt::format("{} has no AA row for EverQuest class {}", player->GetName(), uint32(number)));
        return;
    }
    EverQuestAAClassState& classState = classIt->second;
    uint32 playerGUID = player->GetGUID().GetCounter();
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    uint32 removed = AppendRemoveAllRanks(player, classState, trans);
    classState.TreeVersion = Catalog.TreeVersionByClass[eqClass];
    classState.CatalogVersion = Catalog.CatalogVersion;
    AppendClassStateUpsert(trans, playerGUID, classState);
    CharacterDatabase.CommitTransaction(trans);
    classState.Dirty = false;
    player->MarkProgressionSummaryDirty();
    std::string className = GetEQClassStringFromID(eqClass);
    if (CanSendPlayerLine(player) == true)
        ChatHandler(player->GetSession()).PSendSysMessage(EQ_AA_TEXT_PAID_RESET, className, removed);
    LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): .eqaa reset: {} ranks cleared", player->GetName(), playerGUID, className, uint32(eqClass), removed);
    RefreshAAEffects(player, "a GM reset");     // C4
    lines.push_back(fmt::format("{} {}: {} ranks removed; unspent {}", player->GetName(), className, removed, classState.GetUnspentPoints()));
}

// .eqaa resetprice <eqclass> [cost time]: the next paid reset's price; with both arguments the stored pair is set first (P18)
void EverQuestAAMod::GMResetPrice(Player* player, uint8 number, Optional<uint32> cost, Optional<uint32> resetTime, std::vector<std::string>& lines)
{
    uint8 eqClass = 0;
    uint32 classKey = GetAccountKeyForGMNumber(player, number, eqClass);
    if (Active == false)
    {
        lines.push_back("EverQuest AA is off: " + OffReason);
        return;
    }
    if (eqClass < 1 || eqClass > EQ_AA_HIGHEST_EQCLASS)   // Review L2: TreeVersionByClass has 16 entries
    {
        lines.push_back(fmt::format("{} is not an EverQuest class number (1-{})", uint32(number), uint32(EQ_AA_HIGHEST_EQCLASS)));
        return;
    }
    EverQuestAAPlayerState* state = GetPlayerState(player);
    auto classIt = state->Classes.find(classKey);
    if (state->Loaded == false || classIt == state->Classes.end())
    {
        lines.push_back(fmt::format("{} has no AA row for EverQuest class {}", player->GetName(), uint32(number)));
        return;
    }
    EverQuestAAClassState& classState = classIt->second;
    if (cost.has_value() == true && resetTime.has_value() == true)
    {
        classState.ResetCost = *cost;
        classState.ResetTime = *resetTime;
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        AppendClassStateUpsert(trans, player->GetGUID().GetCounter(), classState);
        CharacterDatabase.CommitTransaction(trans);
        classState.Dirty = false;
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): .eqaa resetprice set the pair to {} copper at {}", player->GetName(),
            player->GetGUID().GetCounter(), GetEQClassStringFromID(eqClass), uint32(eqClass), classState.ResetCost, classState.ResetTime);
    }
    lines.push_back(fmt::format("{} {}: next paid reset {} copper (last {} copper at {}, {} paid resets){}", player->GetName(), GetEQClassStringFromID(eqClass),
        GetPaidResetPrice(classState), classState.ResetCost, classState.ResetTime, uint32(classState.ResetCount),
        sWorld->getBoolConfig(CONFIG_NO_RESET_TALENT_COST) == true ? " (NoResetTalentsCost is on)" : ""));
}
