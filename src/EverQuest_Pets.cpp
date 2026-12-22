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

// Pets: pet data, silent displays, warder looks, scaling, saved pet spells, the active EverQuest pet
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

void EverQuestMod::LoadPetData()
{
    PetDataByCreatureTemplateID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT CreatingSpellID, NamingType, CreatureTemplateID, SummonPropertiesID, MainhandItemID, OffhandItemID FROM mod_everquest_pet ORDER BY CreatingSpellID;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestPet everQuestPet;
            everQuestPet.CreatingSpellID = fields[0].Get<int32>();
            everQuestPet.NamingType = fields[1].Get<int32>();
            everQuestPet.CreatureTemplateID = fields[2].Get<uint32>();
            everQuestPet.SummonPropertiesID = fields[3].Get<int32>();
            everQuestPet.MainhandItemTemplateID = fields[4].Get<int32>();
            everQuestPet.OffhandItemTemplateID = fields[5].Get<int32>();
            PetDataByCreatureTemplateID[everQuestPet.CreatureTemplateID] = everQuestPet;
        } while (queryResult->NextRow());
    }

    // MW-DEV chunk 24-P2a: the pets' owner classes, in the same startup pass (the class handler's Build runs later in it)
    LoadPetOwnerClassData();
}

// MW-DEV chunk 24-P2a (T306, T312; scratch 24P2a-PLAN.md, B1-B3, B7): what the Norrath class handler's GetPetOwnerClass answers from, all keyed by pet
// spell (mod_everquest_pet.CreatingSpellID) or pet creature, masks in AllowedEQClassMask bits (bit eqclass - 1):
// - PetEQOwnerClassMaskBySpellID: mod_everquest_pet.EQOwnerClassMask, every EQ class that learns the spell (the converter writes it from the spell's class
//   learn levels, whether or not a scroll was emitted: Rage of Zomm 93710 is the Magician's on a build that culls its scroll);
// - PetItemEQClassMaskBySpellID: the OR of mod_everquest_item_template.AllowedEQClassMask over the items that cast the pet spell on use (spelltrigger 0: the
//   Orb of Mastery's Manifest Elements 97383) or on hit (spelltrigger 2: the Scimitar of the Mistwalker's proc), in any of the five item spell slots, each
//   slot by its own trigger (a scroll's learn spell, trigger 6, never counts).  A mask of 0 or one naming every EQ class means every class (as
//   IsItemEQClassAllowedForPlayer reads it), which names no owner: such an item adds nothing;
// - PetEQOwnerClassMaskByCreatureTemplateID: both masks ORed over every pet spell that summons the creature (Manifest Elements 93876 and 97383 share 45085),
//   for a pet whose spell is not known (a saved row with spell 0) or whose spell's own masks name no seated class.
// Startup only (this runs before the core loads its item templates, so item_template is read by SQL, as the scroll levels are).  Only read after, lock free.
// The EQOwnerClassMask column comes with the converter of the same change: on a world database without it (an older conversion) a query naming it would stop
// the server (ER_BAD_FIELD_ERROR), so it alone is looked for first and, missing, only the learners' part stays empty (PetEQOwnerClassMaskBySpellID, and the
// learners' share of the creature map): the item map and its share of the creature map need only columns every conversion has, so clicked and proc pets
// (Orb of Mastery 97383, the Mantles' 96490) keep their owner on an older world database
void EverQuestMod::LoadPetOwnerClassData()
{
    PetEQOwnerClassMaskBySpellID.clear();
    PetItemEQClassMaskBySpellID.clear();
    PetEQOwnerClassMaskByCreatureTemplateID.clear();

    // Every pet spell and its creature (columns every conversion has)
    unordered_map<uint32, uint32> creatureTemplateIDBySpellID;
    if (QueryResult petResult = WorldDatabase.Query("SELECT CreatingSpellID, CreatureTemplateID FROM mod_everquest_pet"))
    {
        do
        {
            Field* fields = petResult->Fetch();
            uint32 spellID = fields[0].Get<uint32>();
            if (spellID != 0)
                creatureTemplateIDBySpellID[spellID] = fields[1].Get<uint32>();
        } while (petResult->NextRow());
    }

    // The classes that learn each pet spell, only when the column is there
    if (WorldDatabase.Query("SELECT 1 FROM information_schema.columns WHERE table_schema = DATABASE() AND table_name = 'mod_everquest_pet' AND column_name = 'EQOwnerClassMask'") == nullptr)
        LOG_WARN("module.EverQuest", "EverQuestMod pet owner classes: mod_everquest_pet has no EQOwnerClassMask column (converted content older than this module), so pets are owned by their items' classes only, not by the classes that learn them (Rage of Zomm 93710 and other pet spells with no scroll lose their owner); convert and deploy again to have them");
    else if (QueryResult ownerResult = WorldDatabase.Query("SELECT CreatingSpellID, EQOwnerClassMask FROM mod_everquest_pet"))
    {
        do
        {
            Field* fields = ownerResult->Fetch();
            uint32 spellID = fields[0].Get<uint32>();
            uint32 ownerClassMask = fields[1].Get<uint32>() & EQ_EQCLASS_ALL_MASK;
            if (spellID != 0 && ownerClassMask != 0)
                PetEQOwnerClassMaskBySpellID[spellID] = ownerClassMask;
        } while (ownerResult->NextRow());
    }

    // The items limited to some EQ classes that cast a pet spell on use or on hit
    uint32 petItemCount = 0;
    if (QueryResult itemResult = WorldDatabase.Query("SELECT m.AllowedEQClassMask, i.spellid_1, i.spelltrigger_1, i.spellid_2, i.spelltrigger_2, i.spellid_3, i.spelltrigger_3, "
        "i.spellid_4, i.spelltrigger_4, i.spellid_5, i.spelltrigger_5 FROM mod_everquest_item_template m JOIN item_template i ON i.entry = m.ItemTemplateID WHERE m.AllowedEQClassMask <> 0"))
    {
        do
        {
            Field* fields = itemResult->Fetch();
            uint32 itemClassMask = fields[0].Get<uint32>() & EQ_EQCLASS_ALL_MASK;
            if (itemClassMask == 0 || itemClassMask == EQ_EQCLASS_ALL_MASK)
                continue;
            bool castsPet = false;
            for (uint8 slot = 0; slot < 5; ++slot)
            {
                int32 spellID = fields[1 + slot * 2].Get<int32>();
                uint8 spellTrigger = fields[2 + slot * 2].Get<uint8>();
                if (spellID <= 0 || (spellTrigger != ITEM_SPELLTRIGGER_ON_USE && spellTrigger != ITEM_SPELLTRIGGER_CHANCE_ON_HIT))
                    continue;
                if (creatureTemplateIDBySpellID.find(uint32(spellID)) == creatureTemplateIDBySpellID.end())
                    continue;
                PetItemEQClassMaskBySpellID[uint32(spellID)] |= itemClassMask;
                castsPet = true;
            }
            if (castsPet == true)
                ++petItemCount;
        } while (itemResult->NextRow());
    }

    // By creature: every spell's classes, the learners' (when read) and the items' both.  This merges every pet spell of the creature (review N2: harmless
    // with today's data, where the spells sharing a creature share their classes)
    for (auto const& spellCreaturePair : creatureTemplateIDBySpellID)
    {
        uint32 creatureClassMask = 0;
        auto ownerItr = PetEQOwnerClassMaskBySpellID.find(spellCreaturePair.first);
        if (ownerItr != PetEQOwnerClassMaskBySpellID.end())
            creatureClassMask |= ownerItr->second;
        auto itemItr = PetItemEQClassMaskBySpellID.find(spellCreaturePair.first);
        if (itemItr != PetItemEQClassMaskBySpellID.end())
            creatureClassMask |= itemItr->second;
        if (spellCreaturePair.second != 0 && creatureClassMask != 0)
            PetEQOwnerClassMaskByCreatureTemplateID[spellCreaturePair.second] |= creatureClassMask;
    }

    LOG_INFO("module.EverQuest", "EverQuestMod pet owner classes: {} of {} pet spells learned by some EQ class, {} cast by {} items limited to some EQ classes, {} pet creatures with an owner class",
        PetEQOwnerClassMaskBySpellID.size(), creatureTemplateIDBySpellID.size(), PetItemEQClassMaskBySpellID.size(), petItemCount, PetEQOwnerClassMaskByCreatureTemplateID.size());
}

void EverQuestMod::LoadPetSilentDisplayData()
{
    SilentFidgetDisplayIDsByDisplayID.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT DisplayID, SilentDisplayID FROM mod_everquest_pet_silent_display;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint32 displayID = fields[0].Get<uint32>();
            uint32 silentDisplayID = fields[1].Get<uint32>();
            SilentFidgetDisplayIDsByDisplayID[displayID] = silentDisplayID;
        } while (queryResult->NextRow());
    }
}

void EverQuestMod::LoadWarderLookData()
{
    WarderLookCreatureTemplateIDsByKey.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT OwnerRaceID, StartOption, CreatureTemplateID FROM mod_everquest_warder_look;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint32 key = (uint32(fields[0].Get<uint8>()) << 8) | fields[1].Get<uint8>();
            WarderLookCreatureTemplateIDsByKey[key] = fields[2].Get<uint32>();
        } while (queryResult->NextRow());
    }
}

// Left alone these correct themselves on their first two second tick, which raises the maximum without the health.  A pet being loaded takes its saved health after
// this, so it's only a new pet that has to be kept full here
void EverQuestMod::RefreshPetScalingFromOwner(Pet* pet)
{
    bool hadFullHealth = pet->IsFullHealth();
    bool hadFullMana = pet->GetPower(POWER_MANA) >= pet->GetMaxPower(POWER_MANA);
    for (uint32 spellID : { uint32(EQ_SPELL_ID_WARLOCK_PET_SCALING_01), uint32(EQ_SPELL_ID_WARLOCK_PET_SCALING_02), uint32(EQ_SPELL_ID_WARLOCK_PET_SCALING_03),
        uint32(EQ_SPELL_ID_WARLOCK_PET_SCALING_04), uint32(EQ_SPELL_ID_WARLOCK_PET_SCALING_05) })
    {
        Aura* aura = pet->GetAura(spellID);
        if (aura == nullptr)
            continue;
        for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
        {
            AuraEffect* auraEffect = aura->GetEffect(effectIndex);
            if (auraEffect != nullptr)
                auraEffect->ChangeAmount(auraEffect->CalculateAmount(aura->GetCaster()), false);
        }
    }
    if (hadFullHealth == true)
        pet->SetFullHealth();
    if (hadFullMana == true)
        pet->SetPower(POWER_MANA, pet->GetMaxPower(POWER_MANA));
}

// A hovering owner over a spot with no ground reads a far-off height, and the core then drops the pet it's loading.  An EQ pet on a Luclin server comes in at
// the owner instead.  The core asks from Pet::LoadPetFromDB, on the owner's map thread, and this reads only startup data
bool EverQuestMod::ShouldPetLoadAtOwnerWhenPositionInvalid(Pet const* pet)
{
    if (pet == nullptr || IsLuclinServer() == false)
        return false;
    return HasPetDataForCreatureTemplateID(pet->GetEntry()) == true;
}

void EverQuestMod::ApplyWarderLookToPet(Pet* pet)
{
    // The table is empty before Luclin, which leaves every warder the wolf its creature row has
    if (WarderLookCreatureTemplateIDsByKey.empty() == true)
        return;
    Player* owner = pet->GetOwner();
    if (owner == nullptr)
        return;

    // The owner's EQ race (their EverQuest identity) picks it, as TAKP's pet code does: a Vah Shir's tiger, an Ogre's bear, a Troll's alligator, and a wolf for
    // the rest (Barbarian and Iksar too).  The table's rows stand in for those races: the Shar Vahl start for the tiger, and the WoW races for the bear and
    // alligator.  An owner from before the EverQuest creation page has no EQ race, so its start option (a people) goes ahead of its own WoW race
    EverQuestPlayerStartOptionState originState = GetPlayerOriginState(owner);
    auto lookIter = WarderLookCreatureTemplateIDsByKey.end();
    if (originState.EQRaceID == EQ_RACE_VAH_SHIR)
        lookIter = WarderLookCreatureTemplateIDsByKey.find(EQ_START_OPTION_SHAR_VAHL);
    else if (originState.EQRaceID == EQ_RACE_OGRE)
        lookIter = WarderLookCreatureTemplateIDsByKey.find(uint32(RACE_ORC) << 8);
    else if (originState.EQRaceID == EQ_RACE_TROLL)
        lookIter = WarderLookCreatureTemplateIDsByKey.find(uint32(RACE_TROLL) << 8);
    else if (originState.EQRaceID == 0)
    {
        lookIter = WarderLookCreatureTemplateIDsByKey.find(originState.StartOption);
        if (lookIter == WarderLookCreatureTemplateIDsByKey.end())
            lookIter = WarderLookCreatureTemplateIDsByKey.find(uint32(owner->getRace()) << 8);
    }
    if (lookIter == WarderLookCreatureTemplateIDsByKey.end())
        return;

    CreatureTemplate const* lookTemplate = sObjectMgr->GetCreatureTemplate(lookIter->second);
    if (lookTemplate == nullptr)
        return;
    CreatureModel const* lookModel = lookTemplate->GetFirstValidModel();
    if (lookModel == nullptr)
        return;
    pet->SetDisplayId(lookModel->CreatureDisplayID, lookModel->DisplayScale);
    pet->SetNativeDisplayId(lookModel->CreatureDisplayID);
}

void EverQuestMod::RemoveInvalidPetSilentDisplays()
{
    unordered_map<uint32, uint32>::iterator displayIter = SilentFidgetDisplayIDsByDisplayID.begin();
    while (displayIter != SilentFidgetDisplayIDsByDisplayID.end())
    {
        if (sCreatureDisplayInfoStore.LookupEntry(displayIter->second) == nullptr)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::RemoveInvalidPetSilentDisplays dropped display ID {} as its silent display ID {} is missing from CreatureDisplayInfo.dbc.  Deploy the current DBC files.", displayIter->first, displayIter->second);
            displayIter = SilentFidgetDisplayIDsByDisplayID.erase(displayIter);
        }
        else
            ++displayIter;
    }
}

uint32 EverQuestMod::GetSilentFidgetDisplayIDForDisplayID(uint32 displayID) const
{
    unordered_map<uint32, uint32>::const_iterator displayIter = SilentFidgetDisplayIDsByDisplayID.find(displayID);
    if (displayIter == SilentFidgetDisplayIDsByDisplayID.end())
        return 0;
    return displayIter->second;
}

void EverQuestMod::UpdatePetFidgetSilence(Creature* creature)
{
    // Tamed pets copies the display of the world creature it came from, but swap out that display ID for a silent one
    if (creature->IsPet() == false)
        return;
    uint32 silentDisplayID = GetSilentFidgetDisplayIDForDisplayID(creature->GetDisplayId());
    if (silentDisplayID == 0)
        return;

    // The object scale must be passed back in, since it otherwise resets to 1.  Only the visible display is changed, as the native display is what gets saved into character_pet
    creature->SetDisplayId(silentDisplayID, creature->GetObjectScale());
}

void EverQuestMod::FixInvalidCharacterPetModelIDs()
{
    // character_pet model IDs can become 'bad' if the server doesn't recast the same model ID. Shouldn't happen anymore, but many saved now can be broken and crash the server
    QueryResult queryResult = CharacterDatabase.Query("SELECT DISTINCT entry, modelid FROM character_pet");
    if (!queryResult)
        return;
    do
    {
        Field* fields = queryResult->Fetch();
        uint32 creatureTemplateID = fields[0].Get<uint32>();
        uint32 modelID = fields[1].Get<uint32>();
        if (modelID != 0 && sCreatureDisplayInfoStore.LookupEntry(modelID) != nullptr)
            continue;
        CreatureTemplate const* creatureTemplate = sObjectMgr->GetCreatureTemplate(creatureTemplateID);
        if (creatureTemplate == nullptr)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::FixInvalidCharacterPetModelIDs found saved pet(s) with invalid modelid {} but no creature template {} to repair from, skipping (these pets will fail to summon)", modelID, creatureTemplateID);
            continue;
        }
        uint32 replacementModelID = 0;
        for (CreatureModel const& creatureModel : creatureTemplate->Models)
        {
            if (sCreatureDisplayInfoStore.LookupEntry(creatureModel.CreatureDisplayID) != nullptr)
            {
                replacementModelID = creatureModel.CreatureDisplayID;
                break;
            }
        }
        if (replacementModelID == 0)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::FixInvalidCharacterPetModelIDs found saved pet(s) with invalid modelid {} but creature template {} has no model with a valid display ID either, skipping", modelID, creatureTemplateID);
            continue;
        }
        CharacterDatabase.DirectExecute("UPDATE character_pet SET modelid = {} WHERE entry = {} AND modelid = {}", replacementModelID, creatureTemplateID, modelID);
        LOG_INFO("module.EverQuest", "EverQuestMod::FixInvalidCharacterPetModelIDs replaced stale saved pet modelid {} with {} for pet creature template {}", modelID, replacementModelID, creatureTemplateID);
    } while (queryResult->NextRow());
}

void EverQuestMod::RemoveStaleSavedPetSpells()
{
    QueryResult queryResult = CharacterDatabase.Query("SELECT pet_spell.guid, pet_spell.spell, character_pet.entry FROM pet_spell INNER JOIN character_pet ON character_pet.id = pet_spell.guid");
    if (!queryResult)
        return;
    uint32 removedPetSpellCount = 0;
    do
    {
        Field* fields = queryResult->Fetch();
        uint32 petNumber = fields[0].Get<uint32>();
        uint32 spellID = fields[1].Get<uint32>();
        uint32 creatureTemplateID = fields[2].Get<uint32>();

        // Only converted EQ spells are in scope.  Anything else reached the pet through a WOW system this can't model, pet talents especially, and must be left alone
        if (IsSpellIDAnEQSpellID(spellID) == false)
            continue;
        if (CanPetCreatureTemplateTeachSpell(creatureTemplateID, spellID) == true)
            continue;

        CharacterDatabase.DirectExecute("DELETE FROM pet_spell WHERE guid = {} AND spell = {}", petNumber, spellID);
        ++removedPetSpellCount;
    } while (queryResult->NextRow());
    if (removedPetSpellCount > 0)
        LOG_INFO("module.EverQuest", "EverQuestMod::RemoveStaleSavedPetSpells removed {} saved pet spell(s) that the pet's creature can no longer teach", removedPetSpellCount);
}

bool EverQuestMod::CanPetCreatureTemplateTeachSpell(uint32 creatureTemplateID, uint32 spellID)
{
    CreatureTemplate const* creatureTemplate = sObjectMgr->GetCreatureTemplate(creatureTemplateID);
    if (creatureTemplate == nullptr)
        return true; // Without a creature template the pet can't be summoned at all, so leave its saved rows alone

    // creature_template_spell.  The core only reads the first MAX_CREATURE_SPELL_DATA_SLOT of these into a pet's default spells, and TeachPetOverflowTemplateSpells teaches the rest, so every slot is live
    for (uint8 spellIndex = 0; spellIndex < MAX_CREATURE_SPELLS; ++spellIndex)
        if (creatureTemplate->spells[spellIndex] == spellID)
            return true;

    // CreatureSpellData.dbc, for the pets that carry a PetSpellDataId instead
    if (creatureTemplate->PetSpellDataId != 0)
    {
        PetDefaultSpellsEntry const* petDefaultSpells = sSpellMgr->GetPetDefaultSpellsEntry(-int32(creatureTemplate->PetSpellDataId));
        if (petDefaultSpells != nullptr)
            for (uint8 spellIndex = 0; spellIndex < MAX_CREATURE_SPELL_DATA_SLOT; ++spellIndex)
                if (petDefaultSpells->spellid[spellIndex] == spellID)
                    return true;
    }

    if (creatureTemplate->family == 0)
        return false;

    // Creature family level-up spells, which is how the EQ pet Taunt and Area Taunt ranks reach a pet
    PetLevelupSpellSet const* petLevelupSpells = sSpellMgr->GetPetLevelupSpellList(creatureTemplate->family);
    if (petLevelupSpells != nullptr)
        for (PetLevelupSpellSet::const_iterator petLevelupSpell = petLevelupSpells->begin(); petLevelupSpell != petLevelupSpells->end(); ++petLevelupSpell)
            if (petLevelupSpell->second == spellID)
                return true;

    // Creature family passives
    CreatureFamilyEntry const* creatureFamily = sCreatureFamilyStore.LookupEntry(creatureTemplate->family);
    if (creatureFamily == nullptr)
        return false;
    PetFamilySpellsStore::const_iterator petFamilySpells = sPetFamilySpellsStore.find(creatureFamily->ID);
    if (petFamilySpells != sPetFamilySpellsStore.end() && petFamilySpells->second.find(spellID) != petFamilySpells->second.end())
        return true;

    return false;
}

void EverQuestMod::TeachPetOverflowTemplateSpells(Player* player)
{
    if (player->GetPetGUID().IsEmpty() == true && player->HasAnyLiveClassPet() == false)
        return;

    // 24-P6 EQ-b: every EQ class pet out, a held one too (one that loads held is a new object nothing has taught yet).  Key 0: GetPet() only
    for (Pet* pet : player->GetClassPetsOrPet())
    {
        if (pet->IsInWorld() == false || pet->isBeingLoaded() == true)
            continue;
        CreatureTemplate const* creatureTemplate = pet->GetCreatureTemplate();
        if (creatureTemplate == nullptr || HasPetDataForCreatureTemplateID(creatureTemplate->Entry) == false)
            continue;

        // Only walk the slots for a new pet object or after its level moves, since a slot spell can carry a SpellLevel gate
        EverQuestPetOverflowSpellState* overflowState = pet->CustomData.GetDefault<EverQuestPetOverflowSpellState>(EQ_CREATURE_CUSTOMDATA_PETOVERFLOWSPELLS);
        uint8 petLevel = pet->GetLevel();
        if (overflowState->LastAppliedLevel == petLevel)
            continue;
        overflowState->LastAppliedLevel = petLevel;

        for (uint8 spellIndex = MAX_CREATURE_SPELL_DATA_SLOT; spellIndex < MAX_CREATURE_SPELLS; ++spellIndex)
        {
            uint32 spellID = creatureTemplate->spells[spellIndex];
            if (spellID == 0)
                continue;
            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
            if (spellInfo == nullptr)
                continue;

            // The same level gate Pet::InitLevelupSpellsForLevel applies to the first four slots
            if (spellInfo->SpellLevel > petLevel)
            {
                if (pet->HasSpell(spellID) == true)
                    pet->unlearnSpell(spellID, false);
            }
            else
                pet->learnSpell(spellID);
        }
    }
}

bool EverQuestMod::HasPetDataForCreatureTemplateID(uint32 creatureTemplateID)
{
    if (PetDataByCreatureTemplateID.find(creatureTemplateID) != PetDataByCreatureTemplateID.end())
        return true;
    else
        return false;
}

const EverQuestPet& EverQuestMod::GetPetDataForCreatureTemplateID(uint32 creatureTemplateID)
{
    if (PetDataByCreatureTemplateID.find(creatureTemplateID) != PetDataByCreatureTemplateID.end())
    {
        return PetDataByCreatureTemplateID[creatureTemplateID];
    }
    else
    {
        static const EverQuestPet returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::TryResummonTemporaryUnsummonedEQPet(Player* player)
{
    // The core only brings a pet back after a zone change, mount or vehicle when the owner knows the summoning spell (Player::CanResummonPet), so a pet summoned by an
    // item click like the Orb of Mastery gets left behind with its pet number still held.  Logging in loads the pet without that check, so zoning does the same for EQ pets
    // 24-P2b (row 19, Q-N, R6): with class pets on, every class's put-away entry, focused or held, by the core's own per-bucket rule
    if (Player::IsClassPetsEnabled() == true)
    {
        TryResummonTemporaryUnsummonedEQClassPets(player);
        return;
    }

    uint32 petNumber = player->GetTemporaryUnsummonedPetNumber();
    if (petNumber == 0)
        return;

    // Wait out the same states the core does
    if (player->IsPetNeedBeTemporaryUnsummoned() == true || player->IsSpectator() == true || player->InArena() == true)
        return;
    if (player->GetPetGUID().IsEmpty() == false || player->GetCharmGUID().IsEmpty() == false)
        return;

    PetStable* petStable = player->GetPetStable();
    if (petStable == nullptr || petStable->CurrentPet.has_value() == false || petStable->CurrentPet->PetNumber != petNumber)
        return;
    if (HasPetDataForCreatureTemplateID(petStable->CurrentPet->CreatureId) == false)
        return;

    // Mirrors Player::ResummonPetTemporaryUnSummonedIfAny past its spell check
    Pet* pet = new Pet(player);
    if (pet->LoadPetFromDB(player, 0, petNumber, true) == false)
        delete pet;
    player->SetTemporaryUnsummonedPetNumber(0);
}

void EverQuestMod::TryResummonTemporaryUnsummonedEQClassPets(Player* player)
{
    // Wait out the same states the core does; a charm holds the bar.  A pet in the pet slot is no reason to wait: a held class's pet comes back held
    if (player->IsPetNeedBeTemporaryUnsummoned() == true || player->IsSpectator() == true || player->InArena() == true)
        return;
    if (player->GetCharmGUID().IsEmpty() == false)
        return;

    PetStable const* petStable = player->GetPetStable();
    if (petStable == nullptr)
        return;

    // The focused class first (its pet takes the focus when the slot is free), then the others, as the core's resummon orders them
    uint8 const focusedBucket = player->GetFocusedPetBucket();
    uint8 order[MAX_MW_PET_BUCKETS + 1];
    uint8 count = 0;
    order[count++] = focusedBucket;
    for (uint8 bucket = 0; bucket < MAX_MW_PET_BUCKETS; ++bucket)
        if (bucket != focusedBucket)
            order[count++] = bucket;

    for (uint8 index = 0; index < count; ++index)
    {
        uint8 const bucket = order[index];
        uint32 const petNumber = player->GetTempUnsummonedPet(bucket).petNumber;
        if (petNumber == 0 || player->GetClassPet(bucket) != nullptr)
            continue;

        // A held pet left behind out of range waits for the core's next trigger (a dismount, a teleport), as a held Warcraft pet does
        if (player->GetTempUnsummonedPet(bucket).waitsForTrigger == true)
            continue;

        // Its row: the current pet (the focused class's), else a held class's (a hold can move the focused row into ClassPets)
        uint32 creatureTemplateID = 0;
        if (petStable->CurrentPet.has_value() == true && petStable->CurrentPet->PetNumber == petNumber)
            creatureTemplateID = petStable->CurrentPet->CreatureId;
        if (creatureTemplateID == 0)
            for (PetStable::PetInfo const& classPet : petStable->ClassPets)
                if (classPet.PetNumber == petNumber)
                    creatureTemplateID = classPet.CreatureId;
        if (creatureTemplateID == 0 || HasPetDataForCreatureTemplateID(creatureTemplateID) == false)
            continue;

        // The core's rule for the one class (still seated, usable here, not live, the entry cleared as the load starts, focused when the slot is free
        // and the focused class keeps no entry of its own, else held), past its spell check, as the mirror above
        player->ResummonTempUnsummonedPet(bucket, false);
    }
}
