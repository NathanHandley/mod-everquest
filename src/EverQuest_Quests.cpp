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

// Quests and gossip: completion reputations, quest reactions, faction requirements, gossip reactions and the hail window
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
#include "Trainer.h"
#include "WorldSession.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

void EverQuestMod::LoadQuestCompletionReputations()
{
    QuestCompletionReputationsByQuestTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT QuestTemplateID, SortOrder, FactionID, CompletionRewardValue FROM mod_everquest_quest_complete_reputation ORDER BY QuestTemplateID, SortOrder;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestQuestCompletionReputation questCompletionReputation;
            questCompletionReputation.QuestTemplateID = fields[0].Get<uint32>();
            questCompletionReputation.SortOrder = fields[1].Get<uint8>();
            questCompletionReputation.FactionID = fields[2].Get<uint32>();
            questCompletionReputation.CompletionRewardValue = fields[3].Get<int32>();
            QuestCompletionReputationsByQuestTemplateID[questCompletionReputation.QuestTemplateID].push_back(questCompletionReputation);
        } while (queryResult->NextRow());
    }
}

const list<EverQuestQuestCompletionReputation>& EverQuestMod::GetQuestCompletionReputationsForQuestTemplate(uint32 questTemplateID)
{
    if (QuestCompletionReputationsByQuestTemplateID.find(questTemplateID) != QuestCompletionReputationsByQuestTemplateID.end())
    {
        return QuestCompletionReputationsByQuestTemplateID[questTemplateID];
    }
    else
    {
        static const list<EverQuestQuestCompletionReputation> returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadQuestReactions()
{
    QuestReactionListByQuestTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT QuestTemplateID, ReactionType, UsePlayerX, UsePlayerY, UsePlayerZ, AddedPlayerX, AddedPlayerY, UsePlayerOrientation, PositionX, PositionY, PositionZ, Orientation, CreatureTemplateID, QuestgiverCreatureTemplateID, DelayInMS, SayText, UseNpcX, UseNpcY, UseNpcZ, UseNpcOrientation, MovementIsRun, FiresOnArrival, PathListID, GameObjectEntryID, GameObjectLifetimeSec FROM mod_everquest_quest_reaction ORDER BY QuestTemplateID, ID;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestQuestReaction everQuestQuestReaction;
            everQuestQuestReaction.QuestTemplateID = fields[0].Get<uint32>();
            everQuestQuestReaction.ReactionType = fields[1].Get<int32>();
            everQuestQuestReaction.UsePlayerX = fields[2].Get<bool>();
            everQuestQuestReaction.UsePlayerY = fields[3].Get<bool>();
            everQuestQuestReaction.UsePlayerZ = fields[4].Get<bool>();
            everQuestQuestReaction.AddedPlayerX = fields[5].Get<float>();
            everQuestQuestReaction.AddedPlayerY = fields[6].Get<float>();
            everQuestQuestReaction.UsePlayerOrientation = fields[7].Get<bool>();
            everQuestQuestReaction.PositionX = fields[8].Get<float>();
            everQuestQuestReaction.PositionY = fields[9].Get<float>();
            everQuestQuestReaction.PositionZ = fields[10].Get<float>();
            everQuestQuestReaction.Orientation = fields[11].Get<float>();
            everQuestQuestReaction.CreatureTemplateID = fields[12].Get<uint32>();
            everQuestQuestReaction.QuestgiverCreatureTemplateID = fields[13].Get<uint32>();
            everQuestQuestReaction.DelayInMS = fields[14].Get<uint32>();
            everQuestQuestReaction.SayText = fields[15].Get<std::string>();
            everQuestQuestReaction.UseNpcX = fields[16].Get<bool>();
            everQuestQuestReaction.UseNpcY = fields[17].Get<bool>();
            everQuestQuestReaction.UseNpcZ = fields[18].Get<bool>();
            everQuestQuestReaction.UseNpcOrientation = fields[19].Get<bool>();
            everQuestQuestReaction.MovementIsRun = fields[20].Get<bool>();
            everQuestQuestReaction.FiresOnArrival = fields[21].Get<bool>();
            everQuestQuestReaction.PathListID = fields[22].Get<uint32>();
            everQuestQuestReaction.GameObjectEntryID = fields[23].Get<uint32>();
            everQuestQuestReaction.GameObjectLifetimeSec = fields[24].Get<uint32>();
            QuestReactionListByQuestTemplateID[everQuestQuestReaction.QuestTemplateID].push_back(everQuestQuestReaction);
        } while (queryResult->NextRow());
    }
}

const list<EverQuestQuestReaction>& EverQuestMod::GetQuestReactions(uint32 questTemplateID)
{
    if (QuestReactionListByQuestTemplateID.find(questTemplateID) != QuestReactionListByQuestTemplateID.end())
    {
        return QuestReactionListByQuestTemplateID[questTemplateID];
    }
    else
    {
        static const list<EverQuestQuestReaction> returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadQuestFactionRequirements()
{
    QuestFactionRequirementByQuestTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT QuestTemplateID, FactionID, MinimumFactionRank FROM mod_everquest_quest_faction_requirement;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestQuestFactionRequirement questFactionRequirement;
            uint32 questTemplateID = fields[0].Get<uint32>();
            questFactionRequirement.FactionID = fields[1].Get<uint32>();
            questFactionRequirement.MinimumFactionRank = fields[2].Get<uint8>();
            QuestFactionRequirementByQuestTemplateID[questTemplateID] = questFactionRequirement;
        } while (queryResult->NextRow());
    }
}

ReputationRank EverQuestMod::GetEffectiveFactionRankForPlayer(Player* player, uint32 factionID)
{
    if (player == nullptr || factionID == 0)
        return REP_NEUTRAL;
    FactionEntry const* factionEntry = sFactionStore.LookupEntry(factionID);
    if (factionEntry == nullptr || factionEntry->CanHaveReputation() == false)
        return REP_NEUTRAL;
    ReputationMgr& reputationMgr = player->GetReputationMgr();

    // Mirrors the reputation half of Unit::GetFactionReactionTo, so a temporary adjustment (alliance spells, illusions) counts here exactly like it does for the con color
    unordered_map<uint32, EverQuestReputationFactionInfo>::const_iterator factionInfoIterator = EQReputationFactionInfoByFactionID.find(factionID);
    if (factionInfoIterator != EQReputationFactionInfoByFactionID.end())
    {
        FactionTemplateEntry const* factionTemplateEntry = sFactionTemplateStore.LookupEntry(factionInfoIterator->second.FactionTemplateID);
        if (factionTemplateEntry != nullptr)
        {
            ReputationRank const* forcedRank = reputationMgr.GetForcedRankIfAny(factionTemplateEntry);
            if (forcedRank != nullptr)
                return *forcedRank;
        }
    }
    ReputationRank naturalRank = reputationMgr.GetRank(factionEntry);
    if (reputationMgr.IsAtWar(factionEntry) == true && naturalRank > REP_NEUTRAL)
        naturalRank = REP_NEUTRAL;
    return naturalRank;
}

bool EverQuestMod::IsQuestBlockedByFactionStandingForPlayer(Player* player, Quest const* quest)
{
    if (player == nullptr || quest == nullptr)
        return false;
    unordered_map<uint32, EverQuestQuestFactionRequirement>::const_iterator requirementIterator = QuestFactionRequirementByQuestTemplateID.find(quest->GetQuestId());
    if (requirementIterator == QuestFactionRequirementByQuestTemplateID.end())
        return false;
    if (requirementIterator->second.MinimumFactionRank == 0)
        return false;
    return static_cast<uint8>(GetEffectiveFactionRankForPlayer(player, requirementIterator->second.FactionID)) < requirementIterator->second.MinimumFactionRank;
}

void EverQuestMod::SendFactionGatedQuestRefusalToPlayer(Player* player, Quest const* quest)
{
    if (player == nullptr || player->GetSession() == nullptr || quest == nullptr)
        return;
    unordered_map<uint32, EverQuestQuestFactionRequirement>::const_iterator requirementIterator = QuestFactionRequirementByQuestTemplateID.find(quest->GetQuestId());
    if (requirementIterator == QuestFactionRequirementByQuestTemplateID.end())
        return;
    FactionEntry const* factionEntry = sFactionStore.LookupEntry(requirementIterator->second.FactionID);
    if (factionEntry == nullptr)
        return;
    ChatHandler(player->GetSession()).PSendSysMessage("Your standing with {} is too low for them to accept that.", factionEntry->name[LOCALE_enUS]);
}

void EverQuestMod::QueueFactionGatedQuestRefreshForPlayer(ObjectGuid playerGUID)
{
    if (QuestFactionRequirementByQuestTemplateID.empty() == true)
        return;
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    PlayersPendingFactionGatedQuestRefresh.insert(playerGUID);
}

void EverQuestMod::UpdateFactionGatedQuestsForPlayer(Player* player, uint32 diffInMS)
{
    // The client renders the questgiver standing requirement from quest_template's reputation objective, but the core measures that objective against raw
    // standing, so it never completes while a temporary EQ adjustment is what qualifies the player. These quests are therefore marked complete here instead,
    // on the player's own update: an alliance spell or illusion can arrive from inside an aura handler, and completing a quest touches zone and area auras
    if (player == nullptr || player->IsInWorld() == false || QuestFactionRequirementByQuestTemplateID.empty() == true)
        return;

    // A standing change asks for an immediate pass, otherwise the log is swept on a slow timer since nothing in the core will notice the last hand-in item arriving
    bool hasPendingRefresh = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_set<ObjectGuid>::iterator pendingIterator = PlayersPendingFactionGatedQuestRefresh.find(player->GetGUID());
        if (pendingIterator != PlayersPendingFactionGatedQuestRefresh.end())
        {
            PlayersPendingFactionGatedQuestRefresh.erase(pendingIterator);
            hasPendingRefresh = true;
        }
    }
    if (hasPendingRefresh == false)
    {
        EverQuestPlayerQuestFactionState* questFactionState = player->CustomData.GetDefault<EverQuestPlayerQuestFactionState>(EQ_PLAYER_CUSTOMDATA_QUESTFACTION);
        questFactionState->RecheckTimerMS += diffInMS;
        if (questFactionState->RecheckTimerMS < EQ_QUEST_FACTION_RECHECK_INTERVAL_IN_MS)
            return;
        questFactionState->RecheckTimerMS = 0;
    }
    RefreshFactionGatedQuestsForPlayer(player);
}

void EverQuestMod::RefreshFactionGatedQuestsForPlayer(Player* player)
{
    for (uint16 questLogSlot = 0; questLogSlot < MAX_QUEST_LOG_SIZE; ++questLogSlot)
    {
        uint32 questID = player->GetQuestSlotQuestId(questLogSlot);
        if (questID == 0)
            continue;
        if (QuestFactionRequirementByQuestTemplateID.find(questID) == QuestFactionRequirementByQuestTemplateID.end())
            continue;
        Quest const* quest = sObjectMgr->GetQuestTemplate(questID);
        if (quest == nullptr)
            continue;
        QuestStatus questStatus = player->GetQuestStatus(questID);
        if (IsQuestBlockedByFactionStandingForPlayer(player, quest) == true)
        {
            // Standing that fell back below the requirement takes the hand-in away again
            if (questStatus == QUEST_STATUS_COMPLETE)
                player->IncompleteQuest(questID);
            continue;
        }
        if (questStatus == QUEST_STATUS_INCOMPLETE && AreNonFactionQuestObjectivesMetForPlayer(player, quest, questLogSlot) == true)
            player->CompleteQuest(questID);
    }
}

bool EverQuestMod::AreNonFactionQuestObjectivesMetForPlayer(Player* player, Quest const* quest, uint16 questLogSlot)
{
    for (uint8 objectiveIndex = 0; objectiveIndex < QUEST_ITEM_OBJECTIVES_COUNT; ++objectiveIndex)
    {
        if (quest->RequiredItemCount[objectiveIndex] == 0)
            continue;
        if (player->GetItemCount(quest->RequiredItemId[objectiveIndex], false) < quest->RequiredItemCount[objectiveIndex])
            return false;
    }
    for (uint8 objectiveIndex = 0; objectiveIndex < QUEST_OBJECTIVES_COUNT; ++objectiveIndex)
    {
        if (quest->RequiredNpcOrGo[objectiveIndex] == 0 || quest->RequiredNpcOrGoCount[objectiveIndex] == 0)
            continue;
        if (player->GetQuestSlotCounter(questLogSlot, objectiveIndex) < quest->RequiredNpcOrGoCount[objectiveIndex])
            return false;
    }
    if (quest->GetPlayersSlain() != 0)
        return false;
    if (quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_EXPLORATION_OR_EVENT) == true || quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_TIMED) == true)
        return false;
    if (quest->GetRewOrReqMoney() < 0 && player->HasEnoughMoney(-quest->GetRewOrReqMoney()) == false)
        return false;
    return true;
}

void EverQuestMod::LoadGossipReactions()
{
    GossipReactionsByGossipCreatureTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT GossipCreatureTemplateID, NpcTextID, OptionID, OptionText, ReactionType, SayText, TargetCreatureTemplateID, UsePlayerX, UsePlayerY, UsePlayerZ, AddedPlayerX, AddedPlayerY, UsePlayerOrientation, UseNpcX, UseNpcY, UseNpcZ, UseNpcOrientation, PositionX, PositionY, PositionZ, Orientation, DelayInMS, MovementIsRun, FiresOnArrival, PathListID, GameObjectEntryID, GameObjectLifetimeSec, RequiredQuestID, RequiredNearX, RequiredNearY, RequiredNearZ, RequiredNearDistance, SpellID, ItemTemplateID FROM mod_everquest_gossip_reaction ORDER BY GossipCreatureTemplateID, ID;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestGossipReaction gossipReaction;
            gossipReaction.GossipCreatureTemplateID = fields[0].Get<uint32>();
            gossipReaction.NpcTextID = fields[1].Get<uint32>();
            gossipReaction.OptionID = fields[2].Get<uint32>();
            gossipReaction.OptionText = fields[3].Get<std::string>();
            gossipReaction.ReactionType = fields[4].Get<int32>();
            gossipReaction.SayText = fields[5].Get<std::string>();
            gossipReaction.TargetCreatureTemplateID = fields[6].Get<uint32>();
            gossipReaction.UsePlayerX = fields[7].Get<bool>();
            gossipReaction.UsePlayerY = fields[8].Get<bool>();
            gossipReaction.UsePlayerZ = fields[9].Get<bool>();
            gossipReaction.AddedPlayerX = fields[10].Get<float>();
            gossipReaction.AddedPlayerY = fields[11].Get<float>();
            gossipReaction.UsePlayerOrientation = fields[12].Get<bool>();
            gossipReaction.UseNpcX = fields[13].Get<bool>();
            gossipReaction.UseNpcY = fields[14].Get<bool>();
            gossipReaction.UseNpcZ = fields[15].Get<bool>();
            gossipReaction.UseNpcOrientation = fields[16].Get<bool>();
            gossipReaction.PositionX = fields[17].Get<float>();
            gossipReaction.PositionY = fields[18].Get<float>();
            gossipReaction.PositionZ = fields[19].Get<float>();
            gossipReaction.Orientation = fields[20].Get<float>();
            gossipReaction.DelayInMS = fields[21].Get<uint32>();
            gossipReaction.MovementIsRun = fields[22].Get<bool>();
            gossipReaction.FiresOnArrival = fields[23].Get<bool>();
            gossipReaction.PathListID = fields[24].Get<uint32>();
            gossipReaction.GameObjectEntryID = fields[25].Get<uint32>();
            gossipReaction.GameObjectLifetimeSec = fields[26].Get<uint32>();
            gossipReaction.RequiredQuestID = fields[27].Get<uint32>();
            gossipReaction.RequiredNearX = fields[28].Get<float>();
            gossipReaction.RequiredNearY = fields[29].Get<float>();
            gossipReaction.RequiredNearZ = fields[30].Get<float>();
            gossipReaction.RequiredNearDistance = fields[31].Get<float>();
            gossipReaction.SpellID = fields[32].Get<uint32>();
            gossipReaction.ItemTemplateID = fields[33].Get<uint32>();
            GossipReactionsByGossipCreatureTemplateID[gossipReaction.GossipCreatureTemplateID].push_back(gossipReaction);
        } while (queryResult->NextRow());
    }
}

bool EverQuestMod::DoesPlayerMeetGossipRequirements(Player* player, Creature* creature, const EverQuestGossipReaction& gossipReaction)
{
    if (gossipReaction.RequiredQuestID != 0)
    {
        if (player == nullptr)
            return false;
        if (player->GetQuestRewardStatus(gossipReaction.RequiredQuestID) == false)
            return false;
    }
    if (gossipReaction.RequiredNearDistance > 0)
    {
        if (creature == nullptr)
            return false;
        if (creature->GetExactDist2d(gossipReaction.RequiredNearX, gossipReaction.RequiredNearY) > gossipReaction.RequiredNearDistance)
            return false;
    }
    return true;
}

// 27-T3 (FC1 review B M1): whether the core's menu would offer this creature's trainer to the player (PlayerGossip.cpp GOSSIP_OPTION_TRAINER):
// a trainer row exists and is valid for the player, which for a world-class trainer (27-T1, type 4) means its class is seated; and (FC1, Integrator
// T993, as the core) a world-class trainer with no spells is not offered, so the guildmaster shows its hail text and not an empty trainer window
static bool IsTrainerOfferedTo(Player const* player, Creature const* creature)
{
    if (creature->IsTrainer() == false)
        return false;
    Trainer::Trainer const* trainer = sObjectMgr->GetTrainer(creature->GetEntry());
    if (trainer == nullptr || trainer->IsTrainerValidForPlayer(player) == false)
        return false;
    return trainer->IsWorldClass() == false || trainer->GetSpells().empty() == false;
}

bool EverQuestMod::HandleGossipHello(Player* player, Creature* creature)
{
    if (IsEnabled == false)
        return false;

    // Talking to the creature is the closest analog to saying 'Hail' in EQ
    bool firedHailedEmote = DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_HAILED, player);

    unordered_map<uint32, vector<EverQuestGossipReaction>>::const_iterator gossipReactionsIterator = GossipReactionsByGossipCreatureTemplateID.find(creature->GetEntry());
    bool hasAnyAvailableOption = false;
    set<uint32> blockedOptionIDs;
    if (gossipReactionsIterator != GossipReactionsByGossipCreatureTemplateID.end())
    {
        // An option whose requirements are not met is not on the menu at all
        for (const EverQuestGossipReaction& gossipReaction : gossipReactionsIterator->second)
            if (DoesPlayerMeetGossipRequirements(player, creature, gossipReaction) == false)
                blockedOptionIDs.insert(gossipReaction.OptionID);
        for (const EverQuestGossipReaction& gossipReaction : gossipReactionsIterator->second)
            if (blockedOptionIDs.find(gossipReaction.OptionID) == blockedOptionIDs.end())
                hasAnyAvailableOption = true;
    }

    if (hasAnyAvailableOption == false)
    {
        // Creatures that only exist as gossip targets for a hailed emote shouldn't open an empty gossip window, but any creature with a real role
        // (or with a hail response of its own to show, which is a gossip menu on the template) should fall through to its normal handling
        if (firedHailedEmote == true && creature->GetCreatureTemplate()->GossipMenuId == 0 && creature->IsQuestGiver() == false && creature->IsVendor() == false && creature->IsTrainer() == false
            && creature->HasNpcFlag(UNIT_NPC_FLAG_BANKER) == false && creature->HasNpcFlag(UNIT_NPC_FLAG_STABLEMASTER) == false && creature->HasNpcFlag(UNIT_NPC_FLAG_INNKEEPER) == false)
        {
            CloseGossipMenuFor(player);
            return true;
        }
        // Research 34 (34-A3 C3, 13.M8): a scripted EverQuest guildmaster with no reaction options shows the core's menu with the paid AA reset
        uint8 guildmasterEQClass = EverQuestAAMod::GetGuildmasterEQClass(creature);
        if (guildmasterEQClass != 0 && EverQuestAA->CanOfferPaidReset(player, guildmasterEQClass) == true)
        {
            player->PrepareGossipMenu(creature, creature->GetGossipMenuId(), true);
            EverQuestAA->AddPaidResetGossipItem(player, creature);
            player->SendPreparedGossip(creature);
            return true;
        }
        return false;
    }

    ClearGossipMenuFor(player);
    if (creature->IsQuestGiver() == true)
        player->PrepareQuestMenu(creature->GetGUID());

    // Rows are ordered, so each option's text comes from its first reaction row
    uint32 npcTextID = 0;
    set<uint32> addedOptionIDs;
    for (const EverQuestGossipReaction& gossipReaction : gossipReactionsIterator->second)
    {
        npcTextID = gossipReaction.NpcTextID;
        if (blockedOptionIDs.find(gossipReaction.OptionID) != blockedOptionIDs.end())
            continue;
        if (addedOptionIDs.find(gossipReaction.OptionID) != addedOptionIDs.end())
            continue;
        addedOptionIDs.insert(gossipReaction.OptionID);
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, gossipReaction.OptionText, GOSSIP_SENDER_MAIN, gossipReaction.OptionID);
    }

    // This menu replaces the one the core would have built, which is where a merchant's shop line normally comes from
    if (creature->IsVendor() == true)
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "I want to browse your goods.", EQ_GOSSIP_SENDER_VENDOR, 0);
    // 27-T3 (FC1 review B M1): ... and a guildmaster's train line, shown only when the core would show it (a world-class trainer needs its class seated)
    if (IsTrainerOfferedTo(player, creature) == true)
        AddGossipItemFor(player, GOSSIP_ICON_TRAINER, "I would like to train.", EQ_GOSSIP_SENDER_TRAINER, 0);
    // Research 34 (34-A3 C3, 13.M8): a scripted EverQuest guildmaster's paid AA reset (the select is handled by the all-creature hook)
    EverQuestAA->AddPaidResetGossipItem(player, creature);
    SendGossipMenuFor(player, npcTextID, creature->GetGUID());
    return true;
}

bool EverQuestMod::HandleGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action)
{
    if (IsEnabled == false)
        return false;
    if (sender == EQ_GOSSIP_SENDER_VENDOR)
    {
        if (creature->IsVendor() == true)
            player->GetSession()->SendListInventory(creature->GetGUID());
        else
            CloseGossipMenuFor(player);
        return true;
    }
    if (sender == EQ_GOSSIP_SENDER_TRAINER)
    {
        // Asked again: the menu can be stale by the time the player clicks
        if (IsTrainerOfferedTo(player, creature) == true)
            player->GetSession()->SendTrainerList(creature);
        else
            CloseGossipMenuFor(player);
        return true;
    }
    unordered_map<uint32, vector<EverQuestGossipReaction>>::const_iterator gossipReactionsIterator = GossipReactionsByGossipCreatureTemplateID.find(creature->GetEntry());
    if (gossipReactionsIterator == GossipReactionsByGossipCreatureTemplateID.end())
        return false;

    // The menu the player is looking at can be stale by the time they click, so the requirements are checked again
    for (const EverQuestGossipReaction& gossipReaction : gossipReactionsIterator->second)
    {
        if (gossipReaction.OptionID != action)
            continue;
        if (DoesPlayerMeetGossipRequirements(player, creature, gossipReaction) == false)
        {
            CloseGossipMenuFor(player);
            return true;
        }
    }

    Map* map = creature->GetMap();
    bool reactionMatched = false;

    // Rows behind a walkto do not run now - they are handed to the walk and fire when the creature gets there
    vector<EverQuestPendingKillSpawnAction> arrivalActions;
    for (const EverQuestGossipReaction& gossipReaction : gossipReactionsIterator->second)
    {
        if (gossipReaction.OptionID != action || gossipReaction.FiresOnArrival == false)
            continue;
        EverQuestPendingKillSpawnAction arrivalAction;
        arrivalAction.TargetCreatureTemplateID = gossipReaction.TargetCreatureTemplateID;
        arrivalAction.RemainingMS = (int32)gossipReaction.DelayInMS;
        arrivalAction.PathListID = gossipReaction.PathListID;
        arrivalAction.GameObjectEntryID = gossipReaction.GameObjectEntryID;
        arrivalAction.GameObjectLifetimeSec = gossipReaction.GameObjectLifetimeSec;
        arrivalAction.SayText = gossipReaction.SayText;
        arrivalAction.ListenerGUID = player->GetGUID();
        arrivalAction.UseMoverPositionX = gossipReaction.UseNpcX;
        arrivalAction.UseMoverPositionY = gossipReaction.UseNpcY;
        arrivalAction.UseMoverPositionZ = gossipReaction.UseNpcZ;
        arrivalAction.UseMoverOrientation = gossipReaction.UseNpcOrientation;
        arrivalAction.PositionX = gossipReaction.PositionX;
        arrivalAction.PositionY = gossipReaction.PositionY;
        arrivalAction.PositionZ = gossipReaction.PositionZ;
        arrivalAction.Orientation = gossipReaction.Orientation;
        if (gossipReaction.UsePlayerX == true)
            arrivalAction.PositionX = player->GetPositionX() + gossipReaction.AddedPlayerX;
        if (gossipReaction.UsePlayerY == true)
            arrivalAction.PositionY = player->GetPositionY() + gossipReaction.AddedPlayerY;
        if (gossipReaction.UsePlayerZ == true)
            arrivalAction.PositionZ = player->GetPositionZ();
        if (gossipReaction.UsePlayerOrientation == true)
            arrivalAction.Orientation = player->GetOrientation();
        switch (gossipReaction.ReactionType)
        {
        case EQ_QUEST_REACTION_SAY: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_SAY; break;
        case EQ_QUEST_REACTION_EMOTE: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_EMOTE; break;
        case EQ_QUEST_REACTION_YELL: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_YELL; break;
        case EQ_QUEST_REACTION_ATTACKPLAYER: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_ATTACKPLAYER; break;
        case EQ_QUEST_REACTION_ATTACKNPC: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_ATTACKNPC; break;
        case EQ_QUEST_REACTION_DESPAWN: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_DESPAWN; break;
        case EQ_QUEST_REACTION_SPAWN:
        case EQ_QUEST_REACTION_SPAWNUNIQUE:
        {
            arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_SPAWN;
            if (gossipReaction.ReactionType == EQ_QUEST_REACTION_SPAWNUNIQUE)
                arrivalAction.OnlyIfNotAliveCreatureTemplateID = gossipReaction.TargetCreatureTemplateID;
        } break;
        case EQ_QUEST_REACTION_WALKGRID: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_WALKPATH; break;
        case EQ_QUEST_REACTION_SPAWNOBJECT: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_SPAWNOBJECT; break;
        default: continue; // Nothing else is meaningful once the walk is over
        }
        arrivalActions.push_back(arrivalAction);
    }

    for (const EverQuestGossipReaction& gossipReaction : gossipReactionsIterator->second)
    {
        if (gossipReaction.OptionID != action)
            continue;
        reactionMatched = true;
        if (gossipReaction.FiresOnArrival == true)
            continue;

        float x = gossipReaction.PositionX;
        if (gossipReaction.UsePlayerX == true)
            x = player->GetPositionX() + gossipReaction.AddedPlayerX;
        else if (gossipReaction.UseNpcX == true)
            x = creature->GetPositionX();
        float y = gossipReaction.PositionY;
        if (gossipReaction.UsePlayerY == true)
            y = player->GetPositionY() + gossipReaction.AddedPlayerY;
        else if (gossipReaction.UseNpcY == true)
            y = creature->GetPositionY();
        float z = gossipReaction.PositionZ;
        if (gossipReaction.UsePlayerZ == true)
            z = player->GetPositionZ();
        else if (gossipReaction.UseNpcZ == true)
            z = creature->GetPositionZ();
        float orientation = gossipReaction.Orientation;
        if (gossipReaction.UsePlayerOrientation == true)
            orientation = player->GetOrientation();
        else if (gossipReaction.UseNpcOrientation == true)
            orientation = creature->GetOrientation();

        switch (gossipReaction.ReactionType)
        {
        case EQ_QUEST_REACTION_SAY:
        {
            creature->Say(FormatGossipTextForPlayer(player, gossipReaction.SayText), LANG_UNIVERSAL, player);
        } break;
        case EQ_QUEST_REACTION_EMOTE:
        {
            // Monster emote text renders raw on the client (no speaker name), so bake the name in
            creature->TextEmote(creature->GetName() + " " + FormatGossipTextForPlayer(player, gossipReaction.SayText), player);
        } break;
        case EQ_QUEST_REACTION_YELL:
        {
            creature->Yell(FormatGossipTextForPlayer(player, gossipReaction.SayText), LANG_UNIVERSAL, player);
        } break;
        case EQ_QUEST_REACTION_NPCSAY:
        {
            // Another creature answers, like the rest of a group chiming in when one of them is spoken to
            Creature* otherSpeaker = GetNearestLoadedCreatureWithEntryID(map, gossipReaction.TargetCreatureTemplateID, creature);
            if (otherSpeaker != nullptr && otherSpeaker != creature)
                otherSpeaker->Say(FormatGossipTextForPlayer(player, gossipReaction.SayText), LANG_UNIVERSAL, player);
        } break;
        case EQ_QUEST_REACTION_CASTSPELL:
        {
            if (gossipReaction.SpellID != 0 && player->IsAlive() == true)
            {
                // Binding is done on the player's own cast, so a Soulbinder's bind happens here instead
                SpellInfo const* gossipSpellInfo = sSpellMgr->GetSpellInfo(gossipReaction.SpellID);
                if (gossipSpellInfo != nullptr && gossipSpellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_BINDANY && gossipSpellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_DUMMY)
                {
                    if (IsBindAllowedForMap(player->GetMapId()) == true)
                        SetNewBindHome(player);
                    else
                        ChatHandler(player->GetSession()).PSendSysMessage("Binding to this area is not allowed.");
                }
                else
                    CastScriptedSpellAtUnit(creature, player, gossipReaction.SpellID);
            }
        } break;
        case EQ_QUEST_REACTION_GIVEITEM:
        {
            // One each, so asking again can't hand out another.  The bank counts, as a stored one is still theirs
            if (gossipReaction.ItemTemplateID != 0 && player->HasItemCount(gossipReaction.ItemTemplateID, 1, true) == false)
                player->AddItem(gossipReaction.ItemTemplateID, 1);
        } break;
        case EQ_QUEST_REACTION_ATTACKPLAYER:
        {
            MakeCreatureAttackPlayer(gossipReaction.TargetCreatureTemplateID, map, player);
        } break;
        case EQ_QUEST_REACTION_ATTACKNPC:
        {
            MakeCreaturesAssaultCreature(gossipReaction.TargetCreatureTemplateID, map, creature);
        } break;
        case EQ_QUEST_REACTION_DESPAWN:
        {
            if (gossipReaction.DelayInMS > 0)
            {
                EverQuestPendingKillSpawnAction pendingAction;
                pendingAction.ActionType = EQ_KILLSPAWN_ACTION_DESPAWN;
                pendingAction.TargetCreatureTemplateID = gossipReaction.TargetCreatureTemplateID;
                pendingAction.RemainingMS = (int32)gossipReaction.DelayInMS;
                if (gossipReaction.TargetCreatureTemplateID == creature->GetEntry())
                {
                    // Only despawn the copy of the creature that the player is talking to
                    pendingAction.DespawnNearestToPositionOnly = true;
                    pendingAction.PositionX = creature->GetPositionX();
                    pendingAction.PositionY = creature->GetPositionY();
                    pendingAction.PositionZ = creature->GetPositionZ();
                }
                EnqueuePendingKillSpawnAction(map, pendingAction);
            }
            else if (gossipReaction.TargetCreatureTemplateID == creature->GetEntry())
            {
                DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONDESPAWN, nullptr);
                creature->DespawnOrUnsummon(0ms);
            }
            else
                DespawnCreature(gossipReaction.TargetCreatureTemplateID, map);
        } break;
        case EQ_QUEST_REACTION_SPAWN:
        case EQ_QUEST_REACTION_SPAWNUNIQUE:
        {
            if (gossipReaction.DelayInMS > 0)
            {
                EverQuestPendingKillSpawnAction pendingAction;
                pendingAction.ActionType = EQ_KILLSPAWN_ACTION_SPAWN;
                pendingAction.TargetCreatureTemplateID = gossipReaction.TargetCreatureTemplateID;
                if (gossipReaction.ReactionType == EQ_QUEST_REACTION_SPAWNUNIQUE)
                    pendingAction.OnlyIfNotAliveCreatureTemplateID = gossipReaction.TargetCreatureTemplateID;
                pendingAction.PositionX = x;
                pendingAction.PositionY = y;
                pendingAction.PositionZ = z;
                pendingAction.Orientation = orientation;
                pendingAction.RemainingMS = (int32)gossipReaction.DelayInMS;
                EnqueuePendingKillSpawnAction(map, pendingAction);
            }
            else
                SpawnCreature(gossipReaction.TargetCreatureTemplateID, map, x, y, z, orientation, gossipReaction.ReactionType == EQ_QUEST_REACTION_SPAWNUNIQUE);
        } break;
        case EQ_QUEST_REACTION_WALKTO:
        {
            StartReactionWalk(creature, x, y, z, orientation, gossipReaction.Orientation != 0 || gossipReaction.UseNpcOrientation == true || gossipReaction.UsePlayerOrientation == true, gossipReaction.MovementIsRun, arrivalActions);
        } break;
        case EQ_QUEST_REACTION_SPAWNOBJECT:
        {
            SpawnReactionGameObject(creature, gossipReaction.GameObjectEntryID, x, y, z, gossipReaction.GameObjectLifetimeSec);
        } break;
        case EQ_QUEST_REACTION_WALKGRID:
        {
            StartReactionGridWalk(creature, gossipReaction.PathListID, arrivalActions);
        } break;
        default: break; // Nothing
        }
    }

    if (reactionMatched == false)
        return false;
    CloseGossipMenuFor(player);
    return true;
}

string EverQuestMod::FormatGossipTextForPlayer(Player* player, const string& text)
{
    string formattedText = text;
    size_t tokenPosition = formattedText.find("$N");
    while (tokenPosition != string::npos)
    {
        formattedText.replace(tokenPosition, 2, player->GetName());
        tokenPosition = formattedText.find("$N", tokenPosition + player->GetName().length());
    }
    ReplaceAllInString(formattedText, "$R", GetRaceNameForPlayerRaceID(player->getRace()));
    return formattedText;
}
