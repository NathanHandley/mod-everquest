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

// Illusions: illusion forms and their looks, mirror image data, illusion objects, levitation rules, the corpse of an illusioned player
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
#include "StringConvert.h"
#include "StringFormat.h"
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

bool EverQuestMod::IsIllusionFormSpell(uint32 spellID)
{
    return IllusionFormSpellIDs.find(spellID) != IllusionFormSpellIDs.end();
}

// An identity's EverQuest look (mod-rowow's world identity: a client hidden form spell) is a look alone, and the client never holds a hidden aura.  So what
// the race's illusion grants (its vision, which the client draws from an aura's marker, and the Troll's regeneration) goes on as an aura of its own, and
// follows the identity through every way it is put on and taken off.  An illusion cast on the character is what shows then, so its race's rules stand alone
void EverQuestMod::UpdateEQIdentityTraitsForPlayer(Player* player)
{
    if (IdentityTraitSpellIDs.empty() == true)
        return;

    uint32 wantedSpellID = 0;
    if (IsInGameIdentityForm(player) == false)
    {
        bool hasCastIllusion = false;
        for (AuraEffect const* transformEffect : player->GetAuraEffectsByType(SPELL_AURA_TRANSFORM))
        {
            if (IsSpellAnEQSpell(transformEffect->GetId()) == false)
                continue;
            EverQuestSpell const& formSpell = GetSpellDataForSpellID(transformEffect->GetId());
            if (transformEffect->GetBase()->IsClientHidden() == true)
            {
                if (formSpell.IdentityTraitSpellID != 0)
                    wantedSpellID = formSpell.IdentityTraitSpellID;
            }
            else if (formSpell.IllusionFormEQRaceID != 0)
                hasCastIllusion = true;
        }
        if (hasCastIllusion == true)
            wantedSpellID = 0;
    }

    for (uint32 traitSpellID : IdentityTraitSpellIDs)
        if (traitSpellID != wantedSpellID && player->HasAura(traitSpellID) == true)
            player->RemoveAurasDueToSpell(traitSpellID);
    if (wantedSpellID != 0 && player->HasAura(wantedSpellID) == false)
        if (SpellInfo const* traitSpellInfo = sSpellMgr->GetSpellInfo(wantedSpellID))
            player->AddAura(traitSpellInfo, MAX_EFFECT_MASK, player); // This overload also takes the dead, who keep their identity
}

void EverQuestMod::LoadIllusionCharacterData()
{
    IllusionCharactersByRaceAndGenderKey.clear();
    IllusionFormSpellIDs.clear();
    IllusionMaxFaceIndex = 0;

    QueryResult queryResult = WorldDatabase.Query("SELECT EQRaceID, Gender, ChrRaceID, DisplayID, AltDisplayID, FaceCount, IsRobeCapable, Scale, CorpseDisplayID FROM mod_everquest_illusion_character;");
    if (!queryResult)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod::LoadIllusionCharacterData found no mod_everquest_illusion_character rows, so illusion forms will use the pre-baked gear displays only");
        return;
    }
    do
    {
        // Pull the data out
        Field* fields = queryResult->Fetch();
        EverQuestIllusionCharacter illusionCharacter;
        illusionCharacter.EQRaceID = fields[0].Get<uint32>();
        illusionCharacter.Gender = fields[1].Get<uint8>();
        illusionCharacter.ChrRaceID = fields[2].Get<uint8>();
        illusionCharacter.DisplayID = fields[3].Get<uint32>();
        illusionCharacter.AltDisplayID = fields[4].Get<uint32>();
        illusionCharacter.FaceCount = fields[5].Get<uint32>();
        illusionCharacter.IsRobeCapable = fields[6].Get<bool>();
        illusionCharacter.Scale = fields[7].Get<float>();
        if (illusionCharacter.Scale <= 0.0f)
            illusionCharacter.Scale = 1.0f;
        illusionCharacter.CorpseDisplayID = fields[8].Get<uint32>();
        uint64 lookupKey = ((uint64)illusionCharacter.EQRaceID << 1) | (uint64)(illusionCharacter.Gender & 1);
        IllusionCharactersByRaceAndGenderKey[lookupKey] = illusionCharacter;
        if (illusionCharacter.FaceCount > 0 && illusionCharacter.FaceCount - 1 > IllusionMaxFaceIndex)
            IllusionMaxFaceIndex = illusionCharacter.FaceCount - 1;
    } while (queryResult->NextRow());

    // The illusion form spells the mod dresses are the ones whose EQ race has a character model (spell data loads before this)
    for (auto& spellDataBySpellID : SpellDataBySpellID)
    {
        uint32 eqRaceID = spellDataBySpellID.second.IllusionFormEQRaceID;
        if (eqRaceID == 0)
            continue;
        if (IllusionCharactersByRaceAndGenderKey.find(((uint64)eqRaceID << 1) | 0) != IllusionCharactersByRaceAndGenderKey.end() ||
            IllusionCharactersByRaceAndGenderKey.find(((uint64)eqRaceID << 1) | 1) != IllusionCharactersByRaceAndGenderKey.end())
            IllusionFormSpellIDs.insert(spellDataBySpellID.first);
    }
}

// MW-DEV 66f (research 20.4; 66e design 6.2): the head the Norrath identity shows: the applied look, else the worn helm (GetShownLookTemplate); a hidden
// head slot shows no helm
uint8 EverQuestMod::GetIllusionHelmHairStyleForPlayer(Player* player)
{
    if (player->HasPlayerFlag(PLAYER_FLAGS_HIDE_HELM))
        return 0;
    return GetIllusionHelmHairStyleForHeadItem(player->GetShownLookTemplate(MW_WORLD_NORRATH, EQUIPMENT_SLOT_HEAD));
}

// 29-E2c: the helm's head geoset for a given head item (null: none shown).  The caller has already applied the hide-helm flag
uint8 EverQuestMod::GetIllusionHelmHairStyleForHeadItem(Item const* headItem)
{
    return GetIllusionHelmHairStyleForHeadItem(headItem != nullptr ? headItem->GetTemplate() : nullptr);
}

// 18.15c-L: the same over the head item's template (the character list has no Item, only equipmentCache's entries)
uint8 EverQuestMod::GetIllusionHelmHairStyleForHeadItem(ItemTemplate const* headItemTemplate)
{
    if (headItemTemplate == nullptr || headItemTemplate->Class != ITEM_CLASS_ARMOR)
        return 0;
    switch (headItemTemplate->SubClass)
    {
        case ITEM_SUBCLASS_ARMOR_LEATHER: return 1;
        case ITEM_SUBCLASS_ARMOR_MAIL: return 2;
        case ITEM_SUBCLASS_ARMOR_PLATE: return 3;
        default: return 0;
    }
}

uint64 EverQuestMod::GetIllusionNativeItemDisplayLookupKey(uint32 itemDisplayID, uint8 chrRaceID, uint8 gender)
{
    return ((uint64)itemDisplayID << 16) | ((uint64)chrRaceID << 8) | (uint64)(gender & 1);
}

void EverQuestMod::LoadIllusionItemDisplayData()
{
    IllusionNativeItemDisplayIDsByLookupKey.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT ItemDisplayInfoID, ChrRaceID, Gender, NativeItemDisplayInfoID FROM mod_everquest_illusion_item_display;");
    if (!queryResult)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod::LoadIllusionItemDisplayData found no mod_everquest_illusion_item_display rows, so illusion characters will wear the shared armor components");
        return;
    }
    do
    {
        Field* fields = queryResult->Fetch();
        uint32 itemDisplayID = fields[0].Get<uint32>();
        uint8 chrRaceID = fields[1].Get<uint8>();
        uint8 gender = fields[2].Get<uint8>();
        uint32 nativeItemDisplayID = fields[3].Get<uint32>();
        IllusionNativeItemDisplayIDsByLookupKey[GetIllusionNativeItemDisplayLookupKey(itemDisplayID, chrRaceID, gender)] = nativeItemDisplayID;
    } while (queryResult->NextRow());
}

uint32 EverQuestMod::GetIllusionNativeItemDisplayID(uint32 itemDisplayID, uint8 chrRaceID, uint8 gender)
{
    if (itemDisplayID == 0)
        return 0;
    auto nativeItr = IllusionNativeItemDisplayIDsByLookupKey.find(GetIllusionNativeItemDisplayLookupKey(itemDisplayID, chrRaceID, gender));
    if (nativeItr == IllusionNativeItemDisplayIDsByLookupKey.end())
        return itemDisplayID;
    return nativeItr->second;
}

void EverQuestMod::LoadIllusionGenericItemDisplayData()
{
    IllusionGenericItemDisplayIDsByLookupKey.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT ChrRaceID, Gender, InventoryType, ArmorSubClass, NativeItemDisplayInfoID FROM mod_everquest_illusion_generic_item_display;");
    if (!queryResult)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod::LoadIllusionGenericItemDisplayData found no mod_everquest_illusion_generic_item_display rows, so WoW armor worn in illusion forms will be hidden");
        return;
    }
    do
    {
        Field* fields = queryResult->Fetch();
        uint8 chrRaceID = fields[0].Get<uint8>();
        uint8 gender = fields[1].Get<uint8>();
        uint8 inventoryType = fields[2].Get<uint8>();
        uint8 armorSubClass = fields[3].Get<uint8>();
        uint32 nativeItemDisplayID = fields[4].Get<uint32>();
        IllusionGenericItemDisplayIDsByLookupKey[GetIllusionGenericItemDisplayLookupKey(chrRaceID, gender, inventoryType, armorSubClass)] = nativeItemDisplayID;
    } while (queryResult->NextRow());
}

uint64 EverQuestMod::GetIllusionGenericItemDisplayLookupKey(uint8 chrRaceID, uint8 gender, uint8 inventoryType, uint8 armorSubClass)
{
    return ((uint64)chrRaceID << 24) | ((uint64)(gender & 1) << 16) | ((uint64)inventoryType << 8) | (uint64)armorSubClass;
}

uint32 EverQuestMod::GetIllusionGenericItemDisplayID(uint8 chrRaceID, uint8 gender, uint8 inventoryType, uint8 armorSubClass)
{
    auto genericItr = IllusionGenericItemDisplayIDsByLookupKey.find(GetIllusionGenericItemDisplayLookupKey(chrRaceID, gender, inventoryType, armorSubClass));
    if (genericItr == IllusionGenericItemDisplayIDsByLookupKey.end())
        return 0;
    return genericItr->second;
}

const EverQuestIllusionCharacter* EverQuestMod::GetIllusionCharacterForRaceAndGender(uint32 eqRaceID, uint8 gender)
{
    if (eqRaceID == 0)
        return nullptr;
    uint64 lookupKey = ((uint64)eqRaceID << 1) | (uint64)(gender & 1);
    auto characterItr = IllusionCharactersByRaceAndGenderKey.find(lookupKey);
    if (characterItr == IllusionCharactersByRaceAndGenderKey.end())
        return nullptr;
    return &characterItr->second;
}

// Slot order must match the client's SMSG_MIRRORIMAGE_DATA layout (see WorldSession::HandleMirrorImageDataRequest)
static EquipmentSlots const EQMirrorImageItemSlots[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT] =
{
    EQUIPMENT_SLOT_HEAD,
    EQUIPMENT_SLOT_SHOULDERS,
    EQUIPMENT_SLOT_BODY,
    EQUIPMENT_SLOT_CHEST,
    EQUIPMENT_SLOT_WAIST,
    EQUIPMENT_SLOT_LEGS,
    EQUIPMENT_SLOT_FEET,
    EQUIPMENT_SLOT_WRISTS,
    EQUIPMENT_SLOT_HANDS,
    EQUIPMENT_SLOT_BACK,
    EQUIPMENT_SLOT_TABARD
};

// The player's own illusion: what it shows now, at its shown gender.  MW-DEV 66f (research 20.4; 66e design 6.2): each slot is world 5's look
// (GetShownLookTemplate: the applied look, else the worn item; a hidden slot draws nothing), so with no look applied the packet is the same bytes as
// before.  The hide-cloak flag still wins first.  The player's own thread, or the map thread a viewer's mirror request runs on (the subject is in view:
// the same map); applied looks are only written on the player's own thread (Player::ApplyLooks)
void EverQuestMod::GetMirrorImageItemDisplayIDsForPlayer(Player* player, uint8 chrRaceID, uint32* itemDisplayIDsOut)
{
    ItemTemplate const* lookItemTemplates[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
    {
        EquipmentSlots equipmentSlot = EQMirrorImageItemSlots[slotIndex];
        if (equipmentSlot == EQUIPMENT_SLOT_BACK && player->HasPlayerFlag(PLAYER_FLAGS_HIDE_CLOAK))
            lookItemTemplates[slotIndex] = nullptr;
        else
            lookItemTemplates[slotIndex] = player->GetShownLookTemplate(MW_WORLD_NORRATH, (uint8)equipmentSlot);
    }
    GetMirrorImageItemDisplayIDs(lookItemTemplates, chrRaceID, player->getGender(), itemDisplayIDsOut);
}

// 29-E2c: the display rules over any item source.  lookItems: the item shown at each mirror slot, in EQMirrorImageItemSlots order (null for none; the
// caller has applied hide-helm and hide-cloak).  gender: the one the remap rows are keyed by
void EverQuestMod::GetMirrorImageItemDisplayIDs(Item const* const* lookItems, uint8 chrRaceID, uint8 gender, uint32* itemDisplayIDsOut)
{
    ItemTemplate const* lookItemTemplates[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
        lookItemTemplates[slotIndex] = lookItems[slotIndex] != nullptr ? lookItems[slotIndex]->GetTemplate() : nullptr;
    GetMirrorImageItemDisplayIDs(lookItemTemplates, chrRaceID, gender, itemDisplayIDsOut);
}

// 18.15c-L: the rules themselves, over item templates (null for none), so the character list can dress a character from equipmentCache alone
void EverQuestMod::GetMirrorImageItemDisplayIDs(ItemTemplate const* const* lookItemTemplates, uint8 chrRaceID, uint8 gender, uint32* itemDisplayIDsOut)
{
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
    {
        EquipmentSlots equipmentSlot = EQMirrorImageItemSlots[slotIndex];
        itemDisplayIDsOut[slotIndex] = 0;

        // Head and shoulders stay empty until the phase 2 attachment models exist - EQ models carry no art for them, and a helm's geoset-hiding data would blank hair geoset 1, which is the entire EQ head mesh
        if (equipmentSlot == EQUIPMENT_SLOT_HEAD || equipmentSlot == EQUIPMENT_SLOT_SHOULDERS)
            continue;
        ItemTemplate const* itemTemplate = lookItemTemplates[slotIndex];
        if (itemTemplate == nullptr)
            continue;
        if (ItemTemplatesByEntryID.find(itemTemplate->ItemId) != ItemTemplatesByEntryID.end())
        {
            // An EQ item: its display, or the native one carrying this race's own EQ armor art (the shared components are laid out for the stock models)
            itemDisplayIDsOut[slotIndex] = GetIllusionNativeItemDisplayID(itemTemplate->DisplayInfoID, chrRaceID, gender);
            continue;
        }

        // A WoW item: its components draw garbage on the EQ layout, so it shows as the untinted native display of its armor material for the slot (cloth, leather, mail, plate; any robe as the basic robe), or as nothing when the slot has no EQ art
        if (itemTemplate->Class == ITEM_CLASS_ARMOR && itemTemplate->SubClass >= ITEM_SUBCLASS_ARMOR_CLOTH && itemTemplate->SubClass <= ITEM_SUBCLASS_ARMOR_PLATE)
            itemDisplayIDsOut[slotIndex] = GetIllusionGenericItemDisplayID(chrRaceID, gender, (uint8)itemTemplate->InventoryType, (uint8)itemTemplate->SubClass);
    }
}

uint64 EverQuestMod::CalculateIllusionCharacterGearSignature(Player* player, uint8 chrRaceID, uint8 faceByte)
{
    // FNV-1a over everything the mirror packet carries that can change midsession, so a change forces a display flip
    uint32 itemDisplayIDs[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    GetMirrorImageItemDisplayIDsForPlayer(player, chrRaceID, itemDisplayIDs);
    uint64 signature = 14695981039346656037ull;
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
    {
        signature ^= (uint64)itemDisplayIDs[slotIndex];
        signature *= 1099511628211ull;
    }
    signature ^= (uint64)faceByte;
    signature *= 1099511628211ull;
    signature ^= (uint64)GetIllusionHelmHairStyleForPlayer(player);
    signature *= 1099511628211ull;
    return signature;
}

// 18.15c-L (MWDevNotes research 18-15f-PLAN.md sections 2 and 3, with Lane CoH's answers): the Norrath look of one character on the character list,
// with no Player: the rules of the character's own illusion in the world (ApplyIllusionCharacterDisplayIfChanged, BuildMirrorImageDataPacketForPlayer)
// over the list's read.  The race is its EverQuest identity's (eqRace, else the guise's), at world 5's identity gender, which keys the model, the face
// check, the look bytes and the armor remap alike (as the apparition does).  False (no look: the client shows stock) when that race has no character
// model whose display the server's store holds
bool EverQuestMod::BuildCharacterEnumLook(uint32 lowGuid, EverQuestEnumLookRow const& row, std::vector<uint8>& lookOut)
{
    lookOut.clear();
    uint32 const eqRaceID = GetEQIdentityRaceIDForCharacter(row);
    if (eqRaceID == 0)
        return false;
    EverQuestIllusionCharacter const* illusionCharacter = GetIllusionCharacterForRaceAndGender(eqRaceID, row.Gender);
    if (illusionCharacter == nullptr || illusionCharacter->DisplayID == 0 || sCreatureDisplayInfoStore.LookupEntry(illusionCharacter->DisplayID) == nullptr)
        return false;
    uint8 const chrRaceID = illusionCharacter->ChrRaceID;

    // The worn items (equipmentCache: "entry enchant" per slot, as Player::BuildEnumData reads it), with hide-helm and hide-cloak applied first
    std::vector<std::string_view> equipment = Acore::Tokenize(row.EquipmentCache, ' ', false);
    auto wornTemplate = [&equipment](uint8 equipmentSlot) -> ItemTemplate const*
    {
        uint32 const entryIndex = uint32(equipmentSlot) * 2;
        if (entryIndex >= equipment.size())
            return nullptr;
        Optional<uint32> itemID = Acore::StringTo<uint32>(equipment[entryIndex]);
        if (!itemID || *itemID == 0)
            return nullptr;
        return sObjectMgr->GetItemTemplate(*itemID);
    };
    ItemTemplate const* lookItemTemplates[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
    {
        EquipmentSlots equipmentSlot = EQMirrorImageItemSlots[slotIndex];
        if ((equipmentSlot == EQUIPMENT_SLOT_BACK && (row.PlayerFlags & PLAYER_FLAGS_HIDE_CLOAK) != 0)
            || (equipmentSlot == EQUIPMENT_SLOT_HEAD && (row.PlayerFlags & PLAYER_FLAGS_HIDE_HELM) != 0))
            lookItemTemplates[slotIndex] = nullptr;
        else
            lookItemTemplates[slotIndex] = wornTemplate(uint8(equipmentSlot));
    }
    uint32 itemDisplayIDs[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    GetMirrorImageItemDisplayIDs(lookItemTemplates, chrRaceID, row.Gender, itemDisplayIDs);

    // The face: out of range is the default face, and the head variant (the tens) only for the character's own picked race
    uint32 faceID = row.FaceID;
    if (IsIllusionFaceValid(illusionCharacter, faceID) == false)
        faceID = 0;
    if (faceID >= EQ_ILLUSION_FACE_HEAD_VARIANT_STEP && row.EQRaceID != illusionCharacter->EQRaceID)
        faceID %= EQ_ILLUSION_FACE_HEAD_VARIANT_STEP;

    EverQuestPlayerStartOptionState originState;
    originState.StartOption = row.StartOption;
    originState.EQRaceID = row.EQRaceID;
    originState.EQHairStyle = row.HairStyle;
    originState.EQHairColor = row.HairColor;
    originState.EQFacialHair = row.FacialHair;
    originState.EQEyeColor = row.EyeColor;
    uint8 hairStyle = 0;
    uint8 hairColor = 0;
    uint8 facialHair = 0;
    uint8 skin = 0;
    GetIllusionLookBytes(originState, row.Gender, chrRaceID, GetIllusionHelmHairStyleForHeadItem(lookItemTemplates[0]), hairStyle, hairColor, facialHair, skin);

    // The race's own size (no size auras off the world); the client takes 100-4000
    uint16 const scaleMilli = uint16(std::clamp<long>(std::lround(illusionCharacter->Scale * 1000.0f), 100, 4000));

    auto put8 = [&lookOut](uint8 value) { lookOut.push_back(value); };
    lookOut.reserve(EQ_ENUM_LOOK_HEADER_SIZE + EQ_ENUM_LOOK_SLOT_STRIDE * EQ_ENUM_LOOK_SLOT_COUNT);
    put8(EQ_ENUM_LOOK_VERSION);
    put8(chrRaceID);
    put8(uint8(scaleMilli & 0xFF));
    put8(uint8(scaleMilli >> 8));
    put8(uint8(row.Gender & 1));
    put8(skin);
    put8(uint8(faceID));
    put8(hairStyle);
    put8(hairColor);
    put8(facialHair);
    put8(EQ_ENUM_LOOK_SLOT_COUNT);
    put8(EQ_ENUM_LOOK_SLOT_STRIDE);
    bool const debugLook = sLog->ShouldLog("module.EverQuest", LOG_LEVEL_DEBUG);   // the slot text is only for the debug line below
    std::string slotText;
    for (int slotIndex = EQ_ENUM_LOOK_FIRST_MIRROR_SLOT; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
    {
        uint32 const displayID = itemDisplayIDs[slotIndex];
        put8(uint8(EQMirrorImageItemSlots[slotIndex]));     // The server's EQUIPMENT_SLOT_* is the client's INVSLOT
        put8(uint8(displayID & 0xFF));
        put8(uint8((displayID >> 8) & 0xFF));
        put8(uint8((displayID >> 16) & 0xFF));
        put8(uint8((displayID >> 24) & 0xFF));
        if (debugLook)
        {
            if (slotText.empty() == false)
                slotText += ',';
            slotText += Acore::StringFormat("{}:{}", uint32(EQMirrorImageItemSlots[slotIndex]), displayID);
        }
    }

    LOG_DEBUG("module.EverQuest", "eqlook: guid {} race {} sex {} face {} hair {}/{} beard {} eye {} scale {} slots {} (eqRace {}, chrRace {})", lowGuid, eqRaceID,
        uint32(row.Gender & 1), faceID, uint32(hairStyle), uint32(hairColor), uint32(facialHair), uint32(skin), uint32(scaleMilli), slotText, row.EQRaceID,
        uint32(chrRaceID));
    return true;
}

// The tens are the head variant, which the client's face rows take for every value below 100, falling back to the plain head where a race has none
bool EverQuestMod::IsIllusionFaceValid(EverQuestIllusionCharacter const* illusionCharacter, uint32 faceID) const
{
    return illusionCharacter != nullptr && faceID < EQ_ILLUSION_FACE_HEAD_VARIANT_STEP * EQ_ILLUSION_FACE_HEAD_VARIANT_STEP
        && (faceID % EQ_ILLUSION_FACE_HEAD_VARIANT_STEP) < illusionCharacter->FaceCount;
}

// Hair style selects the head geoset: 0 = bare head, 1-3 = the EQ helmed heads, and a helm wins over the hair picked at creation.  What was picked is for the character's own EQ race.
// The skin byte is the eye color, which the EQ races' skin rows carry for the Luclin models' eyes
void EverQuestMod::GetIllusionLookBytesForPlayer(Player* player, uint8 chrRaceID, uint8& hairStyleOut, uint8& hairColorOut, uint8& facialHairOut, uint8& skinOut)
{
    GetIllusionLookBytes(GetPlayerOriginState(player), GetEQIdentityGender(player), chrRaceID, GetIllusionHelmHairStyleForPlayer(player), hairStyleOut, hairColorOut,
        facialHairOut, skinOut);
}

// 29-E2c: the same over a given origin state and helm style (the apparition passes its class's head item's style and the cached origin state)
void EverQuestMod::GetIllusionLookBytes(EverQuestPlayerStartOptionState const& originState, uint8 nativeGender, uint8 chrRaceID, uint8 helmHairStyle, uint8& hairStyleOut,
    uint8& hairColorOut, uint8& facialHairOut, uint8& skinOut)
{
    hairStyleOut = helmHairStyle;
    hairColorOut = 0;
    facialHairOut = 0;
    skinOut = 0;
    if (originState.EQRaceID == 0)
        return;
    EverQuestIllusionCharacter const* illusionCharacter = GetIllusionCharacterForRaceAndGender(originState.EQRaceID, nativeGender);
    if (illusionCharacter == nullptr || illusionCharacter->ChrRaceID != chrRaceID)
        return;
    // A helm hides the hair, but the beard and the eyes stay
    facialHairOut = originState.EQFacialHair;
    skinOut = originState.EQEyeColor;
    if (hairStyleOut != 0)
        return;
    hairStyleOut = originState.EQHairStyle;
    hairColorOut = originState.EQHairColor;
}

void EverQuestMod::BuildMirrorImageDataPacketForPlayer(Player* subject, uint8 chrRaceID, uint8 eqFaceByte, WorldPacket& dataOut)
{
    // Field layout must match WorldSession::HandleMirrorImageDataRequest. The face byte carries the EQ face selection (the CharSections face rows blit the EQ head textures into the composite)
    // Skin, hair, hair color and facial hair are the character's own EQ look when the illusion is its own EQ race, and zero for any other
    uint32 itemDisplayIDs[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    GetMirrorImageItemDisplayIDsForPlayer(subject, chrRaceID, itemDisplayIDs);
    uint8 hairStyle = 0;
    uint8 hairColor = 0;
    uint8 facialHair = 0;
    uint8 skin = 0;
    GetIllusionLookBytesForPlayer(subject, chrRaceID, hairStyle, hairColor, facialHair, skin);
    BuildMirrorImageDataPacket(subject->GetGUID(), subject->GetDisplayId(), chrRaceID, subject->getGender(), subject->getClass(), skin, eqFaceByte, hairStyle, hairColor,
        facialHair, subject->GetGuildId(), itemDisplayIDs, dataOut);
}

// 29-E2c: the packet itself, for any unit (the player's own illusion above, the Ability Link apparition below)
void EverQuestMod::BuildMirrorImageDataPacket(ObjectGuid guid, uint32 displayID, uint8 chrRaceID, uint8 gender, uint8 classID, uint8 skin, uint8 eqFaceByte, uint8 hairStyle,
    uint8 hairColor, uint8 facialHair, uint32 guildID, uint32 const* itemDisplayIDs, WorldPacket& dataOut)
{
    dataOut.Initialize(SMSG_MIRRORIMAGE_DATA, 68);
    dataOut << guid;
    dataOut << uint32(displayID);
    dataOut << uint8(chrRaceID);
    dataOut << uint8(gender);
    dataOut << uint8(classID);
    dataOut << uint8(skin);          // skin (carries the EQ eye color)
    dataOut << uint8(eqFaceByte);    // face (carries the EQ face selection)
    dataOut << uint8(hairStyle);
    dataOut << uint8(hairColor);
    dataOut << uint8(facialHair);
    dataOut << uint32(guildID);
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
        dataOut << uint32(itemDisplayIDs[slotIndex]);
}

// 29-E2c (research 29 spec D1226): the one decision behind both of the Norrath handler's apparition answers (ApparitionDisplay and
// BuildApparitionMirrorData), so the core never gets a display without its mirror data.  True when the character has a Norrath class seated, the slot
// asked about is one of them (or 0xFF: no seated class owns the partner spell, so the worn items), its EverQuest identity has an EQ race
// (GetEQIdentityRaceIDForPlayer) and that race has a character model at the native gender.  Stateless (never the shown display, gender, form or auras)
// and memory only: the origin state is read from its cache only (warmed at login), and no database is touched.  reasonOut: why not, for .eqidentitylook
bool EverQuestMod::TryResolveEQIdentityForApparition(Player* player, uint8 classSlot, EverQuestApparitionIdentity& identityOut, std::string* reasonOut)
{
    identityOut = EverQuestApparitionIdentity();
    auto refuse = [reasonOut](char const* reason)
    {
        if (reasonOut != nullptr)
            *reasonOut = reason;
        return false;
    };
    if (player == nullptr)
        return refuse("no player");
    if (IsEnabled == false)
        return refuse("mod-everquest is disabled");

    MWClassSet const& classSet = player->GetClassSet();
    if (classSet.loaded == false)
        return refuse("no class set loaded");
    bool hasNorrathClass = false;
    for (uint8 slot = 0; slot < MAX_MW_CLASS_SLOTS; ++slot)
        if (classSet.slots[slot].IsSet() == true && classSet.slots[slot].cls.world == MW_WORLD_NORRATH)
            hasNorrathClass = true;
    if (hasNorrathClass == false)
        return refuse("no EverQuest class seated");
    if (classSlot != 0xFF && (classSlot >= MAX_MW_CLASS_SLOTS || classSet.slots[classSlot].IsSet() == false || classSet.slots[classSlot].cls.world != MW_WORLD_NORRATH))
        return refuse("the class slot holds no EverQuest class");

    if (TryGetCachedPlayerOriginState(player, identityOut.OriginState) == false)
        return refuse("origin state not cached (not logged in yet)");
    identityOut.NativeGender = GetEQIdentityGender(player);     // Research 18 chunk 18.5: the EverQuest identity's gender (world 5's)
    identityOut.EQRaceID = GetEQIdentityRaceIDForPlayer(player, identityOut.OriginState, &identityOut.GuiseItemID, &identityOut.GuiseFormSpellID);
    identityOut.FromGuise = identityOut.OriginState.EQRaceID == 0;
    if (identityOut.EQRaceID == 0)
        return refuse("no EverQuest race (no eqRace, and no guise chain)");
    identityOut.Character = GetIllusionCharacterForRaceAndGender(identityOut.EQRaceID, identityOut.NativeGender);
    if (identityOut.Character == nullptr || identityOut.Character->DisplayID == 0)
    {
        identityOut.Character = nullptr;
        return refuse("the EverQuest race has no character model at the native gender");
    }
    // The core refuses a display its store does not hold, so never claim one
    if (sCreatureDisplayInfoStore.LookupEntry(identityOut.Character->DisplayID) == nullptr)
    {
        identityOut.Character = nullptr;
        return refuse("display not in the server's CreatureDisplayInfo store");
    }
    return true;
}

// 29-E2c: the apparition's SMSG_MIRRORIMAGE_DATA from a resolved identity.  Never fails: every byte has a fallback (a bad face is the default face, an
// empty slot is 0), so BuildApparitionMirrorData agrees with ApparitionDisplay.  The display is the identity's DisplayID, the one ApparitionDisplay
// gave the core and the core has already set on the apparition before it asks for this packet
void EverQuestMod::BuildApparitionMirrorDataPacket(Player* player, ObjectGuid apparitionGUID, uint8 classSlot, EverQuestApparitionIdentity const& identity, WorldPacket& dataOut)
{
    EverQuestIllusionCharacter const* illusionCharacter = identity.Character;
    uint8 chrRaceID = illusionCharacter->ChrRaceID;

    // The class's items (GetClassLookItem has applied hide-helm and hide-cloak).  An EverQuest class has no shirt or tabard (they are not in its
    // equipment groups, so the stock ones belong to another class): 0 for a class slot, the worn ones for 0xFF
    Item const* lookItems[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
    {
        EquipmentSlots equipmentSlot = EQMirrorImageItemSlots[slotIndex];
        if (classSlot != 0xFF && (equipmentSlot == EQUIPMENT_SLOT_BODY || equipmentSlot == EQUIPMENT_SLOT_TABARD))
            lookItems[slotIndex] = nullptr;
        else
            lookItems[slotIndex] = player->GetClassLookItem(classSlot, uint8(equipmentSlot));
    }
    uint32 itemDisplayIDs[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    GetMirrorImageItemDisplayIDs(lookItems, chrRaceID, identity.NativeGender, itemDisplayIDs);

    // The face rules of ApplyIllusionCharacterDisplayIfChanged: out of range is the default face, and the head variant (the tens) only for the
    // character's own picked race
    uint32 faceID = GetCachedIllusionFaceIDForPlayer(player);
    if (IsIllusionFaceValid(illusionCharacter, faceID) == false)
        faceID = 0;
    if (faceID >= EQ_ILLUSION_FACE_HEAD_VARIANT_STEP && identity.OriginState.EQRaceID != illusionCharacter->EQRaceID)
        faceID %= EQ_ILLUSION_FACE_HEAD_VARIANT_STEP;

    uint8 hairStyle = 0;
    uint8 hairColor = 0;
    uint8 facialHair = 0;
    uint8 skin = 0;
    GetIllusionLookBytes(identity.OriginState, identity.NativeGender, chrRaceID, GetIllusionHelmHairStyleForHeadItem(player->GetClassLookItem(classSlot, EQUIPMENT_SLOT_HEAD)),
        hairStyle, hairColor, facialHair, skin);

    BuildMirrorImageDataPacket(apparitionGUID, illusionCharacter->DisplayID, chrRaceID, identity.NativeGender, player->getClass(), skin, uint8(faceID), hairStyle,
        hairColor, facialHair, player->GetGuildId(), itemDisplayIDs, dataOut);
}

bool EverQuestMod::TryGetIllusionCharacterMirrorDataForPlayer(Player* subject, uint8& chrRaceIDOut, uint8& eqFaceByteOut)
{
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto illusionStateItr = PlayerIllusionStatesByPlayerGUID.find(subject->GetGUID());
        if (illusionStateItr != PlayerIllusionStatesByPlayerGUID.end() && illusionStateItr->second.CharacterEntry != nullptr)
        {
            chrRaceIDOut = illusionStateItr->second.CharacterEntry->ChrRaceID;
            eqFaceByteOut = illusionStateItr->second.CharacterFaceByte;
            return true;
        }
    }
    return false;
}

uint32 EverQuestMod::GetActiveShapeshiftModelIDForPlayer(Player* player)
{
    // Zero means no shapeshift form with its own model is active (like stances and other model-less forms)
    Unit::AuraEffectList const& shapeshiftAuras = player->GetAuraEffectsByType(SPELL_AURA_MOD_SHAPESHIFT);
    if (shapeshiftAuras.empty() == true)
        return 0;
    return player->GetModelForForm(player->GetShapeshiftForm(), shapeshiftAuras.front()->GetId());
}

void EverQuestMod::ApplyIllusionCharacterDisplayIfChanged(Player* player, EverQuestPlayerIllusionState* illusionState)
{
    const EverQuestIllusionCharacter* illusionCharacter = illusionState->CharacterEntry;

    // The EQ face selection rides the hair style byte of the mirror packet (EQ heads bake the face into the head texture), and out-of-range selections fall back to the race's default face
    uint32 selectedFaceID = GetIllusionFaceIDForPlayer(player);
    if (IsIllusionFaceValid(illusionCharacter, selectedFaceID) == false)
        selectedFaceID = 0;
    // The head variant (the tens) was picked for the character's own EQ race, like the hair and eyes, so any other race shows its plain head
    if (selectedFaceID >= EQ_ILLUSION_FACE_HEAD_VARIANT_STEP && GetPlayerOriginState(player).EQRaceID != illusionCharacter->EQRaceID)
        selectedFaceID %= EQ_ILLUSION_FACE_HEAD_VARIANT_STEP;
    illusionState->CharacterFaceByte = (uint8)selectedFaceID;

    // The mirror flag must be on before any display change reaches the client, since the flag is what makes it request the packet
    if (player->HasUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE) == false)
        player->SetUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE);

    // Something else stomping the model (a core transform reapply, a shapeshift ending) just needs the display taken back, and that display change alone makes every client re-request the mirror packet
    uint64 gearSignature = CalculateIllusionCharacterGearSignature(player, illusionCharacter->ChrRaceID, illusionState->CharacterFaceByte);
    uint32 desiredDisplayID = illusionState->CharacterUsingAltDisplay ? illusionCharacter->AltDisplayID : illusionCharacter->DisplayID;
    float desiredObjectScale = GetObjectScaleWithSizeAuras(player, illusionCharacter->Scale); // Shrink and Grow scale the illusion's own size
    bool isObjectScaleOff = std::fabs(player->GetObjectScale() - desiredObjectScale) > 0.001f; // A core re-set of the same display resets the object scale to 1
    if (player->GetDisplayId() != desiredDisplayID || isObjectScaleOff == true)
    {
        illusionState->CharacterGearSignature = gearSignature;
        player->SetDisplayId(desiredDisplayID, desiredObjectScale); // The size rides the object scale so held items and mounts follow it
        SendMirrorImageDataToNearbyPlayers(player, illusionState);
        return;
    }

    // The client only reapplies mirror packet data when the display id value actually changes, so flip between the two identical-model displays whenever something the packet carries has changed
    if (gearSignature == illusionState->CharacterGearSignature)
        return;
    illusionState->CharacterGearSignature = gearSignature;
    illusionState->CharacterUsingAltDisplay = !illusionState->CharacterUsingAltDisplay;
    player->SetDisplayId(illusionState->CharacterUsingAltDisplay ? illusionCharacter->AltDisplayID : illusionCharacter->DisplayID, desiredObjectScale);
    SendMirrorImageDataToNearbyPlayers(player, illusionState);
}

float EverQuestMod::GetObjectScaleWithSizeAuras(Player* player, float baseScale)
{
    // The core's RecalculateObjectScale adds scale auras onto a size of 1, so a display set at its own size has to carry them itself
    int32 scaleAuraPercent = player->GetTotalAuraModifier(SPELL_AURA_MOD_SCALE) + player->GetTotalAuraModifier(SPELL_AURA_MOD_SCALE_2);
    return std::max(0.1f, baseScale * (1.0f + float(scaleAuraPercent) / 100.0f));
}

bool EverQuestMod::IsSpellASizeChangeSpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;
    return spellInfo->HasAura(SPELL_AURA_MOD_SCALE) == true || spellInfo->HasAura(SPELL_AURA_MOD_SCALE_2) == true;
}

void EverQuestMod::SendMirrorImageDataToNearbyPlayers(Player* player, EverQuestPlayerIllusionState* illusionState)
{
    // MW-DEV 66f: what the EverQuest body now draws, for the transmog proof (module.EverQuest.mirror at DEBUG; only when the look changed)
    if (illusionState->CharacterEntry != nullptr && sLog->ShouldLog("module.EverQuest.mirror", LOG_LEVEL_DEBUG))
    {
        uint32 itemDisplayIDs[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
        GetMirrorImageItemDisplayIDsForPlayer(player, illusionState->CharacterEntry->ChrRaceID, itemDisplayIDs);
        std::string slotText;
        for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
            slotText += fmt::format("{}{}={}", slotIndex == 0 ? "" : " ", uint32(EQMirrorImageItemSlots[slotIndex]), itemDisplayIDs[slotIndex]);
        LOG_DEBUG("module.EverQuest.mirror", "EverQuest mirror of {} ({}): displays {} helm {} shown world {} field world {}", player->GetName(),
            player->GetGUID().GetCounter(), slotText, uint32(GetIllusionHelmHairStyleForPlayer(player)), uint32(player->GetShownIdentityWorld()),
            uint32(player->GetLookFieldWorld()));
    }

    // Handing every nearby client the mirror data BEFORE the batched display id change reaches them means the model is rebuilt with the data already in hand rather than after its own request round trip
    if (player->IsInWorld() == false)
        return;
    WorldPacket data;
    BuildMirrorImageDataPacketForPlayer(player, illusionState->CharacterEntry->ChrRaceID, illusionState->CharacterFaceByte, data);
    player->SendMessageToSet(&data, true);
}

// T1328 point 11: a transform that isn't dressed here (an illusion of a race without a character model such as the imp, a polymorph) shows over the dressed body
// when the core picks it, which is the newest one, or any harmful one.  The dressed body stays tracked under it and leaves its display alone until it ends
bool EverQuestMod::YieldIllusionDisplayToOtherTransform(Player* player, EverQuestPlayerIllusionState* illusionState, bool isShapeshiftModelActive)
{
    if (illusionState->CharacterEntry == nullptr)
        return false;
    bool isForced = false;
    AuraEffect* shownTransform = player->GetShownTransformEffect(&isForced);
    if (shownTransform == nullptr || shownTransform->GetId() == illusionState->FormSpellID)
        return false;
    if (isShapeshiftModelActive == true && isForced == false)
        return false; // The core shows the shapeshift form's model over a harmless transform

    // The client would compose the other model as a dressed character
    if (player->HasUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE) == true)
        player->RemoveUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE);

    // Should the dressed body have been put over it, the core sets the transform's own display again
    if (player->GetDisplayId() == illusionState->CharacterEntry->DisplayID || player->GetDisplayId() == illusionState->CharacterEntry->AltDisplayID)
        shownTransform->HandleEffect(player, AURA_EFFECT_HANDLE_SEND_FOR_CLIENT, true);
    return true;
}

void EverQuestMod::ApplyIllusionGearDisplayIfChanged(Player* player, EverQuestPlayerIllusionState* illusionState)
{
    // Shapeshift forms with their own model (druid forms, ghost wolf) show over the illusion
    uint32 shapeshiftModelID = GetActiveShapeshiftModelIDForPlayer(player);
    if (YieldIllusionDisplayToOtherTransform(player, illusionState, shapeshiftModelID != 0) == true)
        return;
    if (shapeshiftModelID != 0)
    {
        // A druid who picked a different look for this form wears that instead
        uint32 druidFormDisplayID = 0;
        float druidFormDisplayScale = 1.0f;
        bool showFormModel = true;
        if (TryGetDruidFormDisplayForPlayer(player, GetDruidFormTypeForShapeshiftForm(player->GetShapeshiftForm()), druidFormDisplayID, druidFormDisplayScale) == true)
        {
            if (druidFormDisplayID == 0)
                showFormModel = false;
            else
                shapeshiftModelID = druidFormDisplayID;
        }

        if (showFormModel == true)
        {
            // Lift the mirror flag while the form shows, or the client would compose the shapeshift model as a dressed character
            if (player->HasUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE) == true)
                player->RemoveUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE);
            float formObjectScale = GetObjectScaleWithSizeAuras(player, druidFormDisplayScale);
            if (player->GetDisplayId() != shapeshiftModelID || std::fabs(player->GetObjectScale() - formObjectScale) > 0.001f)
                player->SetDisplayId(shapeshiftModelID, formObjectScale);
            return;
        }
    }

    // The form renders as its race's dressable character model through the mirror image packet; a form without one keeps the core's transform display
    if (illusionState->CharacterEntry != nullptr)
        ApplyIllusionCharacterDisplayIfChanged(player, illusionState);
}

void EverQuestMod::ApplyIllusionGearDisplayOnFormAuraApply(Player* player, uint32 formSpellID)
{
    // Track the player illusion state
    EverQuestPlayerIllusionState* illusionState = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        illusionState = &PlayerIllusionStatesByPlayerGUID[player->GetGUID()];
    }
    illusionState->FormSpellID = formSpellID;
    illusionState->RefreshTimerMS = 0;

    // Forms whose EQ race has a character model version render dressed through the mirror image packet
    // MergedWorlds (Nathan 2026-11-22): the character's own sex: a male tagged druid form loaded ahead of the guise on login dressed a female
    // character's guise as the male model.  Research 18 chunk 18.5: the EverQuest identity's gender (world 5's), the native one for an older character
    illusionState->CharacterEntry = GetIllusionCharacterForRaceAndGender(GetSpellDataForSpellID(formSpellID).IllusionFormEQRaceID, GetEQIdentityGender(player));
    illusionState->CharacterUsingAltDisplay = false;
    illusionState->CharacterGearSignature = 0;

    // A leftover mirror flag from a previous form must not linger on a form without a character model
    if (illusionState->CharacterEntry == nullptr && player->HasUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE) == true)
        player->RemoveUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE);

    // MW-DEV 66f (the Integrator's Q2): a dressed EverQuest body shows Norrath's identity, so the visible fields carry world 5's looks (its weapons:
    // 66e E13).  This hook sees every such form, mod-rowow's world identity guise included (it is an aura like any other), and the re-applied one at
    // login (the shown world is memory only).  mod-rowow owns Midgard (1); world 5 and its end are this module's alone
    UpdateShownIdentityWorldForIllusion(player, illusionState->CharacterEntry != nullptr);

    // Override the model with a gear-matched version
    ApplyIllusionGearDisplayIfChanged(player, illusionState);
}

void EverQuestMod::HandleIllusionFormAuraRemove(Player* player, uint32 spellID)
{
    if (IsIllusionFormSpell(spellID) == false)
        return;

    // Cleanup tracking
    bool wasCharacterEntryActive = false;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto illusionStateItr = PlayerIllusionStatesByPlayerGUID.find(player->GetGUID());
        if (illusionStateItr == PlayerIllusionStatesByPlayerGUID.end())
            return;
        if (illusionStateItr->second.FormSpellID != spellID)
        {
            // A different form fell off, so the tracked form is still active and the next refresh cycle covers any display change
            return;
        }
        wasCharacterEntryActive = illusionStateItr->second.CharacterEntry != nullptr;
        PlayerIllusionStatesByPlayerGUID.erase(illusionStateItr);
    }

    // The flag removal lands in the same client update block as the core's display restore, so the plain model comes back clean (a swapped-in form below re-sets the flag if it also renders as a character)
    if (wasCharacterEntryActive == true && player->HasUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE) == true)
        player->RemoveUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE);

    // If there's another form, swap in.  The one the core shows goes first, as several can be on
    if (AuraEffect const* shownTransform = player->GetShownTransformEffect())
    {
        if (IsIllusionFormSpell(shownTransform->GetId()) == true)
        {
            ApplyIllusionGearDisplayOnFormAuraApply(player, shownTransform->GetId());
            return;
        }
    }
    for (auto const& appliedAuraItr : player->GetAppliedAuras())
    {
        AuraApplication const* appliedAurApp = appliedAuraItr.second;
        if (appliedAurApp == nullptr || appliedAurApp->GetBase() == nullptr)
            continue;
        uint32 appliedSpellID = appliedAurApp->GetBase()->GetId();
        if (IsIllusionFormSpell(appliedSpellID) == false)
            continue;
        ApplyIllusionGearDisplayOnFormAuraApply(player, appliedSpellID);
        return;
    }

    // MW-DEV 66f: no dressed form left, so Norrath's identity is no longer shown
    if (wasCharacterEntryActive == true)
        UpdateShownIdentityWorldForIllusion(player, false);
}

// MW-DEV 66f: on, Norrath (5); off, back to Azeroth only while the shown world is still Norrath, so another module's world (mod-rowow's Midgard) is never
// overwritten.  SetShownIdentityWorld is a no-op when unchanged.  The player's own thread
void EverQuestMod::UpdateShownIdentityWorldForIllusion(Player* player, bool showsEverQuestBody)
{
    if (showsEverQuestBody == true)
        player->SetShownIdentityWorld(MW_WORLD_NORRATH);
    else if (player->GetShownIdentityWorld() == MW_WORLD_NORRATH)
        player->SetShownIdentityWorld(MW_WORLD_AZEROTH);
}

void EverQuestMod::RefreshIllusionGearDisplayForPlayer(Player* player)
{
    EverQuestPlayerIllusionState* illusionState = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto illusionStateItr = PlayerIllusionStatesByPlayerGUID.find(player->GetGUID());
        if (illusionStateItr == PlayerIllusionStatesByPlayerGUID.end())
            return;
        illusionState = &illusionStateItr->second;
    }
    ApplyIllusionGearDisplayIfChanged(player, illusionState);
}

void EverQuestMod::UpdatePlayerIllusionGearDisplay(Player* player, uint32 diffInMS)
{
    // Zero (or below) disables the periodic check
    if (ConfigIllusionGearRefreshTimeInMS <= 0)
        return;

    EverQuestPlayerIllusionState* illusionState = nullptr;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto illusionStateItr = PlayerIllusionStatesByPlayerGUID.find(player->GetGUID());
        if (illusionStateItr == PlayerIllusionStatesByPlayerGUID.end())
            return;
        illusionState = &illusionStateItr->second;
    }

    // Light periodic check, since unequips and the show-helm interface toggle have no hooks
    illusionState->RefreshTimerMS += diffInMS;
    if (illusionState->RefreshTimerMS < ConfigIllusionGearRefreshTimeInMS)
        return;
    illusionState->RefreshTimerMS = 0;
    ApplyIllusionGearDisplayIfChanged(player, illusionState);
}

void EverQuestMod::ClearIllusionTrackingForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    PlayerIllusionStatesByPlayerGUID.erase(playerGUID);
}

void EverQuestMod::LoadIllusionObjectData()
{
    IllusionObjectsByMapID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT MapID, X, Y, Z, DisplayID, IsTree FROM mod_everquest_illusion_object;");
    if (!queryResult)
    {
        LOG_INFO("module.EverQuest", "EverQuestMod::LoadIllusionObjectData found no mod_everquest_illusion_object rows, so object illusions will always fall back to their form model");
        return;
    }
    uint32 loadedObjectCount = 0;
    do
    {
        // Pull the data out
        Field* fields = queryResult->Fetch();
        uint32 mapID = fields[0].Get<uint32>();
        EverQuestIllusionObject illusionObject;
        illusionObject.X = fields[1].Get<float>();
        illusionObject.Y = fields[2].Get<float>();
        illusionObject.Z = fields[3].Get<float>();
        illusionObject.DisplayID = fields[4].Get<uint32>();
        illusionObject.IsTree = fields[5].Get<bool>();
        IllusionObjectsByMapID[mapID].push_back(illusionObject);
        loadedObjectCount++;
    } while (queryResult->NextRow());
    LOG_INFO("module.EverQuest", "EverQuestMod::LoadIllusionObjectData loaded {} illusion objects across {} maps", loadedObjectCount, (uint32)IllusionObjectsByMapID.size());
}

uint8 EverQuestMod::GetIllusionObjectClassForSpellID(uint32 spellID)
{
    auto spellDataItr = SpellDataBySpellID.find(spellID);
    if (spellDataItr == SpellDataBySpellID.end())
        return EQ_ILLUSION_OBJECT_CLASS_NONE;
    return spellDataItr->second.IllusionObjectClass;
}

uint8 EverQuestMod::GetIllusionObjectClassForFormSpellID(uint32 spellID)
{
    // The parent spell carries the object class too, for its cast check, but its aura only holds the spell's other effects.  Only the form changes the look
    auto spellDataItr = SpellDataBySpellID.find(spellID);
    if (spellDataItr == SpellDataBySpellID.end())
        return EQ_ILLUSION_OBJECT_CLASS_NONE;
    if (spellDataItr->second.IllusionFormEQRaceID == 0)
        return EQ_ILLUSION_OBJECT_CLASS_NONE;
    return spellDataItr->second.IllusionObjectClass;
}

float EverQuestMod::GetIllusionObjectMaxDistanceForClass(uint8 illusionObjectClass)
{
    // Zero or less means the whole zone is in range
    if (illusionObjectClass == EQ_ILLUSION_OBJECT_CLASS_TREE)
        return ConfigSystemIllusionObjectTreeMaxDistance;
    return ConfigSystemIllusionObjectMaxDistance;
}

bool EverQuestMod::TryGetNearestIllusionObject(uint32 mapID, float x, float y, float z, uint8 illusionObjectClass, EverQuestIllusionObject& illusionObjectOut)
{
    if (illusionObjectClass == EQ_ILLUSION_OBJECT_CLASS_NONE)
        return false;

    // Object rows are only generated for the open world copy of a zone, since every instance copy sits on the same geometry
    auto illusionObjectsItr = IllusionObjectsByMapID.find(GetOpenWorldMapIDForMapID(mapID));
    if (illusionObjectsItr == IllusionObjectsByMapID.end())
        return false;

    bool foundObject = false;
    float maxDistance = GetIllusionObjectMaxDistanceForClass(illusionObjectClass);
    float bestDistanceSquared = std::numeric_limits<float>::max();
    if (maxDistance > 0.0f)
        bestDistanceSquared = maxDistance * maxDistance;
    for (const EverQuestIllusionObject& illusionObject : illusionObjectsItr->second)
    {
        if (illusionObjectClass == EQ_ILLUSION_OBJECT_CLASS_TREE && illusionObject.IsTree == false)
            continue;
        float deltaX = illusionObject.X - x;
        float deltaY = illusionObject.Y - y;
        float deltaZ = illusionObject.Z - z;
        float distanceSquared = (deltaX * deltaX) + (deltaY * deltaY) + (deltaZ * deltaZ);
        if (distanceSquared > bestDistanceSquared)
            continue;
        bestDistanceSquared = distanceSquared;
        illusionObjectOut = illusionObject;
        foundObject = true;
    }
    return foundObject;
}

bool EverQuestMod::HasIllusionObjectInRangeForCaster(Unit* caster, uint32 spellID)
{
    uint8 illusionObjectClass = GetIllusionObjectClassForSpellID(spellID);
    if (illusionObjectClass == EQ_ILLUSION_OBJECT_CLASS_NONE)
        return true;
    if (caster == nullptr)
        return true;
    EverQuestIllusionObject illusionObject;
    return TryGetNearestIllusionObject(caster->GetMapId(), caster->GetPositionX(), caster->GetPositionY(), caster->GetPositionZ(), illusionObjectClass, illusionObject);
}

void EverQuestMod::ApplyIllusionObjectDisplayOnFormAuraApply(Player* player, uint32 formSpellID)
{
    uint8 illusionObjectClass = GetIllusionObjectClassForFormSpellID(formSpellID);
    if (illusionObjectClass == EQ_ILLUSION_OBJECT_CLASS_NONE)
        return;

    // Nothing in range leaves the form's own fallback object model in place, which the core transform already applied
    EverQuestIllusionObject illusionObject;
    if (TryGetNearestIllusionObject(player->GetMapId(), player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), illusionObjectClass, illusionObject) == false)
        return;
    player->SetDisplayId(illusionObject.DisplayID);
}

void EverQuestMod::RefreshIllusionObjectDisplayForPlayer(Player* player)
{
    for (auto const& appliedAuraItr : player->GetAppliedAuras())
    {
        AuraApplication const* appliedAurApp = appliedAuraItr.second;
        if (appliedAurApp == nullptr || appliedAurApp->GetBase() == nullptr)
            continue;
        uint32 appliedSpellID = appliedAurApp->GetBase()->GetId();
        if (GetIllusionObjectClassForFormSpellID(appliedSpellID) == EQ_ILLUSION_OBJECT_CLASS_NONE)
            continue;
        ApplyIllusionObjectDisplayOnFormAuraApply(player, appliedSpellID);
        return;
    }
}

bool EverQuestMod::IsUnitInIllusionObjectForm(Unit* unit)
{
    if (unit == nullptr)
        return false;
    for (auto const& appliedAuraItr : unit->GetAppliedAuras())
    {
        AuraApplication const* appliedAurApp = appliedAuraItr.second;
        if (appliedAurApp == nullptr || appliedAurApp->GetBase() == nullptr)
            continue;
        if (GetIllusionObjectClassForFormSpellID(appliedAurApp->GetBase()->GetId()) != EQ_ILLUSION_OBJECT_CLASS_NONE)
            return true;
    }
    return false;
}

bool EverQuestMod::IsUnitLevitating(Unit* unit)
{
    if (unit == nullptr)
        return false;
    if (unit->HasAuraType(SPELL_AURA_HOVER) == true)
        return true;
    return unit->HasAuraType(SPELL_AURA_FEATHER_FALL);
}

bool EverQuestMod::DoesSpellApplyLevitation(SpellInfo const* spellInfo)
{
    // EQ levitation lands as hover plus feather fall
    if (spellInfo == nullptr)
        return false;
    if (spellInfo->HasAura(SPELL_AURA_HOVER) == true)
        return true;
    return spellInfo->HasAura(SPELL_AURA_FEATHER_FALL);
}

bool EverQuestMod::IsLevitationBlockedByIllusionObjectForm(SpellInfo const* spellInfo, Unit* target)
{
    // A levitating object model crashes the client, so levitation and an object illusion form can never be up at the same time
    if (DoesSpellApplyLevitation(spellInfo) == false)
        return false;
    return IsUnitInIllusionObjectForm(target);
}

bool EverQuestMod::IsLevitationBlockedByZone(SpellInfo const* spellInfo, Unit* target)
{
    if (target == nullptr || DoesSpellApplyLevitation(spellInfo) == false)
        return false;
    auto zoneIter = ZoneByMapID.find(target->GetMapId());
    return zoneIter != ZoneByMapID.end() && zoneIter->second.AllowEQLevitate == false;
}

void EverQuestMod::RemoveEQLevitationWhereNotAllowed(Player* player)
{
    // Runs once the player is on the map (at login, and after every map change), so a teleport the core turns back never costs the levitation.  The map's grids
    // around the player are loaded by then, which fading hover needs, since it reads the ground under the player
    auto zoneIter = ZoneByMapID.find(player->GetMapId());
    if (zoneIter == ZoneByMapID.end() || zoneIter->second.AllowEQLevitate == true)
        return;
    player->RemoveAurasByType(SPELL_AURA_HOVER);
    player->RemoveAurasByType(SPELL_AURA_FEATHER_FALL);
}

void EverQuestMod::UpdateAirlessZoneForPlayer(Player* player)
{
    // EQ's The Grey has no air.  The breath bar runs everywhere in such a zone, as under water, and water breathing is what keeps the player
    // alive.  An instance of the zone looks up its open world row
    uint32 mapID = player->GetMapId();
    auto openWorldIter = OpenWorldMapIDByInstanceMapID.find(mapID);
    if (openWorldIter != OpenWorldMapIDByInstanceMapID.end())
        mapID = openWorldIter->second;
    auto zoneIter = ZoneByMapID.find(mapID);
    player->SetInAirlessZone(zoneIter != ZoneByMapID.end() && zoneIter->second.IsAirless == true);
}

bool EverQuestMod::IsIllusionObjectFormBlockedByLevitation(uint32 spellID, Unit* target)
{
    // The two can never overlap even for an instant, so a levitating target simply does not get the form.  Only the form is refused here
    if (GetIllusionObjectClassForFormSpellID(spellID) == EQ_ILLUSION_OBJECT_CLASS_NONE)
        return false;
    return IsUnitLevitating(target);
}

void EverQuestMod::ClearStaleMirrorImageFlagForPlayer(Player* player)
{
    // The mirror flag can come back with a loaded character (unit fields save) after the illusion aura expired offline, and a flag without packet data behind it renders the player undressed
    if (player->HasUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE) == false)
        return;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto illusionStateItr = PlayerIllusionStatesByPlayerGUID.find(player->GetGUID());
        if (illusionStateItr != PlayerIllusionStatesByPlayerGUID.end() && illusionStateItr->second.CharacterEntry != nullptr)
            return;
    }
    player->RemoveUnitFlag2(UNIT_FLAG2_MIRROR_IMAGE);
}

void EverQuestMod::ApplyCorpseIllusionNativeDisplayOnDeath(Player* player)
{
    // The corpse object copies the native display id at creation, and clients only pick the corpse model from the first received packet
    // (nothing updates it), so while an illusion that persists through death is at play, make the native display the illusion's model
    // while the body exists.  A dressed character-model illusion is handled when its corpse is placed instead (see
    // ApplyIllusionCharacterLookToNewCorpse), since its look lives in the corpse's appearance and item fields too
    uint32 corpseDisplayID = player->GetDisplayId();
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (CorpseIllusionRestoreDataByPlayerGUID.find(player->GetGUID()) != CorpseIllusionRestoreDataByPlayerGUID.end())
            return;
        auto illusionStateItr = PlayerIllusionStatesByPlayerGUID.find(player->GetGUID());
        if (illusionStateItr != PlayerIllusionStatesByPlayerGUID.end() && illusionStateItr->second.CharacterEntry != nullptr)
            return;
        if (corpseDisplayID == player->GetNativeDisplayId())
            return;
        EverQuestCorpseIllusionRestoreData& restoreData = CorpseIllusionRestoreDataByPlayerGUID[player->GetGUID()];
        restoreData.NativeDisplayID = player->GetNativeDisplayId();
    }
    player->SetNativeDisplayId(corpseDisplayID);
}

void EverQuestMod::ApplyIllusionCharacterLookToNewCorpse(Corpse* corpse)
{
    // A player's new corpse is dressed by the client from its display, race/appearance bytes and item fields, which Player::CreateCorpse copies
    // from the player's real race, looks and gear.  While a death-persistent character-model illusion is active (a guise), those fields get the
    // illusion's values instead, the same ones its mirror image packet carries, so the corpse keeps the living look (face, helm, EQ gear).  This
    // runs when the corpse is registered with the map, after CreateCorpse has filled the fields and before the corpse is saved or sent to clients
    if (corpse == nullptr || corpse->GetType() == CORPSE_BONES)
        return;
    Player* owner = ObjectAccessor::FindPlayer(corpse->GetOwnerGUID());
    if (owner == nullptr || owner->IsAlive() == true || owner->GetMap() != corpse->GetMap())
        return;
    EverQuestIllusionCharacter const* illusionCharacter = nullptr;
    uint8 faceByte = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto illusionStateItr = PlayerIllusionStatesByPlayerGUID.find(owner->GetGUID());
        if (illusionStateItr == PlayerIllusionStatesByPlayerGUID.end() || illusionStateItr->second.CharacterEntry == nullptr)
            return;
        illusionCharacter = illusionStateItr->second.CharacterEntry;
        faceByte = illusionStateItr->second.CharacterFaceByte;
    }
    if (illusionCharacter->CorpseDisplayID == 0)
        return;

    corpse->SetUInt32Value(CORPSE_FIELD_DISPLAY_ID, illusionCharacter->CorpseDisplayID);
    corpse->SetByteValue(CORPSE_FIELD_BYTES_1, 1, illusionCharacter->ChrRaceID);
    uint8 hairStyle = 0;
    uint8 hairColor = 0;
    uint8 facialHair = 0;
    uint8 skin = 0;
    GetIllusionLookBytesForPlayer(owner, illusionCharacter->ChrRaceID, hairStyle, hairColor, facialHair, skin);
    corpse->SetByteValue(CORPSE_FIELD_BYTES_1, 3, skin); // skin (the EQ eye color)
    corpse->SetUInt32Value(CORPSE_FIELD_BYTES_2, (uint32)faceByte | ((uint32)hairStyle << 8) | ((uint32)hairColor << 16) | ((uint32)facialHair << 24)); // face, hair style, hair color, facial hair

    // The mirror image item displays, at their equipment slots (a corpse item field is the display id with the inventory type in the top byte)
    static EquipmentSlots const mirrorImageItemSlots[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT] =
    {
        EQUIPMENT_SLOT_HEAD, EQUIPMENT_SLOT_SHOULDERS, EQUIPMENT_SLOT_BODY, EQUIPMENT_SLOT_CHEST, EQUIPMENT_SLOT_WAIST, EQUIPMENT_SLOT_LEGS,
        EQUIPMENT_SLOT_FEET, EQUIPMENT_SLOT_WRISTS, EQUIPMENT_SLOT_HANDS, EQUIPMENT_SLOT_BACK, EQUIPMENT_SLOT_TABARD
    };
    uint32 itemDisplayIDs[EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT];
    GetMirrorImageItemDisplayIDsForPlayer(owner, illusionCharacter->ChrRaceID, itemDisplayIDs);
    for (uint8 equipmentSlot = 0; equipmentSlot < EQUIPMENT_SLOT_END; ++equipmentSlot)
        corpse->SetUInt32Value(CORPSE_FIELD_ITEM + equipmentSlot, 0);
    for (int slotIndex = 0; slotIndex < EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT; ++slotIndex)
    {
        if (itemDisplayIDs[slotIndex] == 0)
            continue;
        Item const* equippedItem = owner->GetItemByPos(INVENTORY_SLOT_BAG_0, mirrorImageItemSlots[slotIndex]);
        if (equippedItem == nullptr || equippedItem->GetTemplate() == nullptr)
            continue;
        corpse->SetUInt32Value(CORPSE_FIELD_ITEM + (uint8)mirrorImageItemSlots[slotIndex], itemDisplayIDs[slotIndex] | ((uint32)equippedItem->GetTemplate()->InventoryType << 24));
    }
}

void EverQuestMod::RestoreNativeDisplayAfterCorpseIllusion(Player* player)
{
    EverQuestCorpseIllusionRestoreData restoreData;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto storedItr = CorpseIllusionRestoreDataByPlayerGUID.find(player->GetGUID());
        if (storedItr == CorpseIllusionRestoreDataByPlayerGUID.end())
            return;
        restoreData = storedItr->second;
        CorpseIllusionRestoreDataByPlayerGUID.erase(storedItr);
    }
    player->SetNativeDisplayId(restoreData.NativeDisplayID);
}
