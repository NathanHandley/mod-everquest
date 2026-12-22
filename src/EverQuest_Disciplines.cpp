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

    // One that waits for a Monk attack needs that attack: its button known, and a seated class with the skill (research 38 D3830, D3807).  The riposte
    // disciplines and Kinesthetics work without the Riposte or Double Attack spell
    for (EverQuestDisciplineSkill const& disciplineSkill : DisciplineSkills)
    {
        if (disciplineSkill.SpellID != spellID || IsEQMonkAttackSkill(disciplineSkill.EQSkill) == false)
            continue;
        auto buttonIter = CombatSkillButtonSpellIDsByEQSkill.find(disciplineSkill.EQSkill);
        uint32 buttonSpellID = buttonIter != CombatSkillButtonSpellIDsByEQSkill.end() ? buttonIter->second : 0;
        if (buttonSpellID != 0 && player->HasSpell(buttonSpellID) == true && GetEQSkillValue(player, disciplineSkill.EQSkill) > 0)
            continue;
        SpellInfo const* buttonSpellInfo = buttonSpellID != 0 ? sSpellMgr->GetSpellInfo(buttonSpellID) : nullptr;
        char const* skillName = buttonSpellInfo != nullptr ? buttonSpellInfo->SpellName[0] : "a skill this server does not have";
        if (spell->IsMWDryCheck() == true)
            LogQuietSpellCheck(player, spellID, "the attack this discipline waits for is not known or no seated class has it");
        else
            ChatHandler(player->GetSession()).SendSysMessage(fmt::format("You need {} to use this discipline.", skillName));
        // CUSTOM_ERROR with custom id 0 has no client text, so the chat line stays the only message, and unlike DONT_REPORT it leaves no lockout (EQ-GCD-refusal)
        res = SPELL_FAILED_CUSTOM_ERROR;
        return true;
    }
    return false;
}

// As the spells load: a discipline's Dummy effects that name an EverQuest skill in their misc value (the converter's gen_disciplines.py).  The first one's amount
// is the percent, a second one's the hit bonus.  A misc value of 0 names none (Holyforge's Dummy is its crippling blow chance)
void EverQuestMod::RegisterDisciplineSkillOnLoad(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr || IsDisciplineSpell(spellInfo->Id) == false)
        return;
    std::erase_if(DisciplineSkills, [spellInfo](EverQuestDisciplineSkill const& known) { return known.SpellID == spellInfo->Id; });
    EverQuestDisciplineSkill disciplineSkill;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        SpellEffectInfo const& effect = spellInfo->Effects[i];
        if (effect.Effect != SPELL_EFFECT_APPLY_AURA || effect.ApplyAuraName != SPELL_AURA_DUMMY || effect.MiscValue <= 0)
            continue;
        if (disciplineSkill.EQSkill == 0)
        {
            disciplineSkill.SpellID = spellInfo->Id;
            disciplineSkill.EQSkill = uint16(effect.MiscValue);
            disciplineSkill.Percent = effect.CalcValue();
        }
        else if (disciplineSkill.EQSkill == uint16(effect.MiscValue))
            disciplineSkill.HitPercent = effect.CalcValue();
    }
    if (disciplineSkill.EQSkill == 0)
        return;
    LOG_INFO("module.EverQuest", ">> Discipline {} acts on EverQuest skill {}: percent {}, hit {}", disciplineSkill.SpellID, disciplineSkill.EQSkill, disciplineSkill.Percent,
        disciplineSkill.HitPercent);
    DisciplineSkills.push_back(disciplineSkill);
}

// The discipline the player has on that acts on this skill, or null.  Asked on every swing at or by a player, so the few aura checks come first and the form last.
// Another game's form (Ragnarok Online, City of Heroes) has none of the character's EverQuest abilities, whatever auras are still on it
EverQuestDisciplineSkill const* EverQuestMod::GetActiveDisciplineSkill(Player* player, uint16 eqSkill)
{
    if (player == nullptr || eqSkill == 0)
        return nullptr;
    for (EverQuestDisciplineSkill const& disciplineSkill : DisciplineSkills)
    {
        if (disciplineSkill.EQSkill != eqSkill || player->HasAura(disciplineSkill.SpellID) == false)
            continue;
        return IsInGameIdentityForm(player) == false ? &disciplineSkill : nullptr;
    }
    return nullptr;
}

// A Monk attack's hit result under the discipline that waits for it (research 38 D3830, D3832).  Thunderkick's bonus comes off the miss chance: the core has
// rolled already, so a miss turns into a hit with chance bonus / miss chance, and is then still open to a Block Body or Riposte.  Silentfist's punch can't be
// missed, dodged, parried or blocked at all.  Returns true for that one, so nothing else avoids it.  A creature's ordinary block, which only takes its block
// value off the damage, is rolled with the damage in the core and stays
bool EverQuestMod::HandleDisciplineOnSpellHitResult(Spell* spell, Unit* target, SpellMissInfo& missCondition)
{
    if (spell == nullptr || target == nullptr || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false || spell->GetCaster() == target)
        return false;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    uint16 eqSkill = spellInfo != nullptr ? GetEQSkillForSpell(spellInfo->Id) : 0;
    if (IsEQMonkAttackSkill(eqSkill) == false)
        return false;
    Player* player = spell->GetCaster()->ToPlayer();
    EverQuestDisciplineSkill const* disciplineSkill = GetActiveDisciplineSkill(player, eqSkill);
    if (disciplineSkill == nullptr || disciplineSkill->HitPercent <= 0)
        return false;

    if (disciplineSkill->HitPercent >= EQ_DISCIPLINE_NEVER_AVOIDED_HIT_PERCENT)
    {
        if (missCondition != SPELL_MISS_NONE && missCondition != SPELL_MISS_MISS && missCondition != SPELL_MISS_DODGE && missCondition != SPELL_MISS_PARRY
            && missCondition != SPELL_MISS_BLOCK)
            return false;
        LOG_DEBUG("module.EverQuest", "EQDiscipline NeverAvoided player {} target {} discipline {} skill {} rolled {} -> 0", player->GetGUID().GetCounter(),
            target->GetGUID().GetCounter(), disciplineSkill->SpellID, eqSkill, uint32(missCondition));
        missCondition = SPELL_MISS_NONE;
        return true;
    }

    if (missCondition != SPELL_MISS_MISS)
        return false;
    // The miss chance the core rolled against (Unit::MeleeSpellHitResult)
    int32 skillDiff = int32(player->GetWeaponSkillValue(BASE_ATTACK, target)) - int32(target->GetMaxSkillValueForLevel(player));
    float missChance = player->MeleeSpellMissChance(target, BASE_ATTACK, skillDiff, spellInfo->Id);
    float hitChance = missChance > 0.0f ? std::min(100.0f, 100.0f * float(disciplineSkill->HitPercent) / missChance) : 100.0f;
    bool isHit = roll_chance_f(hitChance);
    LOG_DEBUG("module.EverQuest", "EQDiscipline HitBonus player {} target {} discipline {} skill {} miss chance {:.2f} bonus {} chance {:.2f} -> {}", player->GetGUID().GetCounter(),
        target->GetGUID().GetCounter(), disciplineSkill->SpellID, eqSkill, missChance, disciplineSkill->HitPercent, hitChance, isHit == true ? "hit" : "miss");
    if (isHit == true)
        missCondition = SPELL_MISS_NONE;
    return false;
}

// Is this spell the attack a never avoided discipline (Silentfist) the attacker has on waits for?
bool EverQuestMod::IsDisciplineAttackNeverAvoided(Unit* attacker, SpellInfo const* spellInfo)
{
    if (attacker == nullptr || spellInfo == nullptr || attacker->IsPlayer() == false)
        return false;
    uint16 eqSkill = GetEQSkillForSpell(spellInfo->Id);
    if (IsEQMonkAttackSkill(eqSkill) == false)
        return false;
    EverQuestDisciplineSkill const* disciplineSkill = GetActiveDisciplineSkill(attacker->ToPlayer(), eqSkill);
    return disciplineSkill != nullptr && disciplineSkill->HitPercent >= EQ_DISCIPLINE_NEVER_AVOIDED_HIT_PERCENT;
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

    // Only one runs at a time, so one waiting for its attack makes way
    for (auto const& disciplineEntry : DisciplinesBySpellID)
    {
        if (disciplineEntry.first != spellInfo->Id)
            player->RemoveAurasDueToSpell(disciplineEntry.first);
    }

    // A character who can't parry gets a parry discipline's (Weapon Shield's) cover as a dodge from the front, from a second class's discipline.  It lasts as the
    // discipline does, and goes with it if the discipline ends early (see RemoveDisciplineStandInsOnAuraRemove)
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
