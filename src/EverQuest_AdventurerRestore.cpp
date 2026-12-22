//  Author: Nathan Handley (nathanhandley@protonmail.com)
//  Copyright (c) 2026 Nathan Handley + Automation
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

// MW-DEV stage 8 chunk 8.7: the EverQuest Adventurer restore (.eqadventurer restore), rebuilt on the class system's equipment sets.  In a file of
// its own because EverQuest.cpp reached the object format's section limit (MSVC C1128) when it grew; the loss record and the buff's state stay there

#include "Bag.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Item.h"
#include "Log.h"
#include "Mail.h"
#include "MailMgr.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "WorldSession.h"

#include "EverQuest.h"

#include <map>
#include <sstream>

using namespace std;

static std::string GetEquipmentSlotNameFromSlot(uint8 equipSlot)
{
    switch (equipSlot)
    {
    case EQUIPMENT_SLOT_HEAD:       return "Head";
    case EQUIPMENT_SLOT_NECK:       return "Neck";
    case EQUIPMENT_SLOT_SHOULDERS:  return "Shoulders";
    case EQUIPMENT_SLOT_BODY:       return "Shirt";
    case EQUIPMENT_SLOT_CHEST:      return "Chest";
    case EQUIPMENT_SLOT_WAIST:      return "Waist";
    case EQUIPMENT_SLOT_LEGS:       return "Legs";
    case EQUIPMENT_SLOT_FEET:       return "Feet";
    case EQUIPMENT_SLOT_WRISTS:     return "Wrists";
    case EQUIPMENT_SLOT_HANDS:      return "Hands";
    case EQUIPMENT_SLOT_FINGER1:    return "Finger 1";
    case EQUIPMENT_SLOT_FINGER2:    return "Finger 2";
    case EQUIPMENT_SLOT_TRINKET1:   return "Trinket 1";
    case EQUIPMENT_SLOT_TRINKET2:   return "Trinket 2";
    case EQUIPMENT_SLOT_BACK:       return "Back";
    case EQUIPMENT_SLOT_MAINHAND:   return "Main Hand";
    case EQUIPMENT_SLOT_OFFHAND:    return "Off Hand";
    case EQUIPMENT_SLOT_RANGED:     return "Ranged";
    case EQUIPMENT_SLOT_TABARD:     return "Tabard";
    case MW_EQUIP_GROUP_FACE:       return "Face";  // MW-DEV stage 8: a class's place with no stock slot (chunk 8.7 names it in the restore's mail)
    case MW_EQUIP_GROUP_ARMS:       return "Arms";
    case MW_EQUIP_GROUP_INSTRUMENT: return "Instrument";
    default:                        return "Slot " + std::to_string(uint32(equipSlot));
    }
}

// MW-DEV stage 8 chunk 8.7: the Adventurer restore on the class system's model.  What the character can hold now, and where the restore looks for it:
//   - the stock equipment slots (the active item of each group, its owner the class its choice names) and the class containers of the active classes
//     (client containers 125 to 127: every other item of an active class; a Face or Arms item there may be IN EFFECT): taken here, by the Player's own
//     calls (MoveItemFromInventory, Player::RemoveClassContainerItem), so the stats, the equip spells and the record of items in effect follow;
//   - the keyring: taken here, as before;
//   - MW-DEV stage 9 chunk 9.7: the four carried inventories (EverQuest_AdventurerRestoreBags.cpp): every LOADED one (the selected one in the stock
//     carried slots and each other one at its holder and held bag addresses), contents before bags; a bag that is not EverQuest's but still holds
//     EverQuest items has them moved to empty places of the SAME inventory first (never the bag being emptied), and stays with a note when they have
//     nowhere to go;
//   - every class the character holds that is not active: its set is its character_world_item kind 1 rows, and (chunk 9.7) its stored carried
//     inventory its mw_character_inventory rows, taken through the core (Player::PrepareClassEquipmentMail with withInventory, its rules and its bag
//     rule: CollectNonEverQuestItemsFromStoredClassSets);
//   - NOT taken: the bank (its slots and bags), the mailbox, the auction house, the light source slot (the character's own, never a class's), another
//     world's worn equipment (Ragnarok's world containers), the currency and buyback slots, and an item left in a pre-rewrite profile
//     (mod_everquest_character_class_inventory is read only): the answer names what of those it saw.
// Every EverQuest item stays exactly where it is.  Threads: the GM command runs on the world thread while no map updates its sessions (CMSG_MESSAGECHAT is
// processed thread-unsafe), so the target and the game master (who can be on other maps) cannot act meanwhile; the reads and the one transaction are
// waited for on that thread.  Shared with other threads: only the module's controller data, under RuntimeStateMutex as before
static std::string GetAdventurerRestoreClassSlotText(Player* player, uint8 classSlot)
{
    if (classSlot >= MAX_MW_CLASS_SLOTS || player->GetClassSet().slots[classSlot].IsSet() == false)
        return "no class";
    MWActiveClass const& slot = player->GetClassSet().slots[classSlot];
    MWWorldInfo const* worldInfo = sMWClassMgr->GetWorldInfo(slot.cls.world);
    char const* slotName = classSlot == MW_CLASS_SLOT_PRIMARY ? "Primary" : (classSlot == MW_CLASS_SLOT_SECONDARY ? "Secondary" : "Bonus");
    return (worldInfo != nullptr ? worldInfo->Name + " " : std::string()) + sMWClassMgr->GetClassName(slot.cls) + " (" + slotName + ")";
}

void EverQuestMod::CollectNonEverQuestItemsFromLiveInventory(Player* player, vector<EverQuestAdventurerStrippedItem>& strippedItems, EverQuestAdventurerRestoreReport& report,
    CharacterDatabaseTransaction& transaction)
{
    // Positions are recorded first, since detaching an item changes what the slots hold
    vector<std::pair<std::pair<uint8, uint8>, std::string>> positionsToStrip;

    // The stock slots hold the active item of each group: the class its choice names owns it.  The choice stays as it is when its item goes (it names a
    // class slot, not an item): the slot is empty, and another active class's item for the group stays in that class's container, not active
    for (uint8 equipSlot = EQUIPMENT_SLOT_START; equipSlot < EQUIPMENT_SLOT_END; equipSlot++)
    {
        Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, equipSlot);
        if (item == nullptr || IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == true)
            continue;
        uint8 choice = player->GetEquipmentChoice(equipSlot);
        std::string owner = (choice != MW_EQUIP_CHOICE_NONE && choice <= MAX_MW_CLASS_SLOTS) ? GetAdventurerRestoreClassSlotText(player, uint8(choice - 1)) : std::string("no class");
        positionsToStrip.push_back(std::make_pair(std::make_pair(uint8(INVENTORY_SLOT_BAG_0), equipSlot), "worn, " + GetEquipmentSlotNameFromSlot(equipSlot) + ", by the " + owner));
    }

    // MW-DEV stage 9 chunk 9.7: the backpack, the bags and their contents are the four carried inventories now, walked by the core's iterator
    // (CollectNonEverQuestItemsFromCarriedContents, below); the keyring is the character's own, in no inventory, walked here as before
    for (uint8 keyringSlot = KEYRING_SLOT_START; keyringSlot < KEYRING_SLOT_END; keyringSlot++)
    {
        Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, keyringSlot);
        if (item == nullptr || IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == true)
            continue;
        positionsToStrip.push_back(std::make_pair(std::make_pair(uint8(INVENTORY_SLOT_BAG_0), keyringSlot), "keyring"));
    }

    for (auto const& positionToStrip : positionsToStrip)
    {
        Item* item = player->GetItemByPos(positionToStrip.first.first, positionToStrip.first.second);
        if (item == nullptr)
            continue;
        EverQuestAdventurerStrippedItem strippedItem;
        strippedItem.SourceDescription = positionToStrip.second;
        strippedItem.WasLiveOnPlayer = true;
        player->MoveItemFromInventory(positionToStrip.first.first, positionToStrip.first.second, true);
        strippedItem.StrippedItem = item;
        strippedItems.push_back(strippedItem);
    }

    // MW-DEV stage 9 chunk 9.7: every loaded carried inventory's items that are not EverQuest's and are no bag at a bag place (the bags come last, below)
    CollectNonEverQuestItemsFromCarriedContents(player, strippedItems, report, transaction);

    // The class containers of the active classes (groups 0 to 20): the core takes the item out (its effects off if it was in effect, which only an
    // EverQuest Face or Arms item can be) and deletes its row in this transaction
    for (uint8 classSlot = 0; classSlot < MAX_MW_CLASS_SLOTS; classSlot++)
    {
        if (player->GetClassSet().slots[classSlot].IsSet() == false)
            continue;
        for (uint8 group = 0; group < MW_EQUIP_GROUP_COUNT; group++)
        {
            Item* item = player->GetClassContainerItem(classSlot, group);
            if (item == nullptr || IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == true)
                continue;
            std::string description = GetAdventurerRestoreClassSlotText(player, classSlot) + ", its place at " + GetEquipmentSlotNameFromSlot(group) + " (not active)";
            Item* taken = player->RemoveClassContainerItem(classSlot, group, transaction);
            if (taken == nullptr)
                continue;
            EverQuestAdventurerStrippedItem strippedItem;
            strippedItem.SourceDescription = description;
            strippedItem.WasLiveOnPlayer = true;
            strippedItem.StrippedItem = taken;
            strippedItems.push_back(strippedItem);
        }
    }

    // MW-DEV stage 9 chunk 9.7: the bags of every loaded carried inventory come last, now that everything non-EverQuest inside them is gone (their
    // EverQuest items moved to empty places of the same inventory, all or none, never into the bag being emptied: EverQuest_AdventurerRestoreBags.cpp)
    CollectNonEverQuestBagsFromCarriedInventories(player, strippedItems, report, transaction);
}

// Every class the character holds that is not active, with kind 1 rows: the items that are not EverQuest's, read and checked by the core (a flush, every
// row of the class checked whatever is taken, nothing of it loaded in memory) into plans for the restore's one transaction.  False with the refusal when
// any class's set cannot be read whole: then nothing at all is taken (a set nobody could read would be left with Azeroth items while the buff returns)
// MW-DEV stage 9 chunk 9.7: and its stored carried inventory (withInventory), by the core's bag rule for a filter (a bag goes only when everything in it
// goes); each mail line names where the item was (the set's place, or the stored bags' backpack, bag place or a bag), and each bag the filter named that
// stays as its row gets a note
bool EverQuestMod::CollectNonEverQuestItemsFromStoredClassSets(Player* player, Player* gmPlayer, std::vector<std::pair<uint8, uint32>> const& storedClasses,
    vector<MWClassEquipmentMailPlan>& plans, EverQuestAdventurerRestoreReport& report, std::string& refusal)
{
    std::vector<std::string> keptBagNotes;
    std::string const targetName = player->GetName();
    for (std::pair<uint8, uint32> const& stored : storedClasses)
    {
        // The class: its record's id, else (a class only ever held as the Bonus has no record) its key, the class id for Azeroth and Norrath
        MWClassRecordRow const* record = player->GetClassRecord(stored.first, stored.second);
        MWClassId cls(stored.first, record != nullptr ? record->classId : uint16(stored.second));
        MWWorldInfo const* worldInfo = sMWClassMgr->GetWorldInfo(cls.world);
        std::string className = (worldInfo != nullptr ? worldInfo->Name + " " : std::string()) + sMWClassMgr->GetClassName(cls);

        MWClassEquipmentMailSpec spec;
        spec.filter = [](uint32 entry) { return MWWorlds::GetItemWorld(entry) != MW_WORLD_NORRATH; };
        spec.receiver = gmPlayer->GetGUID().GetCounter();
        spec.expireDays = 90;
        spec.classLeaves = false;
        spec.logName = "Player::PrepareClassEquipmentMail (EverQuest Adventurer restore)";
        spec.withInventory = true;      // MW-DEV stage 9 chunk 9.7: the class's stored carried inventory too, with the filter (the core's bag rule)
        spec.text = [this, targetName, className](uint32 /*mail*/, uint32 /*mails*/, std::vector<MWClassEquipmentMailItem> const& items, std::string& subject, std::string& body)
        {
            subject = "EverQuest Adventurer restore: " + targetName;
            std::ostringstream mailBody;
            mailBody << "Items taken from " << targetName << " by an EverQuest Adventurer restore:";
            for (MWClassEquipmentMailItem const& mailItem : items)
            {
                ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(mailItem.entry);
                mailBody << "\n" << (itemTemplate != nullptr ? itemTemplate->Name1 : std::string("?")) << " (entry " << mailItem.entry << ") - " << className;
                // Chunk 9.7: where it was, by its row (an inventory item's group is only its place's slot number, never a worn place)
                if (mailItem.source.table == MW_CLASS_MAIL_FROM_INVENTORY)
                    mailBody << ", stored bags, " << GetAdventurerRestoreStoredInventoryPlaceText(mailItem.source);
                else
                    mailBody << ", stored set, " << GetEquipmentSlotNameFromSlot(mailItem.group);
            }
            body = mailBody.str();
        };

        MWClassEquipmentMailPlan plan;
        std::string classRefusal;
        if (player->PrepareClassEquipmentMail(cls, stored.second, spec, nullptr, plan, &classRefusal) == false)
        {
            refusal = "the stored set or bags of its " + className + " cannot be read whole (" + classRefusal + "), so nothing was taken and nothing changed.";
            plans.clear();
            return false;
        }
        // The bags the filter named that stay as rows (noted whether or not anything of the class is taken)
        EverQuestAdventurerRestoreReport keptReport;
        AddAdventurerRestoreKeptStoredBagNotes(plan, className, keptReport);
        keptBagNotes.insert(keptBagNotes.end(), keptReport.Notes.begin(), keptReport.Notes.end());
        if (plan.items.empty() == false)
            plans.push_back(std::move(plan));
    }
    report.Notes.insert(report.Notes.end(), keptBagNotes.begin(), keptBagNotes.end());
    return true;
}

// What the restore leaves where it is and says so: the bank, the light source slot, and items left in a pre-rewrite profile that the class system never
// brought over (counted by where the item is now, so a second run says the same).  Reads only (the pre-rewrite table is never written)
void EverQuestMod::AddAdventurerRestoreNotTakenNotes(Player* player, EverQuestAdventurerRestoreReport& report)
{
    uint32 bankItems = 0;
    for (uint8 bankSlot = BANK_SLOT_ITEM_START; bankSlot < BANK_SLOT_ITEM_END; bankSlot++)
        if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, bankSlot))
            if (IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == false)
                bankItems++;
    for (uint8 bankBagSlot = BANK_SLOT_BAG_START; bankBagSlot < BANK_SLOT_BAG_END; bankBagSlot++)
    {
        Bag* bag = player->GetBagByPos(bankBagSlot);
        if (bag == nullptr)
            continue;
        if (IsItemTemplateIDAnEQItemTemplateID(bag->GetEntry()) == false)
            bankItems++;
        for (uint32 bagIndex = 0; bagIndex < bag->GetBagSize(); bagIndex++)
            if (Item* item = bag->GetItemByPos(uint8(bagIndex)))
                if (IsItemTemplateIDAnEQItemTemplateID(item->GetEntry()) == false)
                    bankItems++;
    }
    std::string notTaken = "Not taken, as before: the bank (" + std::to_string(bankItems) + " item(s) there that are not EverQuest's), the mailbox, the auction house";
    if (Item* lightItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, LIGHT_SOURCE_SLOT))
        notTaken += ", the light source slot (" + lightItem->GetTemplate()->Name1 + ")";
    else
        notTaken += ", the light source slot (empty)";
    report.Notes.push_back(notTaken + ".");

    // Rows of a pre-rewrite profile whose item is in no place of the class system (live, a class's rows, a class's carried inventory (MW-DEV stage 9 chunk
    // 9.7), the inbox, a mail, an auction, a bank)
    QueryResult queryResult = CharacterDatabase.Query("SELECT storage.`eqclass`, instance.`itemEntry`, "
        "(SELECT COUNT(*) FROM `character_inventory` live WHERE live.`item` = storage.`item`) + (SELECT COUNT(*) FROM `character_world_item` world WHERE world.`item` = storage.`item`) + "
        "(SELECT COUNT(*) FROM `mw_character_inventory` carried WHERE carried.`item` = storage.`item`) + "
        "(SELECT COUNT(*) FROM `mw_character_combo_inventory` inbox WHERE inbox.`item` = storage.`item`) + (SELECT COUNT(*) FROM `mail_items` mailed WHERE mailed.`item_guid` = storage.`item`) + "
        "(SELECT COUNT(*) FROM `auctionhouse` auction WHERE auction.`itemguid` = storage.`item`) + (SELECT COUNT(*) FROM `account_bank_item` accountBank WHERE accountBank.`item` = storage.`item`) + "
        "(SELECT COUNT(*) FROM `guild_bank_item` guildBank WHERE guildBank.`item_guid` = storage.`item`) "
        "FROM `mod_everquest_character_class_inventory` storage JOIN `item_instance` instance ON instance.`guid` = storage.`item` AND instance.`owner_guid` = storage.`guid` "
        "WHERE storage.`guid` = {}", player->GetGUID().GetCounter());
    if (!queryResult)
        return;
    std::map<uint8, uint32> leftByEQClass;
    do
    {
        Field* fields = queryResult->Fetch();
        if (IsItemTemplateIDAnEQItemTemplateID(fields[1].Get<uint32>()) == true || fields[2].Get<uint64>() != 0)
            continue;
        leftByEQClass[fields[0].Get<uint8>()]++;
    } while (queryResult->NextRow());
    for (auto const& left : leftByEQClass)
    {
        std::string profileName = left.first == EQ_EQCLASS_NONE ? std::string("None") : GetEQClassStringFromID(left.first);
        std::string waiting;
        if (left.first != EQ_EQCLASS_NONE)
        {
            MWClassRecordState state;
            if (player->QueryClassRecordState(MWClassId(MW_WORLD_NORRATH, left.first), left.first, state) == true && state.IsNew() == true)
                waiting = " It is still to be brought over: that happens when the class is next taken, and then a restore would take them.";
        }
        report.Notes.push_back(std::to_string(left.second) + " item(s) that are not EverQuest's are left in the pre-rewrite " + profileName + " profile, which the class system "
            "never brought over (it is read only): not taken." + waiting);
    }
}

// The level half's rule for one Norrath class with a recorded level (the restore and .eqadventurer info): what a restore does, the level it is at now, and
// in words why when it changes nothing.  The Azeroth Primary is never asked (it is not EverQuest's)
EverQuestAdventurerLevelAction EverQuestMod::GetAdventurerRestoreLevelActionForPlayer(Player* player, uint8 eqClassID, uint8 snapshotLevel, uint8& currentLevelOut, std::string& reasonOut)
{
    currentLevelOut = 0;
    reasonOut.clear();
    if (eqClassID == EQ_EQCLASS_NONE)
    {
        reasonOut = "having no Secondary has no level of its own under the class system (the character's level is its Primary's)";
        return EQ_ADVENTURER_LEVEL_NOTE;
    }
    if (eqClassID > EQ_EQCLASS_HIGHEST_ID)
    {
        reasonOut = "not an EverQuest class";
        return EQ_ADVENTURER_LEVEL_NOTE;
    }

    MWClassId cls(MW_WORLD_NORRATH, eqClassID);
    MWClassSet const& classSet = player->GetClassSet();
    for (uint8 classSlot = 0; classSlot < MAX_MW_CLASS_SLOTS; classSlot++)
    {
        MWActiveClass const& slot = classSet.slots[classSlot];
        if (slot.IsSet() == false || slot.cls != cls || slot.key != eqClassID)
            continue;
        currentLevelOut = player->GetClassRealLevel(classSlot);
        if (classSlot == MW_CLASS_SLOT_BONUS)
        {
            reasonOut = "it is the Bonus, whose level is its Primary's while it is the Bonus";
            return currentLevelOut == snapshotLevel ? EQ_ADVENTURER_LEVEL_SAME : EQ_ADVENTURER_LEVEL_NOTE;
        }
        if (currentLevelOut == snapshotLevel)
            return EQ_ADVENTURER_LEVEL_SAME;
        if (snapshotLevel > Player::GetClassMaxLevel(cls))
        {
            reasonOut = "the recorded level is above the class's max level " + std::to_string(uint32(Player::GetClassMaxLevel(cls)));
            return EQ_ADVENTURER_LEVEL_NOTE;
        }
        return classSlot == MW_CLASS_SLOT_PRIMARY ? EQ_ADVENTURER_LEVEL_PRIMARY : EQ_ADVENTURER_LEVEL_SECONDARY;
    }

    if (MWClassRecordRow const* record = player->GetClassRecord(MW_WORLD_NORRATH, eqClassID))
    {
        currentLevelOut = record->level;
        if (currentLevelOut == snapshotLevel)
            return EQ_ADVENTURER_LEVEL_SAME;
        // A record with no mark and no row in a new table, whose pre-rewrite profile is still to be brought over: the import sets its level from that profile
        MWClassRecordState state;
        if (player->QueryClassRecordState(cls, eqClassID, state) == true && state.IsNew() == true)
        {
            QueryResult legacyResult = CharacterDatabase.Query("SELECT `level` FROM `mod_everquest_characters` WHERE `guid` = {} AND `eqclass` = {}", player->GetGUID().GetCounter(), uint32(eqClassID));
            if (legacyResult)
            {
                reasonOut = "its pre-rewrite profile is still to be brought over, which sets its level when the class is next taken";
                return EQ_ADVENTURER_LEVEL_NOTE;
            }
        }
        if (snapshotLevel > Player::GetClassMaxLevel(cls))
        {
            reasonOut = "the recorded level is above the class's max level " + std::to_string(uint32(Player::GetClassMaxLevel(cls)));
            return EQ_ADVENTURER_LEVEL_NOTE;
        }
        return EQ_ADVENTURER_LEVEL_HELD;
    }

    QueryResult legacyResult = CharacterDatabase.Query("SELECT `level` FROM `mod_everquest_characters` WHERE `guid` = {} AND `eqclass` = {}", player->GetGUID().GetCounter(), uint32(eqClassID));
    if (legacyResult)
    {
        currentLevelOut = legacyResult->Fetch()[0].Get<uint8>();
        reasonOut = "it has a pre-rewrite profile that the class system never brought over (read only)";
    }
    else
        reasonOut = "the character no longer holds the class";
    return currentLevelOut == snapshotLevel && legacyResult ? EQ_ADVENTURER_LEVEL_SAME : EQ_ADVENTURER_LEVEL_NOTE;
}

bool EverQuestMod::RestoreAdventurerForPlayer(Player* targetPlayer, Player* gmPlayer, EverQuestAdventurerRestoreReport& reportOut)
{
    if (IsEnabled == false)
    {
        reportOut.FailureReason = "The EverQuest module is disabled.";
        return false;
    }
    if (targetPlayer == nullptr || gmPlayer == nullptr || targetPlayer->GetSession() == nullptr || gmPlayer->GetSession() == nullptr)
    {
        reportOut.FailureReason = "Both the target character and the game master have to be online.";
        return false;
    }
    if (ConfigSystemAdventurerAuraSpellID == 0)
    {
        reportOut.FailureReason = "No EverQuest Adventurer aura spell is configured, so the buff cannot be given back.";
        return false;
    }
    if (ConfigSystemItemTemplateIDMin == 0 || ConfigSystemItemTemplateIDMax == 0)
    {
        reportOut.FailureReason = "The EverQuest item template ID range is not configured, so an EverQuest item cannot be told from a WoW one.";
        return false;
    }

    // MW-DEV stage 8 chunk 8.7: every refusal comes before anything changes.  A class switch under way would move the items and the levels under the
    // restore; another world's form wears that world's gear in the slots; a trade holds items by guid; an item in the engine's inbox has no place yet
    if (targetPlayer->GetClassSet().loaded == false)
    {
        reportOut.FailureReason = "That character's class set is not loaded. Nothing was changed.";
        return false;
    }
    if (targetPlayer->IsClassSwitchPending() == true)
    {
        reportOut.FailureReason = "That character has a class switch under way. Try again once it is done. Nothing was changed.";
        return false;
    }
    if (IsInGameIdentityForm(targetPlayer) == true)
    {
        reportOut.FailureReason = "That character is in another world's form. Try again once it is back in its own. Nothing was changed.";
        return false;
    }
    if (targetPlayer->GetTradeData() != nullptr || (gmPlayer != targetPlayer && gmPlayer->GetTradeData() != nullptr))
    {
        reportOut.FailureReason = "A trade window is open. Try again once it is closed. Nothing was changed.";
        return false;
    }
    // Ending a mentorship saves the character (SaveCharacterAfterMentorshipForPlayer), even on the no-save logout a failed commit needs, so a
    // character in one is refused before anything changes
    if (GetMentorshipRoleForPlayerGUID(targetPlayer->GetGUID()) != EQ_MENTORSHIP_ROLE_NONE)
    {
        reportOut.FailureReason = "That character is in a mentorship. Try again once it has ended. Nothing was changed.";
        return false;
    }
    // T391b: the no-save logout a failed commit needs would still make a dead character's corpse and charge its spirit release's experience
    // (BuildPlayerRepop -> OnPlayerReleasedGhost -> SaveDeathExpLossForPlayer, written at once) while its character row stays unsaved, so a dead
    // character (or one in Spirit of Redemption, which the logout kills) is refused before anything changes
    if (targetPlayer->IsAlive() == false || targetPlayer->HasSpiritOfRedemptionAura() == true)
    {
        reportOut.FailureReason = "That character is dead or a spirit (a ghost, or in Spirit of Redemption). Try again once it is alive. Nothing was changed.";
        return false;
    }
    // MW-DEV stage 9 chunk 9.7: the bags' own refusals (a module's set in the stock carried slots, a class inventory's place whose row was left unloaded,
    // a loot window, a spell cast from an item), still before anything changes
    std::string carriedRefusal;
    if (GetAdventurerRestoreCarriedRefusal(targetPlayer, carriedRefusal) == true)
    {
        reportOut.FailureReason = carriedRefusal;
        return false;
    }
    std::vector<std::pair<uint8, uint32>> storedClasses;
    uint32 inboxRows = 0;
    if (targetPlayer->QueryStoredClassEquipment(storedClasses, inboxRows) == false)
    {
        reportOut.FailureReason = "The character's stored class equipment could not be read. Nothing was changed.";
        return false;
    }
    if (inboxRows != 0)
    {
        reportOut.FailureReason = std::to_string(inboxRows) + " item(s) in the class switch engine's inbox have no place yet (a placement that did not finish). A relog or "
            ".mwequip distribute places them; then try again. Nothing was changed.";
        return false;
    }

    // The stored sets of the classes that are not active, read and checked before anything changes
    vector<MWClassEquipmentMailPlan> plans;
    std::string storedRefusal;
    if (CollectNonEverQuestItemsFromStoredClassSets(targetPlayer, gmPlayer, storedClasses, plans, reportOut, storedRefusal) == false)
    {
        reportOut.FailureReason = "A restore takes the items of every class or none: " + storedRefusal;
        return false;
    }
    AddAdventurerRestoreNotTakenNotes(targetPlayer, reportOut);

    // ONE transaction, waited for: the stored sets' items into their mails (each taken from its class row), the live items (detached from the character by
    // the Player's own calls, in memory first, as every stock mail does), their mails, and the character's inventory as it is now
    uint32 targetGUIDCounter = targetPlayer->GetGUID().GetCounter();
    uint32 gmGUIDCounter = gmPlayer->GetGUID().GetCounter();
    CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
    AppendCharacterRowLockAnchor(transaction, targetGUIDCounter);
    for (MWClassEquipmentMailPlan& plan : plans)
        targetPlayer->AppendClassEquipmentMail(plan, transaction);

    vector<EverQuestAdventurerStrippedItem> strippedItems;
    CollectNonEverQuestItemsFromLiveInventory(targetPlayer, strippedItems, reportOut, transaction);

    // Every live item that came off the character is handed to the GM, in mails of at most MAX_MAIL_ITEMS.  The mails are written here and put into the
    // game master's memory only once the transaction committed (MailDraft::SendMailTo would put them there first)
    struct PendingRestoreMail
    {
        uint32 MailID = 0;
        std::string Subject;
        std::string Body;
        vector<Item*> Items;
    };
    vector<PendingRestoreMail> pendingMails;
    time_t deliverTime = GameTime::GetGameTime().count();
    time_t expireTime = deliverTime + 90 * DAY;
    size_t mailedItemIndex = 0;
    while (mailedItemIndex < strippedItems.size())
    {
        size_t batchEnd = std::min(mailedItemIndex + MAX_MAIL_ITEMS, strippedItems.size());
        PendingRestoreMail pendingMail;
        pendingMail.MailID = sObjectMgr->GenerateMailID();
        pendingMail.Subject = "EverQuest Adventurer restore: " + targetPlayer->GetName();

        // The body has to be complete before the mail is written, so where each item came from is gathered up first
        std::ostringstream mailBody;
        mailBody << "Items taken from " << targetPlayer->GetName() << " by an EverQuest Adventurer restore:";
        for (size_t batchIndex = mailedItemIndex; batchIndex < batchEnd; batchIndex++)
        {
            Item* item = strippedItems[batchIndex].StrippedItem;
            mailBody << "\n" << item->GetTemplate()->Name1 << " (entry " << item->GetEntry() << ") - " << strippedItems[batchIndex].SourceDescription;
        }
        pendingMail.Body = mailBody.str();

        uint8 index = 0;
        CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_INS_MAIL);
        stmt->SetData(index, pendingMail.MailID);
        stmt->SetData(++index, uint8(MAIL_NORMAL));
        stmt->SetData(++index, int8(MAIL_STATIONERY_GM));
        stmt->SetData(++index, uint16(0));
        stmt->SetData(++index, targetGUIDCounter);      // Sent as if from the character itself, so the mail names who it came from
        stmt->SetData(++index, gmGUIDCounter);
        stmt->SetData(++index, pendingMail.Subject);
        stmt->SetData(++index, pendingMail.Body);
        stmt->SetData(++index, true);
        stmt->SetData(++index, uint32(expireTime));
        stmt->SetData(++index, uint32(deliverTime));
        stmt->SetData(++index, uint32(0));
        stmt->SetData(++index, uint32(0));
        stmt->SetData(++index, uint8(MAIL_CHECK_MASK_COPIED));
        transaction->Append(stmt);

        for (size_t batchIndex = mailedItemIndex; batchIndex < batchEnd; batchIndex++)
        {
            // MoveItemFromInventory already cleared any refund data; a class container item's rows were deleted by the core already (a second delete by
            // item is harmless)
            Item* item = strippedItems[batchIndex].StrippedItem;
            item->DeleteFromInventoryDB(transaction);
            if (item->GetState() == ITEM_UNCHANGED)
                item->FSetState(ITEM_CHANGED);
            item->SetOwnerGUID(gmPlayer->GetGUID());
            item->SaveToDB(transaction);

            stmt = CharacterDatabase.GetPreparedStatement(CHAR_INS_MAIL_ITEM);
            stmt->SetData(0, pendingMail.MailID);
            stmt->SetData(1, item->GetGUID().GetCounter());
            stmt->SetData(2, gmGUIDCounter);
            transaction->Append(stmt);
            pendingMail.Items.push_back(item);
        }
        pendingMails.push_back(pendingMail);
        mailedItemIndex = batchEnd;
    }

    // The live inventory rows catch up with everything the sweep took off the character (and the EverQuest items moved out of a bag that went)
    targetPlayer->SaveInventoryAndGoldToDB(transaction);

    if (CharacterDatabase.AsyncCommitTransaction(transaction).m_future.get() == false)
    {
        // Nothing changed in the database.  The live items are off the character in memory (and its save queue thinks it saved them), so the character
        // must load again what the database still holds: every item where it was.  A kick alone is not enough: the kicked session's logout SAVES,
        // writing the stripped state (the characters row, the save hooks) over the database.  So the caller (the GM command, on the world thread
        // while no map updates) marks the session to log out without a save (core 8c1, WorldSession::SetLogoutWithoutSave), kicks it and logs the
        // character out at once, inline, the game master's own included (NeedsLogoutWithoutSave).  The stored sets' plans are destroyed with their items
        for (EverQuestAdventurerStrippedItem const& strippedItem : strippedItems)
            delete strippedItem.StrippedItem;
        LOG_ERROR("module.EverQuest", "EverQuestMod's EverQuest Adventurer restore of player {} (guid {}) for game master {} (guid {}) did not commit; nothing changed in the database, "
            "and the character is logged out without a save (anything since its last save is lost) to load it again", targetPlayer->GetName(), targetGUIDCounter, gmPlayer->GetName(), gmGUIDCounter);
        reportOut.FailureReason = "The database did not take the change, so nothing changed; the character was logged out without a save so that it loads its items "
            "from the database again (anything since its last save, such as position, experience or loot, is lost too).";
        reportOut.NeedsLogoutWithoutSave = true;
        return false;
    }

    // Memory takes what the database holds now: the stored sets' mails (the core), then the live items' mails, both to the game master
    for (MWClassEquipmentMailPlan& plan : plans)
    {
        reportOut.ItemsMailed += uint32(plan.items.size());
        reportOut.MailsSent += uint32(plan.mailIds.size());
        targetPlayer->FinishClassEquipmentMail(plan);
    }
    for (PendingRestoreMail const& pendingMail : pendingMails)
    {
        Mail* mail = new Mail;
        mail->messageID = pendingMail.MailID;
        mail->mailTemplateId = 0;
        mail->subject = pendingMail.Subject;
        mail->body = pendingMail.Body;
        mail->money = 0;
        mail->COD = 0;
        mail->messageType = MAIL_NORMAL;
        mail->stationery = MAIL_STATIONERY_GM;
        mail->sender = targetGUIDCounter;
        mail->receiver = gmGUIDCounter;
        mail->expire_time = expireTime;
        mail->deliver_time = deliverTime;
        mail->checked = MAIL_CHECK_MASK_COPIED;
        mail->state = MAIL_STATE_UNCHANGED;
        for (Item* item : pendingMail.Items)
        {
            mail->AddItem(item->GetGUID().GetCounter(), item->GetEntry());
            gmPlayer->AddMItem(item);
        }
        gmPlayer->AddMail(mail);
        sMailMgr->OnMailSent(gmGUIDCounter);
        gmPlayer->AddNewMailDeliverTime(deliverTime);
        reportOut.ItemsMailed += uint32(pendingMail.Items.size());
        reportOut.MailsSent++;
    }
    targetPlayer->SendClassEquipment();

    // Levels come back only for a character that has a recorded loss, after the items committed
    EverQuestAdventurerLossSnapshot snapshot;
    if (TryGetAdventurerLevelSnapshotForPlayerGUID(targetGUIDCounter, snapshot) == true)
    {
        reportOut.HadLevelSnapshot = true;
        // Walked by class rather than by what the character has now, so a class it no longer holds is reported instead of being passed over in silence
        for (uint8 eqClassID = EQ_EQCLASS_NONE; eqClassID <= EQ_EQCLASS_HIGHEST_ID; eqClassID++)
        {
            // A recorded level of zero means that class had never been played at the time of the loss, so it is left alone
            uint8 snapshotLevel = snapshot.LevelsByEQClass[eqClassID];
            if (snapshotLevel == 0)
                continue;
            std::string className = eqClassID == EQ_EQCLASS_NONE ? std::string("None (the pre-rewrite profile of having no Secondary)") : GetEQClassStringFromID(eqClassID);
            uint8 currentLevel = 0;
            std::string reason;
            EverQuestAdventurerLevelAction action = GetAdventurerRestoreLevelActionForPlayer(targetPlayer, eqClassID, snapshotLevel, currentLevel, reason);
            switch (action)
            {
            case EQ_ADVENTURER_LEVEL_SAME:
                break;
            case EQ_ADVENTURER_LEVEL_NOTE:
                reportOut.Notes.push_back(className + " was level " + std::to_string(uint32(snapshotLevel)) + " at the loss, but " + reason + ", so nothing was put back for it.");
                break;
            case EQ_ADVENTURER_LEVEL_PRIMARY:
            {
                // A Norrath Primary's level is the character's: the stock level change, as GM .mwclass level primary does it (talents are never reset by a
                // level, a build over its allowance is held; the peak level keeps the spells of the highest level it had)
                uint8 previousLevel = targetPlayer->GetLevel();
                targetPlayer->GiveLevel(snapshotLevel);
                targetPlayer->InitTalentForLevel();
                targetPlayer->SetUInt32Value(PLAYER_XP, 0);
                reportOut.Notes.push_back(className + " (the active Primary) moved from level " + std::to_string(uint32(previousLevel)) + " back to level " + std::to_string(uint32(snapshotLevel)) + ".");
                reportOut.ClassLevelsChanged++;
                break;
            }
            case EQ_ADVENTURER_LEVEL_SECONDARY:
            {
                // The Secondary's own level is its record's (it plays at the lower of it and the Primary's): the core's setter, no experience in the new level
                std::string refusal;
                if (targetPlayer->SetClassRealLevel(MW_CLASS_SLOT_SECONDARY, snapshotLevel, &refusal) == false)
                {
                    reportOut.Notes.push_back(className + " (the active Secondary) was not set back to level " + std::to_string(uint32(snapshotLevel)) + ": " + refusal + ".");
                    break;
                }
                reportOut.Notes.push_back(className + " (the active Secondary) moved from level " + std::to_string(uint32(currentLevel)) + " back to level " + std::to_string(uint32(snapshotLevel)) + ".");
                reportOut.ClassLevelsChanged++;
                break;
            }
            case EQ_ADVENTURER_LEVEL_HELD:
            {
                // A class held and not active: its record, written by the core at once
                std::string refusal;
                if (targetPlayer->SetHeldClassLevel(MWClassId(MW_WORLD_NORRATH, eqClassID), eqClassID, snapshotLevel, &refusal) == false)
                {
                    reportOut.Notes.push_back(className + " (held, not active) was not set back to level " + std::to_string(uint32(snapshotLevel)) + ": " + refusal + ".");
                    break;
                }
                reportOut.Notes.push_back(className + " (held, not active) moved from level " + std::to_string(uint32(currentLevel)) + " back to level " + std::to_string(uint32(snapshotLevel)) + ".");
                reportOut.ClassLevelsChanged++;
                break;
            }
            }
        }
    }
    else
        reportOut.Notes.push_back("No recorded loss for this character, so levels were left exactly as they are.");

    // The buff itself
    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(targetPlayer);
    controllerData.AdventurerDisqualified = false;
    SaveAdventurerDisqualifiedForPlayer(targetPlayer);
    ApplyAdventurerAuraStateOnLogin(targetPlayer); // On now, or once a game identity form is off

    LOG_INFO("module.EverQuest", "EverQuestMod restored the EverQuest Adventurer buff on player {} (guid {}) for game master {} (guid {}): {} items mailed across {} mails ({} of them from {} stored class sets), {} class levels reset, recorded loss: {}",
        targetPlayer->GetName(), targetGUIDCounter, gmPlayer->GetName(), gmGUIDCounter, reportOut.ItemsMailed, reportOut.MailsSent, uint32(reportOut.ItemsMailed - strippedItems.size()),
        uint32(plans.size()), reportOut.ClassLevelsChanged, reportOut.HadLevelSnapshot == true ? "yes" : "none (levels untouched)");

    reportOut.Succeeded = true;
    return true;
}
