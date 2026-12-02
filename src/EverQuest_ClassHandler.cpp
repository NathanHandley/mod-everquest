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

#include "DatabaseEnv.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "QueryResult.h"
#include "SpellMgr.h"

#include "EverQuest.h"

using namespace std;

// Norrath's class rules for the core's class system (MWClasses.h MWClassWorldHandler; MWDevNotes\DESIGN.md appendix B.2).  An EQ class owns:
// - the spells of its rows in mod_everquest_playerautolearnspells (whatever their race and WoW class filters, which only say who learns them);
// - the spells it learns from a class scroll (ScrollLearnLevelByEQClassIDBySpellID: the scroll items limited to that class, AllowedEQClassMask);
// - its disciplines (mod_everquest_discipline.EQClassID);
// - its class aura spells (the EQ_CLASSAURA_* spell types named for the class: its passive, its aura and the procs and toggles of it);
// and the skill lines of its rows in mod_everquest_playerautolearnskills (all weapon and armor lines today: since stage 3a-2 they belong to the classes
// that grant them, DESIGN.md B.0 ruling 1).  Ruling 2: the converter opens Subtlety (39), Lockpicking (633) and Marksmanship (163) to every class; the EQ
// Rogue also owns 39 and 633 and the EQ Ranger 163, with every spell on those lines (Stealth, Pick Lock and the like follow the EQ class as well as the
// WoW one).
//
// The class switch engine's share (stage 3a-2; the core calls these on the player's map thread, CanSwitch also from a command on the world thread):
// CanSwitch keeps the legacy rules (eligible secondary mask, no change in a game identity form); PrepareClassImport reads a class's (or None's) legacy
// profile for the engine to bring over the first time it is switched to (stage 3a-3; read only, see PrepareLegacyClassImportForPlayer);
// OnClassDeactivated ends what the outgoing class was doing; OnClassActivated owes a new secondary class its start items; OnClassSwitchEnded runs the module's share of a login (RefreshPlayerAfterSecondaryClassChange) or undoes the deactivation of a switch that
// did not commit.  AddClassSwitchKeptAuras names the auras that stay through a switch (AuraStaysOnSecondaryClassSwitch, the Adventurer aura).
//
// Thread safety: Build runs once, on the world thread at startup (OnAfterConfigLoad, not on a reload), from module tables that are themselves loaded
// only at startup and read lock free by every thread today (the autolearn lists, the scroll levels, the disciplines, the class aura spell ids, the
// SkillLineAbility store).  The handler's masks are never written after, so ClassOwnsSpell and ClassOwnsSkill take no lock from any thread.  The switch
// calls touch only the player's own state (its controller cache entry, its class aura state) on the player's thread, and read the database
class EverQuestNorrathClassHandler : public MWClassWorldHandler
{
public:
    char const* GetName() const override { return "mod-everquest: Norrath (autolearn spells and skills, class scrolls, disciplines, class auras)"; }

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

    bool ClassOwnsSkill(uint16 classId, uint32 skillId) const override
    {
        if (classId == 0 || classId > 32)
            return false;
        auto itr = SkillClassMask.find(skillId);
        return itr != SkillClassMask.end() && (itr->second & (1u << (classId - 1))) != 0;
    }

    void OnClassActivated(Player* player, uint8 slot, MWClassId cls, bool firstTime) override
    {
        EverQuest->HandleNorrathClassActivatedForPlayer(player, slot, cls, firstTime);
    }

    void OnClassDeactivated(Player* player, uint8 slot, MWClassId cls) override
    {
        EverQuest->HandleNorrathClassDeactivatedForPlayer(player, slot, cls);
    }

    bool CanSwitch(Player* player, MWClassId from, MWClassId to, std::string& reason) const override
    {
        return EverQuest->CanSwitchNorrathClassForPlayer(player, from, to, reason);
    }

    void OnClassSwitchEnded(Player* player, uint8 outcome) override
    {
        EverQuest->HandleNorrathClassSwitchEndedForPlayer(player, outcome);
    }

    bool PrepareClassImport(Player* player, MWClassId primary, MWClassId cls, MWClassImport& import, std::string& refusal) const override
    {
        return EverQuest->PrepareLegacyClassImportForPlayer(player, primary, cls, import, refusal);
    }

    void AddClassSwitchKeptAuras(std::unordered_set<uint32>& spellIds) const override
    {
        if (EverQuest->IsEnabled == false)
            return;
        for (uint32 spellID : EverQuest->GetAuraSpellIDsKeptOnSecondaryClassSwitch())
            spellIds.insert(spellID);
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
        uint32 classAuraSpellCount = 0;

        for (auto const& classPair : everQuest->PlayerAutoLearnSpellsByClassID)
        {
            for (EverQuestAutoLearnSpell const& autoLearnSpell : classPair.second)
            {
                if (AddSpell(autoLearnSpell.SpellID, classPair.first))
                    ++autoLearnSpellCount;
            }
        }
        for (auto const& spellPair : everQuest->ScrollLearnLevelByEQClassIDBySpellID)
        {
            for (auto const& classLevelPair : spellPair.second)
                if (AddSpell(spellPair.first, classLevelPair.first))
                    ++scrollSpellCount;
        }
        for (auto const& disciplinePair : everQuest->DisciplinesBySpellID)
        {
            for (auto const& classLevelPair : disciplinePair.second.UseLevelsByEQClassID)
                if (AddSpell(disciplinePair.first, classLevelPair.first))
                    ++disciplineCount;
        }
        for (uint32 spellType = 0; spellType < EQ_CLASSAURA_SPELL_TYPE_COUNT; ++spellType)
        {
            EverQuestClassAuraSpellType classAuraSpellType = EverQuestClassAuraSpellType(spellType);
            if (AddSpell(everQuest->GetClassAuraSpellID(classAuraSpellType), everQuest->GetEQClassForClassAuraSpellType(classAuraSpellType)))
                ++classAuraSpellCount;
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

        LOG_INFO("module.EverQuest", "EverQuestMod Norrath class ownership: {} spells owned ({} autolearn rows, {} class scroll grants, {} discipline grants, {} class aura spells), {} skill lines "
            "(lines 39 and 633 for the Rogue, 163 for the Ranger, with their spells)",
            SpellClassMask.size(), autoLearnSpellCount, scrollSpellCount, disciplineCount, classAuraSpellCount, SkillClassMask.size());
    }

private:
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
