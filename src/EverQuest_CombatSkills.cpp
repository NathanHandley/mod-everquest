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

// EverQuest combat skills (MWDevNotes research 38, row 38-B): the skill value from TAKP's cap table, the pressed skills (Round Kick, Tiger Claw, Eagle Strike,
// Dragon Punch, Flying Kick, Disarm, and Hard Kick's refusal), and the item focus exclusion.  The spells, their damage and their cooldowns are the converter's
// (38-T): nothing here adds to a hit except the optional Flying Kick floor.  Every balance number comes from systemconfigs or the cap table

#include "Chat.h"
#include "Creature.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MWClasses.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "ThreatManager.h"
#include "Unit.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

using namespace std;

static uint32 GetSkillCapKey(uint16 eqSkill, uint8 eqClassID)
{
    return (uint32(eqSkill) << 8) | uint32(eqClassID);
}

// mod_everquest_skillcap (converter, research 38-T): TAKP's cap for each class that has the skill, from its first level with a cap to 65
void EverQuestMod::LoadSkillCapData()
{
    SkillCapsBySkillAndEQClass.clear();
    QueryResult queryResult = WorldDatabase.Query("SELECT skill, eqclass, level, cap FROM mod_everquest_skillcap");
    uint32 rowCount = 0;
    if (queryResult)
    {
        do
        {
            Field* fields = queryResult->Fetch();
            uint16 eqSkill = fields[0].Get<uint16>();
            uint8 eqClassID = fields[1].Get<uint8>();
            uint8 level = fields[2].Get<uint8>();
            uint16 cap = fields[3].Get<uint16>();
            if (level < 1 || level > EQ_SKILL_CAP_MAX_LEVEL)
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod::LoadSkillCapData: skill {} class {} has a row at level {}, outside 1-{}; ignored", eqSkill, eqClassID, level,
                    EQ_SKILL_CAP_MAX_LEVEL);
                continue;
            }
            auto capIter = SkillCapsBySkillAndEQClass.find(GetSkillCapKey(eqSkill, eqClassID));
            if (capIter == SkillCapsBySkillAndEQClass.end())
            {
                std::array<uint16, EQ_SKILL_CAP_MAX_LEVEL + 1> caps;
                caps.fill(0);
                capIter = SkillCapsBySkillAndEQClass.emplace(GetSkillCapKey(eqSkill, eqClassID), caps).first;
            }
            capIter->second[level] = cap;
            ++rowCount;
        } while (queryResult->NextRow());
    }
    // With the converter's combat skills off there are no buttons and no caps, which is no error
    if (rowCount == 0 && CombatSkillButtonSpellIDsByEQSkill.empty() == false)
        LOG_ERROR("module.EverQuest", "EverQuestMod::LoadSkillCapData: mod_everquest_skillcap is empty, so every EverQuest combat skill button refuses");
    else if (rowCount == 0)
        LOG_INFO("module.EverQuest", "EverQuestMod::LoadSkillCapData: no EverQuest combat skills in this conversion");
    LOG_INFO("module.EverQuest", ">> Loaded {} EverQuest skill caps for {} class skills, and {} EverQuest combat skill buttons", rowCount,
        uint32(SkillCapsBySkillAndEQClass.size()), uint32(CombatSkillButtonSpellIDsByEQSkill.size()));
}

uint16 EverQuestMod::GetEQSkillForSpell(uint32 spellID)
{
    auto spellIter = SpellDataBySpellID.find(spellID);
    if (spellIter == SpellDataBySpellID.end())
        return 0;
    return spellIter->second.EQSkill;
}

bool EverQuestMod::IsEQCombatSkillButton(uint32 spellID)
{
    uint16 eqSkill = GetEQSkillForSpell(spellID);
    if (eqSkill == 0)
        return false;
    auto buttonIter = CombatSkillButtonSpellIDsByEQSkill.find(eqSkill);
    return buttonIter != CombatSkillButtonSpellIDsByEQSkill.end() && buttonIter->second == spellID;
}

bool EverQuestMod::IsEQMonkAttackSkill(uint16 eqSkill)
{
    switch (eqSkill)
    {
        case EQ_SKILL_ID_ROUND_KICK:
        case EQ_SKILL_ID_TIGER_CLAW:
        case EQ_SKILL_ID_EAGLE_STRIKE:
        case EQ_SKILL_ID_DRAGON_PUNCH:
        case EQ_SKILL_ID_FLYING_KICK:
            return true;
        default:
            return false;
    }
}

uint16 EverQuestMod::GetEQSkillCap(uint16 eqSkill, uint8 eqClassID, uint8 level)
{
    if (level < 1)
        return 0;
    auto capIter = SkillCapsBySkillAndEQClass.find(GetSkillCapKey(eqSkill, eqClassID));
    if (capIter == SkillCapsBySkillAndEQClass.end())
        return 0;
    return capIter->second[std::min<uint8>(level, EQ_SKILL_CAP_MAX_LEVEL)];
}

// The level a class's skill cap is read at (research 38 D3806a), the discipline reuse's level: the class's own earned level (a Secondary or Bonus held to the
// Primary's), the Primary's play level under the world level clamp, then held at 60 on a Luclin server (TAKP's Luclin characters stopped there) or at the table's
// end (65).  The hold comes before the lookup, as the table has no rows past 65
uint8 EverQuestMod::GetEQSkillLevelForEQClass(Player* player, uint8 eqClassID)
{
    if (player == nullptr)
        return 0;
    uint32 level = GetEarnedLevelForPlayerEQClass(player, eqClassID);
    if (player->IsWorldLevelClamped() == true)
        level = std::min<uint32>(level, player->GetClassEffectiveLevel(MW_CLASS_SLOT_PRIMARY));
    uint32 heldLevel = IsLuclinServer() == true ? EQ_SKILL_CAP_LUCLIN_MAX_LEVEL : EQ_SKILL_CAP_MAX_LEVEL;
    return uint8(std::min<uint32>(level, heldLevel));
}

// The skill's value (research 38 D3806): the best cap among the character's EQ classes that have the skill at their own level, 0 when none has it.  The class list
// is the disciplines' (a WoW Primary's class map base counts, plan Q4).  Read by the buttons here, and by 38-P's passives and 34-A5's handlers
uint16 EverQuestMod::GetEQSkillValue(Player* player, uint16 eqSkill)
{
    if (player == nullptr || eqSkill == 0)
        return 0;
    uint16 bestCap = 0;
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, true))
        bestCap = std::max(bestCap, GetEQSkillCap(eqSkill, eqClass.EQClassID, GetEQSkillLevelForEQClass(player, eqClass.EQClassID)));
    return bestCap;
}

// The refusals of a pressed combat skill.  Runs at the top of the core's CheckCast, before its cooldown and target checks, so a refusal starts no cooldown.  The text
// goes out on the strict check only, as the core checks an instant spell twice
bool EverQuestMod::HandleCombatSkillOnCheckCast(Player* player, Spell* spell, bool strict, SpellCastResult& res)
{
    if (player == nullptr || spell == nullptr)
        return false;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr || IsEQCombatSkillButton(spellInfo->Id) == false)
        return false;
    uint16 eqSkill = GetEQSkillForSpell(spellInfo->Id);

    // A refusal never goes back as SPELL_FAILED_DONT_REPORT: the client clears the start recovery lockout it began when it sent the cast on every SMSG_CAST_FAILED
    // except DONT_REPORT (MergedWorldClient Spell_C.cpp Spell_C_SpellFailed returns before RemoveStartCooldown for reason 27), so a DONT_REPORT refusal left a 1.5 s
    // dead time on every other combat skill (s23d rig B2).  The strict check sends the chat line and SPELL_FAILED_CUSTOM_ERROR with custom id 0, which has no client
    // text (never add SPELL_FAILED_CUSTOM_ERROR_0 to GlobalStrings.lua), so the chat line is the only message (EQ-GCD-refusal).  The non-strict check sends no chat
    // line, so it keeps the stock reason and its red text rather than refuse in silence
    auto refuse = [&](SpellCastResult reason, char const* text)
    {
        if (strict == true)
        {
            ChatHandler(player->GetSession()).SendSysMessage(text);
            res = SPELL_FAILED_CUSTOM_ERROR;
        }
        else
            res = reason;
        return true;
    };

    // Research 38 D3807: the spell can be known (bought as another class) while no seated class has the skill
    uint16 skillValue = GetEQSkillValue(player, eqSkill);
    if (skillValue == 0)
        return refuse(SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW, "You do not know how to use that skill.");

    if (eqSkill != EQ_SKILL_ID_DISARM)
        return false;

    // Disarm (research 38 D3815, D3816)
    if (ConfigSystemCombatSkillDisarmDebuffSpellID == 0 || sSpellMgr->GetSpellInfo(ConfigSystemCombatSkillDisarmDebuffSpellID) == nullptr)
    {
        if (strict == true)
            LOG_ERROR("module.EverQuest", "EverQuestMod::HandleCombatSkillOnCheckCast: Disarm {} has no debuff spell (systemconfigs CombatSkillDisarmDebuffSpellID {})", spellInfo->Id,
                ConfigSystemCombatSkillDisarmDebuffSpellID);
        return refuse(SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW, "You cannot disarm right now.");
    }
    Unit* target = spell->m_targets.GetUnitTarget();
    // No target, or a dead one (a corpse, whose looted weapon is gone from its main-hand slot): the core refuses with its own reason after this hook.  Before this
    // check a corpse picked by the target key got "Your target has no weapon." (s23d rig finding 3)
    if (target == nullptr || target->IsAlive() == false)
        return false;
    if (target->IsPlayer() == true || target->IsCharmedOwnedByPlayerOrPlayer() == true)
        return refuse(SPELL_FAILED_BAD_TARGETS, "You cannot disarm that target.");
    Creature* creature = target->ToCreature();
    if (creature == nullptr)
        return refuse(SPELL_FAILED_BAD_TARGETS, "You cannot disarm that target.");
    // Only EverQuest creatures, and not their raid bosses and minibosses (TAKP's DisarmImmunity stand-in, plan Q6 and design check M4)
    if (HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false || IsEQBossTierCreature(creature) == true)
        return refuse(SPELL_FAILED_IMMUNE, "Your target cannot be disarmed.");
    SpellInfo const* debuffInfo = sSpellMgr->GetSpellInfo(ConfigSystemCombatSkillDisarmDebuffSpellID);
    if (creature->IsImmunedToSpell(debuffInfo) == true)
        return refuse(SPELL_FAILED_IMMUNE, "Your target cannot be disarmed.");
    // A disarmed creature has no weapon to take, as TAKP's (so the debuff can't be chained)
    LOG_DEBUG("module.EverQuest", "EverQuestMod Disarm check: {} ({}) on {} ({} guid {}): alive {}, main hand {}, debuff {}", player->GetName(), player->GetGUID().GetCounter(),
        creature->GetName(), creature->GetEntry(), creature->GetGUID().GetCounter(), creature->IsAlive() == true ? 1 : 0, creature->GetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0),
        creature->HasAura(ConfigSystemCombatSkillDisarmDebuffSpellID) == true ? 1 : 0);
    if (creature->HasAura(ConfigSystemCombatSkillDisarmDebuffSpellID) == true)
        return refuse(SPELL_FAILED_TARGET_NO_WEAPONS, "Your target has no weapon.");
    // Armed means a weapon in the main-hand virtual item slot (SetVisualEquipment), by its item template's class.  A bow sits in the ranged slot and doesn't count
    uint32 mainHandItemID = creature->GetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0);
    ItemTemplate const* mainHandItem = mainHandItemID != 0 ? sObjectMgr->GetItemTemplate(mainHandItemID) : nullptr;
    if (mainHandItem == nullptr || mainHandItem->Class != ITEM_CLASS_WEAPON)
        return refuse(SPELL_FAILED_TARGET_NO_WEAPONS, "Your target has no weapon.");
    return false;
}

// Which combat skill stuns may land.  Dragon Punch stuns only under Silentfist in TAKP (special_attacks.cpp TryBashKickStun), which nothing detects until 38-D, so it
// never stuns here yet.  Hard Kick (EverQuest Kick, row 38-K) stuns only for a Warrior of 55 or more, as TAKP's.  Here that is a Warrior seat (Primary, Secondary
// or Bonus), or a WoW Primary whose class map base is Warrior, as for the skill value, whose level, read as the skill cap lookup reads it
// (GetEQSkillLevelForEQClass), is at least EQ_KICKSTUN_WARRIOR_MIN_LEVEL, whatever the character's other classes.  As for the caps: under mentorship the seat's own
// level counts, not the played level.  No creature or pet casts Hard Kick, so any other caster gets no stun
bool EverQuestMod::IsEQCombatSkillStunAllowed(Unit* caster, uint16 eqSkill)
{
    switch (eqSkill)
    {
        case EQ_SKILL_ID_DRAGON_PUNCH:
            return false;
        case EQ_SKILL_ID_KICK:
        {
            if (caster == nullptr || caster->IsPlayer() == false)
                return false;
            Player* player = caster->ToPlayer();
            std::vector<EverQuestPlayerEQClass> eqClasses = GetEQClassesForPlayer(player, true);
            bool hasWarrior = std::any_of(eqClasses.begin(), eqClasses.end(), [](EverQuestPlayerEQClass const& eqClass) { return eqClass.EQClassID == EQ_EQCLASS_WARRIOR; });
            return hasWarrior == true && GetEQSkillLevelForEQClass(player, EQ_EQCLASS_WARRIOR) >= EQ_KICKSTUN_WARRIOR_MIN_LEVEL;
        }
        default:
            return true;
    }
}

// A combat skill whose Spell.dbc has no exclude target aura (Hard Kick and Dragon Punch, research 38-T2 and 38-K) can be cast on a target that already holds the
// Forbearance its stun casts, so the stun itself must not land there: a Warrior's Hard Kick would otherwise stun the target again inside Bash's Forbearance.  The
// damage still lands.  Bash keeps its exclude aura (the whole cast is refused) and has no EQSkill, so this never reaches it
bool EverQuestMod::IsEQCombatSkillStunBlockedOnTarget(SpellInfo const* spellInfo, Unit* target)
{
    if (spellInfo == nullptr || target == nullptr)
        return false;
    if (GetEQSkillForSpell(spellInfo->Id) == 0)
        return false;
    if (spellInfo->ExcludeTargetAuraSpell != 0)
        return false;
    uint32 forbearanceSpellID = GetSpellDataForSpellID(spellInfo->Id).SpellIDCastOnTargetWhenStunLands;
    return forbearanceSpellID != 0 && target->HasAura(forbearanceSpellID);
}

bool EverQuestMod::IsEQCombatSkillStunStripped(SpellInfo const* spellInfo, Unit* caster)
{
    if (spellInfo == nullptr)
        return false;
    uint16 eqSkill = GetEQSkillForSpell(spellInfo->Id);
    if (eqSkill == 0)
        return false;
    return IsEQCombatSkillStunAllowed(caster, eqSkill) == false;
}

uint32 EverQuestMod::GetEQCombatSkillStunEffectMaskToStrip(SpellInfo const* spellInfo, Unit* caster, Unit* target)
{
    // Most spells are no combat skill: one lookup, then out
    if (spellInfo == nullptr || GetEQSkillForSpell(spellInfo->Id) == 0)
        return 0;
    if (IsEQCombatSkillStunStripped(spellInfo, caster) == false && IsEQCombatSkillStunBlockedOnTarget(spellInfo, target) == false)
        return 0;
    uint32 stunEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        if (spellInfo->Effects[i].Effect == SPELL_EFFECT_APPLY_AURA && spellInfo->Effects[i].ApplyAuraName == SPELL_AURA_MOD_STUN)
            stunEffectMask |= (1u << i);
    return stunEffectMask;
}

// At spell load (the module's spell data is already loaded): Dragon Punch carries Bash's stun with Bash Forbearance as its exclude target aura, which would refuse
// the whole punch on a target a Bash stunned.  Its stun never lands here (IsEQCombatSkillStunAllowed), so the refusal goes (plan Q3).  Also counts what the O-278
// item focus switch covers
void EverQuestMod::PrepareEQCombatSkillSpellInfoOnLoad(SpellInfo* spellInfo)
{
    if (spellInfo == nullptr)
        return;
    // Only the spells the switch decides (the research 38 spells never take a focus either way)
    if ((spellInfo->DmgClass == SPELL_DAMAGE_CLASS_MELEE || spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED) && GetEQSkillForSpell(spellInfo->Id) == 0)
        ++ItemFocusMeleeAbilityCount;
    if (GetEQSkillForSpell(spellInfo->Id) == EQ_SKILL_ID_DRAGON_PUNCH && IsEQCombatSkillStunAllowed(nullptr, EQ_SKILL_ID_DRAGON_PUNCH) == false)
        spellInfo->ExcludeTargetAuraSpell = 0;
}

// TAKP's NPC offense skill (zone/npc.cpp NPC constructor): 5 x level up to 210 and 250 above 50, or in a Planes of Power zone 6 x level up to 275 and 250 + level above
// 50.  Unlike GetEQNPCMeleeWeaponSkillForLevel (the double attack and dual wield skill, 0 up to level 7) it starts at level 1
uint32 EverQuestMod::GetEQNPCOffenseForDisarm(Unit* creature, uint8 eqLevel)
{
    bool isPlanesOfPowerZone = false;
    if (creature != nullptr && creature->FindMap() != nullptr)
    {
        auto zoneIter = ZoneByMapID.find(creature->FindMap()->GetId());
        isPlanesOfPowerZone = zoneIter != ZoneByMapID.end() && zoneIter->second.ExpansionID == EQ_EXPANSION_ID_PLANES_OF_POWER;
    }
    uint32 level = eqLevel;
    if (isPlanesOfPowerZone == true)
        return level > 50 ? 250 + level : std::min<uint32>(level * 6, 275);
    return level > 50 ? 250 : std::min<uint32>(level * 5, 210);
}

// A Disarm that landed on a creature (its one Dummy effect): TAKP's chance roll, then the debuff.  The target was checked in CheckCast
void EverQuestMod::HandleCombatSkillDisarmOnDummyEffect(WorldObject* caster, uint32 spellID, Creature* target)
{
    if (caster == nullptr || target == nullptr || caster->IsPlayer() == false)
        return;
    if (GetEQSkillForSpell(spellID) != EQ_SKILL_ID_DISARM || IsEQCombatSkillButton(spellID) == false)
        return;
    Player* player = caster->ToPlayer();

    // Every try adds 1 hate, as TAKP's
    target->GetThreatMgr().AddThreat(player, 1.0f, nullptr, true, true); // A raw 1: no threat modifiers or redirects

    if (ConfigSystemCombatSkillDisarmDebuffSpellID == 0)
        return;
    uint16 skillValue = GetEQSkillValue(player, EQ_SKILL_ID_DISARM);
    // For the log (plan B3): the class that gave the value and the level its cap was read at, worked out only when the debug line is written
    uint8 bestEQClassID = 0;
    uint8 bestLookupLevel = 0;
    bool isDebugLogged = sLog->ShouldLog("module.EverQuest", LOG_LEVEL_DEBUG);
    for (EverQuestPlayerEQClass const& eqClass : (isDebugLogged == true ? GetEQClassesForPlayer(player, true) : std::vector<EverQuestPlayerEQClass>()))
    {
        uint8 lookupLevel = GetEQSkillLevelForEQClass(player, eqClass.EQClassID);
        if (skillValue != 0 && GetEQSkillCap(EQ_SKILL_ID_DISARM, eqClass.EQClassID, lookupLevel) == skillValue && bestEQClassID == 0)
        {
            bestEQClassID = eqClass.EQClassID;
            bestLookupLevel = lookupLevel;
        }
    }
    uint8 targetEQLevel = GetLevelForEQRules(target);
    uint32 targetOffense = std::max<uint32>(GetEQNPCOffenseForDisarm(target, targetEQLevel), EQ_DISARM_MIN_TARGET_OFFENSE);
    float chancePercent = 100.0f * float(skillValue) / float(targetOffense * EQ_DISARM_TARGET_OFFENSE_MULTIPLIER);
    chancePercent = std::max(chancePercent, float(ConfigSystemCombatSkillDisarmMinChancePercent));
    chancePercent = std::min(chancePercent, float(ConfigSystemCombatSkillDisarmMaxChancePercent));
    bool isDisarmed = roll_chance_f(chancePercent);
    LOG_DEBUG("module.EverQuest", "EverQuestMod Disarm: {} ({}) on {} ({}, EQ level {}): skill {} (EQ class {} at lookup level {}), offense {}, chance {:.1f}%: {}",
        player->GetName(), player->GetGUID().GetCounter(), target->GetName(), target->GetEntry(), uint32(targetEQLevel), uint32(skillValue), uint32(bestEQClassID),
        uint32(bestLookupLevel), targetOffense, chancePercent, isDisarmed == true ? "disarmed" : "failed");
    if (isDisarmed == false)
    {
        ChatHandler(player->GetSession()).SendSysMessage("Your attempt to disarm failed.");
        return;
    }
    player->CastSpell(target, ConfigSystemCombatSkillDisarmDebuffSpellID, true);
}

// A disarmed EQ creature fights on hand to hand (TAKP): each of its main-hand swings, its flurry and rampage rounds included, is cut by the configured percent.  Keyed
// on the debuff, so the WoW Warrior's Disarm keeps the core's behavior
void EverQuestMod::ApplyCombatSkillDisarmMeleeDamageCut(Unit* attacker, WeaponAttackType attackType, uint32& damage)
{
    if (attacker == nullptr || damage == 0 || attackType != BASE_ATTACK)
        return;
    if (attacker->IsCreature() == false || attacker->HasUnitFlag(UNIT_FLAG_DISARMED) == false)
        return;
    if (ConfigSystemCombatSkillDisarmDebuffSpellID == 0 || attacker->HasAura(ConfigSystemCombatSkillDisarmDebuffSpellID) == false)
        return;
    uint32 cutDamage = uint32((uint64(damage) * uint64(ConfigSystemCombatSkillDisarmCreatureDamagePercent)) / 100);
    LOG_DEBUG("module.EverQuest", "EverQuestMod Disarm: {} ({}) disarmed swing {} -> {}", attacker->GetName(), attacker->GetEntry(), damage, cutDamage);
    damage = cutDamage;
}

// A combat skill's direct damage, before armor and crits (ModifySpellDamageTaken): the optional Flying Kick floor, then the "Monk attack landed" call
void EverQuestMod::ApplyCombatSkillSpellDamageRules(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo)
{
    if (attacker == nullptr || target == nullptr || spellInfo == nullptr || attacker->IsPlayer() == false)
        return;
    uint16 eqSkill = GetEQSkillForSpell(spellInfo->Id);
    if (IsEQMonkAttackSkill(eqSkill) == false)
        return;

    // TAKP's Flying Kick floor, level * 4/5 in EQ base units, scaled onto the spell's own damage line by its EQ base (off unless systemconfigs turns it on)
    if (eqSkill == EQ_SKILL_ID_FLYING_KICK && ConfigSystemCombatSkillFlyingKickLevelFloorEnabled == true && damage > 0)
    {
        int32 line = 0;
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spellInfo->Effects[i].Effect == SPELL_EFFECT_SCHOOL_DAMAGE)
            {
                line = spellInfo->Effects[i].CalcValue(attacker);
                break;
            }
        }
        int64 floorLevelUnits = (int64(attacker->GetLevel()) * EQ_FLYINGKICK_FLOOR_LEVEL_NUMERATOR) / EQ_FLYINGKICK_FLOOR_LEVEL_DENOMINATOR;
        int32 floorDamage = int32((int64(line) * floorLevelUnits) / EQ_FLYINGKICK_FLOOR_EQ_BASE_DAMAGE);
        // The hit already carries the target's damage taken modifiers (Spell::EffectSchoolDMG), and TAKP floors before them, so the floor takes them too
        if (floorDamage > 0)
            floorDamage = int32(target->SpellDamageBonusTaken(attacker, spellInfo, uint32(floorDamage), SPELL_DIRECT_DAMAGE));
        if (damage < floorDamage)
            damage = floorDamage;
    }

    // EverQuest AA Dragon Punch (34-A5 group C, SPA 288): the skill's damage +value%
    if (eqSkill == EQ_SKILL_ID_DRAGON_PUNCH && damage > 0)
    {
        int32 dragonPunchPercent = EverQuestAA->GetDragonPunchDamagePercent(attacker->ToPlayer());
        if (dragonPunchPercent > 0)
            damage += int32((int64(damage) * dragonPunchPercent) / 100);
    }

    if (damage > 0)
        OnEQMonkAttackLanded(attacker->ToPlayer(), target, eqSkill);
}

// A Monk attack landed (TAKP's damage > 0).  Empty in 38-B: 38-D (the next-skill disciplines) and 34-A5 (Dragon Punch's AA, Technique of Master Wu) act here
void EverQuestMod::OnEQMonkAttackLanded(Player* player, Unit* target, uint16 eqSkill)
{
    // 34-A5 group C: Dragon Punch's AA knocks a non-boss target back
    if (eqSkill == EQ_SKILL_ID_DRAGON_PUNCH)
        EverQuestAA->OnDragonPunchLanded(player, target);
}

// TAKP never focuses a special attack or Disarm (only spells read a focus, zone/effects.cpp).  The research 38 spells never take one.  Bash, Slam, Piercing Backstab
// and every other EQ melee or ranged ability follow them while EverQuest.CombatSkills.ItemFocusExcludesMeleeAbilities is on (the default: Nathan's O-278)
bool EverQuestMod::IsSpellExcludedFromItemFocus(SpellInfo const* spellInfo, EverQuestSpell const& spellData)
{
    if (spellInfo == nullptr)
        return false;
    if (spellData.EQSkill != 0)
        return true;
    if (ConfigSystemCombatSkillDisarmDebuffSpellID != 0 && spellInfo->Id == ConfigSystemCombatSkillDisarmDebuffSpellID)
        return true;
    if (ConfigCombatSkillsItemFocusExcludesMeleeAbilities == true
        && (spellInfo->DmgClass == SPELL_DAMAGE_CLASS_MELEE || spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED))
        return true;
    return false;
}
