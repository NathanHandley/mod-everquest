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

// Mentorship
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
#include "EverQuest_AltAdvancement.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

bool EverQuestMod::IsMentorshipEnabled()
{
    return IsEnabled == true && ConfigMentorshipEnabled == true;
}

uint8 EverQuestMod::GetMentorshipRoleForPlayerGUID(ObjectGuid playerGUID)
{
    if (MentorshipStateCount.load() == 0)
        return EQ_MENTORSHIP_ROLE_NONE;

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator stateIterator = MentorshipStatesByPlayerGUID.find(playerGUID);
    if (stateIterator == MentorshipStatesByPlayerGUID.end())
        return EQ_MENTORSHIP_ROLE_NONE;
    return stateIterator->second.Role;
}

bool EverQuestMod::IsPlayerMentorshipLevelAdjusted(Player* player)
{
    if (player == nullptr)
        return false;
    uint8 role = GetMentorshipRoleForPlayerGUID(player->GetGUID());
    return role == EQ_MENTORSHIP_ROLE_MENTOR || role == EQ_MENTORSHIP_ROLE_APPRENTICE;
}

bool EverQuestMod::TryGetMentorshipRealLevelForPlayer(Player const* player, uint8& outRealLevel)
{
    if (player == nullptr || MentorshipStateCount.load() == 0)
        return false;

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
    if (stateIterator == MentorshipStatesByPlayerGUID.end())
        return false;
    if (stateIterator->second.Role != EQ_MENTORSHIP_ROLE_MENTOR && stateIterator->second.Role != EQ_MENTORSHIP_ROLE_APPRENTICE)
        return false;
    if (stateIterator->second.RealLevel == 0)
        return false;
    outRealLevel = stateIterator->second.RealLevel;
    return true;
}

// T799 (the core's OnPlayerGetOwnLevel): a mentor's or an apprentice's unit level and experience are borrowed, and the core must never take them as
// the Primary's own (its peak, spell gate, record level and experience, and Meta Points).  It always answers both: the real level and the real
// experience the tether saved when it moved the unit.  The live tether first; else the controller cache's mentorship columns, which hold a tether a
// crash left on from OnPlayerLoadFromDB (which loads the cache) until RestoreMentorshipStateOnLoginForPlayer puts the real level back.  Memory only:
// the core asks this often, so the cache is never loaded here, and with no tether anywhere (both counts 0) no lock is taken
bool EverQuestMod::TryGetMentorshipOwnLevelForPlayer(Player const* player, uint8& outOwnLevel, uint32& outOwnExperience)
{
    if (player == nullptr)
        return false;
    bool const anyLiveTether = MentorshipStateCount.load() != 0;
    bool const anyControllerTether = MentorshipControllerRoleCount.load() != 0;
    if (anyLiveTether == false && anyControllerTether == false)
        return false;

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    if (anyLiveTether == true)
    {
        unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (stateIterator != MentorshipStatesByPlayerGUID.end()
            && (stateIterator->second.Role == EQ_MENTORSHIP_ROLE_MENTOR || stateIterator->second.Role == EQ_MENTORSHIP_ROLE_APPRENTICE)
            && stateIterator->second.RealLevel != 0)
        {
            outOwnLevel = stateIterator->second.RealLevel;
            outOwnExperience = stateIterator->second.RealExperience;
            return true;
        }
    }
    if (anyControllerTether == false)
        return false;

    unordered_map<ObjectGuid, EverQuestPlayerControllerData>::const_iterator controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
    if (controllerDataIt == ActivePlayerClassControllerDataByGUID.end())
        return false;
    EverQuestPlayerControllerData const& controllerData = controllerDataIt->second;
    if (controllerData.MentorshipRole != EQ_MENTORSHIP_ROLE_MENTOR && controllerData.MentorshipRole != EQ_MENTORSHIP_ROLE_APPRENTICE)
        return false;
    if (controllerData.MentorshipRealLevel == 0)
        return false;
    outOwnLevel = controllerData.MentorshipRealLevel;
    outOwnExperience = controllerData.MentorshipRealExperience;
    return true;
}

// T799: a controller cache entry gaining or losing a mentorship role.  Called before a role is set (on the player's own thread, which is the one that
// asks TryGetMentorshipOwnLevelForPlayer of it), and with an entry's role as it leaves the cache
void EverQuestMod::NoteControllerMentorshipRoleChange(uint8 oldRole, uint8 newRole)
{
    bool const hadRole = oldRole != EQ_MENTORSHIP_ROLE_NONE;
    bool const hasRole = newRole != EQ_MENTORSHIP_ROLE_NONE;
    if (hadRole == hasRole)
        return;
    if (hasRole == true)
        MentorshipControllerRoleCount.fetch_add(1);
    else if (MentorshipControllerRoleCount.load() != 0)
        MentorshipControllerRoleCount.fetch_sub(1);
}

bool EverQuestMod::IsQuestBlockedByMentorshipForPlayer(Player* player, Quest const* quest)
{
    if (player == nullptr || quest == nullptr)
        return false;

    uint8 realLevel = 0;
    if (TryGetMentorshipRealLevelForPlayer(player, realLevel) == false)
        return false;
    return quest->GetMinLevel() > static_cast<uint32>(realLevel);
}

bool EverQuestMod::IsTrainerInteractionBlockedByMentorshipForPlayer(Player* player)
{
    if (player == nullptr || MentorshipStateCount.load() == 0)
        return false;

    uint8 realLevel = 0;
    if (TryGetMentorshipRealLevelForPlayer(player, realLevel) == false)
        return false;
    return static_cast<uint32>(player->GetLevel()) > static_cast<uint32>(realLevel);
}

bool EverQuestMod::HandleMentorshipTrainerPacketReceive(WorldSession* session, WorldPacket const& packet)
{
    if (IsEnabled == false || session == nullptr)
        return true;

    uint16 opcode = packet.GetOpcode();
    if (opcode != CMSG_GOSSIP_HELLO && opcode != CMSG_GOSSIP_SELECT_OPTION && opcode != CMSG_TRAINER_LIST && opcode != CMSG_TRAINER_BUY_SPELL)
        return true;

    Player* player = session->GetPlayer();
    if (IsTrainerInteractionBlockedByMentorshipForPlayer(player) == false)
        return true;

    // The two trainer opcodes can only ever be aimed at a trainer, so they are dropped without looking anything up.
    // The gossip pair reach every other kind of NPC as well, so those only go if this one really is a trainer
    if (opcode == CMSG_GOSSIP_HELLO || opcode == CMSG_GOSSIP_SELECT_OPTION)
    {
        ObjectGuid targetGUID;
        WorldPacket packetCopy(packet);
        packetCopy.rpos(0);
        try
        {
            packetCopy >> targetGUID;
        }
        catch (ByteBufferException const&)
        {
            return true;
        }

        Creature* creature = ObjectAccessor::GetCreatureOrPetOrVehicle(*player, targetGUID);
        if (creature == nullptr || creature->IsTrainer() == false)
            return true;
    }

    // Anything the client already has open is dismissed, so a window that was up when the apprenticeship started does not sit there looking usable
    CloseGossipMenuFor(player);

    // Said only for the two deliberate actions.  A trainer list request is something the client sends on its own
    if (opcode == CMSG_GOSSIP_HELLO || opcode == CMSG_TRAINER_BUY_SPELL)
        ChatHandler(session).SendSysMessage("|cffFF0000Trainers are closed to you while you are an apprentice, since the level you are standing at is not your own.|r");
    return false;
}

bool EverQuestMod::IsStableInteractionBlockedByMentorshipForPlayer(Player* player)
{
    if (player == nullptr || MentorshipStateCount.load() == 0)
        return false;
    return IsPlayerMentorshipLevelAdjusted(player);
}

void EverQuestMod::SendMentorshipStableBlockedMessageToPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;
    ChatHandler(player->GetSession()).SendSysMessage("|cffFF0000The stable is closed to you while a mentorship has you standing at a level that is not your own, since a pet brought out now would be stuck at it.|r");
}

bool EverQuestMod::HandleMentorshipStablePacketReceive(WorldSession* session, WorldPacket const& packet)
{
    if (IsEnabled == false || session == nullptr)
        return true;

    // Every one of these can only ever be aimed at a stable master (or the stable opening spell), so they are dropped without looking anything up
    uint16 opcode = packet.GetOpcode();
    if (opcode != MSG_LIST_STABLED_PETS && opcode != CMSG_STABLE_PET && opcode != CMSG_UNSTABLE_PET && opcode != CMSG_BUY_STABLE_SLOT
        && opcode != CMSG_STABLE_REVIVE_PET && opcode != CMSG_STABLE_SWAP_PET)
        return true;

    Player* player = session->GetPlayer();
    if (IsStableInteractionBlockedByMentorshipForPlayer(player) == false)
        return true;

    SendMentorshipStableBlockedMessageToPlayer(player);
    return false;
}

bool EverQuestMod::HandleMentorshipStablePacketSend(WorldSession* session, WorldPacket const& packet)
{
    if (IsEnabled == false || session == nullptr)
        return true;

    if (packet.GetOpcode() != MSG_LIST_STABLED_PETS)
        return true;

    Player* player = session->GetPlayer();
    if (IsStableInteractionBlockedByMentorshipForPlayer(player) == false)
        return true;

    SendMentorshipStableBlockedMessageToPlayer(player);
    return false;
}

uint32 EverQuestMod::FindQuestStarterItemEntryForPlayer(Player* player, uint32 questID)
{
    if (player == nullptr || questID == 0)
        return 0;

    for (uint8 slotIndex = EQUIPMENT_SLOT_START; slotIndex < EQUIPMENT_SLOT_END; ++slotIndex)
    {
        Item* heldItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slotIndex);
        if (heldItem != nullptr && heldItem->GetTemplate() != nullptr && heldItem->GetTemplate()->StartQuest == questID)
            return heldItem->GetEntry();
    }
    // MW-DEV stage 9 chunk 9.7: the bags are the four carried inventories, every loaded one, walked by the core's iterator (each one's backpack, its bags
    // and their contents; the selected one first is not needed: only the entry is wanted).  Not a count by entry: the item is told by its template's
    // StartQuest.  The core's quest-source take (DestroyItemCount) reaches all four too, so the item noted here is the one it takes.  The player's thread
    uint32 starterEntry = 0;
    player->ForEachCarriedItem(uint8((1u << MW_CARRIED_INVENTORY_COUNT) - 1), [&](Item* heldItem, uint8 /*inventory*/)
    {
        if (heldItem->GetTemplate() == nullptr || heldItem->GetTemplate()->StartQuest != questID)
            return true;
        starterEntry = heldItem->GetEntry();
        return false;
    });
    return starterEntry;
}

void EverQuestMod::ReturnRefusedQuestStarterItemToPlayer(Player* player, uint32 itemEntry)
{
    if (player == nullptr || itemEntry == 0)
        return;

    // Only a quest that came from an item loses one, so most refusals have nothing to hand back
    if (player->HasItemCount(itemEntry, 1, true) == true)
        return;

    ItemPosCountVec destinationPosition;
    if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, destinationPosition, itemEntry, 1) == EQUIP_ERR_OK)
    {
        Item* returnedItem = player->StoreNewItem(destinationPosition, itemEntry, true);
        if (returnedItem != nullptr)
        {
            player->SendNewItem(returnedItem, 1, true, false);
            return;
        }
    }

    Item* mailedItem = Item::CreateItem(itemEntry, 1, player);
    if (mailedItem == nullptr)
    {
        LOG_ERROR("module.EverQuest", "Could not hand item {} back to player {} after a mentorship refused the quest that item starts", itemEntry, player->GetGUID().ToString());
        return;
    }

    CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
    mailedItem->SaveToDB(transaction);
    MailDraft mailDraft("Returned quest item", "Your bags were full, so the item that starts the quest a mentorship would not let you take has been sent back to you.");
    mailDraft.AddItem(mailedItem);
    mailDraft.SendMailTo(transaction, MailReceiver(player), MailSender(MAIL_NORMAL, player->GetGUID().GetCounter(), MAIL_STATIONERY_DEFAULT), MAIL_CHECK_MASK_COPIED);
    CharacterDatabase.CommitTransaction(transaction);

    if (player->GetSession() != nullptr)
        ChatHandler(player->GetSession()).SendSysMessage("Your bags were full, so the item that quest came from has been mailed back to you.");
}

void EverQuestMod::RefuseMentorshipBlockedQuestForPlayer(Player* player, Quest const* quest)
{
    if (player == nullptr || quest == nullptr)
        return;
    uint32 questID = quest->GetQuestId();

    // The core destroys a quest starting item right after this point, with nothing able to stop it, so the entry is noted now while the item is still held and handed back on this character's next tick
    uint32 questStarterItemEntry = FindQuestStarterItemEntryForPlayer(player, questID);

    // Mirrors WorldSession::HandleQuestLogRemoveQuest, so the quest is left cleanly takeable again once the tether ends
    uint16 questLogSlot = player->FindQuestSlot(questID);
    if (quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_TIMED) == true)
        player->RemoveTimedQuest(questID);
    player->TakeQuestSourceItem(questID, true);
    player->AbandonQuest(questID);
    player->RemoveActiveQuest(questID);
    player->RemoveTimedAchievement(ACHIEVEMENT_TIMED_TYPE_QUEST, questID);
    if (questLogSlot < MAX_QUEST_LOG_SIZE)
        player->SetQuestSlot(questLogSlot, 0);

    if (quest->HasFlag(QUEST_FLAGS_FLAGS_PVP) == true)
    {
        player->pvpInfo.IsHostile = player->pvpInfo.IsInHostileArea || player->HasPvPForcingQuest();
        player->UpdatePvPState();
    }

    if (questStarterItemEntry != 0)
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (stateIterator != MentorshipStatesByPlayerGUID.end())
            stateIterator->second.PendingQuestStarterItemEntry = questStarterItemEntry;
    }

    if (player->GetSession() == nullptr)
        return;
    uint8 realLevel = 0;
    TryGetMentorshipRealLevelForPlayer(player, realLevel);
    ChatHandler(player->GetSession()).PSendSysMessage("|cffFF0000\"{}\" needs level {}, and your own level is |cff00FF00{}|cffFF0000. A borrowed mentorship level does not open quests.|r", quest->GetTitle(), quest->GetMinLevel(), realLevel);
}

bool EverQuestMod::IsPlayerExcludedFromGroupExperienceShare(Player* player)
{
    return IsPlayerMentorshipLevelAdjusted(player);
}

void EverQuestMod::AddCappedAnchorExperienceForPlayer(Player* player, uint32 grantedExperience)
{
    if (player == nullptr || grantedExperience == 0 || MentorshipStateCount.load() == 0)
        return;

    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator ownStateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
    if (ownStateIterator == MentorshipStatesByPlayerGUID.end() || ownStateIterator->second.Role != EQ_MENTORSHIP_ROLE_ANCHOR)
        return;
    ownStateIterator->second.AnchorCappedExperience += grantedExperience;

    unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator partnerStateIterator = MentorshipStatesByPlayerGUID.find(ownStateIterator->second.PartnerGUID);
    if (partnerStateIterator != MentorshipStatesByPlayerGUID.end() && partnerStateIterator->second.PartnerGUID == player->GetGUID())
        partnerStateIterator->second.AnchorCappedExperience += grantedExperience;
}

void EverQuestMod::ApplyMentorshipAuraForPlayer(Player* player, uint8 role)
{
    if (player == nullptr)
        return;

    uint32 auraSpellID = 0;
    if (role == EQ_MENTORSHIP_ROLE_MENTOR)
        auraSpellID = ConfigSystemMentorshipMentorAuraSpellID;
    else if (role == EQ_MENTORSHIP_ROLE_APPRENTICE)
        auraSpellID = ConfigSystemMentorshipApprenticeAuraSpellID;
    if (auraSpellID == 0)
        return;
    if (sSpellMgr->GetSpellInfo(auraSpellID) == nullptr)
        return;
    if (player->HasAura(auraSpellID) == true)
        return;
    player->CastSpell(player, auraSpellID, true);
}

void EverQuestMod::RemoveMentorshipAurasFromPlayer(Player* player)
{
    if (player == nullptr)
        return;
    if (ConfigSystemMentorshipMentorAuraSpellID != 0)
        player->RemoveAurasDueToSpell(ConfigSystemMentorshipMentorAuraSpellID);
    if (ConfigSystemMentorshipApprenticeAuraSpellID != 0)
        player->RemoveAurasDueToSpell(ConfigSystemMentorshipApprenticeAuraSpellID);
}

void EverQuestMod::ApplyMentorshipLevelForPlayer(Player* player, uint8 newLevel)
{
    if (player == nullptr || newLevel == 0)
        return;
    {
        // Review L1: the level this side stands at, for the anchor's status line (no caller holds the lock here)
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (stateIterator != MentorshipStatesByPlayerGUID.end())
            stateIterator->second.BorrowedLevel = newLevel;
    }
    if (player->GetLevel() == newLevel)
        return;

    PlayerLevelInfo levelInfo;
    sObjectMgr->GetPlayerLevelInfo(player->getRace(true), player->getClass(), newLevel, &levelInfo);

    PlayerClassLevelInfo classLevelInfo;
    sObjectMgr->GetPlayerClassLevelInfo(player->getClass(), newLevel, &classLevelInfo);

    // Player::_ApplyAllLevelScaleItemMods takes every worn item's stats off and back on, and with them off the maximums drop to the bare
    // level's (a mentor's 5.8K mana pool to about 1.2K), which pulls current health and mana down to that.  Player::GiveLevel hides it with
    // a full refill, so what the player had is put back here instead, capped by the new maximums
    uint32 health = player->GetHealth();
    uint32 powers[MAX_POWERS];
    for (uint8 powerIndex = POWER_MANA; powerIndex < MAX_POWERS; ++powerIndex)
        powers[powerIndex] = player->GetPower(Powers(powerIndex));

    player->_ApplyAllLevelScaleItemMods(false);
    player->SetLevel(newLevel, true);
    SendDisciplineReusesToPlayer(player); // Discipline reuse goes by level, and the spell tooltips show it
    player->SetUInt32Value(PLAYER_NEXT_LEVEL_XP, sObjectMgr->GetXPForLevel(newLevel));

    for (uint8 statIndex = STAT_STRENGTH; statIndex < MAX_STATS; ++statIndex)
        player->SetCreateStat(Stats(statIndex), levelInfo.stats[statIndex]);

    player->SetCreateHealth(classLevelInfo.basehealth);
    player->SetCreateMana(player->GetClassBaseMana(newLevel)); // The active classes' base mana (0 while none of them uses mana)
    player->UpdateAllStats();

    player->_ApplyAllLevelScaleItemMods(true);

    // Unit::SetHealth and Unit::SetPower cap at the maximum, and SetHealth keeps a dead player at 0 or 1
    if (player->IsAlive() == true)
    {
        player->SetHealth(health);
        for (uint8 powerIndex = POWER_MANA; powerIndex < MAX_POWERS; ++powerIndex)
            player->SetPower(Powers(powerIndex), powers[powerIndex]);
    }

    // 24-P6 EQ-b: every class pet out, a held one too, as the core's GiveLevel (key 0: GetPet() only)
    for (Pet* pet : player->GetClassPetsOrPet())
        pet->SynchronizeLevelWithOwner();

    if (Guild* guild = player->GetGuild())
        guild->UpdateMemberData(player, GUILD_MEMBER_DATA_LEVEL, newLevel);
}

void EverQuestMod::GetHunterPetToRestoreAfterMentorshipForPlayer(Player* player, uint32& outPetNumber, uint8& outPetLevel)
{
    outPetNumber = 0;
    outPetLevel = 0;
    if (player == nullptr)
        return;

    // A summoned pet is the one about to be dragged down, so it is the one to remember.  Only a hunter pet carries a level of its own, since a summoned pet is always handed the owner's.
    // 24-P6 EQ (row 18): the live hunter pet, focused or held (with class pets off, or no WoW Hunter seated, the one pet as before)
    Pet* pet = player->GetHunterClassPet();
    if (pet != nullptr && pet->getPetType() == HUNTER_PET && pet->GetCharmInfo() != nullptr && pet->GetCharmInfo()->GetPetNumber() != 0)
    {
        outPetNumber = pet->GetCharmInfo()->GetPetNumber();
        outPetLevel = pet->GetLevel();
        return;
    }

    // Nothing out, so the pet a call would bring back is the one that gets dragged down the moment it is summoned: the current pet if it is a hunter pet,
    // then the held hunter pet's row (ClassPets, always empty with class pets off), then the one unslotted hunter pet (Player::FindHunterPetInfo)
    PetStable::PetInfo const* hunterPetInfo = player->FindHunterPetInfo();
    if (hunterPetInfo != nullptr && hunterPetInfo->PetNumber != 0)
    {
        outPetNumber = hunterPetInfo->PetNumber;
        outPetLevel = hunterPetInfo->Level;
    }
}

void EverQuestMod::RestorePetLevelAfterMentorshipForPlayer(Player* player, uint32 petNumber, uint8 petRealLevel)
{
    if (player == nullptr || petNumber == 0 || petRealLevel == 0)
        return;

    // Pet::SynchronizeLevelWithOwner only ever pulls a hunter pet up to within five levels of its owner, so a pet that came down from 60 to 20 with a mentorship would otherwise stop at 55 on the way back up.
    uint8 ownerLevel = player->GetLevel();
    uint8 targetLevel = petRealLevel > ownerLevel ? ownerLevel : petRealLevel;
    if (targetLevel == 0)
        return;

    // Out right now, so the live pet is what has to move.  Pet::SavePetToDB writes both the row and the stable entry.  24-P6 EQ (row 18): any live class pet,
    // a held one too (its save keeps its held row); with class pets off the one pet, as before
    for (Pet* pet : player->GetClassPetsOrPet())
    {
        if (pet->GetCharmInfo() == nullptr || pet->GetCharmInfo()->GetPetNumber() != petNumber)
            continue;
        if (pet->GetLevel() >= targetLevel)
            return;
        pet->GivePetLevel(targetLevel);
        pet->SavePetToDB(PET_SAVE_AS_CURRENT);
        return;
    }

    // Dismissed or temporarily unsummoned, so what has to move is the level it will come back at.  The stable this session is holding is what a resummon reads, and the row is what the next session loads
    PetStable* petStable = player->GetPetStable();
    if (petStable != nullptr)
    {
        PetStable::PetInfo* petInfo = nullptr;
        if (petStable->CurrentPet.has_value() == true && petStable->CurrentPet->PetNumber == petNumber)
            petInfo = &petStable->CurrentPet.value();
        if (petInfo == nullptr)
        {
            for (uint8 stableSlotIndex = 0; stableSlotIndex < MAX_PET_STABLES; ++stableSlotIndex)
            {
                if (petStable->StabledPets[stableSlotIndex].has_value() == true && petStable->StabledPets[stableSlotIndex]->PetNumber == petNumber)
                {
                    petInfo = &petStable->StabledPets[stableSlotIndex].value();
                    break;
                }
            }
        }
        if (petInfo == nullptr)
        {
            for (PetStable::PetInfo& unslottedPetInfo : petStable->UnslottedPets)
            {
                if (unslottedPetInfo.PetNumber != petNumber)
                    continue;
                petInfo = &unslottedPetInfo;
                break;
            }
        }
        // 24-P6 EQ (row 18): a held pet put away (ClassPets, always empty with class pets off)
        if (petInfo == nullptr)
        {
            for (PetStable::PetInfo& classPetInfo : petStable->ClassPets)
            {
                if (classPetInfo.PetNumber != petNumber)
                    continue;
                petInfo = &classPetInfo;
                break;
            }
        }
        if (petInfo != nullptr && petInfo->Level < targetLevel)
        {
            petInfo->Level = targetLevel;
            petInfo->Experience = 0;
        }
    }

    // The level check leaves a pet that never came down with the mentorship exactly where it is.  A pet parked with its class by the core's class
    // switch (owner 0, mw_owner the character, stage 4 chunk 4.5) is reached too
    CharacterDatabase.Execute("UPDATE `character_pet` SET `level` = {}, `exp` = 0 WHERE `id` = {} AND (`owner` = {} OR (`owner` = 0 AND `mw_owner` = {})) AND `level` < {}",
        targetLevel,
        petNumber,
        player->GetGUID().GetCounter(),
        player->GetGUID().GetCounter(),
        targetLevel);
}

bool EverQuestMod::SetMentorshipStateInControllerDataForPlayer(Player* player, uint8 role, uint8 realLevel, uint32 realExperience, float bankedProgress, uint32 petNumber, uint8 petRealLevel)
{
    if (player == nullptr)
        return false;

    EverQuestPlayerControllerData* liveControllerData = GetOrLoadActivePlayerClassControllerData(player);
    if (liveControllerData == nullptr)
        return false;
    NoteControllerMentorshipRoleChange(liveControllerData->MentorshipRole, role);   // T799
    liveControllerData->MentorshipRole = role;
    liveControllerData->MentorshipRealLevel = realLevel;
    liveControllerData->MentorshipRealExperience = realExperience;
    liveControllerData->MentorshipBankedProgress = bankedProgress;
    liveControllerData->MentorshipPetNumber = petNumber;
    liveControllerData->MentorshipPetRealLevel = petRealLevel;
    return true;
}

// Written on its own when no transaction is given, and as part of that transaction when one is
void EverQuestMod::SaveMentorshipStateForPlayer(Player* player, uint8 role, uint8 realLevel, uint32 realExperience, float bankedProgress, uint32 petNumber, uint8 petRealLevel, CharacterDatabaseTransaction transaction)
{
    if (SetMentorshipStateInControllerDataForPlayer(player, role, realLevel, realExperience, bankedProgress, petNumber, petRealLevel) == false)
        return;

    EverQuestPlayerControllerData controllerData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestPlayerControllerData>::const_iterator controllerDataIterator = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIterator == ActivePlayerClassControllerDataByGUID.end())
            return;
        controllerData = controllerDataIterator->second;
    }

    std::string statement = Acore::StringFormat("INSERT INTO `mod_everquest_character_settings` (`guid`, `currentSecondaryClass`, `nextSecondaryClass`, `secondaryExpPool`, `mentorshipRole`, `mentorshipRealLevel`, `mentorshipRealExp`, `mentorshipBankedProgress`, `mentorshipPetNumber`, `mentorshipPetLevel`) VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {}) ON DUPLICATE KEY UPDATE `mentorshipRole` = {}, `mentorshipRealLevel` = {}, `mentorshipRealExp` = {}, `mentorshipBankedProgress` = {}, `mentorshipPetNumber` = {}, `mentorshipPetLevel` = {}",
        player->GetGUID().GetCounter(),
        controllerData.CurrentSecondClass,
        controllerData.NextSecondClass,
        controllerData.SecondaryExpPool,
        controllerData.MentorshipRole,
        controllerData.MentorshipRealLevel,
        controllerData.MentorshipRealExperience,
        controllerData.MentorshipBankedProgress,
        controllerData.MentorshipPetNumber,
        controllerData.MentorshipPetRealLevel,
        controllerData.MentorshipRole,
        controllerData.MentorshipRealLevel,
        controllerData.MentorshipRealExperience,
        controllerData.MentorshipBankedProgress,
        controllerData.MentorshipPetNumber,
        controllerData.MentorshipPetRealLevel);
    if (transaction)
        transaction->Append(statement);
    else
        CharacterDatabase.Execute(statement);
}

// Takes what is on record about a borrowed level off, once the character is standing at its own level again
void EverQuestMod::SaveCharacterAfterMentorshipForPlayer(Player* player)
{
    if (player == nullptr)
        return;

    // That record and the character row holding the level have to change together.  Taken off by itself, it left the row saying the borrowed level until the
    // next save, with nothing on record to put the real one back if the server went down before then.  So the character is saved here, in one transaction
    // with the record.  A character in the middle of a far teleport cannot be saved (Player::SaveToDB puts it off until the teleport is done), so that one
    // only has the record taken off, as does one that is not in the world
    if (player->IsInWorld() == true && player->IsBeingTeleportedFar() == false)
    {
        // As before a logout save, an equipment change still on its way to the database has to have landed before the character is saved
        WaitForPendingEquipmentStorageCommitForPlayer(player->GetGUID());

        CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
        AppendCharacterRowLockAnchor(transaction, player->GetGUID().GetCounter());
        player->SaveToDB(transaction, false, false);
        SaveMentorshipStateForPlayer(player, EQ_MENTORSHIP_ROLE_NONE, 0, 0, 0.0f, 0, 0, transaction);
        CharacterDatabase.CommitTransaction(transaction);
    }

    // Also written by itself, after that transaction.  It changes nothing when the transaction went in.  When it did not, the record must still come off, since
    // a later save would otherwise write the real level next to a record that says to put an older one back at the next login
    SaveMentorshipStateForPlayer(player, EQ_MENTORSHIP_ROLE_NONE, 0, 0, 0.0f, 0, 0);
}

void EverQuestMod::AwardBankedMentorshipProgressToPlayer(Player* player, float bankedProgress)
{
    if (player == nullptr)
        return;
    if (bankedProgress <= 0.0f)
    {
        if (player->GetSession() != nullptr)
            ChatHandler(player->GetSession()).SendSysMessage("Your apprenticeship ended without anything to show for it, since nothing was earned while it lasted.");
        return;
    }

    uint8 levelCap = GetLevelCapForExperienceAwards();
    uint8 startingLevel = player->GetLevel();
    uint8 newLevel = startingLevel;
    uint32 newExperience = player->GetUInt32Value(PLAYER_XP);
    float remainingProgress = bankedProgress;

    while (remainingProgress > 0.0f)
    {
        uint32 levelXPSpan = sObjectMgr->GetXPForLevel(newLevel);
        if (levelXPSpan == 0)
        {
            newExperience = 0;
            break;
        }

        float progressIntoLevel = static_cast<float>(newExperience) / static_cast<float>(levelXPSpan);
        if (progressIntoLevel > 1.0f)
            progressIntoLevel = 1.0f;
        float progressLeftInLevel = 1.0f - progressIntoLevel;

        if (remainingProgress < progressLeftInLevel)
        {
            newExperience = static_cast<uint32>(static_cast<float>(levelXPSpan) * (progressIntoLevel + remainingProgress));
            break;
        }

        // Already at the highest level experience is allowed to reach, so the bar stops one point short and the rest is dropped
        if (static_cast<uint32>(newLevel) >= static_cast<uint32>(levelCap))
        {
            newExperience = levelXPSpan - 1;
            break;
        }

        remainingProgress -= progressLeftInLevel;
        newExperience = 0;
        newLevel++;
    }

    // The core's own maximum level has no experience bar of its own
    if (newLevel >= static_cast<uint8>(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL)))
        newExperience = 0;

    if (newLevel != startingLevel)
        player->GiveLevel(newLevel);
    player->SetUInt32Value(PLAYER_XP, newExperience);

    if (player->GetSession() == nullptr)
        return;
    if (newLevel != startingLevel)
        ChatHandler(player->GetSession()).PSendSysMessage("Your apprenticeship earned you|cff00FF00 {:.2f} |rlevels, bringing you to level |cff00FF00{}|r!", bankedProgress, newLevel);
    else
        ChatHandler(player->GetSession()).PSendSysMessage("Your apprenticeship earned you|cff00FF00 {:.2f} |rlevels of experience!", bankedProgress);
}

void EverQuestMod::SendMentorshipStateToPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    // T1536: the ability page too.  Every start, end and borrowed level of a mentorship comes here, for each side, after its role has changed: an anchor's
    // bar never reports the LevelCap, and the borrowed level moves without a level change the page would hear of
    EverQuestAA->MarkAAStateChanged(player);

    EverQuestMentorshipState state;
    bool haveState = false;
    if (MentorshipStateCount.load() != 0)
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (stateIterator != MentorshipStatesByPlayerGUID.end())
        {
            state = stateIterator->second;
            haveState = true;
        }
    }

    // I hate how these look, TODO: Make this template better
    std::string addonMessage = fmt::format("EQMENTORSHIP\tSTATE\t{}\t{}\t{}\t{}\t{}\t{}",
        haveState == true ? state.Role : (uint8)EQ_MENTORSHIP_ROLE_NONE,
        haveState == true ? state.PartnerName : "",
        player->GetLevel(),
        (haveState == true && state.RealLevel != 0) ? state.RealLevel : player->GetLevel(),
        IsMentorshipEnabled() == true ? 1 : 0,
        ConfigMentorshipMinLevelGap < 2 ? 2 : ConfigMentorshipMinLevelGap);
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
    player->GetSession()->SendPacket(&data);
}

void EverQuestMod::SendMentorshipRequestPromptToPlayer(Player* player, const EverQuestMentorshipRequest& request)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    std::string addonMessage = fmt::format("EQMENTORSHIP\tREQUEST\t{}\t{}\t{}",
        request.RequesterName,
        request.RequesterRole,
        ConfigMentorshipRequestTimeoutInSec);
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_ADDON, nullptr, nullptr, addonMessage);
    player->GetSession()->SendPacket(&data);
}

void EverQuestMod::ReportMentorshipStatusToPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;
    ChatHandler handler(player->GetSession());
    if (MentorshipStateCount.load() == 0)
    {
        handler.SendSysMessage("You are not in a mentorship.");
        return;
    }

    EverQuestMentorshipState state;
    bool haveState = false;
    uint8 partnerLevel = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (stateIterator != MentorshipStatesByPlayerGUID.end())
        {
            state = stateIterator->second;
            haveState = true;
            // An anchor's partner stands at the level its tether last set (the partner's Player is another map's, so it is not read)
            unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator partnerIterator = MentorshipStatesByPlayerGUID.find(state.PartnerGUID);
            if (partnerIterator != MentorshipStatesByPlayerGUID.end() && partnerIterator->second.PartnerGUID == player->GetGUID())
                partnerLevel = partnerIterator->second.BorrowedLevel;
        }
    }
    if (haveState == false)
    {
        handler.SendSysMessage("You are not in a mentorship.");
        return;
    }

    if (state.Role == EQ_MENTORSHIP_ROLE_ANCHOR)
    {
        // The partner's own stored borrowed level (review L1), read under the lock above
        if (partnerLevel != 0)
            handler.PSendSysMessage("|cff00FF00{}|r is tethered to you, standing at level |cff00FF00{}|r.", state.PartnerName, uint32(partnerLevel));
        else
            handler.PSendSysMessage("|cff00FF00{}|r is tethered to you.", state.PartnerName);
        handler.SendSysMessage("Leaving the group or logging out ends it for both of you.");
        return;
    }

    if (state.Role == EQ_MENTORSHIP_ROLE_MENTOR)
    {
        handler.PSendSysMessage("You are mentoring |cff00FF00{}|r, standing at level |cff00FF00{}|r instead of your own level |cff00FF00{}|r.", state.PartnerName, player->GetLevel(), state.RealLevel);
        handler.SendSysMessage("You earn no experience while mentoring, and you keep pace one level above them.");
        return;
    }

    handler.PSendSysMessage("You are apprenticed to |cff00FF00{}|r, standing at level |cff00FF00{}|r instead of your own level |cff00FF00{}|r.", state.PartnerName, player->GetLevel(), state.RealLevel);
    handler.PSendSysMessage("Banked so far:|cff00FF00 {:.2f} |rlevels, paid out at level |cff00FF00{}|r when the apprenticeship ends.", state.BankedProgress, state.RealLevel);
}

bool EverQuestMod::RequestMentorshipForPlayer(Player* requester, Player* target, uint8 requestedRole)
{
    if (requester == nullptr || requester->GetSession() == nullptr)
        return false;
    ChatHandler handler(requester->GetSession());

    if (IsMentorshipEnabled() == false)
    {
        handler.SendSysMessage("Mentorship is turned off on this server.");
        return false;
    }
    if (requestedRole != EQ_MENTORSHIP_ROLE_MENTOR && requestedRole != EQ_MENTORSHIP_ROLE_APPRENTICE)
        return false;
    if (target == nullptr || target->GetSession() == nullptr || target == requester)
    {
        handler.SendSysMessage("Pick another character who is online to tether with.");
        return false;
    }

    Group* group = requester->GetGroup();
    if (group == nullptr || group->IsMember(target->GetGUID()) == false)
    {
        handler.PSendSysMessage("You have to be grouped with {} before you can tether to them.", target->GetName());
        return false;
    }
    if (requester->IsAlive() == false || target->IsAlive() == false)
    {
        handler.SendSysMessage("Both of you have to be alive to start a mentorship.");
        return false;
    }
    if (requester->IsInCombat() == true || target->IsInCombat() == true)
    {
        handler.SendSysMessage("Neither of you can be in combat to start a mentorship.");
        return false;
    }
    Map* requesterMap = requester->FindMap();
    Map* targetMap = target->FindMap();
    if ((requesterMap != nullptr && requesterMap->IsBattlegroundOrArena() == true) || (targetMap != nullptr && targetMap->IsBattlegroundOrArena() == true))
    {
        handler.SendSysMessage("A mentorship cannot be started in a battleground or arena.");
        return false;
    }
    // Another game's character (MergedWorlds' Ragnarok Online form, in Midgard) has that game's levels, so there's nothing to borrow
    if (IsInGameIdentityForm(requester) == true || IsInGameIdentityForm(target) == true)
    {
        handler.SendSysMessage("A mentorship cannot be started in Midgard.");
        return false;
    }
    // T799 (Lane CoH): a world that holds a level down makes GetLevel() its play level, which a tether would save as the real one, so none starts
    if (requester->IsWorldLevelClamped() == true || target->IsWorldLevelClamped() == true)
    {
        handler.SendSysMessage("A mentorship cannot be started while the world you are in holds either of your levels down.");
        return false;
    }
    if (GetMentorshipRoleForPlayerGUID(requester->GetGUID()) != EQ_MENTORSHIP_ROLE_NONE)
    {
        handler.SendSysMessage("You are already in a mentorship. End that one first.");
        return false;
    }
    if (GetMentorshipRoleForPlayerGUID(target->GetGUID()) != EQ_MENTORSHIP_ROLE_NONE)
    {
        handler.PSendSysMessage("{} is already in a mentorship.", target->GetName());
        return false;
    }

    uint32 requesterLevel = static_cast<uint32>(requester->GetLevel());
    uint32 targetLevel = static_cast<uint32>(target->GetLevel());
    uint32 minimumLevelGap = ConfigMentorshipMinLevelGap < 2 ? 2 : ConfigMentorshipMinLevelGap;

    if (requestedRole == EQ_MENTORSHIP_ROLE_MENTOR)
    {
        if (requesterLevel < targetLevel + minimumLevelGap)
        {
            handler.PSendSysMessage("You have to be at least {} levels above {} to mentor them.", minimumLevelGap, target->GetName());
            return false;
        }
    }
    else
    {
        if (targetLevel < requesterLevel + minimumLevelGap)
        {
            handler.PSendSysMessage("{} has to be at least {} levels above you before you can apprentice to them.", target->GetName(), minimumLevelGap);
            return false;
        }
    }

    EverQuestMentorshipRequest request;
    request.RequesterGUID = requester->GetGUID();
    request.RequesterName = requester->GetName();
    request.RequesterRole = requestedRole;
    request.ExpiresAtUnixTime = static_cast<time_t>(GameTime::GetGameTime().count()) + static_cast<time_t>(ConfigMentorshipRequestTimeoutInSec);
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        MentorshipRequestsByTargetGUID[target->GetGUID()] = request;
    }

    if (requestedRole == EQ_MENTORSHIP_ROLE_MENTOR)
    {
        handler.PSendSysMessage("You asked |cff00FF00{}|r to let you mentor them. They have {} seconds to accept.", target->GetName(), ConfigMentorshipRequestTimeoutInSec);
        ChatHandler(target->GetSession()).PSendSysMessage("|cff00FF00{}|r wants to mentor you, dropping to one level above you so you can adventure together.", requester->GetName());
    }
    else
    {
        handler.PSendSysMessage("You asked |cff00FF00{}|r to take you on as an apprentice. They have {} seconds to accept.", target->GetName(), ConfigMentorshipRequestTimeoutInSec);
        ChatHandler(target->GetSession()).PSendSysMessage("|cff00FF00{}|r wants to apprentice to you, rising to one level below you and earning at your pace.", requester->GetName());
    }
    SendMentorshipRequestPromptToPlayer(target, request);
    return true;
}

void EverQuestMod::DeclineMentorshipRequestForPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    EverQuestMentorshipRequest request;
    bool haveRequest = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipRequest>::const_iterator requestIterator = MentorshipRequestsByTargetGUID.find(player->GetGUID());
        if (requestIterator != MentorshipRequestsByTargetGUID.end())
        {
            request = requestIterator->second;
            haveRequest = true;
            MentorshipRequestsByTargetGUID.erase(player->GetGUID());
        }
    }
    if (haveRequest == false)
    {
        ChatHandler(player->GetSession()).SendSysMessage("Nobody has offered you a mentorship.");
        return;
    }

    ChatHandler(player->GetSession()).PSendSysMessage("You turned down |cff00FF00{}|r.", request.RequesterName);
    Player* requester = ObjectAccessor::FindConnectedPlayer(request.RequesterGUID);
    if (requester != nullptr && requester->GetSession() != nullptr)
        ChatHandler(requester->GetSession()).PSendSysMessage("|cff00FF00{}|r turned down your mentorship offer.", player->GetName());
}

void EverQuestMod::ClearMentorshipRequestsInvolvingPlayerGUID(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    MentorshipRequestsByTargetGUID.erase(playerGUID);
    unordered_map<ObjectGuid, EverQuestMentorshipRequest>::iterator requestIterator = MentorshipRequestsByTargetGUID.begin();
    while (requestIterator != MentorshipRequestsByTargetGUID.end())
    {
        if (requestIterator->second.RequesterGUID == playerGUID)
            requestIterator = MentorshipRequestsByTargetGUID.erase(requestIterator);
        else
            ++requestIterator;
    }
}

void EverQuestMod::AcceptMentorshipRequestForPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;
    ChatHandler handler(player->GetSession());

    // Refused before anything else while mentorship is off (MW-DEV TODO T2; the default since stage 3b-1), so no level is ever borrowed
    if (IsMentorshipEnabled() == false)
    {
        handler.SendSysMessage("Mentorship is turned off on this server.");
        return;
    }

    EverQuestMentorshipRequest request;
    bool haveRequest = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipRequest>::const_iterator requestIterator = MentorshipRequestsByTargetGUID.find(player->GetGUID());
        if (requestIterator != MentorshipRequestsByTargetGUID.end())
        {
            request = requestIterator->second;
            haveRequest = true;
            MentorshipRequestsByTargetGUID.erase(player->GetGUID());
        }
    }
    if (haveRequest == false)
    {
        handler.SendSysMessage("Nobody has offered you a mentorship.");
        return;
    }
    if (request.ExpiresAtUnixTime < static_cast<time_t>(GameTime::GetGameTime().count()))
    {
        handler.PSendSysMessage("The offer from {} already expired.", request.RequesterName);
        return;
    }

    Player* adjustedPlayer = ObjectAccessor::FindConnectedPlayer(request.RequesterGUID);
    if (adjustedPlayer == nullptr || adjustedPlayer->GetSession() == nullptr)
    {
        handler.PSendSysMessage("{} is no longer online.", request.RequesterName);
        return;
    }
    ChatHandler adjustedHandler(adjustedPlayer->GetSession());

    Group* group = player->GetGroup();
    if (group == nullptr || group->IsMember(adjustedPlayer->GetGUID()) == false)
    {
        handler.PSendSysMessage("You are not grouped with {} any more.", adjustedPlayer->GetName());
        return;
    }
    if (player->IsAlive() == false || adjustedPlayer->IsAlive() == false)
    {
        handler.SendSysMessage("Both of you have to be alive to start a mentorship.");
        return;
    }
    if (player->IsInCombat() == true || adjustedPlayer->IsInCombat() == true)
    {
        handler.SendSysMessage("Neither of you can be in combat to start a mentorship.");
        return;
    }
    // Either of them may have gone into another game's character (the Ragnarok Online form, in Midgard) since the offer
    if (IsInGameIdentityForm(player) == true || IsInGameIdentityForm(adjustedPlayer) == true)
    {
        handler.SendSysMessage("A mentorship cannot be started in Midgard.");
        return;
    }
    // T799 (Lane CoH): either of them may have gone into a world that holds their level down since the offer
    if (player->IsWorldLevelClamped() == true || adjustedPlayer->IsWorldLevelClamped() == true)
    {
        handler.SendSysMessage("A mentorship cannot be started while the world you are in holds either of your levels down.");
        adjustedHandler.SendSysMessage("A mentorship cannot be started while the world you are in holds either of your levels down.");
        return;
    }
    if (GetMentorshipRoleForPlayerGUID(player->GetGUID()) != EQ_MENTORSHIP_ROLE_NONE || GetMentorshipRoleForPlayerGUID(adjustedPlayer->GetGUID()) != EQ_MENTORSHIP_ROLE_NONE)
    {
        handler.SendSysMessage("One of you is already in a mentorship.");
        return;
    }

    uint8 adjustedRole = request.RequesterRole;
    uint32 anchorLevel = static_cast<uint32>(player->GetLevel());
    uint32 realLevel = static_cast<uint32>(adjustedPlayer->GetLevel());
    uint32 minimumLevelGap = ConfigMentorshipMinLevelGap < 2 ? 2 : ConfigMentorshipMinLevelGap;
    uint32 adjustedLevel = 0;

    if (adjustedRole == EQ_MENTORSHIP_ROLE_MENTOR)
    {
        if (realLevel < anchorLevel + minimumLevelGap)
        {
            handler.SendSysMessage("The level difference is no longer big enough for a mentorship.");
            adjustedHandler.SendSysMessage("The level difference is no longer big enough for a mentorship.");
            return;
        }
        adjustedLevel = anchorLevel + 1;
    }
    else if (adjustedRole == EQ_MENTORSHIP_ROLE_APPRENTICE)
    {
        if (anchorLevel < realLevel + minimumLevelGap)
        {
            handler.SendSysMessage("The level difference is no longer big enough for an apprenticeship.");
            adjustedHandler.SendSysMessage("The level difference is no longer big enough for an apprenticeship.");
            return;
        }
        adjustedLevel = anchorLevel - 1;
    }
    else
        return;

    if (adjustedLevel == 0 || adjustedLevel > static_cast<uint32>(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL)))
    {
        handler.SendSysMessage("That mentorship would need a level this server does not allow.");
        adjustedHandler.SendSysMessage("That mentorship would need a level this server does not allow.");
        return;
    }

    uint32 realExperience = adjustedPlayer->GetUInt32Value(PLAYER_XP);
    uint32 anchorExperience = player->GetUInt32Value(PLAYER_XP);

    EverQuestMentorshipState adjustedState;
    adjustedState.PartnerGUID = player->GetGUID();
    adjustedState.PartnerName = player->GetName();
    adjustedState.Role = adjustedRole;
    adjustedState.RealLevel = static_cast<uint8>(realLevel);
    adjustedState.RealExperience = realExperience;
    adjustedState.AnchorStartProgress = GetLevelProgressFromLevelAndExperience(static_cast<uint8>(anchorLevel), anchorExperience);
    adjustedState.AnchorLevel = static_cast<uint8>(anchorLevel);
    adjustedState.AnchorExperience = anchorExperience;
    adjustedState.RestoreNoExperienceFlag = adjustedPlayer->HasPlayerFlag(PLAYER_FLAGS_NO_XP_GAIN);
    GetHunterPetToRestoreAfterMentorshipForPlayer(adjustedPlayer, adjustedState.PetNumber, adjustedState.PetRealLevel);

    EverQuestMentorshipState anchorState;
    anchorState.PartnerGUID = adjustedPlayer->GetGUID();
    anchorState.PartnerName = adjustedPlayer->GetName();
    anchorState.Role = EQ_MENTORSHIP_ROLE_ANCHOR;
    anchorState.AnchorLevel = static_cast<uint8>(anchorLevel);
    anchorState.AnchorExperience = anchorExperience;

    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        MentorshipStatesByPlayerGUID[adjustedPlayer->GetGUID()] = adjustedState;
        MentorshipStatesByPlayerGUID[player->GetGUID()] = anchorState;
        MentorshipRequestsByTargetGUID.erase(adjustedPlayer->GetGUID());
        MentorshipStateCount.store(static_cast<uint32>(MentorshipStatesByPlayerGUID.size()));
    }

    // Written before the level actually moves, so a server that goes down in between still knows what to put back
    SaveMentorshipStateForPlayer(adjustedPlayer, adjustedRole, static_cast<uint8>(realLevel), realExperience, 0.0f, adjustedState.PetNumber, adjustedState.PetRealLevel);

    adjustedPlayer->SetPlayerFlag(PLAYER_FLAGS_NO_XP_GAIN);
    ApplyMentorshipLevelForPlayer(adjustedPlayer, static_cast<uint8>(adjustedLevel));
    adjustedPlayer->SetUInt32Value(PLAYER_XP, 0);
    ApplyMentorshipAuraForPlayer(adjustedPlayer, adjustedRole);

    if (adjustedRole == EQ_MENTORSHIP_ROLE_MENTOR)
    {
        adjustedHandler.PSendSysMessage("You are now mentoring |cff00FF00{}|r. You stand at level |cff00FF00{}|r until it ends, you earn no experience, and your own level |cff00FF00{}|r is waiting for you.", player->GetName(), adjustedLevel, realLevel);
        handler.PSendSysMessage("|cff00FF00{}|r is now mentoring you at level |cff00FF00{}|r.", adjustedPlayer->GetName(), adjustedLevel);
    }
    else
    {
        adjustedHandler.PSendSysMessage("You are now apprenticed to |cff00FF00{}|r. You stand at level |cff00FF00{}|r until it ends, and everything they earn is banked for your own level |cff00FF00{}|r.", player->GetName(), adjustedLevel, realLevel);
        handler.PSendSysMessage("|cff00FF00{}|r is now your apprentice at level |cff00FF00{}|r.", adjustedPlayer->GetName(), adjustedLevel);
    }

    // A trainer or gossip window that was already open when this started would otherwise stay up looking usable
    CloseGossipMenuFor(adjustedPlayer);

    SendMentorshipStateToPlayer(adjustedPlayer);
    SendMentorshipStateToPlayer(player);
}

void EverQuestMod::EndMentorshipForPlayer(Player* player, const string& reason, bool tellPartner)
{
    if (player == nullptr)
        return;

    EverQuestMentorshipState state;
    bool haveState = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        MentorshipRequestsByTargetGUID.erase(player->GetGUID());
        unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (stateIterator != MentorshipStatesByPlayerGUID.end())
        {
            state = stateIterator->second;
            haveState = true;
            MentorshipStatesByPlayerGUID.erase(player->GetGUID());
            MentorshipStateCount.store(static_cast<uint32>(MentorshipStatesByPlayerGUID.size()));
        }
        if (haveState == true && tellPartner == true)
        {
            unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator partnerStateIterator = MentorshipStatesByPlayerGUID.find(state.PartnerGUID);
            if (partnerStateIterator != MentorshipStatesByPlayerGUID.end() && partnerStateIterator->second.PartnerGUID == player->GetGUID())
            {
                partnerStateIterator->second.EndRequested = true;
                partnerStateIterator->second.EndReason = reason;
            }
        }
    }
    if (haveState == false)
        return;

    RemoveMentorshipAurasFromPlayer(player);

    std::string reasonSuffix = reason.empty() == true ? "." : (" (" + reason + ").");
    if (state.Role == EQ_MENTORSHIP_ROLE_ANCHOR)
    {
        if (player->GetSession() != nullptr)
            ChatHandler(player->GetSession()).PSendSysMessage("Your mentorship with |cff00FF00{}|r has ended{}", state.PartnerName, reasonSuffix);
        SendMentorshipStateToPlayer(player);
        return;
    }

    // The borrowed level goes back first, so nothing can save this character while it is still set at it
    if (state.RestoreNoExperienceFlag == false)
        player->RemovePlayerFlag(PLAYER_FLAGS_NO_XP_GAIN);
    if (state.RealLevel != 0)
    {
        // T799: a world clamp that engaged during the tether took the borrowed level as the real one it keeps, and while it holds, the level put back
        // below would not replace that.  It comes off first (the controller cache still answers OnPlayerGetOwnLevel with the real level meanwhile), and
        // its own check works the clamp out again from the real level at the next update
        if (player->IsWorldLevelClamped() == true)
            player->LiftWorldLevelClamp();
        ApplyMentorshipLevelForPlayer(player, state.RealLevel);
        player->SetUInt32Value(PLAYER_XP, state.RealExperience);
        RebuildLevelDerivedStateAfterMentorshipForPlayer(player);

        // The owner is back, so the pet that came down with them has to be put back too
        RestorePetLevelAfterMentorshipForPlayer(player, state.PetNumber, state.PetRealLevel);
    }

    // Nothing from here on may take this character for one still standing at a borrowed level.  What the database has on record comes off further down, with the save
    SetMentorshipStateInControllerDataForPlayer(player, EQ_MENTORSHIP_ROLE_NONE, 0, 0, 0.0f, 0, 0);

    if (player->GetSession() != nullptr)
        ChatHandler(player->GetSession()).PSendSysMessage("Your mentorship with |cff00FF00{}|r has ended{} You are back to level |cff00FF00{}|r.", state.PartnerName, reasonSuffix, player->GetLevel());

    // Only ever paid onto the real level.  Skipped when there was no real level to go back to, so a damaged row cannot hand out levels while the character is still set at a borrowed one
    if (state.Role == EQ_MENTORSHIP_ROLE_APPRENTICE && state.RealLevel != 0)
        AwardBankedMentorshipProgressToPlayer(player, state.BankedProgress);

    // Saved with what was just paid out, so the record is never off while the character row still says the borrowed level
    SaveCharacterAfterMentorshipForPlayer(player);

    SendMentorshipStateToPlayer(player);
}

void EverQuestMod::UpdateMentorshipForPlayer(Player* player, uint32 diffInMS)
{
    if (player == nullptr || MentorshipStateCount.load() == 0)
        return;

    EverQuestMentorshipState state;
    uint32 questStarterItemToReturn = 0;
    bool recheckIsDue = false;
    bool endRequested = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator stateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (stateIterator == MentorshipStatesByPlayerGUID.end())
            return;
        endRequested = stateIterator->second.EndRequested;
        questStarterItemToReturn = stateIterator->second.PendingQuestStarterItemEntry;
        stateIterator->second.PendingQuestStarterItemEntry = 0;
        stateIterator->second.RecheckTimerInMS += diffInMS;
        if (stateIterator->second.RecheckTimerInMS >= EQ_MENTORSHIP_RECHECK_INTERVAL_IN_MS)
        {
            stateIterator->second.RecheckTimerInMS = 0;
            recheckIsDue = true;
            state = stateIterator->second;
        }
    }

    // A refused quest that came from an item had that item destroyed out from under it, so it goes back first
    if (questStarterItemToReturn != 0)
        ReturnRefusedQuestStarterItemToPlayer(player, questStarterItemToReturn);

    // T799 (Lane CoH): a world clamp that engaged on this side ends the tether at once (no module hook sees the clamp engage, which the core works out
    // after OnPlayerUpdate, so this is the next update after it).  Ended through the clean path, which lifts the clamp before the real level goes
    // back; the partner's side ends at its own next update.  Not when the partner already ended it (their reason is the one shown)
    if (endRequested == false && player->IsWorldLevelClamped() == true)
    {
        EndMentorshipForPlayer(player, "the world you are in holds your level down", true);
        return;
    }

    if (recheckIsDue == false)
        return;

    // The partner already unwound their half and left the reason behind
    if (state.EndRequested == true)
    {
        EndMentorshipForPlayer(player, state.EndReason, false);
        return;
    }

    // The partner's record disappearing is how their logout reaches this side
    bool partnerStillTethered = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::const_iterator partnerStateIterator = MentorshipStatesByPlayerGUID.find(state.PartnerGUID);
        partnerStillTethered = partnerStateIterator != MentorshipStatesByPlayerGUID.end() && partnerStateIterator->second.PartnerGUID == player->GetGUID();
    }
    if (partnerStillTethered == false)
    {
        EndMentorshipForPlayer(player, "your partner is no longer online", false);
        return;
    }

    Group* group = player->GetGroup();
    if (group == nullptr || group->IsMember(state.PartnerGUID) == false)
    {
        EndMentorshipForPlayer(player, "you are no longer grouped together", true);
        return;
    }

    // Brackets there are picked off the level being stood at, and a borrowed one arrives with gear and abilities that do not belong to it
    Map* playerMap = player->FindMap();
    if (playerMap != nullptr && playerMap->IsBattlegroundOrArena() == true)
    {
        EndMentorshipForPlayer(player, "a mentorship cannot be carried into a battleground or arena", true);
        return;
    }

    // Anchors handle publishing
    if (state.Role == EQ_MENTORSHIP_ROLE_ANCHOR)
    {
        uint8 anchorLevel = player->GetLevel();
        uint32 anchorExperience = player->GetUInt32Value(PLAYER_XP);

        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator ownStateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (ownStateIterator == MentorshipStatesByPlayerGUID.end())
            return;
        ownStateIterator->second.AnchorLevel = anchorLevel;
        ownStateIterator->second.AnchorExperience = anchorExperience;

        unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator partnerStateIterator = MentorshipStatesByPlayerGUID.find(state.PartnerGUID);
        if (partnerStateIterator != MentorshipStatesByPlayerGUID.end() && partnerStateIterator->second.PartnerGUID == player->GetGUID())
        {
            partnerStateIterator->second.AnchorLevel = anchorLevel;
            partnerStateIterator->second.AnchorExperience = anchorExperience;
        }
        return;
    }

    // Nothing to keep pace with until the anchor has published at least once
    if (state.AnchorLevel == 0)
        return;

    uint32 anchorLevel = static_cast<uint32>(state.AnchorLevel);
    uint32 realLevel = static_cast<uint32>(state.RealLevel);
    uint32 desiredLevel = 0;

    if (state.Role == EQ_MENTORSHIP_ROLE_MENTOR)
    {
        // A mentor stands one level above the character they are helping, and steps aside once that stops being a step down
        if (anchorLevel + 1 >= realLevel)
        {
            EndMentorshipForPlayer(player, "the character you were mentoring reached your own level", true);
            return;
        }
        desiredLevel = anchorLevel + 1;
    }
    else
    {
        // An apprentice stands one level below the character carrying them, and steps aside once that stops being a step up
        if (anchorLevel <= realLevel + 1)
        {
            EndMentorshipForPlayer(player, "you caught up to the character carrying you", true);
            return;
        }
        desiredLevel = anchorLevel - 1;
    }

    if (static_cast<uint32>(player->GetLevel()) != desiredLevel)
    {
        ApplyMentorshipLevelForPlayer(player, static_cast<uint8>(desiredLevel));

        // Restore HP on level up
        if (state.Role == EQ_MENTORSHIP_ROLE_MENTOR && player->IsAlive() == true)
            player->SetFullHealth();

        if (player->GetSession() != nullptr)
            ChatHandler(player->GetSession()).PSendSysMessage("Keeping pace with |cff00FF00{}|r, you now stand at level |cff00FF00{}|r.", state.PartnerName, desiredLevel);
        SendMentorshipStateToPlayer(player);
    }

    if (state.Role != EQ_MENTORSHIP_ROLE_APPRENTICE)
        return;

    // Everything the anchor made since the tether started, counted in levels rather than raw experience so it lands the same whether it is paid out at level 6 or level 60
    float bankedProgress = GetLevelProgressFromLevelAndExperience(state.AnchorLevel, state.AnchorExperience) - state.AnchorStartProgress;
    if (bankedProgress < 0.0f)
        bankedProgress = 0.0f;
    if (state.AnchorCappedExperience > 0)
    {
        uint32 cappedLevelXPSpan = GetExperienceSpanForLevelOrNearestBelow(state.AnchorLevel);
        if (cappedLevelXPSpan > 0)
            bankedProgress += static_cast<float>(state.AnchorCappedExperience) / static_cast<float>(cappedLevelXPSpan);
    }

    // Show that pace on the apprentice's own bar, so a borrowed level does not look frozen
    uint32 adjustedLevelXPSpan = sObjectMgr->GetXPForLevel(player->GetLevel());
    if (adjustedLevelXPSpan > 0)
    {
        float pacedFraction = bankedProgress - std::floor(bankedProgress);
        if (pacedFraction < 0.0f)
            pacedFraction = 0.0f;
        if (pacedFraction > 0.999f)
            pacedFraction = 0.999f;
        player->SetUInt32Value(PLAYER_XP, static_cast<uint32>(static_cast<float>(adjustedLevelXPSpan) * pacedFraction));
    }

    bool saveBankedProgress = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        unordered_map<ObjectGuid, EverQuestMentorshipState>::iterator ownStateIterator = MentorshipStatesByPlayerGUID.find(player->GetGUID());
        if (ownStateIterator == MentorshipStatesByPlayerGUID.end())
            return;
        ownStateIterator->second.BankedProgress = bankedProgress;
        ownStateIterator->second.SaveTimerInMS += EQ_MENTORSHIP_RECHECK_INTERVAL_IN_MS;
        if (ownStateIterator->second.SaveTimerInMS >= EQ_MENTORSHIP_BANK_SAVE_INTERVAL_IN_MS)
        {
            ownStateIterator->second.SaveTimerInMS = 0;
            if (ownStateIterator->second.SavedBankedProgress != bankedProgress)
            {
                ownStateIterator->second.SavedBankedProgress = bankedProgress;
                saveBankedProgress = true;
            }
        }
    }
    if (saveBankedProgress == true)
        SaveMentorshipStateForPlayer(player, state.Role, state.RealLevel, state.RealExperience, bankedProgress, state.PetNumber, state.PetRealLevel);
}

bool EverQuestMod::HasPendingMentorshipLevelRestoreForPlayer(Player* player)
{
    if (player == nullptr)
        return false;
    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);
    if (controllerData == nullptr)
        return false;
    return controllerData->MentorshipRole != EQ_MENTORSHIP_ROLE_NONE && controllerData->MentorshipRealLevel != 0;
}

void EverQuestMod::AdjustTalentPointsForHeldLevel(Player const* player, uint32& talentPointsForLevel)
{
    if (player == nullptr)
        return;

    uint8 standingLevel = player->GetLevel();
    uint8 talentLevel = standingLevel;

    // Only a character being loaded is read from the database for this.  Anywhere else the data is already held for any character that has logged in, and one that
    // has not (a character still being created) has nothing on record to find
    bool isPlayerLoading = player->GetSession() != nullptr && player->GetSession()->PlayerLoading() == true;
    EverQuestPlayerControllerData* controllerData = nullptr;
    if (isPlayerLoading == true)
        controllerData = GetOrLoadActivePlayerClassControllerData(const_cast<Player*>(player));
    else
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto controllerDataIt = ActivePlayerClassControllerDataByGUID.find(player->GetGUID());
        if (controllerDataIt != ActivePlayerClassControllerDataByGUID.end())
            controllerData = &controllerDataIt->second;
    }

    // Talent points should never be borrowed from a mentorship
    uint8 realLevel = 0;
    if (TryGetMentorshipRealLevelForPlayer(player, realLevel) == true)
        talentLevel = realLevel;
    else if (isPlayerLoading == true)
    {
        // No live tether, so the only remaining case is a character still being loaded at a level a crash left it saved at
        if (controllerData != nullptr && controllerData->MentorshipRole != EQ_MENTORSHIP_ROLE_NONE && controllerData->MentorshipRealLevel != 0)
            talentLevel = controllerData->MentorshipRealLevel;
    }

    // Levels lost to death do not take talent points with them, so they keep being counted from the highest level held until it is earned back.
    // This is laid over the real level rather than the standing one, so it reads the same inside a mentorship as outside of one.  The level is the
    // Primary's, held on its class record (stage 3b-1, TODO T29), so a change of secondary class never loses it
    uint8 heldTalentLevel = player->GetClassSet().loaded == true ? player->GetClassTalentHoldLevel() : 0;
    if (ConfigExpLossOnDeathKeepTalentPoints == true && heldTalentLevel > talentLevel)
        talentLevel = heldTalentLevel;

    if (talentLevel == standingLevel)
        return;

    // Mirrors the base talent formula in Player::CalculateTalentsPoints, applied as a difference so any bonus points the core added on top are kept
    int32 heldBasePoints = talentLevel < 10 ? 0 : (int32)talentLevel - 9;
    int32 standingBasePoints = standingLevel < 10 ? 0 : (int32)standingLevel - 9;
    int32 adjustedPoints = (int32)talentPointsForLevel + (heldBasePoints - standingBasePoints);
    talentPointsForLevel = adjustedPoints < 0 ? 0 : (uint32)adjustedPoints;
}

void EverQuestMod::AdjustPetTalentPointsForHeldLevel(Pet* pet, uint8 level, uint8& talentPointsForLevel)
{
    // Pet::InitTalentForLevel wipes every pet talent the moment more are spent than the standing level allows, so a hunter pet dragged down with a mentor
    // (or only brought back to owner-5 by Pet::SynchronizeLevelWithOwner before RestorePetLevelAfterMentorshipForPlayer finishes the job) would lose its whole build.
    // The pet's talent points are therefore held at the level it really stands at, which also stops an apprentice's raised pet from spending points it never earned
    if (pet == nullptr || pet->getPetType() != HUNTER_PET || pet->GetCharmInfo() == nullptr)
        return;
    uint32 petNumber = pet->GetCharmInfo()->GetPetNumber();
    if (petNumber == 0)
        return;
    Player* owner = pet->GetOwner();
    if (owner == nullptr)
        return;

    // The controller data is written before the level moves and cleared only after the pet has been put back, so it covers the whole window, including a pet loaded after a crash left it saved at the borrowed level
    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(owner);
    if (controllerData == nullptr)
        return;
    uint8 talentLevel = level;
    bool isOwnerInMentorship = controllerData->MentorshipRole != EQ_MENTORSHIP_ROLE_NONE;
    if (isOwnerInMentorship == true && controllerData->MentorshipPetNumber == petNumber && controllerData->MentorshipPetRealLevel != 0)
        talentLevel = controllerData->MentorshipPetRealLevel;

    // A pet pulled down by its owner losing levels to death keeps counting from the level it stood at, the same as the owner does.  It only levels back on its own experience,
    // well after the owner has, so it is held for as long as the pet is short of that level and let go the first time it is seen standing at it again
    if (ConfigExpLossOnDeathKeepTalentPoints == true)
    {
        uint8 deathTalentLevel = GetDeathPetTalentLevelForPetNumber(petNumber);
        if (deathTalentLevel > talentLevel)
            talentLevel = deathTalentLevel;
        else if (deathTalentLevel != 0 && isOwnerInMentorship == false)
            ClearDeathPetTalentLevelForPetNumber(petNumber);
    }

    if (talentLevel == level)
        return;

    // Mirrors the base pet talent formula in Pet::GetMaxTalentPointsForLevel, applied as a difference so points from owner auras (Beast Mastery) are kept
    int32 heldBasePoints = talentLevel >= 20 ? ((int32)talentLevel - 16) / 4 : 0;
    int32 standingBasePoints = level >= 20 ? ((int32)level - 16) / 4 : 0;
    int32 adjustedPoints = (int32)talentPointsForLevel + (heldBasePoints - standingBasePoints);
    talentPointsForLevel = adjustedPoints < 0 ? 0 : (adjustedPoints > 255 ? 255 : (uint8)adjustedPoints);
}

uint8 EverQuestMod::GetEarnedLevelForPlayer(Player* player)
{
    if (player == nullptr)
        return 0;

    uint8 realLevel = 0;
    if (TryGetMentorshipRealLevelForPlayer(player, realLevel) == true)
        return realLevel;

    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);
    if (controllerData != nullptr && controllerData->MentorshipRole != EQ_MENTORSHIP_ROLE_NONE && controllerData->MentorshipRealLevel != 0)
        return controllerData->MentorshipRealLevel;

    // The Primary's own level (the core's: in a game identity form the unit's level is the form's)
    if (player->GetClassSet().loaded == true && player->GetClassRealLevel(MW_CLASS_SLOT_PRIMARY) != 0)
        return player->GetClassRealLevel(MW_CLASS_SLOT_PRIMARY);
    return player->GetLevel();
}

void EverQuestMod::RebuildLevelDerivedStateAfterMentorshipForPlayer(Player* player)
{
    if (player == nullptr)
        return;

    player->InitTalentForLevel();
    player->InitGlyphsForLevel();
    player->InitTaxiNodesForLevel();
    player->UpdateSkillsForLevel();

    // MW-DEV stage 6 chunk 6.5 (W7, TODO T66): coming back down off a borrowed level, a skill that goes by level is held by the core to the real
    // level's maximum (it shows and counts the lower of its trained value and the maximum, Player::IsSkillHeldToMax), so what an apprentice ground
    // out at the borrowed level no longer counts.  Its trained value is kept and shows again as the character's own level reaches it.  This used to
    // cut the value itself to the maximum, which now would also take away what another class of the character had trained: nothing is cut
}

void EverQuestMod::RestoreMentorshipStateOnLoginForPlayer(Player* player)
{
    if (player == nullptr)
        return;

    EverQuestPlayerControllerData* controllerData = GetOrLoadActivePlayerClassControllerData(player);
    if (controllerData == nullptr || controllerData->MentorshipRole == EQ_MENTORSHIP_ROLE_NONE)
        return;

    uint8 role = controllerData->MentorshipRole;
    uint8 realLevel = controllerData->MentorshipRealLevel;
    uint32 realExperience = controllerData->MentorshipRealExperience;
    float bankedProgress = controllerData->MentorshipBankedProgress;
    uint32 petNumber = controllerData->MentorshipPetNumber;
    uint8 petRealLevel = controllerData->MentorshipPetRealLevel;

    RemoveMentorshipAurasFromPlayer(player);
    player->RemovePlayerFlag(PLAYER_FLAGS_NO_XP_GAIN);
    if (realLevel != 0)
    {
        ApplyMentorshipLevelForPlayer(player, realLevel);
        player->SetUInt32Value(PLAYER_XP, realExperience);

        // Player::LoadFromDB already rebuilt talents, glyph slots, taxi nodes and skill caps from the borrowed level this character was saved at, so all four have to be rebuilt again now that the real level is back
        RebuildLevelDerivedStateAfterMentorshipForPlayer(player);

        // Player::LoadPet runs before this, so a pet that was out is already loaded and standing at the borrowed level it was saved at.  One that is not out is put back in the stable entry and the row instead
        RestorePetLevelAfterMentorshipForPlayer(player, petNumber, petRealLevel);
    }
    SetMentorshipStateInControllerDataForPlayer(player, EQ_MENTORSHIP_ROLE_NONE, 0, 0, 0.0f, 0, 0);

    if (player->GetSession() != nullptr)
        ChatHandler(player->GetSession()).PSendSysMessage("Your mentorship did not end cleanly, so you have been put back to level |cff00FF00{}|r.", realLevel);

    // Same rule as the clean end: the bank is only ever paid onto the real level
    if (role == EQ_MENTORSHIP_ROLE_APPRENTICE && realLevel != 0)
        AwardBankedMentorshipProgressToPlayer(player, bankedProgress);

    // And the same save as the clean end, so going down a second time before the next save does not leave the borrowed level with nothing on record to undo it
    SaveCharacterAfterMentorshipForPlayer(player);
}
