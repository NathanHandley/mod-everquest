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

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_MetaMechanics.h"
#include "Chat.h"
#include "ScriptMgr.h"
#include "CommandScript.h"
#include "Log.h"
#include "MWClasses.h"
#include "MWWorlds.h"
#include "Player.h"
#include "boost/algorithm/string.hpp"

#include <cctype>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

using namespace Acore::ChatCommands;
using namespace std;

// Splits the command argument string on spaces.  strtok is avoided because it keeps its scan position in a process-wide static on glibc and
// writes terminators into the buffer it is handed, which here is the argument string owned by the command dispatcher
static std::vector<std::string> SplitCommandArgs(const char* args, size_t maxTokens)
{
    std::vector<std::string> tokens;
    if (args == nullptr || maxTokens == 0)
        return tokens;
    std::string currentToken;
    for (const char* cursor = args; *cursor != '\0'; ++cursor)
    {
        if (*cursor != ' ')
        {
            currentToken.push_back(*cursor);
            continue;
        }
        if (currentToken.empty() == true)
            continue;
        tokens.push_back(currentToken);
        currentToken.clear();
        if (tokens.size() >= maxTokens)
            return tokens;
    }
    if (currentToken.empty() == false)
        tokens.push_back(currentToken);
    return tokens;
}

static std::string GetFirstCommandArg(const char* args)
{
    std::vector<std::string> tokens = SplitCommandArgs(args, 1);
    return tokens.empty() == true ? std::string() : tokens[0];
}

static std::string RoundVal(float value, int precision)
{
    // Scale, round, and scale back
    float scale = 100000.0f;
    float roundedValue;
    if (value < std::numeric_limits<float>::epsilon() && value > -std::numeric_limits<float>::epsilon())
        roundedValue = 0;
    else
        roundedValue = std::round((value + std::numeric_limits<float>::epsilon()) * scale) / scale;

    std::ostringstream stream;
    stream << std::fixed << std::setprecision(precision) << roundedValue;
    return stream.str();
}


static string GetEligibleSecondClassListForPlayer(Player* player)
{
    std::string list = "none";
    for (uint8 eqClassID = EQ_EQCLASS_WARRIOR; eqClassID <= EQ_EQCLASS_HIGHEST_ID; ++eqClassID)
    {
        // The class map's list, or the class matrix for a character with its roles and alignment set (MW-DEV stage 2b).  MW-DEV stage 5b (chunk 5b.2): the
        // WoW Primary's list, none for a Primary of another world (GetSecondaryListWOWClassIDForPlayer), never the stand-in byte's
        if (EverQuest->IsEQClassEligibleSecondaryForPlayer(player, EverQuest->GetSecondaryListWOWClassIDForPlayer(player), eqClassID) == true)
        {
            list.append(", ");
            list.append(GetEQClassCommandNameFromID(eqClassID));
        }
    }
    return list;
}

class EverQuest_CommandScript : public CommandScript
{
public:
    EverQuest_CommandScript() : CommandScript("EverQuest_CommandScript") { }

    ChatCommandTable GetCommands() const
    {
        static ChatCommandTable classCommandTable =
        {
            { "change",      HandleMultiClassChangeClass,       SEC_PLAYER, Console::No },
            { "info",        HandleMultiClassInfo,              SEC_PLAYER, Console::No },
            { "uiinfo",      HandleMultiClassUIInfo,            SEC_PLAYER, Console::No },
            { "poolspend",   HandleBonusPoolSpend,              SEC_PLAYER, Console::No },   // POOL-KEEP: as on Live, no UI
            { "pool",        HandleBonusPoolShow,               SEC_PLAYER, Console::No },   // POOL-KEEP: the balance, nothing spent
        };

        static ChatCommandTable adventurerCommandTable =
        {
            { "info",    HandleAdventurerInfo,    SEC_GAMEMASTER, Console::No },
            { "restore", HandleAdventurerRestore, SEC_GAMEMASTER, Console::No },
        };

        // Research 34 spec 10.4 (34-A3): the EverQuest AA proof tools, security 2 (the core logs GM commands).  C1: state and check
        static ChatCommandTable eqaaCommandTable =
        {
            { "state", HandleEQAAStateCommand, SEC_GAMEMASTER, Console::No },
            { "check", HandleEQAACheckCommand, SEC_GAMEMASTER, Console::Yes },  // No character needed, so the console can run it too
            // C2: earning
            { "grant", HandleEQAAGrantCommand, SEC_GAMEMASTER, Console::No },
            { "xp", HandleEQAAXPCommand, SEC_GAMEMASTER, Console::No },
            { "levelsync", HandleEQAALevelSyncCommand, SEC_GAMEMASTER, Console::No },
            // C3: buying and resets
            { "learn", HandleEQAALearnCommand, SEC_GAMEMASTER, Console::No },
            { "reset", HandleEQAAResetCommand, SEC_GAMEMASTER, Console::No },
            { "resetprice", HandleEQAAResetPriceCommand, SEC_GAMEMASTER, Console::No },
            // 34-A4: the focus lookup for one spell, item and AA
            { "focus", HandleEQAAFocusCommand, SEC_GAMEMASTER, Console::No },
            { "script", HandleEQAAScriptCommand, SEC_GAMEMASTER, Console::No },
            { "crit", HandleEQAACritCommand, SEC_GAMEMASTER, Console::No },
            { "song", HandleEQAASongCommand, SEC_GAMEMASTER, Console::No },
        };

        static ChatCommandTable trackCommandTable =
        {
            { "list",  HandleTrackList,  SEC_PLAYER, Console::No },
            { "start", HandleTrackStart, SEC_PLAYER, Console::No },
            { "stop",  HandleTrackStop,  SEC_PLAYER, Console::No },
        };

        static ChatCommandTable commandTable =
        {
            { "eqgps",  HandleEQGPSCommand,                     SEC_PLAYER, Console::No },
            { "eqface", HandleEQFaceCommand,                    SEC_PLAYER, Console::No },
            { "eqmovecast", HandleEQMoveCastCommand,            SEC_PLAYER, Console::No },
            { "eqhorseinertia", HandleEQHorseInertiaCommand,    SEC_PLAYER, Console::No },
            { "eqshowbardpulse", HandleEQShowBardPulseCommand,  SEC_PLAYER, Console::No },
            { "eqhidewowgear", HandleEQHideWoWGearCommand,      SEC_PLAYER, Console::No },
            { "eqdungeonmode", HandleEQDungeonModeCommand,      SEC_PLAYER, Console::No },
            { "eqhailwindow", HandleEQHailWindowCommand,        SEC_PLAYER, Console::No },
            { "eqdispelmessage", HandleEQDispelMessageCommand,  SEC_PLAYER, Console::No },
            { "eqmezbreakmessage", HandleEQMezBreakMessageCommand, SEC_PLAYER, Console::No },
            { "eqoptions", HandleEQOptionsCommand,              SEC_PLAYER, Console::No },
            { "eqlightsource", HandleEQLightSourceCommand,      SEC_PLAYER, Console::No },
            { "eqdruidform", HandleEQDruidFormCommand,          SEC_PLAYER, Console::No },
            { "eqauctionfilter", HandleEQAuctionFilterCommand,  SEC_PLAYER, Console::No },
            { "eqmentorship", HandleEQMentorshipCommand,        SEC_PLAYER, Console::No },
            { "eqtether", HandleEQTetherCommand,                SEC_PLAYER, Console::No },
            { "eqdiscipline", HandleEQDisciplineCommand,        SEC_PLAYER, Console::No },
            { "eqpethold", HandleEQPetHoldCommand,              SEC_PLAYER, Console::No },   // T1555: "/pet hold"
            { "eqidentitylook", HandleEQIdentityLookCommand,    SEC_GAMEMASTER, Console::No },
            { "class",  classCommandTable                                               },
            { "track",  trackCommandTable                                               },
            { "eqadventurer", adventurerCommandTable                                    },
            { "eqaa",   eqaaCommandTable                                                },
            { "eqmeta", HandleEQMetaCommand,                    SEC_GAMEMASTER, Console::No },
            { "eqskill", HandleEQSkillCommand,                  SEC_GAMEMASTER, Console::No },
        };

        return commandTable;
    }

    static Player* GetConnectedAdventurerTarget(ChatHandler* handler, Optional<PlayerIdentifier>& target)
    {
        if (!target)
            target = PlayerIdentifier::FromTargetOrSelf(handler);
        if (!target)
        {
            handler->SendSysMessage("No character was named, and nothing is selected.");
            return nullptr;
        }
        if (target->IsConnected() == false)
        {
            handler->PSendSysMessage("{} is not online. This command only works on a character that is logged in.", target->GetName());
            return nullptr;
        }
        return target->GetConnectedPlayer();
    }

    // 29-E2c (Lane Two's rig case P-I5): .eqidentitylook [name] prints the EverQuest identity the Ability Link apparition of an EverQuest partner spell
    // would wear, from the very resolve the Norrath handler's ApparitionDisplay and BuildApparitionMirrorData use (TryResolveEQIdentityForApparition,
    // slot 0xFF: a class slot only adds the test that it holds an EverQuest class), so it cannot disagree with them.  Memory only
    static bool HandleEQIdentityLookCommand(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        EverQuestApparitionIdentity identity;
        std::string reason;
        if (EverQuest->TryResolveEQIdentityForApparition(targetPlayer, 0xFF, identity, &reason) == false)
        {
            handler->PSendSysMessage("{}: none: {}", targetPlayer->GetName(), reason);
            return true;
        }
        std::string source = identity.FromGuise == false ? std::string("eqRace") :
            "guise (item " + std::to_string(identity.GuiseItemID) + ", form spell " + std::to_string(identity.GuiseFormSpellID) + ")";
        handler->PSendSysMessage("{}: race {}, native gender {}, display {}, scale {:.3f}, source {}", targetPlayer->GetName(), identity.EQRaceID,
            uint32(identity.NativeGender), identity.Character->DisplayID, identity.Character->Scale, source);
        return true;
    }

    // Research 38-P (PLAN-38P I): .eqskill [name] prints each EverQuest combat skill passive (Block Body, Riposte, Double Attack, Safe Fall) as the rolls
    // read it now: the spell known and on, the value with the class and held level that gave it, the chance, the AA terms and the Safe Fall yards.  Read-only
    static bool HandleEQSkillCommand(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuest->BuildCombatSkillPassiveLines(targetPlayer, lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    // Research 34 spec 10.4 (34-A3): .eqaa state [name] prints the character's EverQuest AA state per EverQuest class (what is stored, its slot and
    // levels).  Memory only; the world thread
    static bool HandleEQAAStateCommand(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->BuildStateLines(targetPlayer, lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    // 34-A4 (research 34 D1628): .eqaa focus <spell id> [name] prints, per focus type, the best worn item focus, the best AA focus and the answer under
    // the rule in use (EQ_AA_FOCUS_ADDS_TO_ITEM_FOCUS) for that spell cast by the character.  Memory only; the world thread.  Each line also at INFO
    static bool HandleEQAAFocusCommand(ChatHandler* handler, uint32 spellID, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->BuildFocusLines(targetPlayer, spellID, lines);
        for (std::string const& line : lines)
        {
            handler->SendSysMessage(line);
            LOG_INFO(EQ_AA_LOG_CATEGORY, ".eqaa focus: {}", line);
        }
        return true;
    }

    // 34-A5 (D1629): .eqaa script [name]: the catalog's handled and not-yet-available script abilities, the character's script values and its
    // regeneration ticks this login.  Each line is also logged at INFO (module.everquest.aa)
    // 34-A5 group B: .eqaa crit <spell> [name]: the spell's crit chance for the character, from the core's SpellDoneCritChance.  Logged at INFO too
    static bool HandleEQAACritCommand(ChatHandler* handler, uint32 spellID, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->BuildCritLines(targetPlayer, spellID, lines);
        for (std::string const& line : lines)
        {
            handler->SendSysMessage(line);
            LOG_INFO(EQ_AA_LOG_CATEGORY, ".eqaa crit: {}", line);
        }
        return true;
    }

    // 34-A5 group D: .eqaa song <spell> [name]: the spell's song boost, area radius and Jam Fest levels for the character, and the same for what
    // its pulses cast.  Logged at INFO too
    static bool HandleEQAASongCommand(ChatHandler* handler, uint32 spellID, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->BuildSongLines(targetPlayer, spellID, lines);
        for (std::string const& line : lines)
        {
            handler->SendSysMessage(line);
            LOG_INFO(EQ_AA_LOG_CATEGORY, ".eqaa song: {}", line);
        }
        return true;
    }

    // Research 36-X3: .eqmeta shows the Meta keystone mechanics: the registry, what the selected character (or the GM) holds, and this login's counters.
    // Each line is also logged at INFO (module.everquest.meta)
    static bool HandleEQMetaCommand(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = nullptr;
        if (target.has_value() == true)
            targetPlayer = target->GetConnectedPlayer();
        if (targetPlayer == nullptr)
            targetPlayer = handler->getSelectedPlayerOrSelf();
        std::vector<std::string> lines;
        EverQuestMeta->BuildStateLines(targetPlayer, lines);
        for (std::string const& line : lines)
        {
            handler->SendSysMessage(line);
            LOG_INFO(EQ_META_LOG_CATEGORY, ".eqmeta: {}", line);
        }
        return true;
    }

    static bool HandleEQAAScriptCommand(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->BuildScriptLines(targetPlayer, lines);
        for (std::string const& line : lines)
        {
            handler->SendSysMessage(line);
            LOG_INFO(EQ_AA_LOG_CATEGORY, ".eqaa script: {}", line);
        }
        return true;
    }

    // Research 34 spec 10.4 (34-A3): .eqaa check runs the catalog report: whether AA is on and why not, the validator's rules (section 6a.6), the
    // findings (P-D4), and the records whose ranks exceed their points.  Each line is also logged at INFO (module.everquest.aa)
    static bool HandleEQAACheckCommand(ChatHandler* handler)
    {
        std::vector<std::string> lines;
        EverQuestAA->BuildCheckLines(lines);
        for (std::string const& line : lines)
        {
            handler->SendSysMessage(line);
            LOG_INFO(EQ_AA_LOG_CATEGORY, ".eqaa check: {}", line);
        }
        return true;
    }

    // Research 34 spec 10.4 (34-A3 C2): .eqaa grant <eqclass> <points> on the selected character (or the GM's own): into gm_points, negative takes
    // points away; written at once
    static bool HandleEQAAGrantCommand(ChatHandler* handler, uint32 eqClass, int32 points)
    {
        Optional<PlayerIdentifier> target;
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->GMGrantPoints(targetPlayer, uint8(std::min<uint32>(eqClass, 255)), points, lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    // Research 34 spec 10.4 (34-A3 C2): .eqaa xp <eqclass> <amount> on the selected character (or the GM's own): the amount credited as a gain at the
    // top would be (the same tests, WillCreditAA; the class must be seated)
    static bool HandleEQAAXPCommand(ChatHandler* handler, uint32 eqClass, uint32 amount)
    {
        Optional<PlayerIdentifier> target;
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->GMCreditExperience(targetPlayer, uint8(std::min<uint32>(eqClass, 255)), amount, lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    // Research 34 spec 10.4 (34-A3 C2): .eqaa levelsync [name] runs the level-point sync now and prints what it paid
    static bool HandleEQAALevelSyncCommand(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        if (EverQuestAA->IsActive() == false)
        {
            handler->PSendSysMessage("EverQuest AA is off: {}", EverQuestAA->GetOffReason());
            return true;
        }
        uint32 paid = EverQuestAA->SyncAALevelPoints(targetPlayer, ".eqaa levelsync");
        handler->PSendSysMessage("{}: the level-point sync paid {} points", targetPlayer->GetName(), paid);
        return true;
    }

    // Research 34 spec 10.4 (34-A3 C3): .eqaa learn <eqclass> <aa> [rank] [force] on the selected character (or the GM's own): the ranks from the
    // next one up to rank (default the next) as one set, by the buy rules (D1981) unless force
    static bool HandleEQAALearnCommand(ChatHandler* handler, uint32 eqClass, uint32 aaID, Tail rest)
    {
        Optional<PlayerIdentifier> target;
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        uint32 toRank = 0;
        bool force = false;
        std::string restText(rest);
        std::istringstream restStream(restText);
        std::string token;
        while (restStream >> token)
        {
            if (token == "force")
                force = true;
            else if (token.find_first_not_of("0123456789") == std::string::npos && token.size() <= 3)
                toRank = uint32(std::stoul(token));
            else
            {
                handler->SendSysMessage("Usage: .eqaa learn <eqclass> <aa> [rank] [force]");
                return true;
            }
        }
        std::vector<std::string> lines;
        EverQuestAA->GMLearn(targetPlayer, uint8(std::min<uint32>(eqClass, 255)), uint16(std::min<uint32>(aaID, 0xFFFF)), uint8(std::min<uint32>(toRank, 255)), force, lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    // Research 34 spec 10.4 (34-A3 C3): .eqaa reset <eqclass>: free (D1863), every rank of that class removed
    static bool HandleEQAAResetCommand(ChatHandler* handler, uint32 eqClass)
    {
        Optional<PlayerIdentifier> target;
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->GMResetRanks(targetPlayer, uint8(std::min<uint32>(eqClass, 255)), lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    // Research 34 spec 10.4 (34-A3 C3): .eqaa resetprice <eqclass> [cost time]: the next paid reset's price; with both, the stored pair is set first
    static bool HandleEQAAResetPriceCommand(ChatHandler* handler, uint32 eqClass, Optional<uint32> cost, Optional<uint32> resetTime)
    {
        Optional<PlayerIdentifier> target;
        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;
        std::vector<std::string> lines;
        EverQuestAA->GMResetPrice(targetPlayer, uint8(std::min<uint32>(eqClass, 255)), cost, resetTime, lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    static bool HandleAdventurerInfo(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        if (EverQuest->IsEnabled == false)
        {
            handler->SendSysMessage("The EverQuest module is disabled.");
            return true;
        }

        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;

        handler->PSendSysMessage("=== EverQuest Adventurer: {} ===", targetPlayer->GetName());
        handler->PSendSysMessage("Buff currently held: {}", EverQuest->IsPlayerDisqualifiedFromAdventurer(targetPlayer) == false ? "yes" : "no");

        EverQuestAdventurerLossSnapshot snapshot;
        if (EverQuest->TryGetAdventurerLevelSnapshotForPlayerGUID(targetPlayer->GetGUID().GetCounter(), snapshot) == false)
        {
            handler->SendSysMessage("No recorded loss for this character, so a restore would leave its levels alone.");
            return true;
        }

        handler->PSendSysMessage("Lost the buff at unix time {}, while playing {}.", snapshot.LossTimestamp, GetEQClassStringFromID(snapshot.LossSecondaryClass));
        handler->SendSysMessage("Levels at the time of the loss, against the levels now:");

        // The levels now are the class records' (GetClassLevelsByClassForPlayer: a pre-rewrite profile never brought over shows its own, read only);
        // whether a restore changes one is the restore's own rule (MW-DEV stage 8 chunk 8.7: the active Primary and Secondary and the held classes; never
        // None, the Bonus, or a class not held)
        map<uint8, uint8> currentLevelsByEQClass = EverQuest->GetClassLevelsByClassForPlayer(targetPlayer);
        for (uint8 eqClassID = EQ_EQCLASS_NONE; eqClassID <= EQ_EQCLASS_HIGHEST_ID; eqClassID++)
        {
            uint8 snapshotLevel = snapshot.LevelsByEQClass[eqClassID];
            auto currentLevelIter = currentLevelsByEQClass.find(eqClassID);
            uint8 currentLevel = (currentLevelIter == currentLevelsByEQClass.end()) ? 0 : currentLevelIter->second;
            if (snapshotLevel == 0 && currentLevel == 0)
                continue;
            std::string marker;
            if (snapshotLevel != 0)
            {
                uint8 restoreCurrentLevel = 0;
                std::string reason;
                EverQuestAdventurerLevelAction action = EverQuest->GetAdventurerRestoreLevelActionForPlayer(targetPlayer, eqClassID, snapshotLevel, restoreCurrentLevel, reason);
                if (action == EQ_ADVENTURER_LEVEL_PRIMARY || action == EQ_ADVENTURER_LEVEL_SECONDARY || action == EQ_ADVENTURER_LEVEL_HELD)
                    marker = "  <- a restore would change this";
                else if (action == EQ_ADVENTURER_LEVEL_NOTE && snapshotLevel != currentLevel)
                    marker = "  (a restore leaves this: " + reason + ")";
            }
            handler->PSendSysMessage("  {}: was {}, now {}{}", eqClassID == EQ_EQCLASS_NONE ? std::string("None") : GetEQClassStringFromID(eqClassID), uint32(snapshotLevel),
                uint32(currentLevel), marker);
        }
        return true;
    }

    static bool HandleAdventurerRestore(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        Player* gmPlayer = handler->GetSession() != nullptr ? handler->GetSession()->GetPlayer() : nullptr;
        if (gmPlayer == nullptr)
        {
            handler->SendSysMessage("This command has to be run by a character in the world, since the stripped items are mailed to them.");
            return true;
        }

        Player* targetPlayer = GetConnectedAdventurerTarget(handler, target);
        if (targetPlayer == nullptr)
            return true;

        EverQuestAdventurerRestoreReport report;
        if (EverQuest->RestoreAdventurerForPlayer(targetPlayer, gmPlayer, report) == false)
        {
            handler->PSendSysMessage("EverQuest Adventurer restore failed for {}: {}", targetPlayer->GetName(), report.FailureReason);
            if (report.NeedsLogoutWithoutSave == true)
            {
                WorldSession* targetSession = targetPlayer->GetSession();
                bool const isSelfTarget = (targetPlayer == gmPlayer);
                // Core 8c1: the logout below does not save, so the database keeps every item where it was (the mark also covers any other
                // LogoutPlayer of this session that might come first)
                targetSession->SetLogoutWithoutSave();
                targetSession->KickPlayer(std::string("EverQuest Adventurer restore did not commit"));
                // The command's own usage log (LogCommandUsage, after this handler returns true) reads the invoker's player, which the logout
                // below frees when the game master restored itself, so for that case the audit line is written here, and the handler returns
                // false with the error flagged (no usage log, no help text)
                if (isSelfTarget == true)
                    LOG_GM(handler->GetSession()->GetAccountId(), "Command: eqadventurer restore [Player: {} ({}) (Account: {}) X: {} Y: {} Z: {} Map: {}] did not "
                        "commit; logged out without a save", gmPlayer->GetName(), gmPlayer->GetGUID().ToString(), handler->GetSession()->GetAccountId(),
                        gmPlayer->GetPositionX(), gmPlayer->GetPositionY(), gmPlayer->GetPositionZ(), gmPlayer->GetMapId());
                // Every target logs out here, inline: a chat command runs on the world thread while no map updates its sessions (as
                // AccountMgr::DeleteAccount and the logout opcode do), so no later packet of the session in this tick (a second restore, a mail, a
                // mentorship accepted), session update hook, map update or autosave ever runs on the stripped memory.  The kicked session ends at its
                // next update, and a reconnect is refused while it is kicked.  Neither player is read after this
                targetSession->LogoutPlayer(false);
                if (isSelfTarget == true)
                {
                    handler->SetSentErrorMessage(true);
                    return false;
                }
            }
            return true;
        }

        handler->PSendSysMessage("Restored the EverQuest Adventurer buff on {}.", targetPlayer->GetName());
        handler->PSendSysMessage("  Non-EverQuest items mailed to you: {} across {} mail(s), from its slots, its classes' places and stored sets and its bags; every EverQuest "
            "item stays where it is.", report.ItemsMailed, report.MailsSent);
        if (report.HadLevelSnapshot == true)
            handler->PSendSysMessage("  Class levels reset to the recorded loss: {}.", report.ClassLevelsChanged);
        for (std::string const& note : report.Notes)
            handler->PSendSysMessage("  {}", note);
        return true;
    }

    static bool HandleEQGPSCommand(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        // Determine target, and validate
        if (!target)
            target = PlayerIdentifier::FromTargetOrSelf(handler);
        WorldObject* object = handler->getSelectedUnit();
        if (!object && !target)
            return false;
        if (!object && target && target->IsConnected())
            object = target->GetConnectedPlayer();
        if (!object)
            return false;

        string headerText = fmt::format("=== EQGPS (O = Orientation | H = Heading) ===");
        handler->PSendSysMessage(headerText);

        string targetText = fmt::format("Information is for target named:  {}", object->GetName());
        handler->PSendSysMessage(targetText);

        // True (World of Warcraft) values
        string trueText = fmt::format("True X: {}  Y: {} Z: {} O: {}", RoundVal(object->GetPositionX(), 6), RoundVal(object->GetPositionY(), 6), RoundVal(object->GetPositionZ(), 6), RoundVal(object->GetOrientation(), 6));
        handler->PSendSysMessage(trueText);

        float worldScale = EverQuest->ConfigWorldScale;

        // Prescaled (World of Warcraft, before scaling)
        string preScaledText = fmt::format("Prescale X: {} Y: {} Z: {} O: {}", RoundVal(object->GetPositionX() / worldScale, 6), RoundVal(object->GetPositionY() / worldScale, 6), RoundVal(object->GetPositionZ() / worldScale, 6), RoundVal(object->GetOrientation(), 6));
        handler->PSendSysMessage(preScaledText);

        // EverQuest
        float eqHeadingFloat = ((((object->GetOrientation() - 3.14159265359) * 180.0) / 3.14159265359f) / 360.0) * 512.0;
        string eqText = fmt::format("EverQuest X: {} Y: {} Z: {} H: {}", RoundVal(object->GetPositionY() / worldScale, 6), RoundVal(object->GetPositionX() / worldScale, 6), RoundVal(object->GetPositionZ() / worldScale, 6), RoundVal(eqHeadingFloat, 6));
        handler->PSendSysMessage(eqText);
        return true;
    }

    static bool HandleEQFaceCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        uint32 maxFaceIndex = EverQuest->IllusionMaxFaceIndex;

        // Validate the passed value is a number between 0 and the highest known face index
        bool isValidFaceID = false;
        uint32 faceID = 0;
        if (*args)
        {
            std::string faceString = GetFirstCommandArg(args);
            if (faceString.empty() == false && faceString.size() <= 6)
            {
                bool isAllDigits = true;
                for (size_t i = 0; i < faceString.size(); ++i)
                {
                    if (isdigit(static_cast<unsigned char>(faceString[i])) == 0)
                    {
                        isAllDigits = false;
                        break;
                    }
                }
                if (isAllDigits == true)
                {
                    faceID = static_cast<uint32>(atoi(faceString.c_str()));
                    if (faceID <= maxFaceIndex)
                        isValidFaceID = true;
                }
            }
        }
        if (isValidFaceID == false)
        {
            handler->PSendSysMessage(".eqface 'number'");
            handler->PSendSysMessage("Sets the face shown when you are under an illusion. Example: '.eqface 3' will show you with face ID 3");
            handler->PSendSysMessage("Valid Face Values: 0 - {} (0 is the default face, and races with fewer faces use the default)", maxFaceIndex);
            return true;
        }

        // Store the setting.  The stored value is head variant * 10 + face, and the variant (picked on the EverQuest character page) stays as it was
        uint32 headVariantPart = (EverQuest->GetIllusionFaceIDForPlayer(player) / EQ_ILLUSION_FACE_HEAD_VARIANT_STEP) * EQ_ILLUSION_FACE_HEAD_VARIANT_STEP;
        EverQuest->SetIllusionFaceIDForPlayer(player, headVariantPart + faceID);
        EverQuest->SendPlayerOptionsToPlayer(player);
        handler->PSendSysMessage("Your illusion face is now |cff4CFF00{}|r.", faceID);

        // If an illusion form is active, update the shown model right away
        EverQuest->RefreshIllusionGearDisplayForPlayer(player);
        return true;
    }

    static bool HandleEQShowBardPulseCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();

        // Validate the passed value is either "on" or "off"
        bool isValidValue = false;
        bool showBardPulse = true;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "on")
            {
                showBardPulse = true;
                isValidValue = true;
            }
            else if (valueString == "off")
            {
                showBardPulse = false;
                isValidValue = true;
            }
        }
        if (isValidValue == false)
        {
            string currentStateString = EverQuest->GetShowBardPulseForPlayer(player) == true ? "shown" : "hidden";
            handler->PSendSysMessage(".eqshowbardpulse 'on' or 'off'");
            handler->PSendSysMessage("Shows or hides the recurring bard song pulse graphic for you. Example: '.eqshowbardpulse off' will hide the pulse graphics");
            handler->PSendSysMessage("Only the recurring pulses are affected (the graphic when a song starts always shows), and bard song pulses are currently |cff4CFF00{}|r for you.", currentStateString);
            return true;
        }

        // Store the setting, which the packet filter picks up on the next pulse
        EverQuest->SetShowBardPulseForPlayer(player, showBardPulse);
        EverQuest->SendPlayerOptionsToPlayer(player);
        if (showBardPulse == true)
            handler->PSendSysMessage("Bard song pulse graphics are now |cff4CFF00shown|r for you.");
        else
            handler->PSendSysMessage("Bard song pulse graphics are now |cff4CFF00hidden|r for you.");
        return true;
    }

    static bool HandleEQHideWoWGearCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();

        // Validate the passed value is either "on" or "off"
        bool isValidValue = false;
        bool hideWoWGear = false;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "on")
            {
                hideWoWGear = true;
                isValidValue = true;
            }
            else if (valueString == "off")
            {
                hideWoWGear = false;
                isValidValue = true;
            }
        }
        if (isValidValue == false)
        {
            string currentStateString = EverQuest->GetHideWoWGearForPlayer(player) == true ? "on" : "off";
            handler->PSendSysMessage(".eqhidewowgear 'on' or 'off'");
            handler->PSendSysMessage("When on, WoW equipment on other players is replaced for you with plain EverQuest looks of the same kind, anything with no EverQuest equivalent (cloaks, helms, shoulders, tabards) is hidden, and weapon enchant glows are suppressed. Example: '.eqhidewowgear on'");
            handler->PSendSysMessage("Only what you see is affected (nobody's actual gear changes), and WoW gear hiding is currently |cff4CFF00{}|r for you.", currentStateString);
            return true;
        }

        // Store the setting, then re-send nearby players' visible gear so the change shows without needing to re-enter view range
        EverQuest->SetHideWoWGearForPlayer(player, hideWoWGear);
        EverQuest->SendPlayerOptionsToPlayer(player);
        EverQuest->ResendVisibleGearOfNearbyPlayersToPlayer(player);
        if (hideWoWGear == true)
            handler->PSendSysMessage("WoW gear on other players is now |cff4CFF00hidden|r for you.");
        else
            handler->PSendSysMessage("WoW gear on other players is now |cff4CFF00shown|r for you.");
        return true;
    }

    static bool HandleEQHailWindowCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        // Validate the passed value is either "on" or "off"
        bool isValidValue = false;
        bool hailWindowOnRightClick = false;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "on")
            {
                hailWindowOnRightClick = true;
                isValidValue = true;
            }
            else if (valueString == "off")
            {
                hailWindowOnRightClick = false;
                isValidValue = true;
            }
        }
        if (isValidValue == false)
        {
            string currentStateString = EverQuest->GetHailWindowOnRightClickForPlayer(player) == true ? "on" : "off";
            handler->PSendSysMessage(".eqhailwindow 'on' or 'off'");
            handler->PSendSysMessage("Many EverQuest creatures answer a hail with a line of text and nothing else. When on, right clicking one of those opens its reply in a window, the way talking to any other NPC does. When off, they behave like ordinary creatures and right clicking attacks them instead. Creatures that also sell, train, bank or hand out quests are unaffected either way. Example: '.eqhailwindow on'");
            handler->PSendSysMessage("Opening hail replies on right click is currently |cff4CFF00{}|r for you.", currentStateString);
            return true;
        }

        // Store the setting, then re-send nearby creatures' flags so the change takes hold without needing to re-enter view range
        EverQuest->SetHailWindowOnRightClickForPlayer(player, hailWindowOnRightClick);
        EverQuest->SendPlayerOptionsToPlayer(player);
        EverQuest->ResendNpcFlagsOfNearbyCreaturesToPlayer(player);
        if (hailWindowOnRightClick == true)
            handler->PSendSysMessage("Right clicking a creature that only answers hails now |cff4CFF00opens its reply|r.");
        else
            handler->PSendSysMessage("Right clicking a creature that only answers hails now |cff4CFF00attacks it|r.");
        return true;
    }

    static bool HandleEQHorseInertiaCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        // Validate the passed value is either "on" or "off"
        bool isValidValue = false;
        bool mountInertia = true;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "on")
            {
                mountInertia = true;
                isValidValue = true;
            }
            else if (valueString == "off")
            {
                mountInertia = false;
                isValidValue = true;
            }
        }
        if (isValidValue == false)
        {
            string currentStateString = EverQuest->GetMountInertiaForPlayer(player) == true ? "on" : "off";
            handler->PSendSysMessage(".eqhorseinertia 'on' or 'off'");
            handler->PSendSysMessage("When on, EverQuest horses build up to speed and slow down as they do in EverQuest, and casting from the saddle while the horse moves takes no casting slow. When off, they have full speed from the first step. Example: '.eqhorseinertia off'");
            handler->PSendSysMessage("Horse inertia is currently |cff4CFF00{}|r for you.", currentStateString);
            return true;
        }

        // Store the setting and push it to the options page, which hands it to the client's horse movement
        EverQuest->SetMountInertiaForPlayer(player, mountInertia);
        EverQuest->SendPlayerOptionsToPlayer(player);
        if (mountInertia == true)
            handler->PSendSysMessage("Horse inertia is now |cff4CFF00on|r for you.");
        else
            handler->PSendSysMessage("Horse inertia is now |cff4CFF00off|r for you.");
        return true;
    }

    static bool HandleEQMoveCastCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        // Validate the passed value is either "on" or "off"
        bool isValidValue = false;
        bool moveWhileCasting = true;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "on")
            {
                moveWhileCasting = true;
                isValidValue = true;
            }
            else if (valueString == "off")
            {
                moveWhileCasting = false;
                isValidValue = true;
            }
        }
        if (isValidValue == false)
        {
            string currentStateString = EverQuest->GetMoveWhileCastingForPlayer(player) == true ? "on" : "off";
            handler->PSendSysMessage(".eqmovecast 'on' or 'off'");
            handler->PSendSysMessage("When on, you keep casting your spells while you move, though moving may slow you until the cast ends. When off, moving breaks those casts the way it normally does. Example: '.eqmovecast off'");
            handler->PSendSysMessage("Moving while casting is currently |cff4CFF00{}|r for you.", currentStateString);
            return true;
        }

        // Store the setting and push it to the options page.  It is read fresh at every cast and every movement, so nothing else needs refreshing
        EverQuest->SetMoveWhileCastingForPlayer(player, moveWhileCasting);
        EverQuest->SendPlayerOptionsToPlayer(player);
        if (moveWhileCasting == true)
            handler->PSendSysMessage("You can now |cff4CFF00move while casting|r.");
        else
            handler->PSendSysMessage("Moving now |cff4CFF00breaks your casts|r.");
        return true;
    }

    // Named colors the dispel message accepts, so a raw hex value is never the only way to pick one
    struct EverQuestNamedChatColor
    {
        const char* Name;
        uint32 Color;
    };

    static const EverQuestNamedChatColor* GetNamedChatColors(size_t& colorCount)
    {
        static const EverQuestNamedChatColor namedColors[] =
        {
            { "white",  0xFFFFFF },
            { "red",    0xFF4040 },
            { "orange", 0xFFAA00 },
            { "yellow", 0xFFFF00 },
            { "green",  0x4CFF00 },
            { "cyan",   0x00FFFF },
            { "blue",   0x4080FF },
            { "purple", 0xC080FF },
            { "pink",   0xFF80C0 },
            { "gray",   0xA0A0A0 },
        };
        colorCount = sizeof(namedColors) / sizeof(namedColors[0]);
        return namedColors;
    }

    // Accepts a name from the list above, or a six digit RRGGBB hex value with an optional leading '#'
    static bool TryParseChatColor(const std::string& colorString, uint32& color)
    {
        std::string workingString = colorString;
        boost::algorithm::to_lower(workingString);
        if (workingString == "grey")
            workingString = "gray"; // Still accepted, though the list shows the US spelling

        size_t colorCount = 0;
        const EverQuestNamedChatColor* namedColors = GetNamedChatColors(colorCount);
        for (size_t i = 0; i < colorCount; ++i)
        {
            if (workingString == namedColors[i].Name)
            {
                color = namedColors[i].Color;
                return true;
            }
        }

        if (workingString.empty() == false && workingString[0] == '#')
            workingString.erase(0, 1);
        if (workingString.size() != 6)
            return false;
        uint32 parsedColor = 0;
        for (size_t i = 0; i < workingString.size(); ++i)
        {
            char curChar = workingString[i];
            uint32 digitValue;
            if (curChar >= '0' && curChar <= '9')
                digitValue = static_cast<uint32>(curChar - '0');
            else if (curChar >= 'a' && curChar <= 'f')
                digitValue = static_cast<uint32>(curChar - 'a') + 10;
            else
                return false;
            parsedColor = (parsedColor << 4) | digitValue;
        }
        color = parsedColor;
        return true;
    }

    static std::string GetNamedChatColorListText()
    {
        size_t colorCount = 0;
        const EverQuestNamedChatColor* namedColors = GetNamedChatColors(colorCount);
        std::string listText;
        for (size_t i = 0; i < colorCount; ++i)
        {
            if (i > 0)
                listText += ", ";
            listText += fmt::format("|cff{:06X}{}|r", namedColors[i].Color, namedColors[i].Name);
        }
        return listText;
    }

    static bool HandleEQDispelMessageCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        std::vector<std::string> tokens = SplitCommandArgs(args, 2);
        std::string valueString = tokens.empty() == true ? std::string() : tokens[0];
        boost::algorithm::to_lower(valueString);

        // "sync" prints nothing, it only pushes the current values back for the options page
        if (valueString == "sync")
        {
            EverQuest->SendPlayerOptionsToPlayer(player);
            return true;
        }

        if (valueString == "color")
        {
            uint32 color = 0;
            if (tokens.size() < 2 || TryParseChatColor(tokens[1], color) == false)
            {
                handler->PSendSysMessage(".eqdispelmessage color 'name' or 'RRGGBB'");
                handler->PSendSysMessage("Sets the color of the dispel message. Example: '.eqdispelmessage color FF4040' or '.eqdispelmessage color red'");
                handler->PSendSysMessage("Named colors: {}", GetNamedChatColorListText());
                handler->PSendSysMessage("The dispel message is currently |cff{:06X}this color|r.", EverQuest->GetDispelMessageColorForPlayer(player));
                return true;
            }

            EverQuest->SetDispelMessageColorForPlayer(player, color);
            EverQuest->SendPlayerOptionsToPlayer(player);
            handler->PSendSysMessage("The dispel message is now |cff{:06X}this color|r.", color & 0xFFFFFF);
            return true;
        }

        // Validate the passed value is either "on" or "off"
        bool isValidValue = false;
        bool showDispelMessage = false;
        if (valueString == "on")
        {
            showDispelMessage = true;
            isValidValue = true;
        }
        else if (valueString == "off")
        {
            showDispelMessage = false;
            isValidValue = true;
        }
        if (isValidValue == false)
        {
            string currentStateString = EverQuest->GetShowDispelMessageForPlayer(player) == true ? "on" : "off";
            handler->PSendSysMessage(".eqdispelmessage 'on' or 'off', or .eqdispelmessage color 'name' or 'RRGGBB'");
            handler->PSendSysMessage("When on, a chat line names each of your spells that a dispel strips off of you. Example: '.eqdispelmessage on'");
            handler->PSendSysMessage("Dispel messages are currently |cff4CFF00{}|r for you, in |cff{:06X}this color|r.", currentStateString, EverQuest->GetDispelMessageColorForPlayer(player));
            return true;
        }

        // Store the setting, which the aura removal hook reads the next time something is dispelled
        EverQuest->SetShowDispelMessageForPlayer(player, showDispelMessage);
        EverQuest->SendPlayerOptionsToPlayer(player);
        if (showDispelMessage == true)
            handler->PSendSysMessage("Dispel messages are now |cff4CFF00on|r for you.");
        else
            handler->PSendSysMessage("Dispel messages are now |cff4CFF00off|r for you.");
        return true;
    }

    static bool HandleEQMezBreakMessageCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        // Validate the passed value is either "on" or "off"
        bool isValidValue = false;
        bool showMezBreakMessage = true;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "on")
            {
                showMezBreakMessage = true;
                isValidValue = true;
            }
            else if (valueString == "off")
            {
                showMezBreakMessage = false;
                isValidValue = true;
            }
        }
        if (isValidValue == false)
        {
            string currentStateString = EverQuest->GetShowMezBreakMessageForPlayer(player) == true ? "on" : "off";
            handler->PSendSysMessage(".eqmezbreakmessage 'on' or 'off'");
            handler->PSendSysMessage("When on, a chat line tells you who broke a mesmerize you cast, including when the mesmerized target broke it themselves. Example: '.eqmezbreakmessage off'");
            handler->PSendSysMessage("Mesmerize break messages are currently |cff4CFF00{}|r for you.", currentStateString);
            return true;
        }

        // Store the setting, which the aura removal hook reads the next time one of this player's mesmerizes breaks
        EverQuest->SetShowMezBreakMessageForPlayer(player, showMezBreakMessage);
        EverQuest->SendPlayerOptionsToPlayer(player);
        if (showMezBreakMessage == true)
            handler->PSendSysMessage("Mesmerize break messages are now |cff4CFF00on|r for you.");
        else
            handler->PSendSysMessage("Mesmerize break messages are now |cff4CFF00off|r for you.");
        return true;
    }

    struct EverQuestDruidFormChoice
    {
        uint8 FormType;
        uint8 OptionID;
        char const* Keyword;
        char const* Description;
    };

    static std::vector<EverQuestDruidFormChoice> const& GetDruidFormChoices()
    {
        static std::vector<EverQuestDruidFormChoice> const druidFormChoices =
        {
            { EQ_DRUID_FORM_TYPE_BEAR,    EQ_DRUID_FORM_BEAR_ALLIANCE,          "alliance",   "Alliance Bear" },
            { EQ_DRUID_FORM_TYPE_BEAR,    EQ_DRUID_FORM_BEAR_HORDE,             "horde",      "Horde Bear" },
            { EQ_DRUID_FORM_TYPE_BEAR,    EQ_DRUID_FORM_BEAR_NORRATH_GRIZZLY,   "grizzly",    "Norrath Grizzly" },
            { EQ_DRUID_FORM_TYPE_BEAR,    EQ_DRUID_FORM_BEAR_NONE,              "none",       "no-graphic form" },
            { EQ_DRUID_FORM_TYPE_CAT,     EQ_DRUID_FORM_CAT_ALLIANCE,           "alliance",   "Alliance Cat" },
            { EQ_DRUID_FORM_TYPE_CAT,     EQ_DRUID_FORM_CAT_HORDE,              "horde",      "Horde Cat" },
            { EQ_DRUID_FORM_TYPE_CAT,     EQ_DRUID_FORM_CAT_NORRATH_PANTHER,    "panther",    "Norrath Panther" },
            { EQ_DRUID_FORM_TYPE_CAT,     EQ_DRUID_FORM_CAT_NORRATH_SABERTOOTH, "sabertooth", "Norrath Sabertooth" },
            { EQ_DRUID_FORM_TYPE_CAT,     EQ_DRUID_FORM_CAT_NONE,               "none",       "no-graphic form" },
            { EQ_DRUID_FORM_TYPE_TRAVEL,  EQ_DRUID_FORM_TRAVEL_AZEROTH_CHEETAH, "cheetah",    "Azeroth Cheetah" },
            { EQ_DRUID_FORM_TYPE_TRAVEL,  EQ_DRUID_FORM_TRAVEL_NORRATH_LEOPARD, "leopard",    "Norrath Leopard" },
            { EQ_DRUID_FORM_TYPE_TREE,    EQ_DRUID_FORM_TREE_AZEROTH_TREANT,    "azeroth",    "Azeroth Treant" },
            { EQ_DRUID_FORM_TYPE_TREE,    EQ_DRUID_FORM_TREE_NORRATH_TREANT,    "norrath",    "Norrath Treant" },
            { EQ_DRUID_FORM_TYPE_MOONKIN, EQ_DRUID_FORM_MOONKIN_ON,             "on",         "shown" },
            { EQ_DRUID_FORM_TYPE_MOONKIN, EQ_DRUID_FORM_MOONKIN_OFF,            "off",        "hidden" },
        };
        return druidFormChoices;
    }

    static char const* GetDruidFormTypeKeyword(uint8 formType)
    {
        switch (formType)
        {
            case EQ_DRUID_FORM_TYPE_BEAR:    return "bear";
            case EQ_DRUID_FORM_TYPE_CAT:     return "cat";
            case EQ_DRUID_FORM_TYPE_TRAVEL:  return "travel";
            case EQ_DRUID_FORM_TYPE_TREE:    return "tree";
            case EQ_DRUID_FORM_TYPE_MOONKIN: return "moonkin";
            default:                         return "";
        }
    }

    static uint8 GetDruidFormTypeForKeyword(const std::string& keyword)
    {
        if (keyword == "bear")
            return EQ_DRUID_FORM_TYPE_BEAR;
        if (keyword == "cat")
            return EQ_DRUID_FORM_TYPE_CAT;
        if (keyword == "travel")
            return EQ_DRUID_FORM_TYPE_TRAVEL;
        if (keyword == "tree")
            return EQ_DRUID_FORM_TYPE_TREE;
        if (keyword == "moonkin")
            return EQ_DRUID_FORM_TYPE_MOONKIN;
        return 0;
    }

    static std::string GetDruidFormChoiceListText(uint8 formType)
    {
        std::string choiceListText;
        for (EverQuestDruidFormChoice const& druidFormChoice : GetDruidFormChoices())
        {
            if (druidFormChoice.FormType != formType)
                continue;
            if (choiceListText.empty() == false)
                choiceListText.append(", ");
            choiceListText.append(druidFormChoice.Keyword);
        }
        return choiceListText;
    }

    static char const* GetDruidFormChoiceDescription(uint8 formType, uint8 optionID)
    {
        for (EverQuestDruidFormChoice const& druidFormChoice : GetDruidFormChoices())
            if (druidFormChoice.FormType == formType && druidFormChoice.OptionID == optionID)
                return druidFormChoice.Description;
        return "unknown";
    }

    static void PrintDruidFormSettingsToPlayer(ChatHandler* handler, Player* player)
    {
        static uint8 const druidFormTypes[] = { EQ_DRUID_FORM_TYPE_BEAR, EQ_DRUID_FORM_TYPE_CAT, EQ_DRUID_FORM_TYPE_TRAVEL, EQ_DRUID_FORM_TYPE_TREE, EQ_DRUID_FORM_TYPE_MOONKIN };
        for (uint8 formType : druidFormTypes)
        {
            uint8 optionID = EverQuest->GetDruidFormOptionForPlayer(player, formType);
            if (formType == EQ_DRUID_FORM_TYPE_MOONKIN)
                handler->PSendSysMessage("  moonkin: the moonkin look is |cff4CFF00{}|r", GetDruidFormChoiceDescription(formType, optionID));
            else
                handler->PSendSysMessage("  {}: |cff4CFF00{}|r", GetDruidFormTypeKeyword(formType), GetDruidFormChoiceDescription(formType, optionID));
        }
    }

    // Picks what each of a WoW druid's shapeshift forms looks like for this character
    static bool HandleEQDruidFormCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        std::vector<std::string> tokens = SplitCommandArgs(args, 2);
        std::string formString = tokens.empty() == true ? std::string() : tokens[0];
        boost::algorithm::to_lower(formString);

        uint8 formType = GetDruidFormTypeForKeyword(formString);
        if (formType == 0 || tokens.size() < 2)
        {
            handler->PSendSysMessage(".eqdruidform 'bear', 'cat', 'travel', 'tree' or 'moonkin' followed by a look");
            handler->PSendSysMessage("Sets what your druid shapeshift forms look like. Example: '.eqdruidform bear grizzly' turns your bear and dire bear forms into a Norrath grizzly");
            handler->PSendSysMessage("bear: {} | cat: {}", GetDruidFormChoiceListText(EQ_DRUID_FORM_TYPE_BEAR), GetDruidFormChoiceListText(EQ_DRUID_FORM_TYPE_CAT));
            handler->PSendSysMessage("travel: {} | tree: {} | moonkin: {}", GetDruidFormChoiceListText(EQ_DRUID_FORM_TYPE_TRAVEL),
                GetDruidFormChoiceListText(EQ_DRUID_FORM_TYPE_TREE), GetDruidFormChoiceListText(EQ_DRUID_FORM_TYPE_MOONKIN));
            handler->PSendSysMessage("Your druid forms are currently:");
            PrintDruidFormSettingsToPlayer(handler, player);
            return true;
        }

        std::string optionString = tokens[1];
        boost::algorithm::to_lower(optionString);
        bool isValidOption = false;
        uint8 optionID = 0;
        for (EverQuestDruidFormChoice const& druidFormChoice : GetDruidFormChoices())
        {
            if (druidFormChoice.FormType != formType || optionString != druidFormChoice.Keyword)
                continue;
            optionID = druidFormChoice.OptionID;
            isValidOption = true;
            break;
        }
        if (isValidOption == false)
        {
            handler->PSendSysMessage(".eqdruidform {} can be: {}", GetDruidFormTypeKeyword(formType), GetDruidFormChoiceListText(formType));
            return true;
        }

        // Store it, push it to the options page, and put it onto the character right away if they are standing in that form
        EverQuest->SetDruidFormOptionForPlayer(player, formType, optionID);
        EverQuest->SendPlayerOptionsToPlayer(player);
        EverQuest->RefreshDruidFormDisplayForPlayer(player, formType);
        if (formType == EQ_DRUID_FORM_TYPE_MOONKIN)
            handler->PSendSysMessage("Your moonkin look is now |cff4CFF00{}|r.", GetDruidFormChoiceDescription(formType, optionID));
        else
            handler->PSendSysMessage("Your {} form is now a |cff4CFF00{}|r.", GetDruidFormTypeKeyword(formType), GetDruidFormChoiceDescription(formType, optionID));
        return true;
    }

    // Backs the in game options page.  "sync" pushes the current values to it, and no argument prints the same values as text
    // Run by the interface: 'sync' asks for the light source data, a number picks the light that shines
    static bool HandleEQLightSourceCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        std::string valueString = GetFirstCommandArg(args);
        boost::algorithm::to_lower(valueString);
        if (valueString == "sync")
            EverQuest->SendCarriedLightDataToPlayer(player);
        else if (EverQuest->ChooseCarriedLightForPlayer(player, Acore::StringTo<uint32>(valueString).value_or(0)) == false)
            EverQuest->SendCarriedLightDataToPlayer(player); // Refused: put the interface right
        return true;
    }

    static bool HandleEQOptionsCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        std::string valueString = GetFirstCommandArg(args);
        boost::algorithm::to_lower(valueString);
        if (valueString == "sync")
        {
            EverQuest->SendPlayerOptionsToPlayer(player);
            return true;
        }

        handler->PSendSysMessage("=== EverQuest Options ===");
        handler->PSendSysMessage("Move while casting (.eqmovecast): |cff4CFF00{}|r", EverQuest->GetMoveWhileCastingForPlayer(player) == true ? "on" : "off");
        handler->PSendSysMessage("Illusion face (.eqface): |cff4CFF00{}|r (0 - {})", EverQuest->GetIllusionFaceIDForPlayer(player) % EQ_ILLUSION_FACE_HEAD_VARIANT_STEP, EverQuest->IllusionMaxFaceIndex);
        handler->PSendSysMessage("Bard song pulse graphics (.eqshowbardpulse): |cff4CFF00{}|r", EverQuest->GetShowBardPulseForPlayer(player) == true ? "shown" : "hidden");
        handler->PSendSysMessage("Hide WoW gear on other players (.eqhidewowgear): |cff4CFF00{}|r", EverQuest->GetHideWoWGearForPlayer(player) == true ? "on" : "off");
        handler->PSendSysMessage("Open hail replies on right click (.eqhailwindow): |cff4CFF00{}|r", EverQuest->GetHailWindowOnRightClickForPlayer(player) == true ? "on" : "off");
        handler->PSendSysMessage("Dispel messages (.eqdispelmessage): |cff4CFF00{}|r, in |cff{:06X}this color|r", EverQuest->GetShowDispelMessageForPlayer(player) == true ? "on" : "off", EverQuest->GetDispelMessageColorForPlayer(player));
        handler->PSendSysMessage("Mesmerize break messages (.eqmezbreakmessage): |cff4CFF00{}|r", EverQuest->GetShowMezBreakMessageForPlayer(player) == true ? "on" : "off");
        handler->PSendSysMessage("Horse inertia (.eqhorseinertia): |cff4CFF00{}|r", EverQuest->GetMountInertiaForPlayer(player) == true ? "on" : "off");
        // Shapeshift forms only belong to WoW druids, so nobody else is shown a list of looks they can never wear.  MW-DEV stage 5b (chunk 5b.2): a WoW
        // Druid among the active WoW classes (Player::IsWowClassActiveForRules), never the class byte, the EverQuest Druid's stand-in
        if (player->IsWowClassActiveForRules(CLASS_DRUID) == true)
        {
            handler->PSendSysMessage("Druid form looks (.eqdruidform):");
            PrintDruidFormSettingsToPlayer(handler, player);
        }
        handler->PSendSysMessage("These can also be set in the Interface Options window, under the EverQuest category.");
        return true;
    }

    // "sync" is what the EQ_SpellTooltips addon sends on entering the world, to learn each known discipline's reuse for the tooltips.  It prints nothing
    static bool HandleEQDisciplineCommand(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == false)
            return true;
        EverQuest->SendDisciplineReusesToPlayer(handler->GetPlayer());
        return true;
    }

    // T1555: Pet Discipline, sent by the client for "/pet hold" and "/pethold"
    static bool HandleEQPetHoldCommand(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == true)
            EverQuestAA->HandlePetHold(handler->GetPlayer());
        return true;
    }

    static bool HandleEQTetherCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // "sync" is what the client addon uses to learn where each tether leads without printing anything
        bool showChatMessage = true;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "sync")
                showChatMessage = false;
        }
        EverQuest->SendTetherLocationsToPlayer(handler->GetPlayer(), showChatMessage);
        return true;
    }

    static bool HandleEQDungeonModeCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();

        // Validate the passed value is either "shared" or "instanced".  "sync" is what the client addon uses to pull the current value into its menu without printing anything
        bool isValidValue = false;
        bool dungeonModeInstanced = false;
        if (*args)
        {
            std::string valueString = GetFirstCommandArg(args);
            boost::algorithm::to_lower(valueString);
            if (valueString == "sync")
            {
                EverQuest->SendDungeonModeStateToPlayer(player, false);
                return true;
            }
            if (valueString == "shared")
            {
                dungeonModeInstanced = false;
                isValidValue = true;
            }
            else if (valueString == "instanced")
            {
                dungeonModeInstanced = true;
                isValidValue = true;
            }
        }
        if (isValidValue == false)
        {
            handler->PSendSysMessage(".eqdungeonmode 'shared' or 'instanced'");
            handler->PSendSysMessage("When instanced, walking into a dungeon that supports it puts you into a private copy of that dungeon for you and your group, which you can release with 'Reset all instances' on your portrait menu. When shared, dungeons are the shared world versions everyone else is in.  Applies to EverQuest dungeons.  Example: '.eqdungeonmode instanced'");
            EverQuest->SendDungeonModeStateToPlayer(player, true);
            return true;
        }

        EverQuest->SetDungeonModeInstancedForPlayer(player, dungeonModeInstanced);
        EverQuest->SendDungeonModeStateToPlayer(player, true);
        return true;
    }

    static bool HandleEQMentorshipCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        std::vector<std::string> tokens = SplitCommandArgs(args, 2);
        std::string subCommand = tokens.empty() == true ? std::string() : tokens[0];
        boost::algorithm::to_lower(subCommand);

        if (subCommand == "sync")
        {
            EverQuest->SendMentorshipStateToPlayer(player);
            return true;
        }

        // Mentorship is off (MW-DEV TODO T2: the default from the class system rewrite's stage 3b-1 until it is reviewed for per-class levels): every
        // other subcommand is refused here, except ending one that is somehow still running.  The addon's sync above tells it mentorship is off
        if (EverQuest->IsMentorshipEnabled() == false && ((subCommand != "end" && subCommand != "stop" && subCommand != "cancel") ||
            EverQuest->GetMentorshipRoleForPlayerGUID(player->GetGUID()) == EQ_MENTORSHIP_ROLE_NONE))
        {
            handler->SendSysMessage("Mentorship is turned off on this server.");
            return true;
        }
        if (subCommand == "accept")
        {
            EverQuest->AcceptMentorshipRequestForPlayer(player);
            return true;
        }
        if (subCommand == "decline")
        {
            EverQuest->DeclineMentorshipRequestForPlayer(player);
            return true;
        }
        if (subCommand == "end" || subCommand == "stop" || subCommand == "cancel")
        {
            if (EverQuest->GetMentorshipRoleForPlayerGUID(player->GetGUID()) == EQ_MENTORSHIP_ROLE_NONE)
                handler->SendSysMessage("You are not in a mentorship.");
            else
                EverQuest->EndMentorshipForPlayer(player, "you ended it", true);
            return true;
        }
        if (subCommand == "status" || subCommand == "info")
        {
            EverQuest->ReportMentorshipStatusToPlayer(player);
            return true;
        }
        if (subCommand == "mentor" || subCommand == "apprentice")
        {
            // A name can be passed by the client addon, and the current target stands in when it is left off
            Player* targetPlayer = nullptr;
            if (tokens.size() > 1)
                targetPlayer = ObjectAccessor::FindPlayerByName(tokens[1], true);
            else
                targetPlayer = handler->getSelectedPlayer();
            if (targetPlayer == nullptr)
            {
                handler->SendSysMessage("Target the character you want to tether with, or pass their name.");
                return true;
            }
            EverQuest->RequestMentorshipForPlayer(player, targetPlayer, subCommand == "mentor" ? EQ_MENTORSHIP_ROLE_MENTOR : EQ_MENTORSHIP_ROLE_APPRENTICE);
            return true;
        }

        handler->SendSysMessage(".eqmentorship 'mentor', 'apprentice', 'accept', 'decline', 'end' or 'status'");
        handler->SendSysMessage("Mentoring a grouped character drops you to one level above them for as long as it lasts, and you earn nothing while it does.");
        handler->SendSysMessage("Apprenticing to a grouped character raises you to one level below them, and everything they earn is banked and paid out at your own level when it ends.");
        handler->SendSysMessage("Leaving the group or logging out ends it, and dying costs the tethered character no experience.");
        EverQuest->ReportMentorshipStatusToPlayer(player);
        return true;
    }

    // Used by the EQ_AuctionFilter addon
    static bool HandleEQAuctionFilterCommand(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (player == nullptr)
            return true;

        std::vector<std::string> tokens = SplitCommandArgs(args, 2);
        if (tokens.empty() == false)
        {
            std::string subCommand = tokens[0];
            boost::algorithm::to_lower(subCommand);
            if (subCommand == "sync")
            {
                EverQuest->SendAuctionRealmFilterToPlayer(player);
                return true;
            }
            if (subCommand == "set" && tokens.size() > 1)
            {
                if (EverQuest->SetAuctionRealmFilterForPlayer(player, tokens[1]) == true)
                    EverQuest->SendAuctionRealmFilterToPlayer(player);
                return true;
            }
        }

        handler->PSendSysMessage("Auction results can be limited to Norrath (EverQuest) or Azeroth (World of Warcraft) items per auction house category, using the |cff4CFF00Realm Filter|r button on the auction house window.");
        return true;
    }

    static bool HandleMultiClassChangeClass(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        if (EverQuest->IsInGameIdentityForm(player) == true)
        {
            handler->PSendSysMessage("Your secondary EverQuest class can't be changed while you are in another world's form.");
            return true;
        }
        // MW-DEV stage 5b (chunk 5b.2, coordinator point 4): no pre-rewrite list for a Primary of another world; its classes are a game master's to set
        // until its roles and alignment are chosen (BeginSecondaryClassChangeForPlayer refuses the same)
        if (EverQuest->IsSecondaryClassSetByGameMasterOnlyForPlayer(player) == true)
        {
            handler->PSendSysMessage(EQ_SECONDARY_SET_BY_GAME_MASTER_TEXT);
            return true;
        }
        std::string eligibleClassList = GetEligibleSecondClassListForPlayer(player);

        if (!*args)
        {
            handler->PSendSysMessage(".class change 'class'");
            handler->PSendSysMessage("Changes the player secondary EverQuest class, after a short cast.  Example: '.class change warrior'");
            handler->PSendSysMessage("Valid Class Values: {}", eligibleClassList);
            return true;
        }

        uint8 classInt = EQ_EQCLASS_NONE;
        std::string className = GetFirstCommandArg(args);
        if (className.starts_with("No") || className.starts_with("no") || className.starts_with("NO"))
            classInt = EQ_EQCLASS_NONE;
        else if (className.starts_with("Wa") || className.starts_with("wa") || className.starts_with("WA"))
            classInt = EQ_EQCLASS_WARRIOR;
        else if (className.starts_with("C") || className.starts_with("c"))
            classInt = EQ_EQCLASS_CLERIC;
        else if (className.starts_with("P") || className.starts_with("p"))
            classInt = EQ_EQCLASS_PALADIN;
        else if (className.starts_with("Ra") || className.starts_with("ra") || className.starts_with("RA"))
            classInt = EQ_EQCLASS_RANGER;
        else if (className.starts_with("Shad") || className.starts_with("shad") || className.starts_with("SHAD"))
            classInt = EQ_EQCLASS_SHADOWKNIGHT;
        else if (className.starts_with("D") || className.starts_with("d"))
            classInt = EQ_EQCLASS_DRUID;
        else if (className.starts_with("Mo") || className.starts_with("mo") || className.starts_with("MO"))
            classInt = EQ_EQCLASS_MONK;
        else if (className.starts_with("Be") || className.starts_with("be") || className.starts_with("BE"))
            classInt = EQ_EQCLASS_BEASTLORD;
        else if (className.starts_with("B") || className.starts_with("b"))
            classInt = EQ_EQCLASS_BARD;
        else if (className.starts_with("Ro") || className.starts_with("ro") || className.starts_with("RO"))
            classInt = EQ_EQCLASS_ROGUE;
        else if (className.starts_with("Sham") || className.starts_with("sham") || className.starts_with("SHAM"))
            classInt = EQ_EQCLASS_SHAMAN;
        else if (className.starts_with("N") || className.starts_with("n"))
            classInt = EQ_EQCLASS_NECROMANCER;
        else if (className.starts_with("Wi") || className.starts_with("wi") || className.starts_with("WI"))
            classInt = EQ_EQCLASS_WIZARD;
        else if (className.starts_with("Ma") || className.starts_with("ma") || className.starts_with("MA"))
            classInt = EQ_EQCLASS_MAGICIAN;
        else if (className.starts_with("E") || className.starts_with("e"))
            classInt = EQ_EQCLASS_ENCHANTER;
        else
        {
            handler->PSendSysMessage(".class change 'class'");
            handler->PSendSysMessage("Changes the player secondary class.  Example: '.class change warrior'");
            handler->PSendSysMessage("Valid Class Values: {}", eligibleClassList);
            std::string enteredValueLine = "Entered Value was ";
            enteredValueLine.append(className);
            handler->PSendSysMessage(enteredValueLine.c_str());
            return true;
        }

        // Restrict to defined eq class list.  A character with its roles and alignment set is not asked the list (MW-DEV stage 2b): the core's class switch
        // engine puts the class to the class matrix and its refusal says whether the alignment or the roles keep the class from the character
        if (classInt != EQ_EQCLASS_NONE && player->HasClassMatrixAttributes() == false)
        {
            if (EverQuest->IsEQClassEligibleSecondaryForPlayer(player, EverQuest->GetSecondaryListWOWClassIDForPlayer(player), uint8(classInt)) == false)
            {
                handler->PSendSysMessage("|cffFF0000{}|r is not a valid secondary EQ class for your character.", GetEQClassStringFromID(classInt));
                handler->PSendSysMessage("Valid EQ Class Values: {}", eligibleClassList);
                return true;
            }
        }

        // Starts the cast that the change waits out (or, for the class already held, calls off one that is under way)
        EverQuest->BeginSecondaryClassChangeForPlayer(player, classInt);
        return true;
    }

    static bool HandleTrackList(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        EverQuest->SendTrackingListToPlayer(handler->GetPlayer());
        return true;
    }

    static bool HandleTrackStart(ChatHandler* handler, const char* args)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        if (!args || !*args)
            return true;
        std::string guidString = GetFirstCommandArg(args);
        if (guidString.empty() == true || guidString.size() > 20)
            return true;
        for (size_t i = 0; i < guidString.size(); ++i)
        {
            if (isdigit(static_cast<unsigned char>(guidString[i])) == 0)
                return true;
        }

        uint64 rawCreatureGUID = strtoull(guidString.c_str(), nullptr, 10);
        EverQuest->StartTrackingForPlayer(handler->GetPlayer(), rawCreatureGUID);
        return true;
    }

    static bool HandleTrackStop(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        EverQuest->StopTrackingForPlayer(handler->GetPlayer(), true);
        return true;
    }

    static bool HandleMultiClassUIInfo(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // Pushes the current EQ class state to the client UI (the EQ Class character tab) as an addon message
        EverQuest->SendClassInfoAddonMessageToPlayer(handler->GetPlayer());
        return true;
    }

    // POOL-KEEP (Nathan 2026-12-21): the kept bonus experience pool, spent on the seated Primary (EverQuestMod::SpendBonusPoolOnPrimaryForPlayer)
    static bool HandleBonusPoolSpend(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        Player* player = handler->GetPlayer();
        std::string message;
        EverQuest->SpendBonusPoolOnPrimaryForPlayer(player, message);
        handler->PSendSysMessage("{}", message);
        EverQuest->SendClassInfoAddonMessageToPlayer(player);   // as on Live (the experience bar); the pool fields stay 0|0
        return true;
    }

    // POOL-KEEP (the Integrator's readout): the kept balance, with nothing spent
    static bool HandleBonusPoolShow(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        handler->PSendSysMessage("{}", EverQuest->GetBonusPoolReadoutForPlayer(handler->GetPlayer()));
        return true;
    }

    static bool HandleMultiClassInfo(ChatHandler* handler, const char* /*args*/)
    {
        if (EverQuest->IsEnabled == false)
            return true;

        // Get the player data
        Player* player = handler->GetPlayer();
        // MW-DEV stage 5b (chunk 5b.2): a Norrath Primary is named itself (GetDisplayPrimaryEQClassForPlayer); the list is the WoW Primary's, none under a
        // Primary of another world with roles and alignment unset (only the current row), never the stand-in byte's
        uint8 displayPrimaryEQClassID = EverQuest->GetDisplayPrimaryEQClassForPlayer(player);
        bool setByGameMasterOnly = EverQuest->IsSecondaryClassSetByGameMasterOnlyForPlayer(player);
        uint8 secondaryListWOWClassID = EverQuest->GetSecondaryListWOWClassIDForPlayer(player);
        uint8 currentSecondClass = EverQuest->GetCurrentSecondEQClassForPlayer(player);

        // Each class's own level (MW-DEV stage 3b-1: the active secondary class's too; it plays at it held to the Primary's).  A class the player has
        // never been has none, so it shows the level it would start at
        map<string, EverQuestPlayerClassInfoItem> playerClassInfoItems = EverQuest->GetPlayerClassInfoByClassNameForPlayer(player);
        map<uint8, uint8> levelByEQClassID;
        for (auto& playerClassInfoItem : playerClassInfoItems)
            levelByEQClassID[playerClassInfoItem.second.ClassID] = playerClassInfoItem.second.Level;
        // MW-DEV stage 3b-2: the character's own level (GetUnclampedLevel: GetLevel() unless the core's world level clamp holds it lower)
        if (currentSecondClass == EQ_EQCLASS_NONE)
            levelByEQClassID[currentSecondClass] = player->GetUnclampedLevel();

        // Primary Class
        handler->PSendSysMessage("==== Primary and Secondary EQ Classes ====");
        string primaryLine = "Primary EQ Class: |cff4CFF00" + GetEQClassStringFromID(displayPrimaryEQClassID) + "|r";
        handler->PSendSysMessage(primaryLine);

        // Secondary Classes
        handler->PSendSysMessage("Secondary EQ Class List:");
        for (int16 eqClassID = EQ_EQCLASS_NONE; eqClassID <= EQ_EQCLASS_HIGHEST_ID; ++eqClassID)
        {
            // None is always top result (the others: the class map's list, or the class matrix for a character with its roles and alignment set)
            if (setByGameMasterOnly == true)
            {
                if (eqClassID != currentSecondClass)
                    continue;
            }
            else if (eqClassID != EQ_EQCLASS_NONE && EverQuest->IsEQClassEligibleSecondaryForPlayer(player, secondaryListWOWClassID, uint8(eqClassID)) == false)
                continue;

            uint8 level = Player::GetNewClassStartLevel(MWClassId(MW_WORLD_NORRATH, uint16(eqClassID)));
            auto levelItr = levelByEQClassID.find(static_cast<uint8>(eqClassID));
            if (levelItr != levelByEQClassID.end())
                level = levelItr->second;

            string currentLine = "";
            if (eqClassID == currentSecondClass)
            {
                currentLine = " - " + std::to_string(level) + " |cff4CFF00" + GetEQClassStringFromID(static_cast<uint8>(eqClassID)) + "|r";
                currentLine += " (|cff4CFF00ACTIVE|r)";
                uint8 effectiveLevel = player->GetClassEffectiveLevel(MW_CLASS_SLOT_SECONDARY);
                if (eqClassID != EQ_EQCLASS_NONE && effectiveLevel != 0 && effectiveLevel < level)
                    currentLine += ", playing at level " + std::to_string(effectiveLevel) + ", your Primary class's";
            }
            else
                currentLine = " - " + std::to_string(level) + " " + GetEQClassStringFromID(static_cast<uint8>(eqClassID));
            handler->PSendSysMessage(currentLine.c_str());
        }

        // Footer
        if (setByGameMasterOnly == true)
            handler->PSendSysMessage(EQ_SECONDARY_SET_BY_GAME_MASTER_TEXT);
        else
            handler->PSendSysMessage("Type |cff4CFF00.class |rto change or edit your secondary EQ class.");

        return true;
    }
};

// The equivalence sweep (GM .mwworld sweep, MW-DEV stage 1c).  The pre-rewrite bands, kept only for the sweep: how the module told an EverQuest item
// or spell by ID before the core knew worlds (mod_everquest_systemconfigs ItemTemplateIDMin-Max and SpellDBCIDMin-Max, inclusive, except the base
// mana rule of EverQuest_Loader.cpp, which left SpellDBCIDMax out)
static bool IsInPreRewriteEQItemBand(uint32 itemTemplateID)
{
    return itemTemplateID >= EverQuest->ConfigSystemItemTemplateIDMin && itemTemplateID <= EverQuest->ConfigSystemItemTemplateIDMax;
}

static bool IsInPreRewriteEQSpellBand(uint32 spellID)
{
    return spellID >= EverQuest->ConfigSystemSpellDBCIDMin && spellID <= EverQuest->ConfigSystemSpellDBCIDMax;
}

static bool IsInPreRewriteEQBaseManaSpellBand(uint32 spellID)
{
    return spellID >= EverQuest->ConfigSystemSpellDBCIDMin && spellID < EverQuest->ConfigSystemSpellDBCIDMax;
}

// The helpers as they are built now
static bool IsEQItemTemplateIDNow(uint32 itemTemplateID)
{
    return EverQuest->IsItemTemplateIDAnEQItemTemplateID(itemTemplateID);
}

static bool IsEQSpellIDNow(uint32 spellID)
{
    return EverQuest->IsSpellIDAnEQSpellID(spellID);
}

static void RegisterEverQuestWorldSweepChecks()
{
    MWWorlds::SweepCheck itemCheck;
    itemCheck.Name = "mod-everquest IsItemTemplateIDAnEQItemTemplateID (ItemTemplateIDMin-Max)";
    itemCheck.Kind = MW_WORLD_ID_KIND_ITEM_TEMPLATE;
    itemCheck.World = MW_WORLD_NORRATH;
    itemCheck.OldTest = IsInPreRewriteEQItemBand;
    itemCheck.LiveTest = IsEQItemTemplateIDNow;
    MWWorlds::RegisterSweepCheck(itemCheck);

    MWWorlds::SweepCheck spellCheck;
    spellCheck.Name = "mod-everquest spell band (SpellDBCIDMin-Max: the inline tests, IsEQSpell, IsSpellIDAnEQSpellID)";
    spellCheck.Kind = MW_WORLD_ID_KIND_SPELL;
    spellCheck.World = MW_WORLD_NORRATH;
    spellCheck.OldTest = IsInPreRewriteEQSpellBand;
    spellCheck.LiveTest = IsEQSpellIDNow;
    MWWorlds::RegisterSweepCheck(spellCheck);

    MWWorlds::SweepCheck baseManaCheck;
    baseManaCheck.Name = "mod-everquest base mana spell band (SpellDBCIDMin to below SpellDBCIDMax, EverQuest_Loader.cpp)";
    baseManaCheck.Kind = MW_WORLD_ID_KIND_SPELL;
    baseManaCheck.World = MW_WORLD_NORRATH;
    baseManaCheck.OldTest = IsInPreRewriteEQBaseManaSpellBand;
    baseManaCheck.LiveTest = IsEQSpellIDNow;
    MWWorlds::RegisterSweepCheck(baseManaCheck);
}

// GM .mwclass info: the settings mirror's secondary class (the controller cache, which every settings upsert writes) beside the core record's, flagged
// when they differ (they must not: the record is the truth from stage 3a-2 and the mirror follows it).  Called on the world thread, where GM
// commands run while the maps are not updating
static void AddEverQuestClassSetInfoLines(Player* player, std::vector<std::string>& lines)
{
    if (EverQuest->IsEnabled == false || player == nullptr)
        return;

    uint8 legacySecondaryEQClassID = EverQuest->GetOrLoadActivePlayerClassControllerData(player)->CurrentSecondClass;
    MWActiveClass const& secondary = player->GetSecondaryClass();
    bool inStep = legacySecondaryEQClassID == EQ_EQCLASS_NONE
        ? secondary.IsSet() == false
        : (secondary.IsSet() == true && secondary.cls.world == MW_WORLD_NORRATH && secondary.cls.id == legacySecondaryEQClassID && secondary.key == legacySecondaryEQClassID);
    std::string recordText = secondary.IsSet() == true ? fmt::format("({}, {})", uint32(secondary.cls.world), secondary.key) : std::string("none");
    lines.push_back(fmt::format("mod-everquest: settings mirror secondary = {} {}, record secondary = {}: {}", uint32(legacySecondaryEQClassID),
        legacySecondaryEQClassID == EQ_EQCLASS_NONE ? std::string("None") : GetEQClassStringFromID(legacySecondaryEQClassID), recordText,
        inStep == true ? "in step" : "DIFFERENT"));
    // MW-DEV stage 5b (chunk 5b.2): a Norrath Primary is its own EverQuest class; the class byte is only its stand-in, whose class map base is not used
    MWActiveClass const& primary = player->GetPrimaryClass();
    if (player->GetClassSet().loaded == true && primary.IsSet() == true && primary.cls.world == MW_WORLD_NORRATH)
        lines.push_back(fmt::format("mod-everquest: primary EQ class = {} (the Primary itself; class byte {} is its stand-in, whose class map base {} is not used)",
            uint32(primary.cls.id), uint32(player->getClass()), uint32(EverQuest->GetClassMapForWOWClassID(player->getClass()).EQClassIDBase)));
    else
        lines.push_back(fmt::format("mod-everquest: legacy primary EQ class (class map base) = {}", uint32(EverQuest->GetDisplayPrimaryEQClassForPlayer(player))));
}

void AddEverQuestCommandScripts()
{
    new EverQuest_CommandScript();
    RegisterEverQuestWorldSweepChecks();
    sMWClassMgr->RegisterInfoLineProvider(AddEverQuestClassSetInfoLines);
}

