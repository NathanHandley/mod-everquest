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
// (38-T): nothing here adds to a hit except the next-skill disciplines (38-D) and the optional Flying Kick floor.  Every balance number comes from systemconfigs,
// the cap table or a discipline's spell

#include "Chat.h"
#include "Creature.h"
#include "DBCStores.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MWAbilityLink.h"
#include "MWClasses.h"
#include "MWLevelGap.h"
#include "MWMetaMelee.h"
#include "MWStunAvoidance.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ObjectAccessor.h"
#include "Random.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "ThreatManager.h"
#include "Unit.h"
#include "WorldPacket.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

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
    // Research 38-P: the passives the conversion has (Block Body, Double Attack, Riposte, Safe Fall: 4 with the converter's combat skills on)
    LOG_INFO("module.EverQuest", ">> Loaded {} EverQuest combat skill passives", uint32(CombatSkillPassiveSpellIDsByEQSkill.size()));
}

// T1294: a riposte with no effect spell would show nothing but its parry.  Runs at startup: the spell store isn't loaded yet when LoadSkillCapData does
void EverQuestMod::ValidateRiposteEffectSpell()
{
    if (GetEQCombatSkillPassiveSpellID(EQ_SKILL_ID_RIPOSTE) != 0 && (ConfigSystemCombatSkillRiposteEffectSpellID == 0 || sSpellMgr->GetSpellInfo(ConfigSystemCombatSkillRiposteEffectSpellID) == nullptr))
    {
        LOG_ERROR("module.EverQuest", "The Riposte passive has no effect spell (systemconfigs CombatSkillRiposteEffectSpellID {}), so ripostes show and sound like nothing; run a convert that has it",
            ConfigSystemCombatSkillRiposteEffectSpellID);
        ConfigSystemCombatSkillRiposteEffectSpellID = 0;
    }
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
    uint8 level = 0;
    uint8 eqClassID = 0;
    return GetEQSkillValueAndLevel(player, eqSkill, level, eqClassID);
}

// The same value, with the EverQuest class whose cap won and the level its cap was read at (its held level, GetEQSkillLevelForEQClass: at most 65, 60 on a
// Luclin server, never the real 70): Double Attack's level term (research 38-P, D3824).  Two classes at the same cap: the higher level.  0, 0 with no value
uint16 EverQuestMod::GetEQSkillValueAndLevel(Player* player, uint16 eqSkill, uint8& level, uint8& eqClassID)
{
    level = 0;
    eqClassID = 0;
    if (player == nullptr || eqSkill == 0)
        return 0;
    uint16 bestCap = 0;
    for (EverQuestPlayerEQClass const& eqClass : GetEQClassesForPlayer(player, true))
    {
        uint8 lookupLevel = GetEQSkillLevelForEQClass(player, eqClass.EQClassID);
        uint16 cap = GetEQSkillCap(eqSkill, eqClass.EQClassID, lookupLevel);
        if (cap == 0)
            continue;
        if (cap > bestCap || (cap == bestCap && lookupLevel > level))
        {
            bestCap = cap;
            level = lookupLevel;
            eqClassID = eqClass.EQClassID;
        }
    }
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
    // line, so it keeps the stock reason and its red text rather than refuse in silence.  CoH-Q3: a dry check (29-L C6) answers as the strict check, with logText in
    // the log in place of the chat line
    bool const isDryCheck = spell->IsMWDryCheck();
    auto refuse = [&](SpellCastResult reason, char const* text, char const* logText)
    {
        if (strict == true)
        {
            if (isDryCheck == true)
                LogQuietSpellCheck(player, spellInfo->Id, logText);
            else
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
        return refuse(SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW, "You do not know how to use that skill.", "no seated class has the skill");

    if (eqSkill != EQ_SKILL_ID_DISARM)
        return false;

    // Disarm (research 38 D3815, D3816)
    if (ConfigSystemCombatSkillDisarmDebuffSpellID == 0 || sSpellMgr->GetSpellInfo(ConfigSystemCombatSkillDisarmDebuffSpellID) == nullptr)
    {
        if (strict == true && isDryCheck == false)
            LOG_ERROR("module.EverQuest", "EverQuestMod::HandleCombatSkillOnCheckCast: Disarm {} has no debuff spell (systemconfigs CombatSkillDisarmDebuffSpellID {})", spellInfo->Id,
                ConfigSystemCombatSkillDisarmDebuffSpellID);
        return refuse(SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW, "You cannot disarm right now.", "Disarm has no debuff spell set (systemconfigs CombatSkillDisarmDebuffSpellID)");
    }
    Unit* target = spell->m_targets.GetUnitTarget();
    // No target, or a dead one (a corpse, whose looted weapon is gone from its main-hand slot): the core refuses with its own reason after this hook.  Before this
    // check a corpse picked by the target key got "Your target has no weapon." (s23d rig finding 3)
    if (target == nullptr || target->IsAlive() == false)
        return false;
    if (target->IsPlayer() == true || target->IsCharmedOwnedByPlayerOrPlayer() == true)
        return refuse(SPELL_FAILED_BAD_TARGETS, "You cannot disarm that target.", "Disarm takes a creature no player controls");
    Creature* creature = target->ToCreature();
    if (creature == nullptr)
        return refuse(SPELL_FAILED_BAD_TARGETS, "You cannot disarm that target.", "Disarm takes a creature no player controls");
    // Only EverQuest creatures, and not their raid bosses and minibosses (TAKP's DisarmImmunity stand-in, plan Q6 and design check M4)
    if (HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false || IsEQBossTierCreature(creature) == true)
        return refuse(SPELL_FAILED_IMMUNE, "Your target cannot be disarmed.", "the target is no EverQuest creature, or a raid boss or miniboss");
    SpellInfo const* debuffInfo = sSpellMgr->GetSpellInfo(ConfigSystemCombatSkillDisarmDebuffSpellID);
    if (creature->IsImmunedToSpell(debuffInfo) == true)
        return refuse(SPELL_FAILED_IMMUNE, "Your target cannot be disarmed.", "the target is immune to the Disarm debuff");
    // A disarmed creature has no weapon to take, as TAKP's (so the debuff can't be chained)
    LOG_DEBUG("module.EverQuest", "EverQuestMod Disarm check: {} ({}) on {} ({} guid {}): alive {}, main hand {}, debuff {}", player->GetName(), player->GetGUID().GetCounter(),
        creature->GetName(), creature->GetEntry(), creature->GetGUID().GetCounter(), creature->IsAlive() == true ? 1 : 0, creature->GetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0),
        creature->HasAura(ConfigSystemCombatSkillDisarmDebuffSpellID) == true ? 1 : 0);
    if (creature->HasAura(ConfigSystemCombatSkillDisarmDebuffSpellID) == true)
        return refuse(SPELL_FAILED_TARGET_NO_WEAPONS, "Your target has no weapon.", "the target is disarmed already");
    // Armed means a weapon in the main-hand virtual item slot (SetVisualEquipment), by its item template's class.  A bow sits in the ranged slot and doesn't count
    uint32 mainHandItemID = creature->GetUInt32Value(UNIT_VIRTUAL_ITEM_SLOT_ID + 0);
    ItemTemplate const* mainHandItem = mainHandItemID != 0 ? sObjectMgr->GetItemTemplate(mainHandItemID) : nullptr;
    if (mainHandItem == nullptr || mainHandItem->Class != ITEM_CLASS_WEAPON)
        return refuse(SPELL_FAILED_TARGET_NO_WEAPONS, "Your target has no weapon.", "the target has no weapon in the main hand");
    return false;
}

// T1392: the core gives a category's cooldown only to spells of the same spell family (Player::AddSpellAndCategoryCooldowns), so after a Warrior's Taunt the server still took
// EverQuest's (no family), and the other way round; so it was between the taunts of two WoW classes.  Only real taunts share here: Fade and Feint are in the category too.
// Runs after the core has set the cast's own cooldown, which is the category's (none of these spells has a time of its own) with the talents and Meta already in it
static bool IsTauntSpell(SpellInfo const* spellInfo)
{
    return spellInfo != nullptr && spellInfo->HasEffect(SPELL_EFFECT_ATTACK_ME) == true && spellInfo->HasAura(SPELL_AURA_MOD_TAUNT) == true;
}

void EverQuestMod::ShareTauntCooldownOnSpellCast(Player* player, SpellInfo const* spellInfo)
{
    if (player == nullptr || IsTauntSpell(spellInfo) == false || spellInfo->GetCategory() == 0 || spellInfo->CategoryRecoveryTime == 0 || spellInfo->RecoveryTime != 0)
        return;
    auto buttonIter = CombatSkillButtonSpellIDsByEQSkill.find(EQ_SKILL_ID_TAUNT);
    SpellInfo const* tauntInfo = buttonIter != CombatSkillButtonSpellIDsByEQSkill.end() ? sSpellMgr->GetSpellInfo(buttonIter->second) : nullptr;
    if (tauntInfo == nullptr || tauntInfo->GetCategory() != spellInfo->GetCategory())
        return;
    // 0: the GM cooldown cheat is on, or the cast started no cooldown
    uint32 const cooldownInMS = player->GetSpellCooldownDelay(spellInfo->Id);
    if (cooldownInMS == 0)
        return;

    PacketCooldowns sharedCooldowns;
    auto categoryIter = sSpellsByCategoryStore.find(spellInfo->GetCategory());
    if (categoryIter != sSpellsByCategoryStore.end())
    {
        for (auto const& [isItemSpell, spellID] : categoryIter->second)
        {
            // A spell of the cast's own family is on the cooldown already
            if (isItemSpell == true || spellID == spellInfo->Id || player->HasSpell(spellID) == false || player->GetSpellCooldownDelay(spellID) >= cooldownInMS)
                continue;
            if (IsTauntSpell(sSpellMgr->GetSpellInfo(spellID)) == false)
                continue;
            player->_AddSpellCooldown(spellID, uint16(spellInfo->GetCategory()), 0, cooldownInMS);
            sharedCooldowns[spellID] = cooldownInMS;
        }
    }
    if (sharedCooldowns.empty() == true)
        return;

    // The client locks the category by itself only when it starts the full cooldown from its own data.  A stated time (Meta, an Ability Link's partner) locks none
    WorldPacket cooldownPacket;
    player->BuildCooldownPacket(cooldownPacket, SPELL_COOLDOWN_FLAG_NONE, sharedCooldowns);
    player->SendDirectMessage(&cooldownPacket);
}

// Which combat skill stuns may land.  Dragon Punch stuns only under Silentfist, as in TAKP (special_attacks.cpp TryBashKickStun): the punch that spends the
// discipline still has it on, as a hit's auras come before its damage.  No caster (at spell load) is no Silentfist.  Hard Kick (EverQuest Kick, row 38-K) stuns only
// for a Warrior of 55 or more, as TAKP's.  Here that is a Warrior seat (Primary, Secondary or Bonus), or a WoW Primary whose class map base is Warrior, as for the
// skill value, whose level, read as the skill cap lookup reads it (GetEQSkillLevelForEQClass), is at least EQ_KICKSTUN_WARRIOR_MIN_LEVEL, whatever the character's
// other classes.  As for the caps: under mentorship the seat's own level counts, not the played level.  No creature or pet casts Hard Kick, so any other caster gets
// no stun
bool EverQuestMod::IsEQCombatSkillStunAllowed(Unit* caster, uint16 eqSkill)
{
    switch (eqSkill)
    {
        case EQ_SKILL_ID_DRAGON_PUNCH:
            return caster != nullptr && caster->IsPlayer() == true && GetActiveDisciplineSkill(caster->ToPlayer(), EQ_SKILL_ID_DRAGON_PUNCH) != nullptr;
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
// the whole punch on a target a Bash stunned.  Its stun lands only under Silentfist, and never on a target holding Forbearance (IsEQCombatSkillStunBlockedOnTarget),
// so the refusal goes (plan Q3).  Also counts what the O-278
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

// A combat skill's direct damage, before armor and crits (ModifySpellDamageTaken): a next-skill discipline's percent (38-D), the optional Flying Kick floor, Dragon
// Punch's AA, then the "Monk attack landed" call.  Only an attack that landed gets here, so a missed, dodged, parried or blocked one keeps the discipline
void EverQuestMod::ApplyCombatSkillSpellDamageRules(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo)
{
    if (attacker == nullptr || target == nullptr || spellInfo == nullptr || attacker->IsPlayer() == false)
        return;
    uint16 eqSkill = GetEQSkillForSpell(spellInfo->Id);
    if (IsEQMonkAttackSkill(eqSkill) == false)
        return;

    // Thunderkick, Ashenhand and Silentfist (research 38 D3830-D3832): the percent goes on before the floor, as TAKP's does (zone/attack.cpp CalcMeleeDamage)
    EverQuestDisciplineSkill const* disciplineSkill = damage > 0 ? GetActiveDisciplineSkill(attacker->ToPlayer(), eqSkill) : nullptr;
    if (disciplineSkill != nullptr)
    {
        int32 baseDamage = damage;
        damage = int32(std::min<int64>(int64(damage) + (int64(damage) * disciplineSkill->Percent) / 100, std::numeric_limits<int32>::max()));
        LOG_DEBUG("module.EverQuest", "EQDiscipline Spent player {} target {} discipline {} skill {} percent {} damage {} -> {}", attacker->GetGUID().GetCounter(),
            target->GetGUID().GetCounter(), disciplineSkill->SpellID, eqSkill, disciplineSkill->Percent, baseDamage, damage);
    }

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

    // The attack has its bonus, so the discipline goes.  Before the call below, so an attack repeated from there never gets it again
    if (disciplineSkill != nullptr)
        attacker->RemoveAurasDueToSpell(disciplineSkill->SpellID);

    if (damage > 0)
        OnEQMonkAttackLanded(attacker->ToPlayer(), target, eqSkill);
}

// A Monk attack landed (TAKP's damage > 0): 34-A5's Dragon Punch AA, and Technique of Master Wu's place.  A next-skill discipline is spent by now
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

// ---- Research 38-P: the passives Block Body, Riposte, Double Attack and Safe Fall (spec sections 2.4-2.7; PLAN-38P).  Block Body, Riposte and Double
// Attack run in the core's UnitScript::OnAfterRollMeleeOutcome (CORE-QUEUE 8n), after the core rolled a white swing, and melee spells in
// OnAfterSpellHitResult.  Safe Fall's aura 144 amount is set at the fall (OnPlayerCanTakeFallDamage).  Skill-ups: none (D3800)

// TAKP's Block Body chance, (value + 100) / 25 % (an integer, zone/attack.cpp), then the systemconfigs scale.  Never above 100
static uint32 GetEQBlockBodyChancePercent(uint16 value, uint32 scalePercent)
{
    uint32 chance = (uint32(value) + EQ_BLOCKBODY_CHANCE_VALUE_ADD) / EQ_BLOCKBODY_CHANCE_DIVISOR;
    return std::min<uint32>(uint32((uint64(chance) * scalePercent) / 100), 100);
}

// TAKP's Riposte chance, (value + 100) / 55 % (an integer, zone/attack.cpp), then the systemconfigs scale.  No RiposteChance term: SPA 173 is a parry
// rating carrier here (PLAN-38P section 3, deviation 3).  Never above 100
static uint32 GetEQRiposteChancePercent(uint16 value, uint32 scalePercent)
{
    uint32 chance = (uint32(value) + EQ_RIPOSTE_CHANCE_VALUE_ADD) / EQ_RIPOSTE_CHANCE_DIVISOR;
    return std::min<uint32>(uint32((uint64(chance) * scalePercent) / 100), 100);
}

// TAKP's Double Attack value (zone/attack.cpp GetDoubleAttackChance, D3824): the skill, plus the level only when the skill is above 0, plus SPA 225 x 5,
// times (100 + SPA 177) / 100, then the systemconfigs scale (O-272: half EverQuest's chance).  Whether the scale also takes the AA bonus is
// EQ_DOUBLEATTACK_SCALE_INCLUDES_AA (PLAN-38P Q4; Nathan 2026-12-21: no, the AA bonus stays whole: the scaled skill part plus everything the AA add to
// TAKP's value).  A swing doubles when it is above urand(0, 499)
static uint32 GetEQDoubleAttackRollValue(uint16 value, uint8 level, int32 giveDoubleAttack, int32 doubleAttackChancePercent, uint32 scalePercent,
    int64& basePart, int64& aaBonusPart)
{
    int64 skillPart = int64(value) + (value > 0 ? int64(level) : 0);
    int64 aaPart = int64(std::max<int32>(giveDoubleAttack, 0)) * EQ_DOUBLEATTACK_AA_GIVE_MULTIPLIER;
    int64 chanceMultiplier = 100 + int64(std::max<int32>(doubleAttackChancePercent, 0));
    int64 wholeValue = ((skillPart + aaPart) * chanceMultiplier) / 100;   // TAKP's value
    basePart = skillPart;
    aaBonusPart = wholeValue - skillPart;                                  // SPA 225 x 5 and SPA 177's percent, the AA's whole bonus
    int64 rollValue = 0;
    if (EQ_DOUBLEATTACK_SCALE_INCLUDES_AA == true)
        rollValue = (wholeValue * int64(scalePercent)) / 100;
    else
        rollValue = (skillPart * int64(scalePercent)) / 100 + (wholeValue - skillPart);   // WAR 60 + Ferocity 3: 152 + 27 = 179
    return uint32(std::clamp<int64>(rollValue, 0, int64(std::numeric_limits<uint32>::max())));
}

// An enraged EverQuest creature cannot be riposted (TAKP zone/attack.cpp: an enraged attacker's swing skips the riposte roll).  The creature's own
// enraged state, wherever it faces (IsCreatureEnragedForRiposte asks the other way round: the creature as the one that ripostes)
static bool IsEQCreatureEnraged(Unit* unit)
{
    if (unit == nullptr || unit->IsCreature() == false)
        return false;
    EverQuestCreatureCombatAbilityState const* state = unit->CustomData.Get<EverQuestCreatureCombatAbilityState>(EQ_CREATURE_CUSTOMDATA_COMBATABILITY);
    return state != nullptr && state->IsEnraged == true;
}

uint32 EverQuestMod::GetEQCombatSkillPassiveSpellID(uint16 eqSkill)
{
    auto passiveIter = CombatSkillPassiveSpellIDsByEQSkill.find(eqSkill);
    return passiveIter != CombatSkillPassiveSpellIDsByEQSkill.end() ? passiveIter->second : 0;
}

// A holder (D3807): the passive's spell is on (its aura: a game identity form takes it off with the buffs) and a seated class has the skill
bool EverQuestMod::HasEQPassive(Player* player, uint16 eqSkill)
{
    if (player == nullptr)
        return false;
    uint32 spellID = GetEQCombatSkillPassiveSpellID(eqSkill);
    if (spellID == 0 || player->HasAura(spellID) == false)
        return false;
    return GetEQSkillValue(player, eqSkill) > 0;
}

EverQuestPlayerCombatSkillState* EverQuestMod::GetCombatSkillStateForPlayer(Player* player)
{
    return player->CustomData.GetDefault<EverQuestPlayerCombatSkillState>(EQ_PLAYER_CUSTOMDATA_COMBATSKILL);
}

// Is this unit swinging one of the module's queued swings (a counter swing, a second counter swing, a doubled off-hand swing)?  Asked on every
// swing, so it never creates the state
bool EverQuestMod::IsInEQModuleSwing(Unit* unit)
{
    if (unit == nullptr || unit->IsPlayer() == false)
        return false;
    EverQuestPlayerCombatSkillState const* state = unit->CustomData.Get<EverQuestPlayerCombatSkillState>(EQ_PLAYER_CUSTOMDATA_COMBATSKILL);
    return state != nullptr && state->InModuleSwing == true;
}

// Research 38 D3833 and D3834: the riposte disciplines (Furious, Whirlwind, Counterattack) and Kinesthetics force these rolls to 100% (the off hand
// regardless of the 150 rule), with or without the Riposte or Double Attack spell.  Never in another game's form (GetActiveDisciplineSkill)
bool EverQuestMod::IsEQRiposteForced(Player* player)
{
    return GetActiveDisciplineSkill(player, EQ_SKILL_ID_RIPOSTE) != nullptr;
}

bool EverQuestMod::IsEQDoubleAttackForced(Player* player)
{
    return GetActiveDisciplineSkill(player, EQ_SKILL_ID_DOUBLE_ATTACK) != nullptr;
}

// Block Body and Riposte are refused as the core refuses a dodge, parry or block (Unit::RollMeleeOutcomeAgainst, "cant dodge/parry/block while casting
// or stunned"; PLAN-38P Q5): a dead holder, a controlled one, or one casting a non-melee spell unless the core keeps it in combat (8g: a singing Bard).
// T1332: one stunned only by EverQuest stuns still avoids, as in TAKP (Mob::AvoidDamage asks nothing about a stun); the counter swing stays refused
bool EverQuestMod::IsEQCombatSkillAvoidanceAllowed(Player* holder)
{
    if (holder == nullptr || holder->IsAlive() == false)
        return false;
    if (holder->IsNonMeleeSpellCast(false, false, true) == true && holder->IsKeepingCombatWhileCasting() == false)
        return false;
    if (holder->HasUnitState(UNIT_STATE_CONTROLLED) == true && MWStunAvoidance::KeepsAvoidance(holder) == false)
        return false;
    return true;
}

// Block Body (EQ skill 11, D3820, D3822a): from any side, first.  One debug line per roll, fired or not; no line when nothing is rolled (no holder, or
// refused).  isSpell: a melee spell (detail its id, rolled its SpellMissInfo), else a white swing (detail its WeaponAttackType, rolled its MeleeHitOutcome).
// The line ends with the result, its outcome (or SpellMissInfo) and the MWMeleeOutcomeFlags it sets
bool EverQuestMod::RollEQBlockBody(Player* holder, Unit* attacker, bool isSpell, uint32 detail, uint32 rolled)
{
    if (holder == nullptr || attacker == nullptr)
        return false;
    uint32 spellID = GetEQCombatSkillPassiveSpellID(EQ_SKILL_ID_BLOCK);
    if (spellID == 0 || holder->HasAura(spellID) == false)
        return false;
    uint8 level = 0;
    uint8 eqClassID = 0;
    uint16 value = GetEQSkillValueAndLevel(holder, EQ_SKILL_ID_BLOCK, level, eqClassID);
    if (value == 0)
        return false;
    if (IsEQCombatSkillAvoidanceAllowed(holder) == false)
        return false;
    uint32 chance = GetEQBlockBodyChancePercent(value, ConfigSystemCombatSkillBlockBodyChanceScalePercent);
    uint32 roll = urand(1, 100);
    bool isBlocked = roll <= chance;
    LOG_DEBUG("module.EverQuest", "EQCombatSkill BlockBody holder {} other {} {} {} rolled {} front {} value {} class {} level {} chance {} roll {} -> {} {} flags {}",
        holder->GetGUID().GetCounter(), attacker->GetGUID().GetCounter(), isSpell == true ? "spell" : "att", detail, rolled, holder->HasInArc(M_PI, attacker) == true ? 1 : 0,
        value, uint32(eqClassID), uint32(level), chance, roll, isBlocked == true ? "block" : "none",
        isBlocked == true ? (isSpell == true ? uint32(SPELL_MISS_BLOCK) : uint32(MELEE_HIT_BLOCK)) : rolled,
        (isBlocked == true && isSpell == false) ? uint32(MW_MELEE_OUTCOME_FULL_BLOCK) : uint32(0));
    return isBlocked;
}

// Riposte (EQ skill 37, D3822, D3822a): from the front only, after Block Body.  Not rolled at all (no line) for an attacker swinging one of the
// module's own swings (Lane Core's M1: TAKP never ripostes a riposte), an enraged creature or a player under a forced riposte (TAKP zone/attack.cpp)
bool EverQuestMod::RollEQRiposte(Player* holder, Unit* attacker, bool isSpell, uint32 detail, uint32 rolled)
{
    if (holder == nullptr || attacker == nullptr)
        return false;
    bool isForced = IsEQRiposteForced(holder);
    uint32 spellID = GetEQCombatSkillPassiveSpellID(EQ_SKILL_ID_RIPOSTE);
    bool hasSpell = spellID != 0 && holder->HasAura(spellID) == true;
    if (hasSpell == false && isForced == false)
        return false;
    if (IsInEQModuleSwing(attacker) == true)
        return false;
    if (IsEQCreatureEnraged(attacker) == true)
        return false;
    if (attacker->IsPlayer() == true && IsEQRiposteForced(attacker->ToPlayer()) == true)
        return false;
    // T1310: the core's one answer for where a cast comes from (the attacker's place, or a link partner's apparition's); detail is the spell of a spell
    if (MWAbilityLink::IsAttackerInFront(holder, attacker, isSpell == true ? detail : 0) == false)
        return false;
    uint8 level = 0;
    uint8 eqClassID = 0;
    uint16 value = hasSpell == true ? GetEQSkillValueAndLevel(holder, EQ_SKILL_ID_RIPOSTE, level, eqClassID) : 0;
    if (value == 0 && isForced == false)
        return false;
    if (IsEQCombatSkillAvoidanceAllowed(holder) == false)
        return false;
    uint32 chance = isForced == true ? 100 : GetEQRiposteChancePercent(value, ConfigSystemCombatSkillRiposteChanceScalePercent);
    uint32 roll = urand(1, 100);
    bool isRiposte = roll <= chance;
    LOG_DEBUG("module.EverQuest", "EQCombatSkill Riposte holder {} other {} {} {} rolled {} front 1 value {} class {} level {} forced {} chance {} roll {} -> {} {} flags {}",
        holder->GetGUID().GetCounter(), attacker->GetGUID().GetCounter(), isSpell == true ? "spell" : "att", detail, rolled, value, uint32(eqClassID), uint32(level),
        isForced == true ? 1 : 0, chance, roll, isRiposte == true ? "riposte" : "none",
        isRiposte == true ? (isSpell == true ? uint32(SPELL_MISS_PARRY) : uint32(MELEE_HIT_PARRY)) : rolled,
        (isRiposte == true && isSpell == false) ? uint32(MW_MELEE_OUTCOME_NO_PARRY_HASTE) : uint32(0));
    return isRiposte;
}

// A riposte: the counter swing queued to the holder's own update (never inside the attacker's swing).  No chat line (Nathan, T1294): the effect spell cast
// with the counter swing shows it (UpdateCombatSkillsForPlayer)
void EverQuestMod::QueueEQRiposteCounterSwing(Player* holder, Unit* attacker)
{
    if (holder == nullptr || attacker == nullptr)
        return;
    // T1332: a stunned holder ripostes without the counter swing (TAKP DoRiposte), also when the stun is over by his next update
    if (holder->HasUnitState(UNIT_STATE_STUNNED) == true)
    {
        LOG_DEBUG("module.EverQuest", "EQCombatSkill Riposte counter holder {} other {}: refused stunned", holder->GetGUID().GetCounter(), attacker->GetGUID().GetCounter());
        return;
    }
    EverQuestPlayerCombatSkillState* state = GetCombatSkillStateForPlayer(holder);
    if (state->PendingRiposteTargets.size() >= EQ_RIPOSTE_PENDING_TARGETS_MAX)
    {
        LOG_DEBUG("module.EverQuest", "EQCombatSkill Riposte counter holder {} other {}: refused queue full", holder->GetGUID().GetCounter(), attacker->GetGUID().GetCounter());
        return;
    }
    state->PendingRiposteTargets.push_back(attacker->GetGUID());
}

// The swing the core rolled (PLAN-38P B).  Victim side: Block Body, then Riposte; attacker side: Double Attack.  Accepted limits: a script-calculated swing
// (mod-rowow, OnCalculateMeleeDamage true) never reaches this (8n's N5), so an RO body's white swings get no passive; a Death Knight's Dancing Rune Weapon
// mirror swing does reach it through the Death Knight's own CalculateMeleeDamage (spell_dk.cpp, Lane Core's N1), so a Double Attack seat can roll one
// real extra swing off a mirror, and a holder hit by the mirror can block or riposte it (rare, and the mirror is a real hit on the victim)
void EverQuestMod::HandleCombatSkillsOnMeleeOutcome(Unit* attacker, Unit* victim, WeaponAttackType attType, MeleeHitOutcome& outcome, uint8& mwOutcomeFlags)
{
    if (attacker == nullptr || victim == nullptr || attacker == victim)
        return;
    if (attType != BASE_ATTACK && attType != OFF_ATTACK)
        return;
    if (attacker->IsPlayer() == false && victim->IsPlayer() == false)
        return;

    // No avoiding a careful strike (T1314, Meta 68), nor a creature many levels above the holder (T1328)
    if (victim->IsPlayer() == true && MWMetaMelee::IsCarefulHit(attacker, nullptr, attType) == false
        && MWLevelGap::GetRule(attacker, victim) != MWLevelGap::Rule::AlwaysLands)
    {
        Player* holder = victim->ToPlayer();
        // Either replaces any rolled outcome (D3822a); the core never offers an evade
        if (RollEQBlockBody(holder, attacker, false, uint32(attType), uint32(outcome)) == true)
        {
            outcome = MELEE_HIT_BLOCK;
            mwOutcomeFlags |= MW_MELEE_OUTCOME_FULL_BLOCK;
        }
        else if (RollEQRiposte(holder, attacker, false, uint32(attType), uint32(outcome)) == true)
        {
            outcome = MELEE_HIT_PARRY;
            mwOutcomeFlags |= MW_MELEE_OUTCOME_NO_PARRY_HASTE;
            QueueEQRiposteCounterSwing(holder, attacker);
        }
    }

    if (attacker->IsPlayer() == true)
        HandleEQDoubleAttackOnSwing(attacker->ToPlayer(), victim, attType, outcome);
}

// Melee spells, any caster (PLAN-38P D; D3821, LQ12, N11): a melee spell that landed (SPELL_MISS_NONE) on a holder can be blocked (Block Body) or, from the
// front, riposted with a counter swing.  A spell that already missed, was dodged, parried, blocked, resisted or immuned stays so (deviation 6), and a helpful
// melee class spell (Intervene) is no attack
SpellMissInfo EverQuestMod::HandleCombatSkillsOnSpellHitResult(Spell* spell, Unit* target, SpellMissInfo missCondition)
{
    if (spell == nullptr || target == nullptr || target->IsPlayer() == false || missCondition != SPELL_MISS_NONE)
        return missCondition;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr || spellInfo->DmgClass != SPELL_DAMAGE_CLASS_MELEE || spellInfo->IsPositive() == true)
        return missCondition;
    Unit* caster = spell->GetCaster() != nullptr ? spell->GetCaster()->ToUnit() : nullptr;
    if (caster == nullptr || caster == target || MWMetaMelee::IsCarefulAbility(caster, spellInfo) == true) // T1314, Meta 68 Careful Strikes: no avoiding it
        return missCondition;
    if (MWLevelGap::GetRule(caster, target, spellInfo) == MWLevelGap::Rule::AlwaysLands) // T1328: nor a creature many levels above the holder
        return missCondition;
    Player* holder = target->ToPlayer();
    if (RollEQBlockBody(holder, caster, true, spellInfo->Id, uint32(missCondition)) == true)
        return SPELL_MISS_BLOCK;
    if (RollEQRiposte(holder, caster, true, spellInfo->Id, uint32(missCondition)) == true)
    {
        QueueEQRiposteCounterSwing(holder, caster);
        return SPELL_MISS_PARRY;
    }
    return missCondition;
}

// Double Attack (EQ skill 20, D3824, D3825): one roll per white swing the core rolled, a miss, dodge or parry included.  The main hand doubles through the
// core's extra attack (drained next update); the off hand, which 3.3.5 extra attacks cannot swing, through a queued swing (UpdateCombatSkillsForPlayer),
// and only from a value of 150, by AA (SPA 225) or forced.  A holder: the spell is on with a value, or SPA 225 above 0 without the spell (Bard and
// Beastlord, value 0 and no level term).  Never on an extra swing (any extra attack effect's, ours too) or one of the module's queued swings
void EverQuestMod::HandleEQDoubleAttackOnSwing(Player* player, Unit* victim, WeaponAttackType attType, MeleeHitOutcome outcome)
{
    if (player == nullptr || victim == nullptr)
        return;
    // The extra attack's source must be a spell id: an id of 0 would stop the core draining it and the chain test below seeing it
    uint32 spellID = GetEQCombatSkillPassiveSpellID(EQ_SKILL_ID_DOUBLE_ATTACK);
    if (spellID == 0)
        return;
    if (player->GetLastExtraAttackSpell() != 0 || IsInEQModuleSwing(player) == true)
        return;
    bool isForced = IsEQDoubleAttackForced(player);
    bool hasSpell = player->HasAura(spellID);
    int32 giveDoubleAttack = 0;
    if (hasSpell == false && isForced == false)
    {
        // The AA-only holder: a game identity form has none of the character's EverQuest abilities (its buffs, the spell's aura included, are off)
        if (IsInGameIdentityForm(player) == true)
            return;
        giveDoubleAttack = EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_GIVE_DOUBLE_ATTACK);
        if (giveDoubleAttack <= 0)
            return;
    }
    else
        giveDoubleAttack = EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_GIVE_DOUBLE_ATTACK);
    uint8 level = 0;
    uint8 eqClassID = 0;
    uint16 value = hasSpell == true ? GetEQSkillValueAndLevel(player, EQ_SKILL_ID_DOUBLE_ATTACK, level, eqClassID) : 0;
    if (value == 0 && giveDoubleAttack <= 0 && isForced == false)
        return; // D3807: the spell known, no seated class with the skill
    bool isOffhandAllowed = value >= EQ_DOUBLEATTACK_OFFHAND_MIN_VALUE || giveDoubleAttack > 0 || isForced == true;
    if (attType == OFF_ATTACK && isOffhandAllowed == false)
        return;
    int32 doubleAttackChancePercent = EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_DOUBLE_ATTACK_CHANCE);
    int64 basePart = 0;
    int64 aaBonusPart = 0;
    uint32 rollValue = GetEQDoubleAttackRollValue(value, level, giveDoubleAttack, doubleAttackChancePercent, ConfigSystemCombatSkillDoubleAttackChanceScalePercent,
        basePart, aaBonusPart);
    uint32 roll = urand(0, EQ_DOUBLEATTACK_ROLL_RANGE - 1);
    bool isDoubled = isForced == true || rollValue > roll;
    LOG_DEBUG("module.EverQuest", "EQCombatSkill DoubleAttack holder {} other {} att {} rolled {} value {} class {} level {} spa225 {} spa177 {} base {} aa {} v {} forced {} offhand {} chance {}/{} roll {} -> {}",
        player->GetGUID().GetCounter(), victim->GetGUID().GetCounter(), uint32(attType), uint32(outcome), value, uint32(eqClassID), uint32(level), giveDoubleAttack,
        doubleAttackChancePercent, basePart, aaBonusPart, rollValue, isForced == true ? 1 : 0, isOffhandAllowed == true ? 1 : 0, rollValue, EQ_DOUBLEATTACK_ROLL_RANGE, roll, isDoubled == true ? "double" : "none");
    if (isDoubled == false)
        return;

    if (attType == OFF_ATTACK)
    {
        GetCombatSkillStateForPlayer(player)->PendingOffhandDoubleTarget = victim->GetGUID();
        return;
    }
    // The core records the swing's target only after this hook and clears it every update, and AddExtraAttacks falls back to the selection without it, so
    // the target is pinned first (Unit::AddExtraAttacks)
    player->SetLastDamagedTargetGuid(victim->GetGUID());
    player->AddExtraAttacks(1);
    player->SetLastExtraAttackSpell(spellID);
    // The combat log line an extra attack effect sends: "gains 1 extra attack through Double Attack"
    WorldPacket data(SMSG_SPELLLOGEXECUTE, 8 + 4 + 4 + 4 + 4 + 8 + 4);
    data << player->GetPackGUID();
    data << uint32(spellID);
    data << uint32(1);                                  // Effect count
    data << uint32(SPELL_EFFECT_ADD_EXTRA_ATTACKS);
    data << uint32(1);                                  // Target count for this effect (Spell::InitEffectExecuteData always leads with it)
    data << player->GetPackGUID();
    data << uint32(1);
    player->SendMessageToSet(&data, true);
}

// Why one of the module's queued swings can't go out now, else nullptr.  AttackerStateUpdate's extra swing skips the core's own lost-control and casting
// gate, so these are the gates (TAKP DoRiposte: not stunned; PLAN-38P Q8: not while casting a non-melee spell, a singing Bard excepted).  No sitting test:
// the core stood the holder up before the swing that earned it (spec :240-241)
char const* EverQuestMod::GetEQModuleSwingRefusal(Player* player, Unit* target, WeaponAttackType attType)
{
    if (player == nullptr || player->IsAlive() == false)
        return "dead";
    if (player->HasUnitState(UNIT_STATE_STUNNED) == true)
        return "stunned";
    if (player->HasUnitState(UNIT_STATE_CONTROLLED) == true)
        return "controlled";
    if (player->HasUnitFlag(UNIT_FLAG_PACIFIED) == true)
        return "pacified";
    if (player->IsNonMeleeSpellCast(false, false, true) == true && player->IsKeepingCombatWhileCasting() == false)
        return "casting";
    if (target == nullptr)
        return "no target";
    if (target->IsAlive() == false)
        return "target dead";
    if (player->IsValidAttackTarget(target) == false)
        return "not attackable";
    if (player->IsWithinMeleeRange(target) == false)
        return "out of range";
    if (player->IsWithinLOSInMap(target) == false)
        return "no line of sight";
    if (attType == OFF_ATTACK && (player->haveOffhandWeapon() == false || player->CanUseAttackType(OFF_ATTACK) == false))
        return "no off-hand weapon";
    return nullptr;
}

// One queued swing (kind: "Riposte counter", "Riposte second", "DoubleAttack offhand"), logged done or refused with the reason.  InModuleSwing is set
// around it, so it rolls no Double Attack and its victim no Riposte (M1).  effectSpellID: a harmless spell the player casts on itself right before a swing
// that goes out (T1294: the riposte's log line, sound and visual), none with a refused one
bool EverQuestMod::DoEQModuleSwing(Player* player, ObjectGuid const& targetGUID, WeaponAttackType attType, char const* kind, uint32 effectSpellID)
{
    if (player == nullptr)
        return false;
    Unit* target = ObjectAccessor::GetUnit(*player, targetGUID);
    char const* refusal = GetEQModuleSwingRefusal(player, target, attType);
    if (refusal != nullptr)
    {
        LOG_DEBUG("module.EverQuest", "EQCombatSkill {} holder {} other {}: refused {}", kind, player->GetGUID().GetCounter(), targetGUID.GetCounter(), refusal);
        return false;
    }
    if (effectSpellID != 0)
    {
        SpellCastResult effectResult = player->CastSpell(player, effectSpellID, true);
        LOG_DEBUG("module.EverQuest", "EQCombatSkill {} holder {}: effect {} cast, result {}", kind, player->GetGUID().GetCounter(), effectSpellID, uint32(effectResult));
    }
    EverQuestPlayerCombatSkillState* state = GetCombatSkillStateForPlayer(player);
    state->InModuleSwing = true;
    player->AttackerStateUpdate(target, attType, true);
    state->InModuleSwing = false;
    LOG_DEBUG("module.EverQuest", "EQCombatSkill {} holder {} other {}: done", kind, player->GetGUID().GetCounter(), targetGUID.GetCounter());
    return true;
}

// OnPlayerUpdate (the player's map thread): the counter swings, then the doubled off-hand swing, queued since the last update
void EverQuestMod::UpdateCombatSkillsForPlayer(Player* player)
{
    if (player == nullptr)
        return;
    EverQuestPlayerCombatSkillState* state = player->CustomData.Get<EverQuestPlayerCombatSkillState>(EQ_PLAYER_CUSTOMDATA_COMBATSKILL);
    if (state == nullptr || (state->PendingRiposteTargets.empty() == true && state->PendingOffhandDoubleTarget.IsEmpty() == true))
        return;
    std::vector<ObjectGuid> riposteTargets;
    riposteTargets.swap(state->PendingRiposteTargets);
    ObjectGuid offhandTarget = state->PendingOffhandDoubleTarget;
    state->PendingOffhandDoubleTarget.Clear();

    for (ObjectGuid const& targetGUID : riposteTargets)
    {
        if (DoEQModuleSwing(player, targetGUID, BASE_ATTACK, "Riposte counter", ConfigSystemCombatSkillRiposteEffectSpellID) == false) // Its effect once, not again for a second swing
            continue;
        Unit* target = ObjectAccessor::GetUnit(*player, targetGUID);
        if (target != nullptr)
            OnEQRiposte(player, target);
    }
    if (offhandTarget.IsEmpty() == false)
        DoEQModuleSwing(player, offhandTarget, OFF_ATTACK, "DoubleAttack offhand");
}

// After a counter swing (D3823), the AA that read a riposte (SPA 224, PLAN-38P F): Double Riposte and Flash of Steel's summed % for a second counter swing
// (D3836: the AA text, not TAKP's overwrite), and Return Kick's % for a triggered Flying Kick at the attacker (needs Flying Kick by D3807; a triggered
// cast ignores its cooldown, as TAKP's).  38-D's riposte disciplines call here too
void EverQuestMod::OnEQRiposte(Player* holder, Unit* attacker)
{
    if (holder == nullptr || attacker == nullptr)
        return;
    int32 doubleRiposteChance = EverQuestAA->GetPlayerDoubleRiposteValue(holder, EQ_AA_DOUBLE_RIPOSTE_SKILL_RIPOSTE);
    if (doubleRiposteChance > 0)
    {
        uint32 roll = urand(1, 100);
        bool isDoubled = int32(roll) <= doubleRiposteChance;
        LOG_DEBUG("module.EverQuest", "EQCombatSkill DoubleRiposte holder {} other {} chance {} roll {} -> {}", holder->GetGUID().GetCounter(), attacker->GetGUID().GetCounter(),
            doubleRiposteChance, roll, isDoubled == true ? "second" : "none");
        if (isDoubled == true)
            DoEQModuleSwing(holder, attacker->GetGUID(), BASE_ATTACK, "Riposte second");
    }
    int32 returnKickChance = EverQuestAA->GetPlayerDoubleRiposteValue(holder, EQ_AA_DOUBLE_RIPOSTE_SKILL_FLYING_KICK);
    if (returnKickChance > 0)
    {
        auto buttonIter = CombatSkillButtonSpellIDsByEQSkill.find(EQ_SKILL_ID_FLYING_KICK);
        uint32 flyingKickSpellID = buttonIter != CombatSkillButtonSpellIDsByEQSkill.end() ? buttonIter->second : 0;
        uint32 roll = urand(1, 100);
        bool isKicked = int32(roll) <= returnKickChance;
        char const* refusal = nullptr;
        if (isKicked == true)
        {
            if (flyingKickSpellID == 0)
                refusal = "no Flying Kick spell";
            else if (GetEQSkillValue(holder, EQ_SKILL_ID_FLYING_KICK) == 0)
                refusal = "no Flying Kick skill";
            else
                refusal = GetEQModuleSwingRefusal(holder, attacker, BASE_ATTACK);
        }
        LOG_DEBUG("module.EverQuest", "EQCombatSkill ReturnKick holder {} other {} chance {} roll {} -> {}{}", holder->GetGUID().GetCounter(), attacker->GetGUID().GetCounter(),
            returnKickChance, roll, isKicked == false ? "none" : (refusal == nullptr ? "kick" : "refused "), refusal != nullptr ? refusal : "");
        // The kick is one of the module's swings too, so a holder it lands on rolls no Riposte against it (Lane Core's M1)
        if (isKicked == true && refusal == nullptr)
        {
            EverQuestPlayerCombatSkillState* state = GetCombatSkillStateForPlayer(holder);
            state->InModuleSwing = true;
            holder->CastSpell(attacker, flyingKickSpellID, true);
            state->InModuleSwing = false;
        }
    }
}

// Acrobatics (AA 283, T1555): the damage of a fall less its percent, as its text says (this replaces D3827's 3/6/11 yards).  The core asks after Safe Fall
// has shortened the fall and before it limits the damage to the player's full health, so a fall far past that still kills
uint32 EverQuestMod::GetFallDamageAfterAcrobatics(Player* player, uint32 damage)
{
    uint32 percent = uint32(std::clamp<int32>(EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_REDUCE_FALL_DAMAGE), 0, 100));
    return damage - uint32(uint64(damage) * percent / 100);
}

// Safe Fall (EQ skill 39, D3826-D3828): the passive's aura 144 amount, set just before the core reads the aura total at a fall (OnPlayerCanTakeFallDamage),
// so it is right at every fall without a recalculation point (PLAN-38P E, deviation 2).  The class yards are value x CombatSkillSafeFallYardsPerPoint, less
// any other safe fall (the Vah Shir racial's 20, or any), so the larger applies, not both.  The amount changes only when it
// differs (Lane Core's M2: a landing with nothing changed sends no aura update)
void EverQuestMod::UpdateEQSafeFallAmountForPlayer(Player* player)
{
    if (player == nullptr)
        return;
    uint32 spellID = GetEQCombatSkillPassiveSpellID(EQ_SKILL_ID_SAFE_FALL);
    if (spellID == 0)
        return;
    AuraEffect* safeFallEffect = nullptr;
    int32 totalYards = 0;
    for (AuraEffect* auraEffect : player->GetAuraEffectsByType(SPELL_AURA_SAFE_FALL))
    {
        totalYards += auraEffect->GetAmount();
        if (safeFallEffect == nullptr && auraEffect->GetId() == spellID)
            safeFallEffect = auraEffect;
    }
    if (safeFallEffect == nullptr)
        return;
    int32 otherYards = totalYards - safeFallEffect->GetAmount();
    uint16 value = GetEQSkillValue(player, EQ_SKILL_ID_SAFE_FALL);
    int32 classYards = value > 0 ? int32(std::lround(float(value) * ConfigSystemCombatSkillSafeFallYardsPerPoint)) : 0;
    int32 amount = std::max<int32>(0, classYards - otherYards);
    LOG_DEBUG("module.EverQuest", "EQCombatSkill SafeFall holder {} value {} class yards {} other {} amount {} (was {})", player->GetGUID().GetCounter(), value,
        classYards, otherYards, amount, safeFallEffect->GetAmount());
    if (safeFallEffect->GetAmount() != amount)
        safeFallEffect->ChangeAmount(amount);
}

// .eqskill (GM, read-only): each passive as the rolls read it now
void EverQuestMod::BuildCombatSkillPassiveLines(Player* player, std::vector<std::string>& lines)
{
    if (player == nullptr)
        return;
    std::array<std::pair<uint16, char const*>, 4> const passives = { { { EQ_SKILL_ID_BLOCK, "Block Body" }, { EQ_SKILL_ID_RIPOSTE, "Riposte" },
        { EQ_SKILL_ID_DOUBLE_ATTACK, "Double Attack" }, { EQ_SKILL_ID_SAFE_FALL, "Safe Fall" } } };
    int32 giveDoubleAttack = EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_GIVE_DOUBLE_ATTACK);
    int32 doubleAttackChancePercent = EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_DOUBLE_ATTACK_CHANCE);
    for (auto const& passive : passives)
    {
        uint16 eqSkill = passive.first;
        uint32 spellID = GetEQCombatSkillPassiveSpellID(eqSkill);
        bool hasAura = spellID != 0 && player->HasAura(spellID) == true;
        uint8 level = 0;
        uint8 eqClassID = 0;
        uint16 value = GetEQSkillValueAndLevel(player, eqSkill, level, eqClassID);
        std::string head = fmt::format("{}: {} (skill {}): spell {} known {} aura {}, value {} (class {} level {})", player->GetName(), passive.second, eqSkill, spellID,
            (spellID != 0 && player->HasSpell(spellID) == true) ? 1 : 0, hasAura == true ? 1 : 0, value, uint32(eqClassID), uint32(level));
        if (eqSkill == EQ_SKILL_ID_BLOCK)
            lines.push_back(fmt::format("{}, chance {}% (scale {}%)", head, value > 0 ? GetEQBlockBodyChancePercent(value, ConfigSystemCombatSkillBlockBodyChanceScalePercent) : 0,
                ConfigSystemCombatSkillBlockBodyChanceScalePercent));
        else if (eqSkill == EQ_SKILL_ID_RIPOSTE)
            lines.push_back(fmt::format("{}, chance {}% from the front (scale {}%), forced {}; AA second counter swing {}%, Return Kick {}%", head,
                value > 0 ? GetEQRiposteChancePercent(value, ConfigSystemCombatSkillRiposteChanceScalePercent) : 0, ConfigSystemCombatSkillRiposteChanceScalePercent,
                IsEQRiposteForced(player) == true ? 1 : 0, EverQuestAA->GetPlayerDoubleRiposteValue(player, EQ_AA_DOUBLE_RIPOSTE_SKILL_RIPOSTE),
                EverQuestAA->GetPlayerDoubleRiposteValue(player, EQ_AA_DOUBLE_RIPOSTE_SKILL_FLYING_KICK)));
        else if (eqSkill == EQ_SKILL_ID_DOUBLE_ATTACK)
        {
            // As the roll reads it: the skill only with the spell on; without it, SPA 225 alone (value 0, no level term)
            uint16 rollSkill = hasAura == true ? value : 0;
            bool isRolled = (hasAura == true && value > 0) || giveDoubleAttack > 0 || IsEQDoubleAttackForced(player) == true;
            int64 basePart = 0;
            int64 aaBonusPart = 0;
            uint32 rollValue = isRolled == true ? GetEQDoubleAttackRollValue(rollSkill, level, giveDoubleAttack, doubleAttackChancePercent,
                ConfigSystemCombatSkillDoubleAttackChanceScalePercent, basePart, aaBonusPart) : 0;
            bool isOffhandAllowed = rollSkill >= EQ_DOUBLEATTACK_OFFHAND_MIN_VALUE || giveDoubleAttack > 0 || IsEQDoubleAttackForced(player) == true;
            lines.push_back(fmt::format("{}, AA spa225 {} spa177 {}%, base {} aa {} v {}, chance {}/{} a swing (scale {}% on the base), off hand {}, forced {}", head,
                giveDoubleAttack, doubleAttackChancePercent, basePart, aaBonusPart, rollValue, rollValue, EQ_DOUBLEATTACK_ROLL_RANGE, ConfigSystemCombatSkillDoubleAttackChanceScalePercent,
                isOffhandAllowed == true ? 1 : 0, IsEQDoubleAttackForced(player) == true ? 1 : 0));
        }
        else if (eqSkill == EQ_SKILL_ID_SAFE_FALL)
        {
            int32 currentYards = 0;
            int32 totalYards = 0;
            for (AuraEffect* auraEffect : player->GetAuraEffectsByType(SPELL_AURA_SAFE_FALL))
            {
                totalYards += auraEffect->GetAmount();
                if (auraEffect->GetId() == spellID)
                    currentYards = auraEffect->GetAmount();
            }
            int32 classYards = value > 0 ? int32(std::lround(float(value) * ConfigSystemCombatSkillSafeFallYardsPerPoint)) : 0;
            lines.push_back(fmt::format("{}, class yards {} ({} a point), other safe fall {}, Acrobatics {}% less damage; aura amount now {} (set at the next fall), safe fall total {}",
                head, classYards, ConfigSystemCombatSkillSafeFallYardsPerPoint, totalYards - currentYards, EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_REDUCE_FALL_DAMAGE), currentYards, totalYards));
        }
    }
}
