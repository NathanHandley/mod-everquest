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

#ifndef EVERQUEST_FOCUS_H
#define EVERQUEST_FOCUS_H

#include "Common.h"

#include <vector>

// An EverQuest focus: one effect that changes its owner's own spells, held to its limits.  A worn item gives one (mod_everquest_item_focus); an
// AA rank gives one per focus block of its effects (34-A4, research 34 D1628, EverQuest_AltAdvancementFocus.cpp).  Its own header, so the AA
// header can hold them without EverQuest.h
class EverQuestItemFocus
{
public:
    uint32 FocusType = 0;
    uint32 Percent = 0;
    uint32 MaxSpellLevel = 255;
    uint32 SpellType = 0;
    uint32 ResistType = 0;
    uint32 MinDurationInMS = 0;
    uint32 InstantType = 0;
    uint32 MinCastTimeInMS = 0;
    uint32 RequiredTraits = 0;      // Every one of these has to be in the spell's FocusTraits
    uint32 ExcludedTraits = 0;      // None of these can be
    uint32 RequiredEQSpellID = 0;   // A focus for one spell
    // 34-A4: limits only AA foci have (an item row leaves them empty).  Any one of RequiredEQSpellIDs (an included SPA 139, or a required spell
    // group's members, SPA 385); none of ExcludedEQSpellIDs (an excluded SPA 139, or an excluded group's members)
    std::vector<uint32> RequiredEQSpellIDs;
    std::vector<uint32> ExcludedEQSpellIDs;
};

#endif
