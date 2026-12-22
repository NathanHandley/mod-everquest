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
// The core works out the cast time and the player's own healing (PlayerMetaCast.cpp: 70, 74), and the casting slow is EverQuestMod's
// (ApplyMovementCastSnareForPlayer: 69).  Here: the auras of 67 and 70, which every world reads, and 67's damage in WoW and EverQuest

#include "EverQuest_MetaKeys.h"
#include "EverQuest_MetaMechanics.h"
#include "MWMeta.h"
#include "MWMetaMgr.h"
#include "Player.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "StringFormat.h"
#include <algorithm>
#include <cmath>

static char const* const EQ_PLAYER_CUSTOMDATA_METAKEYSCAST = "EverQuestMetaKeysCast";
// How often the auras are checked
static const uint32 EQ_METAKEYSCAST_INTERVAL_IN_MS = 100;

class EverQuestMetaKeysCastState : public DataMap::Base
{
public:
    uint32 UpdateTimerInMS = 0;
    uint32 StillInMS = 0;
    uint32 MovingInMS = 0;
};

class EverQuestMetaKeysCastGroup : public EverQuestMetaKeysGroup
{
public:
    void LoadRow(std::string const& name, int32 value) override
    {
        uint32 number = value > 0 ? (uint32)value : 0;
        if (name == "ChannelersFocusStackSpellId") FocusStackSpellID = number;
        else if (name == "ChannelersFocusIntervalInMS") FocusIntervalInMS = std::max<uint32>(number, 100);
        else if (name == "AstralOscillationFasterSpellId") FasterSpellID = number;
        else if (name == "AstralOscillationSlowerSpellId") SlowerSpellID = number;
        else if (name == "AstralOscillationStepPercent") StepPercent = std::max<uint32>(number, 1);
    }

    void AddDerivedAuraSpellIDs(std::unordered_set<uint32>& spellIDs) const override
    {
        for (uint32 spellID : { FocusStackSpellID, FasterSpellID, SlowerSpellID })
            if (spellID != 0)
                spellIDs.insert(spellID);
    }

    // In every world: the Ragnarok and City of Heroes engines read the same stacks
    void Update(Player* player, uint32 diffInMS) override
    {
        EverQuestMetaKeysCastState* state = player->CustomData.GetDefault<EverQuestMetaKeysCastState>(EQ_PLAYER_CUSTOMDATA_METAKEYSCAST);
        state->UpdateTimerInMS += diffInMS;
        if (state->UpdateTimerInMS < EQ_METAKEYSCAST_INTERVAL_IN_MS)
            return;
        uint32 elapsedInMS = state->UpdateTimerInMS;
        state->UpdateTimerInMS = 0;
        UpdateFocus(player, state, elapsedInMS);
        UpdateOscillation(player);
    }

    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override
    {
        damage = (uint32)Scale(target, attacker, damage, nullptr);
    }

    void ModifySpellDamage(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo) override
    {
        if (damage > 0)
            damage = (int32)Scale(target, attacker, damage, spellInfo);
    }

    void ModifyPeriodicDamage(Unit* target, Unit* attacker, uint32& damage, SpellInfo const* spellInfo) override
    {
        // The core sends the heal ticks through the same hook
        if (spellInfo != nullptr && (spellInfo->HasAura(SPELL_AURA_PERIODIC_HEAL) == true || spellInfo->HasAura(SPELL_AURA_OBS_MOD_HEALTH) == true))
            return;
        damage = (uint32)Scale(target, attacker, damage, spellInfo);
    }

    void BuildStateLines(Player* player, std::vector<std::string>& lines) override
    {
        if (player->HasMetaKeystone(MW_META_STAT_CHANNELERS_FOCUS) == true)
        {
            EverQuestMetaKeysCastState* state = player->CustomData.GetDefault<EverQuestMetaKeysCastState>(EQ_PLAYER_CUSTOMDATA_METAKEYSCAST);
            lines.push_back(Acore::StringFormat("Channeler's Focus: {} stacks, damage done x{:.2f}, still {} ms, moving {} ms", FocusStackSpellID != 0 ? player->GetAuraCount(FocusStackSpellID) : 0,
                player->GetMetaFocusDamageFactor(), state->StillInMS, state->MovingInMS));
        }
        if (player->HasMetaKeystone(MW_META_STAT_MINDFUL_STEPS) == true)
            lines.push_back("Mindful Steps: no casting slow");
        if (player->HasMetaKeystone(MW_META_STAT_ASTRAL_OSCILLATION) == true)
        {
            uint32 msToNext = 0;
            int32 percent = Player::GetMetaOscillationPct(&msToNext);
            lines.push_back(Acore::StringFormat("Astral Oscillation: cast time {}{}%, next step in {} ms", percent > 0 ? "+" : "", percent, msToNext));
        }
        if (player->HasMetaKeystone(MW_META_STAT_ALL_FOR_OTHERS) == true)
            lines.push_back(Acore::StringFormat("All for Others: healing cast time x{:.2f}, own healing {}", player->GetMetaKeystoneCastFactor(true) / player->GetMetaKeystoneCastFactor(false),
                player->IsMetaOwnHealBlocked(player) == true ? "blocked" : "works"));
    }

private:
    uint32 FocusStackSpellID = 0;
    uint32 FocusIntervalInMS = 1000;
    uint32 FasterSpellID = 0;
    uint32 SlowerSpellID = 0;
    uint32 StepPercent = 5;

    void UpdateFocus(Player* player, EverQuestMetaKeysCastState* state, uint32 elapsedInMS) const
    {
        if (FocusStackSpellID == 0)
            return;
        if (player->IsAlive() == false || player->HasMetaKeystone(MW_META_STAT_CHANNELERS_FOCUS) == false)
        {
            state->StillInMS = 0;
            state->MovingInMS = 0;
            if (player->HasAura(FocusStackSpellID) == true)
                player->RemoveAurasDueToSpell(FocusStackSpellID);
            return;
        }
        // Deliberate movement only, so a jump or a fall in place does not count (as the old wizard aura)
        bool isMoving = player->m_movementInfo.HasMovementFlag(MOVEMENTFLAG_FORWARD | MOVEMENTFLAG_BACKWARD | MOVEMENTFLAG_STRAFE_LEFT | MOVEMENTFLAG_STRAFE_RIGHT
            | MOVEMENTFLAG_ASCENDING | MOVEMENTFLAG_DESCENDING);
        uint32& runningInMS = isMoving == true ? state->MovingInMS : state->StillInMS;
        (isMoving == true ? state->StillInMS : state->MovingInMS) = 0;
        runningInMS += elapsedInMS;
        int32 changes = (int32)(runningInMS / FocusIntervalInMS);
        if (changes == 0)
            return;
        runningInMS %= FocusIntervalInMS;
        Aura* aura = player->GetAura(FocusStackSpellID);
        if (isMoving == true)
        {
            if (aura != nullptr)
                aura->ModStackAmount(-changes);
            return;
        }
        if (aura == nullptr)
        {
            aura = player->AddAura(FocusStackSpellID, player);
            --changes;
        }
        // At the most stacks this only starts the 20 seconds again
        if (aura != nullptr && changes > 0)
            aura->ModStackAmount(changes);
    }

    static void SetStacks(Player* player, uint32 spellID, uint32 stacks)
    {
        if (spellID == 0)
            return;
        Aura* aura = player->GetAura(spellID);
        if (stacks == 0)
        {
            if (aura != nullptr)
                player->RemoveAurasDueToSpell(spellID);
            return;
        }
        if (aura == nullptr)
            aura = player->AddAura(spellID, player);
        if (aura != nullptr && aura->GetStackAmount() != stacks)
            aura->SetStackAmount((uint8)std::min<uint32>(stacks, 255));
    }

    void UpdateOscillation(Player* player) const
    {
        int32 percent = player->IsAlive() == true && player->HasMetaKeystone(MW_META_STAT_ASTRAL_OSCILLATION) == true ? Player::GetMetaOscillationPct() : 0;
        SetStacks(player, FasterSpellID, percent < 0 ? (uint32)-percent / StepPercent : 0);
        SetStacks(player, SlowerSpellID, percent > 0 ? (uint32)percent / StepPercent : 0);
    }

    // 67: what the player does itself, its totem's damage with it.  Never its pet's, what it does to itself or what a mechanic deals
    static int64 Scale(Unit const* target, Unit const* attacker, int64 damage, SpellInfo const* spellInfo)
    {
        if (damage <= 0 || attacker == nullptr || target == nullptr)
            return damage;
        Player const* player = attacker->ToPlayer();
        if (player == nullptr && attacker->IsTotem() == true && attacker->GetOwner() != nullptr)
            player = attacker->GetOwner()->ToPlayer();
        if (player == nullptr || player == target || player->GetMetaBonus(MW_META_STAT_CHANNELERS_FOCUS) <= 0.0f || EverQuestMetaMod::IsInGameForm(player) == true)
            return damage;
        if (spellInfo != nullptr && MWMetaMechanics::IsMechanicSpell(spellInfo->Id) == true)
            return damage;
        return std::max<int64>(1, std::llround((double)damage * player->GetMetaFocusDamageFactor()));
    }
};

EverQuestMetaKeysGroup* GetEverQuestMetaKeysCast()
{
    static EverQuestMetaKeysCastGroup group;
    return &group;
}
