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

#include "Configuration/Config.h"
#include "GameTime.h"
#include "ObjectMgr.h"
#include "ScriptMgr.h"
#include "LootMgr.h"
#include "ItemTemplate.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "ScriptedGossip.h"

using namespace std;

class EverQuest_AllCreatureScript : public AllCreatureScript
{
public:
    EverQuest_AllCreatureScript() : AllCreatureScript("EverQuest_AllCreatureScript") {}

    // The end of Creature::SelectLevel (spawn, respawn and entry changes), right after the core set full health from the base stats
    void OnCreatureSelectLevel(CreatureTemplate const* /*cinfo*/, Creature* creature) override
    {
        if (EverQuest->IsEnabled == false || creature == nullptr)
            return;
        EverQuest->ApplyWorldBossHealthMultiplier(creature);
    }

    // Runs before the gossip menu is built, so an achievement granted here already counts for that menu's conditions
    bool CanCreatureGossipHello(Player* player, Creature* creature) override
    {
        if (EverQuest->IsEnabled == false || player == nullptr || creature == nullptr)
            return false;
        EverQuest->GrantCreatureGossipHelloAchievement(player, creature);
        EverQuest->ProcessHailKillSpawnsForCreature(creature, player);

        // Research 34 (34-A3 C3, D1861, 13.M8): an EverQuest guildmaster with no ScriptName gets the paid AA reset on the core's own menu.  A
        // scripted guildmaster gets it from HandleGossipHello.  Otherwise the core's menu is unchanged.  AA active is tested before the trainer
        // lookup (review L5), and true is returned only when this menu showed the reset, so later modules' hello hooks run otherwise (L7)
        if (EverQuestAA->IsActive() == false || creature->GetScriptId() != 0)
            return false;
        uint8 eqClass = EverQuestAAMod::GetGuildmasterEQClass(creature);
        if (eqClass == 0 || EverQuestAA->CanOfferPaidReset(player, eqClass) == false)
            return false;
        player->PrepareGossipMenu(creature, creature->GetGossipMenuId(), true);
        if (EverQuestAA->AddPaidResetGossipItem(player, creature) == false)
            return false;
        player->SendPreparedGossip(creature);
        return true;
    }

    // Research 34 (34-A3 C3, 13.M8): the paid AA reset item, from any creature (scripted or not); the sender alone marks it.  With AA active
    // it is always handled here, refused or not, so the core never acts on an item that carries box money.  With AA off the item can't exist,
    // so the hook does nothing and leaves sender 1002 to anyone else (review L3)
    bool CanCreatureGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        if (EverQuest->IsEnabled == false || EverQuestAA->IsActive() == false || player == nullptr)
            return false;
        if (sender != EQ_AA_GOSSIP_SENDER_RESET)
            return false;
        EverQuestAA->PerformPaidReset(player, creature, uint8(std::min<uint32>(action, 255)));
        return true;
    }

    void OnCreatureAddWorld(Creature* creature) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        // Store EverQuest creatures on the tracker
        uint32 mapID = creature->GetMap()->GetId();
        if (mapID >= EverQuest->ConfigSystemMapDBCIDMin && mapID <= EverQuest->ConfigSystemMapDBCIDMax)
        {
            // A dungeon instance copy of a zone holds no raid bosses or raid mini bosses.  The spawn rows are
            // generated that way already, so this only catches spawns that reached the map some other way, like rows left behind by an older generation of the world database
            // A player's own summon (an eye of zomm, which is 'normal' difficulty) is never one of those
            bool isPlayerSummon = creature->IsSummon() == true && (creature->GetOwnerGUID().IsPlayer() == true || creature->GetCreatorGUID().IsPlayer() == true);
            if (isPlayerSummon == false && EverQuest->IsCreatureBlockedFromInstanceMap(creature->GetEntry(), creature->GetMap()) == true)
            {
                creature->DespawnOrUnsummon(Milliseconds(1), Seconds(creature->GetRespawnDelay()));
                return;
            }

            // Despawn creatures that violate spawn restrictions (creature spawn limits, one creature alive per
            // spawn point, spawn group limits), with a respawn timer so the spawn re-rolls on a later cycle
            if (EverQuest->ShouldDespawnCreatureDueToSpawnRestrictions(creature) == true)
            {
                creature->DespawnOrUnsummon(Milliseconds(1), Seconds(creature->GetRespawnDelay()));
                return;
            }
            EverQuest->AddCreatureAsLoaded(creature);
            EverQuest->SetupCreatureEmoteState(creature);
            RestrictCreatureOwnedPetAggroRange(creature);
        }

        uint32 entryID = creature->GetEntry();
        if (entryID < EverQuest->ConfigSystemCreatureTemplateIDMin || entryID > EverQuest->ConfigSystemCreatureTemplateIDMax)
            return;
        SetVisualEquipment(creature);
        ApplyLootWornEffectAuras(creature);
        EverQuest->RefreshCarriedLightForCreatureFromPreloadedLoot(creature);
        SetupRangedAttack(creature);
        SetupSummonedPet(creature);
        EverQuest->SetupCreatureCombatAbilities(creature);
        EverQuest->SetupCreatureSummon(creature);
    }

    void OnCreatureRemoveWorld(Creature* creature) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        // Remove EverQuest creatures from the trackers
        uint32 mapID = creature->GetMap()->GetId();
        if (mapID >= EverQuest->ConfigSystemMapDBCIDMin && mapID <= EverQuest->ConfigSystemMapDBCIDMax)
            EverQuest->RemoveCreatureAsLoaded(creature);
        EverQuest->RemoveCreatureRangedAttackState(creature);
        EverQuest->RemoveCreatureCombatAbilityState(creature);
        EverQuest->RemoveCreatureSummonState(creature);
        EverQuest->RemoveCreatureUnstickState(creature);
        EverQuest->RemoveCreatureSocialAggroState(creature);
        EverQuest->RemoveCreatureEmoteState(creature);
        EverQuest->RemoveCreatureKillSpawnCombatWatchState(creature);
        EverQuest->RemoveVulakLockState(creature);
        EverQuest->RemoveCreatureDefendPlayerWatchState(creature);
        EverQuest->RemoveCreatureAggroPositionState(creature);
        EverQuest->RemoveCreatureAgroZBlockState(creature);
        EverQuest->RemoveCreatureFearDiminishingReturnState(creature);
    }

    void OnAllCreatureUpdate(Creature* creature, uint32 diff) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        // Intentionally before creature ID check, since this only acts on non-EQ creatures
        EverQuest->UpdateNonEQCreatureLeash(creature);
        uint32 entryID = creature->GetEntry();
        if (entryID < EverQuest->ConfigSystemCreatureTemplateIDMin || entryID > EverQuest->ConfigSystemCreatureTemplateIDMax)
            return;
        EverQuest->UpdatePetFidgetSilence(creature);
        EverQuest->UpdateCreatureRangedAttack(creature, diff);
        EverQuest->UpdateCreatureCombatAbilities(creature, diff);
        EverQuest->UpdateCreatureSummon(creature, diff);
        EverQuest->UpdateCreatureUnstick(creature, diff);
        EverQuest->UpdateCreatureScaledSocialAggro(creature, diff);
        EverQuest->UpdateCreatureAgroZBlock(creature, diff);
        EverQuest->UpdateCreatureEmotes(creature, diff);
        EverQuest->UpdateCreatureKillSpawnCombatWatch(creature, diff);
        EverQuest->UpdateVulakLock(creature, diff);
        EverQuest->UpdateCreatureDefendFriendlyPlayers(creature, diff);
        EverQuest->UpdateCreatureDefendFactionRestore(creature);
    }

private:
    void SetupSummonedPet(Creature* creature)
    {
        if (creature->IsSummon() == false || creature->IsPet() == true)
            return;
        if (EverQuest->HasPetDataForCreatureTemplateID(creature->GetEntry()) == false)
            return;
        EverQuestPet petData = EverQuest->GetPetDataForCreatureTemplateID(creature->GetEntry());
        if (petData.NamingType == EQ_PET_NAMING_TYPE_RANDOM)
        {
            creature->SetName(sObjectMgr->GeneratePetName(creature->GetEntry()));
            creature->SetUInt32Value(UNIT_FIELD_PETNUMBER, sObjectMgr->GeneratePetNumber());
            creature->SetUInt32Value(UNIT_FIELD_PET_NAME_TIMESTAMP, uint32(GameTime::GetGameTime().count()));
        }

        // Pet equipment
        if (petData.MainhandItemTemplateID != 0)
            creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0, petData.MainhandItemTemplateID);
        if (petData.OffhandItemTemplateID != 0)
            creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 1, petData.OffhandItemTemplateID);
    }

    void RestrictCreatureOwnedPetAggroRange(Creature* creature)
    {
        if (creature->IsPet() == false && creature->IsSummon() == false)
            return;
        if (creature->GetCharmerOrOwnerGUID().IsCreature() == false)
            return;
        creature->SetDetectionDistance(0.0f);
    }

    // Ranged attack is either if the creature has the special ability for it, or they have a bow+arrow in inventory
    // Note: This is based on TAKP's GetSpecialAbility / HasBowAndArrowEquipped logic
    void SetupRangedAttack(Creature* creature)
    {
        // Only apply this to EQ creatures
        if (EverQuest->HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false
            && EverQuest->HasCreatureLootDataForCreatureTemplateEntryID(creature->GetEntry()) == false)
            return;

        // Reset the ranged visual slot in case this creature object is being recycled (SetVisualEquipment, which runs first, already did for
        // creatures with creature data, and may have put their weapon model bow there)
        if (EverQuest->HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
            creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 2, 0);

        if (EverQuest->ConfigCombatSkillsRangedAttackEnabled == false || EverQuest->ConfigSystemRangedAttackSpellID == 0)
            return;

        // Special ability path
        bool hasSpecialAbility = false;
        float minRange = 0.0f;
        float maxRange = 0.0f;
        int32 damageModPct = 0;
        if (EverQuest->HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == true)
        {
            EverQuestCreature eqCreature = EverQuest->GetCreatureDataForCreatureTemplateID(creature->GetEntry());
            if (eqCreature.RangedAttackEnabled == true)
            {
                hasSpecialAbility = true;
                minRange = (float)eqCreature.RangedAttackMinRange;
                maxRange = (float)eqCreature.RangedAttackMaxRange;
                damageModPct = eqCreature.RangedAttackDamageModPct;
            }
        }

        // Bow + arrow path
        bool hasBow = false;
        bool hasArrow = false;
        uint32 bowVisualItemID = 0;
        if (EverQuest->HasPreloadedLootItemIDsForCreatureGUID(creature->GetMap(), creature->GetGUID()) == true)
        {
            for (uint32 itemTemplateID : EverQuest->GetPreloadedLootIDsForCreatureGUID(creature->GetMap(), creature->GetGUID()))
            {
                uint32 itemTemplateForNPCEquipID = EverQuest->GetNPCEquipItemTemplateIDForItemTemplate(itemTemplateID);
                ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(itemTemplateForNPCEquipID);
                if (!itemTemplate)
                    continue;
                if (itemTemplate->Class == ITEM_CLASS_WEAPON && itemTemplate->SubClass == ITEM_SUBCLASS_WEAPON_BOW)
                {
                    hasBow = true;
                    bowVisualItemID = itemTemplate->ItemId;
                }
                else if (itemTemplate->Class == ITEM_CLASS_PROJECTILE && itemTemplate->SubClass == ITEM_SUBCLASS_ARROW)
                    hasArrow = true;
            }
        }

        if (hasSpecialAbility == false && (hasBow == false || hasArrow == false))
            return;

        // Show the bow (in the ranged virtual slot) so the client renders the arrow projectile when the shot is cast
        // Note, some (all?) creatures don't have a mount point in the cast animation so it disappears. Will try to fix.
        if (hasBow == true)
        {
            creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 2, bowVisualItemID);
            if (creature->GetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0) == 0)
                creature->SetSheath(SHEATH_STATE_RANGED);
        }

        EverQuest->StoreCreatureRangedAttackState(creature, minRange, maxRange, damageModPct);
    }

    void ApplyLootWornEffectAuras(Creature* creature)
    {
        if (EverQuest->HasPreloadedLootItemIDsForCreatureGUID(creature->GetMap(), creature->GetGUID()) == false)
            return;
        for (uint32 itemTemplateID : EverQuest->GetPreloadedLootIDsForCreatureGUID(creature->GetMap(), creature->GetGUID()))
        {
            uint32 wornEffectSpellID = EverQuest->GetWornEffectSpellIDForItemTemplate(itemTemplateID);
            if (wornEffectSpellID == 0)
                continue;
            if (creature->HasAura(wornEffectSpellID) == true)
                continue;
            creature->AddAura(wornEffectSpellID, creature);
        }
    }

    static bool IsRangedInventoryType(uint32 inventoryType)
    {
        return inventoryType == INVTYPE_RANGED || inventoryType == INVTYPE_RANGEDRIGHT || inventoryType == INVTYPE_THROWN;
    }

    void SetVisualEquipment(Creature* creature)
    {
        // Skip non-eq creatures
        if (EverQuest->HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
            return;

        // Roll items for only EQ creatures
        if (EverQuest->HasCreatureLootDataForCreatureTemplateEntryID(creature->GetEntry()))
            EverQuest->RollLootItemsForCreature(creature);

        // Reset
        creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0, 0);
        creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 1, 0);
        creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 2, 0);
        EverQuest->ClearVisualEquippedItemsForCreatureGUID(creature->GetMap(), creature->GetGUID());

        EverQuestCreature eqCreature = EverQuest->GetCreatureDataForCreatureTemplateID(creature->GetEntry());
        if (eqCreature.CanShowHeldLootItems == false)
            return;

        // Prioritize what items to show as worn
        vector<ItemTemplate const*> oneHandWeapons;
        vector<ItemTemplate const*> twoHandWeapons;
        vector<ItemTemplate const*> shields;
        vector<ItemTemplate const*> heldItems;
        vector<ItemTemplate const*> fishingPoles;
        vector<uint32> preloadedLootItemTemplateIDs;
        if (EverQuest->HasPreloadedLootItemIDsForCreatureGUID(creature->GetMap(), creature->GetGUID()) == true)
            preloadedLootItemTemplateIDs = EverQuest->GetPreloadedLootIDsForCreatureGUID(creature->GetMap(), creature->GetGUID());
        for (uint32 itemTemplateID : preloadedLootItemTemplateIDs)
        {
            uint32 itemTemplateForNPCEquipID = EverQuest->GetNPCEquipItemTemplateIDForItemTemplate(itemTemplateID);
            ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(itemTemplateForNPCEquipID);
            if (!itemTemplate)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod::OnCreatureAddWorld failure, as item template ID {} could not be found", itemTemplateID);
                continue;
            }

            // Sort items by types
            if (itemTemplate->Class == ITEM_CLASS_WEAPON)
            {
                if (itemTemplate->SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE)
                    fishingPoles.push_back(itemTemplate);
                else if (itemTemplate->InventoryType == INVTYPE_2HWEAPON)
                    twoHandWeapons.push_back(itemTemplate);
                else if (itemTemplate->InventoryType == INVTYPE_WEAPONMAINHAND || itemTemplate->InventoryType == INVTYPE_WEAPONOFFHAND || itemTemplate->InventoryType == INVTYPE_WEAPON)
                    oneHandWeapons.push_back(itemTemplate);
            }
            else if (eqCreature.CanShowHeldLootShields == true && itemTemplate->Class == ITEM_CLASS_ARMOR && itemTemplate->InventoryType == INVTYPE_SHIELD)
                shields.push_back(itemTemplate);
            else if (itemTemplate->InventoryType == INVTYPE_HOLDABLE)
                heldItems.push_back(itemTemplate);
        }

        // Assign positions
        ItemTemplate const* mainHandItem = nullptr;
        ItemTemplate const* offHandItem = nullptr;
        bool isDualWielding = false;
        bool doHoldFishingPole = (fishingPoles.size() > 0) && (oneHandWeapons.size() == 0) && (twoHandWeapons.size() == 0) && (shields.size() == 0) && (heldItems.size() == 0);
        if (doHoldFishingPole == true)
            mainHandItem = fishingPoles[0];
        else if (twoHandWeapons.size() > 0)
            mainHandItem = twoHandWeapons[0];
        else
        {
            // Mainhand
            if (oneHandWeapons.size() > 0)
                mainHandItem = oneHandWeapons[0];

            // Offhand
            if (shields.size() > 0)
                offHandItem = shields[0];
            else if (oneHandWeapons.size() > 1)
            {
                offHandItem = oneHandWeapons[1];
                isDualWielding = true; // Need this for attacking with offhand
            }
            else if (heldItems.size() > 0)
                offHandItem = heldItems[0];
        }

        // Without anything from the loot, show the creature's own weapon models like EQ does (only for show, so never dual wielding).  A bow
        // (EQ's archers) goes in the ranged slot, drawn in hand when it's all the creature holds
        ItemTemplate const* rangedItem = nullptr;
        if (mainHandItem == nullptr && offHandItem == nullptr)
        {
            if (eqCreature.DefaultHeldMainhandItemID != 0)
                mainHandItem = sObjectMgr->GetItemTemplate(EverQuest->GetNPCEquipItemTemplateIDForItemTemplate(eqCreature.DefaultHeldMainhandItemID));
            if (mainHandItem != nullptr && IsRangedInventoryType(mainHandItem->InventoryType) == true)
            {
                rangedItem = mainHandItem;
                mainHandItem = nullptr;
            }
            bool isMainHandTwoHanded = mainHandItem != nullptr && mainHandItem->InventoryType == INVTYPE_2HWEAPON;
            if (eqCreature.DefaultHeldOffhandItemID != 0 && isMainHandTwoHanded == false)
            {
                offHandItem = sObjectMgr->GetItemTemplate(EverQuest->GetNPCEquipItemTemplateIDForItemTemplate(eqCreature.DefaultHeldOffhandItemID));
                if (offHandItem != nullptr && offHandItem->InventoryType == INVTYPE_SHIELD && eqCreature.CanShowHeldLootShields == false)
                    offHandItem = nullptr;
                if (offHandItem != nullptr && IsRangedInventoryType(offHandItem->InventoryType) == true)
                {
                    if (rangedItem == nullptr)
                        rangedItem = offHandItem;
                    offHandItem = nullptr;
                }
            }
        }
        if (rangedItem != nullptr)
        {
            creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 2, rangedItem->ItemId);
            if (mainHandItem == nullptr && offHandItem == nullptr)
                creature->SetSheath(SHEATH_STATE_RANGED);
        }

        // Show needed visuals
        uint32 mainhandItemID = 0;
        if (mainHandItem != nullptr)
        {
            creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0, mainHandItem->ItemId);
            mainhandItemID = mainHandItem->ItemId;
        }

        uint32 offhandItemID = 0;
        if (offHandItem != nullptr)
        {
            creature->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 1, offHandItem->ItemId);
            offhandItemID = offHandItem->ItemId;
        }

        // Update combat posture and equipped visual tracking
        if (mainHandItem != nullptr || offHandItem != nullptr)
        {
            creature->SetSheath(SHEATH_STATE_MELEE);
            EverQuest->TrackVisualEquippedItemsForCreatureGUID(creature->GetMap(), creature->GetGUID(), mainhandItemID, offhandItemID, isDualWielding);
        }

        // Reset combat type
        creature->UpdateDamagePhysical(BASE_ATTACK);
    }
};

void AddEverQuestAllCreatureScripts()
{
    new EverQuest_AllCreatureScript();
}
