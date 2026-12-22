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
#include "Map.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellInfo.h"

#include <unordered_set>

#include "EverQuest.h"

// mod-rowow's side of the shared PACIFIED and SILENCED flags (ROWOWHoldsUnitFlag, declared in ROWOW.h with ROWOW_HAS_HOLDS_UNIT_FLAG beside it), when
// mod-rowow is in the source tree and has it.  Both modules are built into the same library; without it, nothing else holds the flags and mod-everquest
// builds and runs alone
#if __has_include("ROWOW.h")
#include "ROWOW.h"
#endif
#if defined(ROWOW_HAS_HOLDS_UNIT_FLAG)
#define EVERQUEST_HAS_MOD_ROWOW 1
#else
#define EVERQUEST_HAS_MOD_ROWOW 0
#endif

using namespace std;

// Crouch, EverQuest's duck: a toggle every player knows.  The converter's spell is a Dummy aura that the
// MergedWorlds client reads to play the sneak animation and halve the collision height.  Here the crouched
// player cannot cast or melee, and anything they were casting or swinging stops when they crouch.  Like EQ
// (which re-runs its headroom check before it lets a ducking player stand), they can only stand back up where
// there is room.  Everything here runs on the player's map thread (spell checks, aura hooks, the attack swing
// packet) or the world thread (login, the cancel aura packet), and only touches the player and load-time config.

bool EverQuestMod::IsCrouchSpell(uint32 spellID)
{
    return ConfigSystemCrouchSpellID != 0 && spellID == ConfigSystemCrouchSpellID;
}

bool EverQuestMod::IsPlayerCrouched(Player* player)
{
    return player != nullptr && ConfigSystemCrouchSpellID != 0 && player->HasAura(ConfigSystemCrouchSpellID) == true;
}

bool EverQuestMod::HasRoomToStandUpFromCrouch(Player* player)
{
    // The server never shrinks the player's collision height (only the client does), so this is the standing height.
    // Anything solid between crouched head height and standing head height means no room
    Map* map = player->GetMap();
    if (map == nullptr)
        return true;
    float standingHeight = player->GetCollisionHeight();
    float x = player->GetPositionX();
    float y = player->GetPositionY();
    float z = player->GetPositionZ();
    return map->isInLineOfSight(x, y, z + standingHeight * EQ_CROUCH_COLLISION_HEIGHT_SCALE, x, y, z + standingHeight + EQ_CROUCH_STAND_UP_HEADROOM_MARGIN,
        player->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing);
}

// Whether a spell is really triggered (a proc, an aura's trigger, a script's triggered cast) rather than pressed by the player.  Spell::IsTriggered() can't
// tell: it is any bit of TRIGGERED_FULL_MASK (core Spell.h:568), and the core's Spell constructor adds TRIGGERED_IGNORE_CAST_IN_PROGRESS and
// TRIGGERED_CAST_DIRECTLY to every spell with SPELL_ATTR4_ALLOW_CAST_WHILE_CASTING (Spell.cpp:678-679), Crouch and Tracking among them, even when the player's
// cast packet built it with TRIGGERED_NONE (SpellHandler.cpp:450, 609).  So those two bits are masked out and the rest of TRIGGERED_FULL_MASK is tested, which
// gives the answer the spell would have without the attribute.  The bool, item and aura forms of a triggered CastSpell carry the whole of TRIGGERED_FULL_MASK
// (SpellDefines.h:211-220), and the core's partial-flag casts by a player (PlayerAbilityLink.cpp:1309, SpellEffects.cpp:6552, GameObject.cpp:1985) keep another
// bit of it, so all of them stay triggered.  Not a null triggering aura as the general test, which a script's triggered CastSpell has too, and not the cast
// count, which is also 0 for a script's untriggered CastSpell: those are refused while crouched like a press, except for ALLOW_CAST_WHILE_CASTING spells, which
// the "nothing else" refusal below lets through by their cast count (the constructor's two bits skipped them before)
static bool IsCrouchCheckSkippedAsTriggered(Spell* spell)
{
    uint32 triggeredMask = uint32(TRIGGERED_FULL_MASK) & ~uint32(TRIGGERED_IGNORE_CAST_IN_PROGRESS | TRIGGERED_CAST_DIRECTLY);
    return (uint32(spell->GetTriggeredCastFlags()) & triggeredMask) != 0;
}

// Spells a crouched player may still cast.  O-290 (open, Nathan): empty until he decides; the candidate is Tracking 86918.  Adding one is a single id here
static std::unordered_set<uint32> const EQ_CROUCH_ALLOWED_SPELL_IDS = { };

// Whether the "nothing else while crouched" refusal lets this untriggered cast through.  An ALLOW_CAST_WHILE_CASTING spell the client didn't send keeps the
// behavior it had before the masked test above, when the constructor's two bits skipped it: a script's or the database's TRIGGERED_NONE cast (The Light of
// Dawn's quest credit 53606, zone_the_scarlet_enclave.cpp:2625; Ahune's 46603, boss_ahune.cpp:718; gameobject use and spellclick) has m_cast_count 0
// (Spell.cpp:700), while the cast packet (SpellHandler.cpp:613) and item use (Player.cpp:8537) set the client's count, which is never 0: the client's
// CreatePendingSpellCast skips 0 when its uint8 counter wraps (MergedWorldClient Spell_C.cpp:949-957, the cast path at :8796).  So a player's press is
// still refused
static bool IsCastAllowedWhileCrouched(Spell* spell)
{
    if (EQ_CROUCH_ALLOWED_SPELL_IDS.count(spell->GetSpellInfo()->Id) != 0)
        return true;
    return spell->GetSpellInfo()->HasAttribute(SPELL_ATTR4_ALLOW_CAST_WHILE_CASTING) == true && spell->m_cast_count == 0;
}

bool EverQuestMod::HandleCrouchOnCheckCast(Player* player, Spell* spell, SpellCastResult& result)
{
    if (player == nullptr || spell == nullptr || spell->GetSpellInfo() == nullptr || ConfigSystemCrouchSpellID == 0)
        return false;

    // No crouching while dead or a ghost, triggered or not (a GM .cast included).  ALLOW_CAST_WHILE_CASTING makes every Crouch cast pass the core's dead
    // caster check (any triggered spell with no triggering aura does, Spell.cpp:5903), and on a dead target the aura is created but never applied
    // (Unit.cpp:4522), so a second cast refreshed it and the apply hook set the flags with no buff and no remove hook to clear them (CROUCHDEATH-PLAN).
    // A stock reason with its stock text, no chat line
    if (spell->GetSpellInfo()->Id == ConfigSystemCrouchSpellID && player->IsAlive() == false)
    {
        result = SPELL_FAILED_CASTER_DEAD;
        return true;
    }
    // CoH-Q3: a linked partner's dry check (29-L C6) ends here, as its real cast does: both have MWAbilityLink::PARTNER_CAST_FLAGS, which are triggered beyond this
    // test's exceptions.  A dry check with other flags would need the chat line and the aura removal below held back on Spell::IsMWDryCheck
    if (IsCrouchCheckSkippedAsTriggered(spell) == true)
        return false;
    bool isCrouched = player->HasAura(ConfigSystemCrouchSpellID);

    // Crouch is a toggle: casting it while crouched stands the player up, which needs room overhead.  Crouch is cast directly (TRIGGERED_CAST_DIRECTLY, see
    // above), so prepare's CheckCast (Spell.cpp:3661) is its only one: cast(true) skips the second (Spell.cpp:3782, 4003-4005) and the chat line goes out once
    if (spell->GetSpellInfo()->Id == ConfigSystemCrouchSpellID)
    {
        if (isCrouched == false)
            return false;
        if (HasRoomToStandUpFromCrouch(player) == false)
        {
            // A refusal with its own chat line: CUSTOM_ERROR with custom id 0 has no client text (never add SPELL_FAILED_CUSTOM_ERROR_0 to
            // GlobalStrings.lua), so the chat line stays the only message
            ChatHandler(player->GetSession()).PSendSysMessage("There isn't enough room to stand up here.");
            result = SPELL_FAILED_CUSTOM_ERROR;
            return true;
        }

        // Standing up is the toggle working, so the cast just ends quietly.  Crouch has no start recovery (StartRecoveryCategory and StartRecoveryTime 0),
        // so the client's DONT_REPORT path that skips RemoveStartCooldown leaves no lockout
        player->RemoveAurasDueToSpell(ConfigSystemCrouchSpellID);
        result = SPELL_FAILED_DONT_REPORT;
        return true;
    }

    // Nothing else can be cast while crouched (no chat line, so the stock reason and its text).  The test above lets the player's own press of another
    // ALLOW_CAST_WHILE_CASTING spell (Tracking, RO's Cast Cancel) reach this too
    if (isCrouched == true)
    {
        if (IsCastAllowedWhileCrouched(spell) == true)
            return false;
        result = SPELL_FAILED_NOT_STANDING;
        return true;
    }
    return false;
}

// The crouch's PACIFIED and SILENCED flags follow the crouch itself: set while the player is alive with the Crouch aura applied (HasAura only sees an
// applied aura, Unit.cpp:5787-5792), cleared otherwise unless a real pacify or silence aura holds them.  The core calls the apply hook for an aura that is
// not applied too (a refresh of an unapplied aura, Unit.cpp:4459-4460, or one removed during its own apply, :4601), and never calls the remove hook for an
// aura with no application (SpellAuras.cpp:559-569), so the flags are worked out here rather than set and cleared blindly.  Returns whether crouched
// The crouch holds its flags only while the unit is a living player with the Crouch aura applied
bool EverQuestMod::IsCrouchHoldingUnitFlags(Unit const* unit)
{
    return unit != nullptr && unit->IsPlayer() == true && unit->IsAlive() == true && ConfigSystemCrouchSpellID != 0 &&
        unit->HasAura(ConfigSystemCrouchSpellID) == true;
}

bool EverQuestHoldsUnitFlag(Unit const* unit, uint32 flag)
{
    if ((flag & (UNIT_FLAG_PACIFIED | UNIT_FLAG_SILENCED)) == 0)
        return false;
    return EverQuest->IsCrouchHoldingUnitFlags(unit);
}

// Whether mod-rowow holds the flag on the player (an RO status that pacifies or silences), so the crouch's clear must leave it.  Asked one bit at a time
// (ROWOWHoldsUnitFlag answers true for either bit of its flag)
static bool IsUnitFlagHeldByModRowow(Player const* player, uint32 flag)
{
#if EVERQUEST_HAS_MOD_ROWOW
    return ROWOWHoldsUnitFlag(player, flag);
#else
    (void)player;
    (void)flag;
    return false;
#endif
}

bool EverQuestMod::SyncCrouchFlags(Player* player)
{
    if (player == nullptr)
        return false;
    bool isCrouched = IsCrouchHoldingUnitFlags(player);
    if (isCrouched == true)
    {
        // Pacified stops melee swings and silenced greys out spells in the player's interface (the cast check above is what actually refuses them)
        player->SetUnitFlag(UNIT_FLAG_PACIFIED);
        player->SetUnitFlag(UNIT_FLAG_SILENCED);
        return true;
    }

    // Leave the flags to any real pacify or silence still on the player, and to mod-rowow's
    if (player->HasPacifyAura() == false && player->HasPacifySilenceAura() == false && IsUnitFlagHeldByModRowow(player, UNIT_FLAG_PACIFIED) == false)
        player->RemoveUnitFlag(UNIT_FLAG_PACIFIED);
    if (player->HasSilenceAura() == false && player->HasPacifySilenceAura() == false && IsUnitFlagHeldByModRowow(player, UNIT_FLAG_SILENCED) == false)
        player->RemoveUnitFlag(UNIT_FLAG_SILENCED);
    return false;
}

void EverQuestMod::HandleCrouchAuraApply(Unit* unit, Aura* aura)
{
    if (unit == nullptr || aura == nullptr || IsCrouchSpell(aura->GetId()) == false || unit->IsPlayer() == false)
        return;

    // Only a crouch that actually landed stops anything
    if (SyncCrouchFlags(unit->ToPlayer()) == false)
        return;

    // Stop the swing and whatever else is being cast or channeled (Crouch itself may still be the spell in progress)
    unit->AttackStop();
    for (uint32 i = CURRENT_MELEE_SPELL; i < CURRENT_MAX_SPELL; ++i)
    {
        Spell* currentSpell = unit->GetCurrentSpell(CurrentSpellTypes(i));
        if (currentSpell != nullptr && currentSpell->GetSpellInfo() != nullptr && IsCrouchSpell(currentSpell->GetSpellInfo()->Id) == false)
            unit->InterruptSpell(CurrentSpellTypes(i), false);
    }
}

void EverQuestMod::HandleCrouchAuraRemove(Unit* unit, Aura* aura)
{
    if (unit == nullptr || aura == nullptr || unit->IsPlayer() == false)
        return;

    // A real pacify or silence ending clears its flag even while the player is still crouched (this runs after the aura's effects
    // are taken off), so the sync puts the flags back for the crouch.  The sync, not a direct set, so the flags have one source and a dead player
    // (death removes auras after the death state is set, Unit.cpp:11184, 5416-5422) never gets them back
    if (IsCrouchSpell(aura->GetId()) == false)
    {
        if (IsPlayerCrouched(unit->ToPlayer()) == false)
            return;
        if (aura->HasEffectType(SPELL_AURA_MOD_PACIFY) == true || aura->HasEffectType(SPELL_AURA_MOD_SILENCE) == true ||
            aura->HasEffectType(SPELL_AURA_MOD_PACIFY_SILENCE) == true)
            SyncCrouchFlags(unit->ToPlayer());
        return;
    }

    // The application is already off the applied list here (Unit.cpp:4694 runs after it is taken off), so this clears the flags, leaving them to any
    // real pacify or silence still on the player
    SyncCrouchFlags(unit->ToPlayer());
}

void EverQuestMod::RemoveCrouchAtLogin(Player* player)
{
    // A character always logs in standing
    if (IsPlayerCrouched(player) == true)
        player->RemoveAurasDueToSpell(ConfigSystemCrouchSpellID);
}

void EverQuestMod::RemoveCrouchOnDeathOrResurrect(Player* player)
{
    // Death and revival always leave the player standing, as at login.  RemoveOwnedAura also takes a Crouch aura that was created but never applied
    // (cast on a dead player), which RemoveAurasDueToSpell would miss and which would otherwise apply about 500 ms after the revive
    if (player == nullptr || ConfigSystemCrouchSpellID == 0)
        return;
    player->RemoveOwnedAura(ConfigSystemCrouchSpellID);
    SyncCrouchFlags(player);
}

bool EverQuestMod::HandleCrouchCancelAuraPacketReceive(WorldSession* session, WorldPacket const& packet)
{
    // Standing up from the buff bar, or by pressing Crouch again (the client cancels an active aura spell instead of
    // casting it), needs the same headroom as the toggle.  Returns false to drop the packet.  CMSG_CANCEL_AURA is
    // handled in place on the world thread, outside the map update window
    if (IsEnabled == false || packet.GetOpcode() != CMSG_CANCEL_AURA || session == nullptr || ConfigSystemCrouchSpellID == 0)
        return true;
    Player* player = session->GetPlayer();
    if (IsPlayerCrouched(player) == false || player->IsInWorld() == false)
        return true;
    WorldPacket packetCopy(packet);
    packetCopy.rpos(0);
    uint32 spellID = 0;
    try
    {
        packetCopy >> spellID;
    }
    catch (ByteBufferException const&)
    {
        return true;
    }
    if (spellID != ConfigSystemCrouchSpellID || HasRoomToStandUpFromCrouch(player) == true)
        return true;
    ChatHandler(session).PSendSysMessage("There isn't enough room to stand up here.");
    return false;
}

bool EverQuestMod::HandleCrouchAttackSwingPacketReceive(WorldSession* session, WorldPacket const& packet)
{
    // A crouched player can't start a melee attack.  Returns false to drop the packet
    if (IsEnabled == false || packet.GetOpcode() != CMSG_ATTACKSWING || session == nullptr)
        return true;
    Player* player = session->GetPlayer();
    if (IsPlayerCrouched(player) == false)
        return true;
    player->SendMeleeAttackStop(nullptr);
    return false;
}
