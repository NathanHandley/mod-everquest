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

// MergedWorlds EverQuest AA 145, Dire Charm (T1555).  The button has no target of its own: the server takes the selected creature and casts EverQuest's
// endless charm of the class on it (Dominating Gaze for the Enchanter, Servant of Nature for the Druid, Undead Pact for the Necromancer).  Like every
// charm it ends when either dies, on dismissal, at logout, and on a change of map or class; that is the core's work.
//
// Nathan's rules (DIRECTION.md, 2026-12-25): never on rare creatures, quest givers, traders or guards.  What marks them:
//   boss         the core's isWorldBoss (type flag) and IsDungeonBoss (the core sets it from instance_encounters, so a dungeon's bosses count whatever their
//                rank is), rank 3 (Midgard's MVPs have it too), EverQuest's raid bosses and minibosses (DifficultyType)
//   rare         rank 2 (rare elite) or 4 (rare), Midgard's bosses below the MVPs among them.  EverQuest's data marks none, so there: a name of which no
//                more than DIRE_CHARM_RARE_MAX_ALIVE are alive in the whole world as a rule (a zone's raid and dungeon copies count once, T1630), or a
//                spawn limit of 1 on a creature with a name of its own ("a skeleton" has one too, in some zone) (LoadDireCharmRareCreatures).  Without
//                that list the button refuses everybody
//   quest giver  the quest giver flag, on the creature or its template.  Midgard's people have no such flag, only that one can talk to them, so
//                there the gossip flag counts
//   trader       every service flag (DIRE_CHARM_SERVICE_FLAGS): vendors, trainers, repair, flight masters, innkeepers, bankers, auctioneers and so on
//   guard        the core's guard flag, a faction that attacks whoever attacks players (contested guards), and the word "guard" in the name, as
//                the converted worlds have neither mark.  Not by name alone: a monster faction, which is every player's foe ("a kobold guard",
//                "Shattered Hand Guard"), guards nobody
//   event        what was summoned (a kill's spawn, an event's), and what has a script of its own
// Paragon City's creatures are all refused: its encounters and missions call their people, count them and take them back
// An ordinary elite (rank 1, most creatures of a dungeon) is none of these and can be charmed
// What the core refuses for any charm it refuses here too, asked of the charm itself by a dry check: a charm or pet already held, vehicles, others'
// pets, friendly ones, and an immunity to charms.  All of it is asked before the button's cast, so a refused one costs no reuse time

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Chat.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "DBCStructure.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "SharedDefines.h"
#include "Spell.h"
#include "SpellAuraDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <string>

namespace
{
    constexpr uint8 DIRE_CHARM_MAX_TARGET_LEVEL = 68;       // As shown in the game (AltAdvancementText.csv)
    constexpr float DIRE_CHARM_RARE_MAX_ALIVE = 2.0f;
    constexpr uint32 DIRE_CHARM_SERVICE_FLAGS = 0x00FFFFF0; // UNIT_NPC_FLAG_TRAINER up to UNIT_NPC_FLAG_GUILD_BANKER; not gossip alone
    constexpr uint32 DIRE_CHARM_CONVERTED_ENTRY_MIN = 100000; // Midgard's creatures begin here; all of Azeroth's are below
    constexpr uint32 DIRE_CHARM_PARAGON_ENTRY_MIN = 200000;
    constexpr uint32 DIRE_CHARM_NAXXRAMAS40_ENTRY_MIN = 250000; // Azeroth's, in the middle of them: Naxxramas for 40 players
    constexpr uint32 DIRE_CHARM_NAXXRAMAS40_ENTRY_MAX = 250999;
    constexpr TriggerCastFlags DIRE_CHARM_CHECK_FLAGS = TriggerCastFlags(TRIGGERED_FULL_MASK & ~TRIGGERED_DONT_REPORT_CAST_ERROR);

    struct DireCharmClass
    {
        uint8 EQClass;
        uint32 EQSpellID;
    };
    // The widest first: with two of the classes, the first one that fits the creature counts
    constexpr DireCharmClass DIRE_CHARM_CLASSES[EQ_AA_DIRE_CHARM_CLASSES] = { { EQ_EQCLASS_ENCHANTER, 2761 }, { EQ_EQCLASS_DRUID, 2760 }, { EQ_EQCLASS_NECROMANCER, 2759 } };

    bool DoesClassCharmType(uint8 eqClass, uint32 creatureType)
    {
        return eqClass == EQ_EQCLASS_ENCHANTER || (eqClass == EQ_EQCLASS_DRUID && creatureType == CREATURE_TYPE_BEAST)
            || (eqClass == EQ_EQCLASS_NECROMANCER && creatureType == CREATURE_TYPE_UNDEAD);
    }

    bool IsParagonCityEntry(uint32 entry)
    {
        return entry >= DIRE_CHARM_PARAGON_ENTRY_MIN && (entry < DIRE_CHARM_NAXXRAMAS40_ENTRY_MIN || entry > DIRE_CHARM_NAXXRAMAS40_ENTRY_MAX);
    }

    // Midgard's one script runs all its ordinary foes; any other is a creature's own
    bool HasOwnScript(Creature const* creature)
    {
        std::string const scriptName = creature->GetScriptName();
        return scriptName.empty() == false && scriptName != "ROWOW_CreatureScript";
    }

    // Every player's foe, whatever its name says
    bool IsMonsterFaction(uint32 factionTemplateID)
    {
        FactionTemplateEntry const* faction = sFactionTemplateStore.LookupEntry(factionTemplateID);
        return faction != nullptr && (faction->ourMask & FACTION_MASK_MONSTER) != 0;
    }

    // "Guard Mezzt", "a guardsman", "guards of the keep", but no guardian
    bool HasGuardWord(std::string const& name)
    {
        std::string word;
        for (size_t i = 0; i <= name.size(); ++i)
        {
            if (i < name.size() && std::isalpha(static_cast<unsigned char>(name[i])) != 0)
            {
                word += char(std::tolower(static_cast<unsigned char>(name[i])));
                continue;
            }
            if (word == "guard" || word == "guards" || word == "guardsman" || word == "guardsmen" || word == "bodyguard" || word == "bodyguards")
                return true;
            word.clear();
        }
        return false;
    }
}

// ResolveHandBuiltSpells, before any player is in.  True when the button has its charms
bool EverQuestAAMod::ResolveDireCharmSpells()
{
    Catalog.DireCharmButtonSpellID = 0;
    std::fill(std::begin(Catalog.DireCharmSpellIDs), std::end(Catalog.DireCharmSpellIDs), 0);
    EverQuestAARank const* rank = Catalog.GetRank(EQ_AA_DIRE_CHARM, 1);
    if (rank == nullptr || rank->SpellID == 0)
        return false;
    for (uint8 i = 0; i < EQ_AA_DIRE_CHARM_CLASSES; ++i)
    {
        for (auto& spellPair : EverQuest->SpellDataBySpellID)
        {
            if (spellPair.second.EQSpellID != DIRE_CHARM_CLASSES[i].EQSpellID)
                continue;
            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellPair.first);
            if (spellInfo == nullptr || spellInfo->HasAura(SPELL_AURA_MOD_CHARM) == false || spellInfo->GetMaxDuration() != -1)
                continue;
            if (Catalog.DireCharmSpellIDs[i] == 0 || spellPair.first < Catalog.DireCharmSpellIDs[i])
                Catalog.DireCharmSpellIDs[i] = spellPair.first;
        }
        if (Catalog.DireCharmSpellIDs[i] == 0)
        {
            LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: Dire Charm ({}) is not yet available, as the world has no endless charm for EverQuest spell {}", EQ_AA_DIRE_CHARM,
                DIRE_CHARM_CLASSES[i].EQSpellID);
            return false;
        }
    }
    for (uint8 i = 0; i < EQ_AA_DIRE_CHARM_CLASSES; ++i)
    {
        EverQuestSpell& spellData = EverQuest->SpellDataBySpellID[Catalog.DireCharmSpellIDs[i]];
        // The spells' own limit is EverQuest's level 46, and would take the charm off again as it lands.  The button's limit is the level the player sees
        spellData.MaxCreatureTargetLevel = 0;
        spellData.BlockedOnRaidBossTargets = true;
        // Nobody learns these, so the core can't tell whose they are: as for the class's other charms, only that class's own pet is in the way
        EverQuest->PetEQOwnerClassMaskBySpellID[Catalog.DireCharmSpellIDs[i]] = 1u << (DIRE_CHARM_CLASSES[i].EQClass - 1);
    }
    // Set without the list of rare creatures too: whoever has the ability already gets a refusal that costs no reuse time (GetDireCharmRefusal)
    Catalog.DireCharmButtonSpellID = rank->SpellID;
    uint32 const oldMSTime = getMSTime();
    LoadDireCharmRareCreatures();
    if (Catalog.DireCharmRareCreatureTemplateIDs.empty() == true)
    {
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: Dire Charm ({}) is not yet available and refuses every creature, as no rare creature of EverQuest's was found", EQ_AA_DIRE_CHARM);
        return false;
    }
    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: Dire Charm ({}) casts {} (Enchanter), {} (Druid) and {} (Necromancer); {} of EverQuest's creatures count as rare, found in {} ms",
        EQ_AA_DIRE_CHARM, Catalog.DireCharmSpellIDs[0], Catalog.DireCharmSpellIDs[1], Catalog.DireCharmSpellIDs[2], Catalog.DireCharmRareCreatureTemplateIDs.size(),
        GetMSTimeDiffToNow(oldMSTime));
    return true;
}

// How many of a name are alive as a rule: every spawn place counts with its chance in its pool (places of a pool without a chance share what they have
// evenly).  By name and not by template, as the same kind of creature has a template of its own in every zone.  T1630: a zone with a raid and a dungeon copy
// has the same people in each, so of these maps only the one with the most of a name counts.  Empty when the query fails, and then nobody can be charmed
void EverQuestAAMod::LoadDireCharmRareCreatures()
{
    Catalog.DireCharmRareCreatureTemplateIDs.clear();
    QueryResult result = WorldDatabase.Query("SELECT t.`entry`, IF(m.`SpawnLimit` = 1 AND t.`name` NOT REGEXP '^(a|an|the) ', 1, 0), CAST(n.`alive` AS DOUBLE) FROM `creature_template` t "
        "JOIN `mod_everquest_creature` m ON m.`CreatureTemplateID` = t.`entry` "
        "JOIN (SELECT b.`name`, SUM(b.`alive`) `alive` FROM ("
            "SELECT a.`name`, IFNULL(h.`home`, a.`map`) `zone`, MAX(a.`alive`) `alive` FROM ("
                "SELECT LOWER(t2.`name`) `name`, c.`map`, SUM(IF(pc.`guid` IS NULL, 1, IF(pc.`chance` > 0, pc.`chance` / 100, 1 / z.`places`))) `alive` "
                "FROM `creature` c JOIN `creature_template` t2 ON t2.`entry` = c.`id` JOIN `mod_everquest_creature` m2 ON m2.`CreatureTemplateID` = c.`id` "
                "LEFT JOIN `pool_creature` pc ON pc.`guid` = c.`guid` "
                "LEFT JOIN (SELECT `pool_entry`, GREATEST(SUM(`chance` = 0), 1) `places` FROM `pool_creature` GROUP BY `pool_entry`) z ON z.`pool_entry` = pc.`pool_entry` "
                "GROUP BY LOWER(t2.`name`), c.`map`) a "
            "LEFT JOIN (SELECT i.`copy`, MIN(i.`home`) `home` FROM ("
                "SELECT `InstanceRaidLowMapID` `copy`, `MapID` `home` FROM `mod_everquest_zone` WHERE `InstanceRaidLowMapID` <> 0 "
                "UNION ALL SELECT `InstanceDungeonMapID`, `MapID` FROM `mod_everquest_zone` WHERE `InstanceDungeonMapID` <> 0) i GROUP BY i.`copy`) h ON h.`copy` = a.`map` "
            "GROUP BY a.`name`, `zone`) b GROUP BY b.`name`) n ON n.`name` = LOWER(t.`name`)");
    if (result == nullptr)
        return;
    do
    {
        Field* fields = result->Fetch();
        if (fields[1].Get<uint32>() != 0 || fields[2].Get<double>() <= double(DIRE_CHARM_RARE_MAX_ALIVE) + 0.001)
            Catalog.DireCharmRareCreatureTemplateIDs.insert(fields[0].Get<uint32>());
    } while (result->NextRow());
}

// Azeroth's bosses by the core's marks (a dungeon's by its list of encounters), rank 3 for Midgard's MVPs and Paragon City's archvillains too, and EverQuest's
// raid bosses and minibosses by their own table
bool EverQuestAAMod::IsBossCreature(Creature* creature)
{
    return creature->isWorldBoss() == true || creature->IsDungeonBoss() == true || creature->GetCreatureTemplate()->rank == CREATURE_ELITE_WORLDBOSS
        || EverQuest->IsEQBossTierCreature(creature) == true;
}

// Why this creature can never be charmed by the button, empty when it can
std::string EverQuestAAMod::GetDireCharmRefusal(Creature* creature) const
{
    CreatureTemplate const* creatureTemplate = creature->GetCreatureTemplate();
    if (Catalog.DireCharmRareCreatureTemplateIDs.empty() == true)
        return "Dire Charm is not available at the moment.";
    if (IsParagonCityEntry(creature->GetEntry()) == true)
        return "Dire Charm doesn't work on anyone from Paragon City.";
    if (IsBossCreature(creature) == true)
        return creature->GetName() + " is a boss, and can't be charmed.";
    if (creatureTemplate->rank == CREATURE_ELITE_RAREELITE || creatureTemplate->rank == CREATURE_ELITE_RARE
        || Catalog.DireCharmRareCreatureTemplateIDs.count(creature->GetEntry()) != 0)
        return creature->GetName() + " is too rare to charm.";
    uint32 const npcFlags = uint32(creature->GetNpcFlags()) | creatureTemplate->npcflag;
    if ((npcFlags & UNIT_NPC_FLAG_QUESTGIVER) != 0 || ((npcFlags & UNIT_NPC_FLAG_GOSSIP) != 0 && creature->GetEntry() >= DIRE_CHARM_CONVERTED_ENTRY_MIN
        && EverQuest->HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false))
        return creature->GetName() + " gives quests, and can't be charmed.";
    if ((npcFlags & DIRE_CHARM_SERVICE_FLAGS) != 0)
        return creature->GetName() + " offers services, and can't be charmed.";
    FactionTemplateEntry const* faction = creature->GetFactionTemplateEntry();
    if (creature->IsGuard() == true || (faction != nullptr && faction->IsContestedGuardFaction() == true)
        || (HasGuardWord(creatureTemplate->Name) == true && IsMonsterFaction(creatureTemplate->faction) == false))
        return creature->GetName() + " is a guard, and can't be charmed.";
    if (creature->IsSummon() == true || HasOwnScript(creature) == true)
        return creature->GetName() + " is part of an event, and can't be charmed.";
    return std::string();
}

// The charm this player's button casts on the selected creature, 0 when it can't (res set, and for a creature it never works on the reason)
uint32 EverQuestAAMod::GetDireCharmSpell(Player* player, SpellCastResult& res, std::string& refusal)
{
    refusal.clear();
    Unit* selected = player->GetSelectedUnit();
    if (selected == nullptr || selected == player)
    {
        res = SPELL_FAILED_BAD_IMPLICIT_TARGETS;
        return 0;
    }
    Creature* creature = selected->ToCreature();
    if (creature == nullptr || creature->IsControlledByPlayer() == true || creature->IsTotem() == true || creature->IsTrigger() == true)
    {
        res = SPELL_FAILED_BAD_TARGETS;
        return 0;
    }
    if (creature->IsAlive() == false)
    {
        res = SPELL_FAILED_TARGETS_DEAD;
        return 0;
    }
    refusal = GetDireCharmRefusal(creature);
    if (refusal.empty() == false)
    {
        res = SPELL_FAILED_CUSTOM_ERROR; // Custom id 0: no text of the client's own; the chat line says why
        return 0;
    }

    uint32 charmSpellID = 0;
    std::map<uint8, std::map<uint16, uint8>> classRanks;
    ComputeClassRanksInEffect(player, classRanks);
    for (uint8 i = 0; i < EQ_AA_DIRE_CHARM_CLASSES && charmSpellID == 0; ++i)
    {
        auto classIt = classRanks.find(DIRE_CHARM_CLASSES[i].EQClass);
        if (classIt == classRanks.end() || DoesClassCharmType(DIRE_CHARM_CLASSES[i].EQClass, creature->GetCreatureType()) == false)
            continue;
        auto rankIt = classIt->second.find(EQ_AA_DIRE_CHARM);
        if (rankIt != classIt->second.end() && rankIt->second != 0)
            charmSpellID = Catalog.DireCharmSpellIDs[i];
    }
    if (charmSpellID == 0)
    {
        res = SPELL_FAILED_BAD_TARGETS;
        return 0;
    }
    if (creature->GetLevel() > DIRE_CHARM_MAX_TARGET_LEVEL)
    {
        res = SPELL_FAILED_HIGHLEVEL;
        return 0;
    }

    SpellInfo const* charmSpellInfo = sSpellMgr->GetSpellInfo(charmSpellID);
    if (charmSpellInfo == nullptr)
    {
        res = SPELL_FAILED_SPELL_UNAVAILABLE;
        return 0;
    }
    if (player->IsWithinCombatRange(creature, charmSpellInfo->GetMaxRange(false)) == false)
    {
        res = SPELL_FAILED_OUT_OF_RANGE;
        return 0;
    }
    if (player->IsWithinLOSInMap(creature) == false)
    {
        res = SPELL_FAILED_LINE_OF_SIGHT;
        return 0;
    }
    if (creature->IsImmunedToSpell(charmSpellInfo) == true || creature->IsImmunedToSpellEffect(charmSpellInfo, EFFECT_0, player) == true)
    {
        res = SPELL_FAILED_IMMUNE;
        return 0;
    }
    SpellCastTargets targets;
    targets.SetUnitTarget(creature);
    res = Spell::MWDryCheckCast(player, charmSpellInfo, targets, DIRE_CHARM_CHECK_FLAGS);
    return res == SPELL_CAST_OK ? charmSpellID : 0;
}

// OnSpellCheckCast of the button.  True when refused (res set)
bool EverQuestAAMod::HandleDireCharmCheckCast(Player* player, Spell const* spell, SpellCastResult& res)
{
    if (IsAASpellGranted(player, Catalog.DireCharmButtonSpellID) == false)
    {
        res = SPELL_FAILED_SPELL_UNAVAILABLE;
        return true;
    }
    std::string refusal;
    SpellCastResult charmResult = SPELL_CAST_OK;
    if (GetDireCharmSpell(player, charmResult, refusal) != 0)
        return false;
    if (refusal.empty() == false && spell->IsMWDryCheck() == false)
        ChatHandler(player->GetSession()).SendSysMessage(refusal);
    res = charmResult;
    return true;
}

// OnSpellCast of the button.  True when the creature is the player's now.  Otherwise (a resist, or something that changed since the check) the button keeps
// its reuse time
bool EverQuestAAMod::HandleDireCharmCast(Player* player)
{
    std::string refusal;
    SpellCastResult result = SPELL_CAST_OK;
    uint32 const charmSpellID = GetDireCharmSpell(player, result, refusal);
    if (charmSpellID == 0)
        return false;
    Unit* target = player->GetSelectedUnit();
    ObjectGuid const targetGUID = target->GetGUID();
    player->CastSpell(target, charmSpellID, true);
    // The creature is asked and not the player: with Meta a player may hold two charms (MWMetaPetKeys::MayCharmSecond), and GetCharmGUID names only one
    target = ObjectAccessor::GetUnit(*player, targetGUID);
    bool const isHeld = target != nullptr && target->GetCharmerGUID() == player->GetGUID();
    LOG_DEBUG(EQ_AA_LOG_CATEGORY, "Dire Charm: {} casts {} on {}: {}", player->GetName(), charmSpellID, targetGUID.ToString(), isHeld == true ? "held" : "not held");
    if (isHeld == false)
        ChatHandler(player->GetSession()).SendSysMessage("Dire Charm did not take hold.");
    return isHeld;
}
