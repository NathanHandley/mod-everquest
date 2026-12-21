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

#include "CellImpl.h"
#include "Chat.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Map.h"
#include "ReputationMgr.h"
#include "ScriptMgr.h"
#include "SpellAuras.h"
#include "SpellAuraEffects.h"
#include "SpellScript.h"
#include "Unit.h"

#include "EverQuest.h"
#include "EverQuest_AltAdvancement.h"

using namespace std;

class EverQuest_BardSongAuraScript: public AuraScript
{
    PrepareAuraScript(EverQuest_BardSongAuraScript);

    bool IsUnitAnEnemyInLOS(Unit* caster, Unit* target)
    {
        if (target == nullptr)
            return false;
        Player* player = caster->ToPlayer();
        if (target->IsAlive() == false || target == caster || caster->IsWithinLOSInMap(target) == false)
            return false;
        if (!caster->IsValidAttackTarget(target))
            return false;

        uint32 factionTemplateId = target->GetFaction();
        FactionTemplateEntry const* ftEntry = sFactionTemplateStore.LookupEntry(factionTemplateId);
        if (ftEntry == nullptr)
            return true;

        // The parent faction can be absent from Faction.dbc (faction 0 or trimmed rows), treat that like no-reputation
        FactionEntry const* fEntry = sFactionStore.LookupEntry(ftEntry->faction);
        if (fEntry == nullptr || fEntry->reputationListID == -1)
            return true;
        if (player->GetReputationMgr().IsAtWar(fEntry->ID) == true || player->GetReputationRank(fEntry->ID) <= REP_HOSTILE)
            return true;
        return false;
    }

    bool IsUnitAFriendlyInLOS(Unit* caster, Unit* target)
    {
        if (target == nullptr)
            return false;
        Player* player = caster->ToPlayer();
        if (caster == target)
            return true;
        if (target->IsAlive() == false || caster->IsWithinLOSInMap(target) == false)
            return false;
        if (caster->IsValidAttackTarget(target) == false)
            return true;

        uint32 factionTemplateId = target->GetFaction();
        FactionTemplateEntry const* ftEntry = sFactionTemplateStore.LookupEntry(factionTemplateId);
        if (ftEntry == nullptr)
        {
            if (caster->IsValidAttackTarget(target) == true)
                return false;
            else
                return true;
        }

        // The parent faction can be absent from Faction.dbc (faction 0 or trimmed rows), treat that like no-reputation
        FactionEntry const* fEntry = sFactionStore.LookupEntry(ftEntry->faction);
        if (fEntry == nullptr || fEntry->reputationListID == -1)
        {
            if (caster->IsValidAttackTarget(target) == true)
                return false;
            else
                return true;
        }
        if (player->GetReputationMgr().IsAtWar(fEntry->ID) == false || player->GetReputationRank(fEntry->ID) > REP_HOSTILE)
            return true;
        return false;
    }

    bool IsUnitAPetOfPlayerOrGroupMember(Player* player, Group* group, Unit* target)
    {
        // Only summoned and tamed pets share in a group song, so a charmed creature (or a pet someone other than its owner has taken control of) is left out
        if (target->IsPet() == false)
            return false;
        ObjectGuid ownerGUID = target->GetOwnerGUID();
        if (ownerGUID.IsPlayer() == false)
            return false;
        if (target->IsCharmed() == true && target->GetCharmerGUID() != ownerGUID)
            return false;
        if (ownerGUID == player->GetGUID())
            return true;
        return group != nullptr && group->IsMember(ownerGUID) == true;
    }

    list<Unit*> GetTargets(Unit* caster, int bardTargetType, uint32 radius)
    {
        Player* player = caster->ToPlayer();
        std::list<Unit*> validTargets;

        // Do self and single target first since they are faster
        if (bardTargetType == EQ_BARDSONGAURATARGET_SELF)
        {
            validTargets.push_back(caster);
            return validTargets;
        }
        else if (bardTargetType == EQ_BARDSONGAURATARGET_ANY)
        {
            Unit* currentTarget = player->GetSelectedUnit();
            if (currentTarget == nullptr)
                return validTargets;
            if (currentTarget == caster)
                validTargets.push_back(caster);
            else if (IsUnitAnEnemyInLOS(caster, currentTarget) == true)
                validTargets.push_back(currentTarget);
            else if (IsUnitAFriendlyInLOS(caster, currentTarget) == true)
                validTargets.push_back(currentTarget);
            return validTargets;
        }
        else if (bardTargetType == EQ_BARDSONGAURATARGET_ENEMYSINGLE)
        {
            Unit* currentTarget = player->GetSelectedUnit();
            if (currentTarget == nullptr)
                return validTargets;
            if (IsUnitAnEnemyInLOS(caster, currentTarget) == true)
                validTargets.push_back(currentTarget);
            return validTargets;
        }
        else if (bardTargetType == EQ_BARDSONGAURATARGET_FRIENDLYSINGLE)
        {
            Unit* currentTarget = player->GetSelectedUnit();
            if (currentTarget == nullptr)
                return validTargets;
            if (IsUnitAFriendlyInLOS(caster, currentTarget) == true)
                validTargets.push_back(currentTarget);
            return validTargets;
        }

        // Do large groups otherwise and every cell the radius reaches is searched not just the one the bard stands in
        std::list<Unit*> targetCandidates;
        Acore::AnyUnitInObjectRangeCheck u_check(caster, radius);
        Acore::UnitListSearcher<Acore::AnyUnitInObjectRangeCheck> searcher(caster, targetCandidates, u_check);
        Cell::VisitObjects(caster, searcher, radius);
        if (bardTargetType == EQ_BARDSONGAURATARGET_FRIENDLYPARTY)
        {
            // Always include self
            if (caster->IsAlive())
                validTargets.push_back(caster);

            // The bard's own pet is sung to even without a group, and the pets of party members are sung to along with them
            Group* group = player->GetGroup();
            for (Unit* target : targetCandidates)
            {
                if (!target->IsAlive() || target == caster)
                    continue;

                if (target->IsPlayer())
                {
                    if (!group)
                        continue;
                    Player* targetPlayer = target->ToPlayer();
                    if (!group->SameSubGroup(player->GetGUID(), targetPlayer->GetGUID()) && !group->IsMember(targetPlayer->GetGUID()))
                        continue;
                }
                else if (IsUnitAPetOfPlayerOrGroupMember(player, group, target) == false)
                    continue;

                if (!caster->IsWithinLOSInMap(target))
                    continue;
                validTargets.push_back(target);
            }
        }
        else if (bardTargetType == EQ_BARDSONGAURATARGET_ENEMYAREA)
        {
            for (Unit* target : targetCandidates)
            {
                if (IsUnitAnEnemyInLOS(caster, target) == true)
                    validTargets.push_back(target);
            }
        }
        return validTargets;
    }

    void HandlePeriodic(AuraEffect const* aurEff)
    {
        if (EverQuest->IsEnabled == false)
            return;

        Unit* caster = GetCaster();
        if (caster == nullptr)
            return;

        // An instrument can leave the hands without an unequip (a two-hander pushing the off hand into the bags, a held item destroyed), so every pulse re-checks
        // the song against the instrument in the ranged slot and the hands
        if (caster->IsPlayer() == true && GetUnitOwner() == caster && EverQuest->IsBardSongBlockedByRangedSlotInstrumentForPlayer(caster->ToPlayer(), GetId()) == true)
        {
            ChatHandler(caster->ToPlayer()->GetSession()).PSendSysMessage("The instrument in your ranged slot ends your songs that it and the instruments in your hands cannot play.");
            Remove();
            return;
        }

        // Don't allow pulsing bard songs during feign death
        if (caster->HasAuraType(SPELL_AURA_FEIGN_DEATH))
            return;

        CastTriggerSpellOnTargets(caster, aurEff);
    }

    void CastTriggerSpellOnTargets(Unit* caster, AuraEffect const* aurEff)
    {
        if (!caster->IsPlayer())
            return;
        if (aurEff == nullptr)
            return;

        int targetType = 0;
        switch (aurEff->GetMiscValue())
        {
        case EQ_SPELLDUMMYTYPE_BARDSONGENEMYAREA:       targetType = EQ_BARDSONGAURATARGET_ENEMYAREA;       break;
        case EQ_SPELLDUMMYTYPE_BARDSONGFRIENDLYPARTY:   targetType = EQ_BARDSONGAURATARGET_FRIENDLYPARTY;   break;
        case EQ_SPELLDUMMYTYPE_BARDSONGSELF:            targetType = EQ_BARDSONGAURATARGET_SELF;            break;
        case EQ_SPELLDUMMYTYPE_BARDSONGENEMYSINGLE:     targetType = EQ_BARDSONGAURATARGET_ENEMYSINGLE;     break;
        case EQ_SPELLDUMMYTYPE_BARDSONGFRIENDLYSINGLE:  targetType = EQ_BARDSONGAURATARGET_FRIENDLYSINGLE;  break;
        case EQ_SPELLDUMMYTYPE_BARDSONGANY:             targetType = EQ_BARDSONGAURATARGET_ANY;             break;
        default:
        {
            LOG_ERROR("module.EverQuest", "EverQuest_BardSongAuraScript::CastTriggerSpellOnTargets failure, unhandled EQ_SPELLDUMMYTYPE_ of {}", aurEff->GetMiscValue());
            return;
        }
        }

        // Get spell details
        uint32 spellID = GetId();
        EverQuestSpell curSpell = EverQuest->GetSpellDataForSpellID(spellID);
        if (curSpell.SpellID == 0)
        {
            LOG_ERROR("module.EverQuest", "EverQuest_BardSongAuraScript::CastTriggerSpellOnTargets failure, as spellID {} had no definition in the database", spellID);
            return;
        }

        // Grab valid targets
        uint32 radius = EverQuestAA->GetAASongRadius(caster, curSpell.PeriodicAuraSpellRadius);   // 34-A5 group D: Extended Notes
        list<Unit*> validTargets = GetTargets(caster, targetType, radius);
        uint32 effectSpellID = curSpell.PeriodicAuraSpellID;

        // Cast the spell
        for (Unit* target : validTargets)
        {
            // Party members are picked by the song, not the bard, and each pulse is aimed straight at them
            if (targetType == EQ_BARDSONGAURATARGET_FRIENDLYPARTY && EverQuest->WouldAssistFlagUnflaggedPlayerForPvP(caster->ToPlayer(), target) == true)
                continue;

            // Allow proper refresh behavior, even across two bards.  Only the copy left by a bard who is gone comes off, since damage songs keep a copy per bard
            Aura* existingAura = target->GetOwnedAura(effectSpellID);
            if (existingAura != nullptr && existingAura->GetCasterGUID() != caster->GetGUID() && existingAura->GetCaster() == nullptr)
                target->RemoveOwnedAura(existingAura);
            caster->CastSpell(target, effectSpellID, true);
        }
    }

    void Register() override
    {
        OnEffectPeriodic += AuraEffectPeriodicFn(EverQuest_BardSongAuraScript::HandlePeriodic, EFFECT_0, SPELL_AURA_PERIODIC_DUMMY);
    }
};

void AddEverQuestBardSongAuraScripts()
{
    RegisterSpellScript(EverQuest_BardSongAuraScript);
}
