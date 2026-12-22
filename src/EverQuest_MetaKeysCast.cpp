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

// MW-DEV T1314: the Meta keystones 67 Channeler's Focus, 69 Mindful Steps, 70 Astral Oscillation, 74 All for Others, on the core path.  See EverQuest_MetaKeys.h

#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"

class EverQuestMetaKeysCastGroup : public EverQuestMetaKeysGroup
{
};

EverQuestMetaKeysGroup* GetEverQuestMetaKeysCast()
{
    static EverQuestMetaKeysCastGroup group;
    return &group;
}
