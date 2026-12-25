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

// MergedWorlds EverQuest AA (34-A3 C1): the catalog.  The six world tables are probed through information_schema before any SELECT (P-D2, 13.L2:
// a missing table or column would log a 1146 or 1054), loaded whole, checked by the validator of research 34 section 6a.6 (rules 1-5, P-D3: rule 1
// only for classes with trees) and summed into catalogVersion and one treeVersion per class (13.M1).  Built once at startup on the world thread
// and never written after, so every thread reads it without a lock

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "DBCStores.h"
#include "MWClasses.h"
#include "ObjectMgr.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "boost/crc.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <set>
#include <sstream>

static_assert(EQ_AA_HIGHEST_EQCLASS == EQ_EQCLASS_HIGHEST_ID, "the AA class arrays are sized by the EverQuest class ids");

namespace
{
    struct EverQuestAATableColumns
    {
        char const* Table;
        std::vector<char const*> Columns;
    };

    // Every column 34-A3 reads (34A3-PLAN.md section 4, research 34 section 9.1)
    std::vector<EverQuestAATableColumns> const WorldTableColumns =
    {
        { "mod_everquest_aa",           { "id", "tab", "class_mask", "ranks", "min_expansion", "kind", "enabled", "icon", "sort" } },
        { "mod_everquest_aa_rank",      { "aa_id", "rank", "spell_id", "reuse_s", "target", "script" } },
        { "mod_everquest_aa_effect",    { "aa_id", "rank", "slot", "kind", "carrier", "spa", "value", "misc" } },
        { "mod_everquest_aa_text",      { "aa_id", "name", "description" } },
        { "mod_everquest_aa_tree",      { "eqclass", "tree", "name", "tier_points", "tiers", "background" } },
        { "mod_everquest_aa_tree_slot", { "eqclass", "aa_id", "tree", "tier", "column", "prereq_aa", "prereq_ranks" } },
    };

    std::vector<EverQuestAATableColumns> const CharacterTableColumns =
    {
        { "mod_everquest_character_aa",      { "guid", "class_key", "eqclass", "level_seen", "level_points", "aa_points", "aa_xp", "gm_points",
                                               "reset_cost", "reset_time", "reset_count", "catalog_version", "tree_version", "flags" } },
        { "mod_everquest_character_aa_rank", { "guid", "class_key", "aa_id", "rank", "seq", "level_taken", "taken_at" } },
    };

    std::string ToLowerText(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return text;
    }

    std::string BuildTableNameList(std::vector<EverQuestAATableColumns> const& tables)
    {
        std::string list;
        for (EverQuestAATableColumns const& table : tables)
        {
            if (list.empty() == false)
                list += ", ";
            list += "'";
            list += table.Table;
            list += "'";
        }
        return list;
    }

    // The columns each listed table has, from information_schema.COLUMNS (a table with none is absent)
    void ReadPresentColumns(QueryResult result, std::map<std::string, std::set<std::string>>& columnsByTable)
    {
        if (!result)
            return;
        do
        {
            Field* fields = result->Fetch();
            columnsByTable[ToLowerText(fields[0].Get<std::string>())].insert(ToLowerText(fields[1].Get<std::string>()));
        } while (result->NextRow());
    }

    // The columns of the listed tables that are missing, as "table.column" text (empty when every one is there)
    std::string GetMissingColumnsText(std::vector<EverQuestAATableColumns> const& tables, std::map<std::string, std::set<std::string>> const& columnsByTable)
    {
        std::string missing;
        for (EverQuestAATableColumns const& table : tables)
        {
            auto tableIt = columnsByTable.find(table.Table);
            for (char const* column : table.Columns)
            {
                if (tableIt != columnsByTable.end() && tableIt->second.count(column) != 0)
                    continue;
                if (missing.empty() == false)
                    missing += ", ";
                missing += std::string(table.Table) + "." + column;
            }
        }
        return missing;
    }

    // CRC-32 over fields written at a fixed width, little endian, strings length first, so no two row sets can run together (13.M1)
    class EverQuestAAChecksum
    {
    public:
        void AddU8(uint8 value) { Crc.process_byte(value); }
        void AddU16(uint16 value) { AddU8(uint8(value & 0xFF)); AddU8(uint8(value >> 8)); }
        void AddU32(uint32 value) { AddU16(uint16(value & 0xFFFF)); AddU16(uint16(value >> 16)); }
        void AddI32(int32 value) { AddU32(uint32(value)); }
        void AddText(std::string const& text)
        {
            AddU32(uint32(text.size()));
            if (text.empty() == false)
                Crc.process_bytes(text.data(), text.size());
        }
        uint32 GetValue() const { return uint32(Crc.checksum()); }

    private:
        boost::crc_32_type Crc;
    };

    char const* GetAAKindText(uint8 kind)
    {
        switch (kind)
        {
            case EQ_AA_KIND_NONE:           return "none";
            case EQ_AA_KIND_AURA:           return "aura";
            case EQ_AA_KIND_FOCUS:          return "focus";
            case EQ_AA_KIND_SCRIPT:         return "script";
            case EQ_AA_KIND_ACTIVE:         return "active";
            case EQ_AA_KIND_ACTIVE_SCRIPT:  return "active-script";
            case EQ_AA_KIND_ACTIVE_TOGGLE:  return "active-toggle";
            default:                        return "unknown";
        }
    }

    bool IsAAKindActive(uint8 kind)
    {
        return kind == EQ_AA_KIND_ACTIVE || kind == EQ_AA_KIND_ACTIVE_SCRIPT || kind == EQ_AA_KIND_ACTIVE_TOGGLE;
    }

    // Validator lines are capped in the log so a broken catalog cannot flood it; .eqaa check lists the kept lines and the totals
    size_t const MaxLoggedRuleFailures = 20;
    size_t const MaxKeptRuleFailures = 200;
    size_t const MaxShownCheckLines = 60;
}

EverQuestAAMod* EverQuestAAMod::instance()
{
    static EverQuestAAMod instance;
    return &instance;
}

EverQuestAAAbility const* EverQuestAACatalog::GetAbility(uint16 aaID) const
{
    auto it = Abilities.find(aaID);
    return it != Abilities.end() ? &it->second : nullptr;
}

EverQuestAARank const* EverQuestAACatalog::GetRank(uint16 aaID, uint8 rank) const
{
    auto it = Ranks.find(std::make_pair(aaID, rank));
    return it != Ranks.end() ? &it->second : nullptr;
}

EverQuestAATreeSlot const* EverQuestAACatalog::GetSlot(uint8 eqClass, uint16 aaID) const
{
    auto it = Slots.find(std::make_pair(eqClass, aaID));
    return it != Slots.end() ? &it->second : nullptr;
}

EverQuestAATree const* EverQuestAACatalog::GetTree(uint8 eqClass, uint8 tree) const
{
    auto it = Trees.find(std::make_pair(eqClass, tree));
    return it != Trees.end() ? &it->second : nullptr;
}

bool EverQuestAACatalog::IsSlotLive(EverQuestAATreeSlot const& slot) const
{
    EverQuestAAAbility const* ability = GetAbility(slot.AAID);
    return ability != nullptr && ability->Live == true && IsTreeRejected(slot.EQClass, slot.Tree) == false;
}

void EverQuestAAMod::AddRuleFailure(uint8 rule, std::string const& text)
{
    if (rule == 0 || rule > EQ_AA_VALIDATOR_RULE_COUNT)
        return;
    ++Catalog.RuleFailureCounts[rule];
    std::string line = fmt::format("rule {}: {}", uint32(rule), text);
    if (rule == EQ_AA_TREE_SCOPED_RULE)
        LOG_INFO(EQ_AA_LOG_CATEGORY, "EverQuest AA catalog: {}", line);
    else if (Catalog.RuleFailures.size() < MaxLoggedRuleFailures)
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA catalog: {}", line);
    if (Catalog.RuleFailures.size() < MaxKeptRuleFailures)
        Catalog.RuleFailures.push_back(line);
}

// The six world tables: true when all six are there with every column read.  None of them: AA off at INFO (Live, every env before 34-A2).  Some
// of them, or a column missing: a real misconfiguration, logged at ERROR (13.M4)
bool EverQuestAAMod::ProbeWorldTables()
{
    std::map<std::string, std::set<std::string>> columnsByTable;
    ReadPresentColumns(WorldDatabase.Query("SELECT `TABLE_NAME`, `COLUMN_NAME` FROM `information_schema`.`COLUMNS` WHERE `TABLE_SCHEMA` = DATABASE() AND `TABLE_NAME` IN ({})",
        BuildTableNameList(WorldTableColumns)), columnsByTable);

    size_t presentTableCount = 0;
    for (EverQuestAATableColumns const& table : WorldTableColumns)
        if (columnsByTable.count(table.Table) != 0)
            ++presentTableCount;

    if (presentTableCount == 0)
    {
        OffReason = "the AA world tables are absent (no catalog; 34-A2 writes them)";
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA off: world tables absent (no catalog)");
        return false;
    }
    std::string missing = GetMissingColumnsText(WorldTableColumns, columnsByTable);
    if (missing.empty() == false)
    {
        OffReason = "the AA world tables are incomplete: " + missing;
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA is off: {} of the 6 world tables exist, and these columns are missing: {}", presentTableCount, missing);
        return false;
    }
    CatalogTablesPresent = true;
    return true;
}

// Both characters tables with every column read (13.L1, 13.L2).  missingText names what is missing
bool EverQuestAAMod::ProbeCharacterTables(std::string& missingText)
{
    std::map<std::string, std::set<std::string>> columnsByTable;
    ReadPresentColumns(CharacterDatabase.Query("SELECT `TABLE_NAME`, `COLUMN_NAME` FROM `information_schema`.`COLUMNS` WHERE `TABLE_SCHEMA` = DATABASE() AND `TABLE_NAME` IN ({})",
        BuildTableNameList(CharacterTableColumns)), columnsByTable);
    missingText = GetMissingColumnsText(CharacterTableColumns, columnsByTable);
    return missingText.empty() == true;
}

// Both characters tables complete, for .eqaa check's records query: the startup load's answer, else probed once on first use (13.L1)
bool EverQuestAAMod::AreCharacterTablesPresent()
{
    if (CharacterTablesProbe == 0)
    {
        std::string missingText;
        CharacterTablesProbe = ProbeCharacterTables(missingText) == true ? 2 : 1;
    }
    return CharacterTablesProbe == 2;
}

// The delete path's own check (review M2): one table and its guid column, probed once on first use, so each DELETE is appended on its own
// whatever the other table or the load's all-or-nothing check says.  The world thread only (deletes and the startup purge run there)
bool EverQuestAAMod::CanDeleteFromCharacterTable(uint8 tableIndex)
{
    if (tableIndex >= 2)
        return false;
    if (CharacterTableDeleteProbe[tableIndex] == 0)
    {
        char const* tableName = CharacterTableColumns[tableIndex].Table;
        QueryResult result = CharacterDatabase.Query("SELECT 1 FROM `information_schema`.`COLUMNS` WHERE `TABLE_SCHEMA` = DATABASE() AND `TABLE_NAME` = '{}' AND `COLUMN_NAME` = 'guid'",
            tableName);
        CharacterTableDeleteProbe[tableIndex] = result ? 2 : 1;
    }
    return CharacterTableDeleteProbe[tableIndex] == 2;
}

void EverQuestAAMod::LoadCatalogRows()
{
    if (QueryResult result = WorldDatabase.Query("SELECT `id`, `tab`, `class_mask`, `ranks`, `min_expansion`, `kind`, `enabled`, `icon`, `sort` FROM `mod_everquest_aa` ORDER BY `id`"))
    {
        do
        {
            Field* fields = result->Fetch();
            EverQuestAAAbility ability;
            ability.ID = fields[0].Get<uint16>();
            ability.Tab = fields[1].Get<uint8>();
            ability.ClassMask = fields[2].Get<uint32>();
            ability.Ranks = fields[3].Get<uint8>();
            ability.MinExpansion = fields[4].Get<uint8>();
            ability.Kind = fields[5].Get<uint8>();
            ability.Enabled = fields[6].Get<uint8>() != 0;
            ability.Icon = fields[7].Get<std::string>();
            ability.Sort = fields[8].Get<uint16>();
            ability.Live = ability.Enabled == true && (Catalog.EffectiveMaxExpansionID < 0 || int32(ability.MinExpansion) <= Catalog.EffectiveMaxExpansionID);
            Catalog.Abilities[ability.ID] = ability;
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT `aa_id`, `rank`, `spell_id`, `reuse_s`, `target`, `script` FROM `mod_everquest_aa_rank` ORDER BY `aa_id`, `rank`"))
    {
        do
        {
            Field* fields = result->Fetch();
            EverQuestAARank rank;
            rank.AAID = fields[0].Get<uint16>();
            rank.Rank = fields[1].Get<uint8>();
            rank.SpellID = fields[2].Get<uint32>();
            rank.ReuseSeconds = fields[3].Get<uint32>();
            rank.Target = fields[4].Get<uint8>();
            rank.Script = fields[5].Get<uint16>();
            Catalog.Ranks[std::make_pair(rank.AAID, rank.Rank)] = rank;
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT `aa_id`, `rank`, `slot`, `kind`, `carrier`, `spa`, `value`, `misc` FROM `mod_everquest_aa_effect` ORDER BY `aa_id`, `rank`, `slot`"))
    {
        do
        {
            Field* fields = result->Fetch();
            EverQuestAAEffect effect;
            effect.AAID = fields[0].Get<uint16>();
            effect.Rank = fields[1].Get<uint8>();
            effect.Slot = fields[2].Get<uint8>();
            effect.Kind = fields[3].Get<uint8>();
            effect.Carrier = fields[4].Get<uint32>();
            effect.SPA = fields[5].Get<uint16>();
            effect.Value = fields[6].Get<int32>();
            effect.Misc = fields[7].Get<int32>();
            Catalog.Effects[std::make_tuple(effect.AAID, effect.Rank, effect.Slot)] = effect;
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT `aa_id`, `name`, `description` FROM `mod_everquest_aa_text` ORDER BY `aa_id`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint16 aaID = fields[0].Get<uint16>();
            Catalog.TextRows[aaID] = std::make_pair(fields[1].Get<std::string>(), fields[2].Get<std::string>());
            auto abilityIt = Catalog.Abilities.find(aaID);
            if (abilityIt == Catalog.Abilities.end())
            {
                Catalog.Findings.push_back(fmt::format("text row {}: no ability {} in mod_everquest_aa", aaID, aaID));
                continue;
            }
            abilityIt->second.HasText = true;
            abilityIt->second.Name = Catalog.TextRows[aaID].first;
            abilityIt->second.Description = Catalog.TextRows[aaID].second;
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT `eqclass`, `tree`, `name`, `tier_points`, `tiers`, `background` FROM `mod_everquest_aa_tree` ORDER BY `eqclass`, `tree`"))
    {
        do
        {
            Field* fields = result->Fetch();
            EverQuestAATree tree;
            tree.EQClass = fields[0].Get<uint8>();
            tree.Tree = fields[1].Get<uint8>();
            tree.Name = fields[2].Get<std::string>();
            tree.TierPoints = fields[3].Get<uint8>();
            tree.Tiers = fields[4].Get<uint8>();
            tree.Background = fields[5].Get<std::string>();
            Catalog.Trees[std::make_pair(tree.EQClass, tree.Tree)] = tree;
            if (tree.EQClass >= 1 && tree.EQClass <= EQ_AA_HIGHEST_EQCLASS)
                Catalog.ClassHasTreeRows[tree.EQClass] = true;
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT `eqclass`, `aa_id`, `tree`, `tier`, `column`, `prereq_aa`, `prereq_ranks` FROM `mod_everquest_aa_tree_slot` ORDER BY `eqclass`, `aa_id`"))
    {
        do
        {
            Field* fields = result->Fetch();
            EverQuestAATreeSlot slot;
            slot.EQClass = fields[0].Get<uint8>();
            slot.AAID = fields[1].Get<uint16>();
            slot.Tree = fields[2].Get<uint8>();
            slot.Tier = fields[3].Get<uint8>();
            slot.Column = fields[4].Get<uint8>();
            slot.PrereqAAID = fields[5].Get<uint16>();
            slot.PrereqRanks = fields[6].Get<uint8>();
            Catalog.Slots[std::make_pair(slot.EQClass, slot.AAID)] = slot;
        } while (result->NextRow());
    }

    for (auto const& slotPair : Catalog.Slots)
    {
        EverQuestAATreeSlot const& slot = slotPair.second;
        if (slot.EQClass >= 1 && slot.EQClass <= EQ_AA_HIGHEST_EQCLASS)
            Catalog.SlotsByClass[slot.EQClass].push_back(slot);
    }
    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
    {
        std::sort(Catalog.SlotsByClass[eqClass].begin(), Catalog.SlotsByClass[eqClass].end(), [](EverQuestAATreeSlot const& left, EverQuestAATreeSlot const& right)
        {
            return std::make_tuple(left.Tree, left.Tier, left.Column, left.AAID) < std::make_tuple(right.Tree, right.Tier, right.Column, right.AAID);
        });
    }
}

// Research 34 section 6a.6, rules 1-5.  A slot counts only while its ability is live (enabled and its era live): a slot of a later era waits
// for its era (6a.7) and is not drawn.  Rule 1 runs for the classes that have slots only (P-D3)
void EverQuestAAMod::ValidateCatalog()
{
    auto isSlotLive = [this](EverQuestAATreeSlot const& slot) -> bool
    {
        EverQuestAAAbility const* ability = Catalog.GetAbility(slot.AAID);
        return ability != nullptr && ability->Live == true;
    };

    // Rule 1: every live ability whose class mask has a class with trees has its slot there, and no slot names a class outside the mask, an
    // ability that is not in the catalog, or a hidden ability (kind none, D1602).  Review M1 (13.W): an ability of an era that has no tree slot
    // at all, for any class (Planes of Power today, spec 6a.7), is skipped and counted, one INFO finding per era
    std::set<uint8> erasWithSlots;
    for (auto const& slotPair : Catalog.Slots)
        if (EverQuestAAAbility const* ability = Catalog.GetAbility(slotPair.second.AAID))
            erasWithSlots.insert(ability->MinExpansion);
    std::map<uint8, uint32> unslottedCountByEra;
    for (auto const& abilityPair : Catalog.Abilities)
    {
        EverQuestAAAbility const& ability = abilityPair.second;
        if (ability.Live == false || ability.Kind == EQ_AA_KIND_NONE)
            continue;
        if (erasWithSlots.count(ability.MinExpansion) == 0)
        {
            ++unslottedCountByEra[ability.MinExpansion];
            continue;
        }
        for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
            if (Catalog.HasTrees(eqClass) == true && (ability.ClassMask & (1u << eqClass)) != 0 && Catalog.GetSlot(eqClass, ability.ID) == nullptr)
                AddRuleFailure(1, fmt::format("class {} has no slot for enabled ability {}", uint32(eqClass), ability.ID));
    }
    for (auto const& slotPair : Catalog.Slots)
    {
        EverQuestAATreeSlot const& slot = slotPair.second;
        EverQuestAAAbility const* ability = Catalog.GetAbility(slot.AAID);
        // Coordinator's ruling (13.V): a slot of research 36's hand-made band with no ability row waits for 36-X6.  It is not live, so rules
        // 1, 3 and 4 never count it, and a tree whose tier-7 slot it is waits too (rule 5 below).  Any other missing ability row fails rule 1
        if (ability == nullptr && EverQuestAACatalog::IsHandMadeAAID(slot.AAID) == true)
            ++Catalog.WaitingHandMadeSlotCount;
        else if (ability == nullptr)
            AddRuleFailure(1, fmt::format("class {} slot names ability {}, which is not in mod_everquest_aa", uint32(slot.EQClass), slot.AAID));
        else if (slot.EQClass > EQ_AA_HIGHEST_EQCLASS || (ability->ClassMask & (1u << slot.EQClass)) == 0)
            AddRuleFailure(1, fmt::format("class {} slot names ability {}, whose class mask {} lacks that class", uint32(slot.EQClass), slot.AAID, ability->ClassMask));
        else if (ability->Kind == EQ_AA_KIND_NONE)
            AddRuleFailure(1, fmt::format("class {} slot names hidden ability {} (kind none)", uint32(slot.EQClass), slot.AAID));
    }

    for (auto const& eraPair : unslottedCountByEra)
    {
        std::string finding = fmt::format("era {}: {} abilities have no tree slots yet", uint32(eraPair.first), eraPair.second);
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: {}", finding);
        Catalog.Findings.push_back(finding);
    }

    // Rule 2: the tree exists and is one of the three, the tier is 1 to tiers, the column 1 to 4, no two slots in one place; tiers at most 15,
    // tier_points at least 1, a tree at most 40 slots, and a class with slots has all three trees (review L4)
    std::map<std::tuple<uint8, uint8, uint8, uint8>, uint16> slotByPlace;
    std::map<std::pair<uint8, uint8>, uint32> slotCountByTree;
    for (auto const& treePair : Catalog.Trees)
    {
        EverQuestAATree const& tree = treePair.second;
        if (tree.EQClass < 1 || tree.EQClass > EQ_AA_HIGHEST_EQCLASS || tree.Tree < 1 || tree.Tree > EQ_AA_TREES_PER_CLASS)
            AddRuleFailure(2, fmt::format("tree ({}, {}) is outside classes 1-{} or trees 1-{}", uint32(tree.EQClass), uint32(tree.Tree), EQ_AA_HIGHEST_EQCLASS, EQ_AA_TREES_PER_CLASS));
        if (tree.Tiers < 1 || tree.Tiers > EQ_AA_MAX_TIERS)
            AddRuleFailure(2, fmt::format("tree ({}, {}) has {} tiers (1 to {})", uint32(tree.EQClass), uint32(tree.Tree), uint32(tree.Tiers), EQ_AA_MAX_TIERS));
        if (tree.TierPoints < 1)
            AddRuleFailure(2, fmt::format("tree ({}, {}) has tier_points 0 (at least 1)", uint32(tree.EQClass), uint32(tree.Tree)));
    }
    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
    {
        if (Catalog.SlotsByClass[eqClass].empty() == true)
            continue;
        for (uint8 treeNumber = 1; treeNumber <= EQ_AA_TREES_PER_CLASS; ++treeNumber)
            if (Catalog.GetTree(eqClass, treeNumber) == nullptr)
                AddRuleFailure(2, fmt::format("class {} has slots but no tree {} row (every class with slots has trees 1-{})", uint32(eqClass), uint32(treeNumber), EQ_AA_TREES_PER_CLASS));
    }
    for (auto const& slotPair : Catalog.Slots)
    {
        EverQuestAATreeSlot const& slot = slotPair.second;
        EverQuestAATree const* tree = Catalog.GetTree(slot.EQClass, slot.Tree);
        if (tree == nullptr)
        {
            AddRuleFailure(2, fmt::format("class {} ability {} is in tree {}, which has no mod_everquest_aa_tree row", uint32(slot.EQClass), slot.AAID, uint32(slot.Tree)));
            continue;
        }
        if (slot.Tier < 1 || slot.Tier > tree->Tiers)
            AddRuleFailure(2, fmt::format("class {} ability {} is in tier {} (1 to {})", uint32(slot.EQClass), slot.AAID, uint32(slot.Tier), uint32(tree->Tiers)));
        if (slot.Column < 1 || slot.Column > EQ_AA_MAX_COLUMNS)
            AddRuleFailure(2, fmt::format("class {} ability {} is in column {} (1 to {})", uint32(slot.EQClass), slot.AAID, uint32(slot.Column), EQ_AA_MAX_COLUMNS));
        auto place = std::make_tuple(slot.EQClass, slot.Tree, slot.Tier, slot.Column);
        auto placeIt = slotByPlace.find(place);
        if (placeIt != slotByPlace.end())
            AddRuleFailure(2, fmt::format("class {} abilities {} and {} share tree {}, tier {}, column {}", uint32(slot.EQClass), placeIt->second, slot.AAID,
                uint32(slot.Tree), uint32(slot.Tier), uint32(slot.Column)));
        else
            slotByPlace[place] = slot.AAID;
        ++slotCountByTree[std::make_pair(slot.EQClass, slot.Tree)];
    }
    for (auto const& countPair : slotCountByTree)
        if (countPair.second > EQ_AA_MAX_SLOTS_PER_TREE)
            AddRuleFailure(2, fmt::format("tree ({}, {}) has {} slots (at most {})", uint32(countPair.first.first), uint32(countPair.first.second), countPair.second, EQ_AA_MAX_SLOTS_PER_TREE));

    // Rule 4: a live slot's prerequisite is the same class's, in the same tree, a higher tier, enabled, asks 1 to its ranks, and can be drawn by
    // the stock talent frame's arrows (6a.3): straight down its column, or along the prerequisite's tier and then down, with no slot in the way.
    // T727 (13.X): a case rejects only the slot's own tree (its slots are not live, its ranks not usable) and the rest of the catalog loads.  It
    // runs before rules 3 and 5, which skip a rejected tree.  Trees are independent: prerequisites are same-tree and tiers open by points spent
    // in that tree (D1975, D1977)
    for (auto const& slotPair : Catalog.Slots)
    {
        EverQuestAATreeSlot const& slot = slotPair.second;
        if (slot.PrereqAAID == 0 || isSlotLive(slot) == false)
            continue;
        auto failSlot = [this, &slot](std::string const& text)
        {
            AddRuleFailure(EQ_AA_TREE_SCOPED_RULE, text);
            Catalog.RejectedTrees.insert(std::make_pair(slot.EQClass, slot.Tree));
        };
        EverQuestAATreeSlot const* prereq = Catalog.GetSlot(slot.EQClass, slot.PrereqAAID);
        EverQuestAAAbility const* prereqAbility = Catalog.GetAbility(slot.PrereqAAID);
        if (prereq != nullptr && prereqAbility == nullptr && EverQuestAACatalog::IsHandMadeAAID(slot.PrereqAAID) == true)
        {
            failSlot(fmt::format("class {} ability {} needs ability {}, whose prerequisite is waiting for 36-X6 (no ability row yet)", uint32(slot.EQClass), slot.AAID,
                slot.PrereqAAID));
            continue;
        }
        if (prereq == nullptr || prereqAbility == nullptr)
        {
            failSlot(fmt::format("class {} ability {} needs ability {}, which has no slot for that class", uint32(slot.EQClass), slot.AAID, slot.PrereqAAID));
            continue;
        }
        if (prereq->Tree != slot.Tree || prereq->Tier >= slot.Tier)
        {
            failSlot(fmt::format("class {} ability {} needs ability {}, which is not in the same tree at a higher tier", uint32(slot.EQClass), slot.AAID, slot.PrereqAAID));
            continue;
        }
        if (prereqAbility->Live == false)
            failSlot(fmt::format("class {} ability {} needs ability {}, which is not enabled", uint32(slot.EQClass), slot.AAID, slot.PrereqAAID));
        if (slot.PrereqRanks < 1 || slot.PrereqRanks > prereqAbility->Ranks)
            failSlot(fmt::format("class {} ability {} needs {} ranks of ability {}, which has {}", uint32(slot.EQClass), slot.AAID, uint32(slot.PrereqRanks),
                slot.PrereqAAID, uint32(prereqAbility->Ranks)));
        auto isOccupied = [&slotByPlace, &slot](uint8 tier, uint8 column) -> bool
        {
            return slotByPlace.count(std::make_tuple(slot.EQClass, slot.Tree, tier, column)) != 0;
        };
        bool drawable = true;
        if (prereq->Column != slot.Column)
        {
            uint8 lowColumn = std::min(prereq->Column, slot.Column);
            uint8 highColumn = std::max(prereq->Column, slot.Column);
            for (uint8 column = lowColumn + 1; column < highColumn; ++column)
                if (isOccupied(prereq->Tier, column) == true)
                    drawable = false;
            if (isOccupied(prereq->Tier, slot.Column) == true)
                drawable = false;
        }
        for (uint8 tier = prereq->Tier + 1; tier < slot.Tier; ++tier)
            if (isOccupied(tier, slot.Column) == true)
                drawable = false;
        if (drawable == false)
            failSlot(fmt::format("class {} ability {} cannot draw its arrow from ability {} (tier {} column {} to tier {} column {}): a slot is in the way",
                uint32(slot.EQClass), slot.AAID, slot.PrereqAAID, uint32(prereq->Tier), uint32(prereq->Column), uint32(slot.Tier), uint32(slot.Column)));
    }
    for (auto const& rejectedTree : Catalog.RejectedTrees)
    {
        EverQuestAATree const* tree = Catalog.GetTree(rejectedTree.first, rejectedTree.second);
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA tree rejected: class {} ({}) tree {} ({}) fails rule 4 (prerequisites); its slots are not live and its ranks are held, the rest of the catalog loads (.eqaa check lists the cases)",
            uint32(rejectedTree.first), GetEQClassStringFromID(rejectedTree.first), uint32(rejectedTree.second), tree != nullptr ? tree->Name : std::string("no tree row"));
    }

    // Rule 3: every tier that holds a live slot can be reached by the ranks of live abilities in the tiers above it.  Rule 5: every tree has a
    // live tier-7 slot.  A tree rule 4 rejected is skipped (13.X)
    for (auto const& treePair : Catalog.Trees)
    {
        EverQuestAATree const& tree = treePair.second;
        if (tree.EQClass < 1 || tree.EQClass > EQ_AA_HIGHEST_EQCLASS || Catalog.IsTreeRejected(tree.EQClass, tree.Tree) == true)
            continue;
        std::map<uint8, uint32> liveRanksByTier;
        for (EverQuestAATreeSlot const& slot : Catalog.SlotsByClass[tree.EQClass])
            if (slot.Tree == tree.Tree && isSlotLive(slot) == true)
                liveRanksByTier[slot.Tier] += Catalog.GetAbility(slot.AAID)->Ranks;
        for (auto const& tierPair : liveRanksByTier)
        {
            if (tierPair.first == 0)
                continue;  // Rule 2 names it
            uint32 ranksAbove = 0;
            for (auto const& abovePair : liveRanksByTier)
                if (abovePair.first < tierPair.first)
                    ranksAbove += abovePair.second;
            uint32 needed = uint32(tree.TierPoints) * uint32(tierPair.first - 1);
            if (ranksAbove < needed)
                AddRuleFailure(3, fmt::format("tree ({}, {}) tier {} needs {} points, and the tiers above hold {} enabled ranks", uint32(tree.EQClass), uint32(tree.Tree),
                    uint32(tierPair.first), needed, ranksAbove));
        }
        bool capstoneWaits = false;
        for (EverQuestAATreeSlot const& slot : Catalog.SlotsByClass[tree.EQClass])
            if (slot.Tree == tree.Tree && slot.Tier == EQ_AA_CAPSTONE_TIER && Catalog.GetAbility(slot.AAID) == nullptr && EverQuestAACatalog::IsHandMadeAAID(slot.AAID) == true)
                capstoneWaits = true;
        if (liveRanksByTier.count(EQ_AA_CAPSTONE_TIER) == 0 && capstoneWaits == false)
            AddRuleFailure(5, fmt::format("tree ({}, {}) has no enabled tier-{} slot", uint32(tree.EQClass), uint32(tree.Tree), EQ_AA_CAPSTONE_TIER));
    }
}

// P-D4: what .eqaa check reports and the startup line counts.  Never a load condition: a clean list is the go-live gate (34-A9).  Only abilities
// that are sold (live, with a slot for a class with trees) are looked at
void EverQuestAAMod::BuildCatalogFindings()
{
    for (auto const& abilityPair : Catalog.Abilities)
    {
        EverQuestAAAbility const& ability = abilityPair.second;
        bool sold = false;
        for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS && sold == false; ++eqClass)
            if (Catalog.HasTrees(eqClass) == true)
                if (EverQuestAATreeSlot const* slot = Catalog.GetSlot(eqClass, ability.ID))
                    sold = Catalog.IsTreeRejected(eqClass, slot->Tree) == false;
        if (ability.Live == false || sold == false)
            continue;

        std::string label = fmt::format("ability {} ({})", ability.ID, ability.HasText == true ? ability.Name : std::string("no text row"));
        if (ability.HasText == false)
            Catalog.Findings.push_back(label + ": no mod_everquest_aa_text row");
        if (ability.Ranks == 0)
            Catalog.Findings.push_back(label + ": 0 ranks");
        switch (ability.Kind)
        {
            case EQ_AA_KIND_FOCUS:
            {
                // 34-A4: each rank needs at least one translated block (BuildCatalogFocuses lists any block it left out)
                for (uint8 rank = 1; rank <= ability.Ranks; ++rank)
                    if (Catalog.FocusesByAAIDAndRank.count(std::make_pair(ability.ID, rank)) == 0)
                        Catalog.Findings.push_back(label + fmt::format(": kind focus, rank {} has no focus block that works (34-A4)", uint32(rank)));
                break;
            }
            case EQ_AA_KIND_SCRIPT:
            case EQ_AA_KIND_ACTIVE_SCRIPT:
                if (ability.NotYetAvailable == true)
                    Catalog.Findings.push_back(label + fmt::format(": kind {}, its handler is not built yet (34-A5)", GetAAKindText(ability.Kind)));
                break;
            case EQ_AA_KIND_AURA:
            case EQ_AA_KIND_ACTIVE:
            case EQ_AA_KIND_ACTIVE_TOGGLE:  // Its spell must be an aura: ResolveHandBuiltSpells (36-X6)
                break;
            default:
                Catalog.Findings.push_back(label + fmt::format(": kind {} is not a known kind", uint32(ability.Kind)));
                break;
        }
        if (IsAAKindActive(ability.Kind) == true)
        {
            for (uint8 rank = 1; rank <= ability.Ranks; ++rank)
            {
                EverQuestAARank const* rankRow = Catalog.GetRank(ability.ID, rank);
                if (rankRow == nullptr || rankRow->SpellID == 0)
                    Catalog.Findings.push_back(label + fmt::format(" rank {}: active with no spell", uint32(rank)));
            }
        }
        if (ability.Kind == EQ_AA_KIND_AURA)
        {
            bool hasAuraEffect = false;
            for (auto const& effectPair : Catalog.Effects)
            {
                EverQuestAAEffect const& effect = effectPair.second;
                if (effect.AAID != ability.ID || effect.Kind != EQ_AA_EFFECT_KIND_AURA)
                    continue;
                hasAuraEffect = true;
                if (effect.Carrier == 0)
                    Catalog.Findings.push_back(label + fmt::format(" rank {} slot {}: aura effect with no carrier", uint32(effect.Rank), uint32(effect.Slot)));
            }
            if (hasAuraEffect == false)
                Catalog.Findings.push_back(label + ": kind aura with no aura effect row");
        }
    }
    for (auto const& rankPair : Catalog.Ranks)
    {
        EverQuestAAAbility const* ability = Catalog.GetAbility(rankPair.first.first);
        if (ability == nullptr || rankPair.first.second < 1 || rankPair.first.second > ability->Ranks)
            Catalog.Findings.push_back(fmt::format("rank row ({}, {}): no such ability rank", rankPair.first.first, uint32(rankPair.first.second)));
    }
    for (auto const& effectPair : Catalog.Effects)
    {
        EverQuestAAAbility const* ability = Catalog.GetAbility(std::get<0>(effectPair.first));
        if (ability == nullptr || std::get<1>(effectPair.first) < 1 || std::get<1>(effectPair.first) > ability->Ranks)
            Catalog.Findings.push_back(fmt::format("effect row ({}, {}, {}): no such ability rank", std::get<0>(effectPair.first), uint32(std::get<1>(effectPair.first)),
                uint32(std::get<2>(effectPair.first))));
    }
}

// 13.M1.  catalogVersion: every row of the six tables in key order, then the era in force (a value, name, icon or era change moves it).
// treeVersion: each class's tree rows (eqclass, tree, tier_points, tiers) and slot rows (eqclass, aa_id, tree, tier, column, prereq_aa,
// prereq_ranks) only, so a name, a background, an ability's values or its enabled flag never cause a free reset (D1983)
void EverQuestAAMod::ComputeChecksums()
{
    EverQuestAAChecksum catalogChecksum;
    catalogChecksum.AddU32(uint32(Catalog.Abilities.size()));
    for (auto const& abilityPair : Catalog.Abilities)
    {
        EverQuestAAAbility const& ability = abilityPair.second;
        catalogChecksum.AddU16(ability.ID);
        catalogChecksum.AddU8(ability.Tab);
        catalogChecksum.AddU32(ability.ClassMask);
        catalogChecksum.AddU8(ability.Ranks);
        catalogChecksum.AddU8(ability.MinExpansion);
        catalogChecksum.AddU8(ability.Kind);
        catalogChecksum.AddU8(ability.Enabled == true ? 1 : 0);
        catalogChecksum.AddText(ability.Icon);
        catalogChecksum.AddU16(ability.Sort);
    }
    catalogChecksum.AddU32(uint32(Catalog.Ranks.size()));
    for (auto const& rankPair : Catalog.Ranks)
    {
        EverQuestAARank const& rank = rankPair.second;
        catalogChecksum.AddU16(rank.AAID);
        catalogChecksum.AddU8(rank.Rank);
        catalogChecksum.AddU32(rank.SpellID);
        catalogChecksum.AddU32(rank.ReuseSeconds);
        catalogChecksum.AddU8(rank.Target);
        catalogChecksum.AddU16(rank.Script);
    }
    catalogChecksum.AddU32(uint32(Catalog.Effects.size()));
    for (auto const& effectPair : Catalog.Effects)
    {
        EverQuestAAEffect const& effect = effectPair.second;
        catalogChecksum.AddU16(effect.AAID);
        catalogChecksum.AddU8(effect.Rank);
        catalogChecksum.AddU8(effect.Slot);
        catalogChecksum.AddU8(effect.Kind);
        catalogChecksum.AddU32(effect.Carrier);
        catalogChecksum.AddU16(effect.SPA);
        catalogChecksum.AddI32(effect.Value);
        catalogChecksum.AddI32(effect.Misc);
    }
    catalogChecksum.AddU32(uint32(Catalog.TextRows.size()));
    for (auto const& textPair : Catalog.TextRows)
    {
        catalogChecksum.AddU16(textPair.first);
        catalogChecksum.AddText(textPair.second.first);
        catalogChecksum.AddText(textPair.second.second);
    }
    catalogChecksum.AddU32(uint32(Catalog.Trees.size()));
    for (auto const& treePair : Catalog.Trees)
    {
        EverQuestAATree const& tree = treePair.second;
        catalogChecksum.AddU8(tree.EQClass);
        catalogChecksum.AddU8(tree.Tree);
        catalogChecksum.AddText(tree.Name);
        catalogChecksum.AddU8(tree.TierPoints);
        catalogChecksum.AddU8(tree.Tiers);
        catalogChecksum.AddText(tree.Background);
    }
    catalogChecksum.AddU32(uint32(Catalog.Slots.size()));
    for (auto const& slotPair : Catalog.Slots)
    {
        EverQuestAATreeSlot const& slot = slotPair.second;
        catalogChecksum.AddU8(slot.EQClass);
        catalogChecksum.AddU16(slot.AAID);
        catalogChecksum.AddU8(slot.Tree);
        catalogChecksum.AddU8(slot.Tier);
        catalogChecksum.AddU8(slot.Column);
        catalogChecksum.AddU16(slot.PrereqAAID);
        catalogChecksum.AddU8(slot.PrereqRanks);
    }
    catalogChecksum.AddI32(Catalog.EffectiveMaxExpansionID);
    // T1554: the client is told the prerequisites as they are asked for, so a client that kept the catalog over a restart has to fetch it again.  The trees'
    // own checksums below never change with the list: that would reset the classes
    for (uint16 aaID : Catalog.NotForSaleAAIDs)
        catalogChecksum.AddU16(aaID);
    Catalog.CatalogVersion = catalogChecksum.GetValue();

    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
    {
        EverQuestAAChecksum treeChecksum;
        for (auto const& treePair : Catalog.Trees)
        {
            EverQuestAATree const& tree = treePair.second;
            if (tree.EQClass != eqClass)
                continue;
            treeChecksum.AddU8(tree.EQClass);
            treeChecksum.AddU8(tree.Tree);
            treeChecksum.AddU8(tree.TierPoints);
            treeChecksum.AddU8(tree.Tiers);
        }
        treeChecksum.AddU8(0xFF);  // Between the tree rows and the slot rows
        for (auto const& slotPair : Catalog.Slots)
        {
            EverQuestAATreeSlot const& slot = slotPair.second;
            if (slot.EQClass != eqClass)
                continue;
            treeChecksum.AddU8(slot.EQClass);
            treeChecksum.AddU16(slot.AAID);
            treeChecksum.AddU8(slot.Tree);
            treeChecksum.AddU8(slot.Tier);
            treeChecksum.AddU8(slot.Column);
            treeChecksum.AddU16(slot.PrereqAAID);
            treeChecksum.AddU8(slot.PrereqRanks);
        }
        Catalog.TreeVersionByClass[eqClass] = treeChecksum.GetValue();
    }
}

// T1554: ability numbers from EverQuest.AA.NotForSale, split by spaces or commas.  Anything else in it is one error line and changes nothing
void EverQuestAAMod::LoadNotForSaleList()
{
    std::string list = EverQuest->ConfigAANotForSale;
    std::replace(list.begin(), list.end(), ',', ' ');
    std::string names;
    std::string wrongEntries;
    std::istringstream stream(list);
    for (std::string entry; stream >> entry;)
    {
        bool isNumber = entry.size() <= 5 && std::all_of(entry.begin(), entry.end(), [](char c) { return c >= '0' && c <= '9'; });
        uint32 number = isNumber == true ? uint32(atoi(entry.c_str())) : 0;
        EverQuestAAAbility const* ability = number != 0 && number <= std::numeric_limits<uint16>::max() ? Catalog.GetAbility(uint16(number)) : nullptr;
        if (ability == nullptr)
        {
            wrongEntries += (wrongEntries.empty() == true ? "" : ", ") + entry;
            continue;
        }
        if (Catalog.NotForSaleAAIDs.insert(ability->ID).second == true)
            names += fmt::format("{}{} ({})", names.empty() == true ? "" : ", ", ability->Name, ability->ID);
    }
    if (wrongEntries.empty() == false)
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: EverQuest.AA.NotForSale names what is no ability: {} (left out)", wrongEntries);
    if (names.empty() == false)
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA not for sale (EverQuest.AA.NotForSale): {}", names);
}

void EverQuestAAMod::LoadCatalog(bool enableAtStartup, int32 configMaxExpansionID, int32 mapMaxExpansionID)
{
    Catalog = EverQuestAACatalog();
    Active = false;
    CatalogTablesPresent = false;
    EnabledAtStartup = enableAtStartup;
    OffReason.clear();

    // -2 follows EverQuest.Map.MaxExpansionID, -1 (or any value below 0 after that) is every era (D1600)
    int32 effectiveMaxExpansionID = configMaxExpansionID == EQ_AA_EXPANSION_FOLLOW_MAP ? mapMaxExpansionID : configMaxExpansionID;
    Catalog.EffectiveMaxExpansionID = effectiveMaxExpansionID < 0 ? -1 : effectiveMaxExpansionID;

    if (enableAtStartup == false)
    {
        OffReason = "EverQuest.AA.Enable was 0 at startup";
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA off: EverQuest.AA.Enable is 0");
        return;
    }
    if (ProbeWorldTables() == false)
        return;

    uint32 oldMSTime = getMSTime();
    LoadCatalogRows();
    // Review L5: tables with no slot are no catalog: AA off at INFO, so no login reads (13.W)
    if (Catalog.Slots.empty() == true)
    {
        OffReason = "the catalog is empty (no tree slots)";
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA off: catalog empty (no tree slots)");
        return;
    }
    MarkUnhandledAbilities();   // 34-A5 (D1629): before the validator, which sees what is sold
    ValidateCatalog();
    // 34-A4: the focus blocks of the live focus abilities (the spell groups first; their table is optional)
    LoadSpellGroups();
    LoadSpellCastTimes();   // D28
    LoadFleshItems();   // T1555
    BuildCatalogFocuses();
    if (Catalog.WaitingHandMadeSlotCount != 0)
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: {} tree slots wait for research 36's hand-made abilities (36-X6)", Catalog.WaitingHandMadeSlotCount);
    BuildCatalogFindings();
    LoadNotForSaleList();
    ComputeChecksums();

    // Rule 4 rejects only its trees (13.X); every other rule rejects the catalog (13.M4)
    uint32 failureCount = 0;
    for (uint8 rule = 1; rule <= EQ_AA_VALIDATOR_RULE_COUNT; ++rule)
        if (rule != EQ_AA_TREE_SCOPED_RULE)
            failureCount += Catalog.RuleFailureCounts[rule];
    if (failureCount != 0)
    {
        std::string ruleText;
        for (uint8 rule = 1; rule <= EQ_AA_VALIDATOR_RULE_COUNT; ++rule)
            if (rule != EQ_AA_TREE_SCOPED_RULE && Catalog.RuleFailureCounts[rule] != 0)
                ruleText += fmt::format("{}rule {} x{}", ruleText.empty() == true ? "" : ", ", uint32(rule), Catalog.RuleFailureCounts[rule]);
        OffReason = "the catalog does not pass the validator (" + ruleText + ")";
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA is off server-wide: the catalog does not pass the validator ({}; .eqaa check lists them)", ruleText);
        return;
    }

    std::string missingCharacterColumns;
    if (ProbeCharacterTables(missingCharacterColumns) == false)
    {
        CharacterTablesProbe = 1;
        OffReason = "the AA characters tables are incomplete: " + missingCharacterColumns;
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA is off: the characters database lacks {} (mod-everquest's db-characters updates)", missingCharacterColumns);
        return;
    }
    CharacterTablesProbe = 2;

    uint32 classCount = 0;
    std::string treeVersionText;
    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
    {
        if (Catalog.HasTrees(eqClass) == false)
            continue;
        ++classCount;
        treeVersionText += fmt::format("{}{}={:08X}", treeVersionText.empty() == true ? "" : " ", uint32(eqClass), Catalog.TreeVersionByClass[eqClass]);
    }
    uint32 liveCount = 0;
    for (auto const& abilityPair : Catalog.Abilities)
        if (abilityPair.second.Live == true)
            ++liveCount;

    Active = true;
    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA on: {} classes, {} trees ({} rejected by rule 4), {} slots, {} abilities ({} live, era {}), {} ranks, {} effects, {} focus blocks ({} left out; spell groups {}; capped buff cast times {}); script abilities {} handled, {} not yet available ({} withheld); catalogVersion {:08X}; treeVersion {}; {} findings (.eqaa check); {} ms",
        classCount, Catalog.Trees.size(), Catalog.RejectedTrees.size(), Catalog.Slots.size(), Catalog.Abilities.size(), liveCount,
        Catalog.EffectiveMaxExpansionID < 0 ? std::string("all") : std::to_string(Catalog.EffectiveMaxExpansionID), Catalog.Ranks.size(), Catalog.Effects.size(),
        Catalog.FocusBlockCount, Catalog.FocusBlockSkipCount, Catalog.SpellGroupTablePresent == true ? std::to_string(Catalog.SpellGroupMembers.size()) : std::string("absent"),
        Catalog.SpellCastTimeTablePresent == true ? std::to_string(Catalog.UncappedCastTimeBySpellID.size()) : std::string("absent"),
        Catalog.ScriptHandledCount, Catalog.ScriptUnhandledCount, Catalog.ScriptWithheldCount, Catalog.CatalogVersion, treeVersionText, Catalog.Findings.size(), GetMSTimeDiffToNow(oldMSTime));
}

// OnStartup: the spell store, trainers and items are loaded now.  A sold active rank's spell or an aura effect's carrier that is not in it is a
// finding (P-D4).  The class spell gate is asked only by .eqaa check, at run time (13.H3)
void EverQuestAAMod::ResolveCatalogSpells()
{
    Catalog.SpellFindings.clear();
    Catalog.CarrierSpellIDs.clear();
    Catalog.ActiveSpellReuseSeconds.clear();
    Catalog.SkippedActiveSpellIDs.clear();
    ResolveHandBuiltSpells();   // 36-X6
    if (Active == false)
        return;
    ResolveFleshQuestItems();   // T1555
    ResolveRepairedButtons();   // T1627
    std::map<uint32, std::pair<uint16, uint8>> activeSpells;    // A live active rank's spell -> its first (aa_id, rank), for the teacher scan
    for (auto const& rankPair : Catalog.Ranks)
    {
        EverQuestAARank const& rank = rankPair.second;
        EverQuestAAAbility const* ability = Catalog.GetAbility(rank.AAID);
        if (ability == nullptr || ability->Live == false || IsAAKindActive(ability->Kind) == false || rank.SpellID == 0)
            continue;
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(rank.SpellID);
        if (spellInfo == nullptr)
            Catalog.SpellFindings.push_back(fmt::format("ability {} rank {}: spell {} is not in the spell store", rank.AAID, uint32(rank.Rank), rank.SpellID));
        else if (spellInfo->HasEffect(SPELL_EFFECT_LEARN_SPELL) == true)
        {
            // C4 review L3: a temporary learn of it would learn its children untracked and not the spell itself, so it is never granted
            if (Catalog.SkippedActiveSpellIDs.insert(rank.SpellID).second == true)
                Catalog.SpellFindings.push_back(fmt::format("ability {} rank {}: spell {} has a learn-spell effect (the module never grants it)", rank.AAID, uint32(rank.Rank), rank.SpellID));
        }
        else
        {
            // C4 (D1631): the reuse a granted spell gets on cast (13.L10)
            uint32& reuseSeconds = Catalog.ActiveSpellReuseSeconds[rank.SpellID];
            reuseSeconds = std::max(reuseSeconds, rank.ReuseSeconds);
            activeSpells.emplace(rank.SpellID, std::make_pair(rank.AAID, rank.Rank));
        }
    }
    std::set<uint32> carriers;
    for (auto const& effectPair : Catalog.Effects)
    {
        EverQuestAAEffect const& effect = effectPair.second;
        EverQuestAAAbility const* ability = Catalog.GetAbility(effect.AAID);
        if (ability != nullptr && ability->Live == true && effect.Kind == EQ_AA_EFFECT_KIND_AURA && effect.Carrier != 0)
            carriers.insert(effect.Carrier);
    }
    for (uint32 carrier : carriers)
    {
        SpellInfo const* carrierInfo = sSpellMgr->GetSpellInfo(carrier);
        if (carrierInfo == nullptr)
            Catalog.SpellFindings.push_back(fmt::format("carrier spell {} is not in the spell store", carrier));
        else if (carrierInfo->IsPassive() == false)
            Catalog.SpellFindings.push_back(fmt::format("carrier spell {} is not passive (the module never puts it on)", carrier));    // C4 review L1
        else
            Catalog.CarrierSpellIDs.insert(carrier);    // C4 (D1627): the carriers the module puts on and takes off
    }
    FindTaughtActiveSpells(activeSpells);
    if (Catalog.SpellFindings.empty() == false)
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: {} spell findings (.eqaa check)", Catalog.SpellFindings.size());
}

// C4 review M1 (13.H3): an active rank's spell must not be taught anywhere else.  A real learn of a spell held as a temporary is refused by the
// core, then a reset or class switch takes the temporary back.  Each teacher is a finding naming the spell and the teacher (the tree still
// loads).  Startup only, from the stores already in memory: trainers, items (learn trigger), learn-spell effects, autolearn skill lines
void EverQuestAAMod::FindTaughtActiveSpells(std::map<uint32, std::pair<uint16, uint8>> const& activeSpells)
{
    if (activeSpells.empty() == true)
        return;
    std::map<uint32, std::map<std::string, std::pair<std::string, uint32>>> teachers;   // spell -> teacher kind -> (first teacher, count)
    auto addTeacher = [&](uint32 spellID, char const* kind, std::string teacher)
    {
        if (activeSpells.count(spellID) == 0)
            return;
        auto& entry = teachers[spellID][kind];
        if (entry.second++ == 0)
            entry.first = std::move(teacher);
    };
    for (auto const& trainerPair : sObjectMgr->GetTrainers())
    {
        for (Trainer::Spell const& trainerSpell : trainerPair.second.GetSpells())
        {
            addTeacher(trainerSpell.SpellId, "trainer", fmt::format("trainer {}", trainerPair.first));
            if (SpellInfo const* trainerSpellInfo = sSpellMgr->GetSpellInfo(trainerSpell.SpellId))
                for (SpellEffectInfo const& effect : trainerSpellInfo->GetEffects())
                    if (effect.Effect == SPELL_EFFECT_LEARN_SPELL)
                        addTeacher(effect.TriggerSpell, "trainer", fmt::format("trainer {} (spell {})", trainerPair.first, trainerSpell.SpellId));
        }
    }
    for (auto const& itemPair : *sObjectMgr->GetItemTemplateStore())
        for (uint8 index = 0; index < MAX_ITEM_PROTO_SPELLS; ++index)
            if (itemPair.second.Spells[index].SpellTrigger == ITEM_SPELLTRIGGER_LEARN_SPELL_ID && itemPair.second.Spells[index].SpellId > 0)
                addTeacher(uint32(itemPair.second.Spells[index].SpellId), "item", fmt::format("item {}", itemPair.first));
    for (uint32 spellID = 1; spellID < sSpellMgr->GetSpellInfoStoreSize(); ++spellID)
        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID))
            for (SpellEffectInfo const& effect : spellInfo->GetEffects())
                if (effect.Effect == SPELL_EFFECT_LEARN_SPELL)
                    addTeacher(effect.TriggerSpell, "learn-spell effect", fmt::format("spell {}", spellID));
    for (uint32 entryID = 0; entryID < sSkillLineAbilityStore.GetNumRows(); ++entryID)
        if (SkillLineAbilityEntry const* ability = sSkillLineAbilityStore.LookupEntry(entryID))
            if (ability->AcquireMethod == SKILL_LINE_ABILITY_LEARNED_ON_SKILL_VALUE || ability->AcquireMethod == SKILL_LINE_ABILITY_LEARNED_ON_SKILL_LEARN)
                addTeacher(ability->Spell, "autolearn skill line", fmt::format("skill line {}", ability->SkillLine));
    for (auto const& spellPair : teachers)
    {
        std::pair<uint16, uint8> const& owner = activeSpells.at(spellPair.first);
        for (auto const& kindPair : spellPair.second)
            Catalog.SpellFindings.push_back(fmt::format("ability {} rank {}: spell {} is also taught by a {}: {}{} (a real learn of it is refused while the AA holds it)",
                owner.first, uint32(owner.second), spellPair.first, kindPair.first, kindPair.second.first,
                kindPair.second.second > 1 ? fmt::format(" and {} more", kindPair.second.second - 1) : std::string()));
    }
}

// GM .eqaa check (spec 10.4): the latched state, the counts, the validator's rules, the findings, and every record whose ranks exceed its points
// (9.1).  Every line also goes to the log at INFO, so a long list can be read whole there.  The world thread
void EverQuestAAMod::BuildCheckLines(std::vector<std::string>& lines)
{
    bool fileEnable = EverQuest->ConfigAAEnable;
    lines.push_back(fmt::format("EverQuest AA: {} (latched at startup; EverQuest.AA.Enable was {} at startup and is {} in the file now; a change applies at the next restart)",
        Active == true ? std::string("on") : "off: " + OffReason, EnabledAtStartup == true ? 1 : 0, fileEnable == true ? 1 : 0));
    if (CatalogTablesPresent == false)
        return;

    lines.push_back(fmt::format("catalog: {} trees, {} slots, {} abilities, {} ranks, {} effects; era {}; catalogVersion {:08X}",
        Catalog.Trees.size(), Catalog.Slots.size(), Catalog.Abilities.size(), Catalog.Ranks.size(), Catalog.Effects.size(),
        Catalog.EffectiveMaxExpansionID < 0 ? std::string("all") : std::to_string(Catalog.EffectiveMaxExpansionID), Catalog.CatalogVersion));
    lines.push_back(fmt::format("focus (34-A4): {} blocks in {} ranks, {} left out; spell groups {}; capped buff cast times {}; rule {}", Catalog.FocusBlockCount,
        Catalog.FocusesByAAIDAndRank.size(), Catalog.FocusBlockSkipCount, Catalog.SpellGroupTablePresent == true ? std::to_string(Catalog.SpellGroupMembers.size()) : std::string("absent"),
        Catalog.SpellCastTimeTablePresent == true ? std::to_string(Catalog.UncappedCastTimeBySpellID.size()) : std::string("absent"),
        EQ_AA_FOCUS_ADDS_TO_ITEM_FOCUS != 0 ? "sum (item + AA)" : "best-of (item or AA)"));
    lines.push_back(fmt::format("scripts (34-A5): {} handled, {} not yet available, {} withheld (EverQuest.AA.SellUnhandledScripts {})", Catalog.ScriptHandledCount,
        Catalog.ScriptUnhandledCount, Catalog.ScriptWithheldCount, EverQuest->ConfigAASellUnhandledScripts == true ? 1 : 0));
    for (auto const& abilityPair : Catalog.Abilities)
        if (abilityPair.second.NotYetAvailable == true && abilityPair.second.Enabled == true && abilityPair.second.Live == false &&
            (Catalog.EffectiveMaxExpansionID < 0 || int32(abilityPair.second.MinExpansion) <= Catalog.EffectiveMaxExpansionID))
            lines.push_back(fmt::format("  ability {} ({}): not yet available, withheld: not sold, held ranks kept and doing nothing", abilityPair.first,
                abilityPair.second.HasText == true ? abilityPair.second.Name : std::string("no text row")));
    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
    {
        if (Catalog.HasTrees(eqClass) == false)
            continue;
        uint32 soldRanks = 0;
        for (EverQuestAATreeSlot const& slot : Catalog.SlotsByClass[eqClass])
            if (Catalog.IsSlotLive(slot) == true)
                soldRanks += Catalog.GetAbility(slot.AAID)->Ranks;
        lines.push_back(fmt::format("class {} ({}): {} slots, {} enabled ranks, treeVersion {:08X}", uint32(eqClass), GetEQClassStringFromID(eqClass),
            Catalog.SlotsByClass[eqClass].size(), soldRanks, Catalog.TreeVersionByClass[eqClass]));
    }
    std::string noTreeClasses;
    for (uint8 eqClass = 1; eqClass <= EQ_AA_HIGHEST_EQCLASS; ++eqClass)
        if (Catalog.HasTrees(eqClass) == false)
            noTreeClasses += fmt::format("{}{}", noTreeClasses.empty() == true ? "" : ", ", uint32(eqClass));
    if (noTreeClasses.empty() == false)
        lines.push_back("classes with no trees (no AA, P-D3): " + noTreeClasses);
    if (Catalog.WaitingHandMadeSlotCount != 0)
        lines.push_back(fmt::format("{} tree slots wait for research 36's hand-made abilities (36-X6)", Catalog.WaitingHandMadeSlotCount));

    uint32 failureCount = 0;
    for (uint8 rule = 1; rule <= EQ_AA_VALIDATOR_RULE_COUNT; ++rule)
        failureCount += Catalog.RuleFailureCounts[rule];
    std::string ruleText;
    for (uint8 rule = 1; rule <= EQ_AA_VALIDATOR_RULE_COUNT; ++rule)
        ruleText += fmt::format("{}rule {}: {}", rule == 1 ? "" : ", ", uint32(rule), Catalog.RuleFailureCounts[rule] == 0 ? std::string("clean") : std::to_string(Catalog.RuleFailureCounts[rule]) + " cases");
    lines.push_back("validator (research 34 6a.6): " + ruleText);
    // T727 (13.X): a rule-4 case rejects only its tree, whose ranks are held and not in effect
    for (auto const& rejectedTree : Catalog.RejectedTrees)
    {
        EverQuestAATree const* tree = Catalog.GetTree(rejectedTree.first, rejectedTree.second);
        lines.push_back(fmt::format("tree rejected by rule 4: class {} ({}) tree {} ({}): its slots are not live, its ranks held; the rest of the catalog loads",
            uint32(rejectedTree.first), GetEQClassStringFromID(rejectedTree.first), uint32(rejectedTree.second), tree != nullptr ? tree->Name : std::string("no tree row")));
    }
    for (std::string const& failure : Catalog.RuleFailures)
        lines.push_back("  " + failure);
    if (failureCount > Catalog.RuleFailures.size())
        lines.push_back(fmt::format("  ... and {} more cases", failureCount - uint32(Catalog.RuleFailures.size())));

    // The class spell gate is built by now (13.H3): a sold active spell it owns could be adopted or dropped by the gate
    std::vector<std::string> gateFindings;
    for (auto const& rankPair : Catalog.Ranks)
    {
        EverQuestAARank const& rank = rankPair.second;
        EverQuestAAAbility const* ability = Catalog.GetAbility(rank.AAID);
        if (ability == nullptr || ability->Live == false || IsAAKindActive(ability->Kind) == false || rank.SpellID == 0)
            continue;
        if (sMWClassMgr->IsGatedSpell(rank.SpellID) == true)
            gateFindings.push_back(fmt::format("ability {} rank {}: spell {} is a gated class spell (the module would not grant it)", rank.AAID, uint32(rank.Rank), rank.SpellID));
    }

    size_t findingCount = Catalog.Findings.size() + Catalog.SpellFindings.size() + gateFindings.size();
    lines.push_back(fmt::format("findings (P-D4; they never change what can be bought): {}", findingCount));
    size_t shown = 0;
    for (std::vector<std::string> const* list : { &Catalog.Findings, &Catalog.SpellFindings, &gateFindings })
    {
        for (std::string const& finding : *list)
        {
            if (shown < MaxShownCheckLines)
                lines.push_back("  " + finding);
            else
                LOG_INFO(EQ_AA_LOG_CATEGORY, ".eqaa check:   {}", finding);
            ++shown;
        }
    }
    if (shown > MaxShownCheckLines)
        lines.push_back(fmt::format("  ... and {} more in the server log ({})", shown - MaxShownCheckLines, EQ_AA_LOG_CATEGORY));

    if (AreCharacterTablesPresent() == false)
        return;
    QueryResult overResult = CharacterDatabase.Query("SELECT a.`guid`, a.`class_key`, CAST(a.`level_points` AS SIGNED) + CAST(a.`aa_points` AS SIGNED) + a.`gm_points` AS `points`, "
        "COUNT(r.`aa_id`) AS `ranks` FROM `mod_everquest_character_aa` a LEFT JOIN `mod_everquest_character_aa_rank` r ON r.`guid` = a.`guid` AND r.`class_key` = a.`class_key` "
        "GROUP BY a.`guid`, a.`class_key`, a.`level_points`, a.`aa_points`, a.`gm_points` HAVING `ranks` > `points` ORDER BY a.`guid`, a.`class_key` LIMIT 20");
    if (!overResult)
    {
        lines.push_back("records: every record's ranks are within its points");
        return;
    }
    lines.push_back("records whose ranks exceed their points (buying waits until they are back within; first 20):");
    do
    {
        Field* fields = overResult->Fetch();
        lines.push_back(fmt::format("  guid {} class_key {}: {} points, {} ranks", fields[0].Get<uint32>(), fields[1].Get<uint32>(), fields[2].Get<int64>(), fields[3].Get<int64>()));
    } while (overResult->NextRow());
}
