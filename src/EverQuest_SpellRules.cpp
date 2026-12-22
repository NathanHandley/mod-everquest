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

// Spell rules: death saves, destroy and banish spells, target level limits, weapon procs, charm limits, the effects bosses and creatures are protected from, crowd control and its diminishing returns, resist rolls, fear and blind, hate wipes, PvP snares and silences, bard instruments, PvP flagging, summoning a player
// (Moved out of EverQuest.cpp by tools/split_everquest_cpp.py: the definitions are unchanged and in their old order.)

#include "Bag.h"
#include "Chat.h"
#include "GameEventMgr.h"
#include "GameGraveyard.h"
#include "InstanceSaveMgr.h"
#include "Group.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "CreatureData.h"
#include "DBCFileLoader.h"
#include "DBCfmt.h"
#include "DBCStores.h"
#include "Formulas.h"
#include "GameTime.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "LFGMgr.h"
#include "LootMgr.h"
#include "Mail.h"
#include "MWClasses.h"
#include "Pet.h"
#include "ScriptMgr.h"
#include "ObjectMgr.h"
#include "QueryHolder.h"
#include "ReputationMgr.h"
#include "Spell.h"
#include "SpellAuraDefines.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "Tokenize.h"
#include "Transaction.h"
#include "Map.h"
#include "MapMgr.h"
#include "MotionMaster.h"
#include "MovementGenerator.h"
#include "PathGenerator.h"
#include "EQPathBuilder.h"
#include "EQMount.h"
#include "EQZoneMap.h"
#include "GridTerrainData.h"
#include "CharacterCache.h"
#include "ObjectAccessor.h"
#include "Opcodes.h"
#include "WorldPacket.h"
#include "GossipDef.h"
#include "ScriptedGossip.h"
#include "TemporarySummon.h"
#include "CellImpl.h"
#include "Corpse.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "WorldSessionMgr.h"
#include "World.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

void EverQuestMod::HandleDeathSaveOnDamage(Unit* attacker, Unit* victim, uint32& damage)
{
    // TAKP rolls after a hit that leaves its target alive below 16% health.  A killing blow is never saved by these (that is Divine Save, an AA)
    if (victim == nullptr || victim->IsPlayer() == false || damage == 0 || damage >= victim->GetHealth())
        return;
    uint32 maxHealth = victim->GetMaxHealth();
    uint32 healthAfterHit = victim->GetHealth() - damage;
    if (uint64(healthAfterHit) * 100 >= uint64(maxHealth) * EQ_DEATH_SAVE_TRIGGER_HEALTH_PERCENT)
        return;

    // The core takes nothing from a player in god mode, and stops a duel opponent's hits at 1 health, so neither is a brush with death
    Player* victimPlayer = victim->ToPlayer();
    if (victimPlayer->GetCommandStatus(CHEAT_GOD) == true)
        return;
    if (victimPlayer->duel != nullptr && victimPlayer->duel->Opponent != nullptr && attacker != nullptr
        && (victimPlayer->duel->Opponent == attacker || victimPlayer->duel->Opponent->GetGUID() == attacker->GetOwnerGUID()))
        return;

    for (AuraEffect const* dummyEffect : victim->GetAuraEffectsByType(SPELL_AURA_DUMMY))
    {
        if (dummyEffect->GetMiscValue() != EQ_SPELLDUMMYTYPE_DEATHSAVE || IsSpellIDAnEQSpellID(dummyEffect->GetId()) == false)
            continue;

        // As TAKP's: a failed roll keeps the buff for the next hit, and only a save uses it up
        if (roll_chance_i(EQ_DEATH_SAVE_CHANCE_PERCENT) == false)
            return;

        // The heal is added to what the hit leaves, and never past full health
        uint32 spellID = dummyEffect->GetId();
        uint32 healAmount = dummyEffect->GetMiscValueB() == 2 ? maxHealth : victim->CountPctFromMaxHealth(EQ_DEATH_SAVE_PARTIAL_HEAL_PERCENT);
        uint32 healthAfterSave = healthAfterHit + std::min(healAmount, maxHealth - healthAfterHit);

        // The hit still comes off after this hook, so the health is raised to what it must be before it.  Where that would pass full health, the hit shrinks instead
        if (uint64(healthAfterSave) + damage <= maxHealth)
            victim->SetHealth(healthAfterSave + damage);
        else
        {
            victim->SetHealth(maxHealth);
            damage = maxHealth - healthAfterSave;
        }
        victim->RemoveAurasDueToSpell(spellID);
        ChatHandler(victimPlayer->GetSession()).PSendSysMessage("You feel the touch of your god, and are healed.");
        return;
    }
}

// EQ's Destroy is the only EQ effect the converter makes an instant kill, and only from Luclin on, so no spell before Luclin is one
bool EverQuestMod::IsEQDestroySpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr || spellInfo->World != MW_WORLD_NORRATH)
        return false;
    return spellInfo->HasEffect(SPELL_EFFECT_INSTAKILL) == true && IsSpellAnEQSpell(spellInfo->Id) == true;
}

// TAKP's Destroy only ever works on an NPC, so a player is refused up front.  A target too high in level is not refused here: as in TAKP the cast goes
// through, the mana is spent, and the hit says why nothing happened (HandleDestroySpellHit)
bool EverQuestMod::IsDestroySpellBlockedByTarget(SpellInfo const* spellInfo, Unit* target)
{
    if (target == nullptr || IsEQDestroySpell(spellInfo) == false)
        return false;
    return target->IsPlayer() == true;
}

// TAKP's SE_Destroy: an NPC up to level 52 is depopped, with its respawn timer started, and leaves no corpse, loot or experience.  A player's pet or charmed
// creature is an NPC in TAKP, so it goes too.  Anything that isn't a creature is left alone.  The module's own rule on top of TAKP's: a WoW dungeon or world boss
// is never removed, as that could leave its instance unable to finish (no EQ boss is low enough for Destroy to reach)
bool EverQuestMod::HandleDestroySpellHit(Spell* spell, Unit* target)
{
    if (IsEQDestroySpell(spell->GetSpellInfo()) == false)
        return false;
    Creature* creature = target->ToCreature();
    if (creature == nullptr)
        return true;

    Unit* caster = spell->GetCaster() != nullptr ? spell->GetCaster()->ToUnit() : nullptr;
    if (GetLevelForEQRules(creature) > EQ_DESTROY_MAX_TARGET_LEVEL || creature->IsDungeonBoss() == true || creature->isWorldBoss() == true)
    {
        if (caster != nullptr && caster->IsPlayer() == true)
            ChatHandler(caster->ToPlayer()->GetSession()).PSendSysMessage("Your target is too high level to be affected by this spell.");
        return true;
    }

    // A pet goes the way a dismissed one does, and anything else despawns now (a spawn keeps its respawn timer, like TAKP's Depop)
    creature->DespawnOrUnsummon();
    return true;
}

void EverQuestMod::ShadowStepPlayer(Player* player)
{
    float x = player->GetPositionX() + std::cos(player->GetOrientation()) * EQ_SHADOW_STEP_DISTANCE_IN_YARDS;
    float y = player->GetPositionY() + std::sin(player->GetOrientation()) * EQ_SHADOW_STEP_DISTANCE_IN_YARDS;
    float z = player->GetPositionZ();
    EQZoneMap const* zoneMap = sEQZoneMapMgr->GetZoneMap(player->GetMapId());
    if (zoneMap == nullptr)
    {
        Position destination = player->GetPosition();
        player->MovePositionToFirstCollision(destination, EQ_SHADOW_STEP_DISTANCE_IN_YARDS, 0.0f);
        player->NearTeleportTo(destination.GetPositionX(), destination.GetPositionY(), destination.GetPositionZ(), player->GetOrientation());
        return;
    }
    if (zoneMap->IsInLineOfSight(player->GetPositionX(), player->GetPositionY(), z + EQ_ZONE_LINE_ARRIVAL_LOS_HEIGHT, x, y, z + EQ_ZONE_LINE_ARRIVAL_LOS_HEIGHT) == false)
        return;
    if (AlignZoneLineArrivalToGround(zoneMap, x, y, z) == true)
        player->NearTeleportTo(x, y, z, player->GetOrientation());
}

void EverQuestMod::ReclaimPetForPlayer(Player* player, SpellInfo const* spellInfo)
{
    // 24-P6: the pet the spell means, the casting class's own even when another class's pet is focused (GetPetForSpell; key 0: GetPet())
    Pet* pet = player->GetPetForSpell(spellInfo);
    // The caster's own pet of no class (a sourceless pet spell's) is still taken when the casting class has none out; another class's never is
    if (pet == nullptr)
    {
        Pet* focusedPet = player->GetPet();
        if (focusedPet != nullptr && player->BucketForMinion(focusedPet) == MW_PET_BUCKET_CHARACTER)
            pet = focusedPet;
    }
    if (pet == nullptr || pet->IsAlive() == false || pet->getPetType() != SUMMON_PET)
        return;

    // TAKP's SE_ReclaimPet only takes back a pet its caster made
    if (pet->GetCreatorGUID() != player->GetGUID())
        return;

    // TAKP: the summon's mana cost, scaled by the pet's health and never more than 75%.  A familiar gives nothing back, though it still goes
    bool isFamiliar = GetPetDataForCreatureTemplateID(pet->GetEntry()).NamingType == EQ_PET_NAMING_TYPE_FAMILIAR;
    SpellInfo const* summonSpellInfo = sSpellMgr->GetSpellInfo(pet->GetUInt32Value(UNIT_CREATED_BY_SPELL));
    if (summonSpellInfo != nullptr && isFamiliar == false)
    {
        // Improved Reclaim Energy (34-A5 group B, SPA 241) raises TAKP's 75% cap to its value, as SE_ImprovedReclaimEnergy does
        uint32 maxReturnPercent = std::max<uint32>(EQ_RECLAIM_PET_MAX_MANA_RETURN_PERCENT,
            uint32(std::max<int32>(EverQuestAA->GetPlayerScriptValue(player, EQ_AA_SPA_SCRIPT_IMPROVED_RECLAIM_ENERGY), 0)));
        uint32 returnPercent = std::min<uint32>(uint32(pet->GetHealthPct()), maxReturnPercent);
        int32 summonCost = summonSpellInfo->CalcPowerCost(player, summonSpellInfo->GetSchoolMask());
        player->ModifyPower(POWER_MANA, summonCost * int32(returnPercent) / 100);
        LOG_INFO(EQ_AA_LOG_CATEGORY, "Reclaim Energy: {} gets back {} mana: {}% of the summon's {} (cap {}%)", player->GetName(), summonCost * int32(returnPercent) / 100,
            returnPercent, summonCost, maxReturnPercent);
    }
    player->RemovePet(pet, PET_SAVE_AS_DELETED);
}

// A creature's spell that would send a player, or a player's pet, somewhere else (Trakanon's Touch, The Dain's Justice and the like, cast or
// proced, and any gate, succor or translocate a creature aims at a player).  Unless EverQuest.Spells.CreatureBanishEnabled, the creature
// never casts it.  A creature still gates or teleports itself and its own kind
uint32 EverQuestMod::GetBanishEffectMask(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return 0;
    bool isEQSpell = IsSpellAnEQSpell(spellInfo->Id);
    uint32 banishEffectMask = 0;
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        SpellEffectInfo const& effect = spellInfo->Effects[effectIndex];
        bool isBanish = effect.Effect == SPELL_EFFECT_TELEPORT_UNITS || effect.Effect == SPELL_EFFECT_TELEPORT_UNITS_FACE_CASTER;
        if (isEQSpell == true && effect.Effect == SPELL_EFFECT_DUMMY && (effect.MiscValue == EQ_SPELLDUMMYTYPE_GATE || effect.MiscValue == EQ_SPELLDUMMYTYPE_SUCCOR))
            isBanish = true;
        if (isEQSpell == true && effect.Effect == SPELL_EFFECT_APPLY_AURA && effect.ApplyAuraName == SPELL_AURA_DUMMY
            && (effect.MiscValue == EQ_SPELLDUMMYTYPE_GATE || effect.MiscValue == EQ_SPELLDUMMYTYPE_TRANSLOCATETOBIND))
            isBanish = true;
        if (isBanish == true)
            banishEffectMask |= (1 << effectIndex);
    }
    return banishEffectMask;
}

bool EverQuestMod::IsCreatureBanishCast(Spell const* spell, SpellCastTargets const* targets)
{
    if (ConfigSpellCreatureBanishEnabled == true || spell == nullptr)
        return false;
    Unit* caster = spell->GetOriginalCaster();
    if (caster == nullptr && spell->GetCaster() != nullptr)
        caster = spell->GetCaster()->ToUnit();
    if (caster == nullptr || caster->IsCreature() == false || caster->IsControlledByPlayer() == true)
        return false;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    // Only EQ's banishes: an EQ spell, or an EQ creature.  WoW's own teleporters (the wormhole, Archmage Malin, Keristrasza) still send players on
    if (spellInfo == nullptr || (IsSpellAnEQSpell(spellInfo->Id) == false && IsCreatureTemplateIDAnEQCreatureTemplateID(caster->GetEntry()) == false))
        return false;
    uint32 banishEffectMask = GetBanishEffectMask(spellInfo);
    if (banishEffectMask == 0)
        return false;

    // Aimed at a player or a pet, or at the creature's enemies in an area, which are players
    Unit* unitTarget = targets != nullptr ? targets->GetUnitTarget() : nullptr;
    bool isAimedAtPlayer = unitTarget != nullptr && unitTarget != caster && unitTarget->IsControlledByPlayer() == true;
    for (uint8 effectIndex = 0; effectIndex < MAX_SPELL_EFFECTS; ++effectIndex)
    {
        if ((banishEffectMask & (1 << effectIndex)) == 0)
            continue;
        SpellEffectInfo const& effect = spellInfo->Effects[effectIndex];
        if (effect.TargetA.GetTarget() == TARGET_UNIT_CASTER)
            continue; // Only the creature itself
        if (isAimedAtPlayer == true || effect.TargetA.GetCheckType() == TARGET_CHECK_ENEMY)
            return true;
    }
    return false;
}

bool EverQuestMod::IsSpellBlockedByMinTargetLevel(uint32 spellID, Unit* target, Unit* caster, bool isCastFromItem)
{
    // TAKP only checks this on a player's own direct cast, so item clickies, procs and worn effects are all exempt
    if (ConfigSpellBuffLevelRestrictionsEnabled == false)
        return false;
    if (isCastFromItem == true)
        return false;
    if (target == nullptr || target->IsPlayer() == false)
        return false;
    if (caster == nullptr || caster->IsPlayer() == false)
        return false;
    if (caster->ToPlayer()->IsGameMaster() == true)
        return false;
    const EverQuestSpell& spellData = GetSpellDataForSpellID(spellID);
    if (spellData.MinTargetLevel == 0)
        return false;
    if (GetLevelForEQRules(target) >= spellData.MinTargetLevel)
        return false;
    return true;
}

bool EverQuestMod::IsSpellBlockedByMaxCreatureTargetLevel(uint32 spellID, Unit* target, Unit* caster)
{
    // TAKP blocks player-cast stun/mez/charm on NPCs above the spell's max level, NPC casters (including player pets) are exempt
    if (ConfigSpellCrowdControlLevelRestrictionsEnabled == false)
        return false;
    if (target == nullptr || target->IsCreature() == false)
        return false;
    if (caster == nullptr || caster->IsPlayer() == false)
        return false;
    if (caster->ToPlayer()->IsGameMaster() == true)
        return false;
    const EverQuestSpell& spellData = GetSpellDataForSpellID(spellID);
    if (spellData.MaxCreatureTargetLevel == 0)
        return false;
    if (GetLevelForEQRules(target) <= spellData.MaxCreatureTargetLevel)
        return false;
    return true;
}

// A class's highest crowd control has no level cap, but doesn't work on raid bosses or minibosses.  The same casters as the level cap
bool EverQuestMod::IsSpellBlockedOnRaidBossTarget(uint32 spellID, Unit* target, Unit* caster)
{
    if (ConfigSpellCrowdControlLevelRestrictionsEnabled == false)
        return false;
    if (target == nullptr || target->IsCreature() == false)
        return false;
    if (caster == nullptr || caster->IsPlayer() == false)
        return false;
    if (caster->ToPlayer()->IsGameMaster() == true)
        return false;
    if (GetSpellDataForSpellID(spellID).BlockedOnRaidBossTargets == false)
        return false;
    return IsEQBossTierCreature(target);
}

static thread_local bool IsCastingWeaponProc = false;

class EverQuestWeaponProcCastGuard
{
public:
    EverQuestWeaponProcCastGuard() : PreviousValue(IsCastingWeaponProc) { IsCastingWeaponProc = true; }
    ~EverQuestWeaponProcCastGuard() { IsCastingWeaponProc = PreviousValue; }
private:
    bool PreviousValue;
};

void EverQuestMod::CastWeaponProcSpell(Player* player, Unit* victim, uint32 spellID)
{
    // In EverQuest, a proc buff outlives the weapon that trigger it, so needs to cast in WoW without linking to the item Triggered casts resolve inside this calln
    Unit* swingVictim = player->GetVictim();
    {
        EverQuestWeaponProcCastGuard weaponProcCastGuard;
        player->CastSpell(victim, spellID, TriggerCastFlags(TRIGGERED_FULL_MASK & ~TRIGGERED_IGNORE_SPELL_AND_CATEGORY_CD));
    }

    // A proc that stops auto attack once it lands (a mesmerize, the same way Polymorph does) was never the wielder's choice, so the swing they already had going is picked back up
    if (swingVictim != nullptr && player->GetVictim() == nullptr && player->IsAlive() == true && swingVictim->IsAlive() == true && player->IsValidAttackTarget(swingVictim) == true)
        player->Attack(swingVictim, true);
}

bool EverQuestMod::IsCastingWeaponProcSpell()
{
    return IsCastingWeaponProc;
}

bool EverQuestMod::IsCreatureCharmBlockedByCharmLimits(uint32 spellID, Unit* target, Unit* caster)
{
    if (ConfigCharmCreatureCharmLimitsEnabled == false)
        return false;
    if (caster == nullptr || caster->IsCreature() == false)
        return false;
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return false;
    if (IsSpellAnEQSpell(spellID) == false)
        return false;
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
    if (spellInfo == nullptr || spellInfo->HasAura(SPELL_AURA_MOD_CHARM) == false)
        return false;

    // Block if the creature already has a player charmed
    Unit* existingCharm = caster->GetCharm();
    if (existingCharm != nullptr && existingCharm->IsPlayer() == true)
        return true;

    // Block charming a player unless at least one other uncharmed player is nearby (the target counts as one)
    if (target == nullptr || target->IsPlayer() == false)
        return false;
    uint32 nearbyUncharmedPlayerCount = 0;
    Map::PlayerList const& mapPlayers = caster->GetMap()->GetPlayers();
    for (Map::PlayerList::const_iterator playerIter = mapPlayers.begin(); playerIter != mapPlayers.end(); ++playerIter)
    {
        Player* mapPlayer = playerIter->GetSource();
        if (mapPlayer == nullptr || mapPlayer->IsAlive() == false || mapPlayer->IsGameMaster() == true)
            continue;
        if (mapPlayer->IsCharmed() == true)
            continue;
        if (caster->IsWithinDistInMap(mapPlayer, ConfigCharmUncharmedPlayerCheckRadius) == false)
            continue;
        nearbyUncharmedPlayerCount++;
        if (nearbyUncharmedPlayerCount >= 2)
            return false;
    }
    return true;
}

uint32 EverQuestMod::GetCharmProtectedDispelEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target)
{
    if (spellInfo == nullptr || target == nullptr)
        return 0;
    Creature* creature = target->ToCreature();
    if (creature == nullptr || creature->IsCharmed() == false)
        return 0;
    Unit* charmer = creature->GetCharmer();
    if (charmer == nullptr || charmer->IsCharmedOwnedByPlayerOrPlayer() == false)
        return 0;

    // Gather what the charms holding this creature could be removed by
    uint64 charmMechanicMask = 0;
    uint32 charmDispelMask = 0;
    Unit::AuraEffectList const& charmAuraEffects = creature->GetAuraEffectsByType(SPELL_AURA_MOD_CHARM);
    for (Unit::AuraEffectList::const_iterator charmAuraEffectIter = charmAuraEffects.begin(); charmAuraEffectIter != charmAuraEffects.end(); ++charmAuraEffectIter)
    {
        SpellInfo const* charmSpellInfo = (*charmAuraEffectIter)->GetSpellInfo();
        if (charmSpellInfo == nullptr)
            continue;
        charmMechanicMask |= charmSpellInfo->GetAllEffectsMechanicMask();
        if (charmSpellInfo->Dispel != DISPEL_NONE)
            charmDispelMask |= charmSpellInfo->GetDispelMask();
    }
    if (charmMechanicMask == 0 && charmDispelMask == 0)
        return 0;

    uint32 blockedEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        int32 effectMiscValue = spellInfo->Effects[i].MiscValue;
        if (spellInfo->Effects[i].Effect == SPELL_EFFECT_DISPEL_MECHANIC)
        {
            // Matches how the core picks auras for a mechanic dispel, off the full mechanic mask of the aura's spell
            if (effectMiscValue < 0 || effectMiscValue >= (int32)MAX_MECHANIC)
                continue;
            if ((charmMechanicMask & (1ULL << effectMiscValue)) != 0)
                blockedEffectMask |= (1u << i);
        }
        else if (spellInfo->Effects[i].Effect == SPELL_EFFECT_DISPEL)
        {
            if (effectMiscValue <= DISPEL_NONE || effectMiscValue >= DISPEL_MAX)
                continue;
            if ((SpellInfo::GetDispelMask((DispelType)effectMiscValue) & charmDispelMask) != 0)
                blockedEffectMask |= (1u << i);
        }
    }
    return blockedEffectMask;
}

bool EverQuestMod::IsHealingSpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;

    bool hasHealEffect = false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        // Anything that also deals damage counts as an attack and never as a heal, which is what keeps EQ lifetaps out of this
        uint32 effectType = spellInfo->Effects[i].Effect;
        if (effectType == SPELL_EFFECT_SCHOOL_DAMAGE || effectType == SPELL_EFFECT_ENVIRONMENTAL_DAMAGE || effectType == SPELL_EFFECT_HEALTH_LEECH
            || effectType == SPELL_EFFECT_WEAPON_DAMAGE || effectType == SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL || effectType == SPELL_EFFECT_WEAPON_PERCENT_DAMAGE
            || effectType == SPELL_EFFECT_NORMALIZED_WEAPON_DMG)
            return false;
        if (effectType == SPELL_EFFECT_HEAL || effectType == SPELL_EFFECT_HEAL_MAX_HEALTH || effectType == SPELL_EFFECT_HEAL_MECHANICAL
            || effectType == SPELL_EFFECT_HEAL_PCT)
        {
            hasHealEffect = true;
            continue;
        }
        if (spellInfo->Effects[i].IsAura() == false)
            continue;
        uint32 auraType = spellInfo->Effects[i].ApplyAuraName;
        if (auraType == SPELL_AURA_PERIODIC_DAMAGE || auraType == SPELL_AURA_PERIODIC_DAMAGE_PERCENT || auraType == SPELL_AURA_PERIODIC_LEECH)
            return false;
        if (auraType == SPELL_AURA_PERIODIC_HEAL || auraType == SPELL_AURA_OBS_MOD_HEALTH || auraType == SPELL_AURA_PERIODIC_HEALTH_FUNNEL)
            hasHealEffect = true;
    }
    return hasHealEffect;
}

bool EverQuestMod::IsGateSpell(SpellInfo const* spellInfo)
{
    // The converted EQ gate is an EQ spell carrying the gate dummy type in the first effect slot, as a plain dummy or a dummy aura
    if (spellInfo == nullptr)
        return false;
    if (IsSpellAnEQSpell(spellInfo->Id) == false)
        return false;
    if (spellInfo->Effects[EFFECT_0].Effect != SPELL_EFFECT_DUMMY
        && (spellInfo->Effects[EFFECT_0].Effect != SPELL_EFFECT_APPLY_AURA || spellInfo->Effects[EFFECT_0].ApplyAuraName != SPELL_AURA_DUMMY))
        return false;
    return spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_GATE;
}

bool EverQuestMod::IsDispelSpell(SpellInfo const* spellInfo)
{
    // Any spell that strips auras counts, which covers the converted EQ cancel magic / cure spells (SPELL_EFFECT_DISPEL) and WoW mechanic dispels and spellsteal
    if (spellInfo == nullptr)
        return false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        uint32 effectType = spellInfo->Effects[i].Effect;
        if (effectType == SPELL_EFFECT_DISPEL || effectType == SPELL_EFFECT_DISPEL_MECHANIC || effectType == SPELL_EFFECT_STEAL_BENEFICIAL_BUFF)
            return true;
    }
    return false;
}

bool EverQuestMod::IsUnitCastingHealingSpell(Unit* unit)
{
    if (unit == nullptr)
        return false;

    // Only the generic and channeled slots are checked, matching the slots the core interrupt effect can actually stop
    for (uint32 i = CURRENT_FIRST_NON_MELEE_SPELL; i < CURRENT_AUTOREPEAT_SPELL; ++i)
    {
        Spell* currentSpell = unit->GetCurrentSpell(CurrentSpellTypes(i));
        if (currentSpell == nullptr)
            continue;
        if (currentSpell->getState() != SPELL_STATE_CASTING && currentSpell->getState() != SPELL_STATE_PREPARING)
            continue;
        if (IsHealingSpell(currentSpell->GetSpellInfo()) == true)
            return true;
    }
    return false;
}

bool EverQuestMod::IsUnitCastingGateSpell(Unit* unit)
{
    if (unit == nullptr)
        return false;

    // Same slots as the healing check, since those are the ones the core interrupt effect can actually stop
    for (uint32 i = CURRENT_FIRST_NON_MELEE_SPELL; i < CURRENT_AUTOREPEAT_SPELL; ++i)
    {
        Spell* currentSpell = unit->GetCurrentSpell(CurrentSpellTypes(i));
        if (currentSpell == nullptr)
            continue;
        if (currentSpell->getState() != SPELL_STATE_CASTING && currentSpell->getState() != SPELL_STATE_PREPARING)
            continue;
        if (IsGateSpell(currentSpell->GetSpellInfo()) == true)
            return true;
    }
    return false;
}

bool EverQuestMod::IsUnitCastingDispelSpell(Unit* unit)
{
    if (unit == nullptr)
        return false;

    // Same slots as the healing check, since those are the ones the core interrupt effect can actually stop
    for (uint32 i = CURRENT_FIRST_NON_MELEE_SPELL; i < CURRENT_AUTOREPEAT_SPELL; ++i)
    {
        Spell* currentSpell = unit->GetCurrentSpell(CurrentSpellTypes(i));
        if (currentSpell == nullptr)
            continue;
        if (currentSpell->getState() != SPELL_STATE_CASTING && currentSpell->getState() != SPELL_STATE_PREPARING)
            continue;
        if (IsDispelSpell(currentSpell->GetSpellInfo()) == true)
            return true;
    }
    return false;
}

bool EverQuestMod::IsEQBossTierCreature(Unit* unit)
{
    // Deliberately the EQ difficulty type and not the boss creature flag, so WoW encounters keep stock behavior
    if (unit == nullptr)
        return false;
    Creature* creature = unit->ToCreature();
    if (creature == nullptr)
        return false;
    if (HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
        return false;
    uint32 difficultyType = GetCreatureDataForCreatureTemplateID(creature->GetEntry()).DifficultyType;
    return difficultyType == EQ_CREATURE_DIFFICULTY_RAIDBOSS || difficultyType == EQ_CREATURE_DIFFICULTY_RAIDMINIBOSS;
}

uint32 EverQuestMod::GetBossInterruptProtectedEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target)
{
    if (ConfigSpellBossInterruptImmunityEnabled == false)
        return 0;
    if (spellInfo == nullptr || target == nullptr)
        return 0;
    if (IsEQBossTierCreature(target) == false)
        return 0;

    uint32 interruptEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        if (spellInfo->Effects[i].Effect == SPELL_EFFECT_INTERRUPT_CAST)
            interruptEffectMask |= (1u << i);
    if (interruptEffectMask == 0)
        return 0;

    // Heals, gates and dispels are the casts that can still be stopped, so a boss caught mid heal, gate or dispel is interrupted normally
    if (IsUnitCastingHealingSpell(target) == true || IsUnitCastingGateSpell(target) == true || IsUnitCastingDispelSpell(target) == true)
        return 0;

    return interruptEffectMask;
}

uint32 EverQuestMod::GetBossSilenceProtectedEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target)
{
    if (ConfigSpellBossSilenceImmunityEnabled == false)
        return 0;
    if (spellInfo == nullptr || target == nullptr)
        return 0;
    if (IsEQBossTierCreature(target) == false)
        return 0;

    // The mechanic catches the converted EQ silences (which are tagged Silenced) and the aura types catch everything else
    uint32 silenceEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].IsEffect() == false)
            continue;
        if (spellInfo->Effects[i].IsAura(SPELL_AURA_MOD_SILENCE) == true || spellInfo->Effects[i].IsAura(SPELL_AURA_MOD_PACIFY_SILENCE) == true
            || spellInfo->Effects[i].Mechanic == MECHANIC_SILENCE)
            silenceEffectMask |= (1u << i);
    }
    return silenceEffectMask;
}

uint32 EverQuestMod::GetCreatureStunProtectedEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target, Unit* caster)
{
    // An EverQuest creature the EQ stun rules already protect is protected from WoW stuns as well
    if (ConfigSpellCreatureWoWStunImmunityEnabled == false)
        return 0;
    if (spellInfo == nullptr || target == nullptr)
        return 0;
    Creature* creature = target->ToCreature();
    if (creature == nullptr)
        return 0;
    if (HasCreatureDataForCreatureTemplateID(creature->GetEntry()) == false)
        return 0;

    // Mirrors the caster side of IsSpellBlockedByMaxCreatureTargetLevel, so NPC and pet casts stay exempt like they are in TAKP
    if (caster == nullptr || caster->IsPlayer() == false)
        return 0;
    if (caster->ToPlayer()->IsGameMaster() == true)
        return 0;

    // EQ stun spells carry their own per spell level cap, including the ones deliberately left uncapped, so they are left alone
    if (spellInfo->World == MW_WORLD_NORRATH && IsSpellAnEQSpell(spellInfo->Id) == true)
        return 0;

    if (GetLevelForEQRules(target) <= EQ_STUN_NPC_IMMUNE_ABOVE_LEVEL)
        return 0;

    uint32 stunEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].IsEffect() == false)
            continue;
        if (spellInfo->Effects[i].IsAura(SPELL_AURA_MOD_STUN) == true || spellInfo->Effects[i].Mechanic == MECHANIC_STUN)
            stunEffectMask |= (1u << i);
    }
    return stunEffectMask;
}

bool EverQuestMod::ApplyBardSongFearDiminishingReturnsOnAuraApply(Unit* target, Aura* aura)
{
    // Diminishing returns will be 100% / 50% / 25% / immune chain for creature targets here, and returns true when shouldn't fear at all
    if (ConfigSpellBardFearDiminishingReturnsEnabled == false)
        return false;
    if (target == nullptr || aura == nullptr)
        return false;
    Creature* creature = target->ToCreature();
    if (creature == nullptr)
        return false;
    if (BardSongTickSpellIDs.find(aura->GetId()) == BardSongTickSpellIDs.end())
        return false;

    // The core already diminishes fear on a player's pet (and on anything flagged to diminish), so this would diminish it a second time
    Unit* creatureOwner = creature->GetOwner();
    if ((creatureOwner != nullptr && creatureOwner->IsPlayer() == true) || creature->HasFlagsExtra(CREATURE_FLAG_EXTRA_ALL_DIMINISH) == true)
        return false;
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    if (spellInfo == nullptr || spellInfo->HasAura(SPELL_AURA_MOD_FEAR) == false)
        return false;
    Unit* caster = aura->GetCaster();
    if (caster == nullptr || caster->IsCharmedOwnedByPlayerOrPlayer() == false)
        return false;
    if (caster->IsPlayer() == true && caster->ToPlayer()->IsGameMaster() == true)
        return false;

    int32 fullDurationInMS = aura->GetMaxDuration();
    if (fullDurationInMS <= 0)
        return false;

    uint32 nowMS = GameTime::GetGameTimeMS().count();
    EverQuestCreatureFearDiminishingReturnState* state = creature->CustomData.GetDefault<EverQuestCreatureFearDiminishingReturnState>(EQ_CREATURE_CUSTOMDATA_FEARDIMINISH);

    // The chain resets once the creature has gone the whole window (the last landed fear's duration plus the reset time)
    uint32 curLevel = state->Level;
    if (curLevel > 0 && getMSTimeDiff(state->LastApplyTimeMS, nowMS) > state->ResetWindowInMS)
        curLevel = 0;

    float durationMod;
    switch (curLevel)
    {
        case 0: durationMod = 1.0f; break;
        case 1: durationMod = 0.5f; break;
        case 2: durationMod = 0.25f; break;
        default: durationMod = 0.0f; break;
    }
    if (durationMod == 0.0f)
    {
        state->Level = 3;
        return true;
    }

    int32 newDurationInMS = int32(float(fullDurationInMS) * durationMod);
    state->Level = curLevel + 1;
    state->LastApplyTimeMS = nowMS;
    state->ResetWindowInMS = uint32(newDurationInMS) + ConfigSpellBardFearDiminishingReturnsResetTimeInMS;
    aura->SetMaxDuration(newDurationInMS);
    aura->SetDuration(newDurationInMS);
    return false;
}

void EverQuestMod::RemoveCreatureFearDiminishingReturnState(Creature* creature)
{
    creature->CustomData.Erase(EQ_CREATURE_CUSTOMDATA_FEARDIMINISH);
}

DiminishingGroup EverQuestMod::GetEQCrowdControlDiminishingGroup(SpellInfo const* spellInfo)
{
    // Crowd control is anything the core puts in a diminishing returns group, other than taunts
    if (spellInfo == nullptr)
        return DIMINISHING_NONE;
    if (spellInfo->World != MW_WORLD_NORRATH)
        return DIMINISHING_NONE;
    if (IsSpellAnEQSpell(spellInfo->Id) == false)
        return DIMINISHING_NONE;
    DiminishingGroup group = GetDiminishingReturnsGroupForSpell(spellInfo, false);

    // The core has no group for the disoriented mechanic an EQ blind carries, and a blackout is crowd control in pvp like any other
    if (group == DIMINISHING_NONE && spellInfo->HasAura(SPELL_AURA_SCREEN_EFFECT) == true)
        return DIMINISHING_DISORIENT;
    if (group == DIMINISHING_TAUNT || GetDiminishingReturnsGroupType(group) == DRTYPE_NONE)
        return DIMINISHING_NONE;
    return group;
}

bool EverQuestMod::IsPvPCrowdControlDurationCappedForTarget(Unit* target, Unit* caster)
{
    // Target players or their pets
    Unit const* targetOwner = target->GetOwner();
    Unit const* cappedTarget = (targetOwner != nullptr) ? targetOwner : target;
    return cappedTarget->IsPlayer() == true && caster->IsCharmedOwnedByPlayerOrPlayer() == true;
}

bool EverQuestMod::IsCrowdControlAppliedPastCoreDiminishingReturns(SpellInfo const* spellInfo, DiminishingGroup group, Unit* target, Unit* caster)
{
    if (ConfigSpellPvPChainedCrowdControlDiminishingReturnsEnabled == false)
        return false;
    if (spellInfo == nullptr || group == DIMINISHING_NONE || target == nullptr || caster == nullptr || target == caster)
        return false;
    if (target->IsCharmedOwnedByPlayerOrPlayer() == false || caster->IsCharmedOwnedByPlayerOrPlayer() == false)
        return false;
    bool hasAuraEffect = false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].IsUnitOwnedAuraEffect() == false)
            continue;
        if (spellInfo->Effects[i].TargetA.GetTarget() != TARGET_UNIT_CASTER)
            return false;
        uint32 targetB = spellInfo->Effects[i].TargetB.GetTarget();
        if (targetB != 0 && targetB != TARGET_UNIT_CASTER)
            return false;
        hasAuraEffect = true;
    }
    return hasAuraEffect;
}

void EverQuestMod::ApplyPvPCrowdControlRulesToAuraMaxDuration(Aura const* aura, int32& maxDuration)
{
    if (aura == nullptr || maxDuration <= 0)
        return;
    if (ConfigSpellPvPCrowdControlMaxDurationInMS == 0 && ConfigSpellPvPChainedCrowdControlDiminishingReturnsEnabled == false && ConfigSpellPvPSnareDiminishingReturnsEnabled == false)
        return;
    if (aura->GetType() != UNIT_AURA_TYPE)
        return;

    // A player's saved auras are rebuilt before they are in the world
    Unit* target = aura->GetUnitOwner();
    if (target == nullptr || target->IsInWorld() == false)
        return;
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    DiminishingGroup group = GetEQCrowdControlDiminishingGroup(spellInfo);
    if (group == DIMINISHING_NONE)
    {
        // The core has no diminishing returns group for snares, so they keep their own (a spell that also has crowd control counts as that alone)
        if (IsEQSnareSpell(spellInfo) == true)
            ApplyPvPSnareRulesToAuraMaxDuration(target, aura->GetCaster(), maxDuration);
        return;
    }
    Unit* caster = aura->GetCaster();
    if (caster == nullptr || caster == target)
        return;

    // EverQuest crowd control runs far longer than WoW pvp is built around
    if (ConfigSpellPvPCrowdControlMaxDurationInMS > 0 && uint32(maxDuration) > ConfigSpellPvPCrowdControlMaxDurationInMS && IsPvPCrowdControlDurationCappedForTarget(target, caster) == true)
        maxDuration = int32(ConfigSpellPvPCrowdControlMaxDurationInMS);

    if (IsCrowdControlAppliedPastCoreDiminishingReturns(spellInfo, group, target, caster) == false)
        return;

    // Apply diminish
    DiminishingLevels diminishLevel = target->GetDiminishing(group);
    int32 limitDurationInMS = GetDiminishingReturnsLimitDuration(group, spellInfo);
    if (target->ApplyDiminishingToDuration(group, maxDuration, caster, diminishLevel, limitDurationInMS) == 0.0f)
    {
        // Immune, and no duration left is how the aura apply side knows to take it back off
        maxDuration = 0;
        return;
    }
    target->IncrDiminishing(group);
}

uint32 EverQuestMod::GetPvPChainedCrowdControlImmuneEffectMaskForTarget(Spell* spell, Unit* target)
{
    if (ConfigSpellPvPChainedCrowdControlDiminishingReturnsEnabled == false)
        return 0;
    if (spell == nullptr || target == nullptr)
        return 0;

    // A hit linked chain spell is cast by the unit it lands on
    if (spell->GetCaster() != target)
        return 0;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    DiminishingGroup group = GetEQCrowdControlDiminishingGroup(spellInfo);
    if (group == DIMINISHING_NONE)
        return 0;
    Unit* originalCaster = spell->GetOriginalCaster();
    if (IsCrowdControlAppliedPastCoreDiminishingReturns(spellInfo, group, target, originalCaster) == false)
        return 0;

    int32 probeDurationInMS = 1;
    if (target->ApplyDiminishingToDuration(group, probeDurationInMS, originalCaster, target->GetDiminishing(group), 0) != 0.0f)
        return 0;

    uint32 immuneEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        if (spellInfo->Effects[i].IsUnitOwnedAuraEffect() == true)
            immuneEffectMask |= (1u << i);
    return immuneEffectMask;
}

uint32 EverQuestMod::GetLossOfControlCategoryForSpellEffect(SpellInfo const* spellInfo, uint8 effectIndex)
{
    if (spellInfo == nullptr || effectIndex >= MAX_SPELL_EFFECTS)
        return EQ_LOSS_OF_CONTROL_NONE;
    SpellEffectInfo const& effectInfo = spellInfo->Effects[effectIndex];
    if (effectInfo.IsAura() == false)
        return EQ_LOSS_OF_CONTROL_NONE;
    switch (effectInfo.ApplyAuraName)
    {
        case SPELL_AURA_MOD_FEAR:
            return EQ_LOSS_OF_CONTROL_FEAR;
        case SPELL_AURA_MOD_CHARM:
        case SPELL_AURA_MOD_POSSESS:
        case SPELL_AURA_AOE_CHARM:
            return EQ_LOSS_OF_CONTROL_CHARM;
        case SPELL_AURA_MOD_CONFUSE:
            return EQ_LOSS_OF_CONTROL_CONFUSE;
        case SPELL_AURA_MOD_STUN:
        {
            // The converter's EQ mesmerize is a stun aura carrying the knockout (incapacitate) mechanic
            uint32 mechanic = effectInfo.Mechanic != MECHANIC_NONE ? uint32(effectInfo.Mechanic) : uint32(spellInfo->Mechanic);
            if (mechanic == MECHANIC_KNOCKOUT || mechanic == MECHANIC_SLEEP || mechanic == MECHANIC_SAPPED || mechanic == MECHANIC_POLYMORPH)
                return EQ_LOSS_OF_CONTROL_MESMERIZE;
            return EQ_LOSS_OF_CONTROL_STUN;
        }
        default:
            return EQ_LOSS_OF_CONTROL_NONE;
    }
}

// An EverQuest spell a creature that no player controls lands on a player.  The caster is the aura's / spell's original caster, since a chained stun
// is cast by the player on themself on the creature's behalf
bool EverQuestMod::IsEQCreatureLossOfControlOnPlayer(SpellInfo const* spellInfo, Unit* caster, Unit* target)
{
    if (spellInfo == nullptr || caster == nullptr || target == nullptr || target->IsPlayer() == false)
        return false;
    if (caster == target || caster->IsCreature() == false || caster->IsCharmedOwnedByPlayerOrPlayer() == true)
        return false;
    if (spellInfo->World != MW_WORLD_NORRATH)
        return false;
    return IsSpellAnEQSpell(spellInfo->Id);
}

// Effects of a creature's EverQuest spell that would take away a kind of control the player is currently immune to (they were recently put under it
// by an ability that does more than take control away).  The rest of the spell still lands
uint32 EverQuestMod::GetCreatureLossOfControlImmuneEffectMaskForTarget(Spell* spell, Unit* target, bool& isWholeSpellImmune)
{
    isWholeSpellImmune = false;
    if (ConfigSpellCreatureLossOfControlPlayerImmunityMultiplier <= 0.0f)
        return 0;
    if (spell == nullptr || target == nullptr || target->IsPlayer() == false)
        return 0;
    EverQuestPlayerLossOfControlImmunityState* immunityState = target->CustomData.Get<EverQuestPlayerLossOfControlImmunityState>(EQ_PLAYER_CUSTOMDATA_LOSSOFCONTROLIMMUNITY);
    if (immunityState == nullptr)
        return 0;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    Unit* caster = spell->GetOriginalCaster();
    if (caster == nullptr && spell->GetCaster() != nullptr)
        caster = spell->GetCaster()->ToUnit();
    if (IsEQCreatureLossOfControlOnPlayer(spellInfo, caster, target) == false)
        return 0;

    uint64 nowMS = uint64(GameTime::GetGameTimeMS().count());
    uint32 immuneEffectMask = 0;
    uint32 allEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (spellInfo->Effects[i].Effect == 0)
            continue;
        allEffectMask |= (1u << i);
        uint32 category = GetLossOfControlCategoryForSpellEffect(spellInfo, i);
        if (category != EQ_LOSS_OF_CONTROL_NONE && immunityState->ImmuneUntilGameTimeMS[category] > nowMS)
            immuneEffectMask |= (1u << i);
    }
    isWholeSpellImmune = (immuneEffectMask != 0 && immuneEffectMask == allEffectMask);
    return immuneEffectMask;
}

// Returns true when the aura should come back off.  Starts the player's immunity when a creature lands control from an ability flagged by the
// converter (one that does more than take control away), and removes control that arrives while immune without a spell to strip it from (an aura
// linked chain adds its aura directly).  Control that came in through a spell was already stripped in OnScaleAuraUnitAdd
bool EverQuestMod::HandleCreatureLossOfControlOnPlayerAuraApply(Unit* target, Aura* aura)
{
    if (ConfigSpellCreatureLossOfControlPlayerImmunityMultiplier <= 0.0f)
        return false;
    if (target == nullptr || aura == nullptr || aura->GetType() != UNIT_AURA_TYPE || target->IsPlayer() == false)
        return false;
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    Unit* caster = aura->GetCaster();
    if (IsEQCreatureLossOfControlOnPlayer(spellInfo, caster, target) == false)
        return false;

    bool categoryPresent[EQ_LOSS_OF_CONTROL_CATEGORY_COUNT] = { false, false, false, false, false, false };
    bool hasLossOfControl = false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if (aura->HasEffect(i) == false)
            continue;
        uint32 category = GetLossOfControlCategoryForSpellEffect(spellInfo, i);
        if (category == EQ_LOSS_OF_CONTROL_NONE)
            continue;
        categoryPresent[category] = true;
        hasLossOfControl = true;
    }
    if (hasLossOfControl == false)
        return false;

    uint64 nowMS = uint64(GameTime::GetGameTimeMS().count());
    EverQuestPlayerLossOfControlImmunityState* immunityState = target->CustomData.Get<EverQuestPlayerLossOfControlImmunityState>(EQ_PLAYER_CUSTOMDATA_LOSSOFCONTROLIMMUNITY);
    if (immunityState != nullptr)
    {
        for (uint32 category = 1; category < EQ_LOSS_OF_CONTROL_CATEGORY_COUNT; ++category)
        {
            if (categoryPresent[category] == true && immunityState->ImmuneUntilGameTimeMS[category] > nowMS)
            {
                caster->SendSpellMiss(target, spellInfo->Id, SPELL_MISS_IMMUNE);
                return true;
            }
        }
    }

    if (GetSpellDataForSpellID(spellInfo->Id).CreatureLossOfControlGrantsImmunity == false)
        return false;
    int32 maxDurationInMS = aura->GetMaxDuration();
    if (maxDurationInMS <= 0)
        return false;
    uint64 immuneUntilMS = nowMS + uint64(double(maxDurationInMS) * double(ConfigSpellCreatureLossOfControlPlayerImmunityMultiplier));
    if (immunityState == nullptr)
        immunityState = target->CustomData.GetDefault<EverQuestPlayerLossOfControlImmunityState>(EQ_PLAYER_CUSTOMDATA_LOSSOFCONTROLIMMUNITY);
    for (uint32 category = 1; category < EQ_LOSS_OF_CONTROL_CATEGORY_COUNT; ++category)
        if (categoryPresent[category] == true && immunityState->ImmuneUntilGameTimeMS[category] < immuneUntilMS)
            immunityState->ImmuneUntilGameTimeMS[category] = immuneUntilMS;
    return false;
}

// The same resist roll the spell got when it was cast, including its EQ resist adjustment (see EverQuest_ResistDiffSpellScript)
SpellMissInfo EverQuestMod::RollEQSpellHitResultWithResistDiff(Unit* caster, Unit* target, SpellInfo const* spellInfo)
{
    int32 resistDiff = GetSpellDataForSpellID(spellInfo->Id).ResistDiff;
    bool addedResistAdjustment = false;
    if (resistDiff != 0 && ConfigSystemResistAdjustmentSpellID != 0)
    {
        int32 hitChanceMod = std::clamp<int32>((-resistDiff) / 2, -100, 100);
        caster->CastCustomSpell(ConfigSystemResistAdjustmentSpellID, SPELLVALUE_BASE_POINT0, hitChanceMod, caster, true);
        addedResistAdjustment = true;
    }
    SpellMissInfo hitResult = caster->SpellHitResult(target, spellInfo, false);
    if (addedResistAdjustment == true)
        caster->RemoveAurasDueToSpell(ConfigSystemResistAdjustmentSpellID);
    if (hitResult == SPELL_MISS_NONE && RollEQResist(caster, target, spellInfo) == true)
        hitResult = SPELL_MISS_RESIST;
    return hitResult;
}

// EQ resist rolls only happen between EQ participants, which are players and EQ creatures (EQ pets included).  WoW creatures keep stock WoW behavior on either end
bool EverQuestMod::IsUnitInEQResistContext(Unit* unit)
{
    if (unit == nullptr)
        return false;
    if (unit->IsPlayer() == true)
        return true;
    Creature* creature = unit->ToCreature();
    if (creature == nullptr)
        return false;
    return HasCreatureDataForCreatureTemplateID(creature->GetEntry());
}

// The resist part of TAKP Mob::CheckResistSpell: a 0-200 roll against the target's resist of the spell's EQ resist type plus the spell's ResistDiff.
// The level difference part is left out, since the core's own spell hit roll already carries it.  Returns true when the spell is fully resisted
bool EverQuestMod::RollEQResist(Unit* caster, Unit* target, SpellInfo const* spellInfo)
{
    if (ConfigSpellEQResistRollEnabled == false || caster == nullptr || target == nullptr || spellInfo == nullptr || caster == target)
        return false;
    if (spellInfo->World != MW_WORLD_NORRATH || IsSpellAnEQSpell(spellInfo->Id) == false)
        return false;
    if (IsUnitInEQResistContext(caster) == false || IsUnitInEQResistContext(target) == false)
        return false;

    // The core already rolled the target's resistance for this spell (see WorldObject::MagicSpellHitResult), so a second resist roll is never made
    if (spellInfo->IsPositive() == false && spellInfo->HasAttribute(SPELL_ATTR4_NO_CAST_LOG) == false && spellInfo->HasAttribute(SPELL_ATTR0_CU_BINARY_SPELL) == true
        && (spellInfo->GetSchoolMask() & (SPELL_SCHOOL_MASK_NORMAL | SPELL_SCHOOL_MASK_HOLY)) == 0)
        return false;

    EverQuestSpell const& spellData = GetSpellDataForSpellID(spellInfo->Id);

    // The EQ resist type decides the resist, not the spell's school (a school override doesn't change what resists it)
    SpellSchools resistSchool;
    switch (spellData.EQResistType)
    {
        case 1: resistSchool = SPELL_SCHOOL_ARCANE; break; // Magic
        case 2: resistSchool = SPELL_SCHOOL_FIRE; break; // Fire
        case 3: resistSchool = SPELL_SCHOOL_FROST; break; // Cold
        case 4: resistSchool = SPELL_SCHOOL_NATURE; break; // Poison
        case 5: resistSchool = SPELL_SCHOOL_SHADOW; break; // Disease
        default: return false;
    }

    // Read signed, since resist debuffs can push it below zero.  A negative ResistDiff makes the spell harder to resist (dragon breaths, lifetaps, the -1000
    // "near unresistable" line).  TAKP still resists 1 roll in 201 at no resist, but that floor is already in the core's hit roll
    int32 resistChance = std::max<int32>(0, target->GetInt32Value(static_cast<uint16>(UNIT_FIELD_RESISTANCES) + resistSchool)) + spellData.ResistDiff;
    if (resistChance <= 0)
        return false;

    // TAKP's PvP curve bows the linear roll, and always leaves at least a 2% chance to land
    if (caster->IsPlayer() == true && target->IsPlayer() == true)
    {
        if (resistChance > 1 && resistChance < 200)
            resistChance = resistChance * 400 / (200 + resistChance);
        if (resistChance > 196)
            resistChance = 196;
    }

    int32 roll = irand(0, 200);
    if (roll > resistChance)
        return false;
    if (spellData.IsEQPartialResistCapable == false)
        return true;

    // A spell that can partially resist is only fully resisted on a deep enough roll (TAKP partial_modifier of 100 or more).  On anything less it lands,
    // and the core's own partial resist trims its damage
    int32 partialModifier = (150 * (resistChance - roll)) / resistChance;
    if (caster->IsPlayer() == false)
    {
        // A gap between two units goes by their WOW levels, which share one scale.  A stretched Luclin creature's EQ level only means something against EQ's own thresholds
        int32 levelDiff = int32(target->GetLevel()) - int32(caster->GetLevel());
        if (levelDiff >= 20)
            partialModifier += int32(float(levelDiff) * 1.5f);
    }
    return partialModifier >= 100;
}

// TAKP Spells:FearBreakCheckChance.  Each 6 second tick of an EverQuest fear on a player has this chance of a fresh resist roll, and a resist breaks
// the fear.  Called from the player's update right after its auras advanced by diff, so a tick boundary crossed in this update is a tick
void EverQuestMod::ProcessEQFearBreakChecksForPlayer(Player* player, uint32 diff)
{
    if (ConfigSpellFearBreakCheckChance == 0 || player == nullptr || player->IsAlive() == false)
        return;
    Unit::AuraEffectList const& fearAuraEffects = player->GetAuraEffectsByType(SPELL_AURA_MOD_FEAR);
    if (fearAuraEffects.empty() == true)
        return;

    // Decide first, remove after, since removing changes the list being walked
    vector<Aura*> brokenFearAuras;
    for (Unit::AuraEffectList::const_iterator fearIter = fearAuraEffects.begin(); fearIter != fearAuraEffects.end(); ++fearIter)
    {
        Aura* fearAura = (*fearIter)->GetBase();
        if (fearAura == nullptr || fearAura->IsRemoved() == true)
            continue;
        if (std::find(brokenFearAuras.begin(), brokenFearAuras.end(), fearAura) != brokenFearAuras.end())
            continue;
        SpellInfo const* spellInfo = fearAura->GetSpellInfo();
        if (spellInfo->World != MW_WORLD_NORRATH || IsSpellAnEQSpell(spellInfo->Id) == false)
            continue;
        int32 maxDurationInMS = fearAura->GetMaxDuration();
        int32 durationInMS = fearAura->GetDuration();
        if (maxDurationInMS <= 0 || durationInMS < 0)
            continue;
        uint32 elapsedInMS = uint32(maxDurationInMS - durationInMS);
        uint32 elapsedBeforeInMS = elapsedInMS > diff ? elapsedInMS - diff : 0;
        if (elapsedInMS / EQ_FEAR_BREAK_CHECK_INTERVAL_IN_MS <= elapsedBeforeInMS / EQ_FEAR_BREAK_CHECK_INTERVAL_IN_MS)
            continue;
        if (roll_chance_i(int32(ConfigSpellFearBreakCheckChance)) == false)
            continue;

        // A fear whose caster is gone has no one to roll against, so it runs out on its own
        Unit* caster = fearAura->GetCaster();
        if (caster == nullptr)
            continue;
        if (RollEQSpellHitResultWithResistDiff(caster, player, spellInfo) != SPELL_MISS_NONE)
            brokenFearAuras.push_back(fearAura);
    }
    for (Aura* brokenFearAura : brokenFearAuras)
        if (brokenFearAura->IsRemoved() == false)
            player->RemoveAura(brokenFearAura->GetId(), brokenFearAura->GetCasterGUID(), 0, AURA_REMOVE_BY_ENEMY_SPELL);
}

bool EverQuestMod::RollEQBlindBreakCheck(Unit* caster, Unit* target, SpellInfo const* spellInfo)
{
    // A blind whose caster is gone has no one to roll against, so it runs out on its own
    if (ConfigSpellBlindBreakCheckChance == 0 || caster == nullptr || target == nullptr || spellInfo == nullptr)
        return false;
    if (spellInfo->World != MW_WORLD_NORRATH || IsSpellAnEQSpell(spellInfo->Id) == false)
        return false;
    if (roll_chance_i(int32(ConfigSpellBlindBreakCheckChance)) == false)
        return false;
    return RollEQSpellHitResultWithResistDiff(caster, target, spellInfo) != SPELL_MISS_NONE;
}

bool EverQuestMod::IsBlindWanderAllowedForUnit(Unit* target)
{
    if (ConfigSystemBlindWanderSpellID == 0 || target == nullptr || target->IsAlive() == false)
        return false;
    Creature* creature = target->ToCreature();
    if (creature == nullptr)
        return false;
    if (creature->isWorldBoss() == true || creature->IsDungeonBoss() == true || IsEQBossTierCreature(creature) == true)
        return false;
    return true;
}

void EverQuestMod::ApplyBlindWander(Unit* target, Aura* blindAura)
{
    if (blindAura == nullptr || IsBlindWanderAllowedForUnit(target) == false)
        return;

    // Also called on each blind tick, to catch a blind that was refreshed.  Adding it again refreshes it, so an earlier blind that outlasts this one keeps its longer wander
    int32 priorWanderDurationInMS = 0;
    if (Aura* priorWanderAura = target->GetAura(ConfigSystemBlindWanderSpellID))
    {
        if (priorWanderAura->GetDuration() >= blindAura->GetDuration())
            return;
        priorWanderDurationInMS = priorWanderAura->GetDuration();
    }
    Aura* wanderAura = target->AddAura(ConfigSystemBlindWanderSpellID, target);
    if (wanderAura == nullptr)
        return;
    int32 wanderDurationInMS = std::max(priorWanderDurationInMS, blindAura->GetDuration());
    if (wanderDurationInMS > 0)
    {
        wanderAura->SetMaxDuration(wanderDurationInMS);
        wanderAura->SetDuration(wanderDurationInMS);
    }
}

void EverQuestMod::RemoveBlindWanderIfNoBlindRemains(Unit* target, Aura* removedBlindAura)
{
    if (ConfigSystemBlindWanderSpellID == 0 || target == nullptr || target->HasAura(ConfigSystemBlindWanderSpellID) == false)
        return;
    Unit::AuraEffectList const& screenAuraEffects = target->GetAuraEffectsByType(SPELL_AURA_SCREEN_EFFECT);
    for (AuraEffect const* screenAuraEffect : screenAuraEffects)
    {
        if (screenAuraEffect == nullptr || screenAuraEffect->GetBase() == removedBlindAura || screenAuraEffect->GetBase()->IsRemoved() == true)
            continue;
        uint32 screenSpellID = screenAuraEffect->GetId();
        if (IsSpellIDAnEQSpellID(screenSpellID) == true && IsSpellAnEQSpell(screenSpellID) == true)
            return;
    }
    target->RemoveAurasDueToSpell(ConfigSystemBlindWanderSpellID);
}

int32 EverQuestMod::GetWipeHateListChanceOnLanding(Unit* target, int32 baseChance)
{
    if (target == nullptr || baseChance <= 0)
        return 0;
    uint8 targetLevel = GetLevelForEQRules(target);
    if (targetLevel < EQ_WIPE_HATE_LIST_FULL_CHANCE_BELOW_LEVEL)
        return 100;
    float chance = float(baseChance);
    if (targetLevel < EQ_WIPE_HATE_LIST_LEVEL_BONUS_MAX_LEVEL)
        chance += -2.08333f * float(targetLevel) + 135.4167f;
    else
        chance += 25.0f;
    return std::clamp<int32>(int32(chance), 0, 100);
}

void EverQuestMod::RollWipeHateListOnUnit(Unit* caster, Unit* target, int32 chance)
{
    if (target == nullptr || target->IsAlive() == false || chance <= 0)
        return;
    if (roll_chance_i(chance) == false)
        return;
    if (Player* player = target->ToPlayer())
    {
        ChatHandler(player->GetSession()).SendSysMessage("Your mind fogs. Who are my friends? Who are my enemies?... it was all so clear a moment ago...");
        return;
    }
    Creature* creature = target->ToCreature();
    if (creature == nullptr || creature->GetCharmerOrOwnerGUID().IsEmpty() == false || creature->IsInCombat() == false)
        return;

    // Evading resets a boss fight here, which a memory blur never did in EQ
    if (creature->isWorldBoss() == true || creature->IsDungeonBoss() == true || IsEQBossTierCreature(creature) == true)
        return;

    // Evading also drops the tap and heals, so only whoever tapped the creature (or a creature caster) can make it forget.  A caster that has left
    // the map can't be checked, so a tapped creature keeps its fight then
    if (creature->hasLootRecipient() == true)
    {
        if (caster == nullptr)
            return;
        Player* casterPlayer = caster->GetCharmerOrOwnerPlayerOrPlayerItself();
        if (casterPlayer != nullptr && creature->isTappedBy(casterPlayer) == false)
            return;
    }

    // Evading strips auras, and this runs inside a spell hit or an aura apply or tick, so the evade waits for the creature's next update
    creature->m_Events.AddEventAtOffset(new EverQuestWipeHateListEvent(creature), 1ms);
}

bool EverQuestWipeHateListEvent::Execute(uint64 /*eventTime*/, uint32 /*diff*/)
{
    if (Owner->IsAlive() == false || Owner->IsInCombat() == false || Owner->IsInEvadeMode() == true)
        return true;
    if (Owner->GetCharmerOrOwnerGUID().IsEmpty() == false || Owner->IsAIEnabled == false || Owner->AI() == nullptr)
        return true;
    Owner->AI()->EnterEvadeMode(CreatureAI::EVADE_REASON_OTHER);
    return true;
}

void EverQuestMod::TurnPlayerToFaceNorth(Player* player)
{
    if (player == nullptr || player->IsAlive() == false)
        return;
    if (player->IsInFlight() == true || player->GetVehicle() != nullptr || player->GetTransport() != nullptr || player->IsCharmed() == true
        || player->IsFalling() == true || player->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING) == true)
    {
        ChatHandler(player->GetSession()).SendSysMessage("You can't get your bearings right now.");
        return;
    }
    player->NearTeleportTo(player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), 0.0f, true);
}

// CoH-Q3: see EverQuest.h
void EverQuestMod::LogQuietSpellCheck(Player* player, uint32 spellID, char const* reason)
{
    if (player == nullptr)
        return;
    LOG_INFO("module.EverQuest", "Dry check of spell {} for {} ({}) turned down: {}", spellID, player->GetName(), player->GetGUID().GetCounter(), reason);
}

// quiet: a dry check (CoH-Q3), the same answer with no chat line
SpellCastResult EverQuestMod::GetCallPetCastResult(Unit* caster, SpellInfo const* spellInfo, bool quiet)
{
    if (caster == nullptr)
        return SPELL_FAILED_DONT_REPORT;
    // 24-P6 EQ-b: a player's is the pet the spell's TARGET_UNIT_PET teleports, the casting class's own even when another class's pet is focused
    // (GetGuardianPetForSpell; key 0: GetGuardianPet())
    Guardian* pet = caster->IsPlayer() == true ? caster->ToPlayer()->GetGuardianPetForSpell(spellInfo) : caster->GetGuardianPet();
    if (pet == nullptr || pet->IsAlive() == false)
        return SPELL_FAILED_NO_PET;
    if (pet->GetThreatMgr().IsThreateningAnyone() == true)
    {
        // CoH-Q3: a quiet check logs nothing here, since it has no spell ID; its script does
        if (quiet == false)
            if (Player* player = caster->ToPlayer())
                ChatHandler(player->GetSession()).SendSysMessage("Your pet is the focus of something's attention.");
        // CUSTOM_ERROR with custom id 0, not DONT_REPORT: the client clears its start recovery lockout for every reason but DONT_REPORT, and id 0 has no
        // client text (never add SPELL_FAILED_CUSTOM_ERROR_0 to GlobalStrings.lua), so the chat line stays the only message
        return SPELL_FAILED_CUSTOM_ERROR;
    }
    return SPELL_CAST_OK;
}

bool EverQuestMod::HandlePvPChainedCrowdControlDiminishingReturnsOnAuraApply(Unit* target, Aura* aura)
{
    // Returns true when the aura should come back off
    if (ConfigSpellPvPChainedCrowdControlDiminishingReturnsEnabled == false)
        return false;
    if (target == nullptr || aura == nullptr || aura->GetType() != UNIT_AURA_TYPE)
        return false;
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    DiminishingGroup group = GetEQCrowdControlDiminishingGroup(spellInfo);
    if (group == DIMINISHING_NONE)
        return false;
    Unit* caster = aura->GetCaster();
    if (IsCrowdControlAppliedPastCoreDiminishingReturns(spellInfo, group, target, caster) == false)
        return false;
    if (aura->GetMaxDuration() == 0)
    {
        caster->SendSpellMiss(target, spellInfo->Id, SPELL_MISS_IMMUNE);
        return true;
    }
    UnitAura* unitAura = static_cast<UnitAura*>(aura);
    if (unitAura->GetDiminishGroup() != DIMINISHING_NONE)
        return false;
    unitAura->SetDiminishGroup(group);
    target->ApplyDiminishingAura(group, true);
    return false;
}

bool EverQuestMod::IsEQSnareSpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;
    if (spellInfo->World != MW_WORLD_NORRATH)
        return false;
    if (IsSpellAnEQSpell(spellInfo->Id) == false)
        return false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        if (spellInfo->Effects[i].IsUnitOwnedAuraEffect() == true && spellInfo->Effects[i].ApplyAuraName == SPELL_AURA_MOD_DECREASE_SPEED && spellInfo->Effects[i].Mechanic == MECHANIC_SNARE)
            return true;
    return false;
}

bool EverQuestMod::IsPvPSnareAuraApplication(Unit* target, Unit* caster)
{
    // Only a hostile snare counts, since spells like Torpor put a movement reduction on a friendly target too
    if (target == nullptr || caster == nullptr || target == caster)
        return false;
    if (IsPvPCrowdControlDurationCappedForTarget(target, caster) == false)
        return false;
    return caster->IsHostileTo(target);
}

void EverQuestMod::ApplyPvPSnareRulesToAuraMaxDuration(Unit* target, Unit* caster, int32& maxDuration)
{
    if (IsPvPSnareAuraApplication(target, caster) == false)
        return;

    // Snares are held to the same pvp cap as crowd control, before diminishing returns
    if (ConfigSpellPvPCrowdControlMaxDurationInMS > 0 && uint32(maxDuration) > ConfigSpellPvPCrowdControlMaxDurationInMS)
        maxDuration = int32(ConfigSpellPvPCrowdControlMaxDurationInMS);

    if (ConfigSpellPvPSnareDiminishingReturnsEnabled == false)
        return;

    // There's no core group, attack the chain (100/50/25/imm) to the target
    uint32 nowMS = GameTime::GetGameTimeMS().count();
    EverQuestUnitSnareDiminishingReturnState* state = target->CustomData.GetDefault<EverQuestUnitSnareDiminishingReturnState>(EQ_UNIT_CUSTOMDATA_SNAREDIMINISH);
    uint32 curLevel = state->Level;
    if (curLevel > 0 && getMSTimeDiff(state->LastApplyTimeMS, nowMS) > state->ResetWindowInMS)
        curLevel = 0;

    float durationMod;
    switch (curLevel)
    {
        case 0: durationMod = 1.0f; break;
        case 1: durationMod = 0.5f; break;
        case 2: durationMod = 0.25f; break;
        default: durationMod = 0.0f; break;
    }
    if (durationMod == 0.0f)
    {
        // Immune, and no duration left is how the aura apply side knows to take it back off
        state->Level = 3;
        maxDuration = 0;
        return;
    }

    maxDuration = int32(float(maxDuration) * durationMod);
    state->Level = curLevel + 1;
    state->LastApplyTimeMS = nowMS;
    state->ResetWindowInMS = uint32(maxDuration) + EQ_SNARE_DIMINISHING_RETURNS_RESET_TIME_IN_MS;
}

bool EverQuestMod::HandlePvPSnareDiminishingReturnsOnAuraApply(Unit* target, Aura* aura)
{
    // Returns true when the snare was diminished to immun
    if (ConfigSpellPvPSnareDiminishingReturnsEnabled == false)
        return false;
    if (target == nullptr || aura == nullptr || aura->GetType() != UNIT_AURA_TYPE || aura->GetMaxDuration() != 0)
        return false;
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    if (GetEQCrowdControlDiminishingGroup(spellInfo) != DIMINISHING_NONE || IsEQSnareSpell(spellInfo) == false)
        return false;
    Unit* caster = aura->GetCaster();
    if (IsPvPSnareAuraApplication(target, caster) == false)
        return false;
    caster->SendSpellMiss(target, spellInfo->Id, SPELL_MISS_IMMUNE);
    return true;
}

void EverQuestMod::ClearPvPSnareDiminishingReturnState(Unit* unit)
{
    // Dying clears diminishing returns, the same as the core clears its own groups
    unit->CustomData.Erase(EQ_UNIT_CUSTOMDATA_SNAREDIMINISH);
}

void EverQuestMod::CancelBardSongsOnPvPSilenceAuraApply(Unit* target, Aura* aura)
{
    if (ConfigSpellPvPSilenceCancelsBardSongsEnabled == false)
        return;
    if (target == nullptr || aura == nullptr)
        return;
    Player* targetPlayer = target->ToPlayer();
    if (targetPlayer == nullptr)
        return;
    // Any other caster counts, a creature as well as a player or their pet (Nathan O-267, 2026-12-09: "mirror PvP");
    // the config key keeps its old PvP name so existing confs still read it
    Unit* caster = aura->GetCaster();
    if (caster == nullptr || caster == target)
        return;

    // Only the effects that actually landed on this target count, since silence can be stripped before it applies
    AuraApplication const* auraApplication = aura->GetApplicationOfTarget(target->GetGUID());
    if (auraApplication == nullptr)
        return;
    uint32 appliedEffectMask = auraApplication->GetEffectMask();
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    if (spellInfo == nullptr)
        return;
    bool isSilence = false;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
    {
        if ((appliedEffectMask & (1u << i)) == 0)
            continue;

        // The mechanic catches the converted EQ silences (which are tagged Silenced) and the aura types catch everything else
        if (spellInfo->Effects[i].IsAura(SPELL_AURA_MOD_SILENCE) == true || spellInfo->Effects[i].IsAura(SPELL_AURA_MOD_PACIFY_SILENCE) == true || spellInfo->Effects[i].Mechanic == MECHANIC_SILENCE)
        {
            isSilence = true;
            break;
        }
    }
    if (isSilence == false)
        return;

    // Only the oldest running song is stripped, taken from the song cycling order (oldest first) when it is being tracked
    uint32 oldestSongSpellID = 0;
    if (ConfigBardMaxConcurrentSongs != 0)
    {
        deque<uint32>* queue = nullptr;
        {
            std::lock_guard<std::mutex> lock(RuntimeStateMutex);
            auto queueIt = PlayerCasterConcurrentBardSongs.find(targetPlayer->GetGUID());
            if (queueIt != PlayerCasterConcurrentBardSongs.end())
                queue = &queueIt->second;
        }
        if (queue != nullptr)
        {
            for (uint32 queuedSpellID : *queue)
            {
                if (targetPlayer->HasAura(queuedSpellID) == true)
                {
                    oldestSongSpellID = queuedSpellID;
                    break;
                }
            }
        }
    }

    // Without the cycling order, fall back to whichever song aura was applied first
    if (oldestSongSpellID == 0)
    {
        time_t oldestApplyTime = 0;
        for (auto const& ownedAuraIter : targetPlayer->GetOwnedAuras())
        {
            if (IsSpellAnEQBardSong(ownedAuraIter.first) == false)
                continue;
            if (oldestSongSpellID == 0 || ownedAuraIter.second->GetApplyTime() < oldestApplyTime)
            {
                oldestSongSpellID = ownedAuraIter.first;
                oldestApplyTime = ownedAuraIter.second->GetApplyTime();
            }
        }
    }
    if (oldestSongSpellID != 0)
        targetPlayer->RemoveAurasDueToSpell(oldestSongSpellID);
}

void EverQuestMod::SetInstrumentTotemCategoryIDFromConfigKey(const string& instrumentTypeName, uint32 totemCategoryID)
{
    if (instrumentTypeName == "Wind")
        ConfigSystemInstrumentTotemCategoryIDWind = totemCategoryID;
    else if (instrumentTypeName == "String")
        ConfigSystemInstrumentTotemCategoryIDString = totemCategoryID;
    else if (instrumentTypeName == "Brass")
        ConfigSystemInstrumentTotemCategoryIDBrass = totemCategoryID;
    else if (instrumentTypeName == "Percussion")
        ConfigSystemInstrumentTotemCategoryIDPercussion = totemCategoryID;
    else if (instrumentTypeName == "All")
        ConfigSystemInstrumentTotemCategoryIDAll = totemCategoryID;
    else
        LOG_ERROR("module.EverQuest", "EverQuest: Unknown instrument type '{}' in mod_everquest_systemconfigs", instrumentTypeName);
}

// The instrument types an item plays, or 0 when it is not an instrument.  Only the instrument categories count, since tradeskill tools carry a totem category too
uint8 EverQuestMod::GetInstrumentMaskForItem(Item* item)
{
    if (item == nullptr)
        return 0;
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (itemTemplate == nullptr || itemTemplate->TotemCategory == 0)
        return 0;
    uint32 totemCategoryID = itemTemplate->TotemCategory;
    if (totemCategoryID == ConfigSystemInstrumentTotemCategoryIDAll)
        return EQ_BARDINSTRUMENTMASK_ALL;
    if (totemCategoryID == ConfigSystemInstrumentTotemCategoryIDWind)
        return EQ_BARDINSTRUMENTMASK_WIND;
    if (totemCategoryID == ConfigSystemInstrumentTotemCategoryIDString)
        return EQ_BARDINSTRUMENTMASK_STRING;
    if (totemCategoryID == ConfigSystemInstrumentTotemCategoryIDBrass)
        return EQ_BARDINSTRUMENTMASK_BRASS;
    if (totemCategoryID == ConfigSystemInstrumentTotemCategoryIDPercussion)
        return EQ_BARDINSTRUMENTMASK_PERCUSSION;
    return 0;
}

// The instrument types a bard may play while an instrument sits in the ranged slot: its own type plus those of any instrument held in either hand.
// 0 means no instrument is in the ranged slot, so nothing is restricted
uint8 EverQuestMod::GetRangedSlotRestrictedInstrumentMaskForPlayer(Player* player)
{
    if (player == nullptr)
        return 0;
    uint8 allowedInstrumentMask = GetInstrumentMaskForItem(player->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED));
    if (allowedInstrumentMask == 0)
        return 0;
    allowedInstrumentMask |= GetInstrumentMaskForItem(player->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND));
    allowedInstrumentMask |= GetInstrumentMaskForItem(player->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND));
    return allowedInstrumentMask;
}

bool EverQuestMod::IsBardSongPlayableWithInstrumentMask(uint32 spellID, uint8 allowedInstrumentMask)
{
    if (allowedInstrumentMask == 0 || allowedInstrumentMask == EQ_BARDINSTRUMENTMASK_ALL)
        return true;

    // Sung songs use no instrument, so any instrument leaves them alone
    switch (GetSpellDataForSpellID(spellID).FocusBoostType)
    {
        case EQ_SPELLFOCUSBOOSTTYPE_BARDWIND:       return (allowedInstrumentMask & EQ_BARDINSTRUMENTMASK_WIND) != 0;
        case EQ_SPELLFOCUSBOOSTTYPE_BARDSTRINGED:   return (allowedInstrumentMask & EQ_BARDINSTRUMENTMASK_STRING) != 0;
        case EQ_SPELLFOCUSBOOSTTYPE_BARDBRASS:      return (allowedInstrumentMask & EQ_BARDINSTRUMENTMASK_BRASS) != 0;
        case EQ_SPELLFOCUSBOOSTTYPE_BARDPERCUSSION: return (allowedInstrumentMask & EQ_BARDINSTRUMENTMASK_PERCUSSION) != 0;
        default:                                    return true;
    }
}

bool EverQuestMod::IsBardSongBlockedByRangedSlotInstrumentForPlayer(Player* player, uint32 spellID)
{
    return IsBardSongPlayableWithInstrumentMask(spellID, GetRangedSlotRestrictedInstrumentMaskForPlayer(player)) == false;
}

// A bard with an instrument in the ranged slot only plays songs of that instrument type, of an instrument held in hand, or sung ones
bool EverQuestMod::HandleBardSongRangedSlotInstrumentOnCheckCast(Player* player, Spell* spell, SpellCastResult& result)
{
    if (player == nullptr || spell == nullptr || spell->GetSpellInfo() == nullptr)
        return false;
    uint8 allowedInstrumentMask = GetRangedSlotRestrictedInstrumentMaskForPlayer(player);
    if (allowedInstrumentMask == 0)
        return false;
    uint32 spellID = spell->GetSpellInfo()->Id;

    // A running song is always held to the rule.  A song with nothing to keep running (Denon's Dissension) is only stopped as the bard's own cast, since the pulses
    // of a running song and the spells an item casts carry an instrument type too
    if (IsSpellAnEQBardSong(spellID) == false && (spell->IsTriggered() == true || spell->m_CastItem != nullptr))
        return false;
    if (IsBardSongPlayableWithInstrumentMask(spellID, allowedInstrumentMask) == true)
        return false;

    if (spell->IsMWDryCheck() == true) // CoH-Q3
        LogQuietSpellCheck(player, spellID, "the instrument in the ranged slot allows only songs of its own type, of an instrument in hand, and sung ones");
    else
        ChatHandler(player->GetSession()).PSendSysMessage("The instrument in your ranged slot only lets you play songs of its own instrument type, of an instrument in your hands, and sung ones.");
    // CUSTOM_ERROR with custom id 0, not DONT_REPORT: the client clears its start recovery lockout for every reason but DONT_REPORT, and id 0 has no client text
    // (never add SPELL_FAILED_CUSTOM_ERROR_0 to GlobalStrings.lua), so the chat line stays the only message.  A song's triggered pulses still go back quiet (the core
    // turns a TRIGGERED_DONT_REPORT_CAST_ERROR cast's result into DONT_REPORT)
    result = SPELL_FAILED_CUSTOM_ERROR;
    return true;
}

bool EverQuestBardSongInstrumentRecheckEvent::Execute(uint64 /*eventTime*/, uint32 /*diff*/)
{
    if (Owner->IsInWorld() == true)
        EverQuest->CancelBardSongsBlockedByRangedSlotInstrumentForPlayer(Owner);
    return true;
}

// Ends every running song the instruments in the ranged slot and hands do not allow
void EverQuestMod::CancelBardSongsBlockedByRangedSlotInstrumentForPlayer(Player* player)
{
    uint8 allowedInstrumentMask = GetRangedSlotRestrictedInstrumentMaskForPlayer(player);
    if (allowedInstrumentMask == 0 || allowedInstrumentMask == EQ_BARDINSTRUMENTMASK_ALL)
        return;

    // Removing an aura invalidates the aura map iterators, so the songs get identified before any of them are taken off
    vector<uint32> blockedSongSpellIDs;
    for (auto const& ownedAuraIter : player->GetOwnedAuras())
    {
        if (IsSpellAnEQBardSong(ownedAuraIter.first) == false)
            continue;
        if (IsBardSongPlayableWithInstrumentMask(ownedAuraIter.first, allowedInstrumentMask) == true)
            continue;
        if (std::find(blockedSongSpellIDs.begin(), blockedSongSpellIDs.end(), ownedAuraIter.first) == blockedSongSpellIDs.end())
            blockedSongSpellIDs.push_back(ownedAuraIter.first);
    }
    if (blockedSongSpellIDs.empty() == true)
        return;
    for (uint32 blockedSongSpellID : blockedSongSpellIDs)
        player->RemoveAurasDueToSpell(blockedSongSpellID);
    if (player->IsInWorld() == true)
        ChatHandler(player->GetSession()).PSendSysMessage("The instrument in your ranged slot ends your songs that it and the instruments in your hands cannot play.");
}

uint32 EverQuestMod::GetEQCharmEffectMask(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return 0;
    if (spellInfo->World != MW_WORLD_NORRATH)
        return 0;

    // Bard charm songs land their charm through the song's tick spell
    if (IsSpellAnEQSpell(spellInfo->Id) == false && BardSongTickSpellIDs.find(spellInfo->Id) == BardSongTickSpellIDs.end())
        return 0;
    uint32 charmEffectMask = 0;
    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        if (spellInfo->Effects[i].IsAura(SPELL_AURA_MOD_CHARM) == true || spellInfo->Effects[i].IsAura(SPELL_AURA_AOE_CHARM) == true)
            charmEffectMask |= (1u << i);
    return charmEffectMask;
}

bool EverQuestMod::IsEQCharmBlockedInPvP(SpellInfo const* spellInfo, Unit* target, Unit* caster)
{
    // EverQuest charms never take hold of a player (or a player's pet) when anything a player controls casts them
    if (ConfigSpellPvPEQCharmImmunityEnabled == false)
        return false;
    if (spellInfo == nullptr || target == nullptr || caster == nullptr || caster == target)
        return false;
    if (GetEQCharmEffectMask(spellInfo) == 0)
        return false;
    return IsPvPCrowdControlDurationCappedForTarget(target, caster);
}

uint32 EverQuestMod::GetPvPEQCharmImmuneEffectMaskForTarget(Spell* spell, Unit* target)
{
    if (spell == nullptr || target == nullptr)
        return 0;

    // A chained charm is cast by the unit it lands on, so the player behind it is the original caster
    Unit* caster = spell->GetOriginalCaster();
    if (caster == nullptr)
        caster = spell->GetCaster()->ToUnit();
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (IsEQCharmBlockedInPvP(spellInfo, target, caster) == false)
        return 0;
    return GetEQCharmEffectMask(spellInfo);
}

bool EverQuestMod::IsPvPEQCharmAuraApplication(Unit* target, Aura* aura)
{
    // Catches a charm added without a spell (aura linked chains), which the effect strip before landing never sees
    if (target == nullptr || aura == nullptr)
        return false;
    SpellInfo const* spellInfo = aura->GetSpellInfo();
    if (IsEQCharmBlockedInPvP(spellInfo, target, aura->GetCaster()) == false)
        return false;
    AuraApplication const* auraApplication = aura->GetApplicationOfTarget(target->GetGUID());
    if (auraApplication == nullptr)
        return false;
    return (auraApplication->GetEffectMask() & GetEQCharmEffectMask(spellInfo)) != 0;
}

bool EverQuestMod::WouldAssistFlagUnflaggedPlayerForPvP(Player* caster, Unit* target)
{
    if (ConfigSpellUnflaggedCasterSkipsPvPAlliesEnabled == false)
        return false;
    if (caster == nullptr || target == nullptr || target == caster)
        return false;
    if (caster->IsPvP() == true)
        return false;
    if (target->GetOwnerGUID() == caster->GetGUID())
        return false;
    if (caster->IsFriendlyTo(target) == false)
        return false;
    return target->IsPvP() == true || target->HasUnitState(UNIT_STATE_ATTACK_PLAYER) == true;
}

bool EverQuestMod::IsFriendlySpellTargetSkippedToAvoidPvPFlag(Spell* spell, Unit* target)
{
    if (ConfigSpellUnflaggedCasterSkipsPvPAlliesEnabled == false)
        return false;
    if (spell == nullptr || target == nullptr)
        return false;
    Player* caster = spell->GetCaster()->ToPlayer();
    if (caster == nullptr)
        return false;
    SpellInfo const* spellInfo = spell->GetSpellInfo();
    if (spellInfo == nullptr || spellInfo->World != MW_WORLD_NORRATH)
        return false;
    if (IsSpellAnEQSpell(spellInfo->Id) == false && BardSongTickSpellIDs.find(spellInfo->Id) == BardSongTickSpellIDs.end())
        return false;
    if (spell->m_targets.GetUnitTargetGUID() == target->GetGUID())
        return false;
    return WouldAssistFlagUnflaggedPlayerForPvP(caster, target);
}

bool EverQuestMod::IsSummonPlayerSpellBlockedByTarget(uint32 spellID, Unit* target, Unit* caster)
{
    if (caster == nullptr || caster->IsPlayer() == false)
        return false;
    if (IsSpellIDAnEQSpellID(spellID) == false)
        return false;

    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellID);
    if (spellInfo == nullptr)
        return false;
    if (spellInfo->Effects[EFFECT_0].Effect != SPELL_EFFECT_DUMMY)
        return false;
    if (spellInfo->Effects[EFFECT_0].MiscValue != EQ_SPELLDUMMYTYPE_SUMMONPC)
        return false;

    // A non-player was picked on purpose, which never works regardless of where it stands
    if (target != nullptr && target != caster && target->IsPlayer() == false)
        return true;

    Player* targetPlayer = ResolveSummonPlayerTarget(caster->ToPlayer(), target);
    return targetPlayer == nullptr || targetPlayer == caster;
}

bool EverQuestMod::IsSummonPlayerSpell(SpellInfo const* spellInfo)
{
    if (spellInfo == nullptr)
        return false;

    // Converted EQ summons (Call of the Hero and friends) run through the mod's own dummy effect
    if (spellInfo->World == MW_WORLD_NORRATH && spellInfo->Effects[EFFECT_0].Effect == SPELL_EFFECT_DUMMY && spellInfo->Effects[EFFECT_0].MiscValue == EQ_SPELLDUMMYTYPE_SUMMONPC)
        return true;

    // WoW's own summons (Ritual of Summoning) use the core effect
    for (uint8 effectIndex = EFFECT_0; effectIndex < MAX_SPELL_EFFECTS; effectIndex++)
        if (spellInfo->Effects[effectIndex].Effect == SPELL_EFFECT_SUMMON_PLAYER)
            return true;
    return false;
}

bool EverQuestMod::IsSummonPlayerSpellBlockedByRequiredKey(SpellInfo const* spellInfo, Unit* target, Unit* caster, std::string& outDeniedMessage)
{
    outDeniedMessage.clear();
    if (caster == nullptr || caster->IsPlayer() == false)
        return false;
    if (IsSummonPlayerSpell(spellInfo) == false)
        return false;

    // A summon lands where the caster stands, so the caster's zone is what the target needs the key for
    uint32 requiredKeyItemID = GetRequiredKeyItemIDForMap(caster->GetMapId());
    if (requiredKeyItemID == 0)
        return false;

    // The core resolves a summon's victim off the caster's selection rather than the spell targets, so both are consulted
    Player* targetPlayer = (target != nullptr && target != caster) ? target->ToPlayer() : nullptr;
    if (targetPlayer == nullptr)
        targetPlayer = ObjectAccessor::FindPlayer(caster->ToPlayer()->GetTarget());
    if (targetPlayer == nullptr || targetPlayer == caster)
        return false;

    // A target on another map belongs to another map thread, so its inventory cannot be read from here.  The teleport gate in OnPlayerBeforeTeleport runs the same key check on the target's own thread and still turns them away
    if (targetPlayer->FindMap() != caster->FindMap())
        return false;
    if (DoesPlayerHaveRequiredKeyForMap(targetPlayer, caster->GetMapId()) == true)
        return false;

    outDeniedMessage = Acore::StringFormat("{} cannot be brought into {}, as they do not carry {}.", targetPlayer->GetName(),
        GetZoneNameForMap(caster->GetMapId()), GetRequiredKeyItemName(requiredKeyItemID));
    return true;
}

Player* EverQuestMod::ResolveSummonPlayerTarget(Player* caster, Unit* target)
{
    if (caster == nullptr)
        return nullptr;

    if (target != nullptr && target != caster)
        return target->ToPlayer();

    if (ConfigSpellSummonPlayerAcrossZones == false)
        return nullptr;

    ObjectGuid selectionGUID = caster->GetTarget();
    if (selectionGUID.IsEmpty() == true || selectionGUID.IsPlayer() == false || selectionGUID == caster->GetGUID())
        return nullptr;
    return ObjectAccessor::FindPlayer(selectionGUID);
}

void EverQuestMod::SendSummonRequestToPlayer(Player* targetPlayer, ObjectGuid summonerGUID, uint32 summonerZoneID, uint32 mapID, float x, float y, float z)
{
    targetPlayer->SetSummonPoint(mapID, x, y, z);

    WorldPacket data(SMSG_SUMMON_REQUEST, 8 + 4 + 4);
    data << summonerGUID;                                       // Summoner
    data << uint32(summonerZoneID);                             // Summoner's zone
    data << uint32(MAX_PLAYER_SUMMON_DELAY * IN_MILLISECONDS);  // Auto-decline delay
    targetPlayer->SendDirectMessage(&data);
}

void EverQuestMod::QueueCrossZoneSummonRequest(Player* caster, Player* targetPlayer)
{
    EverQuestPendingSummonRequest request;
    request.CasterGUID = caster->GetGUID();
    request.CasterName = caster->GetName();
    request.MapID = caster->GetMapId();
    request.ZoneID = caster->GetZoneId();
    caster->GetPosition(request.X, request.Y, request.Z);

    ObjectGuid targetPlayerGUID = targetPlayer->GetGUID();
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        PendingSummonRequestByTargetPlayerGUID[targetPlayerGUID] = request;
    }

    ChatHandler(caster->GetSession()).PSendSysMessage("You open a mystic portal for {}.", targetPlayer->GetName());
}

void EverQuestMod::ConsumePendingSummonRequest(Player* player)
{
    if (player == nullptr || player->GetSession() == nullptr)
        return;

    EverQuestPendingSummonRequest request;
    {
        std::lock_guard<std::mutex> lock(RuntimeStateMutex);
        if (PendingSummonRequestByTargetPlayerGUID.empty() == true)
            return;
        auto pendingIter = PendingSummonRequestByTargetPlayerGUID.find(player->GetGUID());
        if (pendingIter == PendingSummonRequestByTargetPlayerGUID.end())
            return;
        request = pendingIter->second;
        PendingSummonRequestByTargetPlayerGUID.erase(pendingIter);
    }

    if (player->IsInWorld() == false || player->IsAlive() == false)
        return;
    if (player->InBattleground() == true || player->InArena() == true)
        return;
    if (player->GetSummonExpireTimer() > GameTime::GetGameTime().count())
        return;

    SendSummonRequestToPlayer(player, request.CasterGUID, request.ZoneID, request.MapID, request.X, request.Y, request.Z);
    ChatHandler(player->GetSession()).PSendSysMessage("{} beckons you through a mystic portal.", request.CasterName);
}

void EverQuestMod::ClearPendingSummonRequestForPlayer(ObjectGuid playerGUID)
{
    std::lock_guard<std::mutex> lock(RuntimeStateMutex);
    PendingSummonRequestByTargetPlayerGUID.erase(playerGUID);
}

void EverQuestMod::ProcessSummonPlayerToCaster(Player* caster, Unit* target)
{
    if (caster == nullptr || caster->GetSession() == nullptr)
        return;

    // Players only
    if (target != nullptr && target != caster && target->IsPlayer() == false)
    {
        ChatHandler(caster->GetSession()).PSendSysMessage("This spell can only be cast on players.");
        return;
    }

    // Default no target to self
    Player* targetPlayer = ResolveSummonPlayerTarget(caster, target);
    if (targetPlayer == nullptr || targetPlayer == caster || targetPlayer->GetSession() == nullptr)
    {
        ChatHandler(caster->GetSession()).PSendSysMessage("The spell failed, as it requires another player as the target.");
        return;
    }

    if (targetPlayer->IsInWorld() == false)
    {
        ChatHandler(caster->GetSession()).PSendSysMessage("The spell failed, as the target could not be reached.");
        return;
    }

    if (caster->GetMap() == nullptr || targetPlayer->GetMap() != caster->GetMap())
    {
        if (ConfigSpellSummonPlayerAcrossZones == false)
        {
            ChatHandler(caster->GetSession()).PSendSysMessage("The spell failed, as the target is not in this zone.");
            return;
        }
        QueueCrossZoneSummonRequest(caster, targetPlayer);
        return;
    }

    if (targetPlayer->IsAlive() == false)
    {
        ChatHandler(caster->GetSession()).PSendSysMessage("The spell failed, as the target could not be reached.");
        return;
    }

    // Don't try to summon PVP
    if (targetPlayer->InBattleground() == true || targetPlayer->InArena() == true)
    {
        ChatHandler(caster->GetSession()).PSendSysMessage("The spell failed, as the target cannot be summoned from where they are.");
        return;
    }

    if (targetPlayer->GetSummonExpireTimer() > GameTime::GetGameTime().count())
    {
        ChatHandler(caster->GetSession()).PSendSysMessage("The spell failed, as the target already has a summon pending.");
        return;
    }

    float casterX = 0.0f;
    float casterY = 0.0f;
    float casterZ = 0.0f;
    caster->GetPosition(casterX, casterY, casterZ);
    SendSummonRequestToPlayer(targetPlayer, caster->GetGUID(), caster->GetZoneId(), caster->GetMapId(), casterX, casterY, casterZ);

    ChatHandler(caster->GetSession()).PSendSysMessage("You open a mystic portal for {}.", targetPlayer->GetName());
    ChatHandler(targetPlayer->GetSession()).PSendSysMessage("{} beckons you through a mystic portal.", caster->GetName());
}
