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

// MergedWorlds EverQuest AA (research 36 D1720-D1724; 36-X6, Lane CoH; scratch\lane\36x6\PLAN-36X6.md): the hand-built abilities, whose spells the
// converter builds (SpellAAHandBuilt.cs) and the AA engine grants like any active's.
//   64001 Ranger's Focus (active-toggle): while up, ranged attacks have no minimum range.  Turned off, by a recast or a right click, it gives Ranger's
//         Reflex and stays off for a while
//   64002 Spellsword (aura): no code here, the carrier pass (RefreshAAEffects) puts its two auras on
//   64003 Intensified Skyfall (active-toggle): while up, a rain strikes everything in it on every wave (EverQuest_RainTargetBudgetScripts.cpp).  The
//         doubled mana cost is the spell's own
//   64004 Shadow Exchange (active-script): trade places with a pet, and what enemies put on the player goes to it
//   259   Area Taunt (active-script, one of TAKP's own; T1308): taunts every enemy near the player, who takes less damage for a while.  Its two spells
//         are built with the EverQuest Taunt (SpellCombatSkills.cs)
// A toggle whose rank leaves effect is taken off by RefreshAAEffects.  Everything here runs on the player's own thread

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Creature.h"
#include "DBCStructure.h"
#include "Log.h"
#include "MWMetaMgr.h"
#include "Pet.h"
#include "Player.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Unit.h"
#include "WorldPacket.h"

#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

namespace
{
    // The charmed creature that counts as a pet.  One the player is possessing does not: the player is seeing through it
    Unit* GetHeldCharm(Player* player)
    {
        Unit* charm = player->GetCharm();
        if (charm == nullptr || charm->IsCreature() == false || charm->HasUnitState(UNIT_STATE_POSSESSED) == true)
            return nullptr;
        return charm;
    }

    bool IsLivingPetInWorld(Unit const* pet)
    {
        return pet != nullptr && pet->IsCreature() == true && pet->IsAlive() == true && pet->IsInWorld() == true;
    }
}

bool EverQuestAAMod::HandleSystemConfigRow(std::string const& key, std::string const& value)
{
    uint32 number = uint32(std::max(0, atoi(value.c_str())));
    if (key == "AAHandBuiltRangerReflexSpellId")
        HandBuiltRangersReflexSpellID = number;
    else if (key == "AAHandBuiltRangerFocusReactivateCooldownInMS")
        HandBuiltRangersFocusReactivateCooldownInMS = number;
    else if (key == "AAHandBuiltShadowExchangeMaxDistanceInYards")
        HandBuiltShadowExchangeMaxDistanceInYards = number;
    else if (key == "CombatSkillAreaTauntSpellID")
        AreaTauntSpellID = number;
    else if (key == "CombatSkillAreaTauntGuardSpellID")
        AreaTauntGuardSpellID = number;
    else
        return false;
    return true;
}

// ResolveCatalogSpells, with the spell store loaded
void EverQuestAAMod::ResolveHandBuiltSpells()
{
    Catalog.ToggleSpellIDs.clear();
    Catalog.HandBuiltSpellIDs.clear();
    Catalog.RangersFocusSpellID = 0;
    Catalog.IntensifiedSkyfallSpellID = 0;
    Catalog.ShadowExchangeSpellID = 0;
    Catalog.AreaTauntButtonSpellID = 0;
    if (Active == false)
        return;
    for (auto const& rankPair : Catalog.Ranks)
    {
        EverQuestAARank const& rank = rankPair.second;
        EverQuestAAAbility const* ability = Catalog.GetAbility(rank.AAID);
        if (ability == nullptr || rank.SpellID == 0)
            continue;
        if (EverQuestAACatalog::IsHandMadeAAID(rank.AAID) == true)
            Catalog.HandBuiltSpellIDs.insert(rank.SpellID);
        if (ability->Kind != EQ_AA_KIND_ACTIVE_TOGGLE)
            continue;
        // Live or not: one that stopped being live has its aura taken off
        Catalog.ToggleSpellIDs.insert(rank.SpellID);
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(rank.SpellID);
        if (ability->Live == true && spellInfo != nullptr && spellInfo->HasEffect(SPELL_EFFECT_APPLY_AURA) == false)
            Catalog.SpellFindings.push_back(fmt::format("ability {} rank {}: kind active-toggle, but spell {} applies no aura", rank.AAID, uint32(rank.Rank), rank.SpellID));
    }
    for (auto const& effectPair : Catalog.Effects)
        if (EverQuestAACatalog::IsHandMadeAAID(effectPair.second.AAID) == true && effectPair.second.Carrier != 0)
            Catalog.HandBuiltSpellIDs.insert(effectPair.second.Carrier);

    if (EverQuestAARank const* focusRank = Catalog.GetRank(EQ_AA_HAND_BUILT_RANGERS_FOCUS, 1))
        Catalog.RangersFocusSpellID = focusRank->SpellID;
    if (EverQuestAARank const* skyfallRank = Catalog.GetRank(EQ_AA_HAND_BUILT_INTENSIFIED_SKYFALL, 1))
        Catalog.IntensifiedSkyfallSpellID = skyfallRank->SpellID;
    if (EverQuestAARank const* exchangeRank = Catalog.GetRank(EQ_AA_HAND_BUILT_SHADOW_EXCHANGE, 1))
        Catalog.ShadowExchangeSpellID = exchangeRank->SpellID;
    if (Catalog.RangersFocusSpellID != 0 && sSpellMgr->GetSpellInfo(HandBuiltRangersReflexSpellID) == nullptr)
        Catalog.SpellFindings.push_back(fmt::format("ability {}: Ranger's Reflex, spell {} (AAHandBuiltRangerReflexSpellId), is not in the spell store",
            EQ_AA_HAND_BUILT_RANGERS_FOCUS, HandBuiltRangersReflexSpellID));

    // T1308: Area Taunt needs both its spells.  MarkUnhandledAbilities could only ask whether their ids are set, as the spell store is loaded after it
    auto tauntIt = Catalog.Abilities.find(EQ_AA_AREA_TAUNT);
    EverQuestAARank const* tauntRank = Catalog.GetRank(EQ_AA_AREA_TAUNT, 1);
    if (tauntIt == Catalog.Abilities.end() || tauntRank == nullptr)
        return;
    if (IsHandBuiltScriptHandled(EQ_AA_AREA_TAUNT) == false)
        LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: Area Taunt ({}) is not yet available, this world has no spells for it (systemconfigs CombatSkillAreaTauntSpellID {}, CombatSkillAreaTauntGuardSpellID {})",
            EQ_AA_AREA_TAUNT, AreaTauntSpellID, AreaTauntGuardSpellID);
    else if (sSpellMgr->GetSpellInfo(AreaTauntSpellID) != nullptr && sSpellMgr->GetSpellInfo(AreaTauntGuardSpellID) != nullptr)
        Catalog.AreaTauntButtonSpellID = tauntRank->SpellID;
    else
    {
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: Area Taunt ({}) is not yet available, as the spell store lacks one of its spells (systemconfigs CombatSkillAreaTauntSpellID {}, CombatSkillAreaTauntGuardSpellID {})",
            EQ_AA_AREA_TAUNT, AreaTauntSpellID, AreaTauntGuardSpellID);
        // As MarkUnhandledAbilities leaves an ability nothing handles
        EverQuestAAAbility& ability = tauntIt->second;
        if (ability.NotYetAvailable == false)
        {
            ability.NotYetAvailable = true;
            --Catalog.ScriptHandledCount;
            ++Catalog.ScriptUnhandledCount;
            if (EverQuest->ConfigAASellUnhandledScripts == false && ability.Live == true)
            {
                ability.Live = false;
                ++Catalog.ScriptWithheldCount;
            }
        }
    }
}

bool EverQuestAAMod::IsHandBuiltExemptSpell(uint32 spellID) const
{
    if (spellID == 0)
        return false;
    return spellID == HandBuiltRangersReflexSpellID || Catalog.HandBuiltSpellIDs.count(spellID) != 0;
}

// Whether this module granted the spell for a rank in effect.  Ask only for a hand-built spell: it creates the player's AA state
bool EverQuestAAMod::IsAASpellGranted(Player* player, uint32 spellID)
{
    return Active == true && GetPlayerState(player)->GrantedSpellIDs.count(spellID) != 0;
}

bool EverQuestAAMod::HandleHandBuiltCheckCast(Player* player, Spell const* spell, SpellCastResult& res)
{
    if (Active == false || player == nullptr || spell == nullptr || spell->GetSpellInfo() == nullptr)
        return false;
    uint32 spellID = spell->GetSpellInfo()->Id;

    if (Catalog.ToggleSpellIDs.count(spellID) != 0 && spell->IsTriggered() == false)
    {
        // Cast while it is up: taken off right here, and the cast is refused without a message.  The core asks this before its cooldown test, so a toggle can
        // always be turned off
        if (player->HasAura(spellID) == true)
        {
            // CoH-Q3: a dry check (29-L C6) leaves the toggle up, with no Ranger's Reflex and no lockout, and gives the same answer
            if (spell->IsMWDryCheck() == false)
            {
                player->RemoveAurasDueToSpell(spellID);
                if (spellID == Catalog.RangersFocusSpellID)
                    HandleRangersFocusOff(player);
            }
            res = SPELL_FAILED_DONT_REPORT;
            return true;
        }
        if (IsAASpellGranted(player, spellID) == false)
        {
            res = SPELL_FAILED_SPELL_UNAVAILABLE;
            return true;
        }
        return false;
    }

    if (Catalog.ShadowExchangeSpellID != 0 && spellID == Catalog.ShadowExchangeSpellID)
    {
        if (IsAASpellGranted(player, spellID) == false)
        {
            res = SPELL_FAILED_SPELL_UNAVAILABLE;
            return true;
        }
        bool isOutOfRange = false;
        if (GetShadowExchangePet(player, isOutOfRange) == nullptr)
        {
            res = isOutOfRange == true ? SPELL_FAILED_OUT_OF_RANGE : SPELL_FAILED_NO_PET;
            return true;
        }
    }
    return false;
}

void EverQuestAAMod::HandleHandBuiltAuraCancel(Player* player, uint32 spellID)
{
    // Intensified Skyfall just ends.  A recast takes the aura off in the default mode, so it never comes here as well
    if (Active == false || player == nullptr || spellID == 0 || spellID != Catalog.RangersFocusSpellID)
        return;
    HandleRangersFocusOff(player);
}

// Turning Ranger's Focus off gives Ranger's Reflex (parry and melee haste for the switch to melee), and it cannot come back on for a while.  The lockout is
// not the rank's reuse_s, which would start when it is turned on
void EverQuestAAMod::HandleRangersFocusOff(Player* player)
{
    if (player == nullptr || player->IsInWorld() == false || IsAASpellGranted(player, Catalog.RangersFocusSpellID) == false)
        return;
    if (HandBuiltRangersReflexSpellID != 0 && player->IsAlive() == true)
        player->CastSpell(player, HandBuiltRangersReflexSpellID, true);
    if (HandBuiltRangersFocusReactivateCooldownInMS == 0)
        return;
    player->AddSpellCooldown(Catalog.RangersFocusSpellID, 0, HandBuiltRangersFocusReactivateCooldownInMS);
    WorldPacket cooldownPacket;
    player->BuildCooldownPacket(cooldownPacket, SPELL_COOLDOWN_FLAG_NONE, Catalog.RangersFocusSpellID, HandBuiltRangersFocusReactivateCooldownInMS);
    player->SendDirectMessage(&cooldownPacket);
}

// Ranged attacks (the ranged slot's shots and anything of the ranged damage class) in melee.  The client drops the same minimum range while the aura is up (its
// Dummy carries EQ_SPELLDUMMYTYPE_RANGERFOCUS), so both sides agree
void EverQuestAAMod::HandleRangersFocusIgnoreMinRange(Spell const* spell, bool& ignoreMinRange) const
{
    if (Active == false || Catalog.RangersFocusSpellID == 0 || ignoreMinRange == true || spell == nullptr || spell->GetCaster() == nullptr || spell->GetCaster()->IsPlayer() == false)
        return;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr)
        return;
    if (spellInfo->HasAttribute(SPELL_ATTR0_USES_RANGED_SLOT) == false && spellInfo->DmgClass != SPELL_DAMAGE_CLASS_RANGED)
        return;
    if (spell->GetCaster()->ToPlayer()->HasAura(Catalog.RangersFocusSpellID) == true)
        ignoreMinRange = true;
}

bool EverQuestAAMod::IsIntensifiedSkyfallOn(Unit const* caster) const
{
    if (Active == false || Catalog.IntensifiedSkyfallSpellID == 0 || caster == nullptr || caster->IsPlayer() == false)
        return false;
    return caster->HasAura(Catalog.IntensifiedSkyfallSpellID);
}

// Shadow Exchange's pet (D1734, D1724): the selected one of the player's pets (the pet, the charmed creature, or a module's pet), else the pet, else the
// charmed creature.  It has to be alive, on the same map and close enough
Unit* EverQuestAAMod::GetShadowExchangePet(Player* player, bool& isOutOfRange)
{
    isOutOfRange = false;
    if (player == nullptr)
        return nullptr;
    Unit* ownPet = player->GetPet();
    Unit* charm = GetHeldCharm(player);
    Unit* selected = player->GetSelectedUnit();
    Unit* pet = nullptr;
    if (IsLivingPetInWorld(selected) == true && (selected == ownPet || selected == charm || player->IsModulePet(selected->ToCreature()) == true))
        pet = selected;
    else if (IsLivingPetInWorld(ownPet) == true)
        pet = ownPet;
    else if (IsLivingPetInWorld(charm) == true)
        pet = charm;

    // A near teleport only ever works inside one map
    if (pet == nullptr || pet->FindMap() != player->FindMap())
        return nullptr;

    // A pet left across the zone must not make this a free escape
    if (HandBuiltShadowExchangeMaxDistanceInYards > 0 && player->IsWithinDist3d(pet, float(HandBuiltShadowExchangeMaxDistanceInYards)) == false)
    {
        isOutOfRange = true;
        return nullptr;
    }
    return pet;
}

// Every harmful effect an enemy put on the player moves onto the pet, with the duration and stacks it has left
void EverQuestAAMod::MoveEnemyAurasToPet(Player* player, Unit* pet)
{
    // What to move is gathered first: applying and removing auras changes the map being walked
    std::vector<std::pair<uint32, ObjectGuid>> aurasToMove;
    for (auto const& auraPair : player->GetAppliedAuras())
    {
        Aura const* aura = auraPair.second != nullptr ? auraPair.second->GetBase() : nullptr;
        SpellInfo const* spellInfo = aura != nullptr ? aura->GetSpellInfo() : nullptr;
        if (spellInfo == nullptr || spellInfo->IsPositive() == true || spellInfo->IsPassive() == true || spellInfo->HasAreaAuraEffect() == true)
            continue;
        if (aura->IsPermanent() == true || aura->GetCasterGUID().IsEmpty() == true || aura->GetCasterGUID() == player->GetGUID())
            continue;
        // The modules' own bookkeeping auras stay: an AA carrier, a Meta mechanic's
        if (Catalog.CarrierSpellIDs.count(aura->GetId()) != 0 || MWMetaMechanics::IsMechanicSpell(aura->GetId()) == true)
            continue;
        // An illusion's look is only cosmetic, and the effect it came with rides its own aura
        if (EverQuest->GetSpellDataForSpellID(aura->GetId()).IllusionFormEQRaceID != 0)
            continue;
        // Control effects that make no sense on a pet
        if (spellInfo->HasAura(SPELL_AURA_MOD_CHARM) == true || spellInfo->HasAura(SPELL_AURA_MOD_POSSESS) == true || spellInfo->HasAura(SPELL_AURA_AOE_CHARM) == true
            || spellInfo->HasAura(SPELL_AURA_MOD_POSSESS_PET) == true)
            continue;
        aurasToMove.emplace_back(aura->GetId(), aura->GetCasterGUID());
    }

    for (auto const& auraToMove : aurasToMove)
    {
        // What the pet took so far may have killed it (a damage over time that ticks on apply is enough)
        if (pet->IsAlive() == false || pet->IsInWorld() == false)
            return;
        // Looked up again rather than held: the pet's copy can remove auras from either side
        Aura* aura = player->GetAura(auraToMove.first, auraToMove.second);
        if (aura == nullptr)
            continue;
        Unit* caster = aura->GetCaster();
        if (caster == nullptr || caster->IsFriendlyTo(player) == true)
            continue;

        // An immune pet gets no copy, and then the player keeps the effect
        int32 maxDuration = aura->GetMaxDuration();
        int32 duration = aura->GetDuration();
        uint8 stackAmount = aura->GetStackAmount();
        Aura* petAura = caster->AddAura(aura->GetSpellInfo(), MAX_EFFECT_MASK, pet);
        if (petAura == nullptr || petAura->IsRemoved() == true)
            continue;
        petAura->SetMaxDuration(maxDuration);
        petAura->SetDuration(duration);
        if (stackAmount > 1)
            petAura->SetStackAmount(stackAmount);
        petAura->SetNeedClientUpdateForTargets();
        player->RemoveAura(auraToMove.first, auraToMove.second);
    }
}

void EverQuestAAMod::HandleHandBuiltCast(Player* player, uint32 spellID)
{
    if (Active == false || player == nullptr || spellID == 0 || (spellID != Catalog.ShadowExchangeSpellID && spellID != Catalog.AreaTauntButtonSpellID))
        return;
    if (IsAASpellGranted(player, spellID) == false)
        return;

    // T1308, Area Taunt: the player is guarded before the enemies turn, and with no enemy near too.  Both are triggered, so neither waits for a global cooldown
    if (spellID == Catalog.AreaTauntButtonSpellID)
    {
        player->CastSpell(player, AreaTauntGuardSpellID, true);
        player->CastSpell(player, AreaTauntSpellID, true);
        return;
    }

    bool isOutOfRange = false;
    Unit* pet = GetShadowExchangePet(player, isOutOfRange);
    if (pet == nullptr)
        return;

    // Both positions are read before anything moves
    float playerX = player->GetPositionX();
    float playerY = player->GetPositionY();
    float playerZ = player->GetPositionZ();
    float playerOrientation = player->GetOrientation();
    float petX = pet->GetPositionX();
    float petY = pet->GetPositionY();
    float petZ = pet->GetPositionZ();
    float petOrientation = pet->GetOrientation();

    // The effects move first, while both stand where they were: a teleport can run scripts that drop either one.  Each step can kill the pet or the player, so the
    // pet is found again after it.  Effects moved without a swap is the right outcome then: the pet did take them
    MoveEnemyAurasToPet(player, pet);
    if (player->IsInWorld() == false || player->IsAlive() == false || GetShadowExchangePet(player, isOutOfRange) != pet)
        return;
    player->MoveModuleEnemyEffectsToPet(pet);   // What the other worlds' modules keep outside the core's auras (36-X10, 36-X11)
    if (player->IsInWorld() == false || player->IsAlive() == false || GetShadowExchangePet(player, isOutOfRange) != pet)
        return;

    pet->NearTeleportTo(playerX, playerY, playerZ, playerOrientation);
    player->NearTeleportTo(petX, petY, petZ, petOrientation);
}
