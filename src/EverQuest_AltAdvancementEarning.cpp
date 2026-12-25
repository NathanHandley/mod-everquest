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

// MergedWorlds EverQuest AA (34-A3 C2): earning (research 34 sections 5.1-5.3; scratch\lane\34A3-PLAN.md 3.2 and 13).
// - Level points (D1852, D1853): one per real level from 2, per class record, against the level_seen (levels already paid) mark; a record's
//   first sync is the D1858 grant.  Never during a mentorship role (review H1/H2).
//   A paying sync writes its state row at once, in its own transaction.
// - AA experience past the top (D1854-D1856, D1970, D1997): the core seam (Player::GiveXP's top branch), the LevelCap park's kill paths and the
//   Secondary's pool, each through CreditAAExperience behind WillCreditAA.  It rides the character save (OnPlayerSaveCharacterValues), as experience
//   does.  The Bonus earns too (Nathan answer 7, Integrator 2026-12-15): research 37's seam hands it the raw amount while the Primary is at its
//   top (Player::AwardBodyExperience), and it pays its class's AA at the Bonus's own top.  No mentorship role earns (13.H2).
// - With AA off (EverQuest.AA.Enable 0, no catalog, a rejected catalog) nothing here acts, and every caller keeps today's path.
// Everything here runs on the player's own thread (its map thread, or the world thread for the login and a command) and touches only that
// player's state; the catalog is read only

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Chat.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "World.h"
#include "WorldSession.h"

#include <algorithm>
#include <limits>

namespace
{
    // M2 (Integrator T799): set while ApplyOtherModuleXPHooks re-fires the experience hooks for a park credit, so mod-everquest's own
    // OnPlayerGiveXP (the pool, the anchor's bank) stays out of it.  Per thread: each map thread credits only its own players
    thread_local bool RefiringOtherModuleXPHooks = false;

    // Player lines (spec 10.4), in one place so the wording changes in one place
    char const* const EQ_AA_TEXT_ONE_POINT = "You have gained an ability point! You now have {} ability points.";
    char const* const EQ_AA_TEXT_SEVERAL_POINTS = "You have gained {} ability points.";
    char const* const EQ_AA_TEXT_CAP = "You cannot gain any further Alternate Advancement experience. Spend some ability points.";

    bool CanSendPlayerLine(Player* player)
    {
        return player != nullptr && player->GetSession() != nullptr && player->GetSession()->PlayerLogout() == false;
    }

    void SendPointLine(Player* player, uint32 paid, int64 unspent)
    {
        if (paid == 0 || CanSendPlayerLine(player) == false)
            return;
        if (paid == 1)
            ChatHandler(player->GetSession()).PSendSysMessage(EQ_AA_TEXT_ONE_POINT, unspent);
        else
            ChatHandler(player->GetSession()).PSendSysMessage(EQ_AA_TEXT_SEVERAL_POINTS, paid);
    }

    void WriteClassStateNow(Player* player, EverQuestAAClassState& classState)
    {
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        EverQuestAAMod::AppendClassStateUpsert(trans, player->GetGUID().GetCounter(), classState);
        CharacterDatabase.CommitTransaction(trans);
        classState.Dirty = false;   // The whole row went, aa_xp included
    }
}

uint8 EverQuestAAMod::GetSlotEQClass(Player* player, uint8 slot)
{
    if (player == nullptr || slot >= MAX_MW_CLASS_SLOTS || player->GetClassSet().loaded == false)
        return 0;
    MWActiveClass const& active = player->GetClassSet().slots[slot];
    if (active.IsSet() == false || active.cls.world != MW_WORLD_NORRATH || active.cls.id < 1 || active.cls.id > EQ_AA_HIGHEST_EQCLASS)
        return 0;
    return uint8(active.cls.id);
}

// D1853 / D1858, with the C2 review's H2, and T1532.  Each EverQuest class record the character holds (seated or dormant, D1625) and the seated
// EverQuest classes, each with trees in the catalog.  Only real levels count, never a record's peak: an apprentice tether raises the Primary's
// peak (Player::UpdateClassSetLevels), and a character saved while tethered holds the borrowed level in its record.  So a seated Primary or
// Secondary counts its slot's real level only (current between saves, P-D6), and a dormant record its saved level: the class's own account.
// T1532 (Nathan, 2026-12-24: "Bonus class version has the same AA points to spend as if it was leveled to that level", "Bonus class level is in Primary
// context only"; that replaces T1379): the Bonus counts the Primary's real level, held to its own class's top, in an account of its own (GetAccountKey).  The
// two never meet: the Bonus's level pays nothing into the class's own account, nor its record's into the Bonus's, and one call can pay both.  A pre-rewrite
// profile (T1380) is the class's own: its record has that level once the class is taken up, and pays then.  level_seen is each account's
// levels-already-paid high-water mark: only a rise above it pays, a level lost never takes a point back and a level gained again never pays twice.
// Nothing runs while the player holds any mentorship role (13.H2) or inside the class switch's reload (L4: the slot would hold the incoming class at the
// outgoing level)
uint32 EverQuestAAMod::SyncAALevelPoints(Player* player, char const* why)
{
    if (Active == false || player == nullptr || player->GetClassSet().loaded == false || player->IsProfileSwapReloading() == true)
        return 0;
    if (EverQuest->GetMentorshipRoleForPlayerGUID(player->GetGUID()) != EQ_MENTORSHIP_ROLE_NONE)
        return 0;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    if (state->Loaded == false)
        return 0;

    std::map<uint32, uint8> levelByAccount;     // By class_key
    std::set<uint32> seatedAccounts;
    std::set<uint8> slotLevelClasses;   // Seated as the Primary or the Secondary: the slot's real level stands in for the record
    for (uint8 slot = MW_CLASS_SLOT_PRIMARY; slot < MAX_MW_CLASS_SLOTS; ++slot)
    {
        uint8 eqClass = GetSlotEQClass(player, slot);
        if (eqClass == 0 || Catalog.HasTrees(eqClass) == false || player->IsClassLent(slot) == true)
            continue;
        uint8 slotLevel = 1;
        if (slot != MW_CLASS_SLOT_BONUS)
        {
            slotLevel = player->GetClassRealLevel(slot);
            slotLevelClasses.insert(eqClass);
        }
        else
            slotLevel = std::min<uint8>(player->GetClassRealLevel(MW_CLASS_SLOT_PRIMARY), Player::GetClassMaxLevel(player->GetClassSet().slots[slot].cls));    // T1532
        uint32 classKey = GetAccountKey(slot, eqClass);
        uint8& level = levelByAccount[classKey];
        level = std::max(level, slotLevel);
        seatedAccounts.insert(classKey);
    }
    for (MWClassRecordRow const& row : player->GetClassSet().records)
    {
        if (row.world != MW_WORLD_NORRATH || row.classId < 1 || row.classId > EQ_AA_HIGHEST_EQCLASS || Catalog.HasTrees(uint8(row.classId)) == false)
            continue;
        if (slotLevelClasses.count(uint8(row.classId)) != 0)
            continue;
        uint8& level = levelByAccount[GetAccountKey(MW_CLASS_SLOT_PRIMARY, uint8(row.classId))];     // The class's own account, also while it is the Bonus
        level = std::max<uint8>(level, row.level);
    }

    uint32 paidTotal = 0;
    uint32 playerGUID = player->GetGUID().GetCounter();
    for (auto const& levelPair : levelByAccount)
    {
        uint32 classKey = levelPair.first;
        bool isBonusAccount = IsBonusAccountKey(classKey);
        uint8 eqClass = uint8(isBonusAccount == true ? classKey - EQ_AA_BONUS_ACCOUNT_OFFSET : classKey);
        // The Bonus's levels are always paid: it plays at them, whenever it was first seated
        bool grantReached = isBonusAccount == true || EverQuest->ConfigAAGrantReachedLevelsAtFirstLogin == true;
        uint8 level = std::max<uint8>(levelPair.second, 1);
        auto classIt = state->Classes.find(classKey);
        uint32 paid = 0;
        if (classIt == state->Classes.end())
        {
            // The record's first sync (D1858, L7): made once, written at once whether it pays or not
            EverQuestAAClassState classState;
            classState.ClassKey = classKey;
            classState.EQClass = eqClass;
            classState.LevelSeen = level;
            classState.LevelPoints = grantReached == true ? uint16(level - 1) : 0;
            classState.CatalogVersion = Catalog.CatalogVersion;
            classState.TreeVersion = Catalog.TreeVersionByClass[eqClass];
            classState.Flags = EQ_AA_CLASS_FLAG_FIRST_GRANT_DONE;
            paid = classState.LevelPoints;
            classIt = state->Classes.emplace(classKey, classState).first;
            WriteClassStateNow(player, classIt->second);
            LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): first sync ({}): level {}, {} level points granted{}", player->GetName(), playerGUID,
                GetEQClassStringFromID(eqClass), classKey, why, uint32(level), paid,
                grantReached == true ? "" : " (GrantReachedLevelsAtFirstLogin is off: only later levels pay)");
        }
        else if (level > classIt->second.LevelSeen)
        {
            EverQuestAAClassState& classState = classIt->second;
            uint8 oldSeen = classState.LevelSeen;
            paid = uint32(level - oldSeen);
            classState.LevelPoints = uint16(std::min<uint32>(uint32(classState.LevelPoints) + paid, 0xFFFF));
            classState.LevelSeen = level;
            WriteClassStateNow(player, classState);
            LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): level {} -> {} ({}): {} level points paid, {} in all", player->GetName(), playerGUID,
                GetEQClassStringFromID(eqClass), classKey, uint32(oldSeen), uint32(level), why, paid, uint32(classState.LevelPoints));
        }
        if (paid == 0)
            continue;
        paidTotal += paid;
        player->MarkProgressionSummaryDirty();
        MarkAAStateChanged(player);     // C5
        if (seatedAccounts.count(classKey) != 0)
            SendPointLine(player, paid, classIt->second.GetUnspentPoints());
    }
    return paidTotal;
}

// L6: the Primary's top is Player::GiveXP's own (the server's max, the class's, the trial cap), so a true answer means GiveXP reaches the seam;
// at the LevelCap park it is the parked bar that IsPlayerReportingLevelCap reports (GiveXP then sees MaxPlayerLevel).  A trial account held below its
// class's top is never at the top (D1855).  The Secondary: its record at GetClassMaxLevel, or parked at the LevelCap (T1370).  The Bonus: its played level at its class's top, or
// at the parked Primary's level (T1371)
bool EverQuestAAMod::IsClassAtAATop(Player* player, uint8 slot, uint8* topLevel)
{
    uint8 eqClass = GetSlotEQClass(player, slot);
    if (eqClass == 0)
        return false;
    MWClassId cls = player->GetClassSet().slots[slot].cls;
    uint8 classTop = Player::GetClassMaxLevel(cls);
    if (slot == MW_CLASS_SLOT_PRIMARY)
    {
        classTop = uint8(std::min<uint32>(classTop, sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL)));
        uint8 realLevel = player->GetClassRealLevel(slot);
        if (uint32 trialLevelCap = sWorld->getIntConfig(CONFIG_TRIAL_LEVEL_CAP))
            if (player->GetSession() != nullptr && player->GetSession()->IsTrialAccount() == true && trialLevelCap < classTop && realLevel >= trialLevelCap)
                return false;
        if (realLevel >= classTop)
        {
            if (topLevel != nullptr)
                *topLevel = classTop;
            return true;
        }
        if (EverQuest->IsPlayerReportingLevelCap(player) == true)
        {
            if (topLevel != nullptr)
                *topLevel = realLevel;
            return true;
        }
        return false;
    }
    // T1370: the Secondary's park at the LevelCap, as the Primary's above
    if (slot == MW_CLASS_SLOT_SECONDARY && EverQuest->IsSecondaryParkedAtLevelCap(player) == true)
    {
        if (topLevel != nullptr)
            *topLevel = player->GetClassRealLevel(slot);
        return true;
    }
    uint8 level = slot == MW_CLASS_SLOT_BONUS ? player->GetClassSpellGateLevel(slot) : player->GetClassRealLevel(slot);
    // T1371: the Bonus plays at the Primary's level, so it is at its top while the Primary is parked at the LevelCap
    if (slot == MW_CLASS_SLOT_BONUS && level < classTop && level >= player->GetClassRealLevel(MW_CLASS_SLOT_PRIMARY) &&
        EverQuest->IsPlayerReportingLevelCap(player) == true)
        classTop = level;
    if (level < classTop)
        return false;
    if (topLevel != nullptr)
        *topLevel = classTop;
    return true;
}

uint32 EverQuestAAMod::GetAAPointPrice(Player* player, uint8 slot)
{
    uint8 top = 0;
    if (IsClassAtAATop(player, slot, &top) == false || top < 2)
        return 0;
    uint32 lastLevelExperience = sObjectMgr->GetXPForLevel(uint8(top - 1));
    if (lastLevelExperience == 0)
        return 0;
    double price = double(lastLevelExperience) * double(EverQuest->ConfigAAExperiencePerPointRate);
    if (price >= double(0xFFFFFFFFu))
        return 0xFFFFFFFFu;
    return std::max<uint32>(1, uint32(price));
}

// The Primary: every guard of Player::GiveXP (the park paths never call it, so they are carried here; the seam has passed them already), plus
// 13.H2 and the game identity form.  The Secondary (its pool, a command): the guards of Player::GiveClassXP, the clamp (D1868), 13.H2 and the form
bool EverQuestAAMod::CanEarnAAExperienceNow(Player* player, uint8 slot, Unit* victim, std::string* whyNot)
{
    auto refuse = [whyNot](char const* text) { if (whyNot != nullptr) *whyNot = text; return false; };
    if (player == nullptr || player->GetSession() == nullptr)
        return refuse("no session");
    if (slot == MW_CLASS_SLOT_PRIMARY)
    {
        if (player->IsAlive() == false && player->GetBattlegroundId() == 0)
            return refuse("dead");
        if (victim != nullptr && victim->IsCreature() == true && victim->ToCreature()->hasLootRecipient() == false)
            return refuse("the kill has no loot recipient");
        if (player->IsLevelStockProgress() == false)
            return refuse("the Primary's progress is its own world's");
    }
    if (player->HasPlayerFlag(PLAYER_FLAGS_NO_XP_GAIN) == true || player->HasPlayerFlag(PLAYER_FLAGS_NO_PLAY_TIME) == true)
        return refuse("experience is turned off for the character");
    if (player->IsWorldLevelClamped() == true)
        return refuse("the world level clamp holds the level");
    if (player->DoesClassSetFitHere() == false)
        return refuse("the class set does not fit this place");
    if (EverQuest->GetMentorshipRoleForPlayerGUID(player->GetGUID()) != EQ_MENTORSHIP_ROLE_NONE)
        return refuse("in a mentorship");
    if (EverQuest->IsInGameIdentityForm(player) == true)
        return refuse("in another world's form");
    return true;
}

bool EverQuestAAMod::WillCreditAA(Player* player, uint8 slot, Unit* victim, std::string* whyNot, bool announceCap)
{
    auto refuse = [whyNot](std::string const& text) { if (whyNot != nullptr) *whyNot = text; return false; };
    if (Active == false || player == nullptr)
        return refuse("AA is off");
    if (slot != MW_CLASS_SLOT_PRIMARY && slot != MW_CLASS_SLOT_SECONDARY && slot != MW_CLASS_SLOT_BONUS)
        return refuse("not a class slot");
    EverQuestAAPlayerState* state = player->CustomData.Get<EverQuestAAPlayerState>(EQ_PLAYER_CUSTOMDATA_AA);
    if (state == nullptr || state->Loaded == false)
        return refuse("the AA state is not loaded");
    uint8 eqClass = GetSlotEQClass(player, slot);
    if (eqClass == 0)
        return refuse("no EverQuest class in that slot");
    if (Catalog.HasTrees(eqClass) == false)
        return refuse("the class has no trees");
    if (player->IsClassLent(slot) == true)
        return refuse("the class is lent");
    if (IsClassAtAATop(player, slot) == false)
        return refuse("not at its top level");
    std::string guard;
    if (CanEarnAAExperienceNow(player, slot, victim, &guard) == false)
        return refuse(guard);
    if (GetAAPointPrice(player, slot) == 0)
        return refuse("the experience table has no row for its last level");
    if (EverQuest->ConfigAAMaxUnspentPoints > 0)
    {
        auto classIt = state->Classes.find(GetAccountKey(slot, eqClass));     // T1532
        if (classIt != state->Classes.end() && classIt->second.GetUnspentPoints() >= int64(EverQuest->ConfigAAMaxUnspentPoints))
        {
            if (announceCap == true && state->CapLineShown == false && CanSendPlayerLine(player) == true)
            {
                state->CapLineShown = true;
                ChatHandler(player->GetSession()).SendSysMessage(EQ_AA_TEXT_CAP);
            }
            return refuse("the unspent cap is reached");
        }
    }
    return true;
}

uint32 EverQuestAAMod::CreditAAExperience(Player* player, uint8 slot, uint32 amount, char const* why)
{
    if (Active == false || player == nullptr || amount == 0)
        return 0;
    uint8 eqClass = GetSlotEQClass(player, slot);
    uint32 price = GetAAPointPrice(player, slot);
    if (eqClass == 0 || price == 0)
        return 0;
    EverQuestAAPlayerState* state = GetPlayerState(player);
    auto classIt = state->Classes.find(GetAccountKey(slot, eqClass));     // T1532
    if (classIt == state->Classes.end())
    {
        // A class seated since the last sync (the sync points run first; this is the safety net): its row is made first
        SyncAALevelPoints(player, why);
        classIt = state->Classes.find(GetAccountKey(slot, eqClass));
        if (classIt == state->Classes.end())
            return 0;
    }

    EverQuestAAClassState& classState = classIt->second;
    uint64 total = uint64(classState.AAXP) + uint64(amount);
    uint64 paid = total / price;
    // L1: one large credit (a full pool, a big quest) never pays past the unspent cap; what it would have paid stays in aa_xp
    if (EverQuest->ConfigAAMaxUnspentPoints > 0)
    {
        int64 room = int64(EverQuest->ConfigAAMaxUnspentPoints) - classState.GetUnspentPoints();
        paid = std::min<uint64>(paid, uint64(std::max<int64>(room, 0)));
    }
    classState.AAXP = uint32(std::min<uint64>(total - paid * uint64(price), 0xFFFFFFFFu));
    classState.AAPoints = uint32(std::min<uint64>(uint64(classState.AAPoints) + paid, 0xFFFFFFFFu));
    classState.Dirty = true;
    classState.ChangedThisSession = true;
    player->MarkProgressionSummaryDirty();
    MarkAAStateChanged(player, paid == 0);  // C5: a whole point at once, aa_xp alone at most every 5 s
    if (paid > 0)
    {
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): {} experience ({}) paid {} AA points ({} in all, aa_xp {} of {})", player->GetName(),
            player->GetGUID().GetCounter(), GetEQClassStringFromID(eqClass), classState.ClassKey, amount, why, uint32(paid), classState.AAPoints, classState.AAXP, price);
        SendPointLine(player, uint32(paid), classState.GetUnspentPoints());
    }
    return uint32(paid);
}

// M1: the state row of the class in that slot goes into the caller's transaction (the Secondary's pool writes its own row in the same one), so a
// crash can never keep the pool's zero without the AA credit
void EverQuestAAMod::AppendSlotClassStateWrite(Player* player, uint8 slot, CharacterDatabaseTransaction trans)
{
    if (Active == false || player == nullptr)
        return;
    uint8 eqClass = GetSlotEQClass(player, slot);
    EverQuestAAPlayerState* state = player->CustomData.Get<EverQuestAAPlayerState>(EQ_PLAYER_CUSTOMDATA_AA);
    if (eqClass == 0 || state == nullptr || state->Loaded == false)
        return;
    auto classIt = state->Classes.find(GetAccountKey(slot, eqClass));     // T1532
    if (classIt == state->Classes.end())
        return;
    AppendClassStateUpsert(trans, player->GetGUID().GetCounter(), classIt->second);
    classIt->second.Dirty = false;   // The whole row goes, aa_xp included
}

// M2 (Integrator T799): a park credit is the amount Player::GiveXP never sees, so the other modules' experience hooks (expratetuner, altexpboost,
// dungeon-scale, ...) are run on it here, as they run on every other AA source.  mod-everquest's own hook stays out.  T1368: also for the
// Secondary's and the Bonus's shares of a kill at the park, so this one does not ask whether AA is on
uint32 EverQuestAAMod::ApplyOtherModuleXPHooks(Player* player, uint32 amount, Unit* victim)
{
    if (player == nullptr || amount == 0 || RefiringOtherModuleXPHooks == true)
        return amount;
    RefiringOtherModuleXPHooks = true;
    sScriptMgr->OnPlayerGiveXP(player, amount, victim, PlayerXPSource::XPSOURCE_KILL);
    RefiringOtherModuleXPHooks = false;
    return amount;
}

bool EverQuestAAMod::IsRefiringOtherModuleXPHooks()
{
    return RefiringOtherModuleXPHooks;
}

void EverQuestAAMod::MarkChangedStatesDirty(Player* player)
{
    if (Active == false || player == nullptr)
        return;
    EverQuestAAPlayerState* state = player->CustomData.Get<EverQuestAAPlayerState>(EQ_PLAYER_CUSTOMDATA_AA);
    if (state == nullptr || state->Loaded == false)
        return;
    for (auto& classPair : state->Classes)
        if (classPair.second.ChangedThisSession == true)
            classPair.second.Dirty = true;
}

// .eqaa grant <eqclass> <points>: into gm_points (negative takes away), written at once
void EverQuestAAMod::GMGrantPoints(Player* player, uint8 number, int32 points, std::vector<std::string>& lines)
{
    if (Active == false)
    {
        lines.push_back("EverQuest AA is off: " + OffReason);
        return;
    }
    SyncAALevelPoints(player, ".eqaa grant");
    EverQuestAAPlayerState* state = GetPlayerState(player);
    uint8 eqClass = 0;
    auto classIt = state->Classes.find(GetAccountKeyForGMNumber(player, number, eqClass));     // T1532
    if (classIt == state->Classes.end())
    {
        lines.push_back(fmt::format("{} has no AA row for EverQuest class {} (no record or seat of that class, or the class has no trees)", player->GetName(), uint32(number)));
        return;
    }
    EverQuestAAClassState& classState = classIt->second;
    // L3: gm_points stays an int32, and a take never drives unspent below 0 (ranks already bought keep their points)
    int64 lowest = std::min<int64>(int64(classState.GMPoints), int64(classState.GMPoints) - classState.GetUnspentPoints());
    lowest = std::max<int64>(lowest, int64(std::numeric_limits<int32>::min()));
    int64 wanted = int64(classState.GMPoints) + int64(points);
    int64 applied = std::clamp<int64>(wanted, lowest, int64(std::numeric_limits<int32>::max()));
    classState.GMPoints = int32(applied);
    WriteClassStateNow(player, classState);
    player->MarkProgressionSummaryDirty();
    MarkAAStateChanged(player);     // C5
    LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA: player {} ({}) {} ({}): .eqaa grant {}: gm_points now {}{}", player->GetName(), player->GetGUID().GetCounter(),
        GetEQClassStringFromID(eqClass), uint32(eqClass), points, classState.GMPoints, applied != wanted ? " (held at its limit)" : "");
    lines.push_back(fmt::format("{} {}: gm_points {} (unspent {}){}", player->GetName(), GetEQClassStringFromID(eqClass), classState.GMPoints, classState.GetUnspentPoints(),
        applied != wanted ? fmt::format("; the grant was held to {} so unspent stays at 0 or more and gm_points fits", applied - wanted + int64(points)) : std::string()));
}

// .eqaa xp <eqclass> <amount>: the amount as a gain at the top would be credited (the class must be seated as the Primary or the Secondary)
void EverQuestAAMod::GMCreditExperience(Player* player, uint8 eqClass, uint32 amount, std::vector<std::string>& lines)
{
    if (eqClass < 1 || eqClass > EQ_AA_HIGHEST_EQCLASS)
    {
        lines.push_back(fmt::format("{} is not an EverQuest class id (1-{})", uint32(eqClass), uint32(EQ_AA_HIGHEST_EQCLASS)));
        return;
    }
    uint8 slot = MAX_MW_CLASS_SLOTS;
    for (uint8 candidate = MW_CLASS_SLOT_PRIMARY; candidate < MAX_MW_CLASS_SLOTS; ++candidate)
        if (GetSlotEQClass(player, candidate) == eqClass)
            slot = candidate;
    if (slot == MAX_MW_CLASS_SLOTS)
    {
        lines.push_back(fmt::format("{} has no seated EverQuest class {}", player->GetName(), uint32(eqClass)));
        return;
    }
    std::string whyNot;
    if (WillCreditAA(player, slot, nullptr, &whyNot, false) == false)   // L7: the reason goes to the GM; the player's once-a-login cap line is kept
    {
        lines.push_back(fmt::format("{} {}: no AA experience credited: {}", player->GetName(), GetEQClassStringFromID(eqClass), whyNot));
        return;
    }
    uint32 paid = CreditAAExperience(player, slot, amount, ".eqaa xp");
    // L2: find, never operator[] (which would insert a blank state that later code would sync and write)
    EverQuestAAPlayerState* state = GetPlayerState(player);
    auto classIt = state->Classes.find(GetAccountKey(slot, eqClass));
    if (classIt == state->Classes.end())
    {
        lines.push_back(fmt::format("{} {}: no AA row, nothing credited", player->GetName(), GetEQClassStringFromID(eqClass)));
        return;
    }
    EverQuestAAClassState const& classState = classIt->second;
    lines.push_back(fmt::format("{} {}: {} experience credited, {} points paid; aa_points {}, aa_xp {} of {}", player->GetName(), GetEQClassStringFromID(eqClass), amount,
        paid, classState.AAPoints, classState.AAXP, GetAAPointPrice(player, slot)));
}
