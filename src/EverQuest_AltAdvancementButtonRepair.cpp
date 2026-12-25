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

// MergedWorlds EverQuest AA, T1627: the buttons whose spell is still a plain copy of EverQuest's, with amounts from level 60, get what AltAdvancementText.csv promises.
// Three parts:
//   - Rows: as the spell store loads, each spell's effects are replaced (BUTTON_SHAPES).  Only when the row still holds exactly the old effects named there:
//     any other row is somebody's work, so it is reported and stays.  The client's rows stay as they are
//   - Code for what a row can't say: mana by hundredths of a percent, one elemental form at a time, Cannibalization's shares, Purify Body's cleansing, Jam Fest's
//     attack speed on the songs themselves, the two burns' cost and damage, and the level up to which four crowd controls work
//   - Spell Casting Reinforcement on heals over time: 3, 6 and 10 % (Nathan's page), with the healing spread over the whole ticks
// Everything here is worked out at startup and only read afterwards, or runs on the player's own thread

#include "EverQuest_AltAdvancement.h"
#include "EverQuest.h"
#include "Chat.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DBCStructure.h"
#include "DataMap.h"
#include "GameTime.h"
#include "Log.h"
#include "MWMetaMgr.h"
#include "Player.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Unit.h"

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace
{
    constexpr int32 SPELL_SCHOOL_MASK_EVERY_MAGIC = SPELL_SCHOOL_MASK_ALL & ~SPELL_SCHOOL_MASK_NORMAL;
    constexpr int32 RATING_MASK_DODGE = 1 << CR_DODGE;
    constexpr int32 RATING_MASK_PARRY = 1 << CR_PARRY;

    constexpr int32 CANNIBALIZATION_HEALTH_PERCENT = 20;
    constexpr int32 CANNIBALIZATION_MANA_PERCENT = 30;
    constexpr int32 JAM_FEST_HASTE_PERCENT_PER_RANK = 2;
    constexpr int32 JAM_FEST_RANKS = 3;
    constexpr uint32 DIVINE_STUN_MAX_CREATURE_LEVEL = 70;

    // Mana Burn and Life Burn (Nathan, 2026-12-25)
    constexpr int32 OLD_BURN_DAMAGE = 88;
    constexpr int32 LIFE_BURN_HEALTH_LEFT_PERCENT = 20;
    constexpr int32 BURN_PLAYER_HEALTH_PERCENT = 35;                // The most one burn takes from a player or a player's pet, of the full health
    constexpr uint64 BURN_PLAYER_MARK_IN_MS = 60000;                // and how long neither burn affects that target again
    constexpr char const* BURN_MARK_CUSTOMDATA = "EQBurnMark";

    // On the player or pet a burn hit, whoever's burn it was.  Only touched on that unit's own map thread
    class BurnMarkState : public DataMap::Base
    {
    public:
        uint64 EndsAtGameTimeMS = 0;
    };

    constexpr uint32 HEAL_OVER_TIME_MAX_DURATION_IN_MS = 60000;     // Longer ones are regeneration buffs
    constexpr uint32 REINFORCEMENT_HEAL_OVER_TIME_PERCENT[] = { 3, 6, 10 };
    constexpr uint32 REINFORCEMENT_MASTERY_HEAL_OVER_TIME_PERCENT = 10;

    struct OldEffect
    {
        uint32 Effect;
        uint32 Aura;
        int32 Amount;
        int32 MiscValue;
    };

    enum NewEffectKind : uint8
    {
        NEW_EFFECT_NONE,
        NEW_EFFECT_KEEP,    // The old effect of this slot stays
        NEW_EFFECT_SET
    };

    struct NewEffect
    {
        NewEffectKind Kind = NEW_EFFECT_NONE;
        uint32 Effect = 0;
        AuraType Aura = SPELL_AURA_NONE;
        int32 Amount = 0;
        int32 MiscValue = 0;
        Targets Target = Targets(0);
        uint32 PeriodInMS = 0;
    };

    NewEffect Keep()
    {
        NewEffect effect;
        effect.Kind = NEW_EFFECT_KEEP;
        return effect;
    }

    NewEffect SetTo(SpellEffects effectName, int32 amount, int32 miscValue, Targets target)
    {
        NewEffect effect;
        effect.Kind = NEW_EFFECT_SET;
        effect.Effect = effectName;
        effect.Amount = amount;
        effect.MiscValue = miscValue;
        effect.Target = target;
        return effect;
    }

    NewEffect SetToAura(AuraType auraType, int32 amount, int32 miscValue, Targets target, uint32 periodInMS = 0)
    {
        NewEffect effect = SetTo(SPELL_EFFECT_APPLY_AURA, amount, miscValue, target);
        effect.Aura = auraType;
        effect.PeriodInMS = periodInMS;
        return effect;
    }

    struct ButtonShape
    {
        uint16 AAID = 0;
        uint8 Rank = 0;
        std::vector<OldEffect> OldEffects;
        std::vector<NewEffect> NewEffects;
        uint32 DurationInMS = 0;            // 0: as it is
        bool IsOverHaste = false;           // Its attack speed is EverQuest's over haste: at most 25 %, on top of the limit, and only the strongest counts
        bool IsDurationFixed = false;       // Nothing makes it last longer (Spell Casting Reinforcement, a worn focus)
        int32 ManaPerTickInHundredths = 0;  // Hundredths of a percent of maximum mana every 5 seconds while it is on
    };

    std::vector<ButtonShape> BuildButtonShapes()
    {
        std::vector<ButtonShape> shapes;
        auto add = [&shapes](uint16 aaID, uint8 rank, std::vector<OldEffect> oldEffects, std::vector<NewEffect> newEffects) -> ButtonShape&
        {
            ButtonShape shape;
            shape.AAID = aaID;
            shape.Rank = rank;
            shape.OldEffects = std::move(oldEffects);
            shape.NewEffects = std::move(newEffects);
            shapes.push_back(std::move(shape));
            return shapes.back();
        };
        constexpr uint32 AURA = SPELL_EFFECT_APPLY_AURA;

        // Frenzied Burnout: the pet deals 60 % more damage
        {
            ButtonShape& shape = add(EQ_AA_FRENZIED_BURNOUT, 1,
                { { AURA, SPELL_AURA_MOD_ATTACK_POWER, 584, 0 }, { AURA, SPELL_AURA_MOD_RANGED_ATTACK_POWER, 584, 0 }, { AURA, SPELL_AURA_MOD_RESISTANCE, 2581, SPELL_SCHOOL_MASK_NORMAL },
                    { AURA, SPELL_AURA_MOD_STAT, 20, STAT_STRENGTH } },
                { SetToAura(SPELL_AURA_MOD_DAMAGE_PERCENT_DONE, 60, SPELL_SCHOOL_MASK_ALL, TARGET_UNIT_PET) });
            shape.DurationInMS = 60000;
            shape.IsDurationFixed = true;
        }

        // Paragon of Spirit: the group regains 5 % of its health and mana twice
        {
            ButtonShape& shape = add(EQ_AA_PARAGON_OF_SPIRIT, 1,
                { { AURA, SPELL_AURA_PERIODIC_HEAL, 121, 0 }, { AURA, SPELL_AURA_PERIODIC_ENERGIZE, 147, POWER_MANA } },
                { SetToAura(SPELL_AURA_OBS_MOD_HEALTH, 5, 0, TARGET_UNIT_CASTER_AREA_PARTY, 3000),
                    SetToAura(SPELL_AURA_OBS_MOD_POWER, 5, POWER_MANA, TARGET_UNIT_CASTER_AREA_PARTY, 3000) });
            shape.DurationInMS = 6000;
            shape.IsDurationFixed = true;
        }

        // Celestial Regeneration: 5 % of maximum health four times
        {
            ButtonShape& shape = add(EQ_AA_CELESTIAL_REGENERATION, 1,
                { { AURA, SPELL_AURA_PERIODIC_HEAL, 368, 0 } },
                { SetToAura(SPELL_AURA_OBS_MOD_HEALTH, 5, 0, TARGET_UNIT_TARGET_ALLY, 3000) });
            shape.DurationInMS = 12000;
            shape.IsDurationFixed = true;
        }

        // Divine Resurrection: full health and mana for the raised player, 40 % of maximum mana for the caster
        add(EQ_AA_DIVINE_RESURRECTION, 1,
            { { SPELL_EFFECT_RESURRECT_NEW, 0, 2200, 0 } },
            { SetTo(SPELL_EFFECT_RESURRECT, 100, 0, Targets(0)), SetTo(SPELL_EFFECT_ENERGIZE_PCT, 40, POWER_MANA, TARGET_UNIT_CASTER) });

        // The four elemental forms.  Effect 0 is the form itself (EverQuest_IllusionSpellScript puts the look on with it)
        constexpr OldEffect FORM = { SPELL_EFFECT_DUMMY, 0, 0, EQ_SPELLDUMMYTYPE_ILLUSIONPARENT };
        constexpr int32 OLD_FIRE_SHIELD[] = { 9, 17, 29 };
        constexpr int32 OLD_FIRE_INTELLECT[] = { 10, 15, 20 };
        constexpr int32 OLD_FIRE_SPELL_HIT[] = { 1, 3, 5 };
        constexpr int32 FIRE_SPELL_DAMAGE[] = { 6, 11, 16 };
        constexpr int32 OLD_WATER_MANA[] = { 6, 7, 10 };
        constexpr int32 WATER_MANA_IN_HUNDREDTHS[] = { 20, 40, 60 };
        constexpr int32 OLD_EARTH_HEALTH[] = { 50, 100, 200 };
        constexpr int32 OLD_EARTH_STAMINA[] = { 10, 15, 20 };
        constexpr int32 EARTH_HEALTH[] = { 2, 4, 6 };
        constexpr int32 EARTH_ARMOR[] = { 10, 20, 30 };
        constexpr int32 OLD_AIR_RESISTANCE[] = { 10, 15, 25 };
        constexpr int32 AIR_DODGE_RATING[] = { 15, 30, 45 };
        constexpr int32 AIR_SPEED = 10;
        for (uint8 i = 0; i < EQ_AA_ELEMENTAL_FORM_RANKS; ++i)
        {
            uint8 rank = i + 1;
            add(EQ_AA_ELEMENTAL_FORM_FIRE, rank,
                { FORM, { AURA, SPELL_AURA_DAMAGE_SHIELD, OLD_FIRE_SHIELD[i], 0 }, { AURA, SPELL_AURA_MOD_STAT, OLD_FIRE_INTELLECT[i], STAT_INTELLECT },
                    { AURA, SPELL_AURA_MOD_SPELL_HIT_CHANCE, OLD_FIRE_SPELL_HIT[i], 0 } },
                { Keep(),
                    Keep(), // An extra, the damage shield: NewEffect() takes it out
                    SetToAura(SPELL_AURA_MOD_DAMAGE_PERCENT_DONE, FIRE_SPELL_DAMAGE[i], SPELL_SCHOOL_MASK_EVERY_MAGIC, TARGET_UNIT_CASTER) });

            add(EQ_AA_ELEMENTAL_FORM_WATER, rank,
                { FORM, { AURA, SPELL_AURA_WATER_BREATHING, 0, 0 }, { AURA, SPELL_AURA_PERIODIC_ENERGIZE, OLD_WATER_MANA[i], POWER_MANA } },
                { Keep(),
                    Keep() }) // An extra, breathing under water: NewEffect() takes it out
                .ManaPerTickInHundredths = WATER_MANA_IN_HUNDREDTHS[i];

            add(EQ_AA_ELEMENTAL_FORM_EARTH, rank,
                { FORM, { SPELL_EFFECT_HEAL, 0, OLD_EARTH_HEALTH[i], 0 }, { AURA, SPELL_AURA_230, OLD_EARTH_HEALTH[i], 0 },
                    { AURA, SPELL_AURA_MOD_STAT, OLD_EARTH_STAMINA[i], STAT_STAMINA } },
                { Keep(),
                    SetToAura(SPELL_AURA_MOD_INCREASE_HEALTH_PERCENT, EARTH_HEALTH[i], 0, TARGET_UNIT_CASTER),
                    SetToAura(SPELL_AURA_MOD_RESISTANCE_PCT, EARTH_ARMOR[i], SPELL_SCHOOL_MASK_NORMAL, TARGET_UNIT_CASTER) });

            add(EQ_AA_ELEMENTAL_FORM_AIR, rank,
                { FORM, { AURA, SPELL_AURA_FEATHER_FALL, 0, 0 }, { AURA, SPELL_AURA_WATER_WALK, 0, 0 }, { AURA, SPELL_AURA_HOVER, 0, 57 },
                    { AURA, SPELL_AURA_MOD_INVISIBILITY_DETECT, 1000, 0 }, { AURA, SPELL_AURA_MOD_RESISTANCE, OLD_AIR_RESISTANCE[i], 124 } },
                { Keep(),
                    Keep(), Keep(), Keep(), // An extra, levitation: NewEffect() three times takes it out
                    Keep(),                 // An extra, seeing the invisible: NewEffect() takes it out
                    SetToAura(SPELL_AURA_MOD_INCREASE_SPEED, AIR_SPEED, 0, TARGET_UNIT_CASTER),
                    SetToAura(SPELL_AURA_MOD_RATING, AIR_DODGE_RATING[i], RATING_MASK_DODGE, TARGET_UNIT_CASTER) });
        }

        // Improved Familiar.  Familiars share a stacking group in which the strongest of the same kind of effect wins.  Seeing the invisible is the only kind this one
        // still has in common with the others, so there it is one point above their 1000: one familiar at a time, and this one replaces any other
        add(EQ_AA_IMPROVED_FAMILIAR, 1,
            { { AURA, SPELL_AURA_MOD_RESISTANCE, 25, 124 }, { AURA, SPELL_AURA_MOD_INVISIBILITY_DETECT, 1000, 0 }, { AURA, SPELL_AURA_MOD_STAT, 35, STAT_INTELLECT },
                { AURA, SPELL_AURA_PERIODIC_ENERGIZE, 13, POWER_MANA } },
            { SetToAura(SPELL_AURA_MOD_DAMAGE_PERCENT_DONE, 5, SPELL_SCHOOL_MASK_EVERY_MAGIC, TARGET_UNIT_CASTER),
                SetToAura(SPELL_AURA_MOD_INVISIBILITY_DETECT, 1001, 0, TARGET_UNIT_CASTER) })
            .ManaPerTickInHundredths = 20;

        // Frenzy of Spirit: over haste and 10 % more damage
        {
            ButtonShape& shape = add(EQ_AA_FRENZY_OF_SPIRIT, 1,
                { { AURA, SPELL_AURA_MOD_MELEE_HASTE, 99, 0 }, { AURA, SPELL_AURA_MOD_RANGED_HASTE, 99, 0 }, { AURA, SPELL_AURA_MOD_ATTACK_POWER, 732, 0 },
                    { AURA, SPELL_AURA_MOD_RANGED_ATTACK_POWER, 732, 0 } },
                { SetToAura(SPELL_AURA_MOD_MELEE_HASTE, 25, 0, TARGET_UNIT_CASTER), SetToAura(SPELL_AURA_MOD_RANGED_HASTE, 25, 0, TARGET_UNIT_CASTER),
                    SetToAura(SPELL_AURA_MOD_DAMAGE_PERCENT_DONE, 10, SPELL_SCHOOL_MASK_ALL, TARGET_UNIT_CASTER) });
            shape.DurationInMS = 45000;
            shape.IsOverHaste = true;
            shape.IsDurationFixed = true;
        }

        // Purify Body: over haste.  RemoveHarmfulEffects does the cleansing, of which the old row only had some poisons, diseases and curses
        {
            ButtonShape& shape = add(EQ_AA_PURIFY_BODY, 1,
                { { SPELL_EFFECT_DISPEL, 0, 6, DISPEL_POISON }, { SPELL_EFFECT_DISPEL, 0, 6, DISPEL_DISEASE }, { SPELL_EFFECT_DISPEL, 0, 2, DISPEL_CURSE } },
                { SetToAura(SPELL_AURA_MOD_MELEE_HASTE, 25, 0, TARGET_UNIT_CASTER), SetToAura(SPELL_AURA_MOD_RANGED_HASTE, 25, 0, TARGET_UNIT_CASTER) });
            shape.DurationInMS = 20000;
            shape.IsOverHaste = true;
            shape.IsDurationFixed = true;
        }

        // Divine Stun: the stun itself is a spell of its own that this one chains (ResolveRepairedButtons raises its level limit)
        {
            ButtonShape& shape = add(EQ_AA_DIVINE_STUN, 1,
                { { AURA, SPELL_AURA_DUMMY, 0, 0 } },
                { Keep(), SetToAura(SPELL_AURA_MOD_MELEE_HASTE, -20, 0, TARGET_UNIT_TARGET_ENEMY),
                    SetToAura(SPELL_AURA_MOD_RANGED_HASTE, -20, 0, TARGET_UNIT_TARGET_ENEMY) });
            shape.DurationInMS = 10000;
            shape.IsDurationFixed = true;
        }

        // Mana Burn and Life Burn keep their hit, whose amount HandleBurnDamage sets at the cast.  Life Burn's damage over time goes
        add(EQ_AA_MANA_BURN, 1, { { SPELL_EFFECT_SCHOOL_DAMAGE, 0, OLD_BURN_DAMAGE, 0 } }, { Keep() });
        add(EQ_AA_LIFE_BURN, 1, { { SPELL_EFFECT_SCHOOL_DAMAGE, 0, OLD_BURN_DAMAGE, 0 }, { AURA, SPELL_AURA_PERIODIC_DAMAGE, 825, 0 } }, { Keep() });

        // Cannibalization keeps its row: its two scripts ask GetCannibalizationHealthCost and GetCannibalizationManaGain for the amounts
        add(EQ_AA_CANNIBALIZATION, 1, { { SPELL_EFFECT_SCHOOL_DAMAGE, 0, 2047, 0 }, { SPELL_EFFECT_ENERGIZE, 0, 1066, POWER_MANA } }, { Keep(), Keep() });

        // Return Kick has no button: this is the hidden passive spell its parry goes through.  Double Riposte's parry rating uses the same one, so the rating stays
        // and Return Kick's percent gets an effect of its own (RefreshAAEffects sets both amounts)
        add(EQ_AA_RETURN_KICK, 1, { { AURA, SPELL_AURA_MOD_RATING, 0, RATING_MASK_PARRY } }, { Keep(), SetToAura(SPELL_AURA_MOD_PARRY_PERCENT, 0, 0, TARGET_UNIT_CASTER) });
        return shapes;
    }

    std::vector<ButtonShape> const& GetButtonShapes()
    {
        static std::vector<ButtonShape> const shapes = BuildButtonShapes();
        return shapes;
    }

    // The spell of a shape: its rank's button, or Return Kick's passive
    uint32 GetShapeSpellID(EverQuestAACatalog const& catalog, ButtonShape const& shape)
    {
        if (shape.AAID == EQ_AA_RETURN_KICK)
        {
            for (auto effectIt = catalog.Effects.lower_bound(std::make_tuple(shape.AAID, shape.Rank, uint8(0)));
                effectIt != catalog.Effects.end() && std::get<0>(effectIt->first) == shape.AAID && std::get<1>(effectIt->first) == shape.Rank; ++effectIt)
                if (effectIt->second.Kind == EQ_AA_EFFECT_KIND_AURA && effectIt->second.Carrier != 0)
                    return effectIt->second.Carrier;
            return 0;
        }
        EverQuestAARank const* rankRow = catalog.GetRank(shape.AAID, shape.Rank);
        return rankRow != nullptr ? rankRow->SpellID : 0;
    }

    SpellDurationEntry const* FindPlainDuration(uint32 durationInMS)
    {
        for (uint32 i = 0; i < sSpellDurationStore.GetNumRows(); ++i)
            if (SpellDurationEntry const* entry = sSpellDurationStore.LookupEntry(i))
                if (entry->Duration[0] == int32(durationInMS) && entry->Duration[1] == 0 && entry->Duration[2] == int32(durationInMS))
                    return entry;
        return nullptr;
    }

    void WriteEffect(SpellEffectInfo& effect, NewEffect const& newEffect, SpellRadiusEntry const* radius)
    {
        effect.Effect = newEffect.Effect;
        effect.ApplyAuraName = newEffect.Aura;
        effect.Amplitude = newEffect.PeriodInMS;
        effect.DieSides = 0;
        effect.RealPointsPerLevel = 0.0f;
        effect.BasePoints = newEffect.Amount;
        effect.PointsPerComboPoint = 0.0f;
        effect.ValueMultiplier = 0.0f;
        effect.DamageMultiplier = 1.0f;
        effect.BonusMultiplier = 0.0f;
        effect.MiscValue = newEffect.MiscValue;
        effect.MiscValueB = 0;
        effect.Mechanic = MECHANIC_NONE;
        effect.TargetA = SpellImplicitTargetInfo(newEffect.Target);
        effect.TargetB = SpellImplicitTargetInfo();
        effect.RadiusEntry = newEffect.Target == TARGET_UNIT_CASTER_AREA_PARTY ? radius : nullptr;
        effect.ChainTarget = 0;
        effect.ItemType = 0;
        effect.TriggerSpell = 0;
        effect.SpellClassMask = flag96();
        effect.MaxLevel = 0;
    }

    bool IsElementalForm(uint16 aaID)
    {
        return aaID == EQ_AA_ELEMENTAL_FORM_FIRE || aaID == EQ_AA_ELEMENTAL_FORM_WATER || aaID == EQ_AA_ELEMENTAL_FORM_EARTH || aaID == EQ_AA_ELEMENTAL_FORM_AIR;
    }

    bool HasPositiveEffect(SpellInfo const* spellInfo)
    {
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spellInfo->Effects[i].Effect != 0 && spellInfo->IsPositiveEffect(i) == true)
                return true;
        return false;
    }

    // What Purify Body takes off.  A curse, disease, poison or magic goes, unless it is the player's own or a friend's spell that also helps (the Necromancer's Lich
    // spells cost health, the tree forms root).  Anything else goes only when an enemy put it on: what a friend's or the player's own spell leaves behind (Weakened
    // Soul, Recently Bandaged) stays, and so do a boss's own marks, what outlasts death (resurrection sickness), fear and charm
    bool IsRemovedByPurifyBody(Player* player, Aura const* aura, EverQuestAACatalog const& catalog)
    {
        SpellInfo const* spellInfo = aura->GetSpellInfo();
        if (spellInfo->IsPositive() == true || spellInfo->IsPassive() == true || aura->GetType() != UNIT_AURA_TYPE)
            return false;
        if (catalog.CarrierSpellIDs.count(aura->GetId()) != 0 || MWMetaMechanics::IsMechanicSpell(aura->GetId()) == true)
            return false;
        if (spellInfo->HasAttribute(SPELL_ATTR3_ALLOW_AURA_WHILE_DEAD) == true)
            return false;
        if (spellInfo->HasAura(SPELL_AURA_MOD_FEAR) == true || spellInfo->HasAura(SPELL_AURA_MOD_CHARM) == true || spellInfo->HasAura(SPELL_AURA_AOE_CHARM) == true)
            return false;
        Unit* caster = aura->GetCaster();
        bool const isFromFriend = caster != nullptr ? caster == player || caster->IsFriendlyTo(player) == true : aura->GetCasterGUID().IsPlayer();
        if (isFromFriend == true && HasPositiveEffect(spellInfo) == true)
            return false;
        if (spellInfo->Dispel == DISPEL_MAGIC || spellInfo->Dispel == DISPEL_CURSE || spellInfo->Dispel == DISPEL_DISEASE || spellInfo->Dispel == DISPEL_POISON)
            return true;
        if (spellInfo->HasAttribute(SPELL_ATTR0_NO_IMMUNITIES) == true || aura->IsPermanent() == true || spellInfo->HasAreaAuraEffect() == true)
            return false;
        if (isFromFriend == true)
            return false;
        Creature const* creature = caster != nullptr ? caster->ToCreature() : nullptr;
        return creature == nullptr || (creature->isWorldBoss() == false && creature->IsDungeonBoss() == false);
    }
}

// ShapeButtonSpell, for every spell as the store loads.  LoadSpellData and LoadCatalog have both run
void EverQuestAAMod::ShapeRepairedButtonSpell(SpellInfo* spellInfo)
{
    // Jam Fest: every bard song gives its own bard attack speed while it plays (EverQuest_BardSongAuraScript works out the amount), so it ends with the last
    // song by itself.  A song only uses its first effect
    if (EverQuest->IsSpellAnEQBardSong(spellInfo->Id) == true)
    {
        if (spellInfo->Effects[1].Effect != 0 || spellInfo->Effects[2].Effect != 0)
        {
            LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: bard song {} has more than one effect, so Jam Fest gives no attack speed with it", spellInfo->Id);
            return;
        }
        WriteEffect(spellInfo->Effects[1], SetToAura(SPELL_AURA_MOD_MELEE_HASTE, 0, 0, TARGET_UNIT_CASTER), nullptr);
        WriteEffect(spellInfo->Effects[2], SetToAura(SPELL_AURA_MOD_RANGED_HASTE, 0, 0, TARGET_UNIT_CASTER), nullptr);
        EverQuest->SpellDataBySpellID[spellInfo->Id].HasteType = EQ_HASTE_TYPE_SPELL_V3;
        ++Catalog.JamFestSongCount;
        return;
    }

    ButtonShape const* shape = nullptr;
    for (ButtonShape const& candidate : GetButtonShapes())
        if (GetShapeSpellID(Catalog, candidate) == spellInfo->Id)
        {
            shape = &candidate;
            break;
        }
    if (shape == nullptr)
        return;

    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        SpellEffectInfo const& effect = spellInfo->Effects[i];
        OldEffect const expected = i < shape->OldEffects.size() ? shape->OldEffects[i] : OldEffect{ 0, 0, 0, 0 };
        if (effect.Effect == expected.Effect && (effect.Effect == 0 || (uint32(effect.ApplyAuraName) == expected.Aura && effect.BasePoints + effect.DieSides == expected.Amount &&
            effect.MiscValue == expected.MiscValue)))
            continue;
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: ability {} rank {}: spell {} is not the row expected (effect {} is {}, aura {}, amount {}, misc {}), so it keeps its own effects",
            shape->AAID, uint32(shape->Rank), spellInfo->Id, uint32(i), effect.Effect, uint32(effect.ApplyAuraName), effect.BasePoints + effect.DieSides, effect.MiscValue);
        return;
    }
    SpellDurationEntry const* duration = shape->DurationInMS != 0 ? FindPlainDuration(shape->DurationInMS) : nullptr;
    if (shape->DurationInMS != 0 && duration == nullptr)
    {
        LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: ability {} rank {}: SpellDuration.dbc has no row of {} ms, so spell {} keeps its own effects", shape->AAID, uint32(shape->Rank),
            shape->DurationInMS, spellInfo->Id);
        return;
    }

    SpellRadiusEntry const* radius = spellInfo->Effects[0].RadiusEntry;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        NewEffect const newEffect = i < shape->NewEffects.size() ? shape->NewEffects[i] : NewEffect();
        if (newEffect.Kind != NEW_EFFECT_KEEP)
            WriteEffect(spellInfo->Effects[i], newEffect, radius);
        if (newEffect.Kind == NEW_EFFECT_SET && newEffect.Target == TARGET_UNIT_TARGET_ENEMY)
            spellInfo->SetEffectNegative(i);
    }
    EverQuestSpell& spellData = EverQuest->SpellDataBySpellID[spellInfo->Id];
    if (duration != nullptr)
    {
        // The module's own duration is what counts for an EverQuest spell, the core's is only the fallback
        spellInfo->DurationEntry = duration;
        spellData.AuraDurationBaseInMS = shape->DurationInMS;
        spellData.AuraDurationAddPerLevelInMS = 0;
        spellData.AuraDurationMaxInMS = shape->DurationInMS;
    }
    if (shape->IsOverHaste == true)
        spellData.HasteType = EQ_HASTE_TYPE_SPELL_V3;
    if (shape->IsDurationFixed == true)
        Catalog.FixedDurationSpellIDs.insert(spellInfo->Id);
    if (shape->ManaPerTickInHundredths != 0)
        Catalog.ManaPerTickBySpellID[spellInfo->Id] = shape->ManaPerTickInHundredths;

    if (IsElementalForm(shape->AAID) == true)
        Catalog.ElementalFormSpellIDs.push_back(spellInfo->Id);
    if (shape->AAID == EQ_AA_DIVINE_RESURRECTION)
        spellInfo->AttributesEx4 |= SPELL_ATTR4_NOT_IN_ARENA_OR_RATED_BATTLEGROUND;    // As Rebirth
    if (shape->AAID == EQ_AA_CANNIBALIZATION)
        Catalog.CannibalizationSpellID = spellInfo->Id;
    if (shape->AAID == EQ_AA_PURIFY_BODY)
        Catalog.PurifyBodySpellID = spellInfo->Id;
    if (shape->AAID == EQ_AA_DIVINE_STUN)
        Catalog.DivineStunSpellID = spellInfo->Id;
    if (shape->AAID == EQ_AA_RETURN_KICK)
        Catalog.ReturnKickCarrierSpellID = spellInfo->Id;
    if (shape->AAID == EQ_AA_MANA_BURN || shape->AAID == EQ_AA_LIFE_BURN)
    {
        // They grow with the caster's mana or health already: no critical hit, no spell power, no talent, no worn focus
        // Nor is either reflected: the hit would take the caster's own health, and kill with Life Burn
        spellInfo->AttributesEx |= SPELL_ATTR1_NO_REFLECTION;
        spellInfo->AttributesEx2 |= SPELL_ATTR2_CANT_CRIT;
        spellInfo->AttributesEx3 |= SPELL_ATTR3_IGNORE_CASTER_MODIFIERS;
        spellData.DamageIsFixed = true;
        (shape->AAID == EQ_AA_MANA_BURN ? Catalog.ManaBurnSpellID : Catalog.LifeBurnSpellID) = spellInfo->Id;
    }
    spellInfo->_InitializeExplicitTargetMask();
    ++Catalog.ShapedButtonCount;

    std::string effectText;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        if (spellInfo->Effects[i].Effect != 0)
            effectText += fmt::format(" [{} aura {} amount {} misc {} target {}]", spellInfo->Effects[i].Effect, uint32(spellInfo->Effects[i].ApplyAuraName),
                spellInfo->Effects[i].BasePoints + spellInfo->Effects[i].DieSides, spellInfo->Effects[i].MiscValue, uint32(spellInfo->Effects[i].TargetA.GetTarget()));
    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA button {} rank {}, spell {}:{} {} ms", shape->AAID, uint32(shape->Rank), spellInfo->Id, effectText, spellData.AuraDurationMaxInMS);
}

// ResolveCatalogSpells, with the spell store and spell_linked_spell loaded
void EverQuestAAMod::ResolveRepairedButtons()
{
    // Without the repaired buttons, a heal over time keeps its old rule too
    Catalog.HealOverTimeSpellIDs.clear();
    Catalog.OwnLevelLimitSpellIDs.clear();
    if (EverQuest->ConfigAAButtonEffectsEnable == false)
        return;

    // Divine Stun: the stun is the spell its button chains
    if (Catalog.DivineStunSpellID != 0)
    {
        bool isRaised = false;
        if (std::vector<int32> const* linkedSpellIDs = sSpellMgr->GetSpellLinked(int32(Catalog.DivineStunSpellID) + SPELL_LINK_HIT))
            for (int32 linkedSpellID : *linkedSpellIDs)
            {
                SpellInfo const* linkedInfo = linkedSpellID > 0 ? sSpellMgr->GetSpellInfo(uint32(linkedSpellID)) : nullptr;
                if (linkedInfo == nullptr || linkedInfo->HasAura(SPELL_AURA_MOD_STUN) == false)
                    continue;
                EverQuest->SpellDataBySpellID[uint32(linkedSpellID)].MaxCreatureTargetLevel = DIVINE_STUN_MAX_CREATURE_LEVEL;
                isRaised = true;
            }
        if (isRaised == false)
            LOG_ERROR(EQ_AA_LOG_CATEGORY, "EverQuest AA: Divine Stun, spell {}, chains no stun, so its level limit stays as it is", Catalog.DivineStunSpellID);
    }

    // Four crowd controls that stopped at creature level 52 or 55.  Their old limits still hold for a player's pet
    // (EverQuestMod::IsSpellBlockedByMaxCreatureTargetLevel)
    for (uint16 aaID : { EQ_AA_TURN_UNDEAD, EQ_AA_TURN_SUMMONED, EQ_AA_DEAD_MESMERIZATION, EQ_AA_FEARSTORM })
        for (auto rankIt = Catalog.Ranks.lower_bound(std::make_pair(aaID, uint8(0))); rankIt != Catalog.Ranks.end() && rankIt->first.first == aaID; ++rankIt)
            if (rankIt->second.SpellID != 0)
                Catalog.OwnLevelLimitSpellIDs.insert(rankIt->second.SpellID);

    // The heals over time: a spell that heals in steps for a minute at most, learned by a class (an ability's button and its old copies have learn level 1)
    // or given back by a drain a class learns.  No bard song, no ability
    std::unordered_set<uint32> recourseSpellIDs;
    for (auto const& dataPair : EverQuest->SpellDataBySpellID)
        if (dataPair.second.RecourseSpellID != 0 && dataPair.second.LearnLevel > 1)
            recourseSpellIDs.insert(dataPair.second.RecourseSpellID);
    std::unordered_set<uint32> abilitySpellIDs;
    for (auto const& rankPair : Catalog.Ranks)
        abilitySpellIDs.insert(rankPair.second.SpellID);
    for (auto const& dataPair : EverQuest->SpellDataBySpellID)
    {
        EverQuestSpell const& spellData = dataPair.second;
        if (spellData.AuraDurationMaxInMS == 0 || spellData.AuraDurationMaxInMS > HEAL_OVER_TIME_MAX_DURATION_IN_MS)
            continue;
        if ((spellData.LearnLevel <= 1 && recourseSpellIDs.count(dataPair.first) == 0) || abilitySpellIDs.count(dataPair.first) != 0)
            continue;
        if (EverQuest->IsSpellAnEQBardSong(dataPair.first) == true || EverQuest->BardSongEffectSpellIDs.count(dataPair.first) != 0 ||
            EverQuest->BardSongTickSpellIDs.count(dataPair.first) != 0)
            continue;
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(dataPair.first);
        if (spellInfo == nullptr)
            continue;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spellInfo->Effects[i].IsAura(SPELL_AURA_PERIODIC_HEAL) == true && spellInfo->Effects[i].Amplitude != 0)
            {
                Catalog.HealOverTimeSpellIDs.insert(dataPair.first);
                break;
            }
    }

    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: {} of {} buttons shaped", Catalog.ShapedButtonCount, GetButtonShapes().size());
    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: Jam Fest gives attack speed with {} songs", Catalog.JamFestSongCount);
    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: {} spells work on creatures up to the caster's own level, and on no boss", Catalog.OwnLevelLimitSpellIDs.size());
    LOG_INFO(EQ_AA_LOG_CATEGORY, ">> EverQuest AA: Spell Casting Reinforcement treats {} spells as heals over time", Catalog.HealOverTimeSpellIDs.size());
}

// OnSpellCast, through HandleHandBuiltCast
void EverQuestAAMod::HandleRepairedButtonCast(Player* player, uint32 spellID)
{
    if (Catalog.PurifyBodySpellID != 0 && spellID == Catalog.PurifyBodySpellID)
    {
        RemoveHarmfulEffects(player);
        return;
    }
    if (std::find(Catalog.ElementalFormSpellIDs.begin(), Catalog.ElementalFormSpellIDs.end(), spellID) == Catalog.ElementalFormSpellIDs.end())
        return;
    // One elemental form at a time, and only one rank of it.  Its look is a spell of its own
    for (uint32 formSpellID : Catalog.ElementalFormSpellIDs)
    {
        if (formSpellID == spellID)
            continue;
        EverQuestSpell const& formData = EverQuest->GetSpellDataForSpellID(formSpellID);
        for (uint32 auraSpellID : { formSpellID, formData.MaleFormSpellID, formData.FemaleFormSpellID })
            if (auraSpellID != 0)
                player->RemoveAurasDueToSpell(auraSpellID);
    }
}

void EverQuestAAMod::RemoveHarmfulEffects(Player* player)
{
    // Gathered first: taking one aura off can take off others, or put new ones on
    std::vector<std::pair<uint32, ObjectGuid>> aurasToRemove;
    for (auto const& auraPair : player->GetAppliedAuras())
    {
        Aura const* aura = auraPair.second != nullptr ? auraPair.second->GetBase() : nullptr;
        if (aura != nullptr && aura->GetSpellInfo() != nullptr && IsRemovedByPurifyBody(player, aura, Catalog) == true)
            aurasToRemove.emplace_back(aura->GetId(), aura->GetCasterGUID());
    }
    for (auto const& auraToRemove : aurasToRemove)
        player->RemoveAura(auraToRemove.first, auraToRemove.second);
}

// OnSpellCheckCast, through HandleHandBuiltCheckCast: Cannibalization never kills, and does nothing for a character without mana
bool EverQuestAAMod::HandleRepairedButtonCheckCast(Player* player, Spell const* spell, SpellCastResult& res) const
{
    uint32 const spellID = spell->GetSpellInfo()->Id;
    if (IsBurnSpell(spellID) == true)
        return HandleBurnCheckCast(player, spell, res);
    if (Catalog.CannibalizationSpellID == 0 || spellID != Catalog.CannibalizationSpellID)
        return false;
    if (player->GetMaxPower(POWER_MANA) != 0 && player->HasActivePowerType(POWER_MANA) == true && player->GetHealth() > player->CountPctFromMaxHealth(CANNIBALIZATION_HEALTH_PERCENT))
        return false;
    res = SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW;
    return true;
}

bool EverQuestAAMod::IsBurnSpell(uint32 spellID) const
{
    return spellID != 0 && (spellID == Catalog.ManaBurnSpellID || spellID == Catalog.LifeBurnSpellID);
}

// True when refused (res set), which costs no mana, no health and no reuse time.  The core asks at the start and at the end of the cast
bool EverQuestAAMod::HandleBurnCheckCast(Player* player, Spell const* spell, SpellCastResult& res) const
{
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo->Id == Catalog.ManaBurnSpellID && player->GetPower(POWER_MANA) == 0)
    {
        res = SPELL_FAILED_NO_POWER;
        return true;
    }
    Unit* target = spell->m_targets.GetUnitTarget();
    if (target == nullptr)
        return false;
    if (target->IsImmunedToDamageOrSchool(spellInfo->GetSchoolMask()) == true)
    {
        res = SPELL_FAILED_IMMUNE;
        return true;
    }
    uint64 const nowInMS = uint64(GameTime::GetGameTimeMS().count());
    BurnMarkState const* mark = target->CustomData.Get<BurnMarkState>(BURN_MARK_CUSTOMDATA);
    if (mark == nullptr || mark->EndsAtGameTimeMS <= nowInMS)
        return false;
    if (spell->IsMWDryCheck() == false)
        ChatHandler(player->GetSession()).SendSysMessage(fmt::format("{} was hit by a Mana Burn or Life Burn a short time ago. Neither has an effect there for another {} seconds.",
            target->GetName(), (mark->EndsAtGameTimeMS - nowInMS + 999) / 1000));
    res = SPELL_FAILED_CUSTOM_ERROR; // Custom id 0: no text of the client's own; the chat line says why
    return true;
}

// OnSpellCheckCast, once nothing refuses the cast.  The core's last check comes right before the cost and the hit, so the damage is set here; OnSpellCast is only
// called after the hit.  Mana Burn deals the caster's mana and Life Burn the caster's health; a player or a player's pet loses 35 % of full health at most, before
// anything that lowers damage
void EverQuestAAMod::HandleBurnDamage(Player* player, Spell* spell)
{
    if (Active == false || spell->IsMWDryCheck() == true || IsBurnSpell(spell->GetSpellInfo()->Id) == false)
        return;
    uint32 damage = spell->GetSpellInfo()->Id == Catalog.ManaBurnSpellID ? player->GetPower(POWER_MANA) : player->GetHealth();
    Unit* target = spell->m_targets.GetUnitTarget();
    if (target != nullptr && target->IsControlledByPlayer() == true)
        damage = std::min<uint32>(damage, target->CountPctFromMaxHealth(BURN_PLAYER_HEALTH_PERCENT));
    damage = std::min<uint32>(damage, uint32(std::numeric_limits<int32>::max()));
    GetPlayerState(player)->BurnDamage = damage;
    spell->SetSpellValue(SPELLVALUE_BASE_POINT0, int32(damage));
}

// OnSpellCast, after the hit.  Mana Burn takes all the mana; Life Burn leaves 20 % of full health, or what there is if that is less.  A player or a player's pet
// is safe from both burns for a minute
void EverQuestAAMod::HandleBurnCast(Player* player, Spell* spell)
{
    if (Active == false || spell == nullptr || spell->GetSpellInfo() == nullptr || IsBurnSpell(spell->GetSpellInfo()->Id) == false)
        return;
    if (Unit* target = spell->m_targets.GetUnitTarget())
        if (target->IsControlledByPlayer() == true)
            target->CustomData.GetDefault<BurnMarkState>(BURN_MARK_CUSTOMDATA)->EndsAtGameTimeMS = uint64(GameTime::GetGameTimeMS().count()) + BURN_PLAYER_MARK_IN_MS;
    if (player->IsAlive() == false)
        return;
    if (spell->GetSpellInfo()->Id == Catalog.ManaBurnSpellID)
        player->SetPower(POWER_MANA, 0);
    else
        player->SetHealth(std::min<uint32>(player->GetHealth(), std::max<uint32>(player->CountPctFromMaxHealth(LIFE_BURN_HEALTH_LEFT_PERCENT), 1)));
}

// What the target has on it can lower a burn's damage, but never raise it
void EverQuestAAMod::ApplyBurnDamageLimit(Unit* attacker, int32& damage, SpellInfo const* spellInfo)
{
    if (Active == false || attacker == nullptr || spellInfo == nullptr || attacker->IsPlayer() == false || IsBurnSpell(spellInfo->Id) == false)
        return;
    damage = std::min<int32>(damage, int32(GetPlayerState(attacker->ToPlayer())->BurnDamage));
}

bool EverQuestAAMod::IsCannibalizationSpell(uint32 spellID) const
{
    return spellID != 0 && spellID == Catalog.CannibalizationSpellID;
}

// The health can have fallen since the cast was allowed, so one point always stays
int32 EverQuestAAMod::GetCannibalizationHealthCost(Unit const* caster) const
{
    return std::min<int32>(int32(caster->CountPctFromMaxHealth(CANNIBALIZATION_HEALTH_PERCENT)), int32(caster->GetHealth()) - 1);
}

int32 EverQuestAAMod::GetCannibalizationManaGain(Unit const* caster) const
{
    return int32(CalculatePct(caster->GetMaxPower(POWER_MANA), CANNIBALIZATION_MANA_PERCENT));
}

// The regeneration tick (UpdateAAScriptsForPlayer): Elemental Form: Water and Improved Familiar, both when both are on
int32 EverQuestAAMod::GetButtonManaPerTick(Player const* player) const
{
    int32 hundredths = 0;
    for (auto const& manaPair : Catalog.ManaPerTickBySpellID)
        if (player->HasAura(manaPair.first) == true)
            hundredths += manaPair.second;
    return hundredths;
}

// EverQuest_BardSongAuraScript: the attack speed a song's own bard gets while it plays
int32 EverQuestAAMod::GetJamFestHastePercent(Unit* caster)
{
    if (Active == false || caster == nullptr || caster->IsPlayer() == false)
        return 0;
    int32 rank = GetPlayerScriptValue(caster->ToPlayer(), EQ_AA_SPA_SCRIPT_SONG_LEVELS);
    return std::clamp<int32>(rank, 0, JAM_FEST_RANKS) * JAM_FEST_HASTE_PERCENT_PER_RANK;
}

// What Spell Casting Reinforcement or its Mastery adds to a heal over time.  The Mastery's percent is the whole of it, not on top of rank 3's
static uint32 GetHealOverTimePercent(EverQuestMod::FocusBreakdown const& breakdown)
{
    if (breakdown.AAPercent == 0)
        return 0;
    if (breakdown.AAID == EQ_AA_SPELL_CASTING_REINFORCEMENT)
        return REINFORCEMENT_HEAL_OVER_TIME_PERCENT[std::clamp<uint32>(breakdown.AARank, 1, uint32(std::size(REINFORCEMENT_HEAL_OVER_TIME_PERCENT))) - 1];
    if (breakdown.AAID == EQ_AA_SPELL_CASTING_REINFORCEMENT_MASTERY)
        return REINFORCEMENT_MASTERY_HEAL_OVER_TIME_PERCENT;
    return breakdown.AAPercent;
}

// OnCalcMaxDuration: how much longer a player's spell lasts, in percent
uint32 EverQuestAAMod::GetDurationFocusPercent(Player* player, SpellInfo const* spellInfo)
{
    if (Active == true && Catalog.FixedDurationSpellIDs.count(spellInfo->Id) != 0)
        return 0;
    EverQuestMod::FocusBreakdown breakdown;
    EverQuest->GetFocusBreakdownForPlayer(player, EQ_ITEM_FOCUS_TYPE_DURATION, spellInfo, breakdown);
    if (Active == true && Catalog.HealOverTimeSpellIDs.count(spellInfo->Id) != 0)
        return breakdown.ItemPercent + GetHealOverTimePercent(breakdown);
    return breakdown.Percent;
}

// ModifyPeriodicDamageAurasTick, which carries heals too.  Only whole ticks heal, and a few percent more time is seldom one more tick.  So the ticks there are share
// the healing of the ticks without the ability plus its percent, rounded up, and never less than a tick without it
uint32 EverQuestAAMod::GetHealOverTimeTick(Unit* target, Unit* caster, uint32 heal, SpellInfo const* spellInfo)
{
    if (Active == false || Catalog.HealOverTimeSpellIDs.count(spellInfo->Id) == 0 || target == nullptr || caster == nullptr || caster->IsPlayer() == false)
        return heal;
    EverQuestMod::FocusBreakdown breakdown;
    EverQuest->GetFocusBreakdownForPlayer(caster->ToPlayer(), EQ_ITEM_FOCUS_TYPE_DURATION, spellInfo, breakdown);
    uint32 percent = GetHealOverTimePercent(breakdown);
    if (percent == 0)
        return heal;
    Aura const* aura = target->GetAura(spellInfo->Id, caster->GetGUID());
    if (aura == nullptr || aura->GetMaxDuration() <= 0)
        return heal;
    int32 periodInMS = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS && periodInMS <= 0; ++i)
        if (AuraEffect const* effect = aura->GetEffect(i))
            if (effect->GetAuraType() == SPELL_AURA_PERIODIC_HEAL)
                periodInMS = effect->GetAmplitude();
    if (periodInMS <= 0)
        return heal;
    int64 durationInMS = EverQuest->GetEQSpellAuraDurationInMSForLevel(EverQuest->GetSpellDataForSpellID(spellInfo->Id), EverQuest->GetLevelForEQRules(caster));
    durationInMS += durationInMS * int64(breakdown.ItemPercent) / 100;
    int64 ticksWithout = durationInMS / periodInMS;
    int64 ticks = aura->GetMaxDuration() / periodInMS;
    if (ticksWithout <= 0 || ticks <= 0)
        return heal;
    int64 share = (int64(heal) * ticksWithout * int64(100 + percent) + ticks * 100 - 1) / (ticks * 100);
    return std::max<uint32>(heal, uint32(share));
}
