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
#include "MapWorlds.h"
#include "MWExperience.h"
#include "MWStandby.h"      // MergedWorlds devops
#include "ScriptMgr.h"
#include "MWCharacterService.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_MetaMechanics.h"
#include "EverQuest_SpellTalentAlignment.h"

using namespace std;

class EverQuest_WorldScript: public WorldScript
{
public:
    EverQuest_WorldScript() : WorldScript("EverQuest_WorldScript") {}

    void OnAfterConfigLoad(bool reload) override
    {
        LoadConfigurationAndData(reload);

        // feed50 (Nathan 2026-12-15; research 37 D1965): the Secondary experience pool is retired in this build (it no longer fills for anyone; POOL-KEEP,
        // Nathan 2026-12-21: a kept balance may still be spent on the Primary with .class poolspend), so the core's 50% Secondary feed may run.  Whether or not the module is on: with it off nothing fills a pool either.
        // The first declaration wins; a .reload config repeats it harmlessly
        sMWExperience->DeclareSecondaryPoolRetired("mod-everquest");

        // Last, since it depends on whether the module came up
        EverQuest->UpdateRequiredClientDataVersion();
    }

    void LoadConfigurationAndData(bool reload)
    {
        EverQuest->LoadConfigurationFile();
        if (EverQuest->IsEnabled == false)
            return;

        // The data tables below are read lock-free by the map update threads, so rebuilding them on a live
        // ".reload config" would be a use-after-free for any thread mid-read. Only load them at startup;
        // a live reload still refreshes the file-based config values above
        if (reload == true)
        {
            LOG_INFO("module.EverQuest", "EverQuestMod skipped reloading its data tables (loaded at startup only); file config values were refreshed. Restart the server to apply data table changes.");
            return;
        }

        if (EverQuest->LoadConfigurationSystemDataFromDB() == false)
        {
            int neededVersion = EQ_MOD_VERSION;
            LOG_ERROR("module.EverQuest", "EverQuestMod is disabled, as the mod version is not {} or the mod_everquest_systemconfigs sql table cannot be found. Ensure you have built and deployed the most recent EverQuest converted content from the EQWOWConverter utility.", neededVersion);
            EverQuest->IsEnabled = false;
            return;
        }
        // Research 36-X3: the Meta keystone mechanics' rows into the core's MWMetaMechanics registry (startup only, like the rows themselves)
        EverQuestMeta->FillRegistry();
        // Norrath's maps, in the core's map worlds (SHARED.md section 8), so every world module knows them
        if (EverQuest->ConfigSystemMapDBCIDMin != 0 && EverQuest->ConfigSystemMapDBCIDMax != 0)
            MapWorlds::SetMapRangeWorld(EverQuest->ConfigSystemMapDBCIDMin, EverQuest->ConfigSystemMapDBCIDMax, EVERQUEST_MAP_WORLD);
        EverQuest->LoadClassMapData();
        EverQuest->LoadCreatureData();
        EverQuest->LoadCreatureSpawnPoints();
        EverQuest->LoadCreatureKillSpawnData();
        EverQuest->LoadCreaturePresenceGroupData();
        EverQuest->LoadCreatureEmoteData();
        EverQuest->LoadCreatureOnkillReputations();
        EverQuest->LoadItemTemplateData();
        EverQuest->LoadItemFocusDataFromDB();
        EverQuest->LoadItemWoWToEQSwapData();
        EverQuest->LoadSpellData();
        EverQuest->LoadSkillCapData();
        EverQuest->LoadSpellMovementCastSnareData();
        EverQuest->LoadIllusionObjectData();
        EverQuest->LoadIllusionCharacterData();
        EverQuest->LoadIllusionItemDisplayData();
        EverQuest->LoadIllusionGenericItemDisplayData();
        EverQuest->LoadQuestCompletionReputations();
        EverQuest->LoadQuestReactions();
        EverQuest->LoadQuestFactionRequirements();
        EverQuest->LoadGossipReactions();
        EverQuest->LoadTimedPortData();
        EverQuest->LoadPetData();
        EverQuest->LoadPetSilentDisplayData();
        EverQuest->LoadWarderLookData();
        EverQuest->LoadEQRaceStartData();
        EverQuest->LoadEQRaceAlignmentData();
        EverQuest->LoadDisciplineData();
        EverQuest->LoadTrapData();
        EverQuest->LoadForbiddenAreaData();
        EverQuest->LoadDruidFormDisplayData();
        EverQuest->LoadCreatePlayerData();
        EverQuest->LoadCreatureLootData();
        EverQuest->LoadShipTriggerData();
        EverQuest->LoadCreatureInstanceData();
        EverQuest->LoadCreatureWaypointData();
        EverQuest->LoadAutoLearnSkillsData();
        EverQuest->LoadAutoLearnSpellsData();
        EverQuest->LoadPlayerClassStartItemData();
        EverQuest->LoadForageData();
        EverQuest->LoadZoneSafePointData();
        EverQuest->LoadZoneLineData();
        EverQuest->LoadZoneData();
        // MergedWorlds devops: it writes instance reset times to the characters database, so a standby process does it at takeover
        MW_STANDBY_DEFER("mod-everquest: AlignRaidInstanceResetTimes", EverQuest->AlignRaidInstanceResetTimes());
        EverQuest->LoadZoneTeleportDestinationData();
        EverQuest->LoadFactionData();

        // Research 34 (34-A3): the EverQuest AA catalog, at startup only (13.L8), before the class ownership data below (P-D11: the Norrath handler
        // names the AA carriers).  Without its tables AA is off with one INFO line; Live has none today
        EverQuestAA->LoadCatalog(EverQuest->ConfigAAEnable, EverQuest->ConfigAAMaxExpansionID, EverQuest->ConfigMapMaxExpansionID);

        // MergedWorlds class ownership: the Norrath class handler and what the legacy class switch keeps on the character, from the tables above.  The core
        // freezes them later in this startup (MWClassMgr::BuildClassOwnership), so a reload never comes here
        EverQuest->RegisterClassOwnershipData();

        // MW-DEV 66f: Norrath's transmog handler (research 20.4), before the core's self-test stand-ins (World::SetInitialWorldSettings) so the real one wins
        EverQuest->RegisterNorrathAppearanceHandler();
    }

    // The restricted map sweep runs here rather than on a map thread, since it has to look at every online
    // player at once. This hook runs after the map updates have been waited on, so no map thread is touching players
    void OnUpdate(uint32 diff) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        EverQuest->UpdateRestrictedMapPlayerCheck(diff);
        EverQuest->UpdateTimedPorts(diff);
        EverQuest->ProcessPendingEquipmentStorageTransactions();
        EverQuest->ProcessPendingGateReturns();
        EverQuest->ProcessPendingReactionSpawnCreations();
        EverQuest->ProcessPendingReactionSpawnGridRemovals();
        EverQuest->ProcessPendingWorldBossKillAnnouncements();
    }

    // The module writes through the asynchronous database queues and depends on those writes landing in the order they were queued (a class
    // switch runs right behind the logout save it reads from, and a runtime creature spawn deletes the rows its own save just wrote).  Every
    // asynchronous connection of a pool pulls from one shared queue, so more than one worker thread per pool makes that order undefined
    void WarnOnUnsupportedDatabaseWorkerThreadCounts()
    {
        if (sConfigMgr->GetOption<int32>("CharacterDatabase.WorkerThreads", 1) > 1)
            LOG_ERROR("module.EverQuest", "EverQuestMod requires CharacterDatabase.WorkerThreads to be 1. With more than one, character data writes can be applied out of order and a secondary class switch can lose spells, skills, actions or equipment.");
        if (sConfigMgr->GetOption<int32>("WorldDatabase.WorkerThreads", 1) > 1)
            LOG_ERROR("module.EverQuest", "EverQuestMod requires WorldDatabase.WorkerThreads to be 1. With more than one, a runtime creature spawn can delete its own creature row before that row is written, leaving the spawn behind permanently.");
    }

    void OnStartup() override
    {
        if (EverQuest->IsEnabled == false)
            return;

        WarnOnUnsupportedDatabaseWorkerThreadCounts();

        // MW-DEV 18.27a2 (Lane Core M-B1, C4): Norrath's state section (16, EverQuest_PlayerCreate.cpp AppendCharacterServiceState) is registered for
        // the character service's op 1 guard, in the commit that ships it, only while the module is on (returned above when off).  Memory only; the
        // core freezes the registry right after OnStartup.  A .reload that turns the module off leaves it registered until the restart (C2)
        RegisterMWStateSection(MW_WORLD_NORRATH, EQ_STATE_SECTION_ID, "mod-everquest");

        // T1352: the creatures and their templates load after the module config too
        EverQuest->BuildEQRaceStartNeighbors();
        EverQuest->LoadFullResetArrivals();

        // The core loads game_graveyard well after the module config does
        EverQuest->ValidateGraveyardDomainConfiguration();

        // The spell store isn't loaded yet when the module config does
        EverQuest->ValidateCarriedLightSpells();
        EverQuest->ValidateRiposteEffectSpell();

        // MW-DEV round 40: the indoor rule's load, counted once (0 stripped with a round 40 convert; older data, as Live's before go-live, shows its count)
        LOG_INFO("module.EverQuest", "EverQuest indoor rule: {} mount spells stay outdoor only; {} other outdoor only spells are cast anywhere (attribute taken off at load)",
            EverQuest->OutdoorOnlySpellIDs.size(), EverQuest->OutdoorOnlyStrippedSpellCount);

        // Talent alignment reads Talent.dbc, SkillLineAbility.dbc and the spell store, none of which are ready when the config loads, so it builds here instead
        if (EverQuest->ConfigSpellTalentAlignmentEnabled == true)
            EverQuestTalentAlignment->Load();

        // The creature spawn tables aren't loaded yet when the kill spawn data loads with the config so respawn target spawn points resolve here instead
        EverQuest->ResolveKillSpawnRespawnTargetSpawnPoints();
        EverQuest->ResolveCreaturePresenceGroupSpawnPoints();
        EverQuest->ResolveVulakRequiredDragonSpawnPoints();

        // What a song chains into comes from spell_linked_spell, which the core loads well after the module config does
        EverQuest->LoadBardSongEffectSpellIDs();

        // The EverQuest AA catalog's spells and carriers are checked against the spell store, which is loaded now (findings only, P-D4)
        EverQuestAA->ResolveCatalogSpells();

        // Which spells keep a damage over time copy per caster depends on the spells they chain and on every one's finished spell attributes
        EverQuest->BuildPerCasterDoTSpells();

        // Research 38-B, O-278: how many EQ melee and ranged abilities (Bash, Slam, Piercing Backstab...) the item focus switch covers
        LOG_INFO("module.EverQuest", ">> EverQuest item focus: {} EQ melee or ranged abilities (Bash, Slam, Piercing Backstab...; not the research 38 skills), which {} take an item focus (EverQuest.CombatSkills.ItemFocusExcludesMeleeAbilities)",
            EverQuest->ItemFocusMeleeAbilityCount, EverQuest->ConfigCombatSkillsItemFocusExcludesMeleeAbilities == true ? "don't" : "still");

        // Gate spells are found by their spell effects, so the spell store has to be loaded first
        EverQuest->LoadGateSpellIDs();

        // Saved pet display IDs can become wrong when converted content updates invalide previous display IDs, which crashes the core on pet summon
        EverQuest->FixInvalidCharacterPetModelIDs();

        // Saved pets hold onto spells they were taught under older converted content, which the core never unlearns on its own
        EverQuest->RemoveStaleSavedPetSpells();

        // The silent pet displays validate against CreatureDisplayInfo.dbc, which isn't loaded when the pet silent display data loads with the config
        EverQuest->RemoveInvalidPetSilentDisplays();

        // Same for the druid form displays
        EverQuest->RemoveInvalidDruidFormDisplays();

        // Defend combat faction templates validate against FactionTemplate.dbc, which isn't loaded when the faction data loads with the config
        EverQuest->ResolveDefendCombatFactionTemplates();

        // The set of reputation-capable EQ factions validates against Faction.dbc, which also isn't loaded when the faction data loads with the config
        EverQuest->ResolveEQReputationFactions();

        // Death knights that level from 1 need their glyphs to unlock alongside every other class, and the item templates aren't loaded when the config loads
        EverQuest->LowerDeathKnightGlyphRequiredLevels();
    }
};

class EverQuest_WorldObjectScript : public WorldObjectScript
{
public:
    EverQuest_WorldObjectScript() : WorldObjectScript("EverQuest_WorldObjectScript", { WORLDOBJECTHOOK_ON_WORLD_OBJECT_SET_MAP }) {}

    void OnWorldObjectSetMap(WorldObject* object, Map* /*map*/) override
    {
        if (EverQuest->IsEnabled == false || object == nullptr || object->GetTypeId() != TYPEID_CORPSE)
            return;
        EverQuest->ApplyIllusionCharacterLookToNewCorpse(object->ToCorpse());
    }
};

void AddEverQuestWorldScripts()
{
    new EverQuest_WorldScript();
    new EverQuest_WorldObjectScript();
}
