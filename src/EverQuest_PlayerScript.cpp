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

#include "Chat.h"
#include "Group.h"
#include "MWCharacterService.h"
#include "MWExperience.h"
#include "ObjectAccessor.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "ReputationMgr.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellMgr.h"
#include "QuestDef.h"
#include "WhoListCacheMgr.h"
#include "World.h"
#include "WorldSession.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"

#include <list>
#include <map>
#include <vector>

using namespace std;

class EverQuest_PlayerScript : public PlayerScript
{
public:
    EverQuest_PlayerScript() : PlayerScript("EverQuest_PlayerScript") {}

    Optional<bool> OnPlayerIsClass(Player const* player, Classes playerClass, ClassContext context) override
    {
        if (EverQuest->IsEnabled == false)
            return std::nullopt;

        // MW-DEV chunk 24-P2a (T306): no answer for CLASS_CONTEXT_PET any more.  An EQ pet is permanent through the class that owns it (the core's
        // Pet::ResolveMWClassOwner stamp: a seated class's spell, or the Norrath class handler's GetPetOwnerClass), not through a Warlock or Death Knight
        // answer to every owner

        // Allows for non-rogues to pick pocket.  MW-DEV stage 5b (chunk 5b.2): by the class list and the active WoW classes, never the class byte (a Monk on
        // the Rogue's stand-in byte does not have the EverQuest Rogue).  IsClass is asked on the thread that runs the player: its own set, no lock
        if (context == CLASS_CONTEXT_ABILITY && playerClass == CLASS_ROGUE && EverQuest->DoesPlayerHaveEQClassOfWOWClass(const_cast<Player*>(player), CLASS_ROGUE) == true)
            return true;

        return std::nullopt;
    }

    void OnPlayerBeforeGuardianInitStatsForLevel(Player* /*player*/, Guardian* /*guardian*/, CreatureTemplate const* cinfo, PetType& petType) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (cinfo == nullptr)
            return;
        if (EverQuest->HasPetDataForCreatureTemplateID(cinfo->Entry) == true)
            petType = SUMMON_PET;
    }

    void OnPlayerAfterUpdateMaxHealth(Player* /*player*/, float& value) override
    {
        // EQ items can carry negative HP, and the core casts this straight to uint32, so a total below zero would wrap to ~4 billion max health
        if (value < 1.0f)
            value = 1.0f;
    }

    void OnPlayerAfterUpdateMaxPower(Player* /*player*/, Powers& /*power*/, float& value) override
    {
        // Same wrap as health, reachable by a character with little base mana wearing negative mana items (a power no active class uses never
        // gets here: the core gives it maximum 0, power step P4)
        if (value < 0.0f)
            value = 0.0f;
    }

    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (killer == nullptr || killed == nullptr)
            return;

        // TAKP fires both its 'KilledPC' and 'Killed' emote events when an NPC kills a player, and the converter folds those together into KilledPC
        if (killer->IsPet() == false && killer->IsControlledByPlayer() == false)
            EverQuest->DoCreatureEmoteEvent(killer, EQ_CREATURE_EMOTE_EVENT_KILLEDPC, killed);
    }

    bool OnPlayerCanEquipItem(Player* player, uint8 slot, uint16& /*dest*/, Item* pItem, bool swap, bool not_loading) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        // Don't strip already-equipped items
        if (not_loading == false)
            return true;
        if (pItem == nullptr)
            return true;

        // Don't allow apprentice characters wear things they shouldn't
        uint8 mentorshipRealLevel = 0;
        if (EverQuest->TryGetMentorshipRealLevelForPlayer(player, mentorshipRealLevel) == true)
        {
            ItemTemplate const* itemTemplate = pItem->GetTemplate();
            if (itemTemplate != nullptr && itemTemplate->RequiredLevel > mentorshipRealLevel)
            {
                ChatHandler(player->GetSession()).PSendSysMessage("You cannot equip that while tethered. Your own level is {}, and it needs level {}.", mentorshipRealLevel, itemTemplate->RequiredLevel);
                return false;
            }
        }

        // A lore item can't be worn in two slots at once by having another of its slotshift versions on too
        // MW-DEV stage 8 chunk 8.5b: a Face or Arms item going into its group's place (19, 20: no stock slot) replaces the item in effect there
        uint8 replacedEquipSlot = NULL_SLOT;
        if (swap == true && pItem->GetTemplate() != nullptr)
        {
            if (slot >= EQUIPMENT_SLOT_END && slot < MW_EQUIP_GROUP_COUNT && (Player::GetEquipGroupMaskOfItem(pItem->GetTemplate()) & (1u << slot)) != 0)
                replacedEquipSlot = slot;
            else
                replacedEquipSlot = player->FindEquipSlot(pItem->GetTemplate(), slot, true);
        }
        if (EverQuest->IsOtherSlotshiftVersionOfUniqueItemEquippedForPlayer(player, pItem, replacedEquipSlot) == true)
        {
            ChatHandler(player->GetSession()).PSendSysMessage("You are already wearing another version of that lore item.");
            return false;
        }

        // MW-DEV stage 8 chunk 8.2 (research 12 section 4.1): an item worn in a class's slot (one whose world has a class handler and whose inventory
        // type maps to a group) is judged by the core, by the class that owns the slot (Player::CanClassWearItem, which asks Norrath's ClassMayWearItem
        // for an EverQuest class).  The module's own class test is left for what goes in no class's slot (a bag in a bag slot)
        if (player->IsItemJudgedByClass(pItem->GetTemplate()) == true)
            return true;
        if (EverQuest->IsItemEQClassAllowedForPlayer(player, pItem->GetEntry()) == true)
            return true;

        ChatHandler(player->GetSession()).PSendSysMessage("Your EQ classes cannot equip that item.");
        return false;
    }

    bool OnPlayerCanUseItem(Player* player, ItemTemplate const* proto, InventoryResult& result) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        if (proto == nullptr)
            return true;
        // Don't remove already-equipped items during inventory load
        if (player->GetSession() != nullptr && player->GetSession()->PlayerLoading() == true)
            return true;

        // Don't allow an apprentence learn from a spell scroll
        uint8 mentorshipRealLevel = 0;
        if (EverQuest->TryGetMentorshipRealLevelForPlayer(player, mentorshipRealLevel) == true && proto->RequiredLevel > mentorshipRealLevel)
        {
            result = EQUIP_ERR_CANT_EQUIP_LEVEL_I;
            if (player->GetSession() != nullptr)
                ChatHandler(player->GetSession()).PSendSysMessage("You cannot use that while tethered. Your own level is {}, and it needs level {}.", mentorshipRealLevel, proto->RequiredLevel);
            return false;
        }

        // A class scroll is learned by the EQ class it is for, at that class's own level (MW-DEV stage 3b-1: the secondary class's is held to the
        // Primary's and can be below the character's, which the core checked).  Not while a class switch puts a combination's own gear back on
        if (player->IsEquipLevelCheckSuspended() == false)
        {
            uint8 classLevel = 0;
            uint8 classEQClassID = 0;
            if (EverQuest->IsClassScrollRequiredLevelMetForPlayer(player, proto, classLevel, classEQClassID) == false)
            {
                result = EQUIP_ERR_CANT_EQUIP_LEVEL_I;
                return false;
            }
        }

        if (EverQuest->IsItemEQClassAllowedForPlayer(player, proto->ItemId) == true)
            return true;

        result = EQUIP_ERR_YOU_CAN_NEVER_USE_THAT_ITEM;
        return false;
    }

    void OnPlayerBeforeLoadPetFromDB(Player* player, uint32& petEntry, uint32& petNumber, bool& /*current*/, bool& forceLoadFromDB) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (forceLoadFromDB == true)
            return;

        uint32 creatureTemplateID = petEntry;
        if (creatureTemplateID == 0)
        {
            PetStable const* petStable = player->GetPetStable();
            if (petStable == nullptr)
                return;
            if (petNumber != 0)
            {
                if (petStable->CurrentPet && petStable->CurrentPet->PetNumber == petNumber)
                    creatureTemplateID = petStable->CurrentPet->CreatureId;
                if (creatureTemplateID == 0)
                    for (auto const& stabledPet : petStable->StabledPets)
                        if (stabledPet && stabledPet->PetNumber == petNumber)
                            creatureTemplateID = stabledPet->CreatureId;
                if (creatureTemplateID == 0)
                    for (PetStable::PetInfo const& unslottedPet : petStable->UnslottedPets)
                        if (unslottedPet.PetNumber == petNumber)
                            creatureTemplateID = unslottedPet.CreatureId;
                // 24-P2b (row 20): a held class pet's row (ClassPets, always empty with class pets off)
                if (creatureTemplateID == 0)
                    for (PetStable::PetInfo const& classPet : petStable->ClassPets)
                        if (classPet.PetNumber == petNumber)
                            creatureTemplateID = classPet.CreatureId;
            }
            else if (petStable->CurrentPet)
                creatureTemplateID = petStable->CurrentPet->CreatureId;
            else if (petStable->UnslottedPets.empty() == false)
                creatureTemplateID = petStable->UnslottedPets.front().CreatureId;
        }

        if (creatureTemplateID != 0 && EverQuest->HasPetDataForCreatureTemplateID(creatureTemplateID) == true)
            forceLoadFromDB = true;
    }

    // Called when a player completes a quest
    void OnPlayerCompleteQuest(Player* player, Quest const* quest) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Completing a non-EQ quest outside of an EQ zone permanently costs the player the adventurer aura
        if (EverQuest->IsQuestDisqualifyingForAdventurer(player, quest->GetQuestId()) == true)
        {
            if (EverQuest->DisqualifyPlayerFromAdventurer(player) == true && player->GetSession() != nullptr)
                ChatHandler(player->GetSession()).SendSysMessage("|cffFF0000You are no longer an Everquest Adventurer, as you completed a quest that is not from Everquest.|r");
        }

        // Grab the quest rewards, and apply any in the list
        const list<EverQuestQuestCompletionReputation>& questCompletionReputations = EverQuest->GetQuestCompletionReputationsForQuestTemplate(quest->GetQuestId());
        for (auto& completionReputation : questCompletionReputations)
        {
            // Pass the player's own level instead of the quest's so a grey quest still pays full reputation (Rate.Reputation.LowLevel.Quest never applies)
            float repChange = player->CalculateReputationGain(REPUTATION_SOURCE_QUEST, player->GetLevel(), static_cast<float>(completionReputation.CompletionRewardValue), completionReputation.FactionID);

            FactionEntry const* factionEntry = sFactionStore.LookupEntry(completionReputation.FactionID);
            if (factionEntry && repChange != 0)
            {
                player->GetReputationMgr().ModifyReputation(factionEntry,  repChange, false, static_cast<ReputationRank>(7));
            }
        }

        // Handle any quest reactions
        list<EverQuestQuestReaction> questReactions = EverQuest->GetQuestReactions(quest->GetQuestId());
        if (questReactions.empty() == false)
        {
            Map* map = player->GetMap();

            // Rows behind a walkto do not run at turn-in, they are handed to the walk and fire when the creature arrives
            vector<EverQuestPendingKillSpawnAction> arrivalActions;
            for (const EverQuestQuestReaction& questReaction : questReactions)
            {
                if (questReaction.FiresOnArrival == false)
                    continue;
                EverQuestPendingKillSpawnAction arrivalAction;
                arrivalAction.TargetCreatureTemplateID = questReaction.CreatureTemplateID;
                arrivalAction.RemainingMS = (int32)questReaction.DelayInMS;
                arrivalAction.PathListID = questReaction.PathListID;
                arrivalAction.GameObjectEntryID = questReaction.GameObjectEntryID;
                arrivalAction.GameObjectLifetimeSec = questReaction.GameObjectLifetimeSec;
                arrivalAction.SayText = questReaction.SayText;
                arrivalAction.ListenerGUID = player->GetGUID();
                arrivalAction.UseMoverPositionX = questReaction.UseNpcX;
                arrivalAction.UseMoverPositionY = questReaction.UseNpcY;
                arrivalAction.UseMoverPositionZ = questReaction.UseNpcZ;
                arrivalAction.UseMoverOrientation = questReaction.UseNpcOrientation;
                arrivalAction.PositionX = questReaction.PositionX;
                arrivalAction.PositionY = questReaction.PositionY;
                arrivalAction.PositionZ = questReaction.PositionZ;
                arrivalAction.Orientation = questReaction.Orientation;
                if (questReaction.UsePlayerX == true)
                    arrivalAction.PositionX = player->GetPositionX() + questReaction.AddedPlayerX;
                if (questReaction.UsePlayerY == true)
                    arrivalAction.PositionY = player->GetPositionY() + questReaction.AddedPlayerY;
                if (questReaction.UsePlayerZ == true)
                    arrivalAction.PositionZ = player->GetPositionZ();
                if (questReaction.UsePlayerOrientation == true)
                    arrivalAction.Orientation = player->GetOrientation();
                switch (questReaction.ReactionType)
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
                    if (questReaction.ReactionType == EQ_QUEST_REACTION_SPAWNUNIQUE)
                        arrivalAction.OnlyIfNotAliveCreatureTemplateID = questReaction.CreatureTemplateID;
                } break;
                case EQ_QUEST_REACTION_WALKGRID: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_WALKPATH; break;
                case EQ_QUEST_REACTION_SPAWNOBJECT: arrivalAction.ActionType = EQ_KILLSPAWN_ACTION_SPAWNOBJECT; break;
                default: continue; // Nothing else is meaningful once the walk is over
                }
                arrivalActions.push_back(arrivalAction);
            }

            // Where the questgiver stands is read before any reaction runs, since one of them may be what despawns it
            bool hasQuestgiverPosition = false;
            Position questgiverPosition;
            for (const EverQuestQuestReaction& questReaction : questReactions)
            {
                if (questReaction.FiresOnArrival == true)
                    continue;
                if (questReaction.UseNpcX == false && questReaction.UseNpcY == false && questReaction.UseNpcZ == false && questReaction.UseNpcOrientation == false)
                    continue;
                Creature* questgiver = EverQuest->GetNearestLoadedCreatureWithEntryID(map, questReaction.QuestgiverCreatureTemplateID, player);
                if (questgiver != nullptr)
                {
                    questgiverPosition = questgiver->GetPosition();
                    hasQuestgiverPosition = true;
                }
                break;
            }

            for (const EverQuestQuestReaction& questReaction : questReactions)
            {
                if (questReaction.FiresOnArrival == true)
                    continue;
                float x = questReaction.PositionX;
                if (questReaction.UsePlayerX == true)
                    x = player->GetPositionX() + questReaction.AddedPlayerX;
                float y = questReaction.PositionY;
                if (questReaction.UsePlayerY == true)
                    y = player->GetPositionY() + questReaction.AddedPlayerY;
                float z = questReaction.PositionZ;
                if (questReaction.UsePlayerZ == true)
                    z = player->GetPositionZ();
                float orientation = questReaction.Orientation;
                if (questReaction.UsePlayerOrientation == true)
                    orientation = player->GetOrientation();

                // A reaction placed at the questgiver falls back to the player's spot when the questgiver can't be found, rather than landing at the map origin
                if (questReaction.UseNpcX == true)
                    x = (hasQuestgiverPosition == true ? questgiverPosition.GetPositionX() : player->GetPositionX());
                if (questReaction.UseNpcY == true)
                    y = (hasQuestgiverPosition == true ? questgiverPosition.GetPositionY() : player->GetPositionY());
                if (questReaction.UseNpcZ == true)
                    z = (hasQuestgiverPosition == true ? questgiverPosition.GetPositionZ() : player->GetPositionZ());
                if (questReaction.UseNpcOrientation == true)
                    orientation = (hasQuestgiverPosition == true ? questgiverPosition.GetOrientation() : player->GetOrientation());

                switch (questReaction.ReactionType)
                {
                case EQ_QUEST_REACTION_ATTACKPLAYER:
                {
                    EverQuest->MakeCreatureAttackPlayer(questReaction.CreatureTemplateID, map, player);
                } break;
                case EQ_QUEST_REACTION_ATTACKNPC:
                {
                    Creature* assaultVictim = EverQuest->GetNearestLoadedCreatureWithEntryID(map, questReaction.QuestgiverCreatureTemplateID, player);
                    if (assaultVictim != nullptr)
                        EverQuest->MakeCreaturesAssaultCreature(questReaction.CreatureTemplateID, map, assaultVictim);
                } break;
                case EQ_QUEST_REACTION_DESPAWN:
                {
                    if (questReaction.DelayInMS > 0)
                    {
                        EverQuestPendingKillSpawnAction action;
                        action.ActionType = EQ_KILLSPAWN_ACTION_DESPAWN;
                        action.TargetCreatureTemplateID = questReaction.CreatureTemplateID;
                        action.RemainingMS = (int32)questReaction.DelayInMS;
                        EverQuest->EnqueuePendingKillSpawnAction(map, action);
                    }
                    else
                        EverQuest->DespawnCreature(questReaction.CreatureTemplateID, map);
                } break;
                case EQ_QUEST_REACTION_SPAWN:
                case EQ_QUEST_REACTION_SPAWNUNIQUE:
                {
                    if (questReaction.DelayInMS > 0)
                    {
                        EverQuestPendingKillSpawnAction action;
                        action.ActionType = EQ_KILLSPAWN_ACTION_SPAWN;
                        action.TargetCreatureTemplateID = questReaction.CreatureTemplateID;
                        if (questReaction.ReactionType == EQ_QUEST_REACTION_SPAWNUNIQUE)
                            action.OnlyIfNotAliveCreatureTemplateID = questReaction.CreatureTemplateID;
                        action.PositionX = x;
                        action.PositionY = y;
                        action.PositionZ = z;
                        action.Orientation = orientation;
                        action.RemainingMS = (int32)questReaction.DelayInMS;
                        EverQuest->EnqueuePendingKillSpawnAction(map, action);
                    }
                    else
                        EverQuest->SpawnCreature(questReaction.CreatureTemplateID, map, x, y, z, orientation, questReaction.ReactionType == EQ_QUEST_REACTION_SPAWNUNIQUE);
                } break;
                case EQ_QUEST_REACTION_KILLSPAWN:
                {
                    EverQuest->TriggerQuestKillSpawn(map, questReaction);
                } break;
                case EQ_QUEST_REACTION_WALKTO:
                {
                    // The questgiver copy the player just handed in to is the one that walks
                    Creature* walker = EverQuest->GetNearestLoadedCreatureWithEntryID(map, questReaction.QuestgiverCreatureTemplateID, player);
                    if (walker != nullptr)
                        EverQuest->StartReactionWalk(walker, x, y, z, orientation, questReaction.Orientation != 0 || questReaction.UsePlayerOrientation == true || questReaction.UseNpcOrientation == true, questReaction.MovementIsRun, arrivalActions);
                } break;
                case EQ_QUEST_REACTION_SPAWNOBJECT:
                {
                    Creature* dropper = EverQuest->GetNearestLoadedCreatureWithEntryID(map, questReaction.QuestgiverCreatureTemplateID, player);
                    EverQuest->SpawnReactionGameObject(dropper, questReaction.GameObjectEntryID, x, y, z, questReaction.GameObjectLifetimeSec);
                } break;
                case EQ_QUEST_REACTION_WALKGRID:
                {
                    Creature* gridWalker = EverQuest->GetNearestLoadedCreatureWithEntryID(map, questReaction.QuestgiverCreatureTemplateID, player);
                    if (gridWalker != nullptr)
                        EverQuest->StartReactionGridWalk(gridWalker, questReaction.PathListID, arrivalActions);
                } break;
                default: break; // Nothing
                }
            }
        }
    }

    void OnPlayerGiveXP(Player* player, uint32& amount, Unit* victim, uint8 xpSource) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Research 34 (34-A3 C2, M2): the AA park credit re-running the other modules' hooks; the pool and the anchor's bank are not this gain's
        if (EverQuestAAMod::IsRefiringOtherModuleXPHooks() == true)
            return;

        // MW-DEV chunk 10.12's fix batch (review S4): no experience while the class set does not fit the place stood on (an arrival the core's repair has
        // not seated a set for yet: Player::GiveXP and GiveClassXP give none either), so neither the pool nor a capped anchor's bank takes any
        if (player->DoesClassSetFitHere() == false)
            return;

        // At cap, no bar to move.  A capped anchor still reaches here with a real amount (they are exempt from the level cap sentinel while tethered), which the apprentice banks
        bool experienceBarCapped = EverQuest->IsPlayerExperienceBarCapped(player);
        if (experienceBarCapped == true)
            EverQuest->AddCappedAnchorExperienceForPlayer(player, amount);

        // Nothing is left for Player::GiveXP to apply to a capped bar, and handing it the real amount would only print an experience line for nothing
        if (experienceBarCapped == true)
        {
            // Research 34 (34-A3 C2, D1856 1): when the Primary earns EverQuest AA, the amount is left whole.  Player::GiveXP's guards then run and
            // its top branch hands it to the seam (OnPlayerGiveXPToProgression), and the core feeds the hunter pet from it, so the pet's share is the
            // same as below and is given once.  WillCreditAA is false for a mentorship anchor (13.H2), with AA off, and below the top: today's path
            if (EverQuestAA->IsActive() == true && EverQuestAA->WillCreditAA(player, MW_CLASS_SLOT_PRIMARY, victim, nullptr, true) == true)
                return;

            // feed50 (Nathan 2026-12-15, design item 6): a Primary at its cap still feeds its Secondary 50%.  Player::GiveXP returns at "xp < 1" before
            // The Integrator's ruling (a), 2026-12-15 (EQ Bonus AA): at the Primary's top (T1371: the LevelCap park too; never the world clamp or a trial cap)
            // the award is reported as taken (primaryTakes true), as Player::GiveXP's own entry would have, so the core's Bonus branch hands the Bonus
            // its top seam; below that real top it stays false.  The Secondary's 50% is the same either way.
            // the core's entry once this is zeroed, so the award is reported here, before the zero; primaryTakes false (the Primary is not paid it).
            // The core's guards (dead, no XP, set not fitting, the vetoes: the mentorship one below) still run there
            if (amount > 0)
                player->AwardBodyExperience({ uint8(MW_WORLD_AZEROTH), player->GetLevel(), uint64(amount), xpSource, victim,
                    EverQuest->IsPrimaryAtTopForPlayer(player) });

            // The core feeds a hunter pet out of this same amount once the hook returns, so the pet's share is handed over before it is zeroed
            if (xpSource == PlayerXPSource::XPSOURCE_KILL)
                EverQuest->GiveKillExperienceToPetOfPlayer(player, amount);
            amount = 0;
        }
    }

    void OnPlayerBeforeGetLevelForXPGain(Player const* player, uint8& level) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->HandleLevelCapOnBeforeExperienceGain(player, level);
    }

    void OnPlayerBeforeGetContentLevelsForXPGain(Unit const* victim, uint8& contentLevels) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        contentLevels = EverQuest->GetContentLevelsForEQCreatureKill(victim, contentLevels);
    }

    bool OnPlayerCanGiveLevel(Player* player, uint8 newLevel) override
    {
        if (EverQuest->IsEnabled == false)
            return true;

        return EverQuest->HandleLevelCapOnCanGiveLevel(player, newLevel);
    }

    void OnPlayerCalculateTalentsPoints(Player const* player, uint32& talentPointsForLevel) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Keep own talent level during a mentorship, and the one held before any levels were lost to death
        EverQuest->AdjustTalentPointsForHeldLevel(player, talentPointsForLevel);
    }

    void OnPlayerEquip(Player* player, Item* /*it*/, uint8 /*bag*/, uint8 /*slot*/, bool /*update*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Equipping gear while illusioned can change change gear under some situations
        EverQuest->RefreshIllusionGearDisplayForPlayer(player);

        // Swapping a shield, mail or plate piece in or out changes how much armor bear/dire bear form should leave unmultiplied
        EverQuest->RefreshBearFormArmorShiftForPlayer(player);

        EverQuest->RefreshItemFocusRangeAuraForPlayer(player);

        // Prevent any left over buffs from other gear
        EverQuest->RemoveOrphanedItemEquipAurasForPlayer(player);

        // A light source may have gone on
        EverQuest->QueueCarriedLightRefreshForPlayer(player);
    }

    void OnPlayerUnequip(Player* player, Item* /*it*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->RefreshBearFormArmorShiftForPlayer(player);
        EverQuest->RefreshItemFocusRangeAuraForPlayer(player);
        EverQuest->RemoveOrphanedItemEquipAurasForPlayer(player);
        EverQuest->QueueCarriedLightRefreshForPlayer(player);
    }

    // T1330: worn items fell asleep outside Norrath, or woke: no equip or unequip hook ran for one that stayed where it is
    void OnPlayerMWWornItemMarksChanged(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->RefreshBearFormArmorShiftForPlayer(player);
        EverQuest->RefreshItemFocusRangeAuraForPlayer(player);
        EverQuest->RemoveOrphanedItemEquipAurasForPlayer(player);
        EverQuest->QueueCarriedLightRefreshForPlayer(player);
    }

    void OnPlayerStoreNewItem(Player* player, Item* /*item*/, uint32 /*count*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // A lightstone or light globe landing in the backpack lights it
        EverQuest->QueueCarriedLightRefreshForPlayer(player);
    }

    void OnPlayerAfterMoveItemFromInventory(Player* player, Item* /*it*/, uint8 /*bag*/, uint8 /*slot*/, bool /*update*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // An item leaving the inventory (destroyed, sold, traded, mailed) may have been the light source
        EverQuest->QueueCarriedLightRefreshForPlayer(player);
    }

    void OnPlayerGroupRollRewardItem(Player* player, Item* /*item*/, uint32 /*count*/, RollVote /*voteType*/, Roll* roll) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // A corpse stops glowing once its light source is won.  The item is already marked looted, but this can run on a thread other than the winner's
        if (roll != nullptr && roll->getLoot() != nullptr)
            EverQuest->QueueCarriedLightCorpseRefreshForPlayer(player, roll->getLoot()->sourceWorldObjectGUID);
    }

    void OnPlayerUpdate(Player* player, uint32 p_time) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->RestoreInstanceValidityOutsideInstances(player);
        EverQuest->ProcessEQFearBreakChecksForPlayer(player, p_time);
        EverQuest->ProcessLevelCapStateForPlayer(player);
        EverQuest->UpdateMentorshipForPlayer(player, p_time);
        EverQuest->UpdatePlayerIllusionGearDisplay(player, p_time);
        EverQuest->UpdateCarriedLightForPlayer(player, p_time);
        EverQuest->ConsumePendingTemporaryFactionRecalculation(player);
        EverQuest->UpdateFactionGatedQuestsForPlayer(player, p_time);
        EverQuest->UpdatePlayerTracking(player, p_time);
        // Research 38-P: the queued counter swings and doubled off-hand swing
        EverQuest->UpdateCombatSkillsForPlayer(player);
        // Research 36-X3: the Meta keystone mechanics' derived auras and the Lucky Strike clock, every body (game forms included)
        EverQuestMeta->UpdateForPlayer(player, p_time);
        EverQuestMetaKeys::Update(player, p_time);
        EverQuestAA->UpdateAAScriptsForPlayer(player, p_time);
        EverQuest->UpdateTrapsForPlayer(player, p_time);
        EverQuest->UpdateForbiddenAreasForPlayer(player, p_time);
        EverQuest->UpdateFullResetArrivalForPlayer(player, p_time);
        EverQuest->UpdateEQMountRulesForPlayer(player);
        EverQuest->UpdateEQIdentityTraitsForPlayer(player);
        EverQuest->CancelMovementCastForMovingPlayer(player, player->isMoving());
        EverQuest->UpdateMovementCastSnareForPlayer(player);
        EverQuest->TeachPetOverflowTemplateSpells(player);
        if (EverQuest->ConfigSpellSummonPlayerAcrossZones == true)
            EverQuest->ConsumePendingSummonRequest(player);
        EverQuestAA->UpdateAAStateSends(player);   // 34-A3 C5: the pending 0x578 push (only after the client's first 0x57A, 13.M6)

        // Bring back an EQ pet the core declined to resummon after a zone change, dismount or vehicle exit (not to a game identity form, which
        // has none of the character's pets).  24-P2b: any class's put-away pet (with class pets off the one number, as before)
        if (player->HasAnyTempUnsummonedPet() == true && EverQuest->IsInGameIdentityForm(player) == false)
            EverQuest->TryResummonTemporaryUnsummonedEQPet(player);

        // The adventurer aura back after a game identity form took it off with the character's buffs
        EverQuest->UpdateAdventurerAuraAfterGameIdentityForm(player);

        // Some ways an item leaves a slot have no unequip hook (auto-unequip when a two-hander goes on, item destruction),
        // so revalidate while the form that cares about it is held
        uint8 currentForm = player->GetShapeshiftForm();
        if (currentForm == FORM_BEAR || currentForm == FORM_DIREBEAR)
            EverQuest->RefreshBearFormArmorShiftForPlayer(player);

        // A secondary class change whose cast has finished is carried out by the core's class switch engine, right after this hook (Player::Update)
    }

    // Research 38-P (Safe Fall; Lane Core's Q7 and M2): the core asks this at a landing that would hurt, on the player's thread, just before it reads
    // the SPELL_AURA_SAFE_FALL total (Player::HandleFall), so the Safe Fall amount is set here, a side effect of a "can" hook: the amount is then right at
    // every fall with no list of recalculation points.  Always true: this module never stops fall damage
    bool OnPlayerCanTakeFallDamage(Player* player) override
    {
        if (EverQuest->IsEnabled == true && player != nullptr)
            EverQuest->UpdateEQSafeFallAmountForPlayer(player);
        return true;
    }

    void OnPlayerReputationRankChange(Player* player, uint32 factionID, ReputationRank /*newRank*/, ReputationRank /*oldRank*/, bool /*increased*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Earned reputation crossing a rank boundary can change temporary faction adjustments
        if (EverQuest->EQReputationFactionInfoByFactionID.find(factionID) != EverQuest->EQReputationFactionInfoByFactionID.end())
            EverQuest->QueueTemporaryFactionRecalculationForPlayer(player->GetGUID());
    }

    void OnPlayerUpdateZone(Player* player, uint32 /*newZone*/, uint32 /*newArea*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->RefreshIllusionGearDisplayForPlayer(player);
    }

    bool IsInGroupExperienceRangeOfKill(Player* member, Unit* victim)
    {
        if (victim == nullptr || member->IsInWorld() == false || victim->IsInWorld() == false)
            return false;
        if (member->GetMapId() != victim->GetMapId() || member->GetInstanceId() != victim->GetInstanceId())
            return false;

        // In an EverQuest zone the whole zone counts as being at the kill
        if (EverQuest->IsZoneWideGroupRewardEnabledForMap(victim->GetMapId()) == true)
            return true;

        return victim->GetDistance(member) <= sWorld->getFloatConfig(CONFIG_GROUP_XP_DISTANCE);
    }

    void DisqualifyAdventurerForCreatureKill(Player* player)
    {
        if (EverQuest->DisqualifyPlayerFromAdventurer(player) == true && player->GetSession() != nullptr)
            ChatHandler(player->GetSession()).SendSysMessage("|cffFF0000You are no longer an Everquest Adventurer, as you gained kill credit for a creature that is not from Everquest.|r");
    }

    bool OnPlayerReputationChange(Player* player, uint32 factionID, int32& standing, bool /*incremental*/) override
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // Only reputation that really moves counts, so a kill on a faction already at its cap leaves the adventurer aura alone
        if (EverQuest->IsAdventurerKillReputationWatchArmedForPlayer(player) == true && standing != player->GetReputationMgr().GetReputation(factionID))
        {
            EverQuest->DisarmAdventurerKillReputationWatch();
            DisqualifyAdventurerForCreatureKill(player);
        }
        return true;
    }

    void OnPlayerRewardKillRewarder(Player* player, KillRewarder* rewarder, bool /*isDungeon*/, float& rate) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // The previous group member's reputation has been paid by now, so their watch ends here
        EverQuest->DisarmAdventurerKillReputationWatch();

        // Handle zone-wide award support
        Unit* zoneWideVictim = rewarder->GetVictim();
        Player* zoneWideKiller = rewarder->GetKiller();
        bool zoneWideRateApplied = false;
        if (zoneWideKiller != nullptr && zoneWideKiller->GetGroup() != nullptr && EverQuest->IsZoneWideGroupRewardEnabledForMap(zoneWideKiller->GetMapId()) == true)
        {
            EverQuestZoneWideKillReward zoneWideReward;
            EverQuest->BuildZoneWideKillReward(zoneWideKiller->GetGroup(), zoneWideKiller, zoneWideVictim, zoneWideReward);
            if (zoneWideReward.IsValid == true)
            {
                // This already accounts for the alternate group formula when it is turned on
                rate = EverQuest->GetGroupExperienceRateForMember(player, zoneWideReward);
                zoneWideRateApplied = true;
                if (player == zoneWideKiller)
                    EverQuest->GrantZoneWideGroupRewardsForKill(zoneWideKiller, zoneWideVictim, zoneWideReward);
            }
        }

        // Disable any group exp reduction if needed. Kills that the zone wide share above already rated are left alone, so this covers Azeroth and any EverQuest kill that share did not apply to
        if (zoneWideRateApplied == false)
        {
            Group* group = player->GetGroup();
            if (group != nullptr)
            {
                // Only count members that are online, alive, and near the kill.  Their levels are summed as well, since the pool still splits by level share and not evenly, which is what keeps a low level member from being power leveled
                Unit* rewardVictim = rewarder->GetVictim();
                uint32 eligibleMemberCount = 0;
                uint32 eligibleSumLevel = 0;
                uint32 excludedMemberCount = 0;
                uint32 parkedMemberCount = 0;
                for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
                {
                    Player* member = itr->GetSource();
                    if (member == nullptr || member->IsAlive() == false)
                        continue;
                    if (IsInGroupExperienceRangeOfKill(member, rewardVictim) == false)
                        continue;
                    // A mentor or an apprentice earns nothing from the kill, so counting them would only take experience away from the members that do
                    if (EverQuest->IsPlayerExcludedFromGroupExperienceShare(member) == true)
                    {
                        excludedMemberCount++;
                        continue;
                    }
                    eligibleMemberCount++;
                    eligibleSumLevel += EverQuest->GetGroupExperienceLevelForPlayer(member);
                    if (EverQuest->IsPlayerReportingLevelCap(member) == true)
                        parkedMemberCount++;
                }

                if (eligibleSumLevel > 0)
                {
                    if (EverQuest->IsAlternateGroupExperienceFormulaActive(eligibleMemberCount) == true)
                        rate = EverQuest->GetAlternateGroupExperienceRate(EverQuest->GetGroupExperienceLevelForPlayer(player), eligibleMemberCount, eligibleSumLevel);
                    else if (excludedMemberCount > 0 || parkedMemberCount > 0)
                    {
                        // The core built its rate over the whole group, counting tethered members and counting a max one as MaxPlayerLevel, so it has to be rebuilt here without either distortion
                        // Left alone when neither was present, since the core's own eligibility rules are the better ones
                        bool isRaidKill = false;
                        if (group->isRaidGroup() == true && rewardVictim != nullptr && rewardVictim->IsPlayer() == false && rewardVictim->GetCharmerOrOwnerGUID().IsPlayer() == false)
                        {
                            MapEntry const* mapEntry = sMapStore.LookupEntry(player->GetMapId());
                            isRaidKill = mapEntry != nullptr && mapEntry->IsRaid();
                        }
                        rate = EverQuest->GetRetailGroupExperienceRate(EverQuest->GetGroupExperienceLevelForPlayer(player), eligibleMemberCount, eligibleSumLevel, isRaidKill);
                    }
                }
            }
        }

        // The share before the correction below, which only rescales against the core's base experience and means nothing to a max character the core paid no base at all
        float shareRate = rate;
        rate *= EverQuest->GetGroupExperienceCorrectionForKill(zoneWideKiller, zoneWideVictim);

        // A max character counts as MaxPlayerLevel for the core (the 255 they report is clamped to it).  They keep none of a kill themselves, and where the creature is gray at
        // that level the core pays nothing at all, neither to them nor to their hunter pet.  The pet is still owed its share of what they would have earned,
        // and (research 34, 34-A3 C2, D1856 2) the Primary's EverQuest AA takes the same amount.  Worked out once.  T1368: the Secondary's and the Bonus's
        // shares come from this amount too; OnPlayerCanEarnClassShare refuses them the core's own award for the same kill
        if (EverQuest->IsPlayerReportingLevelCap(player) == true)
        {
            bool petCanGain = EverQuest->CanPetGainExperienceFromOwner(player);
            bool creditAA = EverQuestAA->IsActive() == true && EverQuestAA->WillCreditAA(player, MW_CLASS_SLOT_PRIMARY, zoneWideVictim, nullptr, true) == true;
            bool payShares = EverQuest->HasClassShareOfKillAtLevelCap(player, EverQuest->IsPrimaryAtTopForPlayer(player));
            if (petCanGain == true || creditAA == true || payShares == true)
            {
                uint32 parkedExperience = EverQuest->GetKillExperienceForLevelCappedPlayer(player, zoneWideKiller, zoneWideVictim, shareRate);
                // M2 (Integrator T799): these pass through the other modules' experience hooks, as at the core max; the pet keeps today's share
                if (creditAA == true || payShares == true)
                    EverQuest->PayKillExperienceAtLevelCap(player, parkedExperience, zoneWideVictim, creditAA, payShares, "a kill at the level cap");
                if (petCanGain == true)
                    EverQuest->GiveKillExperienceToPetOfPlayer(player, parkedExperience);
            }
        }

        // Kill credit for a non-EQ creature outside of an EQ zone permanently costs the player the adventurer aura, but only when the kill was worth experience or reputation to them
        if (EverQuest->IsCreatureKillDisqualifyingForAdventurer(player, rewarder->GetVictim()) == true)
        {
            if (EverQuest->DoesCreatureKillOfferExperienceForAdventurer(player, rewarder->GetVictim()) == true)
                DisqualifyAdventurerForCreatureKill(player);
            else
            {
                // Reputation is paid after this, both below and once the hook returns, so it is watched for in OnPlayerReputationChange
                EverQuest->ArmAdventurerKillReputationWatch(player);
            }
        }

        // Grab the kill rewards, and apply any in the list
        EverQuest->ApplyEQOnkillReputationsForPlayer(player, rewarder->GetVictim());
    }

    bool OnPlayerCanRepopAtGraveyard(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return true;

        return EverQuest->HandleInstanceEvictionRepop(player);
    }

    void OnPlayerBeforeChooseGraveyard(Player* player, TeamId teamId, bool nearCorpse, uint32& graveyardOverride) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->EnforceGraveyardDomainForDeath(player, teamId, nearCorpse, graveyardOverride);
    }

    void OnPlayerSpellCast(Player* player, Spell* spell, bool /*skipCheck*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        if (spell == nullptr)
            return;

        // Remember how much of the auto attack swings were left before the core resets them at the end of this same cast.  This has to happen ahead of the EverQuest spell ID range check below, since WoW spells can be configured for it too
        EverQuest->StashSwingTimersBeforeSpellCast(player, spell);

        // The Hearthstone is a WoW spell, so its tether has to be handled ahead of the EverQuest spell ID range check below
        if (spell->m_spellInfo->Id == EQ_HEARTHSTONE_SPELL_ID && spell->IsTriggered() == false)
        {
            EverQuest->ApplyHearthstoneTether(player);
            return;
        }

        if (spell->m_spellInfo->World != MW_WORLD_NORRATH)
            return;

        for (uint8 effectIndex = EFFECT_0; effectIndex < MAX_SPELL_EFFECTS; effectIndex++)
        {
            auto const& succorEffect = spell->m_spellInfo->Effects[effectIndex];
            // Shadow Step moves the caster once the cast has passed its last checks and paid its cost, in the spell script's OnSpellCast.  This hook runs before those
            if (succorEffect.Effect == SPELL_EFFECT_DUMMY && succorEffect.MiscValue == EQ_SPELLDUMMYTYPE_SHADOWSTEP)
                return;
            if ((succorEffect.Effect == SPELL_EFFECT_DUMMY ||
                (succorEffect.Effect == SPELL_EFFECT_APPLY_AURA && succorEffect.ApplyAuraName == SPELL_AURA_DUMMY)) &&
                succorEffect.MiscValue == EQ_SPELLDUMMYTYPE_SUCCOR)
            {
                // Party target succor (evacuate) moves the group, where self is only the caster
                bool includeGroup = (succorEffect.TargetA.GetTarget() == TARGET_UNIT_CASTER_AREA_PARTY);
                EverQuest->SendPlayerToZoneSafePoint(player, includeGroup);
                return;
            }
        }

        // Spells with their own teleport effect (like the legacy stone) apply the gate tether by triggering the gate spell from a later effect slot.
        for (uint8 effectIndex = EFFECT_1; effectIndex < MAX_SPELL_EFFECTS; effectIndex++)
        {
            auto const& triggerEffect = spell->m_spellInfo->Effects[effectIndex];
            if (triggerEffect.Effect != SPELL_EFFECT_TRIGGER_SPELL || triggerEffect.TriggerSpell == 0)
                continue;
            SpellInfo const* triggeredSpellInfo = sSpellMgr->GetSpellInfo(triggerEffect.TriggerSpell);
            if (triggeredSpellInfo == nullptr)
                continue;
            if (triggeredSpellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_APPLY_AURA && triggeredSpellInfo->Effects[EFFECT_0].ApplyAuraName == SPELL_AURA_DUMMY
                && triggeredSpellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_GATE)
            {
                EverQuest->StorePositionAsTether(player, EQ_TETHER_TYPE_GATE, triggeredSpellInfo->Id);
                return;
            }
        }

        if (spell->m_spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_DUMMY ||
            (spell->m_spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_APPLY_AURA && spell->m_spellInfo->Effects[EFFECT_0].ApplyAuraName == SPELL_AURA_DUMMY))
        {
            if (spell->m_spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_BINDSELF) // Bind Self
            {
                if (player->GetMapId() < EverQuest->ConfigSystemMapDBCIDMin || player->GetMapId() > EverQuest->ConfigSystemMapDBCIDMax)
                {
                    ChatHandler(player->GetSession()).PSendSysMessage("The spell failed, as it only works in Norrath.");
                    return;
                }
                if (EverQuest->IsBindAllowedForMap(player->GetMapId()) == false)
                {
                    ChatHandler(player->GetSession()).PSendSysMessage("Spell failed, as binding to this area is not allowed.");
                    return;
                }
                EverQuest->SetNewBindHome(player);
            }
            else if (spell->m_spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_BINDANY) // Bind Any
            {
                if (player->GetMapId() < EverQuest->ConfigSystemMapDBCIDMin || player->GetMapId() > EverQuest->ConfigSystemMapDBCIDMax)
                {
                    ChatHandler(player->GetSession()).PSendSysMessage("The spell failed, as it only works in Norrath.");
                    return;
                }
                if (EverQuest->IsBindAllowedForMap(player->GetMapId()) == false)
                {
                    ChatHandler(player->GetSession()).PSendSysMessage("Spell failed, as binding to this area is not allowed.");
                    return;
                }
                ObjectGuid const target = player->GetTarget();
                if (target.IsPlayer())
                {
                    // The target can log out, die and release, or leave the map during the cast
                    Player* targetPlayer = ObjectAccessor::GetPlayer(player->GetMap(), target);
                    if (targetPlayer == nullptr)
                        ChatHandler(player->GetSession()).PSendSysMessage("The spell failed, as the target player could not be found.");
                    else if (targetPlayer->GetGUID().GetCounter() == player->GetGUID().GetCounter())
                        EverQuest->SetNewBindHome(player);
                    else
                        EverQuest->SetNewBindHome(targetPlayer);
                }
                else
                    ChatHandler(player->GetSession()).PSendSysMessage("The spell failed, as it requires a target player.");

            }
            else if (spell->m_spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_GATE) // Gate
            {
                // Triggered casts are tether-aura-only applications (like from the legacy stone), so they should not gate the player home
                if (spell->IsTriggered() == false)
                {
                    // Only a gate that leaves a tether aura behind has a buff for the addon to label
                    uint32 tetherAuraSpellID = spell->m_spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_APPLY_AURA ? spell->m_spellInfo->Id : 0;
                    EverQuest->StorePositionAsTether(player, EQ_TETHER_TYPE_GATE, tetherAuraSpellID);
                    EverQuest->SendPlayerToEQBindHome(player);
                }
            }
            else if (spell->m_spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_FORAGE) // Forage
            {
                EverQuest->ProcessForage(player);
            }
            else if (spell->m_spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_TRACK) // Tracking
            {
                EverQuest->SendTrackingListToPlayer(player);
            }
            else if (spell->m_spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_SUMMONPC) // Summon a player to the caster
            {
                EverQuest->ProcessSummonPlayerToCaster(player, spell->m_targets.GetUnitTarget());
            }
            // Face north.  Only the plain dummy effect: a discipline's dummy aura holds an EQ skill ID in the same field, and Thunderkick's (Flying Kick) is 26 too
            else if (spell->m_spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_DUMMY && spell->m_spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_TRUENORTH)
            {
                EverQuest->TurnPlayerToFaceNorth(player);
            }
            // Reclaim Energy is in the spell script's OnSpellCast, as it must wait for the cast's last checks and its cost
        }
    }

    void OnPlayerDelete(ObjectGuid guid, uint32 /*accountId*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // The rows go at the final delete (OnPlayerDeleteFromDB), so a CharDelete.Method 1 unlink keeps them for a restore; here only the
        // runtime state is dropped
        EverQuest->PerformPlayerDelete(guid);
    }

    void OnPlayerDeleteFromDB(CharacterDatabaseTransaction trans, uint32 guid) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->AppendPlayerDeleteStatements(trans, guid);
        EverQuest->PerformPlayerDelete(ObjectGuid::Create<HighGuid::Player>(guid));
    }

    // Research 18 chunk 18.5: a creation with the core create block is checked by world 5's choices (ValidateCreateBlockForEQ, startup data only) and
    // writes its rows in the creation's own transaction (AppendCreateBlockRows).  Neither hook is called without a block.  The world thread
    bool CanCreateCharacterWithSections(WorldSession* /*session*/, CharacterCreateInfo const& info, std::string& reason) override
    {
        if (EverQuest->IsEnabled == false)
        {
            if (info.GetMWCreate().GetClass(MW_WORLD_NORRATH) != nullptr)
                LOG_INFO("module.EverQuest", "EverQuest sections ignored (module off): character creation {}", info.GetName());
            return true;
        }
        return EverQuest->ValidateCreateBlockForEQ(info.GetMWCreate(), info.GetModData(), Acore::StringFormat("character creation {}", info.GetName()), reason);
    }

    void OnPlayerCreateSave(Player* player, CharacterDatabaseTransaction trans) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->AppendCreateBlockRows(player, trans);
    }

    // MW-DEV 18.27a (PLAN-1827a 2.1, 2.2): the character service's Full reset (type 1) is checked by create's rule for world 5 (ValidateCreateBlockForEQ,
    // startup data only) and writes EverQuest's look and identity rows in the service's own transaction (AppendFullResetRows).  The
    // Race change (type 2, 18.27 piece 2) is the same step: world 5's gender and class are the stored ones there (the core's check), so only the race, the
    // look and the start town are new.  The world thread, no blocking reads; info's name is empty (the name is kept), so the lines name the guid
    bool CanMWCharacterService(uint32 /*accountId*/, ObjectGuid guid, uint8 type, CharacterCreateInfo const& info, std::string& reason) override
    {
        if (type != MW_CHARACTER_SERVICE_FULL_RESET && type != MW_CHARACTER_SERVICE_RACE_CHANGE)
            return true;
        char const* serviceName = type == MW_CHARACTER_SERVICE_RACE_CHANGE ? "Race change" : "Full reset";
        if (EverQuest->IsEnabled == false)
        {
            if (info.GetMWCreate().GetClass(MW_WORLD_NORRATH) != nullptr)
                LOG_INFO("module.EverQuest", "EverQuest sections ignored (module off): character {} {}", guid.GetCounter(), serviceName);
            return true;
        }
        if (type == MW_CHARACTER_SERVICE_RACE_CHANGE)
            return true; // Checked with what is stored, right after this (CanMWCharacterServiceWithState)
        return EverQuest->ValidateCreateBlockForEQ(info.GetMWCreate(), info.GetModData(), Acore::StringFormat("character {} {}", guid.GetCounter(), serviceName), reason);
    }

    // MW-DEV 18.27 piece 2: a Race change may keep the stored EverQuest race and town, so its check needs them
    bool CanMWCharacterServiceWithState(uint32 /*accountId*/, ObjectGuid guid, uint8 type, CharacterCreateInfo const& info, MWCharacterServiceStateHolder const& holder,
        std::string& reason) override
    {
        if (EverQuest->IsEnabled == false || type != MW_CHARACTER_SERVICE_RACE_CHANGE)
            return true;
        return EverQuest->ValidateRaceChangeForEQ(holder, guid, info, reason);
    }

    void OnMWCharacterService(ObjectGuid guid, uint8 type, CharacterCreateInfo const& info, CharacterDatabaseTransaction trans) override
    {
        if (EverQuest->IsEnabled == false || (type != MW_CHARACTER_SERVICE_FULL_RESET && type != MW_CHARACTER_SERVICE_RACE_CHANGE))
            return;

        EverQuest->AppendFullResetRows(guid, info, trans, type == MW_CHARACTER_SERVICE_RACE_CHANGE ? "Race change" : "Full reset", type == MW_CHARACTER_SERVICE_RACE_CHANGE);
    }

    // MW-DEV 18.27a2: section 16 of the state answer, its read in phase 1 of 1D's seam since CORE-MODSTMT
    void OnMWCharacterServiceStateQuery(MWCharacterServiceStateHolder& holder, ObjectGuid guid) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->AddCharacterServiceStateQuery(holder, guid);
    }

    void OnMWCharacterServiceState(MWCharacterServiceStateHolder const& holder, ObjectGuid guid, std::vector<MWStateSection>& sections) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->AppendCharacterServiceState(holder, guid, sections);
    }

    // MW-DEV 18.27 old profiles (PLAN-1827-OLD part B)
    void OnMWCharacterServiceOldClasses(MWCharacterServiceStateHolder const& holder, ObjectGuid guid, std::vector<MWOldWorldClasses>& oldClasses) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->AppendCharacterServiceOldClasses(holder, guid, oldClasses);
    }

    void OnPlayerCreate(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Research 18 chunk 18.5 (design check F8): a set made at creation (MW_CHARACTER_FLAG_SET_AT_CREATE, in memory on this Player since
        // InitClassSetAtCreate) had its rows written by OnPlayerCreateSave in the creation's transaction.  Without the block: today's start, unchanged
        if (EverQuest->IsClassSetMadeAtCreate(player) == true)
            return;

        EverQuest->SetInitialCreatePositionForPlayer(player);
    }

    // Research 18 chunk 18.5 (design check F1): the core calls this right after Player::ActivateClassesMadeAtCreate, so the first login's start items marker
    // ends here, and a class taken on later in the session is owed its start items as before
    void OnPlayerFirstLogin(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->ClearFirstLoginStartItemsForPlayer(player);
    }

    void OnPlayerCharFactionOrRaceChange(ObjectGuid guid, bool /*factionChange*/, std::vector<uint8> const& modData) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->HandleCharacterFactionOrRaceChange(guid, modData);
    }

    void OnPlayerCharCustomize(ObjectGuid guid, uint8 oldGender, uint8 newGender) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->HandleCharacterCustomize(guid, oldGender, newGender);
    }

    void OnPlayerCharEnum(std::vector<ObjectGuid> const& guids, WorldPacket& data) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->AddCharacterOriginsToEnumPacket(guids, data);
    }

    // 18.15c-L: the Norrath look of world 5's identity entry on the framed character list, from the rows AddCharacterOriginsToEnumPacket read just
    // before in the same AppendBlock (no read of its own)
    void OnPlayerCharEnumLooks(MWEnumQueryHolder const& /*holder*/, std::vector<ObjectGuid> const& guids, MWEnumLooks& looks) override
    {
        if (EverQuest->IsEnabled == false)
        {
            EverQuest->ClearCharacterEnumLookRows();
            return;
        }

        EverQuest->AddCharacterLooksToEnum(guids, looks);
    }

    bool OnPlayerCheckItemInSlotAtLoadInventory(Player* player, Item* item, uint8 slot, uint8& err, uint16& dest) override
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // Equipped items load before login autolearn, so without this some items can go away if you switch sub classes (for the first time) in some situations
        EverQuest->ApplyAutoLearnedClassSkillsAndSpells(player);

        // A character that went down while standing at a mentorship level is still standing at it here, since the real level is not put back until login
        if (item != nullptr && EverQuest->HasPendingMentorshipLevelRestoreForPlayer(player) == true)
        {
            InventoryResult equipResult = player->CanEquipItem(slot, dest, item, false, false);
            if (equipResult == EQUIP_ERR_CANT_EQUIP_LEVEL_I)
            {
                err = EQUIP_ERR_OK;
                dest = ((INVENTORY_SLOT_BAG_0 << 8) | slot);
            }
            else
                err = (uint8)equipResult;
            return false;
        }
        return true;
    }

    // A quest combiner with more than one combine makes the one the player has the components for
    bool OnPlayerCanCastItemUseSpell(Player* player, Item* item, SpellCastTargets const& targets, uint8 castCount, uint32 glyphIndex) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        return EverQuest->HandleCombinerItemUse(player, item, targets, castCount, glyphIndex) == false;
    }

    // Runs inside Player::LoadFromDB, after the core read the class set and before the skills, spells and inventory load.  The record is the
    // truth for the secondary EQ class (stage 3a-2, DESIGN.md B.0): the controller cache and the settings mirror follow it.  Only a character that
    // had no mw_character row (the stage 2 bootstrap) takes its legacy secondary class from the settings onto the record, so the class set sent
    // with the login packets has it.  Then, once per character (stage 3b-1, TODO T29), its pre-rewrite death-held talent level goes onto the
    // Primary's class record, before the talent points are worked out
    void OnPlayerLoadFromDB(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        if (player->GetClassSet().rowLoaded == false)
            EverQuest->SyncClassRecordSecondaryForPlayer(player);
        else
            EverQuest->SyncControllerFromClassRecordForPlayer(player, true);
        EverQuest->CarryLegacyDeathTalentLevelForPlayer(player);
        EverQuest->LoadOldClassProfilesForPlayer(player);

        // Research 34 (34-A3): the EverQuest AA state of every class record, after the class set (only while AA is on)
        EverQuestAA->LoadPlayerState(player);
    }

    // T799: a mentorship lends the unit a level and its experience (the apprentice's up, the mentor's down); the core takes the own level and
    // experience for the Primary's class record, peak and spell gate from this, while the character still plays at the borrowed one.  Answers both
    bool OnPlayerGetOwnLevel(Player const* player, uint8& ownLevel, uint32& ownXP) override
    {
        if (EverQuest->IsEnabled == false)
            return false;
        return EverQuest->TryGetMentorshipOwnLevelForPlayer(player, ownLevel, ownXP);
    }

    // Research 34 (34-A3, 13.M3): each changed EverQuest AA state row, as a whole-row upsert, in the transaction the core hands over (the character
    // save, or any SaveGoldToDB's)
    void OnPlayerSaveCharacterValues(Player* player, CharacterDatabaseTransaction trans, PlayerSaveValues& /*values*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuestAA->AppendPlayerStateSave(player, trans);
    }

    // Research 34 (34-A3 C2, L6): before the character's full save, every AA state earned this session is marked dirty again, so the save writes
    // it even when a money-only transaction (SaveGoldToDB) carried it first and never committed
    void OnPlayerSave(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuestAA->MarkChangedStatesDirty(player);
    }

    // Research 34 (34-A3 C2, D1855): the Primary's experience at its top, after every guard of Player::GiveXP.  Only while AA is on; the cap branch of
    // OnPlayerGiveXP left the amount whole only when this credits it
    void OnPlayerGiveXPToProgression(Player* player, uint8 slot, uint32 xp, Unit* victim) override
    {
        if (EverQuest->IsEnabled == false || EverQuestAA->IsActive() == false)
            return;

        // The Bonus (D1999, answer 7): the core hands it the award's raw amount while the Primary is at its top; its AA takes
        // EverQuest.AA.BonusSharePercent of it.  The Primary's and the Secondary's amounts are already theirs (the top branch, the 50% feed's rest)
        if (slot == MW_CLASS_SLOT_BONUS)
        {
            // Rounded as the core's 50% feed (MWExperience::RoundCredit: nearest, at least 1 while the share is above 0)
            if (EverQuest->ConfigAABonusSharePercent == 0)
                return;
            xp = uint32(std::min<uint64>(MWExperience::RoundCredit(double(xp) * double(EverQuest->ConfigAABonusSharePercent) / 100.0, true), 0xFFFFFFFFu));
            if (xp == 0)
                return;
        }

        // A kill at the LevelCap park is already paid in OnPlayerRewardKillRewarder, at the real level.  The core pays that kill as well while the
        // creature is not gray at MaxPlayerLevel: the 255 a parked character reports is clamped to it (ScriptMgr::OnPlayerBeforeGetLevelForXPGain)
        if (slot == MW_CLASS_SLOT_PRIMARY && victim != nullptr && EverQuest->IsPlayerReportingLevelCap(player) == true)
            return;

        if (EverQuestAA->WillCreditAA(player, slot, victim, nullptr, true) == true)
            EverQuestAA->CreditAAExperience(player, slot, xp, slot == MW_CLASS_SLOT_BONUS ? "the Bonus's share at the top" : "experience at the top");
    }

    // The core's class set changed in the world (a class switch, a GM command): the controller cache and the settings mirror follow the record, and
    // the EQ class page is told.  The login load is left to OnPlayerLoadFromDB
    void OnPlayerClassSetChanged(Player* player) override
    {
        if (EverQuest->IsEnabled == false || player->IsInWorld() == false)
            return;

        EverQuest->SyncControllerFromClassRecordForPlayer(player, false);
        EverQuest->SendClassInfoAddonMessageToPlayer(player);

        // Research 34 (34-A3 C2, L4): level points of a class seated by the change (idempotent; the switch end runs it too)
        EverQuestAA->SyncAALevelPoints(player, "class set change");
        // C4 (L4, D1624): the temporary AA spells and carriers of the classes seated now (idempotent)
        EverQuestAA->RefreshAAEffects(player, "class set change");

        // MW-DEV stage 5 (chunk 5.4, research 10 section 5.4 item 5): the Death Knight's kit after a switch that made it active, whatever the worlds of
        // the two sets.  The Norrath handler's OnClassSwitchEnded gives it only when a Norrath class is in either set or the Primary changes, and a
        // Warrior with no Secondary taking the Death Knight as its Secondary has none (no Bonus beside a WoW Secondary, D62): Death Gate, Runeforging and
        // skill 776 (Blood Presence taken off the first time, as for a Death Knight Primary), and Blood Strike, which every login's autolearn gives (so
        // the switch matches a relog).  Both are idempotent (each tests what the character has) and do nothing without the Death Knight active, so
        // a switch the Norrath handler already served, a setter, or a character without the Death Knight gets nothing more.  Thread safety: the
        // engine calls this at the end of a switch on the player's map thread (a setter: the thread that owns the player); it touches only the
        // player's own spells, skills and auras and reads the module config and create data, loaded at startup and never written after: no lock
        EverQuest->GrantDeathKnightStartAfterClassSwitchForPlayer(player);
        EverQuest->GrantDeathKnightStarterAbilitiesIfNeeded(player);
    }

    // feed50 (design item 8, D1956): a mentor or an apprentice (level adjusted by the mentorship) shares nothing with its Secondary or Bonus, as the
    // pool's mentorship skip did
    // T1368: a kill at the LevelCap park gives them the core's share no more.  The core values it at MaxPlayerLevel (less than at the real level, and
    // nothing where the creature is gray there), and PayKillExperienceAtLevelCap has paid the share by the real level already.  Quests, exploration,
    // a battleground's experience for its goals and a module's own kills (another source, or no victim) are left alone
    // T1370: a Secondary on the level below EverQuest.Player.LevelCap doesn't pass it: the share its bar can't hold is taken here
    bool OnPlayerCanEarnClassShare(Player* player, uint8 slot, MWXPAward const& award) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        if ((slot == MW_CLASS_SLOT_SECONDARY || slot == MW_CLASS_SLOT_BONUS) && EverQuest->IsPlayerMentorshipLevelAdjusted(player) == true)
            return false;
        if (award.source == PlayerXPSource::XPSOURCE_KILL && award.victim != nullptr && EverQuest->IsClassShareOfKillPaidAtLevelCap(player) == true)
            return false;
        // The next one pays, so what mod-rowow and mod-cityofheroes refuse in their form (a stock source) is refused before it, whichever script is asked first
        if (EverQuest->IsInGameIdentityForm(player) == true && IsModuleXPSource(award.source) == false)
            return false;
        if (slot == MW_CLASS_SLOT_SECONDARY && EverQuest->TakeSecondaryShareAtLevelCap(player, award) == true)
            return false;
        return true;
    }

    // O-315 (T957/T958): a maxed Primary's quest pays experience, not money, while a seated EverQuest Secondary or Bonus can still use it
    bool OnPlayerCanUseExperienceAtMax(Player const* player) override
    {
        if (EverQuest->IsEnabled == false)
            return false;
        return EverQuest->CanUseExperienceAtMaxForPlayer(player);
    }

    void OnPlayerLogin(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // 29-E2c: the Ability Link apparition's EverQuest look reads the origin state and the face from their caches only (memory only on the map
        // thread), so both are loaded now, while the player is in the world and the cache keeps them
        EverQuest->GetPlayerOriginState(player);
        EverQuest->GetIllusionFaceIDForPlayer(player);

        // Faction.dbc starts a character by its WoW race, so an EQ race's alignment goes on now, and again after a race or faction change
        EverQuest->ApplyEQOriginFactionStandingForPlayer(player);

        // Characters always log in standing
        EverQuest->RemoveCrouchAtLogin(player);
        EverQuest->RemoveEQMountAtLogin(player);
        EverQuest->RemoveActiveDisciplines(player);
        EverQuest->RefreshItemFocusRangeAuraForPlayer(player);

        // Handle odd edge cases where a player logs in but the server doesn't know where to put them
        EverQuest->EnforceWorldDomainAtLogin(player);

        // T1352: whoever the go-live moved to its safe place in Norrath goes on to the start it picked
        EverQuest->NoteFullResetArrivalAtLogin(player);

        // Inventory is now loaded, so clean up other auras
        EverQuest->RemoveOrphanedItemEquipAurasForPlayer(player);

        // Put the right light source aura on (or take a stale saved one off) before anyone sees the character
        EverQuest->RefreshCarriedLightForPlayer(player);

        // Pick up a character that logged out inside a raid instance
        EverQuest->UpdateRaidLowInstanceStateForPlayer(player);

        // Same for a dungeon instance, so a relog inside one doesn't lose track of which copy it is
        EverQuest->UpdateInstanceDungeonStateForPlayer(player);

        // A mentorship that never ended cleanly is undone before anything else looks at this character's level
        EverQuest->RestoreMentorshipStateOnLoginForPlayer(player);
        EverQuest->SendMentorshipStateToPlayer(player);

        // Research 34 (34-A3 C2, D1853, D1858): EverQuest AA level points, the class set loaded; a record's first sync is its first-login grant.  After
        // the stale mentorship's restore (review H1), so a character saved at an apprentice's borrowed level is counted at its own
        EverQuestAA->SyncAALevelPoints(player, "login");
        // C3 (D1983, D1982): the free reset when a record's layout changed, then the "held until" lines (once a login)
        EverQuestAA->ApplyFreeResets(player);
        EverQuestAA->SendHeldRankLines(player);
        // C4 (D1624, D1627): the carriers, and the spells again after a free reset (the load hook granted them before it ran)
        EverQuestAA->RefreshAAEffects(player, "login");

        // Report which dungeon mode this character is on, and prime the client UI with it
        EverQuest->SendDungeonModeStateToPlayer(player, true);

        // Pull the account's auction realm filter into memory and prime the client UI with it
        EverQuest->LoadAuctionRealmFilterForPlayer(player);
        EverQuest->SendAuctionRealmFilterToPlayer(player);

        // Copy the move while casting setting onto the player for the map thread, and set the in game options page with what this character is actually set to
        EverQuest->RefreshMoveWhileCastingStateForPlayer(player);
        EverQuest->RefreshMountInertiaStateForPlayer(player);
        EverQuest->SendPlayerOptionsToPlayer(player);

        // A character that logged out inside a private dungeon copy is still in it, and the map entry announcement could not be sent while loading
        EverQuest->SendInstanceDungeonEntryMessageToPlayer(player);

        // Death knights that skip the Ebon Hold chain still need its final quest for the dungeon finder
        EverQuest->GrantDeathKnightDungeonFinderQuestIfNeeded(player);

        // First login behavior
        if (player->HasAtLoginFlag(AT_LOGIN_FIRST) == true)
        {
            // Research 18 chunk 18.5: a set made at creation (MW_CHARACTER_FLAG_SET_AT_CREATE) goes by its seated Azeroth class here, never the class
            // byte (an EverQuest Primary's stand-in): the Death Knight start.  The module's start data gate goes by the EverQuest start actually found for it
            // (review L5, HasStartDataForPlayer).  Any other character: the class byte, as before
            bool madeAtCreate = EverQuest->IsClassSetMadeAtCreate(player);
            uint8 startGateClassID = EverQuest->GetEQStartGateClassForPlayer(player);

            // Special logic for deathknights
            if (EverQuest->ConfigDeathKnightsStartLikeOtherClasses == true && startGateClassID == CLASS_DEATH_KNIGHT)
            {
                // If the DK doesn't learn DeathGate, teleport will fail
                player->learnSpell(50977);

                // Teach runeforging
                player->learnSpell(53428);
                if (player->GetSkillValue(776) == 0)
                {
                    player->SetSkill((uint16)776, 0, 1, 1);
                }
            }

            if (EverQuest->HasStartDataForPlayer(player, player->getRace()) == true)
            {
                EverQuestPlayerCreateInfo createInfo = EverQuest->GetPlayerCreateInfoForPlayer(player);
                // A set made at creation never binds to the empty row GetPlayerCreateInfoForPlayer falls back to (map 0 at 0, 0, 0)
                if (madeAtCreate == false || createInfo.MapID != 0 || createInfo.PositionX != 0)
                {
                    EverQuest->SetFirstBindHomeForPlayer(player, createInfo);
                    if (createInfo.ExtraStartItemID != 0)
                        player->AddItem(createInfo.ExtraStartItemID, 1);
                }
                if (EverQuest->ConfigDeathKnightsStartLikeOtherClasses == true && startGateClassID == CLASS_DEATH_KNIGHT)
                {
                    player->RemoveAura(48266); // Take off Blood Presence
                }
            }

            // Set EQ class.  Research 18 chunk 18.5 (T719): not for a set made at creation, whose classes are the player's picks (the core's records, and the
            // settings row OnPlayerCreateSave wrote); the core activates its seated classes of other worlds right after this hook
            if (madeAtCreate == false)
                EverQuest->SetInitialEQClassesForPlayer(player);
            else
                LOG_INFO("module.EverQuest", "EverQuestMod player {} (guid {}): first login of a class set made at creation, the EQ classes stay as created",
                    player->GetName(), player->GetGUID().GetCounter());

            // Give a hearthstone if configured to do so, since the EQ start items don't include one
            EverQuest->AddHearthstoneForNewCharacter(player);

            // Give start items for the EQ classes the character begins with.  MW-DEV stage 8 chunk 8.2: the class set's (a Norrath Primary, the Secondary
            // SetInitialEQClassesForPlayer just put on the record, the Bonus the core derives with it), never the class byte's class map base: since D17
            // a WoW class with no Secondary has no EverQuest class, and could use no class scroll (W4)
            // Research 18 chunk 18.5 (design check F1): for a set made at creation, each class given its items here is marked, so the core's first
            // activation of it (after this hook) owes it nothing more
            for (EverQuestMod::EverQuestPlayerEQClass const& eqClass : EverQuest->GetEQClassesForPlayer(player, false))
                if (EverQuest->GrantClassStartItemsForPlayer(player, eqClass.EQClassID) == true && madeAtCreate == true)
                    EverQuest->MarkFirstLoginStartItemsGivenForPlayer(player, eqClass.EQClassID);
        }

        // Vah Shir Instincts go with the people, which a race change can move a character into or out of
        uint32 vahShirInstinctsSpellID = EverQuest->ConfigSystemVahShirInstinctsSpellID;
        if (vahShirInstinctsSpellID != 0 && EverQuest->HasStartDataForPlayer(player, player->getRace()) == true)
        {
            bool isVahShir = EverQuest->GetPlayerCreateInfoForPlayer(player).StartOption == EQ_START_OPTION_SHAR_VAHL;
            if (isVahShir == true && player->HasSpell(vahShirInstinctsSpellID) == false)
                player->learnSpell(vahShirInstinctsSpellID);
            else if (isVahShir == false && player->HasSpell(vahShirInstinctsSpellID) == true)
                player->removeSpell(vahShirInstinctsSpellID, SPEC_MASK_ALL, false);
        }

        // Give players the ability to see invis vs undead
        if (EverQuest->ConfigSystemInvisVsUndeadDetectSpellID != 0 && player->HasAura(EverQuest->ConfigSystemInvisVsUndeadDetectSpellID) == false)
            player->CastSpell(player, EverQuest->ConfigSystemInvisVsUndeadDetectSpellID, true);
        if (EverQuest->ConfigSystemInvisVsAnimalsDetectSpellID != 0 && player->HasAura(EverQuest->ConfigSystemInvisVsAnimalsDetectSpellID) == false)
            player->CastSpell(player, EverQuest->ConfigSystemInvisVsAnimalsDetectSpellID, true);

        // Catch any level that was reached without Player::GiveLevel, which is the only thing that updates the criteria behind the "Level 10" through "Level 60" achievements
        player->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_REACH_LEVEL);

        // Grant the legacy account feat of strength if the account is old enough
        EverQuest->GrantLegacyAchievementIfEligible(player);

        // Grant the adventurer feat of strength if another character on this account earned it
        EverQuest->GrantAdventurerAchievementIfAccountEarned(player);

        // Grant the discovery achievement for the Priest of Discord nearest the character's start location
        EverQuest->GrantStartAchievementIfMissing(player);

        // Put the adventurer aura back if the character never did anything to lose it (it is granted here for new characters too)
        EverQuest->ApplyAdventurerAuraStateOnLogin(player);

        // Grab any cast bard songs for the player
        if (EverQuest->ConfigBardMaxConcurrentSongs != 0)
        {
            deque<uint32>* queue = nullptr;
            {
                std::lock_guard<std::mutex> lock(EverQuest->RuntimeStateMutex);
                queue = &EverQuest->PlayerCasterConcurrentBardSongs[player->GetGUID()];
            }
            queue->clear();
            for (auto const& itr : player->GetAppliedAuras())
            {
                AuraApplication const* aurApp = itr.second;
                uint32 spellID = aurApp->GetBase()->GetId();
                if (EverQuest->IsSpellAnEQBardSong(spellID) == true)
                    queue->push_back(spellID);
            }
        }

        // Autolearning is based on EQ classes (primary and secondary)
        EverQuest->ApplyAutoLearnedClassSkillsAndSpells(player);

        // Shamans need a master totem in order to cast their totem spells, so hand one out if they aren't carrying one
        EverQuest->AddMasterTotemForShaman(player);

        // A secondary class taken on for the first time has its start items waiting from the class switch, which ran at logout
        EverQuest->GrantPendingClassStartItemsForPlayer(player);

        // Hand out the character's racial guise item if they have never received one
        EverQuest->AddRacialGuiseItemForPlayer(player);

        // When a corpse and in an illusion that persists through death, the display won't survive logout so reapply when logging in dead but corpse isn't released
        if (player->IsAlive() == false && player->HasPlayerFlag(PLAYER_FLAGS_GHOST) == false)
            EverQuest->ApplyCorpseIllusionNativeDisplayOnDeath(player);

        // A loaded mirror image flag with no character-model illusion behind it would render the player undressed
        EverQuest->ClearStaleMirrorImageFlagForPlayer(player);

        // Grab EQ class info for the login summary message.  MW-DEV stage 5b (chunk 5b.2): a Norrath Primary is named itself, never its stand-in byte's
        // class map base
        uint8 primaryEQClassID = EverQuest->GetDisplayPrimaryEQClassForPlayer(player);
        uint8 secondClassID = EverQuest->GetCurrentSecondEQClassForPlayer(player);
        if (EverQuest->ConfigShowClassMessageOnLogin == true)
        {
            if (secondClassID != EQ_EQCLASS_NONE)
            {
                string text = fmt::format("Your EQ class primary is |cff4CFF00'{}'|r and secondary is |cff4CFF00'{}'|r.", GetEQClassStringFromID(primaryEQClassID), GetEQClassStringFromID(secondClassID));
                ChatHandler(player->GetSession()).SendSysMessage(text);
            }
            else
            {
                string text = fmt::format("Your EQ class primary is |cff4CFF00'{}'|r and you have no secondary EQ class.", GetEQClassStringFromID(primaryEQClassID));
                ChatHandler(player->GetSession()).SendSysMessage(text);
            }
        }

        // Seed the EQ Class character-pane tab with the player's class state
        EverQuest->SendClassInfoAddonMessageToPlayer(player);

        // Forced reactions don't survive logout
        EverQuest->RecalculateTemporaryFactionReactionsForPlayer(player);

        // A saved bear/dire bear form comes back with the character, and armor is rebuilt from scratch on login
        EverQuest->RefreshBearFormArmorShiftForPlayer(player);

        // A saved cast speed helper and the instant flag start clean
        EverQuest->ClearEQCastTimeForPlayer(player);
    }

    // MW-DEV stage 6 (chunk 6.2): the core's learned class spells changed in the world (a gated spell unlocked by a level, learned, unlearned, or taken
    // out by a class set change).  What this module derives from the spells the character knows follows here: the discipline reuse list the tooltips
    // show (the EQ class auras too, until 36-X2 removed them).  A login and the class switch's end refresh it already.  Thread safety: the player's own
    // thread (its map thread, or the world thread for a GM command while no map updates); it reads the player's own spell map and the module's startup
    // table (DisciplinesBySpellID), and writes only packets to the player's own session: nothing shared between players, no lock needed (as at its other
    // callers)
    void OnPlayerClassSpellsChanged(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->SendDisciplineReusesToPlayer(player);
    }

    void OnPlayerLearnSpell(Player* player, uint32 spellID) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        // 27-T3 (D1067): a spell some autolearn row requires (Piercing Backstab, bought at the Rogue guildmaster) brings its followers now, not at the
        // next login.  The rows learned here are never required spells themselves, so this does not recurse.  Thread safety: the player's own thread
        // (the trainer purchase); reads the module's startup tables and the player's own spells, as at the autolearn's other callers
        if (EverQuest->PlayerAutoLearnReqSpellIDs.count(spellID) != 0)
            EverQuest->ApplyAutoLearnedClassSkillsAndSpells(player);
        if (EverQuest->IsDisciplineSpell(spellID) == false)
            return;
        // A discipline learned in the world joins the tooltips' reuse list
        EverQuest->SendDisciplineReusesToPlayer(player);
    }

    void OnPlayerLevelChanged(Player* player, uint8 /*oldlevel*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Grant any auto-learned class spells/skills that unlock at the player's new level (the secondary class's level held to the Primary's
        // rises with it, stage 3b-1)
        EverQuest->ApplyAutoLearnedClassSkillsAndSpells(player);

        // Award the adventurer feat of strength if the required level is hit while the aura is still held
        EverQuest->ProcessAdventurerStateOnLevelChange(player);

        // Track range scales with level, so push the new range to any active tracking and the client addon
        EverQuest->HandleTrackingRangeChangeForPlayer(player);

        // Discipline reuse shortens with level, and the spell tooltips show it
        EverQuest->SendDisciplineReusesToPlayer(player);

        // Levels lost to death that have now been earned back no longer need their talent points held
        EverQuest->ClearRegainedDeathTalentLevelForPlayer(player);

        // Research 34 (34-A3 C2, D1853, 13.M5): EverQuest AA level points (a level lost to death and gained back pays nothing twice)
        EverQuestAA->SyncAALevelPoints(player, "level change");
        // C4 (13.M5): a level change can move a held class's budget (D1982)
        EverQuestAA->RefreshAAEffects(player, "level change");
    }

    // Research 34 (34-A3 C4, D1624, 13.H3): both load paths (the login and the class switch reload), just before the action bar loads: the temporary
    // AA spells of the classes seated now, so their buttons stay on the bar.  MW-DEV 18.27 old profiles: the autolearn of those classes before them, for the
    // same reason (the class switch taught it only after its reload, and Crouch and Slotshift Transform lost their buttons)
    void OnPlayerBeforeLoadActions(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->ApplyAutoLearnedClassSkillsAndSpells(player);
        EverQuestAA->RebuildAASpellsAtLoad(player);
    }

    // Research 34 (34-A3 C5, spec 10.3, 34A3-SHARED-TEXT.md): CMSG_MW_EQ_AA_REQUEST and CMSG_MW_EQ_AA_APPLY on the world thread.  Read even with the
    // module or AA off: a request or an apply is then answered with one state with flag 2 (P-D1)
    void OnPlayerProgressionPacket(Player* player, WorldPacket& packet) override
    {
        EverQuestAA->HandleAAPacket(player, packet);
    }

    // Research 35 kind 4 (34-A3 C5, D1871): unspent AA points on each EverQuest class row, dormant records read-only
    void OnPlayerProgressionSummary(Player* player, MWProgressionSummary& summary) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuestAA->AddAAProgressionSummary(player, summary);
    }

    // T1374: the EverQuest classes set aside before the class records, with the level they come back with, so the class window doesn't call them never taken
    void OnPlayerBuildClassBook(Player* player, MWClassBook& book) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->AddOldClassProfilesToClassBook(player, book);
    }

    void OnPlayerResurrect(Player* player, float restore_percent, bool& applySickness) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->RestoreNativeDisplayAfterCorpseIllusion(player);

        // A character always revives standing
        EverQuest->RemoveCrouchOnDeathOrResurrect(player);

        // Put the light source aura back if death took it
        EverQuest->QueueCarriedLightRefreshForPlayer(player);

        // Only an accepted resurrection gives experience back, never walking to the corpse or taking the spirit healer
        if (restore_percent <= 0.0f && applySickness == false)
            EverQuest->RestoreDeathExpLossOnResurrectForPlayer(player);
        else
            EverQuest->ClearDeathExpLossForPlayer(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // The tether itself was already unwound in OnPlayerBeforeLogout, so only any unanswered offer is left to drop
        EverQuest->ClearMentorshipRequestsInvolvingPlayerGUID(player->GetGUID());

        // Stop counting the character as being inside a raid instance
        EverQuest->ClearRaidLowInstanceStateForPlayer(player->GetGUID());
        EverQuest->ClearInstanceDungeonStateForPlayer(player->GetGUID());

        // A tether cancelled on the very tick the character logged out has nothing left to teleport
        EverQuest->ClearPendingGateReturnForPlayer(player->GetGUID());

        // Whether the last death was a player kill is only needed between that death and the spirit release that follows it
        EverQuest->ClearDeathKillerKindForPlayer(player->GetGUID());

        // Don't leave a swapped native display behind (it is not saved, but the tracking entry must not linger)
        EverQuest->RestoreNativeDisplayAfterCorpseIllusion(player);

        if (EverQuest->ConfigBardMaxConcurrentSongs != 0)
        {
            std::lock_guard<std::mutex> lock(EverQuest->RuntimeStateMutex);
            EverQuest->PlayerCasterConcurrentBardSongs.erase(player->GetGUID());
        }

        // Apply any pending level cap experience park before the character saves
        if (EverQuest->ConfigPlayerLevelCap != 0)
            EverQuest->ProcessLevelCapStateForPlayer(player);

        // Stop tracking any illusion gear display state
        EverQuest->ClearIllusionTrackingForPlayer(player->GetGUID());

        // Stop tracking the carried light check (the aura itself saves with the character and is re-checked at login)
        EverQuest->ClearCarriedLightTrackingForPlayer(player->GetGUID());

        // Stop tracking any bear form armor shift
        EverQuest->ClearBearFormArmorShiftForPlayer(player->GetGUID());

        // Drop the cast speed helper
        EverQuest->ClearEQCastTimeForPlayer(player);

        // Drop any cross-zone summon that never got picked up, so it cannot fire on a later login
        EverQuest->ClearPendingSummonRequestForPlayer(player->GetGUID());

        // Take any Alliance-line faction bonus aura off its creature while the player is still on the map
        EverQuest->ClearTempFactionBonusForPlayer(player);

        // Stop tracking any temporary faction adjustment state
        EverQuest->ClearTemporaryFactionStateForPlayer(player->GetGUID());

        // Stop tracking the auction "Usable Items" filter state
        EverQuest->SetAuctionUsableFilterActiveForPlayer(player->GetGUID(), false);

        // Drop the cached auction realm filter, it is read back from the database on the next login
        EverQuest->ClearAuctionRealmFilterForPlayer(player);
        EverQuest->ClearAuctionSearchScanForPlayer(player);

        // A secondary class change that was still being cast goes no further (the core's class switch engine holds it on the player, which the
        // logout ends anyway; called off here so nothing is left pending)
        EverQuest->AbandonSecondaryClassChangeForPlayer(player, false);
    }

    bool OnPlayerBeforeTeleport(Player* player, uint32 mapid, float x, float y, float z, float orientation, uint32 options, Unit* /*target*/) override
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // Alliance-line faction bonuses do not survive leaving the zone, and the creature's aura is only reachable before the map switch
        if (player != nullptr && mapid != player->GetMapId())
            EverQuest->ClearTempFactionBonusForPlayer(player);

        // Block non-GMs from entering zones past the configured expansion. A player already standing in a restricted zone is
        // let through, so that the relocation below can always move them (even if their bind is restricted too)
        if (player != nullptr && player->IsGameMaster() == false && mapid != player->GetMapId())
        {
            if (EverQuest->IsMapRestrictedByExpansion(mapid) == true && EverQuest->IsMapRestrictedByExpansion(player->GetMapId()) == false)
            {
                ChatHandler(player->GetSession()).PSendSysMessage("That land has not yet been discovered.");
                return false;
            }
        }

        // A zone that takes a key turns away anyone arriving without it, no matter how they got sent (raid coordinator, summon, zone line)
        if (player != nullptr && mapid != player->GetMapId() && EverQuest->DoesPlayerHaveRequiredKeyForMap(player, mapid) == false)
        {
            ChatHandler(player->GetSession()).PSendSysMessage("You cannot enter {} without {}.", EverQuest->GetZoneNameForMap(mapid),
                EverQuest->GetRequiredKeyItemName(EverQuest->GetRequiredKeyItemIDForMap(mapid)));
            return false;
        }

        // Heading into a dungeon instance the character already has a copy of, so put back the bind the core dropped when their group went away
        EverQuest->TryRestoreInstanceDungeonBindForPlayer(player, mapid);

        // A converted teleport into a zone that has a private copy is aimed at the open world version, so point it at the copy when the character belongs in one
        if (EverQuest->TryRerouteZoneTeleportIntoInstance(player, mapid, x, y, z, orientation, options) == true)
            return false;

        return true;
    }

    // Note: this is AFTER the player changes maps
    void OnPlayerMapChanged(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // T1352: whoever leaves the zone by themselves is not sent on
        EverQuest->EndFullResetArrivalOnMapChange(player);

        // No mount follows into an indoor EQ zone, and an EQ horse fades on a map that doesn't take one
        EverQuest->RemoveEQMountWhereNotAllowed(player);

        // Some zones hold everyone to the ground.  This is also the login into one, since logging in adds the player to the map
        EverQuest->RemoveEQLevitationWhereNotAllowed(player);

        // Some zones have no air, so the breath bar runs everywhere in them
        EverQuest->UpdateAirlessZoneForPlayer(player);

        // A discipline ends at a zone line, as a camp does
        EverQuest->RemoveActiveDisciplines(player);

        // A timed port's token, taken as the player left, comes back if the port didn't land where it was going
        EverQuest->SettleTimedPortTokenOnMapChange(player);

        // Catch map switches that bypass TeleportTo
        EverQuest->ClearTempFactionBonusForPlayer(player);

        // Re-check the light source aura in the new map
        EverQuest->QueueCarriedLightRefreshForPlayer(player);

        // Track entering and leaving raid instances, which drives whether a zone line back in should return the player to theirs
        EverQuest->UpdateRaidLowInstanceStateForPlayer(player);

        // Remember which copy of a dungeon this is, since the core throws its own temporary bind away when the group goes
        EverQuest->UpdateInstanceDungeonStateForPlayer(player);

        // Announce arriving in a private dungeon copy
        if (player->GetSession() != nullptr && player->GetSession()->PlayerLoading() == false)
            EverQuest->SendInstanceDungeonEntryMessageToPlayer(player);

        // Restrict non-GMs to norrath if set
        if (EverQuest->ConfigMapRestrictPlayersToNorrath == true && player->IsGameMaster() == false)
        {
            if (player->GetMap() != nullptr && (player->GetMap()->GetId() < EverQuest->ConfigSystemMapDBCIDMin || player->GetMap()->GetId() > EverQuest->ConfigSystemMapDBCIDMax))
            {
                // Relocation falls back to the EverQuest start position when the character never bound
                if (EverQuest->RelocatePlayerOutOfRestrictedMap(player) == true)
                    ChatHandler(player->GetSession()).PSendSysMessage("You are not permitted to step into Azeroth.");
                return;
            }
        }

        // Catch non-GMs sitting in a zone past the configured expansion (log in, unblockable summons, config changes)
        if (player->IsGameMaster() == false && player->GetMap() != nullptr)
        {
            if (EverQuest->IsMapRestrictedByExpansion(player->GetMap()->GetId()) == true)
            {
                if (EverQuest->RelocatePlayerOutOfRestrictedMap(player) == true)
                    ChatHandler(player->GetSession()).PSendSysMessage("That land has not yet been discovered.");
            }
        }
    }

    void OnPlayerJustDied(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Alliance-line faction bonuses do not survive the caster's death, mirroring EQ death
        EverQuest->ClearTempFactionBonusForPlayer(player);

        // The core has already removed every Crouch aura, applied or not, before this hook (RemoveAllAurasOnDeath from setDeathState, Unit.cpp:5425-5431),
        // so this is the flag sync and a backstop: it also clears PACIFIED and SILENCED left stuck on a character by the older build
        EverQuest->RemoveCrouchOnDeathOrResurrect(player);

        // If a cosmetic illusion is active, swap the native display so the corpse created on release shows the illusion
        EverQuest->ApplyCorpseIllusionNativeDisplayOnDeath(player);

        // Dying removes the light source aura unless the spell persists through death, so re-check it
        EverQuest->QueueCarriedLightRefreshForPlayer(player);
    }

    void OnPlayerReleasedGhost(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // The corpse now exists and copied the swapped native display (and fake race for character-model illusions), so put the real values back
        EverQuest->RestoreNativeDisplayAfterCorpseIllusion(player);

        // Releasing the spirit is what costs experience, so a resurrection accepted before this point costs nothing
        EverQuest->ApplyExpLossForSpiritReleaseForPlayer(player);
    }

    void OnPlayerQuestAccept(Player* player, Quest const* quest) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (EverQuest->IsQuestBlockedByMentorshipForPlayer(player, quest) == false)
            return;
        EverQuest->RefuseMentorshipBlockedQuestForPlayer(player, quest);
    }

    bool OnPlayerBeforeQuestComplete(Player* player, uint32 questID) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        Quest const* quest = sObjectMgr->GetQuestTemplate(questID);
        if (EverQuest->IsQuestBlockedByMentorshipForPlayer(player, quest) == true)
            return false;

        if (EverQuest->IsQuestBlockedByFactionStandingForPlayer(player, quest) == true)
        {
            EverQuest->SendFactionGatedQuestRefusalToPlayer(player, quest);
            return false;
        }
        return true;
    }

    // This is done to ensure repeatable quests give EXP more than once
    void OnPlayerQuestComputeXP(Player* player, Quest const* quest, uint32& xpValue) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        if (EverQuest->ConfigQuestGrantExpOnRepeatCompletion == false)
            return;

        if (quest->GetQuestId() >= EverQuest->ConfigSystemQuestSQLIDMin && quest->GetQuestId() <= EverQuest->ConfigSystemQuestSQLIDMax)
            xpValue = player->CalculateQuestRewardXP(quest);
    }

    void OnPlayerLootItem(Player* player, Item* item, uint32 /*count*/, ObjectGuid lootguid) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->RemoveVisualEquippedItemForCreatureGUIDIfExists(player->GetMap(), lootguid, item->GetTemplate()->ItemId);

        // A corpse stops glowing once its light source is looted
        if (lootguid.IsCreatureOrVehicle() == true)
            EverQuest->RefreshCarriedLightForCreatureCorpse(player->GetMap()->GetCreature(lootguid));

        // A combine that produces more than one item returns them inside a container, so an item coming out of one can still be owed an enchantment
        EverQuest->RestoreRememberedItemEnchantForLootedItem(player, item, lootguid);
    }

    void OnPlayerCreateItem(Player* player, Item* item, uint32 /*count*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // A transform just built the new version of an item, which may be owed the enchantment that its old version was carrying (Slotshift Transform pays its own back)
        EverQuest->RestoreRememberedItemEnchantForCreatedItem(player, item);
    }

    void OnPlayerBeforeLootMoney(Player* player, Loot* loot) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->ApplyZoneWideGroupMoneyShare(player, loot);
    }

    // EQ prices: no reputation discount on EQ items or at EQ vendors, and greedy EQ vendors charge more and pay less
    void OnPlayerGetVendorItemBuyPrice(Player const* /*player*/, Creature const* vendor, ItemTemplate const* itemTemplate, uint32 count, uint32& price) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->UpdateVendorItemBuyPrice(vendor, itemTemplate, count, price);
    }

    void OnPlayerGetVendorItemSellPrice(Player const* /*player*/, Creature const* vendor, Item const* /*item*/, uint32& unitPrice) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        EverQuest->UpdateVendorItemSellPrice(vendor, unitPrice);
    }

    void OnPlayerBeforeLogout(Player* player) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // This runs before the logout save, which is the only window where a borrowed level can be handed back without the character ever being written to the database standing at it
        EverQuest->EndMentorshipForPlayer(player, "you logged out", true);

        // The pets are saved with their stance, and nobody would end the hold after the login
        EverQuestAA->EndPetHold(player, true);

        // Any pending equipment storage commit must have executed before the logout save is queued
        EverQuest->WaitForPendingEquipmentStorageCommitForPlayer(player->GetGUID());
    }

    // The who list: EQ maps are the world Norrath, and the secondary class is the EQ one ("None" without one).  Not in a game identity form (the
    // Ragnarok Online form), whose game names the classes; the two never both apply, so the modules' order doesn't matter
    void OnPlayerWhoListInfo(Player* player, WhoListWorldInfo& info) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (EverQuest->IsMapIDAnEverQuestMap(player->GetMapId()) == true)
            info.World = "Norrath";
        if (EverQuest->IsInGameIdentityForm(player) == true)
            return;
        std::string className = GetEQClassStringFromID(EverQuest->GetCurrentSecondEQClassForPlayer(player));
        std::string::size_type abbreviationStart = className.find(" (");
        if (abbreviationStart != std::string::npos)
            className.erase(abbreviationStart); // "Shadow Knight (SHD)" as Shadow Knight
        info.IsSecondaryClassTheClass = false;
        info.SecondaryClass = className;
    }
};

void AddEverQuestPlayerScripts()
{
    new EverQuest_PlayerScript();
}
