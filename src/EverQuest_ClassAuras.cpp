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

#include "Cell.h"
#include "CellImpl.h"
#include "GameTime.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "ObjectAccessor.h"
#include "Opcodes.h"
#include "Pet.h"
#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Unit.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "EverQuest.h"
#include <algorithm>
#include <cmath>
#include <cstring>

using namespace std;

static const char* EQ_CLASSAURA_SPELL_TYPE_NAMES[EQ_CLASSAURA_SPELL_TYPE_COUNT] =
{
    "EnchanterPassive", "EnchanterAura", "EnchanterFocus",
    "BardPassive", "BardAura", "BardInstrument",
    "MonkPassive", "MonkAura", "MonkLightArmor", "MonkHeavyArmor",
    "RangerPassive", "RangerAura", "RangerFocus", "RangerCompoundInjury",
    "RoguePassive", "RogueAura", "RogueExploit",
    "PaladinPassive", "PaladinAura", "PaladinHeal",
    "ShadowKnightPassive", "ShadowKnightAura", "ShadowKnightEdge",
    "WarriorPassive", "WarriorAura",
    "WizardPassive", "WizardAura", "WizardFocus",
    "MagicianPassive", "MagicianAura", "MagicianPetPassive", "MagicianOwnerFocus", "MagicianPetFury",
    "NecromancerPassive", "NecromancerAura", "NecromancerMark",
    "ClericPassive", "ClericAura", "ClericCadence", "ClericHaste",
    "DruidPassive", "DruidAura", "DruidRegrowth",
    "ShamanPassive", "ShamanAura", "ShamanWarspirit", "ShamanVigor",
    "CastSpeedHelper",
    "DruidNaturesBalanceFire", "WarriorUnrelentingAssault", "WarriorRiposte", "RangerReflex", "MonkChiSurge", "PaladinDeflection", "RogueLuckyStrike", "RogueLuckyStrikeHelper",
    "DruidNaturesBalanceCold", "DruidNaturesBalanceNature", "DruidEntangleStrike", "ShamanWarspiritVigor",
    "ShadowKnightBloodDebt", "ShadowKnightBloodDebtCharge", "ShadowKnightBloodDebtHeal",
    "NecromancerShadowExchange", "RangerCompoundInjuryMoving",
    "MagicianDetonateSummoned", "MagicianDetonateSummonedBlast",
    "ClericRadiance", "ClericRadianceFreeMana",
    "WizardIntensifiedSkyfall",
    "ShadowKnightBloodDebtVitality",
    "DruidNaturesBalanceShadow", "DruidNaturesBalanceArcane",
    "ShadowKnightFocus", "ShadowKnightFocusMana",
    "BeastlordPassive", "BeastlordAura", "BeastlordPetPassive", "VahShirInstincts"
};

void EverQuestMod::SetClassAuraSpellIDFromConfigKey(const string& spellTypeName, uint32 spellID)
{
    for (uint32 i = 0; i < EQ_CLASSAURA_SPELL_TYPE_COUNT; ++i)
    {
        if (EQ_CLASSAURA_SPELL_TYPE_NAMES[i] == nullptr || spellTypeName != EQ_CLASSAURA_SPELL_TYPE_NAMES[i])
            continue;
        ConfigSystemClassAuraSpellIDs[i] = spellID;
        if (spellID != 0)
        {
            if (ConfigSystemClassAuraSpellIDMin == 0 || spellID < ConfigSystemClassAuraSpellIDMin)
                ConfigSystemClassAuraSpellIDMin = spellID;
            if (spellID > ConfigSystemClassAuraSpellIDMax)
                ConfigSystemClassAuraSpellIDMax = spellID;
        }
        return;
    }
    LOG_ERROR("module.EverQuest", "EverQuest: Unknown class aura spell type '{}' in mod_everquest_systemconfigs", spellTypeName);
}

bool EverQuestMod::IsClassAuraSystemEnabled()
{
    return IsEnabled == true && ConfigSystemClassAuraEnabled == true;
}

uint32 EverQuestMod::GetClassAuraSpellID(EverQuestClassAuraSpellType spellType)
{
    if (spellType >= EQ_CLASSAURA_SPELL_TYPE_COUNT)
        return 0;
    return ConfigSystemClassAuraSpellIDs[spellType];
}

bool EverQuestMod::PlayerHasClassAura(Player* player, EverQuestClassAuraSpellType auraSpellType)
{
    if (player == nullptr)
        return false;
    uint32 spellID = GetClassAuraSpellID(auraSpellType);
    if (spellID == 0)
        return false;
    return player->HasAura(spellID);
}

EverQuestPlayerClassAuraState* EverQuestMod::GetClassAuraStateForPlayer(Player* player)
{
    return player->CustomData.GetDefault<EverQuestPlayerClassAuraState>(EQ_PLAYER_CUSTOMDATA_CLASSAURA);
}

// The rest of the class aura update went with research 36-X2 (A5): only the Warrior part stays, until 36-X2 B
void EverQuestMod::UpdateClassAurasForPlayer(Player* player, uint32 /*diffInMS*/)
{
    if (player == nullptr)
        return;

    if (IsClassAuraSystemEnabled() == false)
        return;
    if (sScriptMgr->OnPlayerCanUseClassAbilities(player) == false)
        return;
    UpdateWarriorClassAuraForPlayer(player);
}

void EverQuestMod::UpdateWarriorClassAuraForPlayer(Player* player)
{
    EverQuestPlayerClassAuraState* state = GetClassAuraStateForPlayer(player);
    bool hasWarriorAura = PlayerHasClassAura(player, EQ_CLASSAURA_SPELL_WARRIOR_AURA);

    // The counter swing runs here, on the warrior's own update, rather than nested inside the attacker's swing that earned it.  It is an
    // extra attack (no swing timer reset) with the main hand, and the core's own gates (stunned, casting, line of sight) can still refuse it
    if (state->PendingRiposteTargetGUID.IsEmpty() == false)
    {
        ObjectGuid targetGUID = state->PendingRiposteTargetGUID;
        state->PendingRiposteTargetGUID.Clear();
        if (hasWarriorAura == true && player->IsAlive() == true)
        {
            Unit* target = ObjectAccessor::GetUnit(*player, targetGUID);
            if (target != nullptr && target->IsAlive() == true && player->IsValidAttackTarget(target) == true && player->IsWithinMeleeRange(target) == true)
            {
                uint32 riposteVisualSpellID = GetClassAuraSpellID(EQ_CLASSAURA_SPELL_WARRIOR_RIPOSTE);
                if (riposteVisualSpellID != 0)
                    player->CastSpell(player, riposteVisualSpellID, true);
                player->AttackerStateUpdate(target, BASE_ATTACK, true);
            }
        }
    }

    // Unrelenting Assault gains a stack on a steady clock, and direct attacks landing on the warrior take stacks away (the Warrior aura script)
    uint32 assaultSpellID = GetClassAuraSpellID(EQ_CLASSAURA_SPELL_WARRIOR_UNRELENTING_ASSAULT);
    if (assaultSpellID == 0)
        return;
    if (hasWarriorAura == false || player->IsAlive() == false)
    {
        state->NextUnrelentingAssaultStackAtMS = 0;
        if (player->HasAura(assaultSpellID) == true)
            player->RemoveAurasDueToSpell(assaultSpellID);
        return;
    }
    uint64 nowMS = GameTime::GetGameTimeMS().count();
    uint32 stackIntervalInMS = std::max<uint32>(1, ConfigSystemClassAuraWarriorUnrelentingAssaultStackIntervalInMS);
    if (state->NextUnrelentingAssaultStackAtMS == 0)
    {
        state->NextUnrelentingAssaultStackAtMS = nowMS + stackIntervalInMS;
        return;
    }
    Aura* assault = player->GetAura(assaultSpellID);
    SpellInfo const* assaultSpellInfo = sSpellMgr->GetSpellInfo(assaultSpellID);
    uint32 maxStacks = (assaultSpellInfo != nullptr && assaultSpellInfo->StackAmount > 0) ? assaultSpellInfo->StackAmount : 1;

    // The clock does not bank while at full stacks, so a lost stack comes back one interval after it was lost
    if (assault != nullptr && assault->GetStackAmount() >= maxStacks)
    {
        state->NextUnrelentingAssaultStackAtMS = nowMS + stackIntervalInMS;
        return;
    }
    if (nowMS < state->NextUnrelentingAssaultStackAtMS)
        return;
    state->NextUnrelentingAssaultStackAtMS = nowMS + stackIntervalInMS;
    if (assault == nullptr)
        player->AddAura(assaultSpellID, player);
    else
        assault->ModStackAmount(1);
}

void EverQuestMod::HandleClassAuraWarriorMeleeAttackedOnRoll(Player* warrior, Unit const* attacker, int32& missChance, int32& dodgeChance, int32& parryChance, int32& blockChance, int32& critChance)
{
    if (IsClassAuraSystemEnabled() == false)
        return;
    if (GetEQSkillValue(warrior, EQ_SKILL_ID_RIPOSTE) > 0 || IsEQRiposteForced(warrior) == true) // 38-P D3843a: 36-X2 B deletes (the real Riposte, no stand-in)
        return;
    if (warrior == nullptr || attacker == nullptr || attacker == warrior)
        return;
    if (PlayerHasClassAura(warrior, EQ_CLASSAURA_SPELL_WARRIOR_AURA) == false)
        return;
    if (warrior->IsAlive() == false)
        return;
    if (warrior->HasUnitState(UNIT_STATE_CONTROLLED) == true || warrior->IsNonMeleeSpellCast(false, false, true) == true)
        return;
    if (roll_chance_i((int32)ConfigSystemClassAuraWarriorRiposteChancePercent) == false)
        return;

    missChance = 0;
    dodgeChance = 0;
    blockChance = 0;
    critChance = 0;
    if (warrior->HasInArc(M_PI, attacker) == true)
        parryChance = 30000; // Always wins the roll
    else
    {
        parryChance = 0;
        missChance = 30000;
    }
    GetClassAuraStateForPlayer(warrior)->PendingRiposteTargetGUID = attacker->GetGUID();
}
