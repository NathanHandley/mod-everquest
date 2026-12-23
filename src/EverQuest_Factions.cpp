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

// Factions: kill reputations, faction data, temporary faction changes, the standing a character starts with, illusion faction bands, creatures defending friendly players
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

void EverQuestMod::LoadCreatureOnkillReputations()
{
    CreatureOnkillReputationsByCreatureTemplateID.clear();

    // Pulls in all the kill faction rewards
    QueryResult queryResult = WorldDatabase.Query("SELECT CreatureTemplateID, SortOrder, FactionID, KillRewardValue FROM mod_everquest_creature_onkill_reputation ORDER BY CreatureTemplateID, SortOrder;");
    if (queryResult)
    {
        do
        {
            // Pull the data out
            Field* fields = queryResult->Fetch();
            EverQuestCreatureOnkillReputation creatureOnkillReputation;
            creatureOnkillReputation.CreatureTemplateID = fields[0].Get<uint32>();
            creatureOnkillReputation.SortOrder = fields[1].Get<uint8>();
            creatureOnkillReputation.FactionID = fields[2].Get<uint32>();
            creatureOnkillReputation.KillRewardValue = fields[3].Get<int32>();
            CreatureOnkillReputationsByCreatureTemplateID[creatureOnkillReputation.CreatureTemplateID].push_back(creatureOnkillReputation);
        } while (queryResult->NextRow());
    }
}

const list<EverQuestCreatureOnkillReputation>& EverQuestMod::GetOnkillReputationsForCreatureTemplate(uint32 creatureTemplateID)
{
    if (CreatureOnkillReputationsByCreatureTemplateID.find(creatureTemplateID) != CreatureOnkillReputationsByCreatureTemplateID.end())
    {
        return CreatureOnkillReputationsByCreatureTemplateID[creatureTemplateID];
    }
    else
    {
        static const list<EverQuestCreatureOnkillReputation> returnEmpty;
        return returnEmpty;
    }
}

void EverQuestMod::LoadFactionData()
{
    FactionsByFactionTemplateID.clear();
    DefendCombatFactionTemplateIDs.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT FactionTemplateID, FactionID, BaseAlignment, PredominantEQRaceID, WillDefendFriendlyPlayers, DefendersWillAttackToDefendPlayer, DefendCombatFactionTemplateID FROM mod_everquest_faction;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            EverQuestFaction faction;
            faction.FactionTemplateID = fields[0].Get<uint32>();
            faction.FactionID = fields[1].Get<uint32>();
            faction.BaseAlignment = fields[2].Get<uint8>();
            faction.PredominantEQRaceID = fields[3].Get<uint32>();
            faction.WillDefendFriendlyPlayers = fields[4].Get<uint8>() != 0;
            faction.DefendersWillAttackToDefendPlayer = fields[5].Get<uint8>() != 0;
            faction.DefendCombatFactionTemplateID = fields[6].Get<uint32>();
            FactionsByFactionTemplateID[faction.FactionTemplateID] = faction;
        } while (queryResult->NextRow());
    }
}

// Note: Runs at world startup (OnStartup) since the DBC stores aren't loaded when LoadFactionData loads with the config
void EverQuestMod::ResolveDefendCombatFactionTemplates()
{
    // Defend combat templates only work if the deployed FactionTemplate.dbc contains them
    for (auto& factionPair : FactionsByFactionTemplateID)
    {
        EverQuestFaction& faction = factionPair.second;
        if (faction.DefendCombatFactionTemplateID != 0 && sFactionTemplateStore.LookupEntry(faction.DefendCombatFactionTemplateID) == nullptr)
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod::ResolveDefendCombatFactionTemplates faction template {} has defend combat faction template {} which does not exist in FactionTemplate.dbc, disabling the defend combat swap for it", faction.FactionTemplateID, faction.DefendCombatFactionTemplateID);
            faction.DefendCombatFactionTemplateID = 0;
        }
    }

    // Register the combat versions under their own IDs too
    vector<EverQuestFaction> combatVariantFactions;
    for (auto& factionPair : FactionsByFactionTemplateID)
    {
        if (factionPair.second.DefendCombatFactionTemplateID == 0)
            continue;
        DefendCombatFactionTemplateIDs.insert(factionPair.second.DefendCombatFactionTemplateID);
        EverQuestFaction combatVariantFaction = factionPair.second;
        combatVariantFaction.FactionTemplateID = factionPair.second.DefendCombatFactionTemplateID;
        combatVariantFactions.push_back(combatVariantFaction);
    }
    for (EverQuestFaction& combatVariantFaction : combatVariantFactions)
        FactionsByFactionTemplateID[combatVariantFaction.FactionTemplateID] = combatVariantFaction;
}

// Note: Runs at world startup (OnStartup) since the DBC stores aren't loaded when LoadFactionData loads with the config
void EverQuestMod::ResolveEQReputationFactions()
{
    EQReputationFactionInfoByFactionID.clear();
    for (auto& factionPair : FactionsByFactionTemplateID)
    {
        uint32 factionID = factionPair.second.FactionID;
        if (factionID == 0)
            continue;
        FactionEntry const* factionEntry = sFactionStore.LookupEntry(factionID);
        if (factionEntry == nullptr || factionEntry->CanHaveReputation() == false)
            continue;
        EverQuestReputationFactionInfo factionInfo;
        factionInfo.BaseAlignment = factionPair.second.BaseAlignment;
        factionInfo.PredominantEQRaceID = factionPair.second.PredominantEQRaceID;

        // Any template on the faction will do, since a forced reaction is keyed on the faction the template points at
        factionInfo.FactionTemplateID = factionPair.second.FactionTemplateID;
        EQReputationFactionInfoByFactionID[factionID] = factionInfo;
    }
}

void EverQuestMod::HandleModFactionAuraApplyOnCreature(Creature* creature, Aura* aura)
{
    if (creature == nullptr || aura == nullptr)
        return;
    int32 modFactionRepValue = GetSpellDataForSpellID(aura->GetId()).ModFactionRepValue;
    if (modFactionRepValue == 0)
        return;
    Unit* casterUnit = aura->GetCaster();
    if (casterUnit == nullptr || casterUnit->IsPlayer() == false)
        return;
    Player* casterPlayer = casterUnit->ToPlayer();

    // The creature's faction has to be a reputation faction, which mirrors EQ requiring the target to have a primary faction
    auto factionIter = FactionsByFactionTemplateID.find(creature->GetFaction());
    if (factionIter == FactionsByFactionTemplateID.end() || EQReputationFactionInfoByFactionID.find(factionIter->second.FactionID) == EQReputationFactionInfoByFactionID.end())
    {
        creature->RemoveAura(aura);
        ChatHandler(casterPlayer->GetSession()).PSendSysMessage("Your spell would have no effect on that target.");
        return;
    }

    // EQ clears prior spell faction bonuses when a new one lands, so only the latest bonus holds
    EverQuestPlayerTempFactionBonus bonus;
    bonus.FactionID = factionIter->second.FactionID;
    bonus.Amount = modFactionRepValue;
    bonus.SpellID = aura->GetId();
    bonus.TargetCreatureGUID = creature->GetGUID();
    uint32 priorSpellID = 0;
    ObjectGuid priorTargetCreatureGUID;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto priorBonusIter = TempFactionBonusByPlayerGUID.find(casterPlayer->GetGUID());
        if (priorBonusIter != TempFactionBonusByPlayerGUID.end())
        {
            priorSpellID = priorBonusIter->second.SpellID;
            priorTargetCreatureGUID = priorBonusIter->second.TargetCreatureGUID;
        }
        TempFactionBonusByPlayerGUID[casterPlayer->GetGUID()] = bonus;
    }

    // The displaced bonus leaves its aura behind, so take that aura off unless this apply is a refresh of it
    if (priorSpellID != 0 && (priorTargetCreatureGUID != creature->GetGUID() || priorSpellID != aura->GetId()))
    {
        Creature* priorCreature = ObjectAccessor::GetCreature(*casterPlayer, priorTargetCreatureGUID);
        if (priorCreature != nullptr)
            priorCreature->RemoveAurasDueToSpell(priorSpellID, casterPlayer->GetGUID());
    }

    // The caster shares the creature's map, so it's safe to recalculate directly
    RecalculateTemporaryFactionReactionsForPlayer(casterPlayer);
}

void EverQuestMod::HandleModFactionAuraRemoveFromCreature(Creature* creature, AuraApplication* aurApp)
{
    if (creature == nullptr || aurApp == nullptr || aurApp->GetBase() == nullptr)
        return;
    uint32 spellID = aurApp->GetBase()->GetId();
    if (GetSpellDataForSpellID(spellID).ModFactionRepValue == 0)
        return;

    // Only clear the bonus if this exact aura granted the one currently held
    ObjectGuid casterGUID = aurApp->GetBase()->GetCasterGUID();
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto bonusIter = TempFactionBonusByPlayerGUID.find(casterGUID);
        if (bonusIter == TempFactionBonusByPlayerGUID.end())
            return;
        if (bonusIter->second.SpellID != spellID || bonusIter->second.TargetCreatureGUID != creature->GetGUID())
            return;
        TempFactionBonusByPlayerGUID.erase(bonusIter);
    }

    // The caster may be on another map by now, so recalculate on the caster's own update instead of directly
    QueueTemporaryFactionRecalculationForPlayer(casterGUID);
}

void EverQuestMod::RecalculateTemporaryFactionReactionsForPlayer(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    // An active illusion form makes factions react to the player by the form's alignment and race instead of their own
    uint8 illusionAlignment = EQ_FACTION_ALIGNMENT_NONE;
    uint32 illusionEQRaceID = 0;
    for (auto const& appliedAuraItr : player->GetAppliedAuras())
    {
        AuraApplication const* appliedAurApp = appliedAuraItr.second;
        if (appliedAurApp == nullptr || appliedAurApp->GetBase() == nullptr)
            continue;
        // A client hidden form is a look alone (another module's: the character's identity for the world), not an illusion cast on the character
        if (appliedAurApp->GetBase()->IsClientHidden() == true)
            continue;
        const EverQuestSpell& appliedSpell = GetSpellDataForSpellID(appliedAurApp->GetBase()->GetId());
        if (appliedSpell.IllusionFormEQRaceID != 0)
        {
            illusionAlignment = appliedSpell.IllusionFormAlignment;
            illusionEQRaceID = appliedSpell.IllusionFormEQRaceID;
            break;
        }
    }

    // Grab any held spell faction bonus
    uint32 bonusFactionID = 0;
    int32 bonusAmount = 0;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto bonusIter = TempFactionBonusByPlayerGUID.find(player->GetGUID());
        if (bonusIter != TempFactionBonusByPlayerGUID.end())
        {
            bonusFactionID = bonusIter->second.FactionID;
            bonusAmount = bonusIter->second.Amount;
        }
    }

    // The form's alignment vs the player's baseline alignment determines how many faction bands to step
    int32 stepsTowardGoodFactions = 0;
    int32 stepsTowardEvilFactions = 0;
    if (illusionAlignment != EQ_FACTION_ALIGNMENT_NONE)
        GetIllusionFactionBandSteps(GetPlayerBaselineFactionAlignment(player), illusionAlignment, stepsTowardGoodFactions, stepsTowardEvilFactions);

    // Force a reaction on every faction where the adjustments land in a different band than the real standing
    ReputationMgr& reputationMgr = player->GetReputationMgr();
    vector<uint32> newForcedFactionIDs;
    for (auto& factionInfoPair : EQReputationFactionInfoByFactionID)
    {
        uint32 factionID = factionInfoPair.first;
        const EverQuestReputationFactionInfo& factionInfo = factionInfoPair.second;
        FactionEntry const* factionEntry = sFactionStore.LookupEntry(factionID);
        if (factionEntry == nullptr)
            continue;

        // A ModFaction bonus adjusts the standing value before it becomes a band
        int32 naturalStanding = reputationMgr.GetReputation(factionEntry);
        int32 adjustedStanding = naturalStanding;
        if (bonusFactionID == factionID)
            adjustedStanding += bonusAmount;
        if (adjustedStanding > ReputationMgr::Reputation_Cap)
            adjustedStanding = ReputationMgr::Reputation_Cap;
        else if (adjustedStanding < ReputationMgr::Reputation_Bottom)
            adjustedStanding = ReputationMgr::Reputation_Bottom;
        int32 naturalRankValue = (int32)ReputationMgr::ReputationToRank(naturalStanding);
        int32 adjustedRankValue = (int32)ReputationMgr::ReputationToRank(adjustedStanding);

        // Illusion band steps only move factions with a good or evil baseline; None and Neutral factions never move
        if (factionInfo.BaseAlignment == EQ_FACTION_ALIGNMENT_GOOD)
            adjustedRankValue += stepsTowardGoodFactions;
        else if (factionInfo.BaseAlignment == EQ_FACTION_ALIGNMENT_EVIL)
            adjustedRankValue += stepsTowardEvilFactions;

        // Bonus band step when the form's race matches the faction's predominant member race (like Illusion: Human to EQ humans)
        if ((factionInfo.BaseAlignment == EQ_FACTION_ALIGNMENT_GOOD || factionInfo.BaseAlignment == EQ_FACTION_ALIGNMENT_EVIL) &&
            illusionEQRaceID != 0 && factionInfo.PredominantEQRaceID == illusionEQRaceID)
            adjustedRankValue += 1;

        if (adjustedRankValue > (int32)REP_EXALTED)
            adjustedRankValue = (int32)REP_EXALTED;
        else if (adjustedRankValue < (int32)REP_HATED)
            adjustedRankValue = (int32)REP_HATED;

        // Forced reaction replaces the reputation path, so make sure At War always allow attacking
        if (reputationMgr.IsAtWar(factionEntry) == true)
        {
            if (adjustedRankValue > (int32)REP_NEUTRAL)
                adjustedRankValue = (int32)REP_NEUTRAL;
            if (naturalRankValue > (int32)REP_NEUTRAL)
                naturalRankValue = (int32)REP_NEUTRAL;
        }
        if (adjustedRankValue == naturalRankValue)
            continue;
        reputationMgr.ApplyForceReaction(factionID, (ReputationRank)adjustedRankValue, true);
        newForcedFactionIDs.push_back(factionID);
    }

    vector<uint32> noLongerForcedFactionIDs;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto priorIter = ForcedFactionReactionIDsByPlayerGUID.find(player->GetGUID());
        if (priorIter != ForcedFactionReactionIDsByPlayerGUID.end())
        {
            for (uint32 priorFactionID : priorIter->second)
            {
                bool stillForced = false;
                for (uint32 newFactionID : newForcedFactionIDs)
                {
                    if (newFactionID == priorFactionID)
                    {
                        stillForced = true;
                        break;
                    }
                }
                if (stillForced == false)
                    noLongerForcedFactionIDs.push_back(priorFactionID);
            }
        }
        if (newForcedFactionIDs.empty() == true)
        {
            if (priorIter != ForcedFactionReactionIDsByPlayerGUID.end())
                ForcedFactionReactionIDsByPlayerGUID.erase(priorIter);
        }
        else
            ForcedFactionReactionIDsByPlayerGUID[player->GetGUID()] = newForcedFactionIDs;
    }
    for (uint32 noLongerForcedFactionID : noLongerForcedFactionIDs)
        reputationMgr.ApplyForceReaction(noLongerForcedFactionID, REP_NEUTRAL, false);

    // Push the current forced reaction set to the client so con colors and interactions update immediately
    reputationMgr.SendForceReactions();

    // A standing change can open or close a faction-gated quest hand-in, and nothing else will retry it
    QueueFactionGatedQuestRefreshForPlayer(player->GetGUID());
}

void EverQuestMod::QueueTemporaryFactionRecalculationForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    PlayersPendingTempFactionRecalculation.insert(playerGUID);
}

void EverQuestMod::ConsumePendingTemporaryFactionRecalculation(Player* player)
{
    if (player == nullptr)
        return;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (PlayersPendingTempFactionRecalculation.empty() == true)
            return;
        auto pendingIter = PlayersPendingTempFactionRecalculation.find(player->GetGUID());
        if (pendingIter == PlayersPendingTempFactionRecalculation.end())
            return;
        PlayersPendingTempFactionRecalculation.erase(pendingIter);
    }
    RecalculateTemporaryFactionReactionsForPlayer(player);
}

uint8 EverQuestMod::GetPlayerBaselineFactionAlignment(Player* player)
{
    // A player's baseline alignment starts with their class and, only if the class is neutral, falls back to their race
    // Example: a warrior is evil if undead, neutral if gnome, good if dwarf - but a paladin is always good regardless of race
    // A character made on the EverQuest creation page has an EQ race, and that's the race that counts
    const EverQuestPlayerCreateInfo& createInfo = GetPlayerCreateInfoForPlayer(player);
    if (createInfo.Alignment != EQ_FACTION_ALIGNMENT_NONE)
        return createInfo.Alignment;
    uint32 classMask = player->getClassMask();
    if ((classMask & ConfigSystemFactionGoodClassMask) != 0)
        return EQ_FACTION_ALIGNMENT_GOOD;
    if ((classMask & ConfigSystemFactionEvilClassMask) != 0)
        return EQ_FACTION_ALIGNMENT_EVIL;
    uint32 raceMask = player->getRaceMask();
    if ((raceMask & ConfigSystemFactionGoodRaceMask) != 0)
        return EQ_FACTION_ALIGNMENT_GOOD;
    if ((raceMask & ConfigSystemFactionEvilRaceMask) != 0)
        return EQ_FACTION_ALIGNMENT_EVIL;
    return EQ_FACTION_ALIGNMENT_NEUTRAL;
}

uint32 EverQuestMod::GetRaceMaskForAlignment(uint8 alignment) const
{
    switch (alignment)
    {
        case EQ_FACTION_ALIGNMENT_GOOD: return ConfigSystemFactionGoodRaceMask;
        case EQ_FACTION_ALIGNMENT_EVIL: return ConfigSystemFactionEvilRaceMask;
        default: return EQ_PLAYABLE_RACE_MASK & ~(ConfigSystemFactionGoodRaceMask | ConfigSystemFactionEvilRaceMask);
    }
}

// ReputationMgr::GetBaseReputation, for a race and class other than the player's own
int32 EverQuestMod::GetBaseReputationForMasks(FactionEntry const* factionEntry, uint32 raceMask, uint32 classMask) const
{
    for (uint8 i = 0; i < 4; ++i)
    {
        bool raceMatches = (factionEntry->BaseRepRaceMask[i] & raceMask) != 0 || (factionEntry->BaseRepRaceMask[i] == 0 && factionEntry->BaseRepClassMask[i] != 0);
        bool classMatches = (factionEntry->BaseRepClassMask[i] & classMask) != 0 || factionEntry->BaseRepClassMask[i] == 0;
        if (raceMatches == true && classMatches == true)
            return factionEntry->BaseRepValue[i];
    }
    return 0;
}

// T1327: the start standing that is on this player, as mod_everquest_character_settings has it (eqFactionAlignment, eqFactionWoWRace); on the player's CustomData
#define EQ_PLAYER_CUSTOMDATA_STARTING_STANDING      "EQStartingStanding"
struct EverQuestAppliedStartingStanding : public DataMap::Base
{
    uint8 Alignment = EQ_FACTION_ALIGNMENT_NONE;
    uint8 Origin = 0;                                   // the class byte << 4 | the WoW race
    bool Loaded = false;
};

// Faction.dbc can only start a character out by its WoW race, so a neutral class character's standing is moved to where its EQ race would have put it.
// What was already applied is stored with the WoW race it was against, so a later race or faction change only moves the difference and keeps what was earned.
// MW-DEV T1327: and with the class byte (the high four bits of eqFactionWoWRace; 0 in a row from before): a faction's start value can be class-masked, so a new Primary moves
// the difference too.  Runs at a login and at the end of every class switch, on the player's map thread
void EverQuestMod::ApplyEQOriginFactionStandingForPlayer(Player* player)
{
    EverQuestPlayerStartOptionState originState = GetPlayerOriginState(player);
    if (originState.EQRaceID == 0)
        return;
    // Read once a login, then kept with the player: a row read right after a write could still be the old one, and the difference would go on twice
    EverQuestAppliedStartingStanding* applied = player->CustomData.GetDefault<EverQuestAppliedStartingStanding>(EQ_PLAYER_CUSTOMDATA_STARTING_STANDING);
    if (applied->Loaded == false)
    {
        QueryResult queryResult = CharacterDatabase.Query("SELECT eqFactionAlignment, eqFactionWoWRace FROM mod_everquest_character_settings WHERE guid = {}", player->GetGUID().GetCounter());
        if (!queryResult)
            return;
        applied->Alignment = queryResult->Fetch()[0].Get<uint8>();
        applied->Origin = queryResult->Fetch()[1].Get<uint8>();
        applied->Loaded = true;
    }
    uint8 appliedAlignment = applied->Alignment;
    uint8 appliedOrigin = applied->Origin;
    uint8 targetAlignment = GetPlayerCreateInfoForPlayer(player).Alignment;
    // An EQ race with no start for the class it has now, and none noted at its creation: it keeps the side it has, and only the class part moves
    if (targetAlignment == EQ_FACTION_ALIGNMENT_NONE)
        targetAlignment = appliedAlignment;
    if (targetAlignment == EQ_FACTION_ALIGNMENT_NONE)
        return;
    uint8 wowRace = player->getRace(true);
    uint8 classID = player->getClass();
    // Races and classes that a character can have are at most 11, four bits each
    uint8 origin = uint8((classID << 4) | wowRace);
    if (appliedAlignment == targetAlignment && appliedOrigin == origin)
        return;
    uint8 appliedWoWRace = appliedOrigin & 0x0F;
    // A row without the class is older than class switches: it was applied for the class the character has at its first login since, which is now
    uint8 appliedClassID = (appliedOrigin >> 4) != 0 ? appliedOrigin >> 4 : classID;

    uint32 wowRaceMask = 1 << (wowRace - 1);
    uint32 classMask = player->getClassMask();
    uint32 appliedClassMask = uint32(1) << (appliedClassID - 1);
    ReputationMgr& reputationMgr = player->GetReputationMgr();
    for (auto const& factionInfoPair : EQReputationFactionInfoByFactionID)
    {
        FactionEntry const* factionEntry = sFactionStore.LookupEntry(factionInfoPair.first);
        if (factionEntry == nullptr || factionEntry->CanHaveReputation() == false)
            continue;
        int32 wantedOffset = GetBaseReputationForMasks(factionEntry, GetRaceMaskForAlignment(targetAlignment), classMask) - GetBaseReputationForMasks(factionEntry, wowRaceMask, classMask);
        int32 appliedOffset = 0;
        if (appliedAlignment != EQ_FACTION_ALIGNMENT_NONE && appliedWoWRace != 0)
            appliedOffset = GetBaseReputationForMasks(factionEntry, GetRaceMaskForAlignment(appliedAlignment), appliedClassMask) - GetBaseReputationForMasks(factionEntry, uint32(1) << (appliedWoWRace - 1), appliedClassMask);
        if (wantedOffset != appliedOffset)
            reputationMgr.OffsetStartingStanding(factionEntry, wantedOffset - appliedOffset);
    }
    applied->Alignment = targetAlignment;
    applied->Origin = origin;

    // The whole list again, which the client takes as it is: one standing packet per faction would show each one and print its rank change in chat
    reputationMgr.SendInitialReputations();

    // The standing and the record of it are saved together, so a crash can't leave one without the other
    CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
    reputationMgr.SaveToDB(transaction);
    transaction->Append("UPDATE `mod_everquest_character_settings` SET `eqFactionAlignment` = {}, `eqFactionWoWRace` = {} WHERE `guid` = {}", targetAlignment, origin, player->GetGUID().GetCounter());
    CharacterDatabase.CommitTransaction(transaction);
}

void EverQuestMod::GetIllusionFactionBandSteps(uint8 playerAlignment, uint8 illusionAlignment, int32& stepsTowardGoodOut, int32& stepsTowardEvilOut)
{
    // How many faction bands an illusion form steps the player toward good-baseline and evil-baseline factions, based on the gap between the player's baseline alignment and the form's alignment
    stepsTowardGoodOut = 0;
    stepsTowardEvilOut = 0;
    if (illusionAlignment == playerAlignment)
        return;
    if (playerAlignment == EQ_FACTION_ALIGNMENT_GOOD)
    {
        if (illusionAlignment == EQ_FACTION_ALIGNMENT_NEUTRAL)
            stepsTowardEvilOut = 2;
        else if (illusionAlignment == EQ_FACTION_ALIGNMENT_EVIL)
        {
            stepsTowardGoodOut = -2;
            stepsTowardEvilOut = 3;
        }
    }
    else if (playerAlignment == EQ_FACTION_ALIGNMENT_EVIL)
    {
        if (illusionAlignment == EQ_FACTION_ALIGNMENT_NEUTRAL)
            stepsTowardGoodOut = 2;
        else if (illusionAlignment == EQ_FACTION_ALIGNMENT_GOOD)
        {
            stepsTowardGoodOut = 3;
            stepsTowardEvilOut = -2;
        }
    }
    else // Neutral player
    {
        if (illusionAlignment == EQ_FACTION_ALIGNMENT_GOOD)
        {
            stepsTowardGoodOut = 2;
            stepsTowardEvilOut = -2;
        }
        else if (illusionAlignment == EQ_FACTION_ALIGNMENT_EVIL)
        {
            stepsTowardGoodOut = -2;
            stepsTowardEvilOut = 2;
        }
    }
}

void EverQuestMod::ClearTemporaryFactionStateForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    TempFactionBonusByPlayerGUID.erase(playerGUID);
    ForcedFactionReactionIDsByPlayerGUID.erase(playerGUID);
    PlayersPendingTempFactionRecalculation.erase(playerGUID);
    PlayersPendingFactionGatedQuestRefresh.erase(playerGUID);
}

void EverQuestMod::ClearTempFactionBonusForPlayer(Player* player)
{
    if (player == nullptr)
        return;
    uint32 bonusSpellID = 0;
    ObjectGuid bonusTargetCreatureGUID;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        auto bonusIter = TempFactionBonusByPlayerGUID.find(player->GetGUID());
        if (bonusIter == TempFactionBonusByPlayerGUID.end())
            return;
        bonusSpellID = bonusIter->second.SpellID;
        bonusTargetCreatureGUID = bonusIter->second.TargetCreatureGUID;
        TempFactionBonusByPlayerGUID.erase(bonusIter);
    }

    // Take the orphaned aura off before the map change (when it won't be possible)
    if (player->IsInWorld() == true)
    {
        Creature* bonusTargetCreature = ObjectAccessor::GetCreature(*player, bonusTargetCreatureGUID);
        if (bonusTargetCreature != nullptr)
            bonusTargetCreature->RemoveAurasDueToSpell(bonusSpellID, player->GetGUID());
    }

    // Recalculate on the player's own update since this can run mid-death or mid-teleport
    QueueTemporaryFactionRecalculationForPlayer(player->GetGUID());
}

bool EverQuestMod::IsPlayerFriendlyWithCreatureByReputation(Creature* creature, Player* player)
{
    FactionTemplateEntry const* factionTemplateEntry = creature->GetFactionTemplateEntry();
    if (factionTemplateEntry == nullptr)
        return false;
    FactionEntry const* factionEntry = sFactionStore.LookupEntry(factionTemplateEntry->faction);
    if (factionEntry == nullptr || factionEntry->CanHaveReputation() == false)
        return false;
    return player->GetReputationMgr().GetRank(factionEntry) >= REP_FRIENDLY;
}

void EverQuestMod::DoDefendFriendlyPlayersSearch(Creature* attacker, Player* attackedPlayer)
{
    if (ConfigFactionDefendFriendlyPlayersEnabled == false)
        return;
    if (attacker == nullptr || attackedPlayer == nullptr)
        return;

    // The zone's vertical agro limit applies to defenders too, since this is agro like any other
    float maxAgroZDistance = -1.0f;
    uint32 mapID = attackedPlayer->GetMapId();
    if (mapID >= ConfigSystemMapDBCIDMin && mapID <= ConfigSystemMapDBCIDMax)
        maxAgroZDistance = GetMaxAgroZDistanceForMap(mapID);

    std::list<Creature*> nearbyCreatures;
    Acore::AnyUnitInObjectRangeCheck check(attackedPlayer, EQ_DEFEND_PLAYERS_SEARCH_RADIUS);
    Acore::CreatureListSearcher<Acore::AnyUnitInObjectRangeCheck> searcher(attackedPlayer, nearbyCreatures, check);
    Cell::VisitObjects(attackedPlayer, searcher, EQ_DEFEND_PLAYERS_SEARCH_RADIUS);

    for (Creature* defender : nearbyCreatures)
    {
        if (defender == attacker)
            continue;

        // Both ends of the fight are checked, as the defender has to be able to reach the player it is coming to help as well as the attacker it would be engaging
        if (IsBlockedByAgroZDistance(defender, attackedPlayer, maxAgroZDistance) == true)
            continue;
        if (IsBlockedByAgroZDistance(defender, attacker, maxAgroZDistance) == true)
            continue;
        auto factionIter = FactionsByFactionTemplateID.find(defender->GetFaction());
        if (factionIter == FactionsByFactionTemplateID.end() || factionIter->second.WillDefendFriendlyPlayers == false)
            continue;
        if (defender->IsPet() == true || defender->IsControlledByPlayer() == true)
            continue;
        if (defender->GetReactionTo(attackedPlayer) < REP_FRIENDLY && IsPlayerFriendlyWithCreatureByReputation(defender, attackedPlayer) == false)
            continue;
        if (defender->IsInCombatWith(attacker) == true)
            continue;
        if (defender->IsValidAttackTarget(attacker) == false)
        {
            // Creature-vs-creature combat is only valid when the factions are hostile
            uint32 defendCombatFactionTemplateID = factionIter->second.DefendCombatFactionTemplateID;
            uint32 originalFactionTemplateID = defender->GetFaction();
            if (defendCombatFactionTemplateID == 0 || originalFactionTemplateID == defendCombatFactionTemplateID)
                continue;
            defender->SetFaction(defendCombatFactionTemplateID);
            if (defender->IsValidAttackTarget(attacker) == false)
            {
                defender->SetFaction(originalFactionTemplateID);
                continue;
            }
        }
        defender->EngageWithTarget(attacker);
    }
}

void EverQuestMod::UpdateCreatureDefendFactionRestore(Creature* creature)
{
    if (DefendCombatFactionTemplateIDs.empty() == true)
        return;
    if (creature->IsInCombat() == true)
        return;
    if (DefendCombatFactionTemplateIDs.find(creature->GetFaction()) == DefendCombatFactionTemplateIDs.end())
        return;
    creature->SetFaction(creature->GetCreatureTemplate()->faction);
}

void EverQuestMod::UpdateCreatureDefendFriendlyPlayers(Creature* creature, uint32 diff)
{
    if (ConfigFactionDefendFriendlyPlayersEnabled == false)
        return;
    if (creature == nullptr || FactionsByFactionTemplateID.empty() == true)
        return;

    auto factionIter = FactionsByFactionTemplateID.find(creature->GetFaction());
    bool eligible = factionIter != FactionsByFactionTemplateID.end() && factionIter->second.DefendersWillAttackToDefendPlayer == true &&
        creature->IsAlive() == true && creature->IsInCombat() == true &&
        creature->IsPet() == false && creature->IsControlledByPlayer() == false;
    Player* attackedPlayer = nullptr;
    if (eligible == true)
    {
        Unit* victim = creature->GetVictim();
        if (victim != nullptr && victim->IsAlive() == true)
            attackedPlayer = victim->ToPlayer();
    }
    if (attackedPlayer == nullptr)
    {
        RemoveCreatureDefendPlayerWatchState(creature);
        return;
    }

    EverQuestCreatureDefendPlayerWatchState* state = creature->CustomData.GetDefault<EverQuestCreatureDefendPlayerWatchState>(EQ_CREATURE_CUSTOMDATA_DEFENDPLAYERWATCH);
    if (state->RecheckTimerMS <= diff)
    {
        DoDefendFriendlyPlayersSearch(creature, attackedPlayer);
        state->RecheckTimerMS = EQ_DEFEND_PLAYERS_CHECK_MS;
    }
    else
        state->RecheckTimerMS -= diff;
}

void EverQuestMod::RemoveCreatureDefendPlayerWatchState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_DEFENDPLAYERWATCH);
}
