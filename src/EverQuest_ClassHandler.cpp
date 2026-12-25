//  Author: Nathan Handley (nathanhandley@protonmail.com)
//  Copyright (c) 2026 Nathan Handley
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
#include "Creature.h"
#include "DatabaseEnv.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "Player.h"
#include "QueryResult.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_MetaMechanics.h"

using namespace std;

// Norrath's class rules for the core's class system (MWClasses.h MWClassWorldHandler; MWDevNotes\DESIGN.md appendix B.2).  An EQ class owns:
// - the spells of its rows in mod_everquest_playerautolearnspells (whatever their race, WoW class and reqspell filters, which only say who learns them);
//   since 27-T2/27-T3 (research 27) the abilities its guildmaster sells are not autolearn rows: the core owns those through the type-4 trainer's rows
//   (MWClassMgr::BuildWorldClassTrainerOwnership, TRAINER level rows), so nothing here adds them;
// - the spells it learns from a class scroll (ScrollLearnLevelByEQClassIDBySpellID: the scroll items limited to that class, AllowedEQClassMask);
// - its disciplines (mod_everquest_discipline.EQClassID);
// and the skill lines of its rows in mod_everquest_playerautolearnskills (all weapon and armor lines today: since stage 3a-2 they belong to the classes
// that grant them, DESIGN.md B.0 ruling 1).  Ruling 2: the converter opens Subtlety (39), Lockpicking (633) and Marksmanship (163) to every class; the EQ
// Rogue also owns 39 and 633 and the EQ Ranger 163, with every spell on those lines (Stealth, Pick Lock and the like follow the EQ class as well as the
// WoW one).
//
// The class switch engine's share (stage 3a-2; the core calls these on the player's map thread, CanSwitch also from a command on the world thread):
// CanSwitch keeps the legacy rules (eligible secondary mask, no change in a game identity form), judged against the request's Primary (stage 4);
// PrepareClassImport reads a class's (or None's) legacy profile for the engine to bring over the first time it is switched to (stage 3a-3; read
// only, see PrepareLegacyClassImportForPlayer); OnClassDeactivated ends what the outgoing class was doing, and OnPrimaryClassChanging (stage 4) does
// the same when the Primary changes, whatever EQ classes are held (the module derives its tracking and mentorship from the class byte);
// OnClassActivated owes a new secondary class its start items; OnClassSwitchEnded runs the module's share of a login
// (RefreshPlayerAfterSecondaryClassChange) or undoes the deactivation of a switch that did not commit.  AddClassSwitchKeptAuras names the auras that stay through a switch (AuraStaysOnSecondaryClassSwitch, the Adventurer aura).
// AddClassSwitchDerivedAuras (stage 6 chunk 6.5) names the auras the module works out itself, which no class combination parks.
// OnClassLevelChanged (stage 3b-1) gives a class what it has at its new level (autolearn, discipline reuse, tracking range).
// GetEquipmentGroupMask and ClassMayWearItem (stage 8 chunk 8.2, MWDevNotes research 12 sections 4.1 and 4.2) are Norrath's equipment answers: an
// EverQuest class has the stock groups 0 to 18 but the shirt (3) and the tabard (18) (the owner's Y10), and Face and Arms, 19 and 20 (chunk 8.5b),
// and may wear an item whose AllowedEQClassMask is 0 (or which has no module row) or names it, and whose proficiency line it can have
// (MWClassMgr::CanClassHaveSkill, which asks ClassOwnsSkill below: a line no EverQuest class owns, such as Cloth, every class can have).
//
// Thread safety: Build runs once, on the world thread at startup (OnAfterConfigLoad, not on a reload), from module tables that are themselves loaded
// only at startup and read lock free by every thread today (the autolearn lists, the scroll levels, the disciplines, the SkillLineAbility
// store).  The handler's masks are never written after, so ClassOwnsSpell and ClassOwnsSkill take no lock from any thread; nor do
// GetEquipmentGroupMask and ClassMayWearItem (stage 8 chunk 8.2), which the core asks on players' map threads at any time: they read a constant, the
// item class masks Build copies from mod_everquest_item_template (ItemTemplatesByEntryID, loaded once at startup before Build and never reloaded) and
// the core's skill ownership (startup data).  The switch
// calls touch only the player's own state (its controller cache entry, its cast speed helper) on the player's thread, and read the database
class EverQuestNorrathClassHandler : public MWClassWorldHandler
{
public:
    char const* GetName() const override { return "mod-everquest: Norrath (autolearn spells and skills, class scrolls, disciplines)"; }

    bool ClassOwnsSpell(uint16 classId, uint32 spellId) const override
    {
        if (classId == 0 || classId > 32)
            return false;
        auto itr = SpellClassMask.find(spellId);
        if (itr != SpellClassMask.end() && (itr->second & (1u << (classId - 1))) != 0)
            return true;

        // Ruling 2: a spell on a line the class owns by that ruling.  The SkillLineAbility map is final before the first switch (it is built after
        // this module's tables, World::SetInitialWorldSettings) and never written after, so it is read with no lock
        if (classId != EQ_EQCLASS_ROGUE && classId != EQ_EQCLASS_RANGER)
            return false;
        SkillLineAbilityMapBounds bounds = sSpellMgr->GetSkillLineAbilityMapBounds(spellId);
        for (SkillLineAbilityMap::const_iterator abilityItr = bounds.first; abilityItr != bounds.second; ++abilityItr)
        {
            auto lineItr = RulingTwoSkillClassMask.find(abilityItr->second->SkillLine);
            if (lineItr != RulingTwoSkillClassMask.end() && (lineItr->second & (1u << (classId - 1))) != 0)
                return true;
        }
        return false;
    }

    // 29-L C4b (PLAN-29L 2.17): the Ability Link's question.  With .eqmovecast off, moving breaks a movement-cast spell, an EverQuest one or a stock
    // class cast, so it breaks a joint cast it is part of too (CancelMovementCastForMovingPlayer does it for the cast in progress)
    bool IsCastStoppedByMovement(Player const* player, SpellInfo const* spell) const override
    {
        return EverQuest->IsEnabled == true && player != nullptr && spell != nullptr && EverQuest->IsMovementCastSpell(spell->Id) == true
            && EverQuest->IsMoveWhileCastingEnabledForPlayer(player) == false;
    }

    bool ClassOwnsSkill(uint16 classId, uint32 skillId) const override
    {
        if (classId == 0 || classId > 32)
            return false;
        auto itr = SkillClassMask.find(skillId);
        return itr != SkillClassMask.end() && (itr->second & (1u << (classId - 1))) != 0;
    }

    // The Ability Link (research 29, 29-L C7, CoH-Q1; T326 a, PLAN-29L R4): every continuous bard song (PERIODIC_DUMMY types 9-14) can be the partner of any
    // ability.  A song is always an EverQuest spell, so no other world's spell answers yes.  Only reads what startup loaded: asked on any thread
    bool IsLinkFreeSpell(uint32 spellId) const override
    {
        return EverQuest->IsSpellAnEQBardSong(spellId);
    }

    void OnClassActivated(Player* player, uint8 slot, MWClassId cls, bool firstTime) override
    {
        EverQuest->HandleNorrathClassActivatedForPlayer(player, slot, cls, firstTime);
    }

    void OnClassDeactivated(Player* player, uint8 slot, MWClassId cls) override
    {
        EverQuest->HandleNorrathClassDeactivatedForPlayer(player, slot, cls);
    }

    bool CanSwitch(Player* player, uint8 slot, MWClassId from, MWClassId to, MWClassSwitchRequest const& request, std::string& reason) const override
    {
        return EverQuest->CanSwitchNorrathClassForPlayer(player, slot, from, to, request, reason);
    }

    // A Primary change (stage 4): what the module derives from the class byte ends here as for a Norrath class leaving (idempotent), and the
    // switch's OnClassSwitchEnded, which every handler then hears, starts it again for the new class byte
    void OnPrimaryClassChanging(Player* player, MWClassId from, MWClassId /*to*/) override
    {
        EverQuest->HandleNorrathClassDeactivatedForPlayer(player, MW_CLASS_SLOT_PRIMARY, from);
    }

    // A switch that went through first gives a new Death Knight its first-login extras (stage 4 chunk 4.4), then the module's share of a login,
    // whose refresh adds the Death Knight's Blood Strike and dungeon finder quest by the class byte
    void OnClassSwitchEnded(Player* player, uint8 outcome) override
    {
        if (outcome == MW_CLASS_SWITCH_SWITCHED)
        {
            EverQuest->GrantDeathKnightStartAfterClassSwitchForPlayer(player);
            // T1327: the start standing with EverQuest's factions follows the class byte
            if (EverQuest->IsEnabled == true)
                EverQuest->ApplyEQOriginFactionStandingForPlayer(player);
        }
        EverQuest->HandleNorrathClassSwitchEndedForPlayer(player, outcome);
    }

    // A Norrath class's own level changed (stage 3b-1: the secondary experience pool raised the Secondary's record)
    void OnClassLevelChanged(Player* player, uint8 slot, MWClassId cls, uint8 oldRealLevel) override
    {
        EverQuest->HandleNorrathClassLevelChangedForPlayer(player, slot, cls, oldRealLevel);
    }

    bool PrepareClassImport(Player* player, MWClassId /*primary*/, MWClassId cls, MWClassImport& import, std::string& /*refusal*/) const override
    {
        return EverQuest->PrepareLegacyClassImportForPlayer(player, cls, import);
    }

    // MW-DEV T1290 (the Meta Points of progress achievements): the highest level of any EverQuest class held, with those that have only their
    // mod_everquest_characters profile (never seated since the class records).  One query, once per login at most.  A row of no class (0) doesn't count
    uint8 GetHighestHeldClassLevel(Player* player) const override
    {
        uint8 highest = 0;
        if (EverQuest->IsEnabled == false)
            return highest;
        for (auto const& levelPair : EverQuest->GetClassLevelsByClassForPlayer(player))
            if (levelPair.first != EQ_EQCLASS_NONE && levelPair.first <= EQ_EQCLASS_HIGHEST_ID && levelPair.second > highest)
                highest = levelPair.second;
        return highest;
    }

    void AddClassSwitchKeptAuras(std::unordered_set<uint32>& spellIds) const override
    {
        if (EverQuest->IsEnabled == false)
            return;
        for (uint32 spellID : EverQuest->GetAuraSpellIDsKeptOnSecondaryClassSwitch())
            spellIds.insert(spellID);
    }

    // MW-DEV stage 6 chunk 6.5 (D105): the auras the module works out from what the character has, which are no class combination's: the engine
    // drops them at a switch and HandleNorrathClassSwitchEndedForPlayer's refresh puts the right ones back.  Startup data; any thread
    void AddClassSwitchDerivedAuras(std::unordered_set<uint32>& spellIds) const override
    {
        if (EverQuest->IsEnabled == false)
            return;
        // Research 36-X2: the cast speed helper (EverQuest_CastAdjustments.cpp), the only one left of the class auras the module owned outright
        if (EverQuest->ConfigSystemCastSpeedHelperSpellID != 0)
            spellIds.insert(EverQuest->ConfigSystemCastSpeedHelperSpellID);
        // Research 34 (34-A3 C4, D1624): the EverQuest AA carriers are derived too: never parked, put back at the switch end
        EverQuestAA->AddCarrierSpellIDs(spellIds);
        // Research 36-X3: the Meta keystone mechanics' carriers, the Lucky Strike ready buff and the Desperate Casting marker follow the vector, not the combination
        EverQuestMeta->AddDerivedAuraSpellIDs(spellIds);
    }

    // MW-DEV stage 8 chunk 8.2 (research 12 section 4.2, Norrath): the groups an EverQuest class has.  The stock groups 0 to 18 without the shirt (3) and
    // the tabard (18): an all-EverQuest character has neither (the owner's Y10, D147).  Face (19) and Arms (20) since chunk 8.5b: their items (inventory
    // types 29 and 31) live in the class's container and are in effect while the class is chosen there (the core's Player::GetClassContainerItemInEffect).
    // Instrument (22) is the Bard's only (MW-DEV T1174, the owner's ruling)
    // A constant: any thread
    uint32 GetEquipmentGroupMask(uint16 classId) const override
    {
        if (classId == EQ_EQCLASS_NONE || classId > EQ_EQCLASS_HIGHEST_ID)
            return 0;
        return classId == EQ_EQCLASS_BARD ? EQ_NORRATH_EQUIP_GROUP_MASK | (1u << MW_EQUIP_GROUP_INSTRUMENT) : EQ_NORRATH_EQUIP_GROUP_MASK;
    }

    // MW-DEV T1174: Norrath has an Instrument place, so its instruments (the core's Player::IsClassInstrument) fit it as well as a hand.  A constant: any thread
    bool HasInstrumentGroup() const override { return true; }

    // MW-DEV stage 8 chunk 8.2 (research 12 section 4.2, Norrath): whether an EverQuest class may wear an item in its own slot.  The item's
    // AllowedEQClassMask is 0, or the item has no mod_everquest_item_template row (110451 to 110453, the start outfit pieces), or the mask names the
    // class; and when the item has a proficiency line (ItemTemplate::GetSkill), the class can have it (MWClassMgr::CanClassHaveSkill: the class owns the
    // line by its mod_everquest_playerautolearnskills rows, or no EverQuest class owns it, as Cloth).  Whether the CHARACTER has the line, the required
    // level, skill, spell and reputation stay the core's tests (Player::CanClassWearItem, Player::CanUseItem).  The core asks this on the player's map
    // thread (and the world thread for a GM command or a login); it reads the startup copy of the class masks and startup skill data only
    bool ClassMayWearItem(Player const* /*player*/, uint16 classId, ItemTemplate const* proto, std::string* reason) const override
    {
        if (proto == nullptr || classId == EQ_EQCLASS_NONE || classId > EQ_EQCLASS_HIGHEST_ID)
            return false;
        auto maskItr = ItemEQClassMask.find(proto->ItemId);
        if (maskItr != ItemEQClassMask.end() && (maskItr->second & (1u << (classId - 1))) == 0)
        {
            if (reason != nullptr)
                *reason = Acore::StringFormat("the item is for other EverQuest classes (class mask {})", maskItr->second);
            return false;
        }
        if (uint32 skillID = proto->GetSkill())
        {
            if (sMWClassMgr->CanClassHaveSkill(MWClassId(MW_WORLD_NORRATH, classId), skillID) == false)
            {
                if (reason != nullptr)
                    *reason = Acore::StringFormat("that class cannot have its proficiency (skill line {})", skillID);
                return false;
            }
        }
        return true;
    }

    // MW-DEV chunk 24-P2a (T306, T312; core 24-P1b): the EQ class that owns a pet no seated class's ClassOwnsSpell claims (an item's pet, or a pet spell whose
    // scroll this build culls).  In order, the first mask that names an EQ class seated now decides: the items that cast the spell on use or on hit, then the
    // classes that learn the spell, then (the spell not known, or neither of its masks naming a seated class) the same two ORed over every pet spell of the
    // creature.  spellId 0 (a saved row from before the stamp) asks by creature only; creatureEntry 0 by spell only (no caller passes 0 today: the load, the
    // saves, .mwpet list and the class switch planner, PlayerClassSwitch.cpp:790, all pass the pet's or the row's entry).  Of a mask,
    // the class in the earliest slot wins (Primary, Secondary, Bonus): a Shadowknight with no Necromancer seated owns an SK and Necromancer pet.  The core
    // asks this in pet saves, at pet load and in the class switch planner, on the player's map thread: it only reads the startup maps
    // (EverQuestMod::LoadPetOwnerClassData; on a world database without mod_everquest_pet.EQOwnerClassMask the learners' masks are empty and only the
    // items' answer) and the player's slots.  The creature step merges the classes of every pet spell of that creature
    MWClassId GetPetOwnerClass(Player const* player, uint32 spellId, uint32 creatureEntry) const override
    {
        if (player == nullptr || player->GetClassSet().loaded == false)
            return MWClassId();
        if (spellId != 0)
        {
            MWClassId cls = GetFirstSeatedClassOfMask(player, FindMask(EverQuest->PetItemEQClassMaskBySpellID, spellId));
            if (cls.IsSet() == true)
                return cls;
            cls = GetFirstSeatedClassOfMask(player, FindMask(EverQuest->PetEQOwnerClassMaskBySpellID, spellId));
            if (cls.IsSet() == true)
                return cls;
        }
        if (creatureEntry != 0)
            return GetFirstSeatedClassOfMask(player, FindMask(EverQuest->PetEQOwnerClassMaskByCreatureTemplateID, creatureEntry));
        return MWClassId();
    }

    // 29-E2c (research 29 spec D1226): the Ability Link apparition of an EverQuest partner spell wears the character's own EverQuest identity (its
    // EQ race's character model at the native gender, its creation-page look and its EQ class's items), whatever the player shows now.  Both answers
    // come from one resolve (EverQuestMod::TryResolveEQIdentityForApparition), so whenever ApparitionDisplay says true for a player and slot,
    // BuildApparitionMirrorData does too (the core falls back to the whole WoW look otherwise).  Memory only and stateless.  The core asks
    // ApparitionDisplay on the owner's map thread at the dress, and BuildApparitionMirrorData again for every push and every mirror request (also on
    // the world thread while the maps are idle); it keeps no packet.  The answers stay consistent because the origin state and face caches are never
    // erased while the player is in the world, and a class switch removes the apparition
    bool ApparitionDisplay(Player* player, uint8 classSlot, uint32& displayIdOut, float& scaleOut) const override
    {
        EverQuestApparitionIdentity identity;
        if (EverQuest->TryResolveEQIdentityForApparition(player, classSlot, identity) == false)
            return false;
        displayIdOut = identity.Character->DisplayID;
        scaleOut = identity.Character->Scale;
        return true;
    }

    bool BuildApparitionMirrorData(Player* player, Creature const* apparition, uint8 classSlot, WorldPacket& data) const override
    {
        if (apparition == nullptr)
            return false;
        EverQuestApparitionIdentity identity;
        if (EverQuest->TryResolveEQIdentityForApparition(player, classSlot, identity) == false)
            return false;
        EverQuest->BuildApparitionMirrorDataPacket(player, apparition->GetGUID(), classSlot, identity, data);
        return true;
    }

    // MW-DEV 18.26: where Teleport: Norrath lands a character with no stored place in Norrath: its EverQuest bind point, when that is on an EverQuest
    // map its players may enter.  The core asks once, when the cast went through (the player's map thread), checks the answer and otherwise goes on to
    // the world's start
    bool GetWorldTeleportStart(Player const* player, uint8 /*sub*/, WorldLocation& loc) const override
    {
        uint32 mapID = 0;
        float x = 0;
        float y = 0;
        float z = 0;
        if (EverQuest->TryGetEQBindHomePosition(player, mapID, x, y, z) == false || EverQuest->IsMapIDAnEverQuestMap(mapID) == false
            || EverQuest->IsMapRestrictedForPlayers(mapID) == true)
            return false;
        loc.WorldRelocate(mapID, x, y, z, player->GetOrientation());
        return true;
    }

    // GM .mwclass coverage: the legacy current secondary EQ class of every character (mod_everquest_character_settings) and the parked legacy
    // profiles' spells and skills (mod_everquest_character_class_spell, _skills; eqclass 0 is the "None" profile, which parks under no EQ class).
    // Read only, synchronous, on the world thread that runs the command
    void AddCoverageInput(MWClassCoverageInput& input) const override
    {
        if (QueryResult result = CharacterDatabase.Query("SELECT `guid`, `currentSecondaryClass` FROM `mod_everquest_character_settings` WHERE `currentSecondaryClass` <> 0"))
        {
            do
            {
                Field* fields = result->Fetch();
                input.classesByGuid[fields[0].Get<uint32>()].push_back(MWClassId(MW_WORLD_NORRATH, fields[1].Get<uint8>()));
            } while (result->NextRow());
        }

        if (QueryResult result = CharacterDatabase.Query("SELECT `guid`, `eqclass`, `spell` FROM `mod_everquest_character_class_spell`"))
        {
            std::vector<MWClassCoverageRow>& rows = input.spellRowsBySource["mod_everquest_character_class_spell"];
            do
            {
                Field* fields = result->Fetch();
                MWClassCoverageRow row;
                row.guid = fields[0].Get<uint32>();
                uint8 eqClassID = fields[1].Get<uint8>();
                if (eqClassID != EQ_EQCLASS_NONE)
                    row.parkedClass = MWClassId(MW_WORLD_NORRATH, eqClassID);
                row.id = fields[2].Get<uint32>();
                rows.push_back(row);
            } while (result->NextRow());
        }

        // MW-DEV stage 6 chunk 6.1 (.mwclass spellcoverage): each pre-rewrite profile's own level (mod_everquest_characters; under the pre-rewrite model the
        // active profile's level was the character's) and the highest level it held before a death took levels (mod_everquest_character_death_talent_level,
        // read only since stage 3b-1).  eqclass 0, the "None" profile, is keyed (5, 0).  Thread safety: as the rest of this function (read only,
        // synchronous, the world thread that runs the command; it writes only the caller's input)
        if (QueryResult result = CharacterDatabase.Query("SELECT `guid`, `eqclass`, `level` FROM `mod_everquest_characters`"))
        {
            do
            {
                Field* fields = result->Fetch();
                MWClassId cls(MW_WORLD_NORRATH, fields[1].Get<uint8>());
                input.levelsByGuidClass[std::make_pair(fields[0].Get<uint32>(), cls.Packed())].level = fields[2].Get<uint8>();
            } while (result->NextRow());
        }
        if (QueryResult result = CharacterDatabase.Query("SELECT `guid`, `eqclass`, `talentLevel` FROM `mod_everquest_character_death_talent_level`"))
        {
            do
            {
                Field* fields = result->Fetch();
                MWClassId cls(MW_WORLD_NORRATH, fields[1].Get<uint8>());
                input.levelsByGuidClass[std::make_pair(fields[0].Get<uint32>(), cls.Packed())].holdLevel = fields[2].Get<uint8>();
            } while (result->NextRow());
        }

        if (QueryResult result = CharacterDatabase.Query("SELECT `guid`, `eqclass`, `skill` FROM `mod_everquest_character_class_skills`"))
        {
            std::vector<MWClassCoverageRow>& rows = input.skillRowsBySource["mod_everquest_character_class_skills"];
            do
            {
                Field* fields = result->Fetch();
                MWClassCoverageRow row;
                row.guid = fields[0].Get<uint32>();
                uint8 eqClassID = fields[1].Get<uint8>();
                if (eqClassID != EQ_EQCLASS_NONE)
                    row.parkedClass = MWClassId(MW_WORLD_NORRATH, eqClassID);
                row.id = fields[2].Get<uint16>();
                rows.push_back(row);
            } while (result->NextRow());
        }
    }

    void Build(EverQuestMod* everQuest)
    {
        SpellClassMask.clear();
        SkillClassMask.clear();
        uint32 autoLearnSpellCount = 0;
        uint32 scrollSpellCount = 0;
        uint32 disciplineCount = 0;

        // MW-DEV stage 6 chunk 6.1 (MWDevNotes research 11 sections 3.2 and 7 item 1): each grant that makes a class own a spell here is also that
        // class's LEVEL ROW in the core's class-spell registry (MWClassMgr::RegisterClassSpellLevel), from the same three tables in the same pass, so
        // ownership and level rows cannot disagree and nothing is derived twice: an autolearn row at its level (auto; also conditional when the
        // module grants it to that class only under a further condition: a row naming a WoW class, or the class's rows for the spell naming fewer races
        // than the table's rows do, e.g. 86911 Slam, 4 of 10 races; the table has one row per race), a class scroll at its RequiredLevel (item; the module's own scroll level map,
        // built with the item focus data), a discipline at its UseLevel (discipline).  The core joins two rows of one class and
        // spell (the lower level, both flags).  Thread safety: startup only, the world thread in OnAfterConfigLoad (never on a reload); it reads the module's startup tables and writes only the core's registry, which the
        // core freezes later in the same startup (BuildClassSpellLevels) and every thread then reads with no lock
        uint32 levelRowCount = 0;
        set<uint8> autoLearnRaces;                                          // Every race the autolearn table names
        map<pair<uint8, uint32>, set<uint8>> autoLearnRacesByClassSpell;    // (class, spell) -> the races its rows name
        set<pair<uint8, uint32>> autoLearnByWowClass;                       // (class, spell) pairs with a row naming a WoW class
        for (auto const& classPair : everQuest->PlayerAutoLearnSpellsByClassID)
            for (EverQuestAutoLearnSpell const& autoLearnSpell : classPair.second)
            {
                autoLearnRaces.insert(autoLearnSpell.RaceID);
                autoLearnRacesByClassSpell[make_pair(classPair.first, autoLearnSpell.SpellID)].insert(autoLearnSpell.RaceID);
                if (autoLearnSpell.WOWClassID != 0 || autoLearnSpell.ReqSpellID != 0)   // a WoW class or a required spell (27-T3): conditional
                    autoLearnByWowClass.insert(make_pair(classPair.first, autoLearnSpell.SpellID));
            }
        for (auto const& classPair : everQuest->PlayerAutoLearnSpellsByClassID)
        {
            for (EverQuestAutoLearnSpell const& autoLearnSpell : classPair.second)
            {
                if (AddSpell(autoLearnSpell.SpellID, classPair.first))
                {
                    ++autoLearnSpellCount;
                    pair<uint8, uint32> classSpell = make_pair(classPair.first, autoLearnSpell.SpellID);
                    set<uint8> const& races = autoLearnRacesByClassSpell[classSpell];
                    bool conditional = autoLearnByWowClass.count(classSpell) != 0 || (races.count(0) == 0 && races.size() < autoLearnRaces.size());
                    uint8 flags = MW_CLASS_SPELL_LEVEL_AUTO | (conditional ? MW_CLASS_SPELL_LEVEL_CONDITIONAL : 0);
                    sMWClassMgr->RegisterClassSpellLevel(MW_WORLD_NORRATH, classPair.first, autoLearnSpell.SpellID, autoLearnSpell.Level, flags);
                    ++levelRowCount;
                }
            }
        }
        for (auto const& spellPair : everQuest->ScrollLearnLevelByEQClassIDBySpellID)
        {
            for (auto const& classLevelPair : spellPair.second)
            {
                if (AddSpell(spellPair.first, classLevelPair.first))
                {
                    ++scrollSpellCount;
                    sMWClassMgr->RegisterClassSpellLevel(MW_WORLD_NORRATH, classLevelPair.first, spellPair.first, uint8(std::min<uint32>(classLevelPair.second, 255)),
                        MW_CLASS_SPELL_LEVEL_ITEM);
                    ++levelRowCount;
                }
            }
        }
        for (auto const& disciplinePair : everQuest->DisciplinesBySpellID)
        {
            for (auto const& classLevelPair : disciplinePair.second.UseLevelsByEQClassID)
            {
                if (AddSpell(disciplinePair.first, classLevelPair.first))
                {
                    ++disciplineCount;
                    sMWClassMgr->RegisterClassSpellLevel(MW_WORLD_NORRATH, classLevelPair.first, disciplinePair.first, classLevelPair.second, MW_CLASS_SPELL_LEVEL_DISCIPLINE);
                    ++levelRowCount;
                }
            }
        }
        for (auto const& classPair : everQuest->PlayerAutoLearnSkillsByEQClassID)
        {
            if (classPair.first == EQ_EQCLASS_NONE || classPair.first > 32)
                continue;
            for (uint32 skillID : classPair.second)
                SkillClassMask[skillID] |= 1u << (classPair.first - 1);
        }

        // Ruling 2 (DESIGN.md B.0, stage 3a-2): Subtlety (39) and Lockpicking (633) for the EQ Rogue, Marksmanship (163) for the EQ Ranger.  The spells
        // on them are found through the SkillLineAbility map at lookup time (ClassOwnsSpell), since the DBC stores load after this
        RulingTwoSkillClassMask.clear();
        RulingTwoSkillClassMask[EQ_RULING_TWO_SKILL_SUBTLETY] |= 1u << (EQ_EQCLASS_ROGUE - 1);
        RulingTwoSkillClassMask[EQ_RULING_TWO_SKILL_LOCKPICKING] |= 1u << (EQ_EQCLASS_ROGUE - 1);
        RulingTwoSkillClassMask[EQ_RULING_TWO_SKILL_MARKSMANSHIP] |= 1u << (EQ_EQCLASS_RANGER - 1);
        for (auto const& linePair : RulingTwoSkillClassMask)
            SkillClassMask[linePair.first] |= linePair.second;

        LOG_INFO("module.EverQuest", "EverQuestMod Norrath class ownership: {} spells owned ({} autolearn rows, {} class scroll grants, {} discipline grants), {} skill lines "
            "(lines 39 and 633 for the Rogue, 163 for the Ranger, with their spells); {} class spell level registrations",
            SpellClassMask.size(), autoLearnSpellCount, scrollSpellCount, disciplineCount, SkillClassMask.size(), levelRowCount);

        // MW-DEV stage 8 chunk 8.2: the items limited to some EverQuest classes, for ClassMayWearItem (mod_everquest_item_template is loaded before this,
        // at the same startup, and never reloaded)
        ItemEQClassMask.clear();
        for (auto const& itemPair : everQuest->ItemTemplatesByEntryID)
            if (itemPair.second.AllowedEQClassMask != 0)
                ItemEQClassMask[itemPair.first] = itemPair.second.AllowedEQClassMask;
        LOG_INFO("module.EverQuest", "EverQuestMod Norrath equipment answers: groups 0x{:X} for every EverQuest class (the Bard also Instrument, 22); {} items limited to some EverQuest classes",
            uint32(EQ_NORRATH_EQUIP_GROUP_MASK), ItemEQClassMask.size());
    }

private:
    // GetPetOwnerClass's lookups: find only (any thread, no insert)
    static uint32 FindMask(unordered_map<uint32, uint32> const& masks, uint32 key)
    {
        auto itr = masks.find(key);
        return itr != masks.end() ? itr->second : 0;
    }

    // The seated Norrath class, in slot order, whose bit (eqclass - 1) the mask has; none when the mask names no seated class
    static MWClassId GetFirstSeatedClassOfMask(Player const* player, uint32 eqClassMask)
    {
        if (eqClassMask == 0)
            return MWClassId();
        MWClassSet const& classSet = player->GetClassSet();
        for (uint8 slot = 0; slot < MAX_MW_CLASS_SLOTS; ++slot)
        {
            MWActiveClass const& active = classSet.slots[slot];
            if (active.IsSet() == false || active.cls.world != MW_WORLD_NORRATH || active.cls.id == EQ_EQCLASS_NONE || active.cls.id > EQ_EQCLASS_HIGHEST_ID)
                continue;
            if ((eqClassMask & (1u << (active.cls.id - 1))) != 0)
                return MWClassId(MW_WORLD_NORRATH, active.cls.id);
        }
        return MWClassId();
    }

    bool AddSpell(uint32 spellID, uint8 eqClassID)
    {
        if (spellID == 0 || eqClassID == EQ_EQCLASS_NONE || eqClassID > 32)
            return false;
        SpellClassMask[spellID] |= 1u << (eqClassID - 1);
        return true;
    }

    static constexpr uint32 EQ_RULING_TWO_SKILL_SUBTLETY = 39;
    static constexpr uint32 EQ_RULING_TWO_SKILL_MARKSMANSHIP = 163;
    static constexpr uint32 EQ_RULING_TWO_SKILL_LOCKPICKING = 633;

    unordered_map<uint32, uint32> SpellClassMask;  // Spell -> EQ class mask (bit eqclass - 1)
    unordered_map<uint32, uint32> SkillClassMask;  // Skill line -> EQ class mask
    unordered_map<uint32, uint32> RulingTwoSkillClassMask;  // Skill line -> EQ class mask, for the lines of ruling 2 only
    unordered_map<uint32, uint32> ItemEQClassMask;  // Item entry -> AllowedEQClassMask, for the items with one that is not 0 (stage 8 chunk 8.2)

    // Groups 0 to 18 (0x7FFFF) without 3, the shirt, and 18, the tabard; with 19, Face, and 20, Arms (MW-DEV stage 8 chunk 8.5b: 0x1BFFF7).  Not
    // MW_EQUIP_GROUP_NO_STOCK_MASK, which also holds Ammunition (no opt-in) and Instrument (the Bard's: GetEquipmentGroupMask)
    static constexpr uint32 EQ_NORRATH_EQUIP_GROUP_MASK = (0x0007FFFFu & ~((1u << EQUIPMENT_SLOT_BODY) | (1u << EQUIPMENT_SLOT_TABARD))) |
        (1u << MW_EQUIP_GROUP_FACE) | (1u << MW_EQUIP_GROUP_ARMS);
};

static EverQuestNorrathClassHandler NorrathClassHandler;

// At startup only (OnAfterConfigLoad, not a reload), once the module's tables are loaded: what the legacy secondary class switch kept on the character
// beyond the core's own rules (the EverQuest.CrossClass.IncludeSkillIDs lines and the PersistOnClassChange spells), and the Norrath class handler.  The
// core freezes both when it builds its class ownership, later in the same startup
void EverQuestMod::RegisterClassOwnershipData()
{
    for (uint32 skillID : ConfigCrossClassIncludeSkillIDs)
        sMWClassMgr->RegisterCharacterWideSkill(skillID);
    for (auto const& spellPair : SpellDataBySpellID)
        if (spellPair.second.PersistOnClassChange == true)
            sMWClassMgr->RegisterCharacterWideSpell(spellPair.first);

    NorrathClassHandler.Build(this);
    sMWClassMgr->RegisterWorldHandler(MW_WORLD_NORRATH, &NorrathClassHandler);
}

// The Norrath class handler's CanSwitch (the core's class switch engine asks it, at the request and again just before the switch; stage 4, step 0a): the
// legacy rules a secondary EQ class change always had beyond the core's own checks, judged against the Primary of the request (its WoW class's class
// map: the current one for a Secondary change, the new one for a Primary change).  The Bonus is derived from the Primary and the Secondary and is never
// a pick, so it is always allowed.  The Secondary, entering or kept through a Primary change (from == to), must be in that class map's eligible mask
// (D16: a kept Secondary the new Primary does not allow refuses the Primary change, and says so).  A class (or None) with a legacy profile still to
// bring over is not refused here (stage 3a-3): the switch imports it.  Reads only the player's own state and startup data (the class map), on the
// thread the engine calls from (the player's map thread, or the world thread for a command while the maps are not updating); the pending
// equipment storage test takes RuntimeStateMutex itself
// MW-DEV stage 5b (chunk 5b.2, research 10 section 7.6): a Norrath class entering the Primary slot is allowed when the module is enabled (refused when it is
// not: the module is what makes a Norrath Primary right), the character is in no game identity form and no equipment storage commit is pending.  Under a
// Primary of another world (the request's) no pre-rewrite list is asked of the Secondary, entering or kept (D76): with the roles and alignment unset the
// GM command takes any Secondary (the player's own switch is refused before it gets here, BeginSecondaryClassChangeForPlayer); with them set the core's
// class matrix has decided already and the helper answers from it.  The class byte is never read here: a stand-in's list is never consulted
bool EverQuestMod::CanSwitchNorrathClassForPlayer(Player* player, uint8 slot, MWClassId from, MWClassId to, MWClassSwitchRequest const& request, std::string& reasonOut)
{
    if (player == nullptr)
        return true;
    if (IsEnabled == false)
    {
        if (slot == MW_CLASS_SLOT_PRIMARY && to.IsSet() == true && to.world == MW_WORLD_NORRATH)
        {
            reasonOut = "EverQuest classes cannot be your Primary class right now.";
            return false;
        }
        return true;
    }

    // A game identity form (the Ragnarok Online form) wears the other game's gear, which the switch would park as EQ class gear
    if (IsInGameIdentityForm(player) == true)
    {
        reasonOut = "Your secondary EverQuest class can't be changed while you are in another world's form.";
        return false;
    }
    if (IsEquipmentStorageCommitPendingForPlayer(player) == true)
    {
        reasonOut = "Your secondary class equipment is still being saved. Try again in a moment.";
        return false;
    }

    // A Norrath Primary (stage 5b) passes on the three tests above; only a Secondary is put to a list
    if (slot != MW_CLASS_SLOT_SECONDARY || to.IsSet() == false || to.world != MW_WORLD_NORRATH)
        return true;
    // No pre-rewrite list under a Primary of another world (D76): the matrix when it is in force for this switch, else any (a GM's pick)
    if (request.primary.world != MW_WORLD_AZEROTH && player->HasClassMatrixAttributes(request) == false)
        return true;

    // MW-DEV stage 2b (D42): for a character with its roles and alignment set the core's class matrix decides instead of the class map (the core asks it of
    // the class entering the slot before this handler, and a Secondary kept through a Primary change is open already), so the helper answers from it.
    // Stage 2c: judged by the roles and alignment the switch is judged by (IsEQClassEligibleSecondaryForSwitch): the new ones for a switch that lands a
    // change of them, which may put the matrix in force where the class map's list was asked before
    uint8 primaryWOWClassID = request.primary.world == MW_WORLD_AZEROTH ? uint8(request.primary.id) : uint8(0);
    uint8 eqClassID = uint8(to.id);
    if (to.id > EQ_EQCLASS_HIGHEST_ID || IsEQClassEligibleSecondaryForSwitch(player, request, primaryWOWClassID, eqClassID) == false)
    {
        if (from == to)
            reasonOut = Acore::StringFormat("Your Secondary class |cffFF0000{}|r cannot go with {}. Change or drop it first.", sMWClassMgr->GetClassName(to),
                sMWClassMgr->GetClassName(request.primary));
        else
            reasonOut = Acore::StringFormat("|cffFF0000{}|r is not a valid secondary EQ class for your character.", GetEQClassStringFromID(eqClassID));
        return false;
    }
    // A legacy profile of the class not brought over yet is imported by the switch (PrepareLegacyClassImportForPlayer, stage 3a-3)
    return true;
}

// MW-DEV stage 2c (D44): IsEQClassEligibleSecondaryForPlayer for a class switch, by the roles and alignment the switch is judged by.  A switch that lands a
// change of roles or alignment (Player::ChangeClassMatrixAttributes; MWClassSwitchRequest::landsMatrixValues) carries the new values, and the core's
// HasClassMatrixAttributes / GetClassClosedReasons with the request answer from them; any other switch is judged by the character's own, so this is then
// exactly IsEQClassEligibleSecondaryForPlayer.  A Secondary the class matrix closes (a dormant class) is never eligible.
// Thread safety: called from CanSwitchNorrathClassForPlayer, on the thread that runs the player (its map thread inside Player::Update, or the world thread for
// a GM command while the maps are not updating).  It reads the player's own class set, the request (the engine's, passed by reference, never kept) and startup
// data (the class map, the core's class registry, never written after startup); it writes nothing, so it takes no lock
bool EverQuestMod::IsEQClassEligibleSecondaryForSwitch(Player* player, MWClassSwitchRequest const& request, uint8 primaryWOWClassID, uint8 eqClassID)
{
    if (eqClassID == EQ_EQCLASS_NONE || eqClassID > EQ_EQCLASS_HIGHEST_ID)
        return false;
    if (player != nullptr && player->HasClassMatrixAttributes(request) == true)
        return player->GetClassClosedReasons(MWClassId(MW_WORLD_NORRATH, eqClassID), request) == 0;
    // MW-DEV stage 5b: the request's Primary of another world has no list (primaryWOWClassID 0)
    return IsEQClassEligibleSecondaryForPlayer(player, primaryWOWClassID, eqClassID);
}

// MW-DEV stage 2b (DESIGN.md section 9, D42 and R6): the class matrix replaces the class map's per-WoW-class eligible secondary lists for a character whose two
// roles and alignment are set; a character with any of them unset (every character until creation asks for them and the migration fills them) keeps the
// lists.  Reads the player's own class set (on the thread that runs the player: its map thread, or the world thread for a command or the login load) and
// startup data (the class map, the core's class registry), so no lock
bool EverQuestMod::IsEQClassEligibleSecondaryForPlayer(Player* player, uint8 primaryWOWClassID, uint8 eqClassID)
{
    if (eqClassID == EQ_EQCLASS_NONE || eqClassID > EQ_EQCLASS_HIGHEST_ID)
        return false;
    if (player != nullptr && player->HasClassMatrixAttributes() == true)
    {
        // MW-DEV stage 5b (chunk 5b.2, D61): a Norrath Primary's own class is never offered as its Secondary
        MWActiveClass const& primary = player->GetPrimaryClass();
        if (player->GetClassSet().loaded == true && primary.IsSet() == true && primary.cls == MWClassId(MW_WORLD_NORRATH, eqClassID))
            return false;
        return player->IsClassOpen(MWClassId(MW_WORLD_NORRATH, eqClassID));
    }
    // MW-DEV stage 5b (chunk 5b.2, D76): a Primary of another world has no pre-rewrite list (GetSecondaryListWOWClassIDForPlayer gives 0)
    if (primaryWOWClassID == 0)
        return false;
    const EverQuestClassMap classMap = GetClassMapForWOWClassID(primaryWOWClassID);
    return (classMap.EQClassIDEligibleSecondMask & (1u << (eqClassID - 1))) != 0;
}

// MW-DEV stage 5b (chunk 5b.2; EverQuest.h).  The player's own class set, on the thread that runs the player; startup data; no lock
uint8 EverQuestMod::GetSecondaryListWOWClassIDForPlayer(Player* player)
{
    if (player == nullptr)
        return 0;
    if (player->GetClassSet().loaded == false)
        return player->getClass();
    MWActiveClass const& primary = player->GetPrimaryClass();
    return (primary.IsSet() == true && primary.cls.world == MW_WORLD_AZEROTH) ? uint8(primary.cls.id) : uint8(0);
}

bool EverQuestMod::IsSecondaryClassSetByGameMasterOnlyForPlayer(Player* player)
{
    return player != nullptr && player->GetClassSet().loaded == true && GetSecondaryListWOWClassIDForPlayer(player) == 0 && player->HasClassMatrixAttributes() == false;
}

// MW-DEV stage 5b (chunk 5b.2, research 10 section 7.6, D80; EverQuest.h): the class list.  Slot order (Primary, Secondary, Bonus); a class is listed
// once.  Every caller combines the entries order-free (any of them allows; the lowest or highest level or reach; a mask of all of them), except
// autolearn, which learns each class's rows in turn (the final set of spells and skills does not depend on the order).  The player's own class set
// on the thread that runs the player; the class map is startup data; a set not loaded reads the settings cache entry (its own thread too)
std::vector<EverQuestMod::EverQuestPlayerEQClass> EverQuestMod::GetEQClassesForPlayer(Player* player, bool forPermission)
{
    std::vector<EverQuestPlayerEQClass> classes;
    if (player == nullptr)
        return classes;
    auto addClass = [&classes](uint8 eqClassID, uint8 slot)
    {
        if (eqClassID == EQ_EQCLASS_NONE || eqClassID > EQ_EQCLASS_HIGHEST_ID)
            return;
        for (EverQuestPlayerEQClass const& listed : classes)
            if (listed.EQClassID == eqClassID)
                return;
        EverQuestPlayerEQClass entry;
        entry.EQClassID = eqClassID;
        entry.Slot = slot;
        classes.push_back(entry);
    };

    // Before the class set: the class byte's class map base and the settings' secondary class, for granting and permitting alike (as before)
    if (player->GetClassSet().loaded == false)
    {
        addClass(GetClassMapForWOWClassID(player->getClass()).EQClassIDBase, uint8(MAX_MW_CLASS_SLOTS));
        addClass(GetOrLoadActivePlayerClassControllerData(player)->CurrentSecondClass, uint8(MW_CLASS_SLOT_SECONDARY));
        return classes;
    }

    for (uint8 slot = 0; slot < MAX_MW_CLASS_SLOTS; ++slot)
    {
        MWActiveClass const& active = player->GetClassSet().slots[slot];
        if (active.IsSet() == true && active.cls.world == MW_WORLD_NORRATH)
            addClass(uint8(std::min<uint16>(active.cls.id, 255)), slot);
    }

    // D80: a WoW Primary's class map base still permits (the class of the set's Primary slot; the class byte's but for the moment of a Primary change
    // between the engine's set and its reload)
    if (forPermission == true)
    {
        MWActiveClass const& primary = player->GetPrimaryClass();
        if (primary.IsSet() == true && primary.cls.world == MW_WORLD_AZEROTH)
            addClass(GetClassMapForWOWClassID(uint8(primary.cls.id)).EQClassIDBase, uint8(MAX_MW_CLASS_SLOTS));
    }
    return classes;
}

// MW-DEV stage 5b (chunk 5b.2).  The player's own class set (its thread); before it loads, the class byte's class map base, as before
uint8 EverQuestMod::GetDisplayPrimaryEQClassForPlayer(Player* player)
{
    if (player == nullptr)
        return EQ_EQCLASS_NONE;
    if (player->GetClassSet().loaded == false)
        return GetClassMapForWOWClassID(player->getClass()).EQClassIDBase;
    MWActiveClass const& primary = player->GetPrimaryClass();
    if (primary.IsSet() == true && primary.cls.world == MW_WORLD_NORRATH && primary.cls.id <= EQ_EQCLASS_HIGHEST_ID)
        return uint8(primary.cls.id);
    if (primary.IsSet() == true && primary.cls.world == MW_WORLD_AZEROTH)
        return GetClassMapForWOWClassID(uint8(primary.cls.id)).EQClassIDBase;
    return EQ_EQCLASS_NONE;
}

// The EQ class whose abilities this character gets as its WoW class's base EQ class (stage 4, step 0e, D17, TODO T32): the Bonus, which the core derives
// from the Primary and a Norrath Secondary (none with no Secondary, or when it would be the Secondary itself).  A character being created has no class
// set loaded yet, so it keeps the class map's answer.  The player's own class set, read on its own thread
uint8 EverQuestMod::GetBonusEQClassForPlayer(Player* player)
{
    if (player == nullptr)
        return EQ_EQCLASS_NONE;
    if (player->GetClassSet().loaded == false)
        return GetClassMapForWOWClassID(player->getClass()).EQClassIDBase;
    MWActiveClass const& bonus = player->GetBonusClass();
    if (bonus.IsSet() == true && bonus.cls.world == MW_WORLD_NORRATH && bonus.cls.id != EQ_EQCLASS_NONE && bonus.cls.id <= EQ_EQCLASS_HIGHEST_ID)
        return uint8(bonus.cls.id);
    return EQ_EQCLASS_NONE;
}

// MergedWorlds class system, stage 3b-1 (DESIGN.md 4.4 and B.5): the EverQuest side of per-class levels.  Kept beside the Norrath class handler
// (and out of EverQuest.cpp, which is at the object file's section limit).  All of it runs on the player's map thread (or the world thread for a
// command or the login load) and touches only that player's own state, the core's class set and the module's startup data

// POOL-KEEP (Nathan 2026-12-21, reverses D16; PLAN-POOLKEEP, Lane Core's review): the bonus (Secondary) experience pool no longer fills for anyone,
// but what a character holds is kept and spent with `.class poolspend` on the seated Primary only, when it is a World of Warcraft or EverQuest class.
// Each command takes up to the next level, as on Live; an EverQuest Primary at its top takes up to one AA point's price into its AA (Nathan: "Spill
// into AA"); a World of Warcraft Primary at its top is refused.  Never through Player::GiveXP: its AwardBodyExperience would share the amount with a
// same-game Secondary, and it adds Recruit-a-Friend, the favored-zone bonus and rest.  The bar move below is GiveXP's tail for one level, without
// OnPlayerBeforeGetLevelForXPGain (no MW module uses it for levels); a level it gains reaches Meta Points through GiveLevel like any other.  The
// balance is the controller cache's, read once (review M1); the row only ever goes down, by the conditional decrement, in one transaction with the
// character save (and the AA state row for a spill).  Every refusal leaves the balance alone
// POOL-KEEP (the Integrator's readout, 2026-12-21): the addon line's pool fields stay 0|0 (no UI), so `.class pool` tells the player what they hold.  It
// reads the same per-login balance the spend lowers; it changes nothing
std::string EverQuestMod::GetBonusPoolReadoutForPlayer(Player* player)
{
    uint32 const balance = GetOrLoadActivePlayerClassControllerData(player)->BonusPoolBalance;
    if (balance == 0)
        return "Your bonus experience pool is empty.";
    MWActiveClass const& primary = player->GetPrimaryClass();
    if (player->GetClassSet().loaded == true && primary.IsSet() == true &&
        (primary.cls.world == MW_WORLD_AZEROTH || primary.cls.world == MW_WORLD_NORRATH))
        return Acore::StringFormat("Your bonus experience pool holds |cff4CFF00{}|r experience. .class poolspend applies up to a level of it to your |cff4CFF00{}|r.",
            balance, sMWClassMgr->GetClassName(primary.cls));
    return Acore::StringFormat("Your bonus experience pool holds |cff4CFF00{}|r experience. It can only be spent on an EverQuest or World of Warcraft Primary class.", balance);
}

uint32 EverQuestMod::SpendBonusPoolOnPrimaryForPlayer(Player* player, std::string& messageOut)
{
    messageOut.clear();
    if (IsInGameIdentityForm(player) == true)
    {
        messageOut = "Your bonus experience pool can't be used while you are in another world's form.";
        return 0;
    }
    MWActiveClass const& primary = player->GetPrimaryClass();
    if (player->GetClassSet().loaded == false || primary.IsSet() == false ||
        (primary.cls.world != MW_WORLD_AZEROTH && primary.cls.world != MW_WORLD_NORRATH))
    {
        messageOut = "Your bonus experience pool can only be spent on an EverQuest or World of Warcraft Primary class.";
        return 0;
    }
    if (player->IsAlive() == false)
    {
        messageOut = "Your bonus experience pool can't be used while you are dead.";
        return 0;
    }
    if (player->HasPlayerFlag(PLAYER_FLAGS_NO_XP_GAIN) || player->HasPlayerFlag(PLAYER_FLAGS_NO_PLAY_TIME))
    {
        messageOut = "Your bonus experience pool can't be used while experience gain is off.";
        return 0;
    }
    // GiveXP's own silent returns: the world clamp, a set that does not fit the place, a Primary whose world owns its progress
    if (player->IsWorldLevelClamped() == true || player->DoesClassSetFitHere() == false || player->IsLevelStockProgress() == false)
    {
        messageOut = "Your bonus experience pool can't be used here.";
        return 0;
    }
    if (IsPlayerMentorshipLevelAdjusted(player) == true)
    {
        messageOut = "Your bonus experience pool can't be used while in a mentorship.";
        return 0;
    }
    EverQuestPlayerControllerData& controllerData = *GetOrLoadActivePlayerClassControllerData(player);
    uint32 const balance = controllerData.BonusPoolBalance;
    if (balance == 0)
    {
        messageOut = "Your bonus experience pool is empty.";
        return 0;
    }

    std::string const className = sMWClassMgr->GetClassName(primary.cls);
    uint8 const level = player->GetLevel();
    // GiveXP's top: the server's, the Primary's class or world maximum, the trial cap
    uint32 maxLevel = std::min<uint32>(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL), Player::GetClassMaxLevel(primary.cls));
    if (uint32 trialLevelCap = sWorld->getIntConfig(CONFIG_TRIAL_LEVEL_CAP))
        if (player->GetSession() != nullptr && player->GetSession()->IsTrialAccount() == true)
            maxLevel = std::min(maxLevel, trialLevelCap);
    uint32 const curXP = player->GetUInt32Value(PLAYER_XP);
    uint32 const nextLevelXP = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
    bool atTop = level >= maxLevel || nextLevelXP <= curXP;
    uint32 needed = atTop == true ? 0 : nextLevelXP - curXP;
    // Live's rule: at the module's level cap the bar parks one point short of the level, so that last point is never added; a parked bar is the top
    if (atTop == false && ConfigPlayerLevelCap != 0 && uint32(level) + 1 >= ConfigPlayerLevelCap)
    {
        if (needed <= 1)
            atTop = true;
        else
            needed -= 1;
    }

    uint32 const guid = player->GetGUID().GetCounter();
    if (atTop == true)
    {
        uint32 price = 0;
        if (primary.cls.world == MW_WORLD_NORRATH && EverQuestAA->IsActive() == true &&
            EverQuestAA->WillCreditAA(player, MW_CLASS_SLOT_PRIMARY, nullptr, nullptr, true) == true)
            price = EverQuestAA->GetAAPointPrice(player, MW_CLASS_SLOT_PRIMARY);
        if (price == 0)
        {
            messageOut = Acore::StringFormat("Your |cff4CFF00{}|r is at its highest level; your bonus experience pool keeps its |cff4CFF00{}|r experience.", className, balance);
            return 0;
        }
        uint32 const amount = std::min(balance, price);
        controllerData.BonusPoolBalance = balance - amount;   // review M1: memory first
        EverQuestAA->CreditAAExperience(player, MW_CLASS_SLOT_PRIMARY, amount, "the bonus experience pool");
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        trans->Append("UPDATE `mod_everquest_character_settings` SET `secondaryExpPool` = `secondaryExpPool` - {} WHERE `guid` = {} AND `secondaryExpPool` >= {}",
            amount, guid, amount);
        EverQuestAA->AppendSlotClassStateWrite(player, MW_CLASS_SLOT_PRIMARY, trans);
        player->SaveToDB(trans, false, false);
        CharacterDatabase.CommitTransaction(trans);
        LOG_INFO("module.EverQuest", "Bonus pool spend: {} ({}) Primary ({}, {}) {} L{}: {} of {} to AA; {} left", player->GetName(), guid,
            uint32(primary.cls.world), uint32(primary.cls.id), className, uint32(level), amount, balance, controllerData.BonusPoolBalance);
        messageOut = Acore::StringFormat("Applied |cff4CFF00{}|r experience from your bonus experience pool to your |cff4CFF00{}|r's Alternate Advancement ({} left).",
            amount, className, controllerData.BonusPoolBalance);
        return amount;
    }

    uint32 const spend = std::min(balance, needed);
    uint32 newXP = curXP + spend;
    if (newXP >= nextLevelXP)
    {
        player->GiveLevel(uint8(level + 1));
        if (player->GetLevel() <= level)
        {
            // An OnPlayerCanGiveLevel veto: nothing moved, nothing is taken
            messageOut = Acore::StringFormat("Your |cff4CFF00{}|r can't gain a level now; your bonus experience pool keeps its |cff4CFF00{}|r experience.", className, balance);
            return 0;
        }
        newXP -= nextLevelXP;
    }
    controllerData.BonusPoolBalance = balance - spend;   // review M1: memory before the queued write
    player->SendLogXPGain(spend, nullptr, 0);
    player->SetUInt32Value(PLAYER_XP, newXP);
    player->MarkProgressionSummaryDirty();
    if (IsPlayerReportingLevelCap(player) == true)
        EverQuestAA->MarkAAStateChanged(player);    // T1536: this spend parked the bar at the LevelCap
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    trans->Append("UPDATE `mod_everquest_character_settings` SET `secondaryExpPool` = `secondaryExpPool` - {} WHERE `guid` = {} AND `secondaryExpPool` >= {}",
        spend, guid, spend);
    player->SaveToDB(trans, false, false);
    CharacterDatabase.CommitTransaction(trans);
    LOG_INFO("module.EverQuest", "Bonus pool spend: {} ({}) Primary ({}, {}) {} L{}: {} of {} to the level bar (now L{}); {} left", player->GetName(), guid,
        uint32(primary.cls.world), uint32(primary.cls.id), className, uint32(level), spend, balance, uint32(player->GetLevel()), controllerData.BonusPoolBalance);
    messageOut = Acore::StringFormat("Applied |cff4CFF00{}|r experience from your bonus experience pool to your |cff4CFF00{}|r ({} left).",
        spend, className, controllerData.BonusPoolBalance);
    return spend;
}

// O-315 (T957/T958; Lane Core's note section 2): a seated EverQuest Secondary below its level top, or a seated EverQuest Secondary or Bonus at its level top
// that AA credits (EverQuestAAMod::WillCreditAA: AA on, its class at its top, room under the unspent cap), can still use experience.  A mentorship's level
// adjustment shares nothing (the veto), so it answers no.  A query only
bool EverQuestMod::CanUseExperienceAtMaxForPlayer(Player const* constPlayer)
{
    if (IsEnabled == false || constPlayer == nullptr || constPlayer->GetClassSet().loaded == false)
        return false;
    Player* player = const_cast<Player*>(constPlayer);   // the AA and mentorship reads take Player*; nothing is written
    if (IsPlayerMentorshipLevelAdjusted(player) == true)
        return false;
    MWActiveClass const& secondary = player->GetSecondaryClass();
    if (secondary.IsSet() == true && secondary.cls.world == MW_WORLD_NORRATH)
    {
        if (player->GetClassRealLevel(MW_CLASS_SLOT_SECONDARY) < Player::GetClassMaxLevel(secondary.cls))
            return true;
        if (EverQuestAA->WillCreditAA(player, MW_CLASS_SLOT_SECONDARY, nullptr) == true)
            return true;
    }
    // The Bonus has no level of its own: it earns AA only (O-210), while the Primary is at its top, which is the case asked about
    MWActiveClass const& bonus = player->GetBonusClass();
    return bonus.IsSet() == true && bonus.cls.world == MW_WORLD_NORRATH && EverQuestAA->WillCreditAA(player, MW_CLASS_SLOT_BONUS, nullptr) == true;
}

bool EverQuestMod::IsPrimaryAtTopForPlayer(Player* player)
{
    if (player == nullptr || player->GetClassSet().loaded == false || player->GetPrimaryClass().IsSet() == false)
        return false;
    if (player->IsWorldLevelClamped() == true)
        return false;
    // A trial account held below the top is never at it, a parked bar or not (as EverQuestAAMod::IsClassAtAATop)
    uint32 top = std::min<uint32>(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL), Player::GetClassMaxLevel(player->GetPrimaryClass().cls));
    if (uint32 trialLevelCap = sWorld->getIntConfig(CONFIG_TRIAL_LEVEL_CAP))
        if (player->GetSession() != nullptr && player->GetSession()->IsTrialAccount() == true && trialLevelCap < top)
            return false;
    // T1371: the highest level a player reaches is the one below the LevelCap, so the park is the top (O-210: "until the primary class is max level")
    if (IsPlayerReportingLevelCap(player) == true)
        return true;
    return player->GetClassRealLevel(MW_CLASS_SLOT_PRIMARY) >= top;
}

// MergedWorlds class system (stage 3b-1, TODO T29): the death-held talent level is the Primary's, on its class record (Player::GetClassTalentHoldLevel),
// so a change of secondary class can no longer lose it.  The pre-rewrite value, kept per secondary class in mod_everquest_character_death_talent_level
// (now only read), is brought over once, at the character's first login with this build: from the row of the secondary class active at this login,
// when it is above what the record holds.  Called from OnPlayerLoadFromDB, before the core works out the talent points at login (InitTalentForLevel),
// so the talents it holds are never reset by the change.  The core's flag marks it done whether or not there was a row, and the core writes the flag and
// the level in one transaction at the end of the load
void EverQuestMod::CarryLegacyDeathTalentLevelForPlayer(Player* player)
{
    if (player == nullptr || player->GetClassSet().loaded == false)
        return;
    if ((player->GetClassSet().flags & MW_CHARACTER_FLAG_TALENT_HOLD_CARRIED) != 0)
        return;

    uint8 eqClassID = GetCurrentSecondEQClassForPlayer(player);
    uint8 legacyTalentLevel = LoadDeathTalentLevelForPlayerGUIDAndEQClass(player->GetGUID().GetCounter(), eqClassID);
    if (legacyTalentLevel > player->GetClassTalentHoldLevel())
    {
        LOG_INFO("module.EverQuest", "EverQuestMod player {} (guid {}) carried its pre-rewrite death-held talent level {} (secondary EQ class {}) onto its Primary class record (it held {})",
            player->GetName(), player->GetGUID().GetCounter(), uint32(legacyTalentLevel), uint32(eqClassID), uint32(player->GetClassTalentHoldLevel()));
        player->SetClassTalentHoldLevel(legacyTalentLevel);
    }
    player->AddClassSetFlags(MW_CHARACTER_FLAG_TALENT_HOLD_CARRIED);
}

// Stage 4 chunk 4.4 (MWDevNotes research 09 section 6): a character whose Primary class switch made it a Death Knight gets what OnPlayerLogin gives a
// created Death Knight at its first login (AT_LOGIN_FIRST, which a switch never has) when Death Knights start like other classes: Death Gate (without it
// the Ebon Hold's locks hold the character), Runeforging and its skill line.  Each is the Death Knight's by ownership, so it parks and comes back with the
// class: a Death Knight without Death Gate is one taking the class on for the first time, and only then is the Blood Presence the core cast for the
// class's first time (playercreateinfo_cast_spell, Player::ApplyPrimaryClassStart) taken off again, as the first login takes it off.  The switch's
// refresh (RefreshPlayerAfterSecondaryClassChange) then adds Blood Strike and the dungeon finder quest by the class byte, as a login does.
// Thread safety: OnClassSwitchEnded runs on the player's map thread (the switch engine, inside Player::Update).  This touches only the player's own
// spells, skills and auras, and reads the config and the create data map, both loaded at startup and never written after, so it takes no lock
// MW-DEV stage 5b (chunk 5b.2, coordinator decision 1): "the Death Knight is an active WoW class of this character" (Player::IsWowClassActiveForRules), never
// the class byte, which is the Death Knight's stand-in for a Shadow Knight Primary (D73).  For a WoW Death Knight Primary it is exactly the byte's answer
// (the rule mask is built from the byte when it is not a stand-in); a Death Knight Secondary (allowed by the core since chunk 5.4) answers true, so it
// gets the same three things the first time it enters the Secondary slot and keeps them parked with the class between visits (each is the Death Knight's by
// ownership).  The player's own class set and spells, on its map thread
void EverQuestMod::GrantDeathKnightStartAfterClassSwitchForPlayer(Player* player)
{
    if (IsEnabled == false || player == nullptr || ConfigDeathKnightsStartLikeOtherClasses == false || player->IsWowClassActiveForRules(CLASS_DEATH_KNIGHT) == false)
        return;

    bool const firstTime = player->HasSpell(50977) == false;
    if (firstTime == true)
        player->learnSpell(50977); // Death Gate
    if (player->HasSpell(53428) == false)
        player->learnSpell(53428); // Runeforging
    if (player->GetSkillValue(776) == 0)
        player->SetSkill((uint16)776, 0, 1, 1);
    // The create tables stay keyed (race, class byte) (research 10 section 7.6); the core cast Blood Presence only for a Death Knight's own first time
    if (firstTime == true && HasCreatePlayerData(player->getRace(), player->getClass()) == true)
        player->RemoveAura(48266); // Blood Presence

    LOG_INFO("module.EverQuest", "EverQuestMod player {} (guid {}) became a Death Knight by a class switch{}: Death Gate, Runeforging and skill 776 checked",
        player->GetName(), player->GetGUID().GetCounter(), firstTime == true ? " for the first time" : "");
}

// A Norrath class's own level changed outside the character's level-up (stage 3b-1: the secondary experience pool raised the Secondary's record; the
// core calls this on the player's map thread, or the world thread for a command, after it updated and sent the class set).  The player is told, and the
// class gets what it has at the level it now plays at, as OnPlayerLevelChanged does for the character's level
void EverQuestMod::HandleNorrathClassLevelChangedForPlayer(Player* player, uint8 slot, MWClassId cls, uint8 oldRealLevel)
{
    if (IsEnabled == false || player == nullptr)
        return;

    uint8 realLevel = player->GetClassRealLevel(slot);
    uint8 level = player->GetClassEffectiveLevel(slot);
    if (player->GetSession() != nullptr && realLevel > oldRealLevel)
    {
        std::string className = sMWClassMgr->GetClassName(cls);
        if (level < realLevel)
            ChatHandler(player->GetSession()).PSendSysMessage("Your |cff4CFF00{}|r is now level |cff4CFF00{}|r. It plays at level |cff4CFF00{}|r, your Primary class's, until that is higher.",
                className, uint32(realLevel), uint32(level));
        else
            ChatHandler(player->GetSession()).PSendSysMessage("Your |cff4CFF00{}|r is now level |cff4CFF00{}|r.", className, uint32(realLevel));
    }

    ApplyAutoLearnedClassSkillsAndSpells(player);
    SendDisciplineReusesToPlayer(player);
    HandleTrackingRangeChangeForPlayer(player);
    SendClassInfoAddonMessageToPlayer(player);

    // Research 34 (34-A3 C2, D1853, 13.M5): EverQuest AA level points of a class whose own level moved (the pool, a GM's .mwclass level)
    EverQuestAA->SyncAALevelPoints(player, "class level change");
    // C4 (13.M5): the world clamp and a class's own level move the budget of a held class (D1982)
    EverQuestAA->RefreshAAEffects(player, "class level change");
}

uint8 EverQuestMod::GetEarnedLevelForPlayerEQClass(Player* player, uint8 eqClassID)
{
    uint8 earnedLevel = GetEarnedLevelForPlayer(player);
    if (player == nullptr || player->GetClassSet().loaded == false)
        return earnedLevel;

    // MW-DEV stage 5b (chunk 5b.2): a Norrath Primary plays at the character's own (earned) level
    MWActiveClass const& primary = player->GetPrimaryClass();
    if (primary.IsSet() == true && primary.cls.world == MW_WORLD_NORRATH && primary.cls.id == eqClassID)
        return earnedLevel;

    // The secondary class plays at its own level, never above the Primary's (DESIGN.md 4.4)
    MWActiveClass const& secondary = player->GetSecondaryClass();
    if (secondary.IsSet() == true && secondary.cls.world == MW_WORLD_NORRATH && secondary.cls.id == eqClassID)
        return std::min(player->GetClassRealLevel(MW_CLASS_SLOT_SECONDARY), earnedLevel);

    // The Bonus has no level of its own (D5): it plays at the Primary's whatever record it has (a class that was the Primary once keeps a record of
    // that time, D134), and the class map's base class is the Bonus of a WoW class.  MW-DEV stage 5b: the class map base of a WoW Primary only (the
    // set's Primary slot), never a stand-in byte's
    MWActiveClass const& bonus = player->GetBonusClass();
    if ((bonus.IsSet() == true && bonus.cls.world == MW_WORLD_NORRATH && bonus.cls.id == eqClassID)
        || (primary.IsSet() == true && primary.cls.world == MW_WORLD_AZEROTH && eqClassID == GetClassMapForWOWClassID(uint8(primary.cls.id)).EQClassIDBase))
        return earnedLevel;

    // A class not in the set: what it would play at if it were the secondary class (its record's level, or a pre-rewrite profile's not brought over yet)
    map<uint8, uint8> levelsByClass = GetClassLevelsByClassForPlayer(player);
    auto levelItr = levelsByClass.find(eqClassID);
    if (levelItr != levelsByClass.end())
        return std::min(levelItr->second, earnedLevel);
    return std::min(Player::GetNewClassStartLevel(MWClassId(MW_WORLD_NORRATH, eqClassID)), earnedLevel);
}

bool EverQuestMod::IsClassScrollRequiredLevelMetForPlayer(Player* player, ItemTemplate const* itemTemplate, uint8& levelOut, uint8& eqClassOut)
{
    levelOut = 0;
    eqClassOut = EQ_EQCLASS_NONE;
    if (player == nullptr || itemTemplate == nullptr || itemTemplate->RequiredLevel <= 1)
        return true;

    // Only an item that teaches a spell (the class scrolls: item_template spellid_2 with trigger 6)
    bool teachesSpell = false;
    for (uint8 spellIndex = 0; spellIndex < MAX_ITEM_PROTO_SPELLS; ++spellIndex)
        if (itemTemplate->Spells[spellIndex].SpellId > 0 && itemTemplate->Spells[spellIndex].SpellTrigger == ITEM_SPELLTRIGGER_LEARN_SPELL_ID)
            teachesSpell = true;
    if (teachesSpell == false)
        return true;

    // Limited to EQ classes (a zero mask is every class, so it goes by the character's level as any item does)
    auto itemTemplateItr = ItemTemplatesByEntryID.find(itemTemplate->ItemId);
    if (itemTemplateItr == ItemTemplatesByEntryID.end() || itemTemplateItr->second.AllowedEQClassMask == 0)
        return true;
    uint32 allowedEQClassMask = itemTemplateItr->second.AllowedEQClassMask;

    // MW-DEV stage 8 chunk 8.2: the EverQuest classes of the class set (a Norrath Primary, the Secondary, the Bonus; GetEQClassesForPlayer without the
    // permission clause), the same classes IsItemEQClassAllowedForPlayer asks, never a WoW Primary's class map base.  The best level of them decides; the
    // order only names eqClassOut on a tie
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, false))
    {
        uint8 eqClassID = eqClass.EQClassID;
        if ((allowedEQClassMask & (1u << (eqClassID - 1))) == 0)
            continue;
        uint8 classLevel = GetEarnedLevelForPlayerEQClass(player, eqClassID);
        if (eqClassOut == EQ_EQCLASS_NONE || classLevel > levelOut)
        {
            levelOut = classLevel;
            eqClassOut = eqClassID;
        }
    }

    // None of its classes is the character's: IsItemEQClassAllowedForPlayer refuses it for that
    if (eqClassOut == EQ_EQCLASS_NONE)
        return true;
    return uint32(levelOut) >= itemTemplate->RequiredLevel;
}
