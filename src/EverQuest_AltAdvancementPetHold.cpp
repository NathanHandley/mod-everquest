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

// MergedWorlds EverQuest AA 288, Pet Discipline (T1555): "/pet hold" (the client sends .eqpethold).  Every pet of the player stops its fight and stays out
// of fights, also when it or its owner is hit, until the player's next attack order.
// The hold is the core's Passive stance, so every pet's own AI keeps it; the stance from before comes back with the attack order (CMSG_PET_ACTION, before
// the order itself is carried out), and at logout, as the core saves a pet's stance.  A stance the player picks meanwhile stays: only a pet that is still
// passive gets its old one back.  All of the player's pets: the class pets, a charmed creature, summoned guardians, and another game's pets (module
// guardians), whose module carries the stance out itself, for all of them at once

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "CharmInfo.h"
#include "Chat.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "MWMetaPetKeys.h"
#include "MWModuleGuardians.h"
#include "Pet.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "WorldSession.h"

#include <limits>
#include <set>
#include <vector>

namespace
{
    // The pets that take orders.  Not a creature the player steers or rides, and no totem
    std::vector<Creature*> GetOrderedPets(Player* player)
    {
        std::vector<Creature*> pets;
        for (Unit* unit : player->m_Controlled)
        {
            Creature* pet = unit != nullptr ? unit->ToCreature() : nullptr;
            if (pet == nullptr || pet->IsAlive() == false || pet->IsInWorld() == false || pet->GetMap() != player->GetMap() || pet->GetCharmInfo() == nullptr
                || pet->IsTotem() == true || pet->isPossessed() == true || player->IsOnVehicle(pet) == true)
                continue;
            pets.push_back(pet);
        }
        return pets;
    }

    // A pet put away and brought back (a mount, a change of map) keeps its number, not its GUID
    uint64 GetHoldKey(Creature* pet)
    {
        uint32 const petNumber = pet->GetCharmInfo()->GetPetNumber();
        return petNumber != 0 ? uint64(petNumber) : pet->GetGUID().GetRawValue();
    }

    ReactStates GetStance(Creature* pet)
    {
        return pet->GetCharmInfo()->HasShownReactState() == true ? pet->GetCharmInfo()->GetShownReactState() : pet->GetReactState();
    }

    void SetModulePetsStance(Player* player, Creature* pet, ReactStates stance)
    {
        MWModuleGuardians::PetCommandScope scope(player->GetSession(), MW_PET_COMMAND_CAST_ACTION);
        sScriptMgr->OnPlayerBeforePetCommand(player, pet, ACT_REACTION, stance, ObjectGuid::Empty, nullptr);
    }

    // The bar shows the stance the server last sent
    void SendPetBar(Player* player)
    {
        if (player->GetCharmGUID().IsEmpty() == false)
            player->CharmSpellInitialize();
        else if (player->GetPet() != nullptr)
            player->PetSpellInitialize();
    }
}

// The player's command
void EverQuestAAMod::HandlePetHold(Player* player)
{
    ChatHandler chat(player->GetSession());
    std::map<uint16, uint8> effectiveRanks;
    ComputeEffectiveRanks(player, effectiveRanks);
    auto rankIt = effectiveRanks.find(EQ_AA_PET_DISCIPLINE);
    EverQuestAAAbility const* ability = Catalog.GetAbility(EQ_AA_PET_DISCIPLINE);
    if (rankIt == effectiveRanks.end() || rankIt->second == 0 || ability == nullptr || ability->Live == false)
    {
        chat.SendSysMessage("You need the EverQuest ability Pet Discipline for that.");
        return;
    }
    std::vector<Creature*> const pets = GetOrderedPets(player);
    if (pets.empty() == true)
    {
        chat.SendSysMessage("You have no pet.");
        return;
    }

    // Every stance is read before the first order, as another game's module changes all its pets with one
    std::map<uint64, uint8>& heldPets = GetPlayerState(player)->HeldPetStances;
    std::set<uint8> orderedWorlds;
    std::vector<Creature*> obeying;
    bool isRefused = false;
    for (Creature* pet : pets)
    {
        if (MWMetaPetKeys::RefuseCommand(player, pet, ACT_REACTION, REACT_PASSIVE) == true)
        {
            isRefused = true; // Meta's Focused Commander: no order below full health.  It says so itself
            continue;
        }
        obeying.push_back(pet);
        heldPets.emplace(GetHoldKey(pet), uint8(GetStance(pet))); // Held already: the stance from before stays
    }
    if (obeying.empty() == true)
    {
        if (isRefused == false)
            chat.SendSysMessage("You have no pet.");
        return;
    }
    for (Creature* pet : obeying)
    {
        if (MWModuleGuardians::IsOwnedBy(pet, player) == true)
        {
            if (orderedWorlds.insert(MWModuleGuardians::GetWorld(pet)).second == true)
                SetModulePetsStance(player, pet, REACT_PASSIVE);
            continue;
        }
        // As WorldSession::HandlePetActionHelper does it for the Passive button
        pet->AttackStop();
        if (pet->ToPet() != nullptr)
            pet->ToPet()->ClearCastWhenWillAvailable();
        pet->ClearInPetCombat();
        pet->SetReactState(REACT_PASSIVE);
    }
    SendPetBar(player);
    chat.SendSysMessage(obeying.size() == 1 ? "Your pet holds until your next attack order." : "Your pets hold until your next attack order.");
}

// The next attack order, or the logout: whoever is still passive gets the stance from before.  A pet that isn't there just now (its owner is mounted, or its
// class is not seated) stays on the list for a later order; at the logout its saved stance is set instead, as the list ends there
void EverQuestAAMod::EndPetHold(Player* player, bool isLogout)
{
    if (Active == false)
        return;
    std::map<uint64, uint8>& heldPets = GetPlayerState(player)->HeldPetStances;
    if (heldPets.empty() == true)
        return;
    std::set<uint8> orderedWorlds;
    for (Creature* pet : GetOrderedPets(player))
    {
        auto heldIt = heldPets.find(GetHoldKey(pet));
        if (heldIt == heldPets.end())
            continue;
        ReactStates const stance = ReactStates(heldIt->second);
        heldPets.erase(heldIt);
        if (stance == REACT_PASSIVE)
            continue;
        if (MWModuleGuardians::IsOwnedBy(pet, player) == true)
        {
            if (GetStance(pet) == REACT_PASSIVE && orderedWorlds.insert(MWModuleGuardians::GetWorld(pet)).second == true)
                SetModulePetsStance(player, pet, stance);
        }
        else if (pet->GetReactState() == REACT_PASSIVE)
            pet->SetReactState(stance);
    }
    SendPetBar(player);
    if (isLogout == false)
        return;
    for (auto const& heldPair : heldPets)
        if (heldPair.first <= std::numeric_limits<uint32>::max() && heldPair.second != REACT_PASSIVE) // A pet number.  A GUID's creature is never saved
            CharacterDatabase.Execute("UPDATE character_pet SET Reactstate = {} WHERE id = {} AND owner = {} AND Reactstate = {}", uint32(heldPair.second), heldPair.first,
                player->GetGUID().GetCounter(), uint32(REACT_PASSIVE));
    heldPets.clear();
}
