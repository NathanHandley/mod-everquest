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

// MW-DEV 66f (research 20 chunk 20.4; 66e design 5.2 and 6.2; MWDevNotes 66f plan, Lane CoH): Norrath's transmog.  World 5's appearance handler is
// mod-everquest's: the stock slot table over D705's eleven slots (no Shoulder, Shirt or Tabard), with no other world's armor offered (D806: WoW armor
// is not a Norrath look; WoW weapons and held items are), the head keyed by its helm style (three looks by armor material), and the previews dressed
// as the identity's own EverQuest body (E19).  Without the module (or with it disabled) world 5 has no transmog: the core then registers its rig
// stand-in on a self-test server only

#include "EverQuest.h"
#include "ByteBuffer.h"
#include "ItemTemplate.h"
#include "MWAppearance.h"
#include "Player.h"

namespace
{
    // D705: Head (the helm style), Back, Chest, Wrist, Hands, Waist, Legs, Feet, Main Hand, Off Hand, Ranged
    constexpr uint32 NorrathLookSlotMask =
        (1u << EQUIPMENT_SLOT_HEAD) | (1u << EQUIPMENT_SLOT_BACK) | (1u << EQUIPMENT_SLOT_CHEST) | (1u << EQUIPMENT_SLOT_WRISTS) |
        (1u << EQUIPMENT_SLOT_HANDS) | (1u << EQUIPMENT_SLOT_WAIST) | (1u << EQUIPMENT_SLOT_LEGS) | (1u << EQUIPMENT_SLOT_FEET) |
        (1u << EQUIPMENT_SLOT_MAINHAND) | (1u << EQUIPMENT_SLOT_OFFHAND) | (1u << EQUIPMENT_SLOT_RANGED);

    // A head look's key: the helm style the EverQuest body draws (0 none, 1 leather, 2 mail, 3 plate), kept apart from any display id (E4)
    constexpr uint32 NorrathHelmLookKeyBase = 0x48000000;

    // E19's body, version 1 (9 bytes): u8 version, u8 ChrRace, u8 gender, u8 face, u8 hair style, u8 hair color, u8 facial hair, u8 skin, u8 EQ race
    constexpr uint8 NorrathPreviewBodyVersion = 1;

    class EverQuestNorrathAppearanceHandler : public MWStockSlotAppearanceHandler
    {
    public:
        EverQuestNorrathAppearanceHandler() : MWStockSlotAppearanceHandler(MW_WORLD_NORRATH, NorrathLookSlotMask, false) { }

        char const* GetName() const override { return "mod-everquest Norrath"; }

        uint32 GetLookKey(ItemTemplate const* proto, uint8 slot) const override
        {
            if (slot == EQUIPMENT_SLOT_HEAD)
                return NorrathHelmLookKeyBase | EverQuest->GetIllusionHelmHairStyleForHeadItem(proto);
            return MWStockSlotAppearanceHandler::GetLookKey(proto, slot);
        }

        // E19: the display the identity's own body draws: an EverQuest item's race-native display, the helm style for the head; 0 (Item.dbc) for a WoW
        // weapon or held item.  The player's own thread
        uint32 GetPreviewValue(Player const* player, ItemTemplate const* proto, uint8 slot) const override
        {
            if (proto == nullptr)
                return 0;
            if (slot == EQUIPMENT_SLOT_HEAD)
                return EverQuest->GetIllusionHelmHairStyleForHeadItem(proto);
            if (EverQuest->ItemTemplatesByEntryID.find(proto->ItemId) == EverQuest->ItemTemplatesByEntryID.end())
                return 0;
            EverQuestIllusionCharacter const* body = GetBody(player);
            if (body == nullptr)
                return proto->DisplayInfoID;
            return EverQuest->GetIllusionNativeItemDisplayID(proto->DisplayInfoID, body->ChrRaceID, body->Gender);
        }

        // E19: the mirror's race and choices, as the character's own illusion shows them (no helm: a preview cell dresses its own head)
        void BuildPreviewBody(Player const* player, ByteBuffer& out) const override
        {
            EverQuestIllusionCharacter const* body = GetBody(player);
            if (body == nullptr)
                return;
            Player* mutablePlayer = const_cast<Player*>(player);    // the module's lookups take Player*; they only read
            EverQuestPlayerStartOptionState const originState = EverQuest->GetPlayerOriginState(mutablePlayer);
            uint8 hairStyle = 0, hairColor = 0, facialHair = 0, skin = 0;
            EverQuest->GetIllusionLookBytes(originState, EverQuest->GetEQIdentityGender(mutablePlayer), body->ChrRaceID, 0, hairStyle, hairColor, facialHair,
                skin);
            uint32 face = EverQuest->GetIllusionFaceIDForPlayer(mutablePlayer);
            if (EverQuest->IsIllusionFaceValid(body, face) == false)
                face = 0;
            out << uint8(NorrathPreviewBodyVersion) << uint8(body->ChrRaceID) << uint8(body->Gender) << uint8(face) << hairStyle << hairColor << facialHair
                << skin << uint8(originState.EQRaceID);
        }

        // E17: the applied Norrath looks changed: redraw the illusion now rather than at the next gear poll.  Memory and packets only
        void OnAppliedLooksChanged(Player* player, uint32 /*changedSlots*/, uint8 /*cause*/) override
        {
            EverQuest->RefreshIllusionGearDisplayForPlayer(player);
        }

    private:
        // The identity's own EverQuest body (its EQ race at its EverQuest gender); nullptr for a character with no EQ race
        static EverQuestIllusionCharacter const* GetBody(Player const* player)
        {
            Player* mutablePlayer = const_cast<Player*>(player);
            EverQuestPlayerStartOptionState const originState = EverQuest->GetPlayerOriginState(mutablePlayer);
            if (originState.EQRaceID == 0)
                return nullptr;
            return EverQuest->GetIllusionCharacterForRaceAndGender(originState.EQRaceID, EverQuest->GetEQIdentityGender(mutablePlayer));
        }
    };
}

// At startup only (OnAfterConfigLoad, not a reload), once the module's tables are loaded.  The core refuses a second, different handler for a world
void EverQuestMod::RegisterNorrathAppearanceHandler()
{
    static EverQuestNorrathAppearanceHandler handler;
    MWAppearance::RegisterHandler(MW_WORLD_NORRATH, &handler);
    LOG_INFO("module.EverQuest", "EverQuestMod registered the Norrath appearance handler (11 slots; no other world's armor offered)");
}
