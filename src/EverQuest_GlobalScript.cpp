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

#include "LootMgr.h"
#include "MWAbilityLink.h"
#include "MWMetaMgr.h"
#include "ScriptMgr.h"
#include "SpellInfo.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"
#include "EverQuest_SpellTalentAlignment.h"

using namespace std;

class EverQuest_GlobalScript: public GlobalScript
{
public:
    EverQuest_GlobalScript() : GlobalScript("EverQuest_GlobalScript") {}

    bool CouldLootSourceBePrerolledEQCreature(Loot& loot, LootStore const& lootStore)
    {
        // Pick Pocket loot is its own loot table and is not prerolled, so the filter needs to ignore it
        if (&lootStore == &LootTemplates_Pickpocketing)
            return false;
        if (loot.sourceWorldObjectGUID.IsCreature() == false)
            return false;
        uint32 entryID = loot.sourceWorldObjectGUID.GetEntry();
        if (entryID < EverQuest->ConfigSystemCreatureTemplateIDMin || entryID > EverQuest->ConfigSystemCreatureTemplateIDMax)
            return false;
        return true;
    }

    void OnLoadSpellCustomAttr(SpellInfo* spell) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (spell == nullptr)
            return;

        // T1554: the ability point buttons Rampage, Warcry and Escape get their effects.  First, so what follows sees the finished row
        EverQuestAA->ShapeButtonSpell(spell);

        // 34-A5 group C (Chaotic Stab): Piercing Backstab's "from behind" is the module's to check (OnSpellCheckCast), so the AA can lift it.  The
        // system configs (its ids) load at OnAfterConfigLoad, before this.  T1310: the Ability Link still has to know the side, for its apparition
        if (EverQuest->IsPiercingBackstabSpell(spell->Id) == true)
        {
            spell->AttributesCu &= ~SPELL_ATTR0_CU_REQ_CASTER_BEHIND_TARGET;
            MWAbilityLink::SetModuleCastSide(spell->Id, MWAbilityLink::CAST_SIDE_BEHIND);
        }

        // Used to keep worn spell effects on creatures to persist when the creature evades
        if (EverQuest->IsWornEffectSpell(spell->Id))
        {
            spell->AttributesCu |= SPELL_ATTR0_CU_IGNORE_EVADE;
            spell->AttributesEx3 |= SPELL_ATTR3_ALLOW_AURA_WHILE_DEAD;
        }

        // A creature's light source is only put on when it enters the world, so an evade must not take it away
        if (EverQuest->IsCarriedLightSpell(spell->Id))
            spell->AttributesCu |= SPELL_ATTR0_CU_IGNORE_EVADE;

        // Since _ApplyAllItemMods runs at login, setting not save here prevest auras from hanging over and duplicating up
        if (EverQuest->IsItemEquipAuraSpell(spell) == true)
            spell->AttributesCu |= SPELL_ATTR0_CU_AURA_CANNOT_BE_SAVED;

        // A few WOW talent auras hide behind AuraEffect::IsAffectedOnSpell, which has no runtime hook the way spell modifiers do (see EverQuest_SpellTalentAlignment),
        // so the only way to let them reach EverQuest spells is to adjust their loaded spell data
        if (EverQuest->ConfigSpellTalentAlignmentEnabled == true)
        {
            // Shatter's crit bonus against frozen targets: family 0 is a wildcard in IsAffectedOnSpell, letting EverQuest spells benefit
            // The mage's other spells benefit too, which the stock mask nearly covered anyway
            if (spell->Id == EQ_SPELL_ID_MAGE_SHATTER_RANK1 || spell->Id == EQ_SPELL_ID_MAGE_SHATTER_RANK2 || spell->Id == EQ_SPELL_ID_MAGE_SHATTER_RANK3)
                spell->SpellFamilyName = SPELLFAMILY_GENERIC;

            // Fingers of Frost's "treated as frozen" buff has a similar condition.  The wildcard makes every aura-state check by this caster pass while the buff is up, which is safe for a mage
            if (spell->Id == EQ_SPELL_ID_MAGE_FINGERS_OF_FROST_BUFF)
                spell->SpellFamilyName = SPELLFAMILY_GENERIC;

            // Frost Channeling's mana cost reduction only covers the three mage schools, so EverQuest spells of other schools would/ miss it.  Widening to all magic schools changes nothing for the mage's own spells, which all sit inside the original mask
            if (spell->Id == EQ_SPELL_ID_MAGE_FROST_CHANNELING_RANK1 || spell->Id == EQ_SPELL_ID_MAGE_FROST_CHANNELING_RANK2 || spell->Id == EQ_SPELL_ID_MAGE_FROST_CHANNELING_RANK3)
            {
                if (spell->Effects[EFFECT_0].ApplyAuraName == SPELL_AURA_MOD_POWER_COST_SCHOOL_PCT)
                    spell->Effects[EFFECT_0].MiscValue = SPELL_SCHOOL_MASK_MAGIC;
            }

            // Renewed Hope's crit bonus against Weakened Soul targets sits behind the same IsAffectedOnSpell gate as Shatter, so the wildcard treatment lets EverQuest heals benefit (the Weakened Soul condition itself stays in the core)
            if (spell->Id == EQ_SPELL_ID_PRIEST_RENEWED_HOPE_RANK1 || spell->Id == EQ_SPELL_ID_PRIEST_RENEWED_HOPE_RANK2)
                spell->SpellFamilyName = SPELLFAMILY_GENERIC;
        }

        // Research 38-D: which EverQuest skill a discipline acts on.  The discipline table loads at OnAfterConfigLoad, before this
        EverQuest->RegisterDisciplineSkillOnLoad(spell);

        // Only adjust EQ-generated spells
        if (spell->World != MW_WORLD_NORRATH)
            return;
        if (EverQuest->IsSpellAnEQSpell(spell->Id) == false)
            return;

        // Research 38-B: Dragon Punch loses Bash Forbearance's whole-cast refusal while its stun can't land, and the O-278 count
        EverQuest->PrepareEQCombatSkillSpellInfoOnLoad(spell);

        // Outdoor only spells are refused indoors by this module rather than taken off by the core
        EverQuest->RegisterOutdoorOnlySpell(spell);

        // Remember which spells an EQ rogue weapon poison actually procs, so the rogue poison talents can recognize one
        EverQuest->RegisterEQWeaponPoisonProcSpells(spell);

        bool hasHarmfulPeriodic = false;
        bool hasAuraEffect = false;
        bool allSelfTargeted = true;
        bool hasPositiveEffect = false;
        bool hasNegativeEffect = false;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spell->Effects[i].IsEffect() == false)
                continue;

            if (spell->Effects[i].ApplyAuraName != 0)
                hasAuraEffect = true;

            if (EverQuest->IsHarmfulPeriodicAuraType(spell->Effects[i].ApplyAuraName) == true)
                hasHarmfulPeriodic = true;

            uint32 targetA = spell->Effects[i].TargetA.GetTarget();
            if (targetA != TARGET_UNIT_CASTER && targetA != 0)
                allSelfTargeted = false;

            if (spell->IsPositiveEffect(i))
                hasPositiveEffect = true;
            else
                hasNegativeEffect = true;
        }

        if (EverQuest->ConfigSpellDisableStackingOfSameDOT == true)
        {
            if (hasHarmfulPeriodic)
                spell->AttributesCu |= SPELL_ATTR0_CU_SINGLE_AURA_STACK;
        }

        // In EQ, a recast of the same spell should refresh it with the rogue poison as an exception in that in can carry the critical hit bonus
        // for the rogue that applied it, so a second rogue can have their own copy instead of refreshing
        if (hasAuraEffect == true && EverQuest->IsWornEffectSpell(spell->Id) == false && (EverQuest->ConfigSystemRoguePoisonMarkerSpellID == 0 || spell->Id != EverQuest->ConfigSystemRoguePoisonMarkerSpellID))
            spell->AttributesCu |= SPELL_ATTR0_CU_SINGLE_AURA_STACK;

        // Damage over time is the exception to the shared copy, but which spells that covers can't be settled until every spell chained to it has its attributes, so
        // it's finished at startup (BuildPerCasterDoTSpells)
        if (hasAuraEffect == true)
            EverQuest->RememberLoadedEQSpellInfo(spell);

        // The Meta mechanic spells keep one shared copy per target no matter who applied it (research 36 D1743, as the class auras did).  The registry
        // is filled at OnAfterConfigLoad, before this
        if (MWMetaMechanics::IsMechanicSpell(spell->Id) == true && hasAuraEffect == true)
            spell->AttributesCu |= SPELL_ATTR0_CU_SINGLE_AURA_STACK;

        // Self buffs that tick damage shouldn't break effects
        if (allSelfTargeted && hasHarmfulPeriodic)
            spell->AttributesEx4 |= SPELL_ATTR4_DAMAGE_DOESNT_BREAK_AURAS;

        // By default in WoW, buffs that have a cost are treated as a debuff (can't be removed).  That's not EQ behavior.
        if (allSelfTargeted && hasPositiveEffect && hasNegativeEffect)
        {
            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                if (spell->Effects[i].IsEffect() == false)
                    continue;
                spell->ForceEffectPositive(i);
            }
        }
    }

    bool OnItemRoll(Player const* player, LootStoreItem const* lootStoreItem, float& chance, Loot& loot, LootStore const& lootStore) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        if (CouldLootSourceBePrerolledEQCreature(loot, lootStore) == false)
            return true;

        // Prerolls are keyed by map instance since creature GUIDs repeat across instance copies of a map
        if (player == nullptr)
            return true;
        Map* lootMap = player->GetMap();

        // For any items that are on prerolled creatures, restrict drops to align to what was prerolled
        if (EverQuest->HasPreloadedLootItemIDsForCreatureGUID(lootMap, loot.sourceWorldObjectGUID) == false)
            return true;

        if (EverQuest->HasPreloadedLootItemIDForCreatureGUID(lootMap, loot.sourceWorldObjectGUID, lootStoreItem->itemid))
            chance = 100.0f;
        else
            chance = 0.0f;
        return true;
    }

    void OnBeforeDropAddItem(Player const* player, Loot& loot, bool /*canRate*/, uint16 /*lootMode*/, LootStoreItem* lootStoreItem, LootStore const& store) override
    {
        if (EverQuest->IsEnabled == false)
            return;
        if (CouldLootSourceBePrerolledEQCreature(loot, store) == false)
            return;
        if (player == nullptr)
            return;
        Map* lootMap = player->GetMap();

        if (EverQuest->HasPreloadedLootItemIDsForCreatureGUID(lootMap, loot.sourceWorldObjectGUID) == false)
            return;

        uint32 prerolledCount = EverQuest->GetPreloadedLootCountForCreatureGUID(lootMap, loot.sourceWorldObjectGUID, lootStoreItem->itemid);
        if (prerolledCount > 0)
        {
            // Clamp so a large quantity doesn't truncate vs the uint8 limit
            uint8 clampedCount = prerolledCount > 255 ? 255 : uint8(prerolledCount);
            // Note: this writes to the SHARED loot store item, which the core reads right after this hook returns.
            // Every drop sets it before use so it self-corrects, but two maps looting the same template at the same
            // instant can cross counts (worst case: wrong stack size). Fixing that fully needs a core hook change.
            lootStoreItem->mincount = clampedCount;
            lootStoreItem->maxcount = clampedCount;
        }
    }

    // Called when GroupID > 0 and chance == 0
    bool OnBeforeLootEqualChanced(Player const* player, list<LootStoreItem*> /*equalChanced*/, Loot& loot, LootStore const& lootStore) override
    {
        if (EverQuest->IsEnabled == false)
            return true;
        if (CouldLootSourceBePrerolledEQCreature(loot, lootStore) == false)
            return true;
        if (player == nullptr)
            return true;

        // Fail it so only prerolled items drop
        if (EverQuest->HasPreloadedLootItemIDsForCreatureGUID(player->GetMap(), loot.sourceWorldObjectGUID))
            return false;

        return true;
    }

    bool OnIsAffectedBySpellModCheck(SpellInfo const* affectSpell, SpellInfo const* checkSpell, SpellModifier const* mod) override
    {
        // To make talents work with EQ spells, need to bypass this check that'll never match due to family class mismatches
        if (EverQuest->IsEnabled == false)
            return true;
        if (affectSpell == nullptr || checkSpell == nullptr || mod == nullptr)
            return true;
        // 34-A5 group B: Healing Gift's carrier reaches no spell by itself (a private family and bit); here it reaches heals, whatever the
        // talent alignment setting
        if (EverQuestAA->IsHealOnlyModifierCarrier(affectSpell->Id) == true)
            return EverQuestAAMod::IsSpellAHealForModifierCarrier(checkSpell) == false;
        if (EverQuest->ConfigSpellTalentAlignmentEnabled == false)
            return true;
        if (EverQuestTalentAlignment->ShouldTalentModAffectEQSpell(affectSpell, checkSpell, mod) == true)
            return false;
        return true;
    }

    void OnIsSpellEffectAffectedBySpellMod(SpellInfo const* affectSpell, SpellInfo const* checkSpell, SpellModifier const* mod, uint8 effIndex, bool& affected) override
    {
        // A talent that changes one effect of its WOW spells changes the matching effects of an EQ spell, wherever they sit among its 12
        if (EverQuest->IsEnabled == false)
            return;
        if (EverQuest->ConfigSpellTalentAlignmentEnabled == false)
            return;
        if (affectSpell == nullptr || checkSpell == nullptr || mod == nullptr)
            return;
        EverQuestTalentAlignment->SetTalentModEQSpellEffectReach(affectSpell, checkSpell, mod, effIndex, affected);
    }
};

void AddEverQuestGlobalScripts()
{
    new EverQuest_GlobalScript();
}
