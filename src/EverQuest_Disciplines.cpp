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

// Disciplines
// (Moved out of EverQuest.cpp by tools/split_everquest_cpp.py: the definitions are unchanged and in their old order.)

#include "Bag.h"
#include "Chat.h"
#include "GameEventMgr.h"
#include "GameGraveyard.h"
#include "InstanceSaveMgr.h"
#include "Group.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "CreatureData.h"
#include "DBCFileLoader.h"
#include "DBCfmt.h"
#include "DBCStores.h"
#include "Formulas.h"
#include "GameTime.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "LFGMgr.h"
#include "LootMgr.h"
#include "Mail.h"
#include "MWClasses.h"
#include "Pet.h"
#include "ScriptMgr.h"
#include "ObjectMgr.h"
#include "QueryHolder.h"
#include "ReputationMgr.h"
#include "Spell.h"
#include "SpellAuraDefines.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "Tokenize.h"
#include "Transaction.h"
#include "Map.h"
#include "MapMgr.h"
#include "MotionMaster.h"
#include "MovementGenerator.h"
#include "PathGenerator.h"
#include "EQPathBuilder.h"
#include "EQMount.h"
#include "EQZoneMap.h"
#include "GridTerrainData.h"
#include "CharacterCache.h"
#include "ObjectAccessor.h"
#include "Opcodes.h"
#include "WorldPacket.h"
#include "GossipDef.h"
#include "ScriptedGossip.h"
#include "TemporarySummon.h"
#include "CellImpl.h"
#include "Corpse.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "WorldSessionMgr.h"
#include "World.h"

#include "EverQuest.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

void EverQuestMod::LoadDisciplineData()
{
    DisciplinesBySpellID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT SpellID, ReuseInSeconds, IsTimed, EQClassID, UseLevel FROM mod_everquest_discipline;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestDiscipline& discipline = DisciplinesBySpellID[fields[0].Get<uint32>()];
            discipline.SpellID = fields[0].Get<uint32>();
            discipline.ReuseInSeconds = fields[1].Get<uint32>();
            discipline.IsTimed = fields[2].Get<uint8>() != 0;
            discipline.UseLevelsByEQClassID[fields[3].Get<uint8>()] = fields[4].Get<uint8>();
        } while (queryResult->NextRow());
    }
}

bool EverQuestMod::IsDisciplineSpell(uint32 spellID)
{
    return DisciplinesBySpellID.find(spellID) != DisciplinesBySpellID.end();
}

bool EverQuestMod::HandleDisciplineOnCheckCast(Player* player, Spell* spell, SpellCastResult& res)
{
    uint32 spellID = spell->GetSpellInfo()->Id;
    if (IsDisciplineSpell(spellID) == false)
        return false;
    if (ConfigSpellDisciplinesEnabled == false)
    {
        if (spell->IsMWDryCheck() == true) // CoH-Q3
            LogQuietSpellCheck(player, spellID, "disciplines are turned off on this server");
        else
            ChatHandler(player->GetSession()).PSendSysMessage("Disciplines are turned off on this server.");
        res = SPELL_FAILED_DONT_REPORT;
        return true;
    }
    for (auto const& disciplineEntry : DisciplinesBySpellID)
    {
        if (disciplineEntry.second.IsTimed == true && player->HasAura(disciplineEntry.first) == true)
        {
            if (spell->IsMWDryCheck() == true) // CoH-Q3
                LogQuietSpellCheck(player, spellID, "another timed discipline is still up");
            else
                ChatHandler(player->GetSession()).PSendSysMessage("You must wait before using this discipline.");
            res = SPELL_FAILED_DONT_REPORT;
            return true;
        }
    }
    return false;
}

// The classes the core leaves no parry chance, whatever their auras say
static bool CanPlayerParry(Player* player)
{
    switch (player->getClass())
    {
        case CLASS_PRIEST:
        case CLASS_MAGE:
        case CLASS_WARLOCK:
        case CLASS_DRUID:
            return false;
        default:
            return player->CanParry();
    }
}

void EverQuestMod::HandleDisciplineCast(Player* player, SpellInfo const* spellInfo)
{
    auto disciplineIter = DisciplinesBySpellID.find(spellInfo->Id);
    if (disciplineIter == DisciplinesBySpellID.end())
        return;
    EverQuestDiscipline const& discipline = disciplineIter->second;

    // Only one runs at a time, so one waiting for its strike makes way
    for (auto const& disciplineEntry : DisciplinesBySpellID)
    {
        if (disciplineEntry.first != spellInfo->Id)
            player->RemoveAurasDueToSpell(disciplineEntry.first);
    }

    // A character who can't parry gets the same cover as a dodge from the front, from a second class's discipline.  It lasts as the discipline does, and goes
    // with it if the discipline ends early (see RemoveDisciplineStandInsOnAuraRemove)
    if (spellInfo->HasAura(SPELL_AURA_MOD_PARRY_PERCENT) == true && CanPlayerParry(player) == false)
    {
        Aura* dodgeAura = player->AddAura(EQ_DISCIPLINE_NIMBLE_SPELL_ID, player);
        if (dodgeAura != nullptr)
        {
            // A timed EQ spell keeps its real duration in the EQ data, and anything else has its own
            int32 durationInMS = int32(GetSpellDataForSpellID(spellInfo->Id).AuraDurationMaxInMS);
            if (durationInMS == 0)
                durationInMS = spellInfo->GetMaxDuration();
            if (durationInMS != 0)
            {
                dodgeAura->SetMaxDuration(durationInMS);
                dodgeAura->SetDuration(durationInMS);
            }
        }
    }

    // The spell's own cooldown comes from its data, which is the discipline's full reuse, so the player's shortening comes off it
    uint32 reuseInSeconds = GetDisciplineReuseInSecondsForPlayer(player, spellInfo->Id);
    if (reuseInSeconds < discipline.ReuseInSeconds)
        player->ModifySpellCooldown(spellInfo->Id, -int32(discipline.ReuseInSeconds - reuseInSeconds) * int32(IN_MILLISECONDS));

    // A timed discipline holds every other one back while it runs (HandleDisciplineOnCheckCast), so their icons show that wait too
    if (discipline.IsTimed == true)
    {
        int32 durationInMS = int32(GetSpellDataForSpellID(spellInfo->Id).AuraDurationMaxInMS);
        if (durationInMS == 0)
            durationInMS = spellInfo->GetMaxDuration();
        if (durationInMS > 0)
            SendDisciplineCooldownsToClient(player, spellInfo->Id, uint32(durationInMS));
    }
}

// Shows each discipline the player knows, other than skipSpellID, on the client with its own cooldown, or with lockoutInMS if that's longer.  A lockout of 0 hands
// back just their own cooldowns, as when a running discipline ends early
void EverQuestMod::SendDisciplineCooldownsToClient(Player* player, uint32 skipSpellID, uint32 lockoutInMS)
{
    uint32 nowMS = (uint32)GameTime::GetGameTimeMS().count();
    for (auto const& disciplineEntry : DisciplinesBySpellID)
    {
        uint32 spellID = disciplineEntry.first;
        if (spellID == skipSpellID || player->HasSpell(spellID) == false)
            continue;
        uint32 ownRemainingInMS = 0;
        SpellCooldowns::const_iterator cooldownItr = player->GetSpellCooldownMap().find(spellID);
        if (cooldownItr != player->GetSpellCooldownMap().end() && cooldownItr->second.end > nowMS)
            ownRemainingInMS = cooldownItr->second.end - nowMS;
        if (lockoutInMS != 0 && lockoutInMS <= ownRemainingInMS)
            continue;
        if (lockoutInMS == 0)
            player->SendClearCooldown(spellID, player);
        uint32 shownInMS = std::max(lockoutInMS, ownRemainingInMS);
        if (shownInMS == 0)
            continue;
        WorldPacket cooldownPacket;
        player->BuildCooldownPacket(cooldownPacket, SPELL_COOLDOWN_FLAG_NONE, spellID, shownInMS);
        player->SendDirectMessage(&cooldownPacket);
    }
}

// The reuse of a discipline for this player, in seconds.  It's the cast's (HandleDisciplineCast) and the tooltip's (SendDisciplineReusesToPlayer), so the two can't differ
uint32 EverQuestMod::GetDisciplineReuseInSecondsForPlayer(Player* player, uint32 spellID)
{
    auto disciplineIter = DisciplinesBySpellID.find(spellID);
    if (player == nullptr || disciplineIter == DisciplinesBySpellID.end())
        return 0;
    EverQuestDiscipline const& discipline = disciplineIter->second;

    // Reuse shortens by 54 seconds for every level past the one the discipline comes at.  Each of the player's two classes that has the discipline
    // counts its own level past its own use level (stage 3b-1: the secondary class at its own level held to the Primary's,
    // GetEarnedLevelForPlayerEQClass), and the one that shortens it most is used
    // MW-DEV stage 5b (chunk 5b.2): the character's EQ classes with a WoW Primary's class map base (GetEQClassesForPlayer, for a permission)
    bool isLuclinServer = IsLuclinServer();
    bool hasUseLevel = false;
    int32 reduction = 0;
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, true))
    {
        uint8 eqClassID = eqClass.EQClassID;
        auto useLevelIter = discipline.UseLevelsByEQClassID.find(eqClassID);
        if (useLevelIter == discipline.UseLevelsByEQClassID.end() || useLevelIter->second == 0)
            continue;
        hasUseLevel = true;
        uint32 useLevel = useLevelIter->second;
        // The use levels are EQ's own, and on a Luclin server a player's level past EQ's cap of 60 there (WoW's go to 70) shortens nothing more, as TAKP's
        // Luclin characters stopped at 60
        uint32 level = GetEarnedLevelForPlayerEQClass(player, eqClassID);
        // MW-DEV stage 3b-2: under the core's world level clamp every class plays at most at the Primary's play level (the Secondary and the Bonus
        // follow it down), so the reuse is the one of the level played at.  The earned level itself stays: the class scrolls and autolearn read it
        if (player->IsWorldLevelClamped() == true)
            level = std::min<uint32>(level, player->GetClassEffectiveLevel(MW_CLASS_SLOT_PRIMARY));
        if ((discipline.ReuseInSeconds < EQ_DISCIPLINE_REUSE_LEVEL_CAP_BELOW_SECONDS || isLuclinServer == true) && level > EQ_DISCIPLINE_REUSE_LEVEL_CAP)
            level = EQ_DISCIPLINE_REUSE_LEVEL_CAP;
        reduction = std::max(reduction, int32(level > useLevel ? level - useLevel : 0) * EQ_DISCIPLINE_REUSE_SECONDS_PER_LEVEL);
    }
    if (hasUseLevel == false)
        return discipline.ReuseInSeconds;
    reduction = std::min(reduction, int32(discipline.ReuseInSeconds) - EQ_DISCIPLINE_MIN_REUSE_SECONDS);

    // TAKP never lets a reuse run past 72 minutes, so one longer than that in the data is cut back too
    if (isLuclinServer == true && int32(discipline.ReuseInSeconds) - std::max(reduction, 0) > EQ_DISCIPLINE_MAX_REUSE_SECONDS)
        reduction = int32(discipline.ReuseInSeconds) - EQ_DISCIPLINE_MAX_REUSE_SECONDS;
    return uint32(int32(discipline.ReuseInSeconds) - std::max(reduction, 0));
}

// The spell tooltip shows the cooldown from the spell's data, which is the full reuse, so the EQ_SpellTooltips addon is told each known discipline's reuse
// for this player and shows that instead.  A bare prefix first tells it to forget the old list.  It's sent when the addon asks (".eqdiscipline sync", on
// entering the world), and again whenever a level, a class or a learned discipline changes it
void EverQuestMod::SendDisciplineReusesToPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr || player->IsInWorld() == false)
        return;
    WorldPacket clearData;
    ChatHandler::BuildChatPacket(clearData, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, "EQDISCREUSE");
    player->GetSession()->SendPacket(&clearData);

    // In comma separated pieces that stay well under the client's addon message length
    std::string reuseList;
    auto sendReuseList = [player, &reuseList]()
    {
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, "EQDISCREUSE\t" + reuseList);
        player->GetSession()->SendPacket(&data);
        reuseList.clear();
    };
    for (auto const& disciplineEntry : DisciplinesBySpellID)
    {
        if (player->HasSpell(disciplineEntry.first) == false)
            continue;
        if (reuseList.empty() == false)
            reuseList += ",";
        reuseList += fmt::format("{}:{}", disciplineEntry.first, GetDisciplineReuseInSecondsForPlayer(player, disciplineEntry.first));
        if (reuseList.length() >= 200)
            sendReuseList();
    }
    if (reuseList.empty() == false)
        sendReuseList();
}

// Holyforge's crit chance against undead, in the hundredths of a percent the melee roll counts in.  No aura gives crit chance by creature type, so it's added here
int32 EverQuestMod::GetDisciplineMeleeCritChanceBonus(Unit const* attacker, Unit const* victim)
{
    if (attacker == nullptr || victim == nullptr || attacker->IsPlayer() == false)
        return 0;
    if (attacker->HasAura(EQ_DISCIPLINE_HOLYFORGE_SPELL_ID) == false || (victim->GetCreatureTypeMask() & (1 << (CREATURE_TYPE_UNDEAD - 1))) == 0)
        return 0;
    return EQ_DISCIPLINE_HOLYFORGE_UNDEAD_CRIT_PERCENT * 100;
}

void EverQuestMod::RemoveActiveDisciplines(Player* player)
{
    for (auto const& disciplineEntry : DisciplinesBySpellID)
        player->RemoveAurasDueToSpell(disciplineEntry.first);
}

// The dodge that stands in for a parry discipline ends with it, however the discipline ends.  The two only ever run together as the stand-in, since a discipline
// starting takes every other one off first
void EverQuestMod::RemoveDisciplineStandInsOnAuraRemove(Player* player, Aura const* aura, AuraRemoveMode mode)
{
    if (player == nullptr || aura == nullptr || DisciplinesBySpellID.empty() == true)
        return;
    uint32 spellID = aura->GetId();
    if (spellID == EQ_DISCIPLINE_NIMBLE_SPELL_ID || IsDisciplineSpell(spellID) == false)
        return;

    // A timed discipline that ends early (clicked off, dispelled, death) frees the others, so their icons go back to their own cooldowns.  One replaced by a new
    // discipline is left alone, as the new one sends its own wait
    if (mode == AURA_REMOVE_BY_CANCEL || mode == AURA_REMOVE_BY_ENEMY_SPELL || mode == AURA_REMOVE_BY_DEATH)
    {
        auto disciplineIter = DisciplinesBySpellID.find(spellID);
        if (disciplineIter != DisciplinesBySpellID.end() && disciplineIter->second.IsTimed == true)
            SendDisciplineCooldownsToClient(player, spellID, 0);
    }

    if (aura->GetSpellInfo()->HasAura(SPELL_AURA_MOD_PARRY_PERCENT) == false)
        return;
    if (player->HasAura(EQ_DISCIPLINE_NIMBLE_SPELL_ID) == true)
        player->RemoveAurasDueToSpell(EQ_DISCIPLINE_NIMBLE_SPELL_ID);
}
