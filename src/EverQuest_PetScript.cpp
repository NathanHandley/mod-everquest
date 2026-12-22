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
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SpellMgr.h"

#include "EverQuest.h"

using namespace std;

class EverQuest_PetScript : public PetScript
{
public:
    EverQuest_PetScript() : PetScript("EverQuest_PetScript") {}

    void OnInitStatsForLevel(Guardian* guardian, uint8 /*petlevel*/) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (guardian == nullptr)
            return;

        // Skip non-EQ pets
        if (EverQuest->HasPetDataForCreatureTemplateID(guardian->GetEntry()) == false)
            return;

        // Every warlock minion family learns this same set of scaling passives, so EQ pets get them too
        guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_SCALING_01, guardian);
        guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_SCALING_02, guardian);
        guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_SCALING_03, guardian);
        guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_SCALING_04, guardian);
        guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_SCALING_05, guardian);

        // The warlock minion passives that owner talents reach through their spell modifiers or procs (Fel Vitality, Demonic Tactics, Improved Demonic Tactics and Demonic Pact).
        // They do nothing without those talents.  Added here, ahead of the stat update and full heal, so the Stamina increase is already in the pet's starting health
        if (EverQuest->ConfigSpellTalentAlignmentEnabled == true)
        {
            guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_STAMINA_PASSIVE, guardian);
            guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_INTELLECT_PASSIVE, guardian);
            guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_CRIT_PASSIVE, guardian);
            guardian->AddAura(EQ_SPELL_ID_WARLOCK_PET_DEMONIC_PACT, guardian);
        }
    }

    void OnCalculateMaxTalentPointsForLevel(Pet* pet, uint8 level, uint8& points) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // Keep the pet's own talent points during its owner's mentorship, and the ones held before its owner lost any levels to death
        EverQuest->AdjustPetTalentPointsForHeldLevel(pet, level, points);
    }

    void OnPetAddToWorld(Pet* pet) override
    {
        if (EverQuest->IsEnabled == false)
            return;

        // A warder takes the look of its owner's people.  This comes first, as the fidget silence swaps whichever display the pet ends up with
        if (EverQuest->HasPetDataForCreatureTemplateID(pet->GetCreatureTemplate()->Entry) == true
            && EverQuest->GetPetDataForCreatureTemplateID(pet->GetCreatureTemplate()->Entry).NamingType == EQ_PET_NAMING_TYPE_WARDER)
            EverQuest->ApplyWarderLookToPet(pet);

        // Pets do not play idle (fidget) sounds while under player control
        EverQuest->UpdatePetFidgetSilence(pet);

        // Skip non-EQ pets
        if (EverQuest->HasPetDataForCreatureTemplateID(pet->GetCreatureTemplate()->Entry) == false)
            return;

        // The scaling auras went on before the pet could find its owner, so they hold nothing from the owner's stats yet.  Luclin on only, as an expansion 2 server
        // stays as it is
        if (EverQuest->IsLuclinServer() == true)
            EverQuest->RefreshPetScalingFromOwner(pet);

        // Random pet names
        EverQuestPet petData = EverQuest->GetPetDataForCreatureTemplateID(pet->GetCreatureTemplate()->Entry);

        // Make sure the real name shows, and generate when the pet still carries the random placeholder
        if (petData.NamingType == EQ_PET_NAMING_TYPE_RANDOM && pet->GetName() == pet->GetCreatureTemplate()->Name)
            pet->SetName(sObjectMgr->GeneratePetName(pet->GetCreatureTemplate()->Entry));
        // The pet number (HasPetUI and the pet bar on the client).  24-P2b (T312 O-a): kept on purpose.  The core sets it only for a permanent pet, and an EQ pet
        // with no owning class (Bane of Tunare, the sourceless pet spells, T312 O-c) is not permanent, so without this line it would lose its frame's bar
        if (pet->GetCharmInfo() != nullptr && pet->GetCharmInfo()->GetPetNumber() != 0)
            pet->SetUInt32Value(UNIT_FIELD_PETNUMBER, pet->GetCharmInfo()->GetPetNumber());

        // Pet equipment
        if (petData.MainhandItemTemplateID != 0)
            pet->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0, petData.MainhandItemTemplateID);
        if (petData.OffhandItemTemplateID != 0)
            pet->SetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 1, petData.OffhandItemTemplateID);

        if (EverQuest->ConfigSpellTalentAlignmentEnabled == true)
        {
            Unit* owner = pet->GetOwner();
            if (owner != nullptr && owner->IsPlayer() == true)
            {
                // Warlock "Unholy Power" (and other talent modifying the pet passive) need this
                pet->CastSpell(pet, EQ_SPELL_ID_WARLOCK_TAMED_PET_PASSIVE, true);

                // Warlock "Soul Link" applies to freshly summoned pets
                for (PetAura const* petAura : owner->m_petAuras)
                    pet->CastPetAura(petAura);
            }
        }
    }
};

void AddEverQuestPetScripts()
{
    new EverQuest_PetScript();
}
