//  Author: Nathan Handley (nathanhandley@protonmail.com)
//  Copyright (c) 2025 Nathan Handley
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <http://www.gnu.org/licenses/>.

// MW-DEV T1314: the Meta keystones 71 Spreading Misery, 73 Protective Inheritance, 75 Life Splash, 77 Identity Symbiosis, on the core path.  See EverQuest_MetaKeys.h
// They act between units of every world, so the code is the core's: MWMetaLink.h (71, 73, 75) and MWAbilityLink::GetSymbiosisLock (77).  Their numbers are the
// MetaMech<Name>* rows, which EverQuestMetaMod::FillRegistry hands to the core's registry.  Only the GM view's lines are left here

#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"
#include "MWMetaLink.h"

class EverQuestMetaKeysLinkGroup : public EverQuestMetaKeysGroup
{
public:
    void BuildStateLines(Player* player, std::vector<std::string>& lines) override
    {
        MWMetaLink::BuildStateLines(player, lines);
    }
};

EverQuestMetaKeysGroup* GetEverQuestMetaKeysLink()
{
    static EverQuestMetaKeysLinkGroup group;
    return &group;
}
