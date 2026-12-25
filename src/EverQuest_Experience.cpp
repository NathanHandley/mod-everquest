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

// Experience and levels: level stretching, the level EverQuest rules use, kill experience, zone-wide group rewards, group rates, experience lost at death and regained, levels held after a death, the level cap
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
#include "MWExperience.h"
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
#include "EverQuest_AltAdvancement.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

// The converter's stretch (Tools\SoL\stretch_levels.py map_level): EQ 51 to 58 take two WOW levels each and EQ 59 to 66 share one between two, filling WOW 50 to 70
uint32 GetStretchedLevelForEQLevel(uint32 eqLevel)
{
    if (eqLevel <= 50)
        return eqLevel;
    if (eqLevel <= 58)
        return 50 + 2 * (eqLevel - 50);
    if (eqLevel <= 66)
        return 66 + (eqLevel - 58) / 2;
    return 70;
}

// map_level backwards.  A WOW level two EQ levels share goes to the lower one, and one between two doubled levels (51 sits between EQ 50's 50 and EQ 51's 52) to the one below
static uint32 GetEQLevelForStretchedLevel(uint32 wowLevel)
{
    if (wowLevel <= 50)
        return wowLevel;
    if (wowLevel < 66)
        return 50 + (wowLevel - 50) / 2;
    if (wowLevel < 70)
        return 58 + 2 * (wowLevel - 66);
    return 66;
}

// A Luclin creature keeps its EverQuest level for EverQuest's level rules, as its WOW level was stretched to fill out 60-70.  Anything else just goes by its level.
// This is for EQ's own thresholds: a gap between two units goes by their WOW levels
uint8 EverQuestMod::GetLevelForEQRules(Unit const* unit)
{
    Creature const* creature = unit->ToCreature();
    if (creature == nullptr)
        return unit->GetLevel();
    unordered_map<uint32, EverQuestCreature>::const_iterator creatureIterator = CreaturesByTemplateID.find(creature->GetEntry());
    if (creatureIterator == CreaturesByTemplateID.end() || creatureIterator->second.LevelEQ == 0)
        return unit->GetLevel();

    uint8 levelEQ = creatureIterator->second.LevelEQ;
    uint8 maxLevelEQ = std::max(creatureIterator->second.MaxLevelEQ, levelEQ);
    CreatureTemplate const* creatureTemplate = creature->GetCreatureTemplate();

    // A creature the stretch moved has exactly the range map_level_range gives its EQ range, and goes back through the same map.  The range's top is
    // pushed up to the next EQ level's first WOW level inside the doubled part, so that no WOW level goes missing
    uint32 stretchedMinLevel = GetStretchedLevelForEQLevel(levelEQ);
    uint32 stretchedMaxLevel = (maxLevelEQ >= 50 && maxLevelEQ < 58) ? GetStretchedLevelForEQLevel(maxLevelEQ + 1) - 1 : GetStretchedLevelForEQLevel(maxLevelEQ);
    if (maxLevelEQ > 50 && creatureTemplate->minlevel == stretchedMinLevel && creatureTemplate->maxlevel == stretchedMaxLevel)
        return uint8(std::clamp<uint32>(GetEQLevelForStretchedLevel(unit->GetLevel()), levelEQ, maxLevelEQ));

    // Anything else (the raid creatures, which the stretch lines up evenly along 70 to 73, and Luclin creatures it left alone) carries where it sits in its
    // level range over to the EverQuest range
    if (maxLevelEQ <= levelEQ || creatureTemplate->maxlevel <= creatureTemplate->minlevel || unit->GetLevel() <= creatureTemplate->minlevel)
        return levelEQ;
    if (unit->GetLevel() >= creatureTemplate->maxlevel)
        return maxLevelEQ;
    return uint8(levelEQ + ((uint32(unit->GetLevel()) - creatureTemplate->minlevel) * (maxLevelEQ - levelEQ)) / (creatureTemplate->maxlevel - creatureTemplate->minlevel));
}

bool EverQuestMod::IsZoneWideGroupRewardEnabledForMap(uint32 mapID)
{
    if (ConfigGroupZoneWideLootAndExperienceEnabled == false)
        return false;
    return IsMapIDAnEverQuestMap(mapID);
}

bool EverQuestMod::IsInZoneWideGroupRewardRange(Player* member, WorldObject* rewardSource)
{
    if (member == nullptr || rewardSource == nullptr)
        return false;
    return member->IsInMap(rewardSource);
}

static thread_local bool IsReadingRealLevelForExperienceGain = false;

class EverQuestRealExperienceLevelReadGuard
{
public:
    EverQuestRealExperienceLevelReadGuard() : PreviousValue(IsReadingRealLevelForExperienceGain) { IsReadingRealLevelForExperienceGain = true; }
    ~EverQuestRealExperienceLevelReadGuard() { IsReadingRealLevelForExperienceGain = PreviousValue; }
private:
    bool PreviousValue;
};

uint32 EverQuestMod::GetExperienceGainAtRealLevel(Player* player, Unit* victim, bool isBattleGround)
{
    EverQuestRealExperienceLevelReadGuard realLevelReadGuard;
    return Acore::XP::Gain(player, victim, isBattleGround);
}

bool EverQuestMod::CanPetGainExperienceFromOwner(Player* owner)
{
    if (owner == nullptr)
        return false;

    // Mirrors outs in Pet::GivePetXP.  24-P6 EQ-b: the hunter pet, focused or held, as the core's KillRewarder (GetHunterClassPet; key 0: GetPet())
    Pet* pet = owner->GetHunterClassPet();
    if (pet == nullptr || pet->getPetType() != HUNTER_PET || pet->IsAlive() == false)
        return false;
    uint8 maxPetLevel = min(static_cast<uint8>(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL)), owner->GetLevel());
    return pet->GetLevel() < maxPetLevel;
}

void EverQuestMod::GiveKillExperienceToPetOfPlayer(Player* owner, uint32 ownerExperience)
{
    if (ownerExperience == 0 || CanPetGainExperienceFromOwner(owner) == false)
        return;

    // A mentor or an apprentice takes no share of a kill, so their pet takes none either
    if (IsPlayerExcludedFromGroupExperienceShare(owner) == true)
        return;

    // Same split as the core: all of it alone, half of it in a group
    owner->GetHunterClassPet()->GivePetXP(owner->GetGroup() != nullptr ? ownerExperience / 2 : ownerExperience);
}

uint32 EverQuestMod::GetKillExperienceForLevelCappedPlayer(Player* player, Player* killer, Unit* victim, float shareRate)
{
    if (player == nullptr || killer == nullptr || victim == nullptr)
        return 0;

    bool isBattleGround = victim->IsPlayer() == true || (victim->GetCharmerOrOwnerGUID().IsPlayer() == true && victim->IsVehicle() == false);

    // Mirrors KillRewarder::_InitXP
    if (isBattleGround == false && killer->GetVehicle() != nullptr)
        return 0;

    Group* group = killer->GetGroup();
    EverQuestGroupKillLevels levels;
    Player* gainReferenceMember = player;
    if (group != nullptr)
    {
        // Mirrors the gray member rule in KillRewarder::_RewardXP
        BuildGroupKillLevels(killer, victim, levels);
        if (player->IsAlive() == false || levels.IntendedReferenceMember == nullptr || levels.IntendedReferenceLevel < GetGroupExperienceLevelForPlayer(player))
            return 0;
        gainReferenceMember = levels.IntendedReferenceMember;
    }

    uint32 experience = GetExperienceGainAtRealLevel(gainReferenceMember, victim, isBattleGround);
    if (experience > 0 && isBattleGround == false && victim->IsCreature() == true)
    {
        CreatureTemplate const* creatureTemplate = victim->ToCreature()->GetCreatureTemplate();
        if (creatureTemplate != nullptr && creatureTemplate->ModHealth <= 0.75f && creatureTemplate->ModHealth >= 0.0f)
            experience = static_cast<uint32>(experience * creatureTemplate->ModHealth);
    }
    if (experience == 0)
        return 0;

    // Mirrors KillRewarder::_RewardXP
    uint8 powerLevelingReferenceLevel = GetGroupExperienceLevelForPlayer(player);
    if (group != nullptr)
    {
        bool isFullExperience = victim->GetLevel() > Acore::XP::GetGrayLevel(levels.IntendedMaxLevel);
        if (isFullExperience == true)
            experience = static_cast<uint32>(experience * shareRate);
        else
            experience = static_cast<uint32>(experience * shareRate / 2) + 1;
        powerLevelingReferenceLevel = levels.MaxLevelIncludingTethered;
    }
    if (experience == 0)
        return 0;

    if (victim->IsCreature() == true)
    {
        uint8 highestAttackerLevel = victim->ToCreature()->GetHighestPlayerAttackerLevel();
        if (highestAttackerLevel > powerLevelingReferenceLevel && victim->GetLevel() <= Acore::XP::GetGrayLevel(highestAttackerLevel))
            experience = experience / 2 + 1;
    }

    return static_cast<uint32>(experience * player->GetTotalAuraMultiplier(SPELL_AURA_MOD_XP_PCT));
}

// T1368: set while PayKillExperienceAtLevelCap hands its own award to the core, so that OnPlayerCanEarnClassShare lets exactly that one through
static thread_local bool IsPayingClassShareOfKillAtLevelCap = false;

class EverQuestClassShareOfKillPayGuard
{
public:
    EverQuestClassShareOfKillPayGuard() : PreviousValue(IsPayingClassShareOfKillAtLevelCap) { IsPayingClassShareOfKillAtLevelCap = true; }
    ~EverQuestClassShareOfKillPayGuard() { IsPayingClassShareOfKillAtLevelCap = PreviousValue; }
private:
    bool PreviousValue;
};

// Whether a kill at the LevelCap park has a Secondary or a Bonus to pay.  The Bonus earns only from a kill the Primary takes itself (ruling T954),
// which at the park is any kill (T1371: the park is the Primary's top, whether or not the Primary has an EverQuest AA of its own to fill)
bool EverQuestMod::HasClassShareOfKillAtLevelCap(Player* player, bool primaryTakesKill)
{
    if (player == nullptr || player->GetClassSet().loaded == false || sMWExperience->AreSharesOn() == false)
        return false;
    return player->GetSecondaryClass().IsSet() == true || (primaryTakesKill == true && player->GetBonusClass().IsSet() == true);
}

bool EverQuestMod::IsClassShareOfKillPaidAtLevelCap(Player const* player)
{
    return IsPayingClassShareOfKillAtLevelCap == false && IsPlayerReportingLevelCap(player) == true;
}

// What a kill gives a character at the LevelCap park, by the real level (GetKillExperienceForLevelCappedPlayer, or the zone-wide share): the Primary's
// EverQuest AA, and (T1368) the award the Secondary and the Bonus take their shares of.  The core's rules for the shares (dead, no experience, the
// set's fit, the same game, the vetoes) run inside AwardBodyExperience.  Its return value is not used: nothing is added to the Primary's bar
void EverQuestMod::PayKillExperienceAtLevelCap(Player* player, uint32 experience, Unit* victim, bool creditAA, bool payShares, char const* why)
{
    if (player == nullptr || experience == 0)
        return;

    uint32 tunedExperience = EverQuestAA->ApplyOtherModuleXPHooks(player, experience, victim);
    if (creditAA == true)
        EverQuestAA->CreditAAExperience(player, MW_CLASS_SLOT_PRIMARY, tunedExperience, why);
    if (payShares == true && tunedExperience > 0)
    {
        EverQuestClassShareOfKillPayGuard payGuard;
        player->AwardBodyExperience({ uint8(MW_WORLD_AZEROTH), player->GetLevel(), uint64(tunedExperience), uint8(PlayerXPSource::XPSOURCE_KILL), victim, IsPrimaryAtTopForPlayer(player) });
    }
}

// Rebuilds the totals KillRewarder::_InitGroupData produces, over every group member in the zone rather than only those within the core's group reward distance
void EverQuestMod::BuildZoneWideKillReward(Group* group, Player* killer, Unit* victim, EverQuestZoneWideKillReward& outReward)
{
    if (group == nullptr || killer == nullptr || victim == nullptr)
        return;
    if (IsZoneWideGroupRewardEnabledForMap(victim->GetMapId()) == false)
        return;

    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (member == nullptr)
            continue;
        if (member != killer && IsInZoneWideGroupRewardRange(member, victim) == false)
            continue;

        uint8 memberLevel = GetGroupExperienceLevelForPlayer(member);

        // The power leveling guard applied when this reward is handed out measures against every member the core would have counted, so a tethered one still raises this even though it is invisible to everything else
        if (member->IsAlive() == true && outReward.MaxLevelIncludingTethered < memberLevel)
            outReward.MaxLevelIncludingTethered = memberLevel;

        // A mentor or an apprentice earns nothing from the kill, so counting them would only take experience away from the members that do
        if (IsPlayerExcludedFromGroupExperienceShare(member) == true)
            continue;

        if (member->IsAlive() == true)
        {
            outReward.AliveMemberCount++;
            outReward.AliveSumLevel += memberLevel;
            if (outReward.MaxLevel < memberLevel)
                outReward.MaxLevel = memberLevel;

            // Reward is based on highest one the victim is not gray too
            uint32 grayLevel = Acore::XP::GetGrayLevel(memberLevel);
            if (victim->GetLevel() > grayLevel && (outReward.MaxNotGrayMember == nullptr || outReward.MaxNotGrayMemberLevel < memberLevel))
            {
                outReward.MaxNotGrayMember = member;
                outReward.MaxNotGrayMemberLevel = memberLevel;
            }
        }
    }

    // Nobody alive in the zone means the core awarded nothing either, so there is nothing
    if (outReward.MaxLevel == 0 || outReward.AliveSumLevel == 0)
        return;

    // Control for max level
    outReward.IsFullXP = outReward.MaxNotGrayMember != nullptr && victim->GetLevel() > Acore::XP::GetGrayLevel(outReward.MaxLevel);

    // Base experience comes from the highest level member the victim is not gray to, matching KillRewarder::_InitXP
    if (outReward.MaxNotGrayMember != nullptr)
    {
        outReward.BaseExperience = GetExperienceGainAtRealLevel(outReward.MaxNotGrayMember, victim, false);
        if (outReward.BaseExperience > 0 && victim->IsCreature() == true)
        {
            CreatureTemplate const* creatureTemplate = victim->ToCreature()->GetCreatureTemplate();
            if (creatureTemplate != nullptr && creatureTemplate->ModHealth <= 0.75f && creatureTemplate->ModHealth >= 0.0f)
                outReward.BaseExperience = static_cast<uint32>(outReward.BaseExperience * creatureTemplate->ModHealth);
        }
    }
    bool isPvPKill = false;
    if (victim->IsPlayer() == true)
        isPvPKill = true;
    else if (victim->GetCharmerOrOwnerGUID().IsPlayer() == true)
        isPvPKill = victim->IsVehicle() == false;

    bool isRaidKill = false;
    if (isPvPKill == false && group->isRaidGroup() == true)
    {
        MapEntry const* mapEntry = sMapStore.LookupEntry(killer->GetMapId());
        isRaidKill = mapEntry != nullptr && mapEntry->IsRaid();
    }

    outReward.GroupRate = Acore::XP::xp_in_group_rate(outReward.AliveMemberCount, isRaidKill);
    outReward.IsValid = true;
}

float EverQuestMod::GetZoneWideGroupExperienceRate(Player* player, const EverQuestZoneWideKillReward& reward)
{
    if (reward.IsValid == false || reward.AliveSumLevel == 0)
        return 1.0f;
    return reward.GroupRate * static_cast<float>(GetGroupExperienceLevelForPlayer(player)) / static_cast<float>(reward.AliveSumLevel);
}

bool EverQuestMod::IsAlternateGroupExperienceFormulaActive(uint32 aliveMemberCount)
{
    if (ConfigAlternateGroupExperienceFormulaEnabled == false)
        return false;
    return aliveMemberCount >= 2 && aliveMemberCount <= 5;
}

// Mirrors KillRewarder::_InitGroupData
void EverQuestMod::BuildGroupKillLevels(Player* killer, Unit* victim, EverQuestGroupKillLevels& outLevels)
{
    if (killer == nullptr || victim == nullptr)
        return;
    Group* group = killer->GetGroup();
    if (group == nullptr)
        return;

    // A max member reports 255 (HandleLevelCapOnBeforeExperienceGain), and ScriptMgr::OnPlayerBeforeGetLevelForXPGain clamps that to MaxPlayerLevel
    // before the core uses it.  T1357: with 255 here a creature above gray at MaxPlayerLevel was rated as if a lower member had been the core's reference
    uint8 levelCoreSeesForMaxMember = static_cast<uint8>(std::min<uint32>(255, sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL)));

    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (member == nullptr)
            continue;
        if (member != killer && member->IsAtGroupRewardDistance(victim) == false)
            continue;
        if (member->IsAlive() == false)
            continue;

        uint8 realLevel = GetGroupExperienceLevelForPlayer(member);
        bool isCapped = IsPlayerReportingLevelCap(member);
        bool isTethered = IsPlayerExcludedFromGroupExperienceShare(member);
        uint8 reportedLevel = isCapped == true ? levelCoreSeesForMaxMember : realLevel;
        if (isCapped == true || isTethered == true)
            outLevels.AnythingDiffers = true;
        if (outLevels.MaxLevelIncludingTethered < realLevel)
            outLevels.MaxLevelIncludingTethered = realLevel;
        if (outLevels.CoreMaxLevel < reportedLevel)
            outLevels.CoreMaxLevel = reportedLevel;
        if (victim->GetLevel() > Acore::XP::GetGrayLevel(reportedLevel) && (outLevels.HaveCoreReference == false || outLevels.CoreReferenceLevel < reportedLevel))
        {
            outLevels.HaveCoreReference = true;
            outLevels.CoreReferenceLevel = reportedLevel;
        }
        if (isTethered == true)
            continue;
        if (outLevels.IntendedMaxLevel < realLevel)
            outLevels.IntendedMaxLevel = realLevel;
        if (victim->GetLevel() > Acore::XP::GetGrayLevel(realLevel) && (outLevels.IntendedReferenceMember == nullptr || outLevels.IntendedReferenceLevel < realLevel))
        {
            outLevels.IntendedReferenceMember = member;
            outLevels.IntendedReferenceLevel = realLevel;
        }
    }
}

float EverQuestMod::GetGroupExperienceCorrectionForKill(Player* killer, Unit* victim)
{
    if (killer == nullptr || victim == nullptr)
        return 1.0f;

    // Nothing can differ unless one of the two systems that distort the levels is in play at all
    if (MentorshipStateCount.load() == 0 && ConfigPlayerLevelCap == 0)
        return 1.0f;

    if (killer->GetGroup() == nullptr)
        return 1.0f;

    EverQuestGroupKillLevels levels;
    BuildGroupKillLevels(killer, victim, levels);
    if (levels.AnythingDiffers == false)
        return 1.0f;

    // The core is already handing out nothing, and a rate cannot bring that back
    if (levels.HaveCoreReference == false)
        return 1.0f;

    // Acore::XP::Gain is deliberately not used here.  Only the ratio of the two bases matters, and the creature multipliers Gain adds cancel out of it
    ContentLevels victimContentLevels = Acore::XP::GetContentLevelsForKill(victim);
    uint32 coreBaseExperience = Acore::XP::BaseGain(levels.CoreReferenceLevel, victim->GetLevel(), victimContentLevels);
    if (coreBaseExperience == 0)
        return 1.0f;

    // No member the victim is worth anything to once the tethered ones are set aside, so nobody should be earning from it
    bool haveIntendedReference = levels.IntendedReferenceMember != nullptr;
    uint32 intendedBaseExperience = haveIntendedReference == false ? 0 : Acore::XP::BaseGain(levels.IntendedReferenceLevel, victim->GetLevel(), victimContentLevels);
    float coreHalfFactor = (levels.CoreMaxLevel == levels.CoreReferenceLevel) ? 1.0f : 0.5f;
    float intendedHalfFactor = (haveIntendedReference == true && victim->GetLevel() > Acore::XP::GetGrayLevel(levels.IntendedMaxLevel)) ? 1.0f : 0.5f;

    return (static_cast<float>(intendedBaseExperience) * intendedHalfFactor) / (static_cast<float>(coreBaseExperience) * coreHalfFactor);
}

float EverQuestMod::GetRetailGroupExperienceRate(uint8 memberLevel, uint32 aliveMemberCount, uint32 aliveSumLevel, bool isRaid)
{
    if (aliveSumLevel == 0)
        return 1.0f;
    return Acore::XP::xp_in_group_rate(aliveMemberCount, isRaid) * static_cast<float>(memberLevel) / static_cast<float>(aliveSumLevel);
}

float EverQuestMod::GetAlternateGroupExperienceRate(uint8 memberLevel, uint32 aliveMemberCount, uint32 aliveSumLevel)
{
    if (aliveSumLevel == 0)
        return 1.0f;

    float bonusTotalRatePercent = static_cast<float>(aliveMemberCount - 1) * (ConfigAlternateGroupExperienceAddPercentPerAddedMember * 0.01f);
    float memberLevelShare = static_cast<float>(memberLevel) / static_cast<float>(aliveSumLevel);
    return memberLevelShare * (1.0f + bonusTotalRatePercent);
}

float EverQuestMod::GetGroupExperienceRateForMember(Player* member, const EverQuestZoneWideKillReward& reward)
{
    if (IsAlternateGroupExperienceFormulaActive(reward.AliveMemberCount) == true)
        return GetAlternateGroupExperienceRate(GetGroupExperienceLevelForPlayer(member), reward.AliveMemberCount, reward.AliveSumLevel);

    return GetZoneWideGroupExperienceRate(member, reward);
}

void EverQuestMod::ApplyEQOnkillReputationsForPlayer(Player* player, Unit* victim)
{
    if (player == nullptr || victim == nullptr || victim->IsPlayer() == true)
        return;
    Creature* victimCreature = victim->ToCreature();
    if (victimCreature == nullptr || victimCreature->IsReputationRewardDisabled() == true)
        return;

    const list<EverQuestCreatureOnkillReputation>& onkillReputations = GetOnkillReputationsForCreatureTemplate(victimCreature->GetCreatureTemplate()->Entry);
    for (const auto& onkillReputation : onkillReputations)
    {
        float repChange = player->CalculateReputationGain(REPUTATION_SOURCE_KILL, victim->GetLevel(), static_cast<float>(onkillReputation.KillRewardValue), onkillReputation.FactionID);

        FactionEntry const* factionEntry = sFactionStore.LookupEntry(onkillReputation.FactionID);
        if (factionEntry && repChange != 0)
            player->GetReputationMgr().ModifyReputation(factionEntry, repChange, false, static_cast<ReputationRank>(7));
    }
}

void EverQuestMod::GrantZoneWideGroupRewardsForKill(Player* killer, Unit* victim, const EverQuestZoneWideKillReward& reward)
{
    if (reward.IsValid == false)
        return;
    if (killer == nullptr || victim == nullptr)
        return;

    Group* group = killer->GetGroup();
    if (group == nullptr)
        return;

    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (member == nullptr || member == killer)
            continue;

        // Anything the core already paid out is left alone
        if (member->IsAtGroupRewardDistance(victim) == true)
            continue;
        // A mentor or an apprentice takes no share of a kill, so nothing is worked out for them here and their pet earns nothing from it either
        if (IsPlayerExcludedFromGroupExperienceShare(member) == true)
            continue;
        if (IsInZoneWideGroupRewardRange(member, victim) == false)
            continue;

        // The core rewards reputation off the back of the kill whether or not any experience came with it, and a dead member still earns it, so this runs ahead of the experience rules and outside of them
        member->RewardReputation(victim);
        ApplyEQOnkillReputationsForPlayer(member, victim);

        if (reward.BaseExperience == 0)
            continue;

        // Mirrors KillRewarder::_RewardXP: gray members earn nothing and a partly gray group is only worth half.  A max member is measured at their real level here, since their pet is still owed a share
        uint32 experience = 0;
        if (member->IsAlive() == true && reward.MaxNotGrayMemberLevel >= GetGroupExperienceLevelForPlayer(member))
        {
            float memberRate = GetGroupExperienceRateForMember(member, reward);
            if (reward.IsFullXP == true)
                experience = static_cast<uint32>(reward.BaseExperience * memberRate);
            else
                experience = static_cast<uint32>(reward.BaseExperience * memberRate / 2) + 1;
        }
        if (experience == 0)
            continue;

        // The core's power leveling guard, applied here too so distance is not a way around it
        if (victim->IsCreature() == true)
        {
            uint8 highestAttackerLevel = victim->ToCreature()->GetHighestPlayerAttackerLevel();
            if (highestAttackerLevel > reward.MaxLevelIncludingTethered && victim->GetLevel() <= Acore::XP::GetGrayLevel(highestAttackerLevel))
                experience = experience / 2 + 1;
        }

        experience = static_cast<uint32>(experience * member->GetTotalAuraMultiplier(SPELL_AURA_MOD_XP_PCT));

        // A max member's level bar takes none of it, but their hunter pet takes its share.  Research 34 (34-A3 C2, D1856 2): the member's EverQuest AA
        // takes the same amount (the core never reaches its seam for a parked member), and so do the Secondary's and the Bonus's shares (T1368)
        if (IsPlayerReportingLevelCap(member) == true)
        {
            bool creditAA = EverQuestAA->IsActive() == true && EverQuestAA->WillCreditAA(member, MW_CLASS_SLOT_PRIMARY, victim, nullptr, true) == true;
            bool payShares = HasClassShareOfKillAtLevelCap(member, IsPrimaryAtTopForPlayer(member));
            if (creditAA == true || payShares == true)
                PayKillExperienceAtLevelCap(member, experience, victim, creditAA, payShares, "a zone-wide kill at the level cap");   // M2: through the other modules' hooks; the pet keeps today's share
            GiveKillExperienceToPetOfPlayer(member, experience);
            continue;
        }

        sScriptMgr->OnPlayerGiveXP(member, experience, victim, PlayerXPSource::XPSOURCE_KILL);
        member->GiveXP(experience, victim, reward.GroupRate);

        // 24-P6 EQ-b: the hunter pet, focused or held (key 0: GetPet())
        Pet* pet = member->GetHunterClassPet();
        if (pet != nullptr)
            pet->GivePetXP(experience / 2);
    }
}

void EverQuestMod::ApplyZoneWideGroupLootAccess(Loot* loot, Player* lootOwner, bool personal)
{
    if (loot == nullptr || lootOwner == nullptr || personal == true)
        return;
    if (IsZoneWideGroupRewardEnabledForMap(lootOwner->GetMapId()) == false)
        return;

    Group* group = lootOwner->GetGroup();
    if (group == nullptr)
        return;

    Map* map = lootOwner->GetMap();
    if (map == nullptr)
        return;
    Creature* lootSource = map->GetCreature(loot->sourceWorldObjectGUID);
    if (lootSource == nullptr)
        return;

    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (member == nullptr || member->GetSession() == nullptr)
            continue;

        // Creature::SetLootRecipient leaves these two off the list it builds for bosses, and converted content includes instanced maps where that list is already in play, so the same exclusion is kept here
        if (member->IsGameMaster() == true || member->IsSpectator() == true)
            continue;
        if (IsInZoneWideGroupRewardRange(member, lootSource) == false)
            continue;
        lootSource->AddAllowedLooter(member->GetGUID());
        if (member->IsAtLootRewardDistance(lootSource) == false)
            loot->FillNotNormalLootFor(member);
    }
}

void EverQuestMod::SplitNeverLootStackItems(Loot* loot)
{
    if (loot == nullptr)
        return;

    // Only walk the slots the loot template produced, since the split copies get appended past them
    size_t originalItemCount = loot->items.size();
    for (size_t i = 0; i < originalItemCount; ++i)
    {
        LootItem& lootItem = loot->items[i];
        if (lootItem.count <= 1)
            continue;
        if (IsNeverLootStackItem(lootItem.itemid) == false)
            continue;

        // Copy everything off the slot first, since AddItem can reallocate the vector the reference points into
        uint32 itemID = lootItem.itemid;
        uint32 stackCount = lootItem.count;
        uint8 groupID = lootItem.groupid;
        ConditionList conditions = lootItem.conditions;

        // Loot::AddItem does the slot bookkeeping (index, unlooted count) for each copy.  A local store item is used rather than the shared loot store's, so nothing another map thread reads is touched
        LootStoreItem singleCopyStoreItem(itemID, 0, 100.0f, false, LOOT_MODE_DEFAULT, groupID, 1, 1);
        singleCopyStoreItem.conditions = conditions;
        uint32 addedCopyCount = 0;
        while (addedCopyCount < stackCount - 1 && loot->items.size() < MAX_NR_LOOT_ITEMS)
        {
            loot->AddItem(singleCopyStoreItem);
            ++addedCopyCount;
        }

        // Once the loot window is full, whatever couldn't get its own slot stays stacked on the original rather than vanishing
        loot->items[i].count = uint8(stackCount - addedCopyCount);
    }
}

void EverQuestMod::ApplyZoneWideGroupMoneyShare(Player* looter, Loot* loot)
{
    if (looter == nullptr || loot == nullptr || loot->gold == 0)
        return;
    if (IsZoneWideGroupRewardEnabledForMap(looter->GetMapId()) == false)
        return;

    Group* group = looter->GetGroup();
    if (group == nullptr)
        return;

    // Only a killed creature's corpse splits its coin, so container, gameobject and pickpocket loot is left untouched
    if (loot->loot_type != LOOT_CORPSE || loot->containerGUID.IsEmpty() == false || loot->sourceGameObject != nullptr)
        return;
    Map* map = looter->GetMap();
    if (map == nullptr)
        return;
    Creature* lootSource = map->GetCreature(loot->sourceWorldObjectGUID);
    if (lootSource == nullptr || lootSource->IsAlive() == true)
        return;

    uint32 nearMemberCount = 0;
    uint32 totalMemberCount = 0;
    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (member == nullptr)
            continue;

        // The same test the core uses to build its near list
        if (looter->IsAtLootRewardDistance(member) == true)
            nearMemberCount++;
        else if (IsInZoneWideGroupRewardRange(member, lootSource) == true)
            totalMemberCount++;
    }
    if (totalMemberCount == 0 || nearMemberCount == 0)
        return;
    totalMemberCount += nearMemberCount;

    uint32 goldPerPlayer = loot->gold / totalMemberCount;
    if (goldPerPlayer == 0)
        return;

    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (member == nullptr)
            continue;
        if (looter->IsAtLootRewardDistance(member) == true)
            continue;
        if (IsInZoneWideGroupRewardRange(member, lootSource) == false)
            continue;

        uint32 finalGold = goldPerPlayer;
        if (member->HasPlayerFlag(PLAYER_FLAGS_NO_PLAY_TIME) == true)
            continue;
        if (member->HasPlayerFlag(PLAYER_FLAGS_PARTIAL_PLAY_TIME) == true)
        {
            finalGold /= 2;
            if (finalGold == 0)
                continue;
        }

        member->ModifyMoney(finalGold);
        member->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_LOOT_MONEY, finalGold);

        WorldPacket moneyPacket(SMSG_LOOT_MONEY_NOTIFY, 4 + 1);
        moneyPacket << uint32(finalGold);
        moneyPacket << uint8(0); // "Your share is..."
        member->SendDirectMessage(&moneyPacket);
    }

    // What is left is one share for each member the core is about to pay
    loot->gold = goldPerPlayer * nearMemberCount;
}

static uint64 GetCumulativeExperienceForLevelAndProgress(uint8 level, uint32 experienceIntoLevel)
{
    uint64 cumulativeExperience = experienceIntoLevel;
    for (uint8 curLevel = 1; curLevel < level; ++curLevel)
        cumulativeExperience += sObjectMgr->GetXPForLevel(curLevel);
    return cumulativeExperience;
}

void EverQuestMod::RecordDeathKillerKindForPlayer(Player* player, Unit* killer)
{
    bool killedByAnotherPlayer = false;
    if (killer != nullptr && killer != player)
    {
        Player* killerPlayer = killer->GetCharmerOrOwnerPlayerOrPlayerItself();
        if (killerPlayer != nullptr && killerPlayer != player)
            killedByAnotherPlayer = true;
    }

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    if (killedByAnotherPlayer == true)
        PlayersLastDeathWasNotPlayerKill.erase(player->GetGUID());
    else
        PlayersLastDeathWasNotPlayerKill.insert(player->GetGUID());
}

void EverQuestMod::ClearDeathKillerKindForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    PlayersLastDeathWasNotPlayerKill.erase(playerGUID);
}

bool EverQuestMod::WasLastDeathPlayerVersusPlayerForPlayer(Player* player)
{
    // A recorded self inflicted or creature death overrides the corpse flag, which the core sets for both
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (PlayersLastDeathWasNotPlayerKill.find(player->GetGUID()) != PlayersLastDeathWasNotPlayerKill.end())
            return false;
    }

    Corpse* corpse = player->GetCorpse();
    if (corpse == nullptr)
        return false;
    return corpse->GetType() == CORPSE_RESURRECTABLE_PVP;
}

void EverQuestMod::LowerPlayerLevelWithFullRefreshForPlayer(Player* player, uint8 newLevel)
{
    uint8 oldLevel = player->GetLevel();
    if (newLevel == 0 || newLevel >= oldLevel)
        return;

    // Has to be on record before the level moves, since both the talent rebuild below and the pet being pulled down read it
    RecordDeathTalentLevelsForPlayer(player, newLevel);

    PlayerLevelInfo levelInfo;
    sObjectMgr->GetPlayerLevelInfo(player->getRace(true), player->getClass(), newLevel, &levelInfo);

    PlayerClassLevelInfo classLevelInfo;
    sObjectMgr->GetPlayerClassLevelInfo(player->getClass(), newLevel, &classLevelInfo);

    player->SetUInt32Value(PLAYER_NEXT_LEVEL_XP, sObjectMgr->GetXPForLevel(newLevel));

    player->_ApplyAllLevelScaleItemMods(false);
    player->SetLevel(newLevel, true);
    SendDisciplineReusesToPlayer(player); // Discipline reuse goes by level, and the spell tooltips show it
    player->UpdateSkillsForLevel();

    for (uint8 statIndex = STAT_STRENGTH; statIndex < MAX_STATS; ++statIndex)
        player->SetCreateStat(Stats(statIndex), levelInfo.stats[statIndex]);

    player->SetCreateHealth(classLevelInfo.basehealth);
    player->SetCreateMana(player->GetClassBaseMana(newLevel)); // The active classes' base mana (0 while none of them uses mana)

    // Talent points are still counted from the level just recorded, so this holds nothing and only refreshes the client.  With EverQuest.ExpLossOnDeath.KeepTalentPoints off, a build carrying
    // more talent points than the lower level allows has its last points held by its pick order instead (the core's pass, MW-DEV stage 6 chunk 6.4b: nothing is reset, the points come back with the
    // level), which the core would do at the next login anyway, so it happens now while the message explaining the lost level is still on screen
    player->InitTalentForLevel();
    player->InitTaxiNodesForLevel();
    player->InitGlyphsForLevel();

    // Unit::SetMaxHealth and Unit::SetMaxPower pull current health and mana down with them, so no clamping is needed
    player->UpdateAllStats();

    if (sWorld->getBoolConfig(CONFIG_ALWAYS_MAXSKILL) == true)
        player->UpdateSkillsToMaxSkillsForLevel();

    player->_ApplyAllLevelScaleItemMods(true);

    // 24-P6 EQ-b: every class pet out, a held one too, as the core's GiveLevel (key 0: GetPet() only)
    for (Pet* pet : player->GetClassPetsOrPet())
        pet->SynchronizeLevelWithOwner();

    if (Guild* guild = player->GetGuild())
        guild->UpdateMemberData(player, GUILD_MEMBER_DATA_LEVEL, newLevel);
}

void EverQuestMod::ApplyExpLossForSpiritReleaseForPlayer(Player* player)
{
    if (ConfigExpLossOnDeathEnabled == false)
        return;

    // No exp loss when in a temp level (a mentorship, or the core's world level clamp: the level in force is not the real one, and a de-level from
    // it would lose the real level)
    if (IsPlayerMentorshipLevelAdjusted(player) == true || player->IsWorldLevelClamped() == true)
        return;

    // Do nothing if the level is below the minimum
    uint8 playerLevel = player->GetLevel();
    if (playerLevel < ConfigExpLossOnDeathMinLevel)
    {
        ClearDeathExpLossForPlayer(player);
        return;
    }

    // Also do nothing if this isn't a Norrath map and configured to skip
    if (player->GetMap()->GetId() < ConfigSystemMapDBCIDMin || player->GetMap()->GetId() > ConfigSystemMapDBCIDMax)
    {
        ClearDeathExpLossForPlayer(player);
        return;
    }

    // Falling to another player never costs experience, whether that was a duel or any other kind of player kill
    if (WasLastDeathPlayerVersusPlayerForPlayer(player) == true)
    {
        ClearDeathExpLossForPlayer(player);
        return;
    }

    // Where the character stood before any of this, so what the loss really came to can be measured against it
    uint64 cumulativeExperienceBeforeLoss = GetCumulativeExperienceForLevelAndProgress(playerLevel, player->GetUInt32Value(PLAYER_XP));

    // Determine the XP span of the current level
    uint32 levelXPSpan = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
    if (levelXPSpan == 0 && playerLevel > 1)
        levelXPSpan = sObjectMgr->GetXPForLevel(playerLevel - 1);

    // Calculate how much experience to lose
    int expToLose = (int)((float)levelXPSpan * (0.01 * ConfigExpLossOnDeathLossPercent));

    int curLevelEXP = player->GetUInt32Value(PLAYER_XP);
    int expLost = expToLose;

    if (playerLevel >= sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL))
    {
        uint8 newLevel = playerLevel - 1;
        uint32 belowLevelSpan = sObjectMgr->GetXPForLevel(newLevel);
        int newExperience = (belowLevelSpan > 1 ? (int)belowLevelSpan - 1 : 0) - expToLose;
        if (newExperience < 0)
            newExperience = 0;
        LowerPlayerLevelWithFullRefreshForPlayer(player, newLevel);
        player->SetUInt32Value(PLAYER_XP, (uint32)newExperience);
        ChatHandler(player->GetSession()).PSendSysMessage("You lost|cffFF0000 {} |rexperience for releasing your spirit, which dropped your level to |cffFF0000{}|r!", expToLose, newLevel);
    }
    else if (curLevelEXP > expToLose)
    {
        // Reduce experience within the current level
        player->SetUInt32Value(PLAYER_XP, curLevelEXP - expToLose);
        EverQuestAA->MarkAAStateChanged(player);    // T1536: a bar parked at the LevelCap is full no more, and no level change tells the client
        ChatHandler(player->GetSession()).PSendSysMessage("You lost|cffFF0000 {} |rexperience for releasing your spirit!", expToLose);
    }
    else
    {
        // Underflow, so drop level if above level 1
        if (playerLevel == 1)
        {
            player->SetUInt32Value(PLAYER_XP, 0);
            ChatHandler(player->GetSession()).PSendSysMessage("You lost what little experience you had for releasing your spirit!");
        }
        else
        {
            // The refresh resets PLAYER_NEXT_LEVEL_XP to the span of the level being dropped to, which is the span the leftover loss has to be taken out of
            LowerPlayerLevelWithFullRefreshForPlayer(player, playerLevel - 1);
            int newExperience = (int)player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP) - (expToLose - curLevelEXP);
            if (newExperience < 0)
                newExperience = 0;
            player->SetUInt32Value(PLAYER_XP, (uint32)newExperience);
            ChatHandler(player->GetSession()).PSendSysMessage("You lost|cffFF0000 {} |rexperience for releasing your spirit, which dropped your level to |cffFF0000{}|r!", expToLose, playerLevel - 1);
        }
    }

    // If set, give it back as rest exp
    uint32 restExperienceGranted = 0;
    if (ConfigExpLossOnDeathAddLostExpToRestExp == true)
    {
        float restBonusBeforeGrant = player->GetRestBonus();
        player->SetRestBonus(restBonusBeforeGrant + expLost);
        float restBonusGranted = player->GetRestBonus() - restBonusBeforeGrant;
        if (restBonusGranted > 0.0f)
            restExperienceGranted = (uint32)restBonusGranted;
    }

    uint64 cumulativeExperienceAfterLoss = GetCumulativeExperienceForLevelAndProgress(player->GetLevel(), player->GetUInt32Value(PLAYER_XP));
    if (cumulativeExperienceAfterLoss >= cumulativeExperienceBeforeLoss)
        return;
    uint32 actualExperienceLost = (uint32)(cumulativeExperienceBeforeLoss - cumulativeExperienceAfterLoss);

    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(player);

    // Only the most recent death is ever restorable
    controllerData.DeathExpLost = actualExperienceLost;
    controllerData.DeathExpRestGranted = restExperienceGranted;
    controllerData.DeathExpLostSecondaryClass = controllerData.CurrentSecondClass;
    SaveDeathExpLossForPlayer(player);
}

void EverQuestMod::RestoreDeathExpLossOnResurrectForPlayer(Player* player)
{
    if (ConfigExpLossOnDeathEnabled == false)
        return;

    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(player);
    if (controllerData.DeathExpLost == 0)
        return;
    if (controllerData.DeathExpLostSecondaryClass != controllerData.CurrentSecondClass)
    {
        ClearDeathExpLossForPlayer(player);
        return;
    }

    // Can't restore experience to someone in mentorship, nor under the core's world level clamp (the debt is kept for a resurrection outside it)
    if (IsPlayerMentorshipLevelAdjusted(player) == true || player->IsWorldLevelClamped() == true)
        return;

    uint32 owedExperience = controllerData.DeathExpLost;
    uint32 grantedRestExperience = controllerData.DeathExpRestGranted;
    ClearDeathExpLossForPlayer(player);

    if (ConfigExpLossOnDeathResurrectRestorePercent <= 0.0f)
        return;
    float restoreFraction = ConfigExpLossOnDeathResurrectRestorePercent * 0.01f;
    if (restoreFraction > 1.0f)
        restoreFraction = 1.0f;

    uint32 experienceToRestore = (uint32)((float)owedExperience * restoreFraction);
    if (experienceToRestore == 0)
        return;

    // The rest experience handed out at release was a stand-in for the loss, so the restored share of it comes back off
    uint32 restExperienceToRemove = (uint32)((float)grantedRestExperience * restoreFraction);
    if (restExperienceToRemove > 0)
    {
        float newRestBonus = player->GetRestBonus() - (float)restExperienceToRemove;
        player->SetRestBonus(newRestBonus < 0.0f ? 0.0f : newRestBonus);
    }

    // The core stops all experience at MaxPlayerLevel
    uint8 coreMaxLevel = (uint8)sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL);
    uint8 parkedCapLevel = 0;
    if (ConfigPlayerLevelCap > 1 && (ConfigPlayerLevelCap - 1) < (uint32)coreMaxLevel)
        parkedCapLevel = (uint8)(ConfigPlayerLevelCap - 1);

    uint8 startingLevel = player->GetLevel();
    uint8 newLevel = startingLevel;
    uint32 newExperience = player->GetUInt32Value(PLAYER_XP);
    uint32 remainingExperience = experienceToRestore;
    while (remainingExperience > 0 && newLevel < coreMaxLevel)
    {
        uint32 levelXPSpan = sObjectMgr->GetXPForLevel(newLevel);
        if (levelXPSpan == 0 || newExperience >= levelXPSpan)
            break;

        uint32 experienceToNextLevel = levelXPSpan - newExperience;
        if (remainingExperience < experienceToNextLevel)
        {
            newExperience += remainingExperience;
            remainingExperience = 0;
            break;
        }

        // Sitting on the mod's level cap, so the bar refills to one point short of leveling and the rest is dropped
        if (parkedCapLevel != 0 && newLevel >= parkedCapLevel)
        {
            newExperience = levelXPSpan - 1;
            remainingExperience = 0;
            break;
        }

        remainingExperience -= experienceToNextLevel;
        newExperience = 0;
        newLevel++;
    }

    // The core max level has no experience bar of its own
    if (newLevel >= coreMaxLevel)
        newExperience = 0;

    if (newLevel != startingLevel)
        player->GiveLevel(newLevel);
    player->SetUInt32Value(PLAYER_XP, newExperience);
    EverQuestAA->MarkAAStateChanged(player);    // T1536: the bar can be parked at the LevelCap again

    if (player->GetSession() == nullptr)
        return;
    if (newLevel != startingLevel)
        ChatHandler(player->GetSession()).PSendSysMessage("The resurrection restored|cff00FF00 {} |rexperience, returning you to level |cff00FF00{}|r!", experienceToRestore, newLevel);
    else
        ChatHandler(player->GetSession()).PSendSysMessage("The resurrection restored|cff00FF00 {} |rexperience!", experienceToRestore);
}

void EverQuestMod::ClearDeathExpLossForPlayer(Player* player)
{
    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(player);
    if (controllerData.DeathExpLost == 0 && controllerData.DeathExpRestGranted == 0 && controllerData.DeathExpLostSecondaryClass == 0)
        return;

    controllerData.DeathExpLost = 0;
    controllerData.DeathExpRestGranted = 0;
    controllerData.DeathExpLostSecondaryClass = 0;
    SaveDeathExpLossForPlayer(player);
}

void EverQuestMod::SaveDeathExpLossForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `deathExpLost`, `deathExpRestGranted`, `deathExpLostClass`) VALUES ({}, {}, {}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `deathExpLost` = {}, `deathExpRestGranted` = {}, `deathExpLostClass` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.DeathExpLost,
        controllerData.DeathExpRestGranted,
        controllerData.DeathExpLostSecondaryClass,
        controllerData.DeathExpLost,
        controllerData.DeathExpRestGranted,
        controllerData.DeathExpLostSecondaryClass);
}

uint8 EverQuestMod::LoadDeathTalentLevelForPlayerGUIDAndEQClass(uint32 playerGUIDCounter, uint8 eqClassID)
{
    QueryResult queryResult = CharacterDatabase.Query("SELECT `talentLevel` FROM `mod_everquest_character_death_talent_level` WHERE `guid` = {} AND `eqclass` = {}", playerGUIDCounter, uint32(eqClassID));
    if (!queryResult || queryResult->GetRowCount() == 0)
        return 0;
    return queryResult->Fetch()[0].Get<uint8>();
}

void EverQuestMod::LoadDeathPetTalentLevelsForPlayerGUID(uint32 playerGUIDCounter)
{
    // Every pet the character owns across all of its secondary class profiles (a parked profile's pets are held under eq_owner; a pet parked with its class by the core's class
    // switch has owner 0 and mw_owner the character, stage 4 chunk 4.5), since a parked profile's pets come back with it.
    // Only a pet that still exists is read.  The core hands out pet numbers from the highest one in character_pet at startup, so the number of an abandoned pet can be given to a
    // new one after a restart, and what the old pet was owed must never land on it.  Nothing is recorded for a pet before this has run for its owner, so the rows that are left over can go
    QueryResult queryResult = CharacterDatabase.Query("SELECT `talentLevels`.`petNumber`, `talentLevels`.`talentLevel` FROM `mod_everquest_pet_death_talent_level` `talentLevels` "
        "INNER JOIN `character_pet` `pets` ON `pets`.`id` = `talentLevels`.`petNumber` AND (`pets`.`owner` = {} OR `pets`.`eq_owner` = {} OR (`pets`.`owner` = 0 AND `pets`.`mw_owner` = {})) "
        "WHERE `talentLevels`.`owner` = {}",
        playerGUIDCounter, playerGUIDCounter, playerGUIDCounter, playerGUIDCounter);
    CharacterDatabase.Execute("DELETE `talentLevels` FROM `mod_everquest_pet_death_talent_level` `talentLevels` "
        "LEFT JOIN `character_pet` `pets` ON `pets`.`id` = `talentLevels`.`petNumber` AND (`pets`.`owner` = {} OR `pets`.`eq_owner` = {} OR (`pets`.`owner` = 0 AND `pets`.`mw_owner` = {})) "
        "WHERE `talentLevels`.`owner` = {} AND `pets`.`id` IS NULL",
        playerGUIDCounter, playerGUIDCounter, playerGUIDCounter, playerGUIDCounter);
    if (!queryResult || queryResult->GetRowCount() == 0)
        return;

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    do
    {
        Field* fields = queryResult->Fetch();
        DeathPetTalentLevelsByPetNumber[fields[0].Get<uint32>()] = fields[1].Get<uint8>();
    } while (queryResult->NextRow());
}

uint8 EverQuestMod::GetDeathPetTalentLevelForPetNumber(uint32 petNumber)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    unordered_map<uint32, uint8>::const_iterator talentLevelIterator = DeathPetTalentLevelsByPetNumber.find(petNumber);
    if (talentLevelIterator == DeathPetTalentLevelsByPetNumber.end())
        return 0;
    return talentLevelIterator->second;
}

void EverQuestMod::RecordDeathTalentLevelsForPlayer(Player* player, uint8 newLevel)
{
    if (ConfigExpLossOnDeathKeepTalentPoints == false)
        return;

    uint8 oldLevel = player->GetLevel();
    if (newLevel >= oldLevel)
        return;

    // Only ever raised here, so a second death before the first one was earned back keeps counting from the highest level that was held.  It is the
    // Primary's, held on its class record (stage 3b-1, TODO T29), which the character's save writes with the lower level; the pre-rewrite table
    // (mod_everquest_character_death_talent_level) is no longer written
    if (player->GetClassSet().loaded == true && oldLevel > player->GetClassTalentHoldLevel())
        player->SetClassTalentHoldLevel(oldLevel);

    // Pet::SynchronizeLevelWithOwner pulls a hunter pet down to its owner's level, either right away or whenever it is next called, and Pet::InitTalentForLevel then wipes its talents the same way.
    // The pet is normally not out at a spirit release, so the stable is where its level is found.  24-P6 EQ (row 17): every live class pet, a held one
    // too (with class pets off that is the one pet, as before), and the held pets' rows (ClassPets, always empty with class pets off)
    for (Pet* pet : player->GetClassPetsOrPet())
        if (pet->getPetType() == HUNTER_PET && pet->GetCharmInfo() != nullptr)
            RecordDeathPetTalentLevelForPlayer(player, pet->GetCharmInfo()->GetPetNumber(), pet->GetLevel(), newLevel);

    PetStable* petStable = player->GetPetStable();
    if (petStable == nullptr)
        return;
    if (petStable->CurrentPet.has_value() == true && petStable->CurrentPet->Type == HUNTER_PET)
        RecordDeathPetTalentLevelForPlayer(player, petStable->CurrentPet->PetNumber, petStable->CurrentPet->Level, newLevel);
    for (uint8 stableSlotIndex = 0; stableSlotIndex < MAX_PET_STABLES; ++stableSlotIndex)
    {
        if (petStable->StabledPets[stableSlotIndex].has_value() == true && petStable->StabledPets[stableSlotIndex]->Type == HUNTER_PET)
            RecordDeathPetTalentLevelForPlayer(player, petStable->StabledPets[stableSlotIndex]->PetNumber, petStable->StabledPets[stableSlotIndex]->Level, newLevel);
    }
    for (PetStable::PetInfo const& unslottedPetInfo : petStable->UnslottedPets)
    {
        if (unslottedPetInfo.Type == HUNTER_PET)
            RecordDeathPetTalentLevelForPlayer(player, unslottedPetInfo.PetNumber, unslottedPetInfo.Level, newLevel);
    }
    for (PetStable::PetInfo const& classPetInfo : petStable->ClassPets)
    {
        if (classPetInfo.Type == HUNTER_PET)
            RecordDeathPetTalentLevelForPlayer(player, classPetInfo.PetNumber, classPetInfo.Level, newLevel);
    }
}

void EverQuestMod::RecordDeathPetTalentLevelForPlayer(Player* player, uint32 petNumber, uint8 petLevel, uint8 newOwnerLevel)
{
    // A pet at or below the owner's new level is not pulled down by it, so it has nothing to hold on to
    if (petNumber == 0 || petLevel <= newOwnerLevel)
        return;

    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        uint8& heldTalentLevel = DeathPetTalentLevelsByPetNumber[petNumber];
        if (heldTalentLevel >= petLevel)
            return;
        heldTalentLevel = petLevel;
    }

    CharacterDatabase.Execute("REPLACE INTO `mod_everquest_pet_death_talent_level` (`petNumber`, `owner`, `talentLevel`) VALUES ({}, {}, {})",
        petNumber,
        player->GetGUID().GetCounter(),
        uint32(petLevel));
}

void EverQuestMod::ClearRegainedDeathTalentLevelForPlayer(Player* player)
{
    if (player == nullptr || player->GetClassSet().loaded == false)
        return;

    uint8 heldTalentLevel = player->GetClassTalentHoldLevel();
    if (heldTalentLevel == 0)
        return;

    // Measured against the level the character really owns, so a level borrowed through a mentorship never counts as having earned anything back.
    // The Primary's class record holds it (stage 3b-1), and the character's next save writes it cleared
    if (GetEarnedLevelForPlayer(player) < heldTalentLevel)
        return;

    player->SetClassTalentHoldLevel(0);
}

void EverQuestMod::ClearDeathPetTalentLevelForPetNumber(uint32 petNumber)
{
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (DeathPetTalentLevelsByPetNumber.erase(petNumber) == 0)
            return;
    }

    CharacterDatabase.Execute("DELETE FROM `mod_everquest_pet_death_talent_level` WHERE `petNumber` = {}", petNumber);
}

bool EverQuestMod::IsPlayerReportingLevelCap(Player const* player)
{
    if (player == nullptr || ConfigPlayerLevelCap == 0)
        return false;
    if (static_cast<uint32>(player->GetLevel()) + 1 < ConfigPlayerLevelCap)
        return false;

    uint32 nextLevelExperience = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
    if (nextLevelExperience == 0)
        return false;
    if (player->GetUInt32Value(PLAYER_XP) < nextLevelExperience - 1)
        return false;

    // A max character carrying an apprentice keeps reporting their real level
    if (GetMentorshipRoleForPlayerGUID(player->GetGUID()) == EQ_MENTORSHIP_ROLE_ANCHOR)
        return false;
    return true;
}

// T1370: EverQuest.Player.LevelCap for the Secondary.  The Primary's stop is on Player::GiveLevel and its bar; the Secondary's own level is a class record,
// which Player::GiveClassXP raises to MaxPlayerLevel.  Parked: a World of Warcraft or EverQuest Secondary on the level below the cap, its bar one
// point short of full, as the Primary's
bool EverQuestMod::IsSecondaryParkedAtLevelCap(Player const* player)
{
    if (player == nullptr || ConfigPlayerLevelCap == 0 || player->GetClassSet().loaded == false)
        return false;
    MWActiveClass const& secondary = player->GetSecondaryClass();
    if (secondary.IsSet() == false || sMWClassMgr->IsClassProgressOwnedByWorld(secondary.cls) == true)
        return false;
    MWClassRecordRow const* record = player->GetClassRecord(secondary.cls.world, secondary.key);
    if (record == nullptr || uint32(record->level) + 1 < ConfigPlayerLevelCap)
        return false;
    uint32 levelSpan = sObjectMgr->GetXPForLevel(record->level);
    return levelSpan != 0 && record->xp + 1 >= levelSpan;
}

// T1370: the share that would fill the Secondary's bar on the level below the cap (or one at a bar that is parked already).  The bar takes what it can
// up to one point short of full, and the rest is an EverQuest class's AA experience, as at the Primary's park; a World of Warcraft class drops it.  True:
// taken here, so the core must not pay it.  False: the core pays it as ever (no cap, a level below it, room in the bar).  Called once per award, from
// OnPlayerCanEarnClassShare, where the core's own guards have passed already; the amount is worked out as Player::AwardBodyExperience does it
bool EverQuestMod::TakeSecondaryShareAtLevelCap(Player* player, MWXPAward const& award)
{
    if (player == nullptr || ConfigPlayerLevelCap == 0 || player->GetClassSet().loaded == false)
        return false;
    MWActiveClass const secondary = player->GetSecondaryClass();   // a copy: GiveClassXP runs the class level seam
    if (secondary.IsSet() == false || sMWClassMgr->IsClassProgressOwnedByWorld(secondary.cls) == true ||
        MWExperience::IsSameGame(award.world, secondary.cls.world) == false)
        return false;
    MWClassRecordRow const* record = player->GetClassRecord(secondary.cls.world, secondary.key);
    if (record == nullptr || uint32(record->level) + 1 < ConfigPlayerLevelCap || record->level >= Player::GetClassMaxLevel(secondary.cls))
        return false;
    uint32 levelSpan = sObjectMgr->GetXPForLevel(record->level);
    if (levelSpan == 0)
        return false;

    MWXPConfig const config = sMWExperience->GetConfig();
    MWXPShareInput shareInput;
    shareInput.amount = double(award.amount);
    shareInput.sharePct = config.secondaryShare;
    shareInput.levelSpan = levelSpan;
    shareInput.maxLevelsPerAward = config.maxLevelsPerAward;
    uint32 share = uint32(std::min<uint64>(MWExperience::ComputeShare(shareInput).base, std::numeric_limits<uint32>::max()));
    uint32 room = record->xp + 1 < levelSpan ? levelSpan - 1 - record->xp : 0;
    if (share <= room)
        return false;

    if (room > 0)
        player->GiveClassXP(MW_CLASS_SLOT_SECONDARY, room, true);
    if (EverQuestAA->WillCreditAA(player, MW_CLASS_SLOT_SECONDARY, award.victim, nullptr, true) == true)
        EverQuestAA->CreditAAExperience(player, MW_CLASS_SLOT_SECONDARY, share - room, "the Secondary's share at the level cap");
    return true;
}

uint8 EverQuestMod::GetGroupExperienceLevelForPlayer(Player const* player)
{
    return player->GetLevel();
}

void EverQuestMod::HandleLevelCapOnBeforeExperienceGain(Player const* player, uint8& levelForExpGain)
{
    if (ConfigPlayerLevelCap == 0)
        return;

    // Only a number is being worked out
    if (IsReadingRealLevelForExperienceGain == true)
        return;

    // Track that this player is inside Player::GiveXP, so an experience-driven level up attempt can be told apart from a direct GiveLevel call (GM .levelup / .character level), which must stay uncapped
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        PlayersGainingExperience.insert(player->GetGUID());
    }

    // Once the bar is parked one point short of a capped level up, report max level so GiveXP discards the gain.  The core clamps the 255 to MaxPlayerLevel
    if (IsPlayerReportingLevelCap(player) == true)
        levelForExpGain = 255;
}

bool EverQuestMod::HandleLevelCapOnCanGiveLevel(Player* player, uint8 newLevel)
{
    if (ConfigPlayerLevelCap == 0)
        return true;
    if (static_cast<uint32>(newLevel) < ConfigPlayerLevelCap)
        return true;

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    if (PlayersGainingExperience.find(player->GetGUID()) == PlayersGainingExperience.end())
        return true;

    PlayersPendingLevelCapExperiencePark.insert(player->GetGUID());
    return false;
}

void EverQuestMod::ProcessLevelCapStateForPlayer(Player* player)
{
    if (ConfigPlayerLevelCap == 0)
        return;

    bool parkExperienceBar = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        PlayersGainingExperience.erase(player->GetGUID());
        parkExperienceBar = PlayersPendingLevelCapExperiencePark.erase(player->GetGUID()) > 0;
    }
    if (parkExperienceBar == false)
        return;

    if (static_cast<uint32>(player->GetLevel()) + 1 >= ConfigPlayerLevelCap)
    {
        uint32 nextLevelExp = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
        if (nextLevelExp > 0)
            player->SetUInt32Value(PLAYER_XP, nextLevelExp - 1);

        // T1536: once per fill (GiveXP stops before the level up while the bar reports the cap).  An anchor's bar never reports it, so it is parked at
        // every kill: nothing changed for the client then
        if (IsPlayerReportingLevelCap(player) == true)
            EverQuestAA->MarkAAStateChanged(player);
    }
}

float EverQuestMod::GetLevelProgressFromLevelAndExperience(uint8 level, uint32 experience)
{
    uint32 levelXPSpan = sObjectMgr->GetXPForLevel(level);
    if (levelXPSpan == 0)
        return static_cast<float>(level);

    float levelFraction = static_cast<float>(experience) / static_cast<float>(levelXPSpan);
    if (levelFraction < 0.0f)
        levelFraction = 0.0f;
    if (levelFraction > 1.0f)
        levelFraction = 1.0f;
    return static_cast<float>(level) + levelFraction;
}

uint32 EverQuestMod::GetExperienceSpanForLevelOrNearestBelow(uint8 level)
{
    uint32 levelXPSpan = sObjectMgr->GetXPForLevel(level);
    while (levelXPSpan == 0 && level > 1)
    {
        level--;
        levelXPSpan = sObjectMgr->GetXPForLevel(level);
    }
    return levelXPSpan;
}

uint8 EverQuestMod::GetLevelCapForExperienceAwards()
{
    uint8 coreMaxLevel = static_cast<uint8>(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL));
    if (ConfigPlayerLevelCap > 1 && (ConfigPlayerLevelCap - 1) < static_cast<uint32>(coreMaxLevel))
        return static_cast<uint8>(ConfigPlayerLevelCap - 1);
    return coreMaxLevel;
}

bool EverQuestMod::IsPlayerExperienceBarCapped(Player* player)
{
    if (player == nullptr)
        return false;

    if (player->GetLevel() >= static_cast<uint8>(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL)))
        return true;

    if (ConfigPlayerLevelCap != 0 && static_cast<uint32>(player->GetLevel()) + 1 >= ConfigPlayerLevelCap)
    {
        uint32 currentExperience = player->GetUInt32Value(PLAYER_XP);
        uint32 nextLevelExperience = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
        if (nextLevelExperience > 0 && currentExperience >= nextLevelExperience - 1)
            return true;
    }
    return false;
}
