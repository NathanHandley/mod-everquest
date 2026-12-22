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

// Achievements and the EverQuest Adventurer buff: when it is lost, the recorded levels, the account achievement (the restore is in EverQuest_AdventurerRestore.cpp)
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

void EverQuestMod::GrantLegacyAchievementIfEligible(Player* player)
{
    if (ConfigSystemLegacyAchievementID == 0 || ConfigSystemLegacyAchievementAccountCreatedBefore.empty() == true)
        return;
    if (player->HasAchieved(ConfigSystemLegacyAchievementID) == true)
        return;

    AchievementEntry const* achievementEntry = sAchievementStore.LookupEntry(ConfigSystemLegacyAchievementID);
    if (achievementEntry == nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::GrantLegacyAchievementIfEligible error, no achievement with ID {} exists", ConfigSystemLegacyAchievementID);
        return;
    }

    // Only grant to characters on accounts created before the configured date
    uint32 accountID = player->GetSession()->GetAccountId();
    QueryResult accountEligibleQueryResult = LoginDatabase.Query("SELECT 1 FROM account WHERE id = {} AND joindate < '{}'", accountID, ConfigSystemLegacyAchievementAccountCreatedBefore);
    if (!accountEligibleQueryResult)
        return;
    player->CompletedAchievement(achievementEntry);
}

// Every EverQuest map counts as classic content, so high level EverQuest creatures need to be moved up to the base experience that WOW pays at those levels
uint8 EverQuestMod::GetContentLevelsForEQCreatureKill(Unit const* victim, uint8 contentLevels)
{
    Creature const* creature = victim->ToCreature();
    if (creature == nullptr || HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
        return contentLevels;
    uint32 creatureLevel = victim->GetLevel();
    if (ConfigExperienceNorthrendBaseCreatureLevel > 0 && creatureLevel >= ConfigExperienceNorthrendBaseCreatureLevel)
        return CONTENT_71_80;
    if (ConfigExperienceBurningCrusadeBaseCreatureLevel > 0 && creatureLevel >= ConfigExperienceBurningCrusadeBaseCreatureLevel)
        return CONTENT_61_70;
    return contentLevels;
}

void EverQuestMod::GrantStartAchievementIfMissing(Player* player)
{
    uint8 raceID = player->getRace(true);
    uint8 classID = player->getClass();
    // Research 18 chunk 18.5 (review L5): a set made at creation goes by the EverQuest start actually found for it, never an EverQuest Primary's stand-in byte
    if (HasStartDataForPlayer(player, raceID) == false)
        return;
    uint32 startAchievementID = GetPlayerCreateInfoForPlayer(player).StartAchievementID;
    if (startAchievementID == 0 || player->HasAchieved(startAchievementID) == true)
        return;

    // The core refuses achievements in GM mode (with a chat message), so leave it for a later non-GM login
    if (player->IsGameMaster() == true)
        return;

    AchievementEntry const* achievementEntry = sAchievementStore.LookupEntry(startAchievementID);
    if (achievementEntry == nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::GrantStartAchievementIfMissing error, no achievement with ID {} exists for race {} class {}", startAchievementID, raceID, classID);
        return;
    }
    player->CompletedAchievement(achievementEntry);
}

void EverQuestMod::GrantCreatureGossipHelloAchievement(Player* player, Creature* creature)
{
    unordered_map<uint32, EverQuestCreature>::const_iterator creatureIterator = CreaturesByTemplateID.find(creature->GetEntry());
    if (creatureIterator == CreaturesByTemplateID.end())
        return;
    uint32 achievementID = creatureIterator->second.GossipHelloAchievementID;
    if (achievementID == 0 || player->HasAchieved(achievementID) == true)
        return;

    // The core refuses achievements in GM mode (with a chat message), so leave it for a later non-GM visit
    if (player->IsGameMaster() == true)
        return;

    AchievementEntry const* achievementEntry = sAchievementStore.LookupEntry(achievementID);
    if (achievementEntry == nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::GrantCreatureGossipHelloAchievement error, no achievement with ID {} exists for creature template {}", achievementID, creature->GetEntry());
        return;
    }
    player->CompletedAchievement(achievementEntry);
}

void EverQuestMod::ApplyAdventurerAuraStateOnLogin(Player* player)
{
    if (ConfigSystemAdventurerAuraSpellID == 0)
        return;

    bool hasAura = player->HasAura(ConfigSystemAdventurerAuraSpellID);
    if (IsPlayerDisqualifiedFromAdventurer(player) == true)
    {
        // Losing it is permanent, so clear the aura if it came back through some other path
        if (hasAura == true)
            player->RemoveAura(ConfigSystemAdventurerAuraSpellID);
        return;
    }

    // A game identity form (MergedWorlds' Ragnarok Online form, in the RO world) took it off with the character's buffs, and it means nothing
    // there, so it isn't put on (a login in the RO world came here after the form was entered); UpdateAdventurerAuraAfterGameIdentityForm puts
    // it back once the form is off.  The tracked setting is untouched, so nothing is lost by it
    if (IsInGameIdentityForm(player) == true)
        return;

    if (hasAura == false)
        player->CastSpell(player, ConfigSystemAdventurerAuraSpellID, true);
}

bool EverQuestMod::IsInGameIdentityForm(Player* player)
{
    // A game identity form (MergedWorlds' Ragnarok Online form) is another game's character, which puts this one's class away
    return sScriptMgr->OnPlayerCanUseClassAbilities(player) == false;
}

void EverQuestMod::UpdateAdventurerAuraAfterGameIdentityForm(Player* player)
{
    // Turning into a game identity form takes the character's buffs off, the adventurer aura with them, so it comes back once the form is off
    EverQuestPlayerGameFormState* state = player->CustomData.GetDefault<EverQuestPlayerGameFormState>(EQ_PLAYER_CUSTOMDATA_GAMEFORM);
    bool isInForm = IsInGameIdentityForm(player);
    if (state->WasInGameIdentityForm == true && isInForm == false)
        ApplyAdventurerAuraStateOnLogin(player);
    state->WasInGameIdentityForm = isInForm;
}

bool EverQuestMod::IsCreatureKillDisqualifyingForAdventurer(Player* player, Unit* victim)
{
    if (player == nullptr || victim == nullptr || victim->IsCreature() == false)
        return false;
    if (ConfigSystemCreatureTemplateIDMin == 0 || ConfigSystemCreatureTemplateIDMax == 0)
        return false;

    // Only a kill made outside of an EverQuest map can ever count against the player, and not one made in another game's identity form
    // (the Ragnarok Online form's kills are that game's)
    if (IsMapIDAnEverQuestMap(player->GetMapId()) == true || IsInGameIdentityForm(player) == true)
        return false;

    // Pets, guardians, totems, vehicles and other summons should be ignored since their parent is what matters
    if (victim->IsSummon() == true || victim->IsPet() == true || victim->IsGuardian() == true || victim->IsTotem() == true || victim->IsVehicle() == true)
        return false;
    if (victim->IsControlledByPlayer() == true)
        return false;
    if (victim->GetCharmerOrOwnerGUID().IsEmpty() == false)
        return false;

    uint32 victimEntry = victim->GetEntry();
    if (victimEntry >= ConfigSystemCreatureTemplateIDMin && victimEntry <= ConfigSystemCreatureTemplateIDMax)
        return false;
    return true;
}

bool EverQuestMod::DoesCreatureKillOfferExperienceForAdventurer(Player* player, Unit* victim)
{
    if (player == nullptr || victim == nullptr)
        return false;

    // Measured at the real level
    uint32 experience = GetExperienceGainAtRealLevel(player, victim, false);

    // Mirrors KillRewarder::_InitXP, where a low health modifier scales the experience down and can round it to nothing
    if (experience != 0 && victim->IsCreature() == true)
    {
        CreatureTemplate const* creatureTemplate = victim->ToCreature()->GetCreatureTemplate();
        if (creatureTemplate != nullptr && creatureTemplate->ModHealth <= 0.75f && creatureTemplate->ModHealth >= 0.0f)
            experience = static_cast<uint32>(experience * creatureTemplate->ModHealth);
    }
    return experience != 0;
}

static thread_local ObjectGuid AdventurerKillReputationWatchPlayerGUID;

void EverQuestMod::ArmAdventurerKillReputationWatch(Player* player)
{
    if (player == nullptr)
        return;
    AdventurerKillReputationWatchPlayerGUID = player->GetGUID();
}

void EverQuestMod::DisarmAdventurerKillReputationWatch()
{
    AdventurerKillReputationWatchPlayerGUID.Clear();
}

bool EverQuestMod::IsAdventurerKillReputationWatchArmedForPlayer(Player* player)
{
    if (player == nullptr || AdventurerKillReputationWatchPlayerGUID.IsEmpty() == true)
        return false;
    return AdventurerKillReputationWatchPlayerGUID == player->GetGUID();
}

bool EverQuestMod::IsQuestDisqualifyingForAdventurer(Player* player, uint32 questID)
{
    if (player == nullptr)
        return false;
    if (ConfigSystemQuestSQLIDMin == 0 || ConfigSystemQuestSQLIDMax == 0)
        return false;

    // Only a quest completed outside of an EverQuest map can ever count against the player, and not one done in another game's identity form
    if (IsMapIDAnEverQuestMap(player->GetMapId()) == true || IsInGameIdentityForm(player) == true)
        return false;
    if (questID >= ConfigSystemQuestSQLIDMin && questID <= ConfigSystemQuestSQLIDMax)
        return false;
    return true;
}

bool EverQuestMod::IsPlayerDisqualifiedFromAdventurer(Player* player)
{
    return GetOrLoadActivePlayerClassControllerData(player)->AdventurerDisqualified;
}

bool EverQuestMod::DisqualifyPlayerFromAdventurer(Player* player)
{
    if (ConfigSystemAdventurerAuraSpellID == 0)
        return false;

    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(player);
    if (controllerData.AdventurerDisqualified == true)
        return false;
    controllerData.AdventurerDisqualified = true;
    SaveAdventurerDisqualifiedForPlayer(player);

    // This is the one moment the buff is lost, so the levels are recorded here for `.eqadventurer restore` to put back
    SaveAdventurerLevelSnapshotForPlayer(player);

    if (player->HasAura(ConfigSystemAdventurerAuraSpellID) == true)
        player->RemoveAura(ConfigSystemAdventurerAuraSpellID);
    return true;
}

void EverQuestMod::SaveAdventurerDisqualifiedForPlayer(Player* player)
{
    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIt->second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `adventurerDisqualified`) VALUES ({}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `adventurerDisqualified` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.AdventurerDisqualified == true ? 1 : 0,
        controllerData.AdventurerDisqualified == true ? 1 : 0);
}

// Columns are explicit for EQ classes so resolve it here
static const char* const EQ_ADVENTURER_LOSS_LEVEL_COLUMNS[EQ_EQCLASS_HIGHEST_ID + 1] =
{
    "levelNone", "levelWarrior", "levelCleric", "levelPaladin", "levelRanger", "levelShadowKnight", "levelDruid", "levelMonk",
    "levelBard", "levelRogue", "levelShaman", "levelNecromancer", "levelWizard", "levelMagician", "levelEnchanter", "levelBeastlord"
};

void EverQuestMod::SaveAdventurerLevelSnapshotForPlayer(Player* player)
{
    if (player == nullptr)
        return;

    uint8 levelsByEQClass[EQ_EQCLASS_HIGHEST_ID + 1] = {};
    map<uint8, uint8> currentLevelsByEQClass = GetClassLevelsByClassForPlayer(player);
    for (auto const& levelPair : currentLevelsByEQClass)
    {
        if (levelPair.first > EQ_EQCLASS_HIGHEST_ID)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod SaveAdventurerLevelSnapshotForPlayer saw EQ class {} for player guid {}, which is past the highest known class {} and has no column to be stored in",
                uint32(levelPair.first), player->GetGUID().GetCounter(), uint32(EQ_EQCLASS_HIGHEST_ID));
            continue;
        }
        levelsByEQClass[levelPair.first] = levelPair.second;
    }

    CharacterDatabase.Execute("INSERT INTO `mod_everquest_character_adventurer_loss` "
        "(`guid`, `lossTimestamp`, `lossSecondaryClass`, `levelNone`, `levelWarrior`, `levelCleric`, `levelPaladin`, `levelRanger`, `levelShadowKnight`, `levelDruid`, `levelMonk`, `levelBard`, `levelRogue`, `levelShaman`, `levelNecromancer`, `levelWizard`, `levelMagician`, `levelEnchanter`, `levelBeastlord`) "
        "VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}) "
        "ON DUPLICATE KEY UPDATE `lossTimestamp` = VALUES(`lossTimestamp`), `lossSecondaryClass` = VALUES(`lossSecondaryClass`), "
        "`levelNone` = VALUES(`levelNone`), `levelWarrior` = VALUES(`levelWarrior`), `levelCleric` = VALUES(`levelCleric`), `levelPaladin` = VALUES(`levelPaladin`), "
        "`levelRanger` = VALUES(`levelRanger`), `levelShadowKnight` = VALUES(`levelShadowKnight`), `levelDruid` = VALUES(`levelDruid`), `levelMonk` = VALUES(`levelMonk`), "
        "`levelBard` = VALUES(`levelBard`), `levelRogue` = VALUES(`levelRogue`), `levelShaman` = VALUES(`levelShaman`), `levelNecromancer` = VALUES(`levelNecromancer`), "
        "`levelWizard` = VALUES(`levelWizard`), `levelMagician` = VALUES(`levelMagician`), `levelEnchanter` = VALUES(`levelEnchanter`), `levelBeastlord` = VALUES(`levelBeastlord`)",
        player->GetGUID().GetCounter(),
        uint32(GameTime::GetGameTime().count()),
        uint32(GetCurrentSecondEQClassForPlayer(player)),
        uint32(levelsByEQClass[EQ_EQCLASS_NONE]),
        uint32(levelsByEQClass[EQ_EQCLASS_WARRIOR]),
        uint32(levelsByEQClass[EQ_EQCLASS_CLERIC]),
        uint32(levelsByEQClass[EQ_EQCLASS_PALADIN]),
        uint32(levelsByEQClass[EQ_EQCLASS_RANGER]),
        uint32(levelsByEQClass[EQ_EQCLASS_SHADOWKNIGHT]),
        uint32(levelsByEQClass[EQ_EQCLASS_DRUID]),
        uint32(levelsByEQClass[EQ_EQCLASS_MONK]),
        uint32(levelsByEQClass[EQ_EQCLASS_BARD]),
        uint32(levelsByEQClass[EQ_EQCLASS_ROGUE]),
        uint32(levelsByEQClass[EQ_EQCLASS_SHAMAN]),
        uint32(levelsByEQClass[EQ_EQCLASS_NECROMANCER]),
        uint32(levelsByEQClass[EQ_EQCLASS_WIZARD]),
        uint32(levelsByEQClass[EQ_EQCLASS_MAGICIAN]),
        uint32(levelsByEQClass[EQ_EQCLASS_ENCHANTER]),
        uint32(levelsByEQClass[EQ_EQCLASS_BEASTLORD]));
}

bool EverQuestMod::TryGetAdventurerLevelSnapshotForPlayerGUID(uint32 playerGUIDCounter, EverQuestAdventurerLossSnapshot& snapshotOut)
{
    std::ostringstream columnList;
    for (uint8 eqClassID = EQ_EQCLASS_NONE; eqClassID <= EQ_EQCLASS_HIGHEST_ID; eqClassID++)
        columnList << ", `" << EQ_ADVENTURER_LOSS_LEVEL_COLUMNS[eqClassID] << "`";

    QueryResult queryResult = CharacterDatabase.Query("SELECT `lossTimestamp`, `lossSecondaryClass`{} FROM `mod_everquest_character_adventurer_loss` WHERE `guid` = {}", columnList.str(), playerGUIDCounter);
    if (!queryResult)
        return false;

    Field* fields = queryResult->Fetch();
    snapshotOut.Exists = true;
    snapshotOut.LossTimestamp = fields[0].Get<uint32>();
    snapshotOut.LossSecondaryClass = fields[1].Get<uint8>();
    for (uint8 eqClassID = EQ_EQCLASS_NONE; eqClassID <= EQ_EQCLASS_HIGHEST_ID; eqClassID++)
        snapshotOut.LevelsByEQClass[eqClassID] = fields[2 + eqClassID].Get<uint8>();
    return true;
}

void EverQuestMod::GrantAdventurerAchievementIfAccountEarned(Player* player)
{
    if (ConfigSystemAdventurerAchievementID == 0)
        return;
    if (player->HasAchieved(ConfigSystemAdventurerAchievementID) == true)
        return;

    AchievementEntry const* achievementEntry = sAchievementStore.LookupEntry(ConfigSystemAdventurerAchievementID);
    if (achievementEntry == nullptr)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::GrantAdventurerAchievementIfAccountEarned error, no achievement with ID {} exists", ConfigSystemAdventurerAchievementID);
        return;
    }

    // Only grant if a character on this account already earned it
    uint32 accountID = player->GetSession()->GetAccountId();
    QueryResult accountEarnedQueryResult = CharacterDatabase.Query("SELECT 1 FROM mod_everquest_account_settings WHERE accountid = {} AND earnedAdventurerAchievement = 1", accountID);
    if (!accountEarnedQueryResult)
        return;
    player->CompletedAchievement(achievementEntry);
}

void EverQuestMod::ProcessAdventurerStateOnLevelChange(Player* player)
{
    if (ConfigSystemAdventurerAchievementID == 0 || ConfigSystemAdventurerAuraSpellID == 0 || ConfigAchievementAdventurerLevel == 0)
        return;
    // A game identity form's level is that game's character's, not this one's
    if (player->GetLevel() < ConfigAchievementAdventurerLevel || IsInGameIdentityForm(player) == true)
        return;

    // The tracked setting decides this, not the aura, since the aura can be missing for reasons the player did not cause
    if (IsPlayerDisqualifiedFromAdventurer(player) == true)
        return;

    if (player->HasAchieved(ConfigSystemAdventurerAchievementID) == false)
    {
        AchievementEntry const* achievementEntry = sAchievementStore.LookupEntry(ConfigSystemAdventurerAchievementID);
        if (achievementEntry == nullptr)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::ProcessAdventurerStateOnLevelChange error, no achievement with ID {} exists", ConfigSystemAdventurerAchievementID);
            return;
        }
        player->CompletedAchievement(achievementEntry);
    }

    // Record it account-wide so characters made later on this account also get the achievement
    CharacterDatabase.Execute("INSERT INTO mod_everquest_account_settings (accountid, earnedAdventurerAchievement) VALUES ({}, 1) ON DUPLICATE KEY UPDATE earnedAdventurerAchievement = 1", player->GetSession()->GetAccountId());
}
