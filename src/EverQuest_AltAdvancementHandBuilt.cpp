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
//   258   Rampage, 260 Warcry, 243 Escape (active; T1554), 128 Mass Group Buff (T1555): the converter gives their buttons one empty effect, which ShapeButtonSpell fills in as the spell
//         store loads.  145 Dire Charm has a file of its own.  Escape's forgetting and hiding come after its cast (HandleEscape), Warcry's shorter health from an event on each unit it is on
// A toggle whose rank leaves effect is taken off by RefreshAAEffects.  Everything here runs on the player's own thread

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "CombatManager.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DBCStructure.h"
#include "EventProcessor.h"
#include "Log.h"
#include "MWMetaMgr.h"
#include "Pet.h"
#include "Player.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "ThreatManager.h"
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

    // T1554: what AltAdvancementText.csv promises the players for the three buttons
    constexpr int32 RAMPAGE_WEAPON_DAMAGE_PERCENT = 200;
    constexpr float RAMPAGE_RADIUS_IN_YARDS = 8.0f;
    constexpr int32 ESCAPE_DAMAGE_PERCENT = 30;
    constexpr int32 ESCAPE_DAMAGE_DURATION_IN_MS = 6000;
    constexpr int32 MASS_GROUP_BUFF_POWER_PERCENT = 30;     // T1555: more damage and healing (absorbs: HandleMassGroupBuffAbsorb)
    constexpr int32 MASS_GROUP_BUFF_DURATION_IN_MS = 20000;
    constexpr int32 ACT_OF_VALOR_DAMAGE_TAKEN_PERCENT = -30;  // T1555
    constexpr int32 ACT_OF_VALOR_DURATION_IN_MS = 15000;
    constexpr float WARCRY_RADIUS_IN_YARDS = 30.0f;         // EverQuest's 100 units
    struct WarcryRank
    {
        int32 FearImmunityInMS;
        int32 HealthInMS;
        int32 HealthPercent;
    };
    constexpr WarcryRank WARCRY_RANKS[EQ_AA_WARCRY_RANKS] = { { 10000, 10000, 10 }, { 20000, 15000, 15 }, { 30000, 20000, 20 } };
    constexpr uint8 WARCRY_FEAR_EFFECT = 0;
    constexpr uint8 WARCRY_HEALTH_EFFECT = 1;

    constexpr uint32 SPELL_ID_ROGUE_STEALTH = 1784;                 // Every EverQuest Rogue has it
    constexpr uint32 SPELL_IDS_DRUID_PROWL[] = { 9913, 6783, 5215 };  // Highest rank first

    // The first plain row of a duration or a radius (no part by level)
    SpellDurationEntry const* FindDuration(int32 durationInMS)
    {
        for (uint32 i = 0; i < sSpellDurationStore.GetNumRows(); ++i)
            if (SpellDurationEntry const* entry = sSpellDurationStore.LookupEntry(i))
                if (entry->Duration[0] == durationInMS && entry->Duration[1] == 0 && entry->Duration[2] == durationInMS)
                    return entry;
        return nullptr;
    }

    SpellRadiusEntry const* FindRadius(float radius)
    {
        for (uint32 i = 0; i < sSpellRadiusStore.GetNumRows(); ++i)
            if (SpellRadiusEntry const* entry = sSpellRadiusStore.LookupEntry(i))
                if (entry->RadiusMin == radius && entry->RadiusPerLevel == 0.0f && entry->RadiusMax == radius)
                    return entry;
        return nullptr;
    }

    void SetAuraEffect(SpellEffectInfo& effect, AuraType auraType, int32 amount, int32 miscValue, Targets target, SpellRadiusEntry const* radius)
    {
        effect.Effect = SPELL_EFFECT_APPLY_AURA;
        effect.ApplyAuraName = auraType;
        effect.BasePoints = amount;
        effect.DieSides = 0;
        effect.MiscValue = miscValue;
        effect.TargetA = SpellImplicitTargetInfo(target);
        effect.TargetB = SpellImplicitTargetInfo();
        effect.RadiusEntry = radius;
    }

    // On the unit's own events, so it goes with the unit and runs on its map's thread
    class WarcryHealthEvent : public BasicEvent
    {
    public:
        explicit WarcryHealthEvent(Unit* owner) : Owner(owner) {}
        bool Execute(uint64 /*eventTime*/, uint32 /*diff*/) override
        {
            uint32 nextLookInMS = 0;
            if (EverQuestAA->UpdateWarcryHealth(Owner, nextLookInMS) == false)
                Owner->m_Events.AddEvent(new WarcryHealthEvent(Owner), Owner->m_Events.CalculateTime(nextLookInMS));
            return true;
        }

    private:
        Unit* Owner;
    };
}

// LoadCatalog has run by now (OnAfterConfigLoad), so the ranks' spell ids are known.  The core has worked out the row's sides and its target mask already, so both
// are done again here
void EverQuestAAMod::ShapeButtonSpell(SpellInfo* spellInfo)
{
    if (Active == false || spellInfo == nullptr || EverQuest->ConfigAAButtonEffectsEnable == false)
        return;
    ShapeRepairedButtonSpell(spellInfo);    // T1627: buttons with EverQuest's old effects
    uint16 aaID = 0;
    uint8 rank = 0;
    for (std::pair<uint16, uint8> const& button : { std::pair<uint16, uint8>(EQ_AA_RAMPAGE, 1), std::pair<uint16, uint8>(EQ_AA_ESCAPE, 1),
        std::pair<uint16, uint8>(EQ_AA_WARCRY, 1), std::pair<uint16, uint8>(EQ_AA_WARCRY, 2), std::pair<uint16, uint8>(EQ_AA_WARCRY, 3),
        std::pair<uint16, uint8>(EQ_AA_MASS_GROUP_BUFF, 1), std::pair<uint16, uint8>(EQ_AA_ACT_OF_VALOR, 1) })
        if (EverQuestAARank const* rankRow = Catalog.GetRank(button.first, button.second))
            if (rankRow->SpellID == spellInfo->Id)
            {
                aaID = button.first;
                rank = button.second;
                break;
            }
    if (aaID == 0)
        return;

    // Only the one empty effect the converter writes: a row that has a real effect is somebody's work, and it wins
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        if (spellInfo->Effects[i].Effect != uint32(i == 0 ? SPELL_EFFECT_DUMMY : 0))
        {
            LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: ability {} rank {}: spell {} is not the empty row expected (effect {} is {}), so it keeps its own effects", aaID,
                uint32(rank), spellInfo->Id, uint32(i), spellInfo->Effects[i].Effect);
            return;
        }

    SpellDurationEntry const* duration = nullptr;
    SpellRadiusEntry const* radius = nullptr;
    if (aaID == EQ_AA_RAMPAGE)
        radius = FindRadius(RAMPAGE_RADIUS_IN_YARDS);
    else if (aaID == EQ_AA_ESCAPE)
        duration = FindDuration(ESCAPE_DAMAGE_DURATION_IN_MS);
    else if (aaID == EQ_AA_MASS_GROUP_BUFF)
        duration = FindDuration(MASS_GROUP_BUFF_DURATION_IN_MS);
    else if (aaID == EQ_AA_ACT_OF_VALOR)
        duration = FindDuration(ACT_OF_VALOR_DURATION_IN_MS);
    else
    {
        radius = FindRadius(WARCRY_RADIUS_IN_YARDS);
        duration = FindDuration(WARCRY_RANKS[rank - 1].FearImmunityInMS);
    }
    if ((radius == nullptr && aaID != EQ_AA_ESCAPE && aaID != EQ_AA_MASS_GROUP_BUFF && aaID != EQ_AA_ACT_OF_VALOR) || (duration == nullptr && aaID != EQ_AA_RAMPAGE))
    {
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: ability {} rank {}: SpellRadius.dbc or SpellDuration.dbc has no row for it, so spell {} does nothing", aaID, uint32(rank),
            spellInfo->Id);
        return;
    }

    SpellEffectInfo& firstEffect = spellInfo->Effects[0];
    if (aaID == EQ_AA_RAMPAGE)
    {
        firstEffect.Effect = SPELL_EFFECT_WEAPON_PERCENT_DAMAGE;
        firstEffect.BasePoints = RAMPAGE_WEAPON_DAMAGE_PERCENT;
        firstEffect.DieSides = 0;
        firstEffect.TargetA = SpellImplicitTargetInfo(TARGET_SRC_CASTER);
        firstEffect.TargetB = SpellImplicitTargetInfo(TARGET_UNIT_SRC_AREA_ENEMY);
        firstEffect.RadiusEntry = radius;
        // The converter's row has no damage class, and without one nobody could dodge, parry or be missed
        spellInfo->DmgClass = SPELL_DAMAGE_CLASS_MELEE;
        spellInfo->AttributesCu |= SPELL_ATTR0_CU_DIRECT_DAMAGE;
        spellInfo->SetEffectNegative(0);
        Catalog.RampageSpellID = spellInfo->Id;
    }
    else if (aaID == EQ_AA_ESCAPE)
    {
        SetAuraEffect(firstEffect, SPELL_AURA_MOD_DAMAGE_PERCENT_DONE, ESCAPE_DAMAGE_PERCENT, SPELL_SCHOOL_MASK_ALL, TARGET_UNIT_CASTER, nullptr);
        spellInfo->DurationEntry = duration;
        Catalog.EscapeSpellID = spellInfo->Id;
    }
    else if (aaID == EQ_AA_MASS_GROUP_BUFF)
    {
        SetAuraEffect(firstEffect, SPELL_AURA_MOD_DAMAGE_PERCENT_DONE, MASS_GROUP_BUFF_POWER_PERCENT, SPELL_SCHOOL_MASK_ALL, TARGET_UNIT_CASTER, nullptr);
        SetAuraEffect(spellInfo->Effects[1], SPELL_AURA_MOD_HEALING_DONE_PERCENT, MASS_GROUP_BUFF_POWER_PERCENT, SPELL_SCHOOL_MASK_ALL, TARGET_UNIT_CASTER, nullptr);
        // 1 while the next group buff is waited for, 0 after it
        SetAuraEffect(spellInfo->Effects[EQ_AA_MASS_GROUP_BUFF_WAITING_EFFECT], SPELL_AURA_DUMMY, 1, 0, TARGET_UNIT_CASTER, nullptr);
        spellInfo->DurationEntry = duration;
        Catalog.MassGroupBuffSpellID = spellInfo->Id;
    }
    else if (aaID == EQ_AA_ACT_OF_VALOR)
    {
        SetAuraEffect(firstEffect, SPELL_AURA_MOD_DAMAGE_PERCENT_TAKEN, ACT_OF_VALOR_DAMAGE_TAKEN_PERCENT, SPELL_SCHOOL_MASK_ALL, TARGET_UNIT_CASTER, nullptr);
        spellInfo->DurationEntry = duration;
        Catalog.ActOfValorSpellID = spellInfo->Id;
    }
    else
    {
        SetAuraEffect(spellInfo->Effects[WARCRY_FEAR_EFFECT], SPELL_AURA_MECHANIC_IMMUNITY, 0, MECHANIC_FEAR, TARGET_UNIT_CASTER_AREA_PARTY, radius);
        SetAuraEffect(spellInfo->Effects[WARCRY_HEALTH_EFFECT], SPELL_AURA_MOD_INCREASE_HEALTH_PERCENT, WARCRY_RANKS[rank - 1].HealthPercent, 0,
            TARGET_UNIT_CASTER_AREA_PARTY, radius);
        spellInfo->DurationEntry = duration;
        Catalog.WarcrySpellIDs[rank - 1] = spellInfo->Id;
    }
    spellInfo->_InitializeExplicitTargetMask();

    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA button {} rank {}, spell {}: effect {} aura {} amount {} targets {}/{} radius {}; effect {} aura {} amount {}; {} ms, damage class {}, {}, target mask 0x{:X}",
        aaID, uint32(rank), spellInfo->Id, spellInfo->Effects[0].Effect, uint32(spellInfo->Effects[0].ApplyAuraName), spellInfo->Effects[0].CalcValue(),
        uint32(spellInfo->Effects[0].TargetA.GetTarget()), uint32(spellInfo->Effects[0].TargetB.GetTarget()), radius != nullptr ? radius->RadiusMax : 0.0f,
        spellInfo->Effects[1].Effect, uint32(spellInfo->Effects[1].ApplyAuraName), spellInfo->Effects[1].CalcValue(), spellInfo->GetDuration(), spellInfo->DmgClass,
        spellInfo->IsPositive() == true ? "helpful" : "harmful", spellInfo->GetExplicitTargetMask());
}

void EverQuestAAMod::HandleWarcryAuraApply(Unit* unit, Aura const* aura) const
{
    if (Active == false || unit == nullptr || aura == nullptr)
        return;
    uint32 const* spellIDsEnd = Catalog.WarcrySpellIDs + EQ_AA_WARCRY_RANKS;
    if (aura->GetId() == 0 || std::find(Catalog.WarcrySpellIDs, spellIDsEnd, aura->GetId()) == spellIDsEnd)
        return;
    // Not in here: the aura is still being put on.  This also comes for a refreshed aura and for one loaded at login
    unit->m_Events.AddEvent(new WarcryHealthEvent(unit), unit->m_Events.CalculateTime(1));
}

bool EverQuestAAMod::UpdateWarcryHealth(Unit* unit, uint32& nextLookInMS) const
{
    nextLookInMS = 0;
    bool hasStronger = false;
    for (int32 i = EQ_AA_WARCRY_RANKS - 1; i >= 0; --i)
    {
        Aura* aura = Catalog.WarcrySpellIDs[i] != 0 ? unit->GetAura(Catalog.WarcrySpellIDs[i]) : nullptr;
        AuraEffect* healthEffect = aura != nullptr ? aura->GetEffect(WARCRY_HEALTH_EFFECT) : nullptr;
        if (healthEffect == nullptr || healthEffect->GetAmount() == 0)
            continue;
        int32 timeLeftInMS = WARCRY_RANKS[i].HealthInMS - (aura->GetMaxDuration() - aura->GetDuration());
        if (hasStronger == true || timeLeftInMS <= 0)
        {
            healthEffect->ChangeAmount(0);
            continue;
        }
        hasStronger = true;
        if (WARCRY_RANKS[i].HealthInMS < WARCRY_RANKS[i].FearImmunityInMS)
            nextLookInMS = uint32(timeLeftInMS);
    }
    return nextLookInMS == 0;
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

    // T1555: Dire Charm needs the three charms it casts, and MarkUnhandledAbilities can't know them either
    auto charmIt = Catalog.Abilities.find(EQ_AA_DIRE_CHARM);
    if (charmIt != Catalog.Abilities.end() && ResolveDireCharmSpells() == false)
        WithholdHandBuiltAbility(charmIt->second);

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
        WithholdHandBuiltAbility(tauntIt->second);
    }
}

void EverQuestAAMod::WithholdHandBuiltAbility(EverQuestAAAbility& ability)
{
    if (ability.NotYetAvailable == true)
        return;
    ability.NotYetAvailable = true;
    --Catalog.ScriptHandledCount;
    ++Catalog.ScriptUnhandledCount;
    if (EverQuest->ConfigAASellUnhandledScripts == false && ability.Live == true)
    {
        ability.Live = false;
        ++Catalog.ScriptWithheldCount;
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

    if (HandleRepairedButtonCheckCast(player, spellID, res) == true)
        return true;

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

    if (Catalog.DireCharmButtonSpellID != 0 && spellID == Catalog.DireCharmButtonSpellID)
        return HandleDireCharmCheckCast(player, spell, res);

    if (Catalog.ActOfValorSpellID != 0 && spellID == Catalog.ActOfValorSpellID)
        return HandleActOfValorCheckCast(player, res);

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

bool EverQuestAAMod::HandleHandBuiltCast(Player* player, uint32 spellID)
{
    if (Active == true && player != nullptr && spellID != 0)
        HandleRepairedButtonCast(player, spellID);
    if (Active == false || player == nullptr || spellID == 0 || (spellID != Catalog.ShadowExchangeSpellID && spellID != Catalog.AreaTauntButtonSpellID &&
        spellID != Catalog.EscapeSpellID && spellID != Catalog.DireCharmButtonSpellID && spellID != Catalog.ActOfValorSpellID))
        return true;
    if (IsAASpellGranted(player, spellID) == false)
        return true;

    // T1308, Area Taunt: the player is guarded before the enemies turn, and with no enemy near too.  Both are triggered, so neither waits for a global cooldown
    if (spellID == Catalog.AreaTauntButtonSpellID)
    {
        player->CastSpell(player, AreaTauntGuardSpellID, true);
        player->CastSpell(player, AreaTauntSpellID, true);
        return true;
    }

    if (spellID == Catalog.DireCharmButtonSpellID)
        return HandleDireCharmCast(player);

    if (spellID == Catalog.ActOfValorSpellID)
        return HandleActOfValorCast(player);

    if (spellID == Catalog.EscapeSpellID)
    {
        HandleEscape(player);
        return true;
    }

    bool isOutOfRange = false;
    Unit* pet = GetShadowExchangePet(player, isOutOfRange);
    if (pet == nullptr)
        return true;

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
        return true;
    player->MoveModuleEnemyEffectsToPet(pet);   // What the other worlds' modules keep outside the core's auras (36-X10, 36-X11)
    if (player->IsInWorld() == false || player->IsAlive() == false || GetShadowExchangePet(player, isOutOfRange) != pet)
        return true;

    pet->NearTeleportTo(playerX, playerY, playerZ, playerOrientation);
    player->NearTeleportTo(petX, petY, petZ, petOrientation);
    return true;
}

// T1554, Escape: every creature forgets the player, in a dungeon too, and a player who is out of combat then is hidden.  Only the player: pets, henchmen and the
// group stay in their fight, and a creature that has one of them left turns to it and keeps the player in combat.  Other players forget nothing
void EverQuestAAMod::HandleEscape(Player* player)
{
    if (player == nullptr || player->IsInWorld() == false || player->IsAlive() == false)
        return;
    // The next swing would bring the player right back, and so would the next shot of a repeating one or a spell still being cast at a foe.  Escape's own
    // cast has already ended an ordinary cast and most channels; this adds Auto Shot and the channels that allow other actions.  Escape itself is passed over
    player->AttackStop();
    player->SendAttackSwingCancelAttack();
    for (CurrentSpellTypes spellType : { CURRENT_GENERIC_SPELL, CURRENT_AUTOREPEAT_SPELL, CURRENT_CHANNELED_SPELL })
        if (Spell const* spell = player->GetCurrentSpell(spellType))
            if (spell->GetSpellInfo()->Id != Catalog.EscapeSpellID && (spellType == CURRENT_AUTOREPEAT_SPELL || spell->GetSpellInfo()->IsPositive() == false))
                player->InterruptSpell(spellType);

    // Looked up again each time: a creature that goes home ends other fights too
    std::vector<ObjectGuid> foeGUIDs;
    for (auto const& referencePair : player->GetCombatManager().GetPvECombatRefs())
        foeGUIDs.push_back(referencePair.first);
    for (ObjectGuid const& foeGUID : foeGUIDs)
    {
        auto const& references = player->GetCombatManager().GetPvECombatRefs();
        auto referenceIt = references.find(foeGUID);
        if (referenceIt == references.end())
            continue;
        Unit* foe = referenceIt->second->GetOther(player);
        bool hasOtherTarget = false;
        for (ThreatReference const* threatReference : foe->GetThreatMgr().GetUnsortedThreatList())
            if (threatReference->GetVictim() != player && threatReference->IsAvailable() == true)
            {
                hasOtherTarget = true;
                break;
            }
        if (hasOtherTarget == true)
            foe->GetThreatMgr().ClearThreat(player);
        else
            referenceIt->second->EndCombat();
    }

    if (player->IsAlive() == false || player->IsInCombat() == true || player->HasStealthAura() == true)
        return;
    // Stealth is a form of its own.  In one that would not let it be cast (cat, bear) it stays off, so Escape never ends or mixes forms; a cat has Prowl instead
    SpellInfo const* stealthInfo = sSpellMgr->GetSpellInfo(SPELL_ID_ROGUE_STEALTH);
    ShapeshiftForm form = player->GetShapeshiftForm();
    if (stealthInfo != nullptr && stealthInfo->CheckShapeshift(form) == SPELL_CAST_OK)
        player->CastSpell(player, SPELL_ID_ROGUE_STEALTH, true);
    else if (form == FORM_CAT)
        for (uint32 prowlSpellID : SPELL_IDS_DRUID_PROWL)
            if (player->HasActiveSpell(prowlSpellID) == true)
            {
                player->CastSpell(player, prowlSpellID, true);
                break;
            }
}
