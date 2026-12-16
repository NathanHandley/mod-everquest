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

// Creature emotes and the text they speak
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

void EverQuestMod::LoadCreatureEmoteData()
{
    CreatureEmotesByCreatureTemplateID.clear();

    QueryResult queryResult = WorldDatabase.Query("SELECT CreatureTemplateID, EventType, EmoteType, ChancePct, Param1, Param2, EmoteText FROM mod_everquest_creature_emote ORDER BY CreatureTemplateID, ID;");
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint32 creatureTemplateID = fields[0].Get<uint32>();
            EverQuestCreatureEmote emote;
            emote.EventType = fields[1].Get<uint8>();
            emote.EmoteType = fields[2].Get<uint8>();
            emote.ChancePct = fields[3].Get<float>();
            emote.Param1 = fields[4].Get<int32>();
            emote.Param2 = fields[5].Get<int32>();
            emote.EmoteText = fields[6].Get<string>();
            CreatureEmotesByCreatureTemplateID[creatureTemplateID].push_back(emote);
        } while (queryResult->NextRow());
    }
}

void ReplaceAllInString(string& subject, const string& token, const string& replacement)
{
    size_t tokenPosition = subject.find(token);
    while (tokenPosition != string::npos)
    {
        subject.replace(tokenPosition, token.length(), replacement);
        tokenPosition = subject.find(token, tokenPosition + replacement.length());
    }
}

string GetRaceNameForPlayerRaceID(uint8 raceID)
{
    switch (raceID)
    {
        case 1: return "Human";
        case 2: return "Orc";
        case 3: return "Dwarf";
        case 4: return "Night Elf";
        case 5: return "Undead";
        case 6: return "Tauren";
        case 7: return "Gnome";
        case 8: return "Troll";
        case 10: return "Blood Elf";
        case 11: return "Draenei";
        default: return "race";
    }
}

// Substitution tokens and no-target fallbacks do the same as TAKP's NPC::DoNPCEmote.
// The 'M' tokens describe the speaking creature, the others describe the target (nearly always a player)
// TODO: Consider preprocessing this to minimumize runtime performance cost
string EverQuestMod::FormatCreatureEmoteText(Creature* creature, Unit* target, const string& text)
{
    string formattedText = text;

    // Note: $MRP must replace before $MR, and $RP before $R, since the short tokens are prefixes of the long ones
    ReplaceAllInString(formattedText, "$MN", creature->GetName());
    ReplaceAllInString(formattedText, "$MRP", "creatures");
    ReplaceAllInString(formattedText, "$MR", "creature");
    ReplaceAllInString(formattedText, "$MC", "creature");
    if (target != nullptr && target->IsPlayer() == true)
    {
        Player* targetPlayer = target->ToPlayer();
        ReplaceAllInString(formattedText, "$N", targetPlayer->GetName());
        ReplaceAllInString(formattedText, "$RP", GetRaceNameForPlayerRaceID(targetPlayer->getRace()) + "s");
        ReplaceAllInString(formattedText, "$R", GetRaceNameForPlayerRaceID(targetPlayer->getRace()));
        // Drop the ' (WAR)' style abbreviation suffix from the class name since that looks funny
        // MW-DEV stage 5b (chunk 5b.2): a Norrath Primary's own name, never its stand-in byte's class map base (GetDisplayPrimaryEQClassForPlayer)
        string eqClassName = GetEQClassStringFromID(GetDisplayPrimaryEQClassForPlayer(targetPlayer));
        size_t abbreviationPosition = eqClassName.find(" (");
        if (abbreviationPosition != string::npos)
            eqClassName = eqClassName.substr(0, abbreviationPosition);
        if (eqClassName.length() == 0)
            eqClassName = "class";
        ReplaceAllInString(formattedText, "$C", eqClassName);
    }
    else
    {
        ReplaceAllInString(formattedText, "$N", "foe");
        ReplaceAllInString(formattedText, "$RP", "races");
        ReplaceAllInString(formattedText, "$R", "race");
        ReplaceAllInString(formattedText, "$C", "class");
    }
    return formattedText;
}

// EQ shouts reach the entire zone, so deliver them to every player on the map instead of using range-limited chat
void EverQuestMod::SendCreatureChatToAllPlayersOnMap(Creature* creature, ChatMsg chatMsg, const string& text)
{
    Map::PlayerList const& mapPlayers = creature->GetMap()->GetPlayers();
    for (Map::PlayerList::const_iterator playerIter = mapPlayers.begin(); playerIter != mapPlayers.end(); ++playerIter)
    {
        Player* mapPlayer = playerIter->GetSource();
        if (mapPlayer == nullptr || mapPlayer->IsInWorld() == false)
            continue;
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, chatMsg, LANG_UNIVERSAL, creature, mapPlayer, text);
        mapPlayer->SendDirectMessage(&data);
    }
}

void EverQuestMod::EmitCreatureEmote(Creature* creature, const EverQuestCreatureEmote& emote, Unit* target)
{
    string formattedText = FormatCreatureEmoteText(creature, target, emote.EmoteText);

    // Some emotes need the name added since in WoW they won't automatically append it
    bool isInvisibleTrigger = (creature->GetCreatureTemplate()->flags_extra & CREATURE_FLAG_EXTRA_TRIGGER) != 0;
    switch (emote.EmoteType)
    {
        case EQ_CREATURE_EMOTE_TYPE_EMOTE:
        {
            creature->TextEmote(creature->GetName() + " " + formattedText, target);
        } break;
        case EQ_CREATURE_EMOTE_TYPE_SHOUT:
        {
            if (isInvisibleTrigger == true)
                SendCreatureChatToAllPlayersOnMap(creature, CHAT_MSG_MONSTER_EMOTE, creature->GetName() + " shouts, '" + formattedText + "'");
            else
                SendCreatureChatToAllPlayersOnMap(creature, CHAT_MSG_MONSTER_YELL, formattedText);
        } break;
        case EQ_CREATURE_EMOTE_TYPE_PROXIMITY:
        {
            creature->TextEmote(formattedText, target);
        } break;
        default:
        {
            if (isInvisibleTrigger == true)
                creature->TextEmote(creature->GetName() + " says, '" + formattedText + "'", target);
            else
                creature->Say(formattedText, LANG_UNIVERSAL, target);
        } break;
    }
}

// This is like TAKP's NPC::GetNPCEmote
bool EverQuestMod::DoCreatureEmoteEvent(Creature* creature, uint8 emoteEventType, Unit* target)
{
    if (ConfigCreatureEmotesEnabled == false)
        return false;
    if (creature == nullptr)
        return false;
    unordered_map<uint32, vector<EverQuestCreatureEmote>>::const_iterator emoteIter = CreatureEmotesByCreatureTemplateID.find(creature->GetEntry());
    if (emoteIter == CreatureEmotesByCreatureTemplateID.end())
        return false;

    vector<const EverQuestCreatureEmote*> matchingEmotes;
    for (const EverQuestCreatureEmote& emote : emoteIter->second)
        if (emote.EventType == emoteEventType)
            matchingEmotes.push_back(&emote);
    if (matchingEmotes.empty() == true)
        return false;

    const EverQuestCreatureEmote* chosenEmote = matchingEmotes[urand(0, matchingEmotes.size() - 1)];
    if (chosenEmote->ChancePct < 100 && roll_chance_f(chosenEmote->ChancePct) == false)
        return false;
    EmitCreatureEmote(creature, *chosenEmote, target);
    return true;
}

// Only creatures with spawn, timer, or proximity emote lines get tick state
void EverQuestMod::SetupCreatureEmoteState(Creature* creature)
{
    if (ConfigCreatureEmotesEnabled == false)
        return;
    unordered_map<uint32, vector<EverQuestCreatureEmote>>::const_iterator emoteIter = CreatureEmotesByCreatureTemplateID.find(creature->GetEntry());
    if (emoteIter == CreatureEmotesByCreatureTemplateID.end())
        return;

    bool hasOnSpawnEmote = false;
    bool hasRandomTimerEmote = false;
    bool hasProximityEmote = false;
    uint32 randomTimerMinMS = 0;
    uint32 randomTimerMaxMS = 0;
    for (const EverQuestCreatureEmote& emote : emoteIter->second)
    {
        if (emote.EventType == EQ_CREATURE_EMOTE_EVENT_ONSPAWN)
            hasOnSpawnEmote = true;
        else if (emote.EventType == EQ_CREATURE_EMOTE_EVENT_RANDOMTIMER)
        {
            hasRandomTimerEmote = true;
            randomTimerMinMS = (uint32)emote.Param1;
            randomTimerMaxMS = (uint32)emote.Param2;
        }
        else if (emote.EventType == EQ_CREATURE_EMOTE_EVENT_PROXIMITY)
            hasProximityEmote = true;
    }
    if (hasOnSpawnEmote == false && hasRandomTimerEmote == false && hasProximityEmote == false)
        return;

    EverQuestCreatureEmoteState* state = creature->CustomData.GetDefault<EverQuestCreatureEmoteState>(EQ_CREATURE_CUSTOMDATA_EMOTE);
    state->WasAlive = creature->IsAlive();
    state->RandomTimerRemainingMS = 0;
    state->ProximityCheckRemainingMS = 0;
    state->ProximityCooldownRemainingMS = 0;
    if (hasRandomTimerEmote == true)
    {
        if (randomTimerMaxMS < randomTimerMinMS)
            randomTimerMaxMS = randomTimerMinMS;
        state->RandomTimerRemainingMS = urand(randomTimerMinMS, randomTimerMaxMS);
    }
    if (hasProximityEmote == true)
        state->ProximityCheckRemainingMS = EQ_CREATURE_EMOTE_PROXIMITY_CHECK_MS;
    if (state->WasAlive == true)
        DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONSPAWN, nullptr);
}

void EverQuestMod::RemoveCreatureEmoteState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_EMOTE);
}

void EverQuestMod::UpdateCreatureEmotes(Creature* creature, uint32 diff)
{
    if (creature == nullptr)
        return;
    if (ConfigCreatureEmotesEnabled == false)
        return;
    EverQuestCreatureEmoteState* state = creature->CustomData.Get<EverQuestCreatureEmoteState>(EQ_CREATURE_CUSTOMDATA_EMOTE);
    if (state == nullptr)
        return;

    // Normal respawns and kill-spawn 'respawnself' never pass back through OnCreatureAddWorld, so catch the dead-to-alive transition here for the OnSpawn emote
    bool isAlive = creature->IsAlive();
    if (isAlive == true && state->WasAlive == false)
        DoCreatureEmoteEvent(creature, EQ_CREATURE_EMOTE_EVENT_ONSPAWN, nullptr);
    state->WasAlive = isAlive;
    if (isAlive == false)
        return;
    if (ConfigCreatureEmotesAmbientEnabled == false)
        return;
    if (creature->IsInCombat() == true)
        return;

    // Timed roamer utterances
    if (state->RandomTimerRemainingMS > 0)
    {
        if (state->RandomTimerRemainingMS > diff)
            state->RandomTimerRemainingMS -= diff;
        else
        {
            uint32 nextTimerMinMS = 0;
            uint32 nextTimerMaxMS = 0;
            unordered_map<uint32, vector<EverQuestCreatureEmote>>::const_iterator emoteIter = CreatureEmotesByCreatureTemplateID.find(creature->GetEntry());
            if (emoteIter != CreatureEmotesByCreatureTemplateID.end())
            {
                vector<const EverQuestCreatureEmote*> timerEmotes;
                for (const EverQuestCreatureEmote& emote : emoteIter->second)
                    if (emote.EventType == EQ_CREATURE_EMOTE_EVENT_RANDOMTIMER)
                        timerEmotes.push_back(&emote);
                if (timerEmotes.empty() == false)
                {
                    const EverQuestCreatureEmote* chosenEmote = timerEmotes[urand(0, timerEmotes.size() - 1)];
                    if (chosenEmote->ChancePct >= 100 || roll_chance_f(chosenEmote->ChancePct) == true)
                        EmitCreatureEmote(creature, *chosenEmote, nullptr);
                    nextTimerMinMS = (uint32)chosenEmote->Param1;
                    nextTimerMaxMS = (uint32)chosenEmote->Param2;
                }
            }
            if (nextTimerMaxMS < nextTimerMinMS)
                nextTimerMaxMS = nextTimerMinMS;
            if (nextTimerMinMS == 0 && nextTimerMaxMS == 0)
                return;
            state->RandomTimerRemainingMS = urand(nextTimerMinMS, nextTimerMaxMS);
        }
    }

    // Proximity speech (when you walk up to them)
    if (state->ProximityCheckRemainingMS > 0)
    {
        if (state->ProximityCooldownRemainingMS > 0)
        {
            if (state->ProximityCooldownRemainingMS > diff)
                state->ProximityCooldownRemainingMS -= diff;
            else
                state->ProximityCooldownRemainingMS = 0;
        }
        if (state->ProximityCheckRemainingMS > diff)
            state->ProximityCheckRemainingMS -= diff;
        else
        {
            state->ProximityCheckRemainingMS = EQ_CREATURE_EMOTE_PROXIMITY_CHECK_MS;
            if (state->ProximityCooldownRemainingMS == 0)
            {
                unordered_map<uint32, vector<EverQuestCreatureEmote>>::const_iterator emoteIter = CreatureEmotesByCreatureTemplateID.find(creature->GetEntry());
                if (emoteIter != CreatureEmotesByCreatureTemplateID.end())
                {
                    vector<const EverQuestCreatureEmote*> proximityEmotes;
                    for (const EverQuestCreatureEmote& emote : emoteIter->second)
                        if (emote.EventType == EQ_CREATURE_EMOTE_EVENT_PROXIMITY)
                            proximityEmotes.push_back(&emote);
                    if (proximityEmotes.empty() == false)
                    {
                        const EverQuestCreatureEmote* chosenEmote = proximityEmotes[urand(0, proximityEmotes.size() - 1)];
                        Player* nearbyPlayer = creature->SelectNearestPlayer((float)chosenEmote->Param1);
                        if (nearbyPlayer != nullptr && nearbyPlayer->IsAlive() == true && nearbyPlayer->IsGameMaster() == false)
                        {
                            if (chosenEmote->ChancePct >= 100 || roll_chance_f(chosenEmote->ChancePct) == true)
                                EmitCreatureEmote(creature, *chosenEmote, nearbyPlayer);
                            uint32 cooldownMS = (uint32)chosenEmote->Param2;
                            if (cooldownMS < EQ_CREATURE_EMOTE_PROXIMITY_MIN_COOLDOWN_MS)
                                cooldownMS = EQ_CREATURE_EMOTE_PROXIMITY_MIN_COOLDOWN_MS;
                            EverQuestCreatureEmoteState* stateAfterEmote = creature->CustomData.Get<EverQuestCreatureEmoteState>(EQ_CREATURE_CUSTOMDATA_EMOTE);
                            if (stateAfterEmote != nullptr)
                                stateAfterEmote->ProximityCooldownRemainingMS = cooldownMS;
                        }
                    }
                }
            }
        }
    }
}
