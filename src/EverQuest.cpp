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

// TODO: Seriously this is getting too big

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
#include "EverQuest_MetaMechanics.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <thread>

using namespace std;

EverQuestMod::EverQuestMod() :
    IsEnabled(true),
    ConfigWorldScale(1),
    ConfigBardMaxConcurrentSongs(1),
    ConfigSpellBuffLevelRestrictionsEnabled(false),
    ConfigSystemMapDBCIDMin(0),
    ConfigSystemMapDBCIDMax(0),
    ConfigSystemSpellDBCIDMin(0),
    ConfigSystemSpellDBCIDMax(0),
    ConfigSystemQuestSQLIDMin(0),
    ConfigSystemQuestSQLIDMax(0),
    ConfigSystemCreatureTemplateIDMin(0),
    ConfigSystemCreatureTemplateIDMax(0),
    ConfigDeathKnightsStartLikeOtherClasses(false),
    ConfigSystemInvisVsUndeadDetectSpellID(0),
    ConfigSystemInvisVsAnimalsDetectSpellID(0),
    ConfigSystemResistAdjustmentSpellID(0),
    ConfigSystemBlindWanderSpellID(0),
    ConfigSystemRoguePoisonMarkerSpellID(0),
    ConfigSystemLegacyAchievementID(0),
    ConfigSystemItemTemplateIDMin(0),
    ConfigSystemItemTemplateIDMax(0),
    ConfigSystemAdventurerAchievementID(0),
    ConfigSystemAdventurerAuraSpellID(0),
    ConfigSystemMentorshipMentorAuraSpellID(0),
    ConfigSystemMentorshipApprenticeAuraSpellID(0),
    ConfigSystemHearthstoneTetherSpellID(0),
    ConfigSystemPriestOfDiscordPortalCooldownSpellID(0),
    ConfigSystemFactionGoodClassMask(0),
    ConfigSystemFactionEvilClassMask(0),
    ConfigSystemFactionGoodRaceMask(0),
    ConfigSystemFactionEvilRaceMask(0),
    ConfigMapRestrictPlayersToNorrath(false),
    ConfigMapMaxExpansionID(-1),
    ConfigMapRestrictedMapCheckIntervalInSeconds(300),
    ConfigQuestGrantExpOnRepeatCompletion(true),
    ConfigExpLossOnDeathEnabled(true),
    ConfigExpLossOnDeathMinLevel(5),
    ConfigExpLossOnDeathLossPercent(10),
    ConfigExpLossOnDeathAddLostExpToRestExp(true),
    ConfigExpLossOnDeathResurrectRestorePercent(90.0f),
    ConfigExpLossOnDeathKeepTalentPoints(true),
    ConfigAlternateGroupExperienceFormulaEnabled(false),
    ConfigAlternateGroupExperienceAddPercentPerAddedMember(20.0f),
    ConfigMentorshipEnabled(false),
    ConfigMentorshipMinLevelGap(3),
    ConfigMentorshipRequestTimeoutInSec(30),
    ConfigSpellDisableStackingOfSameDOT(false),
    ConfigSpellCrowdControlLevelRestrictionsEnabled(true),
    ConfigSpellHasteCapEnabled(true),
    ConfigSpellHasteCapPercent(50.0f),
    ConfigSpellHasteCapMod(0.5f),
    ConfigSpellAttackPowerHighestOnlyEnabled(true),
    ConfigSpellSlowsWeakerOnBossesEnabled(true),
    ConfigSpellBossInterruptImmunityEnabled(true),
    ConfigSpellBossSilenceImmunityEnabled(true),
    ConfigSpellCreatureWoWStunImmunityEnabled(true),
    ConfigSpellCreatureBanishEnabled(false),
    ConfigSpellBardFearDiminishingReturnsEnabled(true),
    ConfigSpellBardFearDiminishingReturnsResetTimeInMS(15000),
    ConfigSpellPvPChainedCrowdControlDiminishingReturnsEnabled(true),
    ConfigSpellPvPCrowdControlMaxDurationInMS(10000),
    ConfigSpellFearBreakCheckChance(75),
    ConfigSpellBlindBreakCheckChance(75),
    ConfigSpellEQResistRollEnabled(true),
    ConfigSpellCreatureLossOfControlPlayerImmunityMultiplier(4.0f),
    ConfigSpellPvPSnareDiminishingReturnsEnabled(true),
    ConfigSpellPvPSilenceCancelsBardSongsEnabled(true),
    ConfigSpellPvPEQCharmImmunityEnabled(true),
    ConfigSpellUnflaggedCasterSkipsPvPAlliesEnabled(true),
    ConfigSpellNoSwingTimerResetForEQSpells(true),
    ConfigSpellNoSwingTimerResetForWoWSpells(false),
    ConfigSpellMovementCastSnareEnabled(true),
    ConfigSpellMovementCastJumpCancelEnabled(true),
    ConfigCombatSkillsDisableBashKickStunOnPlayers(false),
    ConfigCombatSkillsDisabledBashKickStunInterruptsPlayerCast(true),
    ConfigEvadeEnabled(true),
    ConfigEvadeUnreachableSeconds(10.0f),
    ConfigEvadeUnstickStallSeconds(3.0f),
    ConfigEvadeUnstickSettleSeconds(1.0f),
    ConfigEvadeUnstickMoveThreshold(3.0f),
    ConfigEvadeUnstickMaxAttempts(3),
    ConfigEvadeUnstickStepPercent(25),
    ConfigEvadeNonEQMapLeashRadius(30.0f),
    ConfigCharmCreatureCharmLimitsEnabled(true),
    ConfigCharmUncharmedPlayerCheckRadius(100.0f),
    ConfigCreatureEmotesEnabled(true),
    ConfigCreatureEmotesAmbientEnabled(true),
    ConfigCreatureWornEffectsHideAuraIcons(true),
    ConfigCreatureWorldBossHealthMultiplier(2.5f),
    ConfigCreatureWorldBossDamageMultiplier(1.5f),
    ConfigCreatureWorldBossLootMultiplier(2),
    ConfigCreatureWorldBossKillAnnouncementEnabled(true),
    ConfigIllusionGearRefreshTimeInMS(1000),
    ConfigShowClassMessageOnLogin(true),
    ConfigPlayerLevelCap(0),
    ConfigExperienceBurningCrusadeBaseCreatureLevel(0),
    ConfigExperienceNorthrendBaseCreatureLevel(0),
    ConfigPlayerAddHearthstoneToNewCharacters(true),
    ConfigPlayerAddMasterTotemToShamans(true),
    ConfigPlayerAddRacialGuiseItemOnLogin(true),
    ConfigPlayerAddClassStartItems(true),
    ConfigAchievementAdventurerLevel(50),
    ConfigTrackingEnabled(true),
    ConfigTrackingRangerYardsPerLevel(20.0f),
    ConfigTrackingDruidYardsPerLevel(15.0f),
    ConfigTrackingBardYardsPerLevel(10.0f),
    ConfigTrackingRangerMaxRange(600.0f),
    ConfigTrackingDruidMaxRange(300.0f),
    ConfigTrackingBardMaxRange(180.0f),
    ConfigTrackingMaxResults(0),
    ConfigTrackingPulseIntervalInMS(5000),
    ConfigGroupZoneWideLootAndExperienceEnabled(true),
    IllusionMaxFaceIndex(0)
{
}

EverQuestMod::~EverQuestMod()
{

}

bool EverQuestMod::LoadConfigurationSystemDataFromDB()
{
    // Fail if no config table even exists
    QueryResult configTableExistsQueryResult = WorldDatabase.Query("SELECT EXISTS (SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'mod_everquest_systemconfigs') AS table_exists;");
    if (!configTableExistsQueryResult)
        return false;
    else
    {
        Field* fields = configTableExistsQueryResult->Fetch();
        int value = fields[0].Get<int>();
        if (value != 1)
            return false;
    }

    QueryResult configValuesQueryResult = WorldDatabase.Query("SELECT `Key`, `Value` FROM `mod_everquest_systemconfigs`;");
    int configModVersion = 0;
    if (configValuesQueryResult)
    {
        do
        {
            // Pull the data out and assign to configs
            Field* fields = configValuesQueryResult->Fetch();
            string key = fields[0].Get<string>();
            string value = fields[1].Get<string>();
            if (key == "ModVersion")
                configModVersion = atoi(value.c_str());
            else if (key == "BardMaxConcurrentSongs")
                ConfigBardMaxConcurrentSongs = (uint32)atoi(value.c_str());
            else if (key == "BuffLevelRestrictionsEnabled")
                ConfigSpellBuffLevelRestrictionsEnabled = value == "1" ? true : false;
            else if (key == "CreatureTemplateIDMin")
                ConfigSystemCreatureTemplateIDMin = (uint32)atoi(value.c_str());
            else if (key == "CreatureTemplateIDMax")
                ConfigSystemCreatureTemplateIDMax = (uint32)atoi(value.c_str());
            else if (key == "DazeEnabledInEQZones")
                ConfigDazeEnabledInEQZones = value == "1" ? true : false;
            else if (key == "DeathKnightsStartLikeOtherClasses")
                ConfigDeathKnightsStartLikeOtherClasses = value == "1" ? true : false;
            else if (key == "GameObjectTemplateIDMin")
                ConfigSystemGameObjectTemplateIDMin = (uint32)atoi(value.c_str());
            else if (key == "GameObjectTemplateIDMax")
                ConfigSystemGameObjectTemplateIDMax = (uint32)atoi(value.c_str());
            else if (key == "FactionGoodClassMask")
                ConfigSystemFactionGoodClassMask = (uint32)atoi(value.c_str());
            else if (key == "FactionEvilClassMask")
                ConfigSystemFactionEvilClassMask = (uint32)atoi(value.c_str());
            else if (key == "FactionGoodRaceMask")
                ConfigSystemFactionGoodRaceMask = (uint32)atoi(value.c_str());
            else if (key == "FactionEvilRaceMask")
                ConfigSystemFactionEvilRaceMask = (uint32)atoi(value.c_str());
            else if (key == "InvisVsUndeadDetectSpellID")
                ConfigSystemInvisVsUndeadDetectSpellID = (uint32)atoi(value.c_str());
            else if (key == "InvisVsAnimalsDetectSpellID")
                ConfigSystemInvisVsAnimalsDetectSpellID = (uint32)atoi(value.c_str());
            else if (key == "ItemTemplateIDMin")
                ConfigSystemItemTemplateIDMin = (uint32)atoi(value.c_str());
            else if (key == "ItemTemplateIDMax")
                ConfigSystemItemTemplateIDMax = (uint32)atoi(value.c_str());
            else if (key == "LegacyAchievementID")
                ConfigSystemLegacyAchievementID = (uint32)atoi(value.c_str());
            else if (key == "LegacyAchievementAccountCreatedBefore")
                ConfigSystemLegacyAchievementAccountCreatedBefore = value;
            else if (key == "AdventurerAchievementID")
                ConfigSystemAdventurerAchievementID = (uint32)atoi(value.c_str());
            else if (key == "AdventurerAuraSpellID")
                ConfigSystemAdventurerAuraSpellID = (uint32)atoi(value.c_str());
            else if (key == "MentorshipMentorAuraSpellID")
                ConfigSystemMentorshipMentorAuraSpellID = (uint32)atoi(value.c_str());
            else if (key == "MentorshipApprenticeAuraSpellID")
                ConfigSystemMentorshipApprenticeAuraSpellID = (uint32)atoi(value.c_str());
            else if (key == "HearthstoneTetherSpellID")
                ConfigSystemHearthstoneTetherSpellID = (uint32)atoi(value.c_str());
            else if (key == "PriestOfDiscordPortalCooldownSpellID")
                ConfigSystemPriestOfDiscordPortalCooldownSpellID = (uint32)atoi(value.c_str());
            else if (key == "ClassChangeSpellID")
                ConfigSystemClassChangeSpellID = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraEnabled")
                ConfigSystemClassAuraEnabled = atoi(value.c_str()) != 0;
            // Research 36-X2 (D1741): the two spells kept from the retired class aura rows, read by name ahead of the ClassAuraSpellID prefix.  The
            // converter's new names (T411 D1) are read too, so that rename can land in either order.  The old names still fill the class aura table
            // as well, until 36-X2 A5 removes it
            else if (key == "ClassAuraSpellIDCastSpeedHelper" || key == "CastSpeedHelperSpellID")
            {
                ConfigSystemCastSpeedHelperSpellID = (uint32)atoi(value.c_str());
                if (key.rfind("ClassAuraSpellID", 0) == 0)
                    SetClassAuraSpellIDFromConfigKey(key.substr(16), (uint32)atoi(value.c_str()));
            }
            else if (key == "ClassAuraSpellIDVahShirInstincts" || key == "RacialVahShirInstinctsSpellID")
            {
                ConfigSystemVahShirInstinctsSpellID = (uint32)atoi(value.c_str());
                if (key.rfind("ClassAuraSpellID", 0) == 0)
                    SetClassAuraSpellIDFromConfigKey(key.substr(16), (uint32)atoi(value.c_str()));
            }
            else if (key.rfind("ClassAuraSpellID", 0) == 0)
                SetClassAuraSpellIDFromConfigKey(key.substr(16), (uint32)atoi(value.c_str()));
            else if (key == "ClassAuraPrivateSpellFamilyID")
                ConfigSystemClassAuraPrivateSpellFamilyID = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraEnchanterFocusManaThresholdPercent")
                ConfigSystemClassAuraEnchanterFocusManaThresholdPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraBardInstrumentMeleeAutoAttackDamagePercent")
                ConfigSystemClassAuraBardInstrumentMeleeAutoAttackDamagePercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraMonkChiSurgeCastTimeReductionPercent")
                ConfigSystemClassAuraMonkChiSurgeCastTimeReductionPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraMonkChiSurgeMaxBaseCastTimeInMS")
                ConfigSystemClassAuraMonkChiSurgeMaxBaseCastTimeInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraMonkChiSurgeReturnInMS")
                ConfigSystemClassAuraMonkChiSurgeReturnInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraRogueLuckyStrikeCritPercent")
                ConfigSystemClassAuraRogueLuckyStrikeCritPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraRogueLuckyStrikeCooldownInMS")
                ConfigSystemClassAuraRogueLuckyStrikeCooldownInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraMonkDoubleToTripleAttackChancePercent")
                ConfigSystemClassAuraMonkDoubleToTripleAttackChancePercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraRangerCompoundInjuryDamagePercentPerStack")
                ConfigSystemClassAuraRangerCompoundInjuryDamagePercentPerStack = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraRangerFocusReactivateCooldownInMS")
                ConfigSystemClassAuraRangerFocusReactivateCooldownInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraPaladinHealSelfPercent")
                ConfigSystemClassAuraPaladinHealSelfPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraPaladinBlockDeflectionDamagePercent")
                ConfigSystemClassAuraPaladinBlockDeflectionDamagePercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraPaladinFullBlockPercent")
                ConfigSystemClassAuraPaladinFullBlockPercent = std::min<uint32>((uint32)atoi(value.c_str()), 100);
            else if (key == "ClassAuraPaladinUndeadDemonDoubleDamageChancePercent")
                ConfigSystemClassAuraPaladinUndeadDemonDoubleDamageChancePercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraWarriorRiposteChancePercent")
                ConfigSystemClassAuraWarriorRiposteChancePercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraWarriorUnrelentingAssaultStackIntervalInMS")
                ConfigSystemClassAuraWarriorUnrelentingAssaultStackIntervalInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraWizardFocusStacksLostPerMovementEvent")
                ConfigSystemClassAuraWizardFocusStacksLostPerMovementEvent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraWizardFocusMovementIntervalInMS")
                ConfigSystemClassAuraWizardFocusMovementIntervalInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraWizardFocusStillIntervalInMS")
                ConfigSystemClassAuraWizardFocusStillIntervalInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraNecromancerShadowExchangeMaxDistanceInYards")
                ConfigSystemClassAuraNecromancerShadowExchangeMaxDistanceInYards = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraMagicianDetonateSummonedPetHealthCostPercent")
                ConfigSystemClassAuraMagicianDetonateSummonedPetHealthCostPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraNecromancerMarkDirectDamagePercentPerStack")
                ConfigSystemClassAuraNecromancerMarkDirectDamagePercentPerStack = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraNecromancerMarkDotDamagePercentPerStack")
                ConfigSystemClassAuraNecromancerMarkDotDamagePercentPerStack = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraClericCadenceReductionPercent")
                ConfigSystemClassAuraClericCadenceReductionPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraClericRadianceDamagePercent")
                ConfigSystemClassAuraClericRadianceDamagePercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraClericRadianceFreeManaHealthPercent")
                ConfigSystemClassAuraClericRadianceFreeManaHealthPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraDruidDirectHealRegenPercent")
                ConfigSystemClassAuraDruidDirectHealRegenPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraDruidDirectHealRegenTickCount")
                ConfigSystemClassAuraDruidDirectHealRegenTickCount = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraDruidNaturesBalanceDamagePercentPerStack")
                ConfigSystemClassAuraDruidNaturesBalanceDamagePercentPerStack = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraDruidNaturesBalanceMinBaseCastTimeInMS")
                ConfigSystemClassAuraDruidNaturesBalanceMinBaseCastTimeInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraDruidEntangleStrikeDamageTakenPercentPerStack")
                ConfigSystemClassAuraDruidEntangleStrikeDamageTakenPercentPerStack = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraDruidEntangleStrikeBehindDamagePercentPerStack")
                ConfigSystemClassAuraDruidEntangleStrikeBehindDamagePercentPerStack = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraShamanDotExtendInMS")
                ConfigSystemClassAuraShamanDotExtendInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraShadowKnightBloodDebtDamageTakenStoredPercent")
                ConfigSystemClassAuraShadowKnightBloodDebtDamageTakenStoredPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraShadowKnightBloodDebtMaxHealthPercent")
                ConfigSystemClassAuraShadowKnightBloodDebtMaxHealthPercent = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraShadowKnightBloodDebtStoreDurationInMS")
                ConfigSystemClassAuraShadowKnightBloodDebtStoreDurationInMS = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraShadowKnightBloodDebtFullSpellVisualKitID")
                ConfigSystemClassAuraShadowKnightBloodDebtFullSpellVisualKitID = (uint32)atoi(value.c_str());
            else if (key == "ClassAuraShadowKnightFocusSpellFamilyFlag")
                ConfigSystemClassAuraShadowKnightFocusSpellFamilyFlag = (uint32)strtoul(value.c_str(), nullptr, 10);
            else if (key == "ClassAuraShadowKnightFocusCooldownFromBaseCastTimePercent")
                ConfigSystemClassAuraShadowKnightFocusCooldownFromBaseCastTimePercent = (uint32)atoi(value.c_str());
            else if (key == "RainTargetHitCap")
                ConfigRainTargetHitCap = (int32)atoi(value.c_str());
            else if (key == "RainTargetHitCapNoDirectDamage")
                ConfigRainTargetHitCapNoDirectDamage = (int32)atoi(value.c_str());
            else if (key == "SlowBossEffectivenessMod")
                ConfigSystemSlowBossEffectivenessMod = (float)atof(value.c_str());
            else if (key == "RaidBossRespawnVarianceInSec")
                ConfigSystemRaidBossRespawnVarianceInSec = (uint32)atoi(value.c_str());
            else if (key == "RaidMiniBossRespawnVarianceInSec")
                ConfigSystemRaidMiniBossRespawnVarianceInSec = (uint32)atoi(value.c_str());
            else if (key == "IntenseHealingExhaustionSpellID")
                ConfigSystemIntenseHealingExhaustionSpellID = (uint32)atoi(value.c_str());
            else if (key == "MovementCastSnareSpellID")
                ConfigSystemMovementCastSnareSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillDisarmDebuffSpellID")
                ConfigSystemCombatSkillDisarmDebuffSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillRiposteEffectSpellID")
                ConfigSystemCombatSkillRiposteEffectSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillBashSpellID")
                ConfigSystemCombatSkillBashSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillPiercingBackstabSpellID")
                ConfigSystemCombatSkillPiercingBackstabSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillPiercingBackstabFeralSpellID")
                ConfigSystemCombatSkillPiercingBackstabFeralSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillFeignDeathSpellID")
                ConfigSystemCombatSkillFeignDeathSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillMendSpellID")
                ConfigSystemCombatSkillMendSpellID = (uint32)atoi(value.c_str());
            else if (key == "CombatSkillDoubleAttackChanceScalePercent")
                ConfigSystemCombatSkillDoubleAttackChanceScalePercent = (uint32)std::max(0, atoi(value.c_str()));
            else if (key == "CombatSkillRiposteChanceScalePercent")
                ConfigSystemCombatSkillRiposteChanceScalePercent = (uint32)std::max(0, atoi(value.c_str()));
            else if (key == "CombatSkillBlockBodyChanceScalePercent")
                ConfigSystemCombatSkillBlockBodyChanceScalePercent = (uint32)std::max(0, atoi(value.c_str()));
            else if (key == "CombatSkillDisarmMinChancePercent")
                ConfigSystemCombatSkillDisarmMinChancePercent = (uint32)std::max(0, atoi(value.c_str()));
            else if (key == "CombatSkillDisarmMaxChancePercent")
                ConfigSystemCombatSkillDisarmMaxChancePercent = (uint32)std::max(0, atoi(value.c_str()));
            else if (key == "CombatSkillDisarmCreatureDamagePercent")
                ConfigSystemCombatSkillDisarmCreatureDamagePercent = (uint32)std::max(0, atoi(value.c_str()));
            else if (key == "CombatSkillSafeFallYardsPerPoint")
                ConfigSystemCombatSkillSafeFallYardsPerPoint = std::max(0.0f, (float)atof(value.c_str()));
            else if (key == "CombatSkillFlyingKickLevelFloorEnabled")
                ConfigSystemCombatSkillFlyingKickLevelFloorEnabled = value == "1" ? true : false;
            else if (key == "IntenseHealingExhaustionManaCostPercentPerStack")
                ConfigSystemIntenseHealingExhaustionManaCostPercentPerStack = (uint32)atoi(value.c_str());
            else if (key == "IllusionObjectMaxDistance")
                ConfigSystemIllusionObjectMaxDistance = (float)atof(value.c_str());
            else if (key == "IllusionObjectTreeMaxDistance")
                ConfigSystemIllusionObjectTreeMaxDistance = (float)atof(value.c_str());
            else if (key == "HarmTouchPlayerPvPDamagePercent")
                ConfigSystemHarmTouchPlayerPvPDamagePercent = (uint32)atoi(value.c_str());
            else if (key == "CrouchSpellID")
                ConfigSystemCrouchSpellID = (uint32)atoi(value.c_str());
            else if (key == "CarriedLightSpellIDStart")
                ConfigSystemCarriedLightSpellIDStart = (uint32)atoi(value.c_str());
            else if (key == "ClientDataVersion")
                ConfigSystemClientDataVersion = (uint32)atoi(value.c_str());
            else if (key == "MapDBCIDMin")
                ConfigSystemMapDBCIDMin = (uint32)atoi(value.c_str());
            else if (key == "MapDBCIDMax")
                ConfigSystemMapDBCIDMax = (uint32)atoi(value.c_str());
            else if (key == "ShipEntryTemplateIDMin")
                ConfigSystemShipEntryTemplateIDMin = (uint32)atoi(value.c_str());
            else if (key == "ShipEntryTemplateIDMax")
                ConfigSystemShipEntryTemplateIDMax = (uint32)atoi(value.c_str());
            else if (key == "SpellDBCIDMin")
                ConfigSystemSpellDBCIDMin = (uint32)atoi(value.c_str());
            else if (key == "SpellDBCIDMax")
                ConfigSystemSpellDBCIDMax = (uint32)atoi(value.c_str());
            else if (key == "RangedAttackSpellID")
                ConfigSystemRangedAttackSpellID = (uint32)atoi(value.c_str());
            else if (key == "ResistAdjustmentSpellID")
                ConfigSystemResistAdjustmentSpellID = (uint32)atoi(value.c_str());
            else if (key == "BlindWanderSpellID")
                ConfigSystemBlindWanderSpellID = (uint32)atoi(value.c_str());
            else if (key == "RoguePoisonMarkerSpellID")
                ConfigSystemRoguePoisonMarkerSpellID = (uint32)atoi(value.c_str());
            else if (key.rfind("InstrumentTotemCategoryID", 0) == 0)
                SetInstrumentTotemCategoryIDFromConfigKey(key.substr(25), (uint32)atoi(value.c_str()));
            else if (key == "QuestSQLIDMin")
                ConfigSystemQuestSQLIDMin = (uint32)atoi(value.c_str());
            else if (key == "QuestSQLIDMax")
                ConfigSystemQuestSQLIDMax = (uint32)atoi(value.c_str());
            else if (key == "WorldScale")
                ConfigWorldScale = (float)atof(value.c_str());
            // Research 36-X3: the Meta keystone mechanics' numbers and spell ids, for the core's MWMetaMechanics registry (EverQuest_MetaMechanics.cpp)
            else if (EverQuestMeta->HandleSystemConfigRow(key, value) == true)
                continue;
            // Research 36-X6: the hand-built EverQuest AAs' numbers and Ranger's Reflex's spell id (EverQuest_AltAdvancementHandBuilt.cpp)
            else if (EverQuestAA->HandleSystemConfigRow(key, value) == true)
                continue;
            else
            {
                LOG_ERROR("module.EverQuest", "EverQuestMod::LoadConfigurationSystemDataFromDB error, unhandled key of {} with value {}", key, value);
            }
        } while (configValuesQueryResult->NextRow());
    }
    if (ConfigSystemCombatSkillDisarmMaxChancePercent > 100)
        ConfigSystemCombatSkillDisarmMaxChancePercent = 100;
    if (ConfigSystemCombatSkillDisarmMinChancePercent > ConfigSystemCombatSkillDisarmMaxChancePercent)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::LoadConfigurationSystemDataFromDB CombatSkillDisarmMinChancePercent {} is above CombatSkillDisarmMaxChancePercent {}, so the maximum is used for both",
            ConfigSystemCombatSkillDisarmMinChancePercent, ConfigSystemCombatSkillDisarmMaxChancePercent);
        ConfigSystemCombatSkillDisarmMinChancePercent = ConfigSystemCombatSkillDisarmMaxChancePercent;
    }
    int expectedVersion = EQ_MOD_VERSION;
    if (configModVersion < expectedVersion)
    {
        LOG_ERROR("module.EverQuest", "Module version expected database data of version {} but found version {}. Update and rerun EQWOWConverter.",expectedVersion, configModVersion);
        return false;
    }
    else if (configModVersion > expectedVersion)
    {
        LOG_ERROR("module.EverQuest", "Module version expected database data of version {} but found version {}. Update the mod-everquest project.", expectedVersion, configModVersion);
        return false;
    }

    return true;
}

void EverQuestMod::LoadConfigurationFile()
{
    // Enabled
    IsEnabled = sConfigMgr->GetOption<bool>("EverQuest.Enabled", true);
    if (IsEnabled == false)
    {
        LOG_ERROR("module.EverQuest", "EverQuestMod::LoadConfigurationFile has EverQuest.Enabled as false, so the module is deactivated");
        return;
    }

    // Map
    ConfigMapRestrictPlayersToNorrath = sConfigMgr->GetOption<bool>("EverQuest.Map.RestrictPlayersToNorrath", false);
    ConfigMapMaxExpansionID = sConfigMgr->GetOption<int>("EverQuest.Map.MaxExpansionID", -1);
    ConfigMapRestrictedMapCheckIntervalInSeconds = sConfigMgr->GetOption<uint32>("EverQuest.Map.RestrictedMapCheckIntervalInSeconds", 300);

    // Alternate Advancement (research 34 section 9.3).  The catalog and AA's on/off are latched at startup (LoadConfigurationAndData)
    ConfigAAEnable = sConfigMgr->GetOption<bool>("EverQuest.AA.Enable", true);
    ConfigAAMaxExpansionID = sConfigMgr->GetOption<int>("EverQuest.AA.MaxExpansionID", -2);
    ConfigAAExperiencePerPointRate = sConfigMgr->GetOption<float>("EverQuest.AA.ExperiencePerPointRate", 1.0f);
    if (ConfigAAExperiencePerPointRate <= 0.0f)
        ConfigAAExperiencePerPointRate = 1.0f;      // A price of 0 would pay a point per experience point; the rule's own rate is used instead
    ConfigAAMaxUnspentPoints = sConfigMgr->GetOption<uint32>("EverQuest.AA.MaxUnspentPoints", 0);
    ConfigAABonusSharePercent = std::min<uint32>(sConfigMgr->GetOption<uint32>("EverQuest.AA.BonusSharePercent", 50), 100);   // 0 to 100
    ConfigAAGrantReachedLevelsAtFirstLogin = sConfigMgr->GetOption<bool>("EverQuest.AA.GrantReachedLevelsAtFirstLogin", true);
    ConfigAAResetEnable = sConfigMgr->GetOption<bool>("EverQuest.AA.ResetEnable", true);
    ConfigAASellUnhandledScripts = sConfigMgr->GetOption<bool>("EverQuest.AA.SellUnhandledScripts", true);

    // Death
    ConfigDeathEnforceGraveyardDomain = sConfigMgr->GetOption<bool>("EverQuest.Death.EnforceGraveyardDomain", true);
    ConfigDeathFallbackGraveyardID = sConfigMgr->GetOption<uint32>("EverQuest.Death.FallbackGraveyardID", 1813);

    // Login
    ConfigLoginReturnCharactersToNorrath = sConfigMgr->GetOption<bool>("EverQuest.Login.ReturnCharactersToNorrath", true);

    // Client Version Check
    ConfigClientVersionCheckEnabled = sConfigMgr->GetOption<bool>("EverQuest.ClientVersionCheck.Enabled", false);

    // Spell
    ConfigSpellTalentAlignmentEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spell.TalentAlignmentEnabled", true);

    // Quest
    ConfigQuestGrantExpOnRepeatCompletion = sConfigMgr->GetOption<bool>("EverQuest.Quest.GrantExpOnRepeatCompletion", true);

    // Event Spawns
    ConfigEventSpawnMaxLifetimeInSeconds = sConfigMgr->GetOption<uint32>("EverQuest.EventSpawn.MaxLifetimeInSeconds", 1800);

    // Exp Loss on Death
    ConfigExpLossOnDeathEnabled = sConfigMgr->GetOption<bool>("EverQuest.ExpLossOnDeath.Enabled", true);
    ConfigExpLossOnDeathMinLevel = sConfigMgr->GetOption<uint32>("EverQuest.ExpLossOnDeath.MinLevel", 5);
    ConfigExpLossOnDeathLossPercent = sConfigMgr->GetOption<float>("EverQuest.ExpLossOnDeath.LossPercent", 10);
    ConfigExpLossOnDeathAddLostExpToRestExp = sConfigMgr->GetOption<bool>("EverQuest.ExpLossOnDeath.AddLostExpToRestExp", true);
    ConfigExpLossOnDeathResurrectRestorePercent = sConfigMgr->GetOption<float>("EverQuest.ExpLossOnDeath.ResurrectRestorePercent", 90.0f);
    ConfigExpLossOnDeathKeepTalentPoints = sConfigMgr->GetOption<bool>("EverQuest.ExpLossOnDeath.KeepTalentPoints", true);

    // Group EXP rates
    ConfigAlternateGroupExperienceFormulaEnabled = sConfigMgr->GetOption<bool>("EverQuest.AlternateGroupExperienceFormula.Enabled", false);
    ConfigAlternateGroupExperienceAddPercentPerAddedMember = sConfigMgr->GetOption<float>("EverQuest.AlternateGroupExperienceFormula.AddPercentPerMember", 20.0f);

    // Spells
    ConfigSpellDisableStackingOfSameDOT = sConfigMgr->GetOption<bool>("EverQuest.Spells.DisableStackingOfSameDOT", false);
    ConfigSpellCrowdControlLevelRestrictionsEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.CrowdControlLevelRestrictionsEnabled", true);
    ConfigSpellHasteCapEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.HasteCapEnabled", true);
    ConfigSpellMovementCastSnareEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.MovementCastSnareEnabled", true);
    ConfigSpellMovementCastJumpCancelEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.MovementCastJumpCancelEnabled", true);
    ConfigSpellClassAurasEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.ClassAurasEnabled", true);
    ConfigSpellDisciplinesEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.DisciplinesEnabled", true);
    ConfigSpellHasteCapPercent = sConfigMgr->GetOption<float>("EverQuest.Spells.HasteCapPercent", 50.0f);
    ConfigSpellHasteCapMod = sConfigMgr->GetOption<float>("EverQuest.Spells.HasteCapMod", 0.5f);
    ConfigSpellAttackPowerHighestOnlyEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.AttackPowerHighestOnlyEnabled", true);
    ConfigSpellSlowsWeakerOnBossesEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.SlowsWeakerOnBossesEnabled", true);
    ConfigSpellBossInterruptImmunityEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.BossInterruptImmunityEnabled", true);
    ConfigSpellBossSilenceImmunityEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.BossSilenceImmunityEnabled", true);
    ConfigSpellCreatureWoWStunImmunityEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.CreatureWoWStunImmunityEnabled", true);
    ConfigSpellCreatureBanishEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.CreatureBanishEnabled", false);
    ConfigSpellBardFearDiminishingReturnsEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.BardFearDiminishingReturnsEnabled", true);
    ConfigSpellBardFearDiminishingReturnsResetTimeInMS = sConfigMgr->GetOption<uint32>("EverQuest.Spells.BardFearDiminishingReturnsResetTimeInMS", 15000);
    ConfigSpellPvPChainedCrowdControlDiminishingReturnsEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.PvPChainedCrowdControlDiminishingReturnsEnabled", true);
    ConfigSpellPvPCrowdControlMaxDurationInMS = sConfigMgr->GetOption<uint32>("EverQuest.Spells.PvPCrowdControlMaxDurationInMS", 10000);
    ConfigSpellFearBreakCheckChance = std::min<uint32>(100, sConfigMgr->GetOption<uint32>("EverQuest.Spells.FearBreakCheckChance", 75));
    ConfigSpellBlindBreakCheckChance = std::min<uint32>(100, sConfigMgr->GetOption<uint32>("EverQuest.Spells.BlindBreakCheckChance", 75));
    ConfigSpellEQResistRollEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.EQResistRollEnabled", true);
    ConfigSpellCreatureLossOfControlPlayerImmunityMultiplier = std::max(0.0f, sConfigMgr->GetOption<float>("EverQuest.Spells.CreatureLossOfControlPlayerImmunityMultiplier", 4.0f));
    ConfigSpellPvPSnareDiminishingReturnsEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.PvPSnareDiminishingReturnsEnabled", true);
    ConfigSpellPvPSilenceCancelsBardSongsEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.PvPSilenceCancelsBardSongsEnabled", true);
    ConfigSpellPvPEQCharmImmunityEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.PvPEQCharmImmunityEnabled", true);
    ConfigSpellUnflaggedCasterSkipsPvPAlliesEnabled = sConfigMgr->GetOption<bool>("EverQuest.Spells.UnflaggedCasterSkipsPvPAlliesEnabled", true);
    ConfigSpellNoSwingTimerResetForEQSpells = sConfigMgr->GetOption<bool>("EverQuest.Spells.NoSwingTimerResetForEQSpells", true);
    ConfigSpellNoSwingTimerResetForWoWSpells = sConfigMgr->GetOption<bool>("EverQuest.Spells.NoSwingTimerResetForWoWSpells", false);

    // Combat Skills
    ConfigCombatSkillsDisableBashKickStunOnPlayers = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.DisableBashKickStunOnPlayers", false);
    ConfigCombatSkillsDisabledBashKickStunInterruptsPlayerCast = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.DisabledBashKickStunInterruptsPlayerCast", true);
    ConfigCombatSkillsItemFocusExcludesMeleeAbilities = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.ItemFocusExcludesMeleeAbilities", true);
    ConfigCombatSkillsRangedAttackEnabled = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.RangedAttackEnabled", true);
    ConfigCombatSkillsRangedAttackDefaultMinRange = sConfigMgr->GetOption<float>("EverQuest.CombatSkills.RangedAttackDefaultMinRange", 25.0f);
    ConfigCombatSkillsRangedAttackDefaultMaxRange = sConfigMgr->GetOption<float>("EverQuest.CombatSkills.RangedAttackDefaultMaxRange", 250.0f);
    ConfigCombatSkillsRangedAttackDamageMultiplier = sConfigMgr->GetOption<float>("EverQuest.CombatSkills.RangedAttackDamageMultiplier", 1.0f);
    ConfigCombatSkillsEnrageEnabled = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.EnrageEnabled", true);
    ConfigCombatSkillsEnrageDefaultHPPct = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.EnrageDefaultHPPercent", 10);
    ConfigCombatSkillsEnrageDefaultDurationInMS = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.EnrageDefaultDurationInMS", 10000);
    ConfigCombatSkillsEnrageDefaultCooldownInMS = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.EnrageDefaultCooldownInMS", 360000);
    ConfigCombatSkillsFlurryEnabled = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.FlurryEnabled", true);
    ConfigCombatSkillsFlurryDefaultChancePct = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.FlurryDefaultChancePercent", 20);
    ConfigCombatSkillsRampageEnabled = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.RampageEnabled", true);
    ConfigCombatSkillsRampageDefaultChancePct = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.RampageDefaultChancePercent", 20);
    ConfigCombatSkillsRampageDefaultRange = sConfigMgr->GetOption<float>("EverQuest.CombatSkills.RampageDefaultRange", 75.0f);
    ConfigCombatSkillsWildRampageEnabled = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.WildRampageEnabled", true);
    ConfigCombatSkillsWildRampageDefaultChancePct = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.WildRampageDefaultChancePercent", 20);
    ConfigCombatSkillsWildRampageDefaultMaxTargets = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.WildRampageDefaultMaxTargets", 999);
    ConfigCombatSkillsRaidBossSummonEnabled = sConfigMgr->GetOption<bool>("EverQuest.CombatSkills.RaidBossSummonEnabled", true);
    ConfigCombatSkillsRaidBossSummonMaxHealthPct = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.RaidBossSummonMaxHealthPercent", 97);
    ConfigCombatSkillsRaidBossSummonCooldownInMS = sConfigMgr->GetOption<uint32>("EverQuest.CombatSkills.RaidBossSummonCooldownInMS", 11000);

    // Evade / unstick (EverQuest maps only)
    ConfigEvadeEnabled = sConfigMgr->GetOption<bool>("EverQuest.Evade.Enabled", true);
    ConfigEvadeUnreachableSeconds = sConfigMgr->GetOption<float>("EverQuest.Evade.UnreachableEvadeSeconds", 10.0f);
    ConfigEvadeUnstickStallSeconds = sConfigMgr->GetOption<float>("EverQuest.Evade.UnstickStallSeconds", 3.0f);
    ConfigEvadeUnstickSettleSeconds = sConfigMgr->GetOption<float>("EverQuest.Evade.UnstickSettleSeconds", 1.0f);
    ConfigEvadeUnstickMoveThreshold = sConfigMgr->GetOption<float>("EverQuest.Evade.UnstickMoveThreshold", 3.0f);
    ConfigEvadeUnstickMaxAttempts = sConfigMgr->GetOption<uint32>("EverQuest.Evade.UnstickMaxAttempts", 3);
    ConfigEvadeUnstickStepPercent = sConfigMgr->GetOption<uint32>("EverQuest.Evade.UnstickStepPercent", 25);
    if (ConfigEvadeUnstickStepPercent < 1)
        ConfigEvadeUnstickStepPercent = 1;
    if (ConfigEvadeUnstickStepPercent > 100)
        ConfigEvadeUnstickStepPercent = 100;
    ConfigEvadeNonEQMapLeashRadius = sConfigMgr->GetOption<float>("EverQuest.Evade.NonEQMapLeashRadius", 30.0f);

    // Charm
    ConfigCharmCreatureCharmLimitsEnabled = sConfigMgr->GetOption<bool>("EverQuest.Charm.CreatureCharmLimitsEnabled", true);
    ConfigCharmUncharmedPlayerCheckRadius = sConfigMgr->GetOption<float>("EverQuest.Charm.UncharmedPlayerCheckRadius", 100.0f);

    // Faction
    ConfigFactionDefendFriendlyPlayersEnabled = sConfigMgr->GetOption<bool>("EverQuest.Faction.DefendFriendlyPlayersEnabled", true);

    // Pet
    ConfigPetDisableInitialCreatureAgro = sConfigMgr->GetOption<bool>("EverQuest.Pet.DisableInitialCreatureAgro", true);

    // Creature emotes
    ConfigCreatureEmotesEnabled = sConfigMgr->GetOption<bool>("EverQuest.CreatureEmotes.Enabled", true);
    ConfigCreatureEmotesAmbientEnabled = sConfigMgr->GetOption<bool>("EverQuest.CreatureEmotes.AmbientEnabled", true);

    // Creature movement sounds

    // Creature worn effects
    ConfigCreatureWornEffectsHideAuraIcons = sConfigMgr->GetOption<bool>("EverQuest.CreatureWornEffects.HideAuraIcons", true);
    ConfigCreatureWorldBossHealthMultiplier = sConfigMgr->GetOption<float>("EverQuest.CreatureWorldBoss.HealthMultiplier", 2.5f);
    if (ConfigCreatureWorldBossHealthMultiplier <= 0.0f)
        ConfigCreatureWorldBossHealthMultiplier = 1.0f;
    ConfigCreatureWorldBossDamageMultiplier = std::max(0.0f, sConfigMgr->GetOption<float>("EverQuest.CreatureWorldBoss.DamageMultiplier", 1.5f));
    ConfigCreatureWorldBossLootMultiplier = std::max<uint32>(1, sConfigMgr->GetOption<uint32>("EverQuest.CreatureWorldBoss.LootMultiplier", 2));
    ConfigCreatureWorldBossKillAnnouncementEnabled = sConfigMgr->GetOption<bool>("EverQuest.CreatureWorldBoss.KillAnnouncementEnabled", true);

    // Illusion
    ConfigIllusionGearRefreshTimeInMS = sConfigMgr->GetOption<uint32>("EverQuest.Illusion.GearRefreshTimeInMS", 1000);

    // Class
    ConfigShowClassMessageOnLogin = sConfigMgr->GetOption<bool>("EverQuest.ShowClassMessageOnLogin", true);

    // Secondary Experience Pool

    // Player Level Cap
    ConfigPlayerLevelCap = sConfigMgr->GetOption<uint32>("EverQuest.Player.LevelCap", 0);

    // Kill experience
    ConfigExperienceBurningCrusadeBaseCreatureLevel = sConfigMgr->GetOption<uint32>("EverQuest.Experience.BurningCrusadeBaseCreatureLevel", 0);
    ConfigExperienceNorthrendBaseCreatureLevel = sConfigMgr->GetOption<uint32>("EverQuest.Experience.NorthrendBaseCreatureLevel", 0);

    // Mentorship
    // Off by default from the class system rewrite's stage 3b-1 until it is reviewed for per-class levels (MW-DEV TODO T2)
    ConfigMentorshipEnabled = sConfigMgr->GetOption<bool>("EverQuest.Mentorship.Enabled", false);
    ConfigMentorshipMinLevelGap = sConfigMgr->GetOption<uint32>("EverQuest.Mentorship.MinLevelGap", 3);
    ConfigMentorshipRequestTimeoutInSec = sConfigMgr->GetOption<uint32>("EverQuest.Mentorship.RequestTimeoutInSeconds", 30);

    // Player Armor
    ConfigPlayerHeavyArmorIgnoresBearFormMultiplier = sConfigMgr->GetOption<bool>("EverQuest.Player.HeavyArmorIgnoresBearFormMultiplier", true);

    // Player Hearthstone
    ConfigPlayerAddHearthstoneToNewCharacters = sConfigMgr->GetOption<bool>("EverQuest.Player.AddHearthstoneToNewCharacters", true);

    // Player Master Totem
    ConfigPlayerAddMasterTotemToShamans = sConfigMgr->GetOption<bool>("EverQuest.Player.AddMasterTotemToShamans", true);

    // Player Racial Guise Item
    ConfigPlayerAddRacialGuiseItemOnLogin = sConfigMgr->GetOption<bool>("EverQuest.Player.AddRacialGuiseItemOnLogin", true);
    ConfigPlayerAddClassStartItems = sConfigMgr->GetOption<bool>("EverQuest.Player.AddClassStartItems", true);

    // Achievements
    ConfigAchievementAdventurerLevel = sConfigMgr->GetOption<uint32>("EverQuest.Achievement.AdventurerLevel", 50);

    // Tracking
    ConfigTrackingEnabled = sConfigMgr->GetOption<bool>("EverQuest.Tracking.Enabled", true);
    ConfigTrackingRangerYardsPerLevel = sConfigMgr->GetOption<float>("EverQuest.Tracking.RangerYardsPerLevel", 20.0f);
    ConfigTrackingDruidYardsPerLevel = sConfigMgr->GetOption<float>("EverQuest.Tracking.DruidYardsPerLevel", 15.0f);
    ConfigTrackingBardYardsPerLevel = sConfigMgr->GetOption<float>("EverQuest.Tracking.BardYardsPerLevel", 10.0f);
    ConfigTrackingRangerMaxRange = sConfigMgr->GetOption<float>("EverQuest.Tracking.RangerMaxRange", 600.0f);
    ConfigTrackingDruidMaxRange = sConfigMgr->GetOption<float>("EverQuest.Tracking.DruidMaxRange", 300.0f);
    ConfigTrackingBardMaxRange = sConfigMgr->GetOption<float>("EverQuest.Tracking.BardMaxRange", 180.0f);
    ConfigTrackingMaxResults = sConfigMgr->GetOption<uint32>("EverQuest.Tracking.MaxResults", 0);
    ConfigTrackingPulseIntervalInMS = sConfigMgr->GetOption<uint32>("EverQuest.Tracking.PulseIntervalInMS", 5000);
    if (ConfigTrackingPulseIntervalInMS < 1000)
        ConfigTrackingPulseIntervalInMS = 1000;

    // Spells
    ConfigSpellSummonPlayerAcrossZones = sConfigMgr->GetOption<bool>("EverQuest.Spell.SummonPlayerAcrossZones", false);

    // Group
    ConfigGroupZoneWideLootAndExperienceEnabled = sConfigMgr->GetOption<bool>("EverQuest.Group.ZoneWideLootAndExperienceEnabled", true);

    // Cross-Class values
    ConfigCrossClassIncludeSkillIDs = GetSetFromConfigString("EverQuest.CrossClass.IncludeSkillIDs");

    // The cross-class and racial spells moved into the core's class ownership (MWClassMgr::GetCharacterWideSpellReasons), which takes the skill list above once, at
    // startup (RegisterClassOwnershipData): a live reload of EverQuest.CrossClass.IncludeSkillIDs no longer changes what a class switch keeps until a restart
}

void EverQuestMod::UpdateRequiredClientDataVersion()
{
    bool isCheckActive = IsEnabled == true && ConfigClientVersionCheckEnabled == true;
    RequiredClientDataVersion.store(isCheckActive == true ? ConfigSystemClientDataVersion : 0);
}

// Called on a network thread, so it touches nothing but its arguments and the atomic.  The high byte of what the client sends is the optional
// content it has (MergedWorlds optional content: the client's MWContent::GetContentFlags, read by mod-rowow), not part of the version
bool EverQuestMod::IsClientDataVersionAllowed(AccountTypes security, uint32 clientDataVersion, uint32& expectedClientDataVersion) const
{
    clientDataVersion &= EQ_CLIENT_DATA_VERSION_MASK;
    uint32 requiredVersion = RequiredClientDataVersion.load() & EQ_CLIENT_DATA_VERSION_MASK;
    if (requiredVersion == 0 || clientDataVersion == requiredVersion)
        return true;

    // GM accounts are exempt so work-in-progress clients can still log in
    if (security > SEC_PLAYER)
        return true;

    expectedClientDataVersion = requiredVersion;
    return false;
}

set<uint32> GetSetFromConfigString(string configStringName)
{
    string configString = sConfigMgr->GetOption<std::string>(configStringName, "");

    std::string delimitedValue;
    std::stringstream delimetedValueStream;
    std::set<uint32> generatedSet;

    delimetedValueStream.str(configString);
    while (std::getline(delimetedValueStream, delimitedValue, ','))
    {
        std::string curValue;
        std::stringstream delimetedPairStream(delimitedValue);
        delimetedPairStream >> curValue;
        auto itemId = atoi(curValue.c_str());
        if (generatedSet.find(itemId) != generatedSet.end())
        {
            LOG_ERROR("module.EverQuest", "EverQuestMod Duplicate value found in config string named {}", configString);
        }
        else
        {
            generatedSet.insert(itemId);
        }
    }

    return generatedSet;
}
