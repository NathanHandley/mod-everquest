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

// TODO: Getting too big, break up

#ifndef EVERQUEST_H
#define EVERQUEST_H

#include "AuctionHouseSearcher.h"
#include "Common.h"
#include "DataMap.h"
#include "DatabaseEnv.h"
#include "GameObject.h"
#include "ObjectGuid.h"
#include "CreatureData.h"
#include "Player.h"
#include "Chat.h"
#include "MoveSplineInitArgs.h"
#include "MWWorlds.h"
#include "EverQuest_Focus.h"

#include <array>
#include <string>
#include <list>
#include <map>
#include <atomic>
#include <mutex>
#include <set>
#include <unordered_set>
#include <vector>
#include <limits>

struct MWStateSection;      // MW-DEV 18.27a2 (core Handlers/MWCharacterService.h)

using namespace std;

static uint32 ConfigMaxSkillIDCheck = 1000;         // The highest level of skill ID it will look for when doing copies

class Unit;
class Aura;
class Spell;
class Pet;
class AuraApplication;
class WorldPacket;
class ByteBuffer;
class EQZoneMap;
class CharacterCreateInfo;
struct AreaTrigger;
struct BuildValuesCachePosPointers;

#define EQ_MOD_VERSION                              153

// Norrath's world id in the core's map worlds (MapWorlds.h; E:\MW\SHARED.md section 8), the core's world numbering (MWWorlds.h).  Its bank and
// carried set are world 0's (MWWorlds::GetBankWorld)
#define EVERQUEST_MAP_WORLD                         MW_WORLD_NORRATH

#define EQ_CLIENT_DATA_VERSION_MASK                 0x00FFFFFF // The client data version CMSG_AUTH_SESSION carries; its high byte is the client's optional content (mod-rowow)

#define EQ_VENDOR_PRICE_MOD_SCALE                   10000 // A greedy vendor's price changes are in ten-thousandths (converter EQMerchantPricing)

// Worn item focus types.  Values must match ItemFocusEffect.cs in the converter
#define EQ_ITEM_FOCUS_TYPE_DAMAGE                   1
#define EQ_ITEM_FOCUS_TYPE_HEALING                  2
#define EQ_ITEM_FOCUS_TYPE_CAST_TIME                3
#define EQ_ITEM_FOCUS_TYPE_DURATION                 4
#define EQ_ITEM_FOCUS_TYPE_MANA_COST                5
#define EQ_ITEM_FOCUS_TYPE_RANGE                    6
#define EQ_ITEM_FOCUS_TYPE_REAGENT                  7
#define EQ_ITEM_FOCUS_TYPE_HATE_INCREASE            8
#define EQ_ITEM_FOCUS_TYPE_HATE_DECREASE            9
#define EQ_ITEM_FOCUS_RANGE_SPELL_ID_SHORT          97693   // A worn range focus keeps one of these on the wearer: the client only reads range from a spell mod
#define EQ_ITEM_FOCUS_RANGE_SPELL_ID_LONG           97694
#define EQ_ITEM_FOCUS_RANGE_PERCENT_SHORT           8
#define EQ_ITEM_FOCUS_RANGE_PERCENT_LONG            10
#define EQ_SPELL_FOCUS_TRAIT_SELF_TARGET            2       // EverQuestSpell::FocusTraits: an EQ self only spell.  Must match SpellFocusTraits.SelfTarget in the converter's ItemFocusEffect.cs
// 34-A4: the effect traits only AA focus limits ask for (SPA 137).  Must match SpellFocusTraits in the converter's ItemFocusEffect.cs
#define EQ_SPELL_FOCUS_TRAIT_SUCCOR_EFFECT          8192    // SPA 88: Succor and the evacuations (Quick Evacuation)
#define EQ_SPELL_FOCUS_TRAIT_SUMMON_PLAYER_EFFECT   16384   // SPA 82: summoning a player (Quick Summoning)
#define EQ_SPELL_FOCUS_TRAIT_TEMPORARY_PET_EFFECT   32768   // SPA 152: a temporary pet (Quick Summoning)
// 34-A4: Nathan 2026-12-17 (DIRECTION D27, "Add them together"; supersedes D1628's best-of): the best AA focus of a type adds to the best worn
// item focus of that type.  0 would be the best of the two.  .eqaa focus prints the rule in use.  The AA values are uncapped (O-335): today's
// highest cast time sum is 70% (an item's 20 cap + Deftness 3's 50), under the 100% the cast paths treat as instant
#define EQ_AA_FOCUS_ADDS_TO_ITEM_FOCUS              1

// The reagents a reagent focus never keeps (TAKP's Mob::HasSpellReagent, from EQ's client).  These are the WoW item IDs the converter's WorldData
// ItemTemplates.csv gives EQ items 9963 (Essence Emerald), 10092 (Fuligan Soulstone of Innoruuk) and 10094 (Cloudy Stone of Veeshan).  The mod's item
// table holds no EQ item ID to find them by, so a change to their wowid there must be made here too
#define EQ_REAGENT_CONSERVATION_EXEMPT_ITEM_ID_ESSENCE_EMERALD      92435
#define EQ_REAGENT_CONSERVATION_EXEMPT_ITEM_ID_FULIGAN_SOULSTONE    92537
#define EQ_REAGENT_CONSERVATION_EXEMPT_ITEM_ID_CLOUDY_STONE         92538

#define EQ_DISCIPLINE_REUSE_SECONDS_PER_LEVEL       54
#define EQ_DISCIPLINE_UNHOLY_AURA_SPELL_ID          97687
#define EQ_DISCIPLINE_UNHOLY_AURA_DAMAGE_PERCENT    150
#define EQ_DISCIPLINE_NIMBLE_SPELL_ID               97680
#define EQ_DISCIPLINE_PURETONE_SPELL_ID             97690
#define EQ_DISCIPLINE_PURETONE_BOOST_PERCENT        180
#define EQ_DISCIPLINE_HOLYFORGE_SPELL_ID            97683
#define EQ_DISCIPLINE_HOLYFORGE_UNDEAD_CRIT_PERCENT 2       // Melee crit chance against undead
#define EQ_DISCIPLINE_CRIPPLING_BLOW_EXTRA_NUMERATOR   12   // TAKP: a crippling blow is 2.9 times damage where a crit is 1.7, so 12/17 more than the crit
#define EQ_DISCIPLINE_CRIPPLING_BLOW_EXTRA_DENOMINATOR 17
#define EQ_DISCIPLINE_CRIPPLING_BLOW_STAGGER_MAX_LEVEL 55   // TAKP staggers nothing past this level
#define EQ_DISCIPLINE_CRIPPLING_BLOW_STAGGER_PERCENT   85
#define EQ_INSTRUMENT_MAX_BOOST_PERCENT             260     // EQ stops instrument mods at 3.6 times
#define EQ_DISCIPLINE_MIN_REUSE_SECONDS             234
#define EQ_DISCIPLINE_MAX_REUSE_SECONDS             4320    // TAKP's 72:00 most
#define EQ_DISCIPLINE_REUSE_LEVEL_CAP               60      // Short reuses stop shortening at this level, and on a Luclin server (EQ's level cap then) every reuse does
#define EQ_DISCIPLINE_REUSE_LEVEL_CAP_BELOW_SECONDS 1620

// The converter writes no expansion setting, so a Shadows of Luclin server is told apart by its zones: the converter leaves out every zone past its expansion
#define EQ_EXPANSION_ID_SHADOWS_OF_LUCLIN           3
#define EQ_EXPANSION_ID_PLANES_OF_POWER             4   // The converter's GENERATE_EQ_EXPANSION_ID numbering (0 Classic ... 4 Planes of Power)

#define EQ_MOVEMENT_CAST_SNARE_DURATION_BUFFER_IN_MS 2000 // How much longer than the remaining cast time the casting slow is given, so a pushed-back cast keeps it

#define EQ_DISPEL_MESSAGE_DEFAULT_COLOR             0xFFAA00
#define EQ_MEZ_BREAK_MESSAGE_COLOR                  0xFF8040

#define EQ_RAID_RESET_REFERENCE_MAP_ID_3_DAY        309 // Zul'Gurub; EQ raid instance maps with the same reset period share its reset time
#define EQ_RAID_RESET_REFERENCE_MAP_ID_7_DAY        409 // Molten Core

#define EQ_DRUID_FORM_TYPE_BEAR                     1 // Covers both Bear Form and Dire Bear Form
#define EQ_DRUID_FORM_TYPE_CAT                      2
#define EQ_DRUID_FORM_TYPE_TRAVEL                   3
#define EQ_DRUID_FORM_TYPE_TREE                     4 // Tree of Life
#define EQ_DRUID_FORM_TYPE_MOONKIN                  5

#define EQ_DRUID_FORM_BEAR_FACTION_DEFAULT          0
#define EQ_DRUID_FORM_BEAR_ALLIANCE                 1
#define EQ_DRUID_FORM_BEAR_HORDE                    2
#define EQ_DRUID_FORM_BEAR_NORRATH_GRIZZLY          3
#define EQ_DRUID_FORM_BEAR_NONE                     4 // No form graphic, so the character (or the illusion they wear) keeps its look
#define EQ_DRUID_FORM_BEAR_MAX                      4

#define EQ_DRUID_FORM_CAT_FACTION_DEFAULT           0
#define EQ_DRUID_FORM_CAT_ALLIANCE                  1
#define EQ_DRUID_FORM_CAT_HORDE                     2
#define EQ_DRUID_FORM_CAT_NORRATH_PANTHER           3
#define EQ_DRUID_FORM_CAT_NORRATH_SABERTOOTH        4
#define EQ_DRUID_FORM_CAT_NONE                      5 // No form graphic, so the character (or the illusion they wear) keeps its look
#define EQ_DRUID_FORM_CAT_MAX                       5

#define EQ_DRUID_FORM_TRAVEL_AZEROTH_CHEETAH        0
#define EQ_DRUID_FORM_TRAVEL_NORRATH_LEOPARD        1
#define EQ_DRUID_FORM_TRAVEL_MAX                    1

#define EQ_DRUID_FORM_TREE_AZEROTH_TREANT           0
#define EQ_DRUID_FORM_TREE_NORRATH_TREANT           1
#define EQ_DRUID_FORM_TREE_MAX                      1

#define EQ_DRUID_FORM_MOONKIN_ON                    0
#define EQ_DRUID_FORM_MOONKIN_OFF                   1
#define EQ_DRUID_FORM_MOONKIN_MAX                   1

#define EQ_MENTORSHIP_ROLE_NONE                     0
#define EQ_MENTORSHIP_ROLE_MENTOR                   1
#define EQ_MENTORSHIP_ROLE_APPRENTICE               2
#define EQ_MENTORSHIP_ROLE_ANCHOR                   3 // The 'other half' of the mentorship (the unchanged / tethered person)
#define EQ_MENTORSHIP_RECHECK_INTERVAL_IN_MS        1000
#define EQ_MENTORSHIP_BANK_SAVE_INTERVAL_IN_MS      30000

#define EQ_EQCLASS_NONE                             0
#define EQ_EQCLASS_WARRIOR                          1
#define EQ_EQCLASS_CLERIC                           2
#define EQ_EQCLASS_PALADIN                          3
#define EQ_EQCLASS_RANGER                           4
#define EQ_EQCLASS_SHADOWKNIGHT                     5
#define EQ_EQCLASS_DRUID                            6
#define EQ_EQCLASS_MONK                             7
#define EQ_EQCLASS_BARD                             8
#define EQ_EQCLASS_ROGUE                            9
#define EQ_EQCLASS_SHAMAN                           10
#define EQ_EQCLASS_NECROMANCER                      11
#define EQ_EQCLASS_WIZARD                           12
#define EQ_EQCLASS_MAGICIAN                         13
#define EQ_EQCLASS_ENCHANTER                        14
#define EQ_EQCLASS_BEASTLORD                        15
#define EQ_EQCLASS_HIGHEST_ID                       15 // used by eqadvrestore, needed because "None" is an actual slot
#define EQ_EQCLASS_ALL_MASK                         ((1u << EQ_EQCLASS_HIGHEST_ID) - 1) // An AllowedEQClassMask naming every EverQuest class (32767)

#define EQ_BASHKICKSTUN_BASE_CHANCE                 45
#define EQ_BASHKICKSTUN_BASE_CHANCE_ABOVE_LEVEL_60  40
#define EQ_BASHKICKSTUN_MIN_CHANCE                  2
#define EQ_BASHKICKSTUN_NPC_IMMUNE_ABOVE_LEVEL      55
// TAKP Mob::TryBashKickStun (zone/special_attacks.cpp): a Kick stuns only when the kicker is a Warrior of this level or more (research 38-K, Hard Kick)
#define EQ_KICKSTUN_WARRIOR_MIN_LEVEL               55

// EverQuest combat skills (research 38).  The skill IDs are TAKP's (common/skills.h), as the converter writes them to mod_everquest_spell.EQSkill and
// mod_everquest_skillcap.skill
#define EQ_SKILL_ID_BLOCK                           11  // Block Body, a passive (38-P)
#define EQ_SKILL_ID_DISARM                          16
#define EQ_SKILL_ID_DOUBLE_ATTACK                   20  // A passive (38-P)
#define EQ_SKILL_ID_DRAGON_PUNCH                    21
#define EQ_SKILL_ID_EAGLE_STRIKE                    23
#define EQ_SKILL_ID_FLYING_KICK                     26
#define EQ_SKILL_ID_KICK                            30
#define EQ_SKILL_ID_RIPOSTE                         37  // A passive (38-P)
#define EQ_SKILL_ID_ROUND_KICK                      38
#define EQ_SKILL_ID_SAFE_FALL                       39  // A passive (38-P)
#define EQ_SKILL_ID_TIGER_CLAW                      52
// The passives' rules (research 38 sections 2.4-2.6, row 38-P; TAKP zone/attack.cpp): Block Body (value + 100) / 25 %, Riposte (value + 100) / 55 %, both
// integer percents; Double Attack's value against a 0-499 roll.  Each is then scaled by its systemconfigs CombatSkill*ChanceScalePercent
#define EQ_BLOCKBODY_CHANCE_VALUE_ADD               100
#define EQ_BLOCKBODY_CHANCE_DIVISOR                 25
#define EQ_RIPOSTE_CHANCE_VALUE_ADD                 100
#define EQ_RIPOSTE_CHANCE_DIVISOR                   55
#define EQ_DOUBLEATTACK_ROLL_RANGE                  500 // TAKP: success when the value is above urand(0, 499)
#define EQ_DOUBLEATTACK_AA_GIVE_MULTIPLIER          5   // TAKP: SPA 225 (GiveDoubleAttack) adds its value x 5
// PLAN-38P Q4: does CombatSkillDoubleAttackChanceScalePercent (O-272's half) scale the AA bonus too?  Nathan 2026-12-21: "Keep the AA bonus whole", so
// false: the scale takes the skill and level part only, and what the AA add (SPA 225 x 5, and SPA 177's percent) is added at full size (Harmonious
// Attack 5: 15%, not 7.4%).  true would scale the whole value (the plan's first default)
#define EQ_DOUBLEATTACK_SCALE_INCLUDES_AA           false
#define EQ_DOUBLEATTACK_OFFHAND_MIN_VALUE           150 // TAKP client_process.cpp: the off hand doubles only from a skill of 150 (or by AA)
#define EQ_RIPOSTE_PENDING_TARGETS_MAX              4   // Counter swings queued per holder at once; one more in the same update is dropped
#define EQ_SKILL_CAP_MAX_LEVEL                      65  // TAKP's skill cap table stops at 65
#define EQ_SKILL_CAP_LUCLIN_MAX_LEVEL               60  // TAKP's Luclin characters stopped at 60, so a Luclin server holds the caps there (D3806a)
// TAKP's Disarm chance: skill / (max(target offense, 5) x 3) (zone/client_packet.cpp Handle_OP_Disarm)
#define EQ_DISARM_MIN_TARGET_OFFENSE                5
#define EQ_DISARM_TARGET_OFFENSE_MULTIPLIER         3
// TAKP's Flying Kick floor min_dmg = level * 4 / 5 (zone/special_attacks.cpp DoMonkSpecialAttack), in EQ base damage units.  Only used while systemconfigs
// CombatSkillFlyingKickLevelFloorEnabled is on.  The divisor is Flying Kick's EQ base at full skill (25, +4 at skill 175, common/skills.cpp).
// DEBT (research 38-B review S2): EQ_FLYINGKICK_FLOOR_EQ_BASE_DAMAGE copies converter config (COMBATSKILL_FLYINGKICK_EQ_BASE_DAMAGE 25 + COMBATSKILL_MONKATTACK_EQ_CAP_BONUS
// 4).  It must move to a systemconfigs value (a later converter row, mod version 153) before anyone turns the floor on; until then the floor stays off
#define EQ_FLYINGKICK_FLOOR_LEVEL_NUMERATOR         4
#define EQ_FLYINGKICK_FLOOR_LEVEL_DENOMINATOR       5
#define EQ_FLYINGKICK_FLOOR_EQ_BASE_DAMAGE          29

#define EQ_STUN_NPC_IMMUNE_ABOVE_LEVEL              55 // TODO: Consider changing this for 61+ content

// Pre-defined by the WoW core
#define EQ_DAZE_SPELL_ID                            1604
#define EQ_DEATHKNIGHT_GLYPH_REQUIRED_LEVEL         15
#define EQ_DEATHKNIGHT_BLOODSTRIKE_SPELL_ID         45902
// MW-DEV stage 5b (chunk 5b.2, coordinator point 4): the player's own Secondary switch under a Primary of another world with roles and alignment unset
#define EQ_SECONDARY_SET_BY_GAME_MASTER_TEXT        "The classes of this character are set by a game master until its roles and alignment are chosen."
#define EQ_DEATHKNIGHT_FINAL_QUEST_ALLIANCE_ID      13188 // Where Kings Walk, which LFGMgr requires before a death knight can use the dungeon finder
#define EQ_DEATHKNIGHT_FINAL_QUEST_HORDE_ID         13189 // Warchief's Blessing, the horde version of the same
#define EQ_RACIAL_SKILL_ID_DWARF                    101
#define EQ_RACIAL_SKILL_ID_TAUREN                   124
#define EQ_RACIAL_SKILL_ID_ORC                      125
#define EQ_RACIAL_SKILL_ID_NIGHTELF                 126
#define EQ_RACIAL_SKILL_ID_UNDEAD                   220
#define EQ_RACIAL_SKILL_ID_TROLL                    733
#define EQ_RACIAL_SKILL_ID_GNOME                    753
#define EQ_RACIAL_SKILL_ID_HUMAN                    754
#define EQ_RACIAL_SKILL_ID_BLOODELF                 756
#define EQ_RACIAL_SKILL_ID_DRAENEI                  760
#define EQ_HEARTHSTONE_ITEM_ID                      6948
#define EQ_HEARTHSTONE_SPELL_ID                     8690 // Cast by the Hearthstone item
#define EQ_MASTER_TOTEM_ITEM_ID                     46978
#define EQ_AUCTION_REALM_BOTH                       0
#define EQ_AUCTION_REALM_NORRATH                    1
#define EQ_AUCTION_REALM_AZEROTH                    2
#define EQ_SPELL_ID_MAGE_SHATTER_RANK1              11170
#define EQ_SPELL_ID_MAGE_SHATTER_RANK2              12982
#define EQ_SPELL_ID_MAGE_SHATTER_RANK3              12983
#define EQ_SPELL_ID_MAGE_FINGERS_OF_FROST_BUFF      44544
#define EQ_SPELL_ID_MAGE_FROST_CHANNELING_RANK1     11160
#define EQ_SPELL_ID_MAGE_FROST_CHANNELING_RANK2     12518
#define EQ_SPELL_ID_MAGE_FROST_CHANNELING_RANK3     12519
#define EQ_SPELL_ID_PRIEST_RENEWED_HOPE_RANK1       57470
#define EQ_SPELL_ID_PRIEST_RENEWED_HOPE_RANK2       57472
#define EQ_SPELL_ID_WARLOCK_TAMED_PET_PASSIVE       18727
#define EQ_SPELL_ID_WARLOCK_PET_SCALING_01          34947 // Stamina, attack power and spell power off the owner
#define EQ_SPELL_ID_WARLOCK_PET_SCALING_02          34956 // Intellect, armor and fire resistance off the owner
#define EQ_SPELL_ID_WARLOCK_PET_SCALING_03          34957 // Frost, arcane and nature resistance off the owner
#define EQ_SPELL_ID_WARLOCK_PET_SCALING_04          34958 // Shadow resistance off the owner
#define EQ_SPELL_ID_WARLOCK_PET_SCALING_05          61013 // Spell hit and expertise off the owner
#define EQ_SPELL_ID_WARLOCK_PET_STAMINA_PASSIVE     18735 // Stamina percent, which Fel Vitality modifies
#define EQ_SPELL_ID_WARLOCK_PET_INTELLECT_PASSIVE   18742 // Intellect percent, which Fel Vitality modifies
#define EQ_SPELL_ID_WARLOCK_PET_CRIT_PASSIVE        35695 // Critical strike chance, which Demonic Tactics and Improved Demonic Tactics modify
#define EQ_SPELL_ID_WARLOCK_PET_DEMONIC_PACT        53646 // Critical strikes trigger the owner's Demonic Pact
#define EQ_SPELL_ID_WARLOCK_DEMONIC_EMPOWERMENT_FELGUARD 54508
#define EQ_SPELL_ID_MAGE_TORMENT_THE_WEAK_RANK1     29447
#define EQ_SPELL_ID_WARLOCK_DEATHS_EMBRACE_RANK1    47198
#define EQ_SPELL_ID_WARLOCK_SOUL_SIPHON_RANK1       17804
#define EQ_SPELL_ID_WARLOCK_PANDEMIC                58435
#define EQ_SPELL_ID_WARLOCK_MALEDICTION_RANK1       32477
#define EQ_SPELL_ID_PRIEST_MIND_MELT_RANK1          14910
#define EQ_SPELL_ID_PRIEST_IMPROVED_VAMPIRIC_EMBRACE_RANK1  27839
#define EQ_SPELL_ID_PRIEST_IMPROVED_FLASH_HEAL_RANK1        63504
#define EQ_SPELL_ID_DK_SCENT_OF_BLOOD_BUFF          50421 // The charges the Scent of Blood talent grants
#define EQ_SPELL_ID_DK_SCENT_OF_BLOOD_ENERGIZE      50422 // 10 runic power
#define EQ_SPELL_ID_DK_DEATH_RUNE_MASTERY_RANK1     49467
#define EQ_SPELL_ID_DK_BLOODWORMS_RANK1             49027
#define EQ_SPELL_ID_DK_BLOODWORMS_SUMMON            50452
#define EQ_SPELL_ID_DK_IMPROVED_ICY_TOUCH_RANK1     49175
#define EQ_SPELL_ID_DK_FROST_FEVER                  55095
#define EQ_SPELL_ID_DK_CHILL_OF_THE_GRAVE_RANK1     49149
#define EQ_SPELL_ID_DK_CHILL_OF_THE_GRAVE_ENERGIZE  50480
#define EQ_SPELL_ID_DK_VIRULENCE_RANK1              48962
#define EQ_SPELL_ID_DK_BLOOD_PLAGUE                 55078
#define EQ_SPELL_ID_DK_MORBIDITY_RANK1              48963
#define EQ_SPELL_ID_DK_DIRGE_RANK1                  49223
#define EQ_SPELL_ID_DK_DIRGE_ENERGIZE               51206
#define EQ_DK_DEATH_RUNE_MASTERY_MIN_BASE_CAST_TIME_IN_MS   2000    // EverQuest Fire spells need at least this base cast time to roll Death Rune Mastery
#define EQ_DK_DISEASE_CHANCE_PER_TALENT_RANK        33      // Improved Icy Touch and Virulence, per rank (a full three ranks is always 100)

#define EQ_SPELLDUMMYTYPE_BINDSELF                  1
#define EQ_SPELLDUMMYTYPE_BINDANY                   2
#define EQ_SPELLDUMMYTYPE_GATE                      3
#define EQ_SPELLDUMMYTYPE_BARDFOCUSBRASS            4
#define EQ_SPELLDUMMYTYPE_BARDFOCUSSTRING           5
#define EQ_SPELLDUMMYTYPE_BARDFOCUSWIND             6
#define EQ_SPELLDUMMYTYPE_BARDFOCUSPERCUSSION       7
#define EQ_SPELLDUMMYTYPE_BARDFOCUSALL              8
#define EQ_SPELLDUMMYTYPE_BARDSONGENEMYAREA         9
#define EQ_SPELLDUMMYTYPE_BARDSONGFRIENDLYPARTY     10
#define EQ_SPELLDUMMYTYPE_BARDSONGSELF              11
#define EQ_SPELLDUMMYTYPE_BARDSONGENEMYSINGLE       12
#define EQ_SPELLDUMMYTYPE_BARDSONGFRIENDLYSINGLE    13
#define EQ_SPELLDUMMYTYPE_BARDSONGANY               14
#define EQ_SPELLDUMMYTYPE_ILLUSIONPARENT            15
#define EQ_SPELLDUMMYTYPE_FORAGE                    16
#define EQ_SPELLDUMMYTYPE_SUMMONACTIVE              17
#define EQ_SPELLDUMMYTYPE_SUCCOR                    18
#define EQ_SPELLDUMMYTYPE_TRACK                     19
#define EQ_SPELLDUMMYTYPE_SUMMONPC                  20
#define EQ_SPELLDUMMYTYPE_REMOVEDAMAGESHIELD        21
#define EQ_SPELLDUMMYTYPE_HEALMELEEATTACKERS        22
#define EQ_SPELLDUMMYTYPE_HEARTHSTONETETHER         23
#define EQ_SPELLDUMMYTYPE_WIPEHATELIST              24  // Amount is the percent chance, MiscValueB of 1 on an aura rolls again each tick
#define EQ_SPELLDUMMYTYPE_HARMONY                   25  // Amount is the assist radius in hundredths of a yard
#define EQ_SPELLDUMMYTYPE_TRUENORTH                 26
#define EQ_SPELLDUMMYTYPE_EYEOFZOMM                 27  // The channeled aura that controls a possessed eye of zomm
#define EQ_SPELLDUMMYTYPE_TELESCOPE                 28  // The channeled caster aura that carries a telescope far sight
#define EQ_SPELLDUMMYTYPE_CLASSCHANGE               29  // The cast a secondary class change waits out
#define EQ_SPELLDUMMYTYPE_RANGERFOCUS               30  // Ranger's Focus is up: the client (EQRangerFocus.h) drops ranged attacks' minimum range
#define EQ_SPELLDUMMYTYPE_TRANSLOCATETOBIND         31  // 31 to 34 only exist from Luclin on: the converter leaves these EQ effects out before it
#define EQ_SPELLDUMMYTYPE_DEATHSAVE                 32      // MiscValueB 1 is a partial heal, 2 a full one
#define EQ_SPELLDUMMYTYPE_SHADOWSTEP                33
#define EQ_SPELLDUMMYTYPE_RECLAIMPET                34
#define EQ_SPELLDUMMYTYPE_BARDSINGINGAMPLIFICATION  35      // Amount is the percent added to sung songs (Luclin on too)
#define EQ_RECLAIM_PET_MAX_MANA_RETURN_PERCENT      75
#define EQ_SHADOW_STEP_DISTANCE_IN_YARDS            10.0f
#define EQ_DEATH_SAVE_CHANCE_PERCENT                48      // TAKP's formula at 150 Charisma, which WoW has no stat for
#define EQ_DEATH_SAVE_PARTIAL_HEAL_PERCENT          15      // Death Pact's 300 of a level 60's health in EQ.  Divine Intervention's 8000 is more than any player has, so it fills
#define EQ_DEATH_SAVE_TRIGGER_HEALTH_PERCENT        16      // TAKP rolls on a hit that leaves its target alive below 16% health, never on the killing blow
#define EQ_DESTROY_MAX_TARGET_LEVEL                 52
#define EQ_EYE_OF_ZOMM_LIFETIME_SLACK_IN_MS         2000
#define EQ_LULL_CORE_AGGRO_LEVEL_TERM_MAX_IN_YARDS   25.0f   // How far Creature::GetAggroRange can widen a radius for a lower level target

// Each tether type is remembered separately, so a character can hold a gate tether and a hearthstone tether at the same time
#define EQ_TETHER_TYPE_NONE                         0
#define EQ_TETHER_TYPE_GATE                         1
#define EQ_TETHER_TYPE_HEARTHSTONE                  2

#define EQ_ILLUSION_OBJECT_CLASS_NONE               0
#define EQ_ILLUSION_OBJECT_CLASS_ANYOBJECT          1
#define EQ_ILLUSION_OBJECT_CLASS_TREE               2

#define EQ_FACTION_ALIGNMENT_NONE                   0
#define EQ_FACTION_ALIGNMENT_NEUTRAL                1
#define EQ_FACTION_ALIGNMENT_GOOD                   2
#define EQ_FACTION_ALIGNMENT_EVIL                   3
#define EQ_PLAYER_CREATE_DATA_VERSION               2
#define EQ_PLAYER_CREATE_DATA_SIZE                  9
// MW-DEV 18.27a2: EverQuest's section of the character service's state answer (op 0 of MSG_MW_CHARACTER_SERVICE; SHARED: id 16, the Integrator's Q-D5)
#define EQ_STATE_SECTION_ID                         16
#define EQ_STATE_SECTION_VERSION                    1
#define EQ_STATE_SECTION_SIZE                       14
#define EQ_STATE_FLAG_ROW                           0x01    // a settings row exists
#define EQ_STATE_FLAG_BOUND                         0x02    // bound in Norrath (homebindMapId not NULL)
#define EQ_STATE_FLAG_RACE_FROM_GUISE               0x04    // eqRace was 0 and the race is the guise item's (Lane CoH M1)
#define EQ_CHARACTER_ORIGIN_SIZE                    8 // Per character in the character list's block
#define EQ_PLAYABLE_RACE_MASK                       1791 // Every WoW race a player can be
#define EQ_RACE_VAH_SHIR                            130
#define EQ_RACE_TROLL                               9
#define EQ_RACE_OGRE                                10
#define EQ_ILLUSION_HAIR_STYLE_LUCLIN_FIRST         4 // Mirror data hair style: 0 is the bare head, 1-3 the helmed heads, these are a Luclin model's hair
#define EQ_ILLUSION_HAIR_STYLE_LUCLIN_LAST          7
#define EQ_ILLUSION_HAIR_COLOR_LAST                 24 // 0 is the default, then 1 + EQ hair color
#define EQ_ILLUSION_FACIAL_HAIR_LUCLIN_FIRST        2 // Below this is no beard.  2 + beard (0-4) + 5 * the beard's color (0 the default, 1 + EQ hair color)
#define EQ_ILLUSION_FACIAL_HAIR_LUCLIN_LAST         126
#define EQ_ILLUSION_FACE_HEAD_VARIANT_STEP          10 // Face is head variant * 10 + face, as EQ keeps it (the Barbarian wode, the Erudite heads)
#define EQ_ILLUSION_EYE_COLOR_LAST                  9 // Eye color rides the skin byte: EQ's eye color 1-10

#define EQ_BARDSONGAURATARGET_ENEMYAREA             1
#define EQ_BARDSONGAURATARGET_FRIENDLYPARTY         2
#define EQ_BARDSONGAURATARGET_SELF                  3
#define EQ_BARDSONGAURATARGET_ENEMYSINGLE           4
#define EQ_BARDSONGAURATARGET_FRIENDLYSINGLE        5
#define EQ_BARDSONGAURATARGET_ANY                   6

#define EQ_SPELLFAILABLETYPE_NONE                   0
#define EQ_SPELLFAILABLETYPE_FEIGNDEATH             1

#define EQ_SPELLFOCUSBOOSTTYPE_BARDPERCUSSION       1
#define EQ_SPELLFOCUSBOOSTTYPE_BARDBRASS            2
#define EQ_SPELLFOCUSBOOSTTYPE_BARDSINGING          3
#define EQ_SPELLFOCUSBOOSTTYPE_BARDSTRINGED         4
#define EQ_SPELLFOCUSBOOSTTYPE_BARDWIND             5

#define EQ_BARDINSTRUMENTMASK_WIND                  0x01
#define EQ_BARDINSTRUMENTMASK_STRING                0x02
#define EQ_BARDINSTRUMENTMASK_BRASS                 0x04
#define EQ_BARDINSTRUMENTMASK_PERCUSSION            0x08
#define EQ_BARDINSTRUMENTMASK_ALL                   0x0F

#define EQ_HASTE_TYPE_NONE                          0
#define EQ_HASTE_TYPE_WORNITEM                      1
#define EQ_HASTE_TYPE_SPELL_V1                      2
#define EQ_HASTE_TYPE_SPELL_V2                      3
#define EQ_HASTE_TYPE_SPELL_V3                      4

#define EQ_WOW_FLAT_ATTACK_POWER_BUFF_SPELL_GROUP_ID    1004 // WOW's stock "Flat AP Buffs" group (Battle Shout, Blessing of Might)
#define EQ_WOW_FLAT_ATTACK_POWER_DEBUFF_SPELL_GROUP_ID  1062 // WOW's stock "AP Debuffs" group (Demoralizing Shout/Roar, Vindication, Curse of Weakness)

#define EQ_START_OPTION_SHAR_VAHL                   1
#define EQ_START_OPTION_WOW                         2   // The World of Warcraft start of the race, only offered on the EverQuest page
#define EQ_START_CHOICE_WOW_FLAG                    0x80 // Set on the EverQuest page's start choice when the character starts at its World of Warcraft start
#define EQ_PET_NAMING_TYPE_PET                      0
#define EQ_PET_NAMING_TYPE_FAMILIAR                 1
#define EQ_PET_NAMING_TYPE_WARDER                   2
#define EQ_PET_NAMING_TYPE_RANDOM                   3

#define EQ_CREATURE_DIFFICULTY_NORMAL               0
#define EQ_CREATURE_DIFFICULTY_RAIDTRASH            1
#define EQ_CREATURE_DIFFICULTY_RAIDBOSS             2
#define EQ_CREATURE_DIFFICULTY_RAIDMINIBOSS         3

#define EQ_QUEST_REACTION_UNKNOWN                   0
#define EQ_QUEST_REACTION_ATTACKPLAYER              1
#define EQ_QUEST_REACTION_DESPAWN                   2
#define EQ_QUEST_REACTION_EMOTE                     3
#define EQ_QUEST_REACTION_SAY                       4
#define EQ_QUEST_REACTION_SPAWN                     5
#define EQ_QUEST_REACTION_SPAWNUNIQUE               6
#define EQ_QUEST_REACTION_YELL                      7
#define EQ_QUEST_REACTION_KILLSPAWN                 8
#define EQ_QUEST_REACTION_WALKTO                    9
#define EQ_QUEST_REACTION_CASTSPELL                 10  // Quest reactions cast through SmartAI, so only gossip reactions reach the mod with this
#define EQ_QUEST_REACTION_WALKGRID                  11
#define EQ_QUEST_REACTION_SPAWNOBJECT               12
#define EQ_QUEST_REACTION_ATTACKNPC                 13
#define EQ_QUEST_REACTION_NPCSAY                    14  // Another creature (by template) says the line instead of the one being talked to
#define EQ_QUEST_REACTION_GIVEITEM                  15  // Gossip only, the player is handed an item

#define EQ_GOSSIP_SENDER_VENDOR                     1001 // Marks the 'browse goods' line on a reaction menu, which shares its action numbers with the option IDs
#define EQ_GOSSIP_SENDER_TRAINER                    1003 // 27-T3 (FC1 review B M1): the 'train' line on a reaction menu (1002 is the AA paid reset)

#define EQ_KILLSPAWN_ACTION_SPAWN                   0
#define EQ_KILLSPAWN_ACTION_DESPAWN                 1
#define EQ_KILLSPAWN_ACTION_RESPAWNSELF             2
#define EQ_KILLSPAWN_ACTION_RESPAWNTARGET           3
#define EQ_KILLSPAWN_ACTION_SAY                     4
#define EQ_KILLSPAWN_ACTION_EMOTE                   5
#define EQ_KILLSPAWN_ACTION_YELL                    6
#define EQ_KILLSPAWN_ACTION_ATTACKPLAYER            7
#define EQ_KILLSPAWN_ACTION_WALKPATH                8
#define EQ_KILLSPAWN_ACTION_SPAWNOBJECT             9
#define EQ_KILLSPAWN_ACTION_ATTACKNPC               10
#define EQ_KILLSPAWN_ACTION_ASSAULTARRIVE           11
#define EQ_KILLSPAWN_ACTION_CASTSPELL               12  // The trigger creature casts a spell at whoever set the trigger off
#define EQ_KILLSPAWN_ACTION_MOVETO                  13  // Every living creature of the target template walks to the position and makes it home
#define EQ_KILLSPAWN_ACTION_SETSTANDSTATE           14  // Only ever queued as an arrival action, to sit a walker down where it stops
#define EQ_KILLSPAWN_ACTION_FOLLOW                  15  // The trigger creature follows the nearest living creature of the target template
#define EQ_KILLSPAWN_ACTION_ROOT                    16  // The trigger creature is held in place, for one EQ gives a speed of zero
#define EQ_KILLSPAWN_ACTION_ENDCASTCOMBAT           17  // Only ever queued by a scripted cast, to let go of the combat a creature's one-off spell left between it and a player
#define EQ_KILLSPAWN_ACTION_SLAY                    18  // The trigger creature kills whoever set the trigger off outright (after casting the row's spell at them for its look, if it has one)
#define EQ_KILLSPAWN_ACTION_SLAYAREA                19  // Every player within TriggerRadius (flat) of the row's place (the corpse, with SpawnAtCorpse) is killed outright
#define EQ_KILLSPAWN_ACTION_SLAYHATELIST            20  // Every player on the trigger creature's threat list is killed outright
#define EQ_KILLSPAWN_ACTION_CALLSPAWNS              21  // The creatures standing on the row's EQ spawn points, within TriggerRadius of the trigger creature if it has one, attack its target
#define EQ_KILLSPAWN_ACTION_RETURNHOME              22  // The trigger creature drops its fight and its debuffs and is put back on its spawn point at once

#define EQ_SCRIPTED_CAST_COMBAT_END_INTERVAL_MS     2000    // How often the combat left by a scripted cast is let go of, since each tick of a lingering spell brings it back
#define EQ_SCRIPTED_CAST_COMBAT_END_PASSES          300     // The most passes ever made (ten minutes), for a spell that lingers that long
#define EQ_SCRIPTED_CAST_COMBAT_END_MIN_PASSES      3       // Passes always made, so a hit that lands late is still covered
#define EQ_KILLSPAWN_WALK_RETRY_MS                  5000    // How long a walk row waits before trying again when its creature is busy fighting

#define EQ_KILLSPAWN_ARRIVAL_NONE                   0
#define EQ_KILLSPAWN_ARRIVAL_SIT                    1
#define EQ_KILLSPAWN_ARRIVAL_DESPAWN                2

#define EQ_REACTION_WALK_TIMEOUT_MS                 120000
#define EQ_REACTION_WALK_MAX_TIMEOUT_MS             900000
#define EQ_REACTION_WALK_PATH_JOIN_DISTANCE         40.0f
#define EQ_REACTION_WALK_HOME_DISTANCE              10.0f
#define EQ_REACTION_OBJECT_DEFAULT_LIFETIME_SEC     1800
#define EQ_REACTION_WALK_ARRIVE_DISTANCE            5.0f
#define EQ_REACTION_WALK_PRECISE_ARRIVE_DISTANCE    1.0f    // For walks that have to end on their spot, like one to a seat or between places a few yards apart
#define EQ_REACTION_WALK_PRECISE_SETTLE_MS          1000    // How long a precise walk has to have been going before a stopped walker that is merely close counts as arrived
#define EQ_REACTION_WALK_POINT_ID                   9910001
#define EQ_REACTION_WALK_STALL_CHECK_MS             1000
#define EQ_ASSAULT_ENGAGE_DISTANCE                  30.0f
#define EQ_EVENT_SPAWN_LIFETIME_RECHECK_MS          5000 // How long an expired event spawn that couldn't leave yet (fighting, charmed) waits before trying again
#define EQ_FACTION_TEMPLATE_SCRIPTED_ASSAILANT      2338 // TODO: Read this from the converter

#define EQ_KILLSPAWN_TRIGGER_DEATH                  0
#define EQ_KILLSPAWN_TRIGGER_COMBAT                 1
#define EQ_KILLSPAWN_TRIGGER_EVADE                  2
#define EQ_KILLSPAWN_TRIGGER_OOCTIMER               3   // Fires after DelayMinMS of continuous out-of-combat time
#define EQ_KILLSPAWN_TRIGGER_SPAWN                  4   // Fires when the creature appears alive (first spawn, respawn, or its grid loading back in)
#define EQ_KILLSPAWN_TRIGGER_PROXIMITY              5   // Fires for each player who walks within TriggerRadius
#define EQ_KILLSPAWN_TRIGGER_HAIL                   6   // Fires when a player talks to the creature
#define EQ_KILLSPAWN_TRIGGER_COMBATTIMER            7   // Fires every DelayMinMS while the creature is in combat, at its current victim.  Its requirements are judged when it fires

#define EQ_KILLSPAWN_WATCH_FLAG_EVADE               0x01
#define EQ_KILLSPAWN_WATCH_FLAG_OOCTIMER            0x02
#define EQ_KILLSPAWN_WATCH_FLAG_SPAWN               0x04
#define EQ_KILLSPAWN_WATCH_FLAG_PROXIMITY           0x08
#define EQ_KILLSPAWN_WATCH_FLAG_ROOT                0x10    // Held in place by a root row, which has to be put back whenever a root spell wearing off clears it
#define EQ_KILLSPAWN_WATCH_FLAG_ATTACKER            0x20    // Can be turned on a player by an attackplayer row, and goes back to its own faction once that fight is over
#define EQ_KILLSPAWN_WATCH_FLAG_COMBATTIMER         0x40
#define EQ_KILLSPAWN_ATTACKER_FACTION_GRACE_MS      5000    // How long a creature turned on a player keeps the hostile faction when the fight never actually starts
#define EQ_KILLSPAWN_PROXIMITY_CHECK_MS             1000    // How often a proximity trigger creature looks for players who walked in
#define EQ_KILLSPAWN_PROXIMITY_HEIGHT_DIVISOR       3.0f    // The vertical reach of a proximity trigger is its radius divided by this, so it stays on its own floor
#define EQ_KILLSPAWN_FOLLOW_DISTANCE                2.0f
#define EQ_KILLSPAWN_NO_Z                           -1000000.0f // A height condition that isn't set

#define EQ_PRESENCE_GROUP_MAX_OTHER_CREATURES       4       
#define EQ_PRESENCE_GROUP_SUPPRESSED_RESPAWN_IN_SEC 604800  // A week, so a presence group primary held down by a stand-in only comes back when the group asks for it

#define EQ_CYCLE_SPAWN_CHECK_INTERVAL_IN_MS         30000   // How often each map checks that its spawn cycles are still moving
#define EQ_CYCLE_SPAWN_PENDING_WINDOW_IN_SEC        300     // Respawn times within this window of a cycle respawn count as the cycle already moving

#define EQ_CREATURE_EMOTE_EVENT_LEAVECOMBAT         0
#define EQ_CREATURE_EMOTE_EVENT_ENTERCOMBAT         1
#define EQ_CREATURE_EMOTE_EVENT_ONDEATH             2
#define EQ_CREATURE_EMOTE_EVENT_AFTERDEATH          3
#define EQ_CREATURE_EMOTE_EVENT_HAILED              4
#define EQ_CREATURE_EMOTE_EVENT_KILLEDPC            5   // Was #9 in TAKP, but made sense here
#define EQ_CREATURE_EMOTE_EVENT_KILLEDNPC           6
#define EQ_CREATURE_EMOTE_EVENT_ONSPAWN             7
#define EQ_CREATURE_EMOTE_EVENT_ONDESPAWN           8
#define EQ_CREATURE_EMOTE_EVENT_RANDOMTIMER         10  // From EQ quest scripts, Param1/Param2 is min/max interval in MS
#define EQ_CREATURE_EMOTE_EVENT_PROXIMITY           11  // Param1 = radius in yards, Param2 = cooldown in MS

// Same as TAKP's EQ::constants::EmoteTypes
#define EQ_CREATURE_EMOTE_TYPE_SAY                  0
#define EQ_CREATURE_EMOTE_TYPE_EMOTE                1
#define EQ_CREATURE_EMOTE_TYPE_SHOUT                2
#define EQ_CREATURE_EMOTE_TYPE_PROXIMITY            3

#define EQ_CREATURE_EMOTE_PROXIMITY_CHECK_MS        1000   // How often a proximity emote creature searches for a nearby player
#define EQ_CREATURE_EMOTE_PROXIMITY_MIN_COOLDOWN_MS 5000   // Minimum time between next proxy emote (avoids spam)

#define EQ_NONE                                     -1
#define EQ_GRID_CIRCULAR                            0
#define EQ_GRID_RANDOM_10                           1
#define EQ_GRID_RANDOM                              2
#define EQ_GRID_PATROL                              3
#define EQ_GRID_ONE_WAY_REPOP                       4
#define EQ_GRID_RAND_5_LOS                          5
#define EQ_GRID_ONE_WAY_DEPOP                       6
#define EQ_GRID_CENTER_POINT                        7
#define EQ_GRID_RANDOM_CENTER_POINT                 8
#define EQ_GRID_RANDOM_PATH                         9

#define EQ_GRID_PAUSE_TYPE_RANDOM_HALF              0       // EQ grid pause types (grid.type2)
#define EQ_GRID_PAUSE_TYPE_FULL                     1
#define EQ_GRID_PAUSE_TYPE_RANDOM                   2

#define EQ_MOVEMENT_RESUME_DELAY_IN_MS              1000    // A mover waits this long before carrying on after combat (the EQ server's minimum loiter)
#define EQ_MOVEMENT_ARRIVE_DISTANCE                 1.0f    // Within this many yards of a point counts as there
#define EQ_MOVEMENT_MAX_TRAVEL_LEGS                 10      // A trip to one point is given up as arrived after this many cut short paths
#define EQ_MOVEMENT_RANDOM_PATH_DEFAULT_PAUSE_IN_SEC 38     // A random path's pause at its destination when no waypoint sets one (EQ server value)
#define EQ_MOVEMENT_LOS_HEIGHT                      2.0f    // Line of sight to waypoints is checked this far above the floor
#define EQ_MOVEMENT_ROAM_RETURN_HOME_PERCENT        5       // Chance a roamer heads back to its spawn point instead of a new point (EQ server value)
#define EQ_MOVEMENT_ROAM_CEILING_START_HEIGHT       2.0f    // The ceiling above a roam spawn point is looked for from this far above it
#define EQ_MOVEMENT_ROAM_CEILING_SEARCH             150.0f  // How far up the ceiling above a roam spawn point is looked for
#define EQ_MOVEMENT_ROAM_CEILING_CLEARANCE          0.3f    // A roam point's floor is looked for from this far under that ceiling
#define EQ_MOVEMENT_ROAM_GROUND_SEARCH              300.0f  // How far down a roam point's floor is looked for
#define EQ_MOVEMENT_DEFAULT_RANDOM_TIMER_IN_MS      14000   // The EQ server's random timer when its range is empty
#define EQ_ZONE_LINE_KEPT_Z_LIFT                    0.5f    // Yards added to a height a zone line keeps from the player
#define EQ_ZONE_LINE_GROUND_SEARCH_UP               20.0f   // How far above a kept height a zone line looks for the next zone's ground
#define EQ_ZONE_LINE_GROUND_SEARCH_DOWN             60.0f   // How far below a kept height a zone line looks for the next zone's ground
#define EQ_ZONE_LINE_ARRIVAL_GROUND_LIFT            0.05f   // Yards a zone line arrival is put over the ground, so the client's floor test can't miss it
#define EQ_ZONE_LINE_ARRIVAL_CLEARANCE              0.5f    // Yards past the edge of a zone line box that an arrival inside one is moved to (a short step back re-enters it)
#define EQ_ZONE_LINE_ARRIVAL_LOS_HEIGHT             1.5f    // Height over the ground that a moved arrival needs a clear line from the original spot at
#define EQ_ZONE_LINE_ARRIVAL_MAX_MOVES              4       // Most zone line boxes an arrival is moved out of, one after another

#define EQ_CROUCH_COLLISION_HEIGHT_SCALE            0.5f    // Crouched height as a share of standing height (EQ ducking needs half the headroom); the client does the shrinking
#define EQ_CROUCH_STAND_UP_HEADROOM_MARGIN          0.1f    // Extra room needed above the standing head height to stand up from a crouch

#define EQ_CARRIED_LIGHT_TYPE_COUNT                 15      // EQ light types 1-15, each with its own light source aura (CarriedLightSpellIDStart + type - 1)
#define EQ_CARRIED_LIGHT_REFRESH_TIME_IN_MS         1000    // How often a player's carried light is re-checked, since moving items around the backpack has no hook

#define EQ_FORAGE_TYPE_FOOD                         0
#define EQ_FORAGE_TYPE_DRINK                        1
#define EQ_FORAGE_TYPE_BAIT                         2
#define EQ_FORAGE_TYPE_OTHER                        3

#define EQ_CREATURE_CUSTOMDATA_RANGEDATTACK         "EQRangedAtk"
#define EQ_CREATURE_CUSTOMDATA_COMBATABILITY        "EQCombatAbility"
#define EQ_PLAYER_CUSTOMDATA_LOSSOFCONTROLIMMUNITY  "EQLossOfControlImmunity"
#define EQ_FEAR_BREAK_CHECK_INTERVAL_IN_MS          6000
#define EQ_BLIND_BREAK_CHECK_INTERVAL_IN_MS         6000
#define EQ_WIPE_HATE_LIST_TICK_INTERVAL_IN_MS       6000
#define EQ_WIPE_HATE_LIST_FULL_CHANCE_BELOW_LEVEL   17  // TAKP: a target under this level always forgets
#define EQ_WIPE_HATE_LIST_LEVEL_BONUS_MAX_LEVEL     53  // TAKP: the level bonus slides from here down to the level above

// Kinds of control a creature ability can take away from a player
enum EverQuestLossOfControlCategory
{
    EQ_LOSS_OF_CONTROL_NONE         = 0,
    EQ_LOSS_OF_CONTROL_STUN         = 1,
    EQ_LOSS_OF_CONTROL_FEAR         = 2,
    EQ_LOSS_OF_CONTROL_CHARM        = 3,
    EQ_LOSS_OF_CONTROL_MESMERIZE    = 4,
    EQ_LOSS_OF_CONTROL_CONFUSE      = 5,
    EQ_LOSS_OF_CONTROL_CATEGORY_COUNT = 6
};
#define EQ_CREATURE_CUSTOMDATA_SUMMON               "EQSummon"
#define EQ_CREATURE_CUSTOMDATA_UNSTICK              "EQUnstick"
#define EQ_CREATURE_CUSTOMDATA_SOCIALAGGRO          "EQSocialAggro"
#define EQ_CREATURE_CUSTOMDATA_EMOTE                "EQEmote"
#define EQ_CREATURE_CUSTOMDATA_KILLSPAWNWATCH       "EQKillSpawnWatch"
#define EQ_CREATURE_CUSTOMDATA_VULAKLOCK            "EQVulakLock"
#define EQ_CREATURE_CUSTOMDATA_DEFENDPLAYERWATCH    "EQDefendPlayerWatch"
#define EQ_CREATURE_CUSTOMDATA_AGGROPOSITION        "EQAggroPos"
#define EQ_CREATURE_CUSTOMDATA_AGROZBLOCK           "EQAgroZBlock"
#define EQ_CREATURE_CUSTOMDATA_PETOVERFLOWSPELLS    "EQPetOverflowSpells"
#define EQ_CREATURE_CUSTOMDATA_FEARDIMINISH         "EQFearDiminish"
#define EQ_UNIT_CUSTOMDATA_SNAREDIMINISH            "EQSnareDiminish"

#define EQ_SNARE_DIMINISHING_RETURNS_RESET_TIME_IN_MS   15000   // Same reset the core uses for diminishing return

#define EQ_AGRO_Z_BLOCK_SUPPRESS_MS                 2000

#define EQ_DEFEND_PLAYERS_CHECK_MS                  2000
#define EQ_DEFEND_PLAYERS_SEARCH_RADIUS             15.0f

#define EQ_PLAYER_CUSTOMDATA_TRACKING               "EQTracking"
#define EQ_TRACKING_ADDON_ROWS_PER_MESSAGE          4       // List rows batched per addon message to stay under client chat limits
#define EQ_TRACKING_LOST_DISTANCE_MULTIPLIER        1.25f   // Fraction of max track distance a tracked creature can stray before the trail goes cold
#define EQ_TRACKING_FOUND_DISTANCE                  15.0f   // Within this many yards, the tracked creature counts as found
#define EQ_TRACKING_SCAN_MIN_INTERVAL_MS            2000    // Minimum time between track scans for one player (guards against command spam)

#define EQ_PLAYER_CUSTOMDATA_CLASSAURA              "EQClassAura"
#define EQ_PLAYER_CUSTOMDATA_GAMEFORM               "EQGameForm"    // Research 36-X2 (EverQuestPlayerGameFormState)
#define EQ_PLAYER_CUSTOMDATA_COMBATSKILL            "EQCombatSkill"     // Research 38-P (EverQuestPlayerCombatSkillState)
#define EQ_PLAYER_CUSTOMDATA_STARTOPTION            "EQStartOption"
#define EQ_PLAYER_CUSTOMDATA_FIRSTLOGINSTARTITEMS   "EQFirstLoginStartItems"   // Research 18 chunk 18.5 (EverQuestFirstLoginStartItemsState)
#define EQ_PLAYER_CUSTOMDATA_QUESTFACTION           "EQQuestFaction"
#define EQ_PLAYER_CUSTOMDATA_MOVEWHILECASTING       "EQMoveWhileCasting"
#define EQ_PLAYER_CUSTOMDATA_MOUNTINERTIA           "EQMountInertia"
#define EQ_PLAYER_CUSTOMDATA_ITEMENCHANTMEMORY      "EQItemEnchantMemory"
#define EQ_PLAYER_CUSTOMDATA_CLIENTMOVESTATE        "EQClientMoveState"
#define EQ_PLAYER_CUSTOMDATA_TRAP                   "EQTrap"
#define EQ_PLAYER_CUSTOMDATA_TIMEDPORTTOKEN         "EQTimedPortToken"
#define EQ_TIMED_PORT_ARRIVAL_TOLERANCE_IN_YARDS    10.0f   // How far from a timed port's destination an arrival still counts as the port landing
#define EQ_ITEM_ENCHANT_MEMORY_MAX_PER_CHARACTER    100     // Ceiling on enchantments one character can have owed back to them
#define EQ_SLOTSHIFT_MAX_RING_SIZE                  16      // More versions than any slotshift ring has, so a bad ring in the data can't loop forever
#define EQ_QUEST_FACTION_RECHECK_INTERVAL_IN_MS     1000
#define EQ_CLASS_AURA_GEAR_REFRESH_INTERVAL_MS      2000    // Gear and pet based class auras rescan on this interval since some ways they change have no hook
#define EQ_CLASS_AURA_MANA_CHECK_INTERVAL_MS        500     // How often the Enchanter mana threshold is checked
#define EQ_SPELL_ID_AUTO_SHOT                       75
#define EQ_SPELL_ID_BLOCK                           107     // The WoW passive that grants the block skill (the only spell with SPELL_EFFECT_BLOCK)

#define EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT             11      // Visible equipment slots carried by SMSG_MIRRORIMAGE_DATA, in packet order
// 18.15c-L (MWDevNotes research 18-15f-PLAN.md section 2): the Norrath look on the character list (world 5's identity entry), packed little endian:
// u8 version, u8 ChrRaceID, u16 scale x1000, u8 sex, skin (eye color), face, hair style, hair color, facial hair, u8 slotCount, u8 slotStride, then
// per slot u8 INVSLOT + u32 display id.  The client's copies are in MWCharSelectLook.h: a change changes both
#define EQ_ENUM_LOOK_VERSION                        1
#define EQ_ENUM_LOOK_HEADER_SIZE                    12
#define EQ_ENUM_LOOK_SLOT_STRIDE                    5
#define EQ_ENUM_LOOK_FIRST_MIRROR_SLOT              2       // v1 sends the mirror slots from body (index 2) to tabard (index 10): no head, no shoulders
#define EQ_ENUM_LOOK_SLOT_COUNT                     (EQ_MIRROR_IMAGE_ITEM_SLOT_COUNT - EQ_ENUM_LOOK_FIRST_MIRROR_SLOT)

// Vulak`Aerr (Temple of Veeshan) spawns perma-rooted and "locked" (unattackable, non-aggro) until every required dragon is dead, matching Velious-era EQ
#define EQ_VULAK_CREATURE_TEMPLATE_ID               55045
#define EQ_VULAK_LOCK_RECHECK_MS                    3000

class EverQuestCreatureOnkillReputation
{
public:
    uint32 CreatureTemplateID = 0;
    uint8 SortOrder = 0;
    uint32 FactionID = 0;
    int32 KillRewardValue = 0;
};

class EverQuestSpell
{
public:
    uint32 SpellID = 0;
    uint32 AuraDurationBaseInMS = 0;
    uint32 AuraDurationAddPerLevelInMS = 0;
    uint32 AuraDurationMaxInMS = 0;
    uint32 AuraDurationCalcMinLevel = 0;
    uint32 AuraDurationCalcMaxLevel = 0;
    uint32 RecourseSpellID = 0;
    uint32 SpellIDCastOnMeleeAttacker = 0;
    uint32 FocusBoostType = 0;
    uint32 PeriodicAuraSpellID = 0;
    uint32 PeriodicAuraSpellRadius = 0;
    uint32 MaleFormSpellID = 0;
    uint32 FemaleFormSpellID = 0;
    uint32 EffectFailChancePercent = 0;
    uint32 EffectFailableType = 0;
    bool StunUsesBashKickChance = false;
    uint32 SpellIDCastOnTargetWhenStunLands = 0;
    bool AuraStaysOnSecondaryClassSwitch = false;
    uint32 MinTargetLevel = 0;
    uint32 MaxCreatureTargetLevel = 0;
    bool BlockedOnRaidBossTargets = false;  // A class's highest crowd control, which has no level cap but can't be used on raid bosses or minibosses
    int32 ResistDiff = 0;
    uint32 HasteType = EQ_HASTE_TYPE_NONE;
    int32 ModFactionRepValue = 0;
    uint8 IllusionFormAlignment = EQ_FACTION_ALIGNMENT_NONE;
    uint32 IllusionFormEQRaceID = 0;
    bool PersistOnClassChange = false;
    uint8 IllusionObjectClass = EQ_ILLUSION_OBJECT_CLASS_NONE;
    float ManaGainSpellPowerCoefficient = 0.0f;
    bool DamageIsFixed = false;
    float IntensifyingRampStartMultipliers[MAX_SPELL_EFFECTS] = { }; // Per spell effect index.  First tick as a fraction of the average tick for an EQ intensifying ("Splurt") formula, 0 = no ramp
    uint32 CasterVisualKitID = 0; // SpellVisualKit played on a creature caster when the spell goes off (instant dragon breaths, whose own visual leaves it out)
    bool CreatureLossOfControlGrantsImmunity = false; // When a creature lands this spell's stun, fear, charm or mesmerize on a player, the player gets a short immunity to it
    uint8 EQResistType = 0; // EQ resist type (1 Magic, 2 Fire, 3 Cold, 4 Poison, 5 Disease) whose resist the target rolls against, 0 = no EQ resist roll
    uint32 LearnLevel = 0; // The level a player learns it at, which BaseLevel doesn't hold for a spell whose growth is anchored at level 60
    uint32 EQSpellID = 0;
    uint16 EQSkill = 0; // Research 38: the TAKP skill ID of an EverQuest combat skill spell (the buttons and the passives), 0 = none
    uint32 FocusTraits = 0; // What item focus limits ask about the EQ spell, set by the converter's SpellFocusTraits
    uint32 IdentityTraitSpellID = 0; // On a racial guise's form spell: the hidden aura with the vision and regeneration that race's illusion has, for the identity look
    bool IsCreatureDamageBaked = false; // A creature's copy with its spell damage multiplier already in the amounts, so only the world boss multiplier is added
    bool IsEQPartialResistCapable = false; // TAKP IsPartialCapableSpell, so only a deep resist roll fully resists it
};

class EverQuestIllusionObject
{
public:
    float X = 0;
    float Y = 0;
    float Z = 0;
    uint32 DisplayID = 0;
    bool IsTree = false;
};

class EverQuestCreature
{
public:
    uint32 CreatureTemplateID = 0;
    bool CanShowHeldLootItems = 0;
    bool CanShowHeldLootShields = 0;
    uint32 SpawnLimit = 0;
    bool RangedAttackEnabled = false;
    uint32 RangedAttackMinRange = 0;
    uint32 RangedAttackMaxRange = 0;
    int32 RangedAttackDamageModPct = 0;
    float AgroSocialDistanceMod = 1.0f;
    bool EnrageEnabled = false;
    uint32 EnrageHPPct = 0;
    uint32 EnrageDurationInMS = 0;
    uint32 EnrageCooldownInMS = 0;
    bool FlurryEnabled = false;
    uint32 FlurryChancePct = 0;
    bool RampageEnabled = false;
    uint32 RampageChancePct = 0;
    uint32 RampageRange = 0;
    uint32 RampageDamagePct = 0;
    bool WildRampageEnabled = false;
    uint32 WildRampageChancePct = 0;
    uint32 WildRampageMaxTargets = 0;
    uint32 WildRampageDamagePct = 0;
    uint32 AttackRoundTimeInMS = 0;
    uint32 DifficultyType = EQ_CREATURE_DIFFICULTY_NORMAL;
    bool GossipIsOnlyFromHailText = false;
    float SpellDamageMultiplier = 1.0f;
    uint8 LevelEQ = 0;
    uint8 MaxLevelEQ = 0;
    uint32 GossipHelloAchievementID = 0;
    uint32 DefaultHeldMainhandItemID = 0; // Shown when the loot gives nothing to hold (EQ's d_melee_texture weapon models)
    uint32 DefaultHeldOffhandItemID = 0;
    uint32 VendorBuyPriceMod = EQ_VENDOR_PRICE_MOD_SCALE; // A greedy vendor charges more (ten-thousandths of the item's buy price)
    uint32 VendorSellPriceMod = EQ_VENDOR_PRICE_MOD_SCALE; // And pays less (ten-thousandths of the item's sell price)
    uint32 EQBodyType = 0; // EQ's body type and race, which a weapon's bane damage is against
    uint32 EQRaceID = 0;
};

class EverQuestCreatureSpawnPoint
{
public:
    uint32 CreatureGUID = 0;
    uint32 MapID = 0;
    uint32 SpawnPointID = 0;
    uint32 SpawnGroupID = 0;
    uint32 SpawnGroupLimit = 0;
    uint32 CycleRespawnTimeSec = 0;
    uint32 CycleChance = 0;
};

class EverQuestCycleSpawnCandidate
{
public:
    ObjectGuid::LowType CreatureGUID = 0;
    uint32 Chance = 0;
};

class EverQuestCycleSpawnGroup
{
public:
    uint32 MapID = 0;
    uint32 SpawnGroupID = 0;
    uint32 SpawnGroupLimit = 1;
    uint32 CycleRespawnTimeSec = 1;
    map<uint32, vector<EverQuestCycleSpawnCandidate>> CandidatesBySpawnPointID;
};

class EverQuestCreatureKillSpawn
{
public:
    uint32 ID = 0;
    uint32 TriggerCreatureTemplateID = 0;
    uint8 TriggerTypeID = EQ_KILLSPAWN_TRIGGER_DEATH;
    uint32 MapID = 0;
    uint8 ActionType = EQ_KILLSPAWN_ACTION_SPAWN;
    uint32 TargetCreatureTemplateID = 0;
    float Chance = 100;
    uint32 AltGroup = 0;
    uint32 AltID = 0;
    float AltWeight = 0;
    bool SpawnAtCorpse = false;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
    uint32 DelayMinMS = 0;
    uint32 DelayMaxMS = 0;
    uint32 OnlyIfNotAliveCreatureTemplateID = 0;
    vector<uint32> RequireDeadCreatureTemplateIDs;
    vector<uint32> RequireAliveCreatureTemplateIDs;
    bool AddToHateList = false;
    uint32 TriggerMinLevel = 0;
    uint32 TriggerMaxLevel = 0;
    uint32 RespawnTimeSec = 0;
    bool RespawnUsesRaidLockout = false; // The row asked for the raid boss respawn window, which inside a raid instance means the instance lockout
    float TriggerRadius = 0;
    uint32 SpellID = 0;
    uint32 PathListID = 0;
    uint8 ArrivalBehavior = EQ_KILLSPAWN_ARRIVAL_NONE;
    bool IsPersistent = false; // A spawn that stands in for a real spawn point, so the event spawn lifetime backstop leaves it alone
    string SayText;
    unordered_map<uint32, vector<ObjectGuid::LowType>> TargetSpawnIDsByMapID; // Spawn rows differ between the open world zone and its raid instance copy, so respawn targets resolve per map
    float TriggerMinZ = EQ_KILLSPAWN_NO_Z;      // The row only fires while the trigger creature stands at or above this height
    float TriggerMaxZ = EQ_KILLSPAWN_NO_Z;      // ... at or below this height
    float TriggerCrossZ = EQ_KILLSPAWN_NO_Z;    // ... on the other side of this height from its spawn point (pulled to another floor)
    unordered_set<uint32> TargetSpawnPointIDs;  // EQ spawn point IDs (mod_everquest_creature_spawn_point), for callspawns rows
};

class EverQuestCreaturePresenceSpawnPoint
{
public:
    ObjectGuid::LowType SpawnID = 0;
    float PositionX = 0;
    float PositionY = 0;
};

class EverQuestCreaturePresenceGroup
{
public:
    uint32 ID = 0;
    uint32 MapID = 0;
    uint32 PrimaryCreatureTemplateID = 0;
    vector<uint32> OtherCreatureTemplateIDs;
    uint32 CheckIntervalMS = 0;
    unordered_map<uint32, vector<EverQuestCreaturePresenceSpawnPoint>> PrimarySpawnPointsByMapID;
};

class EverQuestPendingKillSpawnAction
{
public:
    int32 RemainingMS = 0;
    uint8 ActionType = EQ_KILLSPAWN_ACTION_SPAWN;
    uint32 TargetCreatureTemplateID = 0;
    ObjectGuid::LowType RespawnSpawnID = 0;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
    uint32 OnlyIfNotAliveCreatureTemplateID = 0;
    bool DespawnNearestToPositionOnly = false;
    bool AddToHateList = false;
    uint32 RespawnTimeSec = 0;
    bool RespawnUsesRaidLockout = false;
    vector<ObjectGuid::LowType> RespawnTargetSpawnIDs;
    ObjectGuid KillerGUID;
    ObjectGuid MoverGUID;
    uint32 PathListID = 0;
    uint32 GameObjectEntryID = 0;
    uint32 GameObjectLifetimeSec = 0;
    string SayText;
    ObjectGuid SpeakerGUID;
    ObjectGuid ListenerGUID;
    bool UseMoverPositionX = false;
    bool UseMoverPositionY = false;
    bool UseMoverPositionZ = false;
    bool UseMoverOrientation = false;
    ObjectGuid AssaultTargetGUID;
    uint32 SpellID = 0;
    uint8 ArrivalBehavior = EQ_KILLSPAWN_ARRIVAL_NONE;
    uint8 StandState = 0;
    bool SpeakToWholeMap = false; // EQ shouts reach the whole zone
    bool DespawnMoverOnly = false; // Only the creature that set the trigger off goes away, not every creature of its template
    bool HoldsUntilSourceReturns = false; // A persistent despawn: what it takes away stays away until the creature it waits on is back (EverQuestMod::GetKillSpawnHoldUntilTime)
    float Radius = 0;   // Slay area and callspawns rows: how far they reach
    unordered_set<uint32> TargetSpawnPointIDs;
    vector<uint32> RequireDeadCreatureTemplateIDs;  // Checked when the action runs, for rows whose requirements can't be judged when the trigger fires
    vector<uint32> RequireAliveCreatureTemplateIDs;
    ObjectGuid SourceCreatureGUID; // The creature whose trigger queued this, so a spawn trigger that fires again can call off what its last run left waiting
    uint32 PassesRemaining = 0;
    ObjectGuid::LowType SourceSpawnID = 0; // A placed creature gets a new GUID each time it is created again, so its spawn point is what identifies it across those
    uint8 SourceTriggerTypeID = EQ_KILLSPAWN_TRIGGER_DEATH;
};

class EverQuestPendingArrivalAction
{
public:
    ObjectGuid MoverGUID;
    float DestinationX = 0;
    float DestinationY = 0;
    float DestinationZ = 0;
    float DestinationOrientation = 0;
    bool HasDestinationOrientation = false;
    uint32 ElapsedMS = 0;
    uint32 TimeoutMS = EQ_REACTION_WALK_TIMEOUT_MS;
    uint32 SavedNpcFlags = 0;
    bool HasSavedNpcFlags = false;
    bool ReissueMoveWhenStalled = false;
    bool IsPreciseArrival = false;
    bool HasReissuedMove = false;
    uint32 StallCheckRemainingMS = 0;
    vector<EverQuestPendingKillSpawnAction> ActionsOnArrival;
};

class EverQuestPendingReactionSpawn
{
public:
    uint32 CreatureTemplateID = 0;
    uint32 MapID = 0;
    uint32 InstanceID = 0;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
    bool EnforceUniqueSpawn = false;
};

class EverQuestEventSpawnLifetime
{
public:
    ObjectGuid CreatureGUID;
    uint64 DespawnAtGameTimeMS = 0;
};

class EverQuestPendingGateReturn
{
public:
    ObjectGuid PlayerGUID;
    uint8 TetherType = EQ_TETHER_TYPE_GATE;
    uint32 MapID = 0;
    uint32 InstanceID = 0;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
};

class EverQuestPendingWorldBossKillAnnouncement
{
public:
    std::string CreatureName;
    std::string KillerPlayerName;
    uint32 KillerGuildID = 0;
};

class EverQuestLoadedCreatureEquippedVisualItems
{
public:
    uint32 MainhandItemID = 0;
    uint32 OffhandItemID = 0;
    bool IsDualWielding = false;
};

class EverQuestCreatureRangedAttackState : public DataMap::Base
{
public:
    float MinRange = 0.0f;
    float MaxRange = 0.0f;
    int32 DamageModPct = 0;
    uint32 SwingTimerRemainingMS = 0;
};

// Per player, only ever touched on the player's own map thread
class EverQuestPlayerLossOfControlImmunityState : public DataMap::Base
{
public:
    uint64 ImmuneUntilGameTimeMS[EQ_LOSS_OF_CONTROL_CATEGORY_COUNT] = { 0, 0, 0, 0, 0, 0 };
};

class EverQuestCreatureCombatAbilityState : public DataMap::Base
{
public:
    bool EnrageEnabled = false;
    uint32 EnrageHPPct = 0;
    uint32 EnrageDurationInMS = 0;
    uint32 EnrageCooldownInMS = 0;
    bool FlurryEnabled = false;
    uint32 FlurryChancePct = 0;
    bool RampageEnabled = false;
    uint32 RampageChancePct = 0;
    float RampageRange = 0.0f;
    uint32 RampageDamagePct = 0;
    bool WildRampageEnabled = false;
    uint32 WildRampageChancePct = 0;
    uint32 WildRampageMaxTargets = 0;
    uint32 WildRampageDamagePct = 0;
    uint32 AttackRoundTimeInMS = 0;
    bool IsEnraged = false;
    uint32 EnrageDurationRemainingMS = 0;
    uint32 EnrageCooldownRemainingMS = 0;
    uint32 SpecialAttackTimerRemainingMS = 0;
    uint32 ActiveSwingDamageModPct = 100;
};

class EverQuestCreatureSummonState : public DataMap::Base
{
public:
    uint32 CooldownRemainingMS = 0;
};

class EverQuestCreatureUnstickState : public DataMap::Base
{
public:
    float AnchorX = 0.0f;
    float AnchorY = 0.0f;
    bool HasAnchor = false;
    uint32 StuckTimerMS = 0;
    uint32 SettleRemainingMS = 0;
    uint32 TeleportAttemptsUsed = 0;
};

class EverQuestWipeHateListEvent : public BasicEvent
{
public:
    EverQuestWipeHateListEvent(Creature* owner) : Owner(owner) {}
    bool Execute(uint64 eventTime, uint32 diff) override;

private:
    Creature* Owner;
};

// Rechecks running songs against the instruments once an equip has finished, since a swap between two equipped slots fires the equip hook while the other item is still out
class EverQuestBardSongInstrumentRecheckEvent : public BasicEvent
{
public:
    EverQuestBardSongInstrumentRecheckEvent(Player* owner) : Owner(owner) {}
    bool Execute(uint64 eventTime, uint32 diff) override;

private:
    Player* Owner;
};

class EverQuestCreatureSocialAggroState : public DataMap::Base
{
public:
    uint32 RecallTimerMS = 0;
    bool IsHarmonyTakeover = false; // The mod took this fight's assist calls away from the core so a lulled creature is not pulled in
};

class EverQuestCreatureAggroPositionState : public DataMap::Base
{
public:
    float X = 0.0f;
    float Y = 0.0f;
    float Z = 0.0f;
    float Orientation = 0.0f;
    bool HasPosition = false;
};

class EverQuestCreatureFearDiminishingReturnState : public DataMap::Base
{
public:
    uint32 Level = 0;                 // 0 = full duration, 1 = half, 2 = quarter, 3 = immune
    uint32 LastApplyTimeMS = 0;
    uint32 ResetWindowInMS = 0;
};

class EverQuestUnitSnareDiminishingReturnState : public DataMap::Base
{
public:
    uint32 Level = 0;                 // 0 = full duration, 1 = half, 2 = quarter, 3 = immune
    uint32 LastApplyTimeMS = 0;
    uint32 ResetWindowInMS = 0;
};

class EverQuestCreatureAgroZBlockState : public DataMap::Base
{
public:
    ObjectGuid BlockedVictimGUID;
    bool DropPending = false;
    uint32 SuppressRemainingMS = 0;
    bool RestoreAggressiveReactState = false;
};

class EverQuestPendingSummonRequest
{
public:
    ObjectGuid CasterGUID;
    string CasterName;
    uint32 MapID = 0;
    uint32 ZoneID = 0;
    float X = 0.0f;
    float Y = 0.0f;
    float Z = 0.0f;
};

class EverQuestCreatureEmote
{
public:
    uint8 EventType = 0;
    uint8 EmoteType = 0;
    float ChancePct = 100;
    int32 Param1 = 0;
    int32 Param2 = 0;
    string EmoteText;
};

class EverQuestCreatureEmoteState : public DataMap::Base
{
public:
    bool WasAlive = false;
    uint32 RandomTimerRemainingMS = 0;
    uint32 ProximityCheckRemainingMS = 0;
    uint32 ProximityCooldownRemainingMS = 0;
};

class EverQuestPetOverflowSpellState : public DataMap::Base
{
public:
    uint8 LastAppliedLevel = 0;
};

class EverQuestCreatureKillSpawnWatchState : public DataMap::Base
{
public:
    bool WasInCombat = false;
    uint32 OocTimerRemainingMS = 0; // 0 = not yet armed
    uint32 OocTimerFireCount = 0;   // Steps the alt groups that play in order instead of rolling
    uint32 CombatTimerRemainingMS = 0; // 0 = not yet armed
    bool HasFiredSpawnTrigger = false;
    uint32 ProximityCheckRemainingMS = 0;
    bool HasFiredOneTimeProximity = false;
    bool HasSeededProximity = false;    // Players already standing inside when the creature appears did not walk in, so the first look only notes who is there
    bool IsScriptRooted = false;        // Held in place by a root row
    set<ObjectGuid> PlayerGUIDsInProximity;
    bool IsOnAttackPlayerFaction = false;   // Put on the kill-on-sight faction by an attackplayer row
    bool HasFoughtOnAttackPlayerFaction = false;
    uint32 AttackPlayerFactionGraceRemainingMS = 0;
};

class EverQuestVulakLockState : public DataMap::Base
{
public:
    bool WasAlive = false;
    bool Unlocked = false;
    uint32 RecheckRemainingMS = 0;
};

class EverQuestItemTemplate
{
public:
    uint32 ItemTemplateEntryID = 0;
    uint32 ItemTemplateEntryIDForNPCEquip = 0;
    uint32 WornEffectSpellID = 0;
    uint32 AllowedEQClassMask = 0;
    bool NeverLootStack = false;                                    // Loot drops of this item are split into single copies so each can go to a different player
    uint32 SlotshiftNextItemTemplateEntryID = 0;                    // Version of this item that Slotshift Transform turns it into, or 0 if it can't slotshift
    uint32 BaneDamage = 0;                                          // Added to each hit of this weapon against a creature of the EQ body type or race below
    uint32 BaneEQBodyType = 0;
    uint32 BaneEQRaceID = 0;
};

class EverQuestAuctionRealmFilter
{
public:
    string Payload;                                                 // Kept verbatim so it can be echoed back to the addon and written to the database unchanged
    uint8 GlobalMode = EQ_AUCTION_REALM_BOTH;                       // Covers item classes the auction house has no category for at all (quest items, keys, reagents)
    unordered_map<uint32, uint8> ModeByItemClassID;                 // Covers subclasses the auction house has no subcategory for (obsolete weapon types, bucklers)
    unordered_map<uint64, uint8> ModeByItemClassAndSubClassKey;     // Key is (itemClassID << 32) | itemSubClassID
    bool FiltersAnything = false;                                   
};

class EverQuestAuctionSearchScan
{
public:
    bool Active = false;
    string SearchKey;                                               // Every field of the request except which page was asked for, plus the filters, so a repeat of the same search is answered from what is already in hand
    uint32 RequestedListFrom = 0;                                   // Row the client asked to start at, counted in kept rows rather than raw ones
    bool ResultsReady = false;                                      // The auction house has been read and KeptEntries is the finished, sorted answer
    bool AwaitingResponse = false;
    uint32 StaleResponsesToDiscard = 0;                             // Answers still in flight for a search that has since been replaced
    vector<string> KeptEntries;                                     // Rows that passed, in the order the client asked for them
    bool ApplyEQClassFilter = false;
    uint32 EQClassBits = 0;                                         // The player's EQ class bits
    bool EQClassBitsKnown = false;
    EverQuestAuctionRealmFilter RealmFilter;
    bool ApplyRealmFilter = false;
    AuctionHouseFaction ListFaction = AuctionHouseFaction::Alliance;
    AuctionHouseSearchInfo SearchInfo;
    AuctionHousePlayerInfo PlayerInfo;
};

class EverQuestGearSwapCandidate
{
public:
    uint32 ItemTemplateID = 0;
    uint32 ItemDisplayID = 0;
};

class EverQuestIllusionCharacter
{
public:
    uint32 EQRaceID = 0;
    uint8 Gender = 0;
    uint8 ChrRaceID = 0;
    uint32 DisplayID = 0;
    uint32 AltDisplayID = 0;
    uint32 FaceCount = 0;
    bool IsRobeCapable = false;
    float Scale = 1.0f; // Object scale applied with the display and the race's display rows stay at scale 1 (see the converter's GetDBCDisplayScale)
    uint32 CorpseDisplayID = 0;
};

// 18.15c-L: one character's row of the character list's EverQuest read (AddCharacterOriginsToEnumPacket's query), kept for OnPlayerCharEnumLooks
class EverQuestEnumLookRow
{
public:
    uint32 EQRaceID = 0;            // mod_everquest_character_settings.eqRace as stored (0 for a character that goes by its guise)
    uint32 FaceID = 0;
    uint8 HairStyle = 0;
    uint8 HairColor = 0;
    uint8 FacialHair = 0;
    uint8 EyeColor = 0;
    uint8 StartOption = 0;
    uint8 Race = 0;                 // characters.race and class: the guise chain's create info, as in the world
    uint8 Class = 0;
    uint8 Gender = 0;               // World 5's identity gender, else characters.gender (Player::GetIdentityGender's offline rule)
    uint32 PlayerFlags = 0;
    std::string EquipmentCache;
};

class EverQuestPlayerIllusionState
{
public:
    uint32 FormSpellID = 0;
    uint32 RefreshTimerMS = 0;
    const EverQuestIllusionCharacter* CharacterEntry = nullptr; // Set when the form's EQ race renders as a dressed character model instead of a pre-baked gear display
    uint8 CharacterFaceByte = 0;
    bool CharacterUsingAltDisplay = false;
    uint64 CharacterGearSignature = 0;
};

// The player picked no light at all: it stays that way until they pick one
constexpr uint32 EQ_CARRIED_LIGHT_CHOICE_NONE = 0xFFFFFFFF;

class EverQuestPlayerCarriedLightState
{
public:
    uint32 RefreshTimerMS = EQ_CARRIED_LIGHT_REFRESH_TIME_IN_MS; // Starts due, so the first update after tracking begins checks right away
    vector<ObjectGuid> PendingCorpseRefreshGUIDs; // Corpses whose light this player's next update re-checks, after loot left them some way other than a plain loot
    uint32 ChosenLightItemTemplateID = 0; // The light the player picked from the character sheet, 0 for no choice, EQ_CARRIED_LIGHT_CHOICE_NONE for no light
    bool ChosenLightLoaded = false; // The choice was read from the database (the interface asks for it as it starts)
};

class EverQuestCorpseIllusionRestoreData
{
public:
    uint32 NativeDisplayID = 0;
};

// These need to sync with the converter's values (ClassAuraSpellType.cs)
enum EverQuestClassAuraSpellType : uint32
{
    EQ_CLASSAURA_SPELL_ENCHANTER_PASSIVE = 0,
    EQ_CLASSAURA_SPELL_ENCHANTER_AURA = 1,
    EQ_CLASSAURA_SPELL_ENCHANTER_FOCUS = 2,
    EQ_CLASSAURA_SPELL_BARD_PASSIVE = 3,
    EQ_CLASSAURA_SPELL_BARD_AURA = 4,
    EQ_CLASSAURA_SPELL_BARD_INSTRUMENT = 5,
    EQ_CLASSAURA_SPELL_MONK_PASSIVE = 6,
    EQ_CLASSAURA_SPELL_MONK_AURA = 7,
    EQ_CLASSAURA_SPELL_MONK_LIGHT_ARMOR = 8,
    EQ_CLASSAURA_SPELL_MONK_HEAVY_ARMOR = 9,
    EQ_CLASSAURA_SPELL_RANGER_PASSIVE = 10,
    EQ_CLASSAURA_SPELL_RANGER_AURA = 11,
    EQ_CLASSAURA_SPELL_RANGER_FOCUS = 12,
    EQ_CLASSAURA_SPELL_RANGER_COMPOUND_INJURY = 13,
    EQ_CLASSAURA_SPELL_ROGUE_PASSIVE = 14,
    EQ_CLASSAURA_SPELL_ROGUE_AURA = 15,
    EQ_CLASSAURA_SPELL_ROGUE_EXPLOIT = 16,
    EQ_CLASSAURA_SPELL_PALADIN_PASSIVE = 17,
    EQ_CLASSAURA_SPELL_PALADIN_AURA = 18,
    EQ_CLASSAURA_SPELL_PALADIN_HEAL = 19,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_PASSIVE = 20,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_AURA = 21,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_EDGE = 22,
    EQ_CLASSAURA_SPELL_WARRIOR_PASSIVE = 23,
    EQ_CLASSAURA_SPELL_WARRIOR_AURA = 24,
    EQ_CLASSAURA_SPELL_WIZARD_PASSIVE = 25,
    EQ_CLASSAURA_SPELL_WIZARD_AURA = 26,
    EQ_CLASSAURA_SPELL_WIZARD_FOCUS = 27,
    EQ_CLASSAURA_SPELL_MAGICIAN_PASSIVE = 28,
    EQ_CLASSAURA_SPELL_MAGICIAN_AURA = 29,
    EQ_CLASSAURA_SPELL_MAGICIAN_PET_PASSIVE = 30,
    EQ_CLASSAURA_SPELL_MAGICIAN_OWNER_FOCUS = 31,
    EQ_CLASSAURA_SPELL_MAGICIAN_PET_FURY = 32,
    EQ_CLASSAURA_SPELL_NECROMANCER_PASSIVE = 33,
    EQ_CLASSAURA_SPELL_NECROMANCER_AURA = 34,
    EQ_CLASSAURA_SPELL_NECROMANCER_MARK = 35,
    EQ_CLASSAURA_SPELL_CLERIC_PASSIVE = 36,
    EQ_CLASSAURA_SPELL_CLERIC_AURA = 37,
    EQ_CLASSAURA_SPELL_CLERIC_CADENCE = 38,
    EQ_CLASSAURA_SPELL_CLERIC_HASTE = 39,
    EQ_CLASSAURA_SPELL_DRUID_PASSIVE = 40,
    EQ_CLASSAURA_SPELL_DRUID_AURA = 41,
    EQ_CLASSAURA_SPELL_DRUID_REGROWTH = 42,
    EQ_CLASSAURA_SPELL_SHAMAN_PASSIVE = 43,
    EQ_CLASSAURA_SPELL_SHAMAN_AURA = 44,
    EQ_CLASSAURA_SPELL_SHAMAN_WARSPIRIT = 45,
    EQ_CLASSAURA_SPELL_SHAMAN_VIGOR = 46,
    EQ_CLASSAURA_SPELL_CAST_SPEED_HELPER = 47,
    EQ_CLASSAURA_SPELL_DRUID_NATURES_BALANCE_FIRE = 48,
    EQ_CLASSAURA_SPELL_WARRIOR_UNRELENTING_ASSAULT = 49,
    EQ_CLASSAURA_SPELL_WARRIOR_RIPOSTE = 50,
    EQ_CLASSAURA_SPELL_RANGER_REFLEX = 51, // Was the Bard's Virtuoso Vigor until the slot was reused
    EQ_CLASSAURA_SPELL_MONK_CHI_SURGE = 52,
    EQ_CLASSAURA_SPELL_PALADIN_DEFLECTION = 53,
    EQ_CLASSAURA_SPELL_ROGUE_LUCKY_STRIKE = 54,
    EQ_CLASSAURA_SPELL_ROGUE_LUCKY_STRIKE_HELPER = 55,
    EQ_CLASSAURA_SPELL_DRUID_NATURES_BALANCE_COLD = 56,
    EQ_CLASSAURA_SPELL_DRUID_NATURES_BALANCE_NATURE = 57,
    EQ_CLASSAURA_SPELL_DRUID_ENTANGLE_STRIKE = 58,
    EQ_CLASSAURA_SPELL_SHAMAN_WARSPIRIT_VIGOR = 59,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_BLOOD_DEBT = 60,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_BLOOD_DEBT_CHARGE = 61,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_BLOOD_DEBT_HEAL = 62,
    EQ_CLASSAURA_SPELL_NECROMANCER_SHADOW_EXCHANGE = 63,
    EQ_CLASSAURA_SPELL_RANGER_COMPOUND_INJURY_MOVING = 64,
    EQ_CLASSAURA_SPELL_MAGICIAN_DETONATE_SUMMONED = 65,
    EQ_CLASSAURA_SPELL_MAGICIAN_DETONATE_SUMMONED_BLAST = 66,
    EQ_CLASSAURA_SPELL_CLERIC_RADIANCE = 67,
    EQ_CLASSAURA_SPELL_CLERIC_RADIANCE_FREE_MANA = 68,
    EQ_CLASSAURA_SPELL_WIZARD_INTENSIFIED_SKYFALL = 69,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_BLOOD_DEBT_VITALITY = 70,
    EQ_CLASSAURA_SPELL_DRUID_NATURES_BALANCE_SHADOW = 71,
    EQ_CLASSAURA_SPELL_DRUID_NATURES_BALANCE_ARCANE = 72,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_FOCUS = 73,
    EQ_CLASSAURA_SPELL_SHADOWKNIGHT_FOCUS_MANA = 74,
    EQ_CLASSAURA_SPELL_BEASTLORD_PASSIVE = 75,
    EQ_CLASSAURA_SPELL_BEASTLORD_AURA = 76,
    EQ_CLASSAURA_SPELL_BEASTLORD_PET_PASSIVE = 77,
    EQ_CLASSAURA_SPELL_VAH_SHIR_INSTINCTS = 78,
    EQ_CLASSAURA_SPELL_TYPE_COUNT = 79
};

class EverQuestPlayerClientMoveState : public DataMap::Base
{
public:
    bool ClientRooted = false;
    bool ClientHovering = false;
    bool HoverHeldBack = false;     // The player has hover, but the client was kept off it until the root ends
};

class EverQuestPlayerMoveWhileCastingState : public DataMap::Base
{
public:
    bool Enabled = true;
};

// The horse inertia setting, copied onto the player so the map thread reads it without the runtime state lock
class EverQuestPlayerMountInertiaState : public DataMap::Base
{
public:
    bool Enabled = true;
};

class EverQuestRememberedItemEnchant
{
public:
    uint32 ItemEntry = 0;
    uint32 EnchantID = 0;
    uint32 Count = 0;
};

// Permanent enchantments owed back to item versions that a slotshift or transform destroyed, mirroring mod_everquest_character_item_enchant_memory.
// Lives on the player rather than in a mod wide container, so only the thread that owns this player ever touches it and no lock is needed
class EverQuestPlayerItemEnchantMemoryState : public DataMap::Base
{
public:
    bool Loaded = false;
    std::vector<EverQuestRememberedItemEnchant> RememberedEnchants;
};

// A rain's later waves are a spell of their own that the rain's cloud casts every few seconds, long after the cast itself was priced
struct EverQuestNaturesBalanceRainPayout
{
    uint32 WaveSpellID = 0;
    uint32 Percent = 0;
    uint64 CastAtMS = 0;
    uint32 PayoutWindowInMS = 0;
};

// Research 38-P: a combat skill passive holder's queued swings, run on the holder's own update (UpdateCombatSkillsForPlayer), never inside the swing that
// earned them.  InModuleSwing is set while one of them swings, so that swing rolls no Double Attack and the victim no Riposte (Lane Core's M1)
class EverQuestPlayerCombatSkillState : public DataMap::Base
{
public:
    std::vector<ObjectGuid> PendingRiposteTargets;  // Each riposte's attacker, a counter swing each (at most EQ_RIPOSTE_PENDING_TARGETS_MAX)
    ObjectGuid PendingOffhandDoubleTarget;          // A doubled off-hand swing's target (3.3.5 extra attacks are main hand only)
    bool InModuleSwing = false;
};

class EverQuestPlayerStartOptionState : public DataMap::Base
{
public:
    uint8 StartOption = 0;
    uint16 EQRaceID = 0;
    uint8 EQStartChoice = 0;
    uint8 EQStartSecondClass = 0;
    uint8 EQHairStyle = 0;
    uint8 EQHairColor = 0;
    uint8 EQFacialHair = 0;
    uint8 EQEyeColor = 0;
    // Research 18 chunk 18.5: the EQ class of the start row (eqRace, EQStartClass, EQStartChoice), stored at a creation with the core create block
    // (mod_everquest_character_settings.eqStartClass).  0 (every older character): the class byte's class map base class, as before
    uint8 EQStartClass = 0;
};

// Research 18 chunk 18.5 (design check F1): the EQ classes whose start items the first login of a set made at creation (MW_CHARACTER_FLAG_SET_AT_CREATE)
// just gave, so the core's first activation of them (Player::ActivateClassesMadeAtCreate, right after OnPlayerLogin) does not also owe them through
// pendingStartItemEQClass.  Memory only, on the player; set in OnPlayerLogin's first-login block and erased in OnPlayerFirstLogin, so a class taken on
// later in the session is owed its items as before.  The world thread (the login)
class EverQuestFirstLoginStartItemsState : public DataMap::Base
{
public:
    std::set<uint8> GivenEQClassIDs;
};

// Research 18 chunk 18.5: one row of the converter's mod_everquest_eqrace_alignment (PlayerEQRaceAlignments.csv): the alignments the EQ race may be
// created with, by MW alignment (MWClassAlignment: 1 Good, 2 Neutral, 3 Evil), and whether its start rows are filtered by their own alignment (Erudite)
class EverQuestEQRaceAlignment
{
public:
    bool AllowedByMWAlignment[MAX_MW_ALIGNMENTS] = { };
    bool TownsByAlignment = false;
};

// 29-E2c (research 29 spec D1226): the character's own EverQuest identity as the Ability Link apparition wears it, resolved once by
// EverQuestMod::TryResolveEQIdentityForApparition for both of the Norrath handler's apparition answers, so they always agree
class EverQuestApparitionIdentity
{
public:
    EverQuestIllusionCharacter const* Character = nullptr;  // The character model of the identity's EQ race at the native gender
    EverQuestPlayerStartOptionState OriginState;            // The creation page's picks (their look bytes count only for their own EQ race)
    uint32 EQRaceID = 0;
    uint8 NativeGender = 0;
    bool FromGuise = false;         // False: OriginState.EQRaceID (the creation page); true: the guise chain below
    uint32 GuiseItemID = 0;
    uint32 GuiseFormSpellID = 0;
};

// What the EverQuest character creation page adds to the end of the create, race change and faction change packets
class EverQuestPlayerCreateData
{
public:
    uint8 EQRaceID = 0;
    uint8 StartChoice = 0;
    uint8 SecondClass = 0;
    uint8 Face = 0;
    uint8 HairStyle = 0; // These four are the character bytes the illusion character's mirror data sends
    uint8 HairColor = 0;
    uint8 FacialHair = 0;
    uint8 EyeColor = 0; // The skin byte
};

// Research 36-X2: moved out of EverQuestPlayerClassAuraState, so the class aura removal does not take the Adventurer's form flag with it
class EverQuestPlayerGameFormState : public DataMap::Base
{
public:
    bool WasInGameIdentityForm = false;         // In a game identity form (MergedWorlds' Ragnarok Online form) at the last update
};

class EverQuestPlayerClassAuraState : public DataMap::Base
{
public:
    uint32 GearRefreshTimerMS = 0;
    uint32 ManaCheckTimerMS = 0;
    bool WasMoving = false;
    uint32 MovingAccumulatedMS = 0;
    uint32 StillAccumulatedMS = 0;
    uint32 PendingCastAdjustSpellID = 0;        // The spell whose successful cast spends the readied cleric / shadow knight charge
    bool PendingCadenceConsume = false;
    bool PendingEdgeConsume = false;
    bool PendingChiSurgeConsume = false;
    uint32 PendingEdgeNoGlobalCooldownSpellID = 0; // An instant cast readied by Spellsword's Edge, whose global cooldown is lifted once the cast is prepared
    uint32 PendingToggleOffSpellID = 0;            // A toggle that turns off through its own cast (Spellsword's Focus), taken off once that cast goes through
    uint32 PendingFocusSpellID = 0;                // A cast Spellsword's Focus applies to, which picks up the added cooldown once it goes off
    bool PendingFocusIsStockSpell = false;         // That cast is a stock WoW spell, which the mod makes instant itself (EQ spells get that from a spell mod)
    uint64 ChiSurgeReadyAtMS = 0;
    uint64 LuckyStrikeReadyAtMS = 0;
    uint64 NextUnrelentingAssaultStackAtMS = 0;
    ObjectGuid PendingRiposteTargetGUID;
    uint32 NaturesBalancePendingSpellID = 0;
    uint32 NaturesBalancePendingPercent = 0;
    uint64 NaturesBalancePendingAtMS = 0;
    uint32 NaturesBalancePendingGrantType = EQ_CLASSAURA_SPELL_TYPE_COUNT;
    std::vector<EverQuestNaturesBalanceRainPayout> NaturesBalanceRainPayouts; // Rains still falling, whose later waves are paid what their cast was priced at
    uint64 BloodDebtDamageTaken = 0;            // Raw damage taken since the last spend or timeout (the stored percent and cap are applied when read)
    uint64 BloodDebtLastDamageTakenAtMS = 0;
    bool BloodDebtFullVisualPlayed = false;
    bool BloodDebtChargeTimerSynced = false;    // The charge buff's timer was last set from the hit at BloodDebtChargeTimerHitAtMS
    uint64 BloodDebtChargeTimerHitAtMS = 0;
    bool PaladinFullBlockSwingPending = false;      // A melee swing at the paladin was sized in ModifyMeleeDamage and its outcome roll is still to come
    ObjectGuid PaladinFullBlockSwingAttackerGUID;
    bool PaladinFullBlockSwingForced = false;       // That swing was chosen as a full block, and its damage was zeroed
    uint8 PaladinFullBlockSwingDamageIndex = 0;     // Damage types of the swing seen so far (a player's weapon can carry two)
    uint32 PaladinFullBlockSwingAmount = 0;         // What the zeroed swing would have done after armor
    float PaladinFullBlockSwingBlockScale = 1.0f;   // Applied to the ordinary block chance when the swing was not chosen, so the overall block rate holds
    ObjectGuid PaladinFullBlockLandedAttackerGUID;  // A forced full block waiting on its proc for the combat log line and the deflection
    uint32 PaladinFullBlockLandedAmount = 0;
};

class EverQuestPlayerTrackingState : public DataMap::Base
{
public:
    ObjectGuid TrackedCreatureGUID;
    std::string TrackedCreatureName;
    float MaxTrackDistance = 0;
    uint32 PulseTimerMS = 0;
    uint64 LastScanMSTime = 0;
};

class EverQuestPet
{
public:
    int32 CreatingSpellID = 0;
    int32 NamingType = 0;
    uint32 CreatureTemplateID = 0;
    int32 SummonPropertiesID = 0;
    uint32 MainhandItemTemplateID = 0;
    uint32 OffhandItemTemplateID = 0;
};

class EverQuestPlayerCreateInfo
{
public:
    uint8 RaceID = 0;
    uint8 ClassID = 0;
    uint32 MapID = 0;
    uint32 ZoneID = 0;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
    uint32 IllusionItemID = 0;
    uint32 StartAchievementID = 0;
    uint8 StartOption = 0;
    uint8 DefaultSecondClass = 0;
    uint32 ExtraStartItemID = 0;
    uint8 Alignment = EQ_FACTION_ALIGNMENT_NONE; // Only for a start from the EverQuest character creation page, which goes by EQ race
};

class EverQuestQuestCompletionReputation
{
public:
    uint32 QuestTemplateID = 0;
    uint8 SortOrder = 0;
    uint32 FactionID = 0;
    int32 CompletionRewardValue = 0;
};

class EverQuestQuestFactionRequirement
{
public:
    uint32 FactionID = 0;
    uint8 MinimumFactionRank = 0;
};

class EverQuestPlayerQuestFactionState : public DataMap::Base
{
public:
    uint32 RecheckTimerMS = 0;
};

class EverQuestQuestReaction
{
public:
    uint32 ID = 0;
    uint32 QuestTemplateID = 0;
    int ReactionType = 0;
    bool UsePlayerX = false;
    bool UsePlayerY = false;
    bool UsePlayerZ = false;
    float AddedPlayerX = 0;
    float AddedPlayerY = 0;
    bool UsePlayerOrientation = false;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
    uint32 CreatureTemplateID = 0;
    uint32 QuestgiverCreatureTemplateID = 0;
    uint32 DelayInMS = 0;
    uint32 PathListID = 0;
    uint32 GameObjectEntryID = 0;
    uint32 GameObjectLifetimeSec = 0;
    string SayText;
    bool UseNpcX = false;
    bool UseNpcY = false;
    bool UseNpcZ = false;
    bool UseNpcOrientation = false;
    bool MovementIsRun = false;
    bool FiresOnArrival = false;
};

class EverQuestGossipReaction
{
public:
    uint32 GossipCreatureTemplateID = 0;
    uint32 NpcTextID = 0;
    uint32 OptionID = 0;
    string OptionText;
    int ReactionType = 0;
    string SayText;
    uint32 TargetCreatureTemplateID = 0;
    bool UsePlayerX = false;
    bool UsePlayerY = false;
    bool UsePlayerZ = false;
    float AddedPlayerX = 0;
    float AddedPlayerY = 0;
    bool UsePlayerOrientation = false;
    bool UseNpcX = false;
    bool UseNpcY = false;
    bool UseNpcZ = false;
    bool UseNpcOrientation = false;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
    uint32 DelayInMS = 0;
    uint32 PathListID = 0;
    uint32 GameObjectEntryID = 0;
    uint32 GameObjectLifetimeSec = 0;
    uint32 RequiredQuestID = 0;
    float RequiredNearX = 0;
    float RequiredNearY = 0;
    float RequiredNearZ = 0;
    float RequiredNearDistance = 0;
    bool MovementIsRun = false;
    bool FiresOnArrival = false;
    uint32 SpellID = 0;
    uint32 ItemTemplateID = 0;
};

// A place that sends whoever is standing there to another zone on a fixed schedule, like the spires in Norrath and the Nexus
class EverQuestTimedPort
{
public:
    uint32 MapID = 0;
    float X = 0;
    float Y = 0;
    float Z = 0;
    float Radius = 0;
    uint32 DestinationMapID = 0;
    float DestinationX = 0;
    float DestinationY = 0;
    float DestinationZ = 0;
    float DestinationOrientation = 0;
    uint32 CycleInSeconds = 0;
    uint32 OffsetInSeconds = 0;
    uint32 RequiredItemTemplateID = 0; // Destroyed on use, and anyone without one is left behind
    string MissingItemText;
    uint64 LastCycleNumber = 0;
};

// A line shown ahead of a timed port.  With no radius, it reaches everyone on the map
class EverQuestTimedPortWarning
{
public:
    uint32 MapID = 0;
    float X = 0;
    float Y = 0;
    float Radius = 0;
    uint32 CycleInSeconds = 0;
    uint32 OffsetInSeconds = 0;
    string Text;
    uint64 LastCycleNumber = 0;
};

class EverQuestTriggeredQuestKillSpawn
{
public:
    uint32 TriggerCreatureTemplateID = 0;
    uint32 TargetCreatureTemplateID = 0;
    float PositionX = 0;
    float PositionY = 0;
    float PositionZ = 0;
    float Orientation = 0;
};

class EverQuestCreatureLootEntry
{
public:
    uint32 ItemTemplateID = 0;
    float Chance = 0;
    uint32 ItemMultiplier = 1;
    uint32 ItemCharges = 1;
};

class EverQuestCreatureLootGroup
{
public:
    uint32 LootGroupID = 0;
    uint32 GroupMultiplier = 1;
    uint32 GroupMultiplierMin = 0;
    float GroupProbability = 100;
    uint32 DropLimit = 0;
    uint32 MinDrop = 0;
    vector<EverQuestCreatureLootEntry> Entries;
};

class EverQuestTransportShipTrigger
{
public:
    uint32 TriggeringShipGameObjectEntryTemplateID = 0;
    uint32 TriggeredShipGameObjectTemplateEntryID = 0;
    uint32 TriggeringNodeID = 0;
    uint32 TriggerActivateNodeID = 0;
};

class EverQuestRegisteredShip
{
public:
    GameObject* ShipGameObject = nullptr;
    uint32 MapID = 0;
};

class EverQuestCreatureInstance
{
public:
    uint32 CreatureGUID = 0;
    int8 WanderType = 0;
    int8 PauseType = 0;
    uint32 MapID = 0;
    uint32 WaypointListID = -1;
    bool DoesRoam = false;
    float RoamMinX = 0;
    float RoamMaxX = 0;
    float RoamMinY = 0;
    float RoamMaxY = 0;
    float RoamMinZ = 0;
    float RoamMaxZ = 0;
    uint32 RoamMinDelayInMS = 0;
    uint32 RoamMaxDelayInMS = 0;
};

class EverQuestCreatureWaypoint
{
public:
    uint32 MapID = 0;
    uint32 WaypointID = 0;
    uint32 Number = 0;
    float X = 0;
    float Y = 0;
    float Z = 0;
    uint32 PauseInSec = 0;
    float Heading = -1.0f; // WoW orientation to face on arrival, or -1 to keep facing the way it walked
    bool IsCenterPoint = false;
};

#define EQ_MOUNT_SADDLE_REST_SPELL_ID               97695
#define EQ_SPELL_ID_YAULP_V                         94243   // Yaulp V and VI have a mana regen part, and EQ doesn't let it run from a saddle
#define EQ_SPELL_ID_YAULP_VI                        95021
#define EQ_TRAP_CHECK_INTERVAL_IN_MS                1000
#define EQ_TRAP_TRIGGER_LIFETIME_IN_MS              10000
#define EQ_TRAP_TRIGGER_FACTION                     14      // Monster: it needs to count as an enemy of whoever walked in
#define EQ_TRAP_REARM_PRUNE_INTERVAL_IN_SECONDS     600     // How often re-arm times that have run out are dropped, as instance copies come and go
#define EQ_TRAP_MESSAGE_RANGE_IN_EQ_UNITS           100.0f  // TAKP's Trap::Trigger tells everyone this close to whoever set it off (times the world scale for yards)

class EverQuestTrap
{
public:
    uint32 ID = 0;
    float X = 0;
    float Y = 0;
    float Z = 0;
    float Radius = 0;
    float MaxZDifference = 0;
    uint32 ChancePercent = 0;
    uint32 SpellID = 0;
    uint32 LevelEQ = 0;     // TAKP's trap level, which it casts at (stretched like a creature's)
    uint32 RespawnInSeconds = 0;
    uint32 RespawnVarianceInSeconds = 0;
};

class EverQuestPlayerTrapState : public DataMap::Base
{
public:
    uint32 MSSinceCheck = 0;
};

#define EQ_PLAYER_CUSTOMDATA_FORBIDDENAREA          "EQForbiddenArea"
#define EQ_FORBIDDEN_AREA_CHECK_INTERVAL_IN_MS      2000

// A box in a zone where no player may be, as a way past a raid's gates (Vex Thal's Stop_Cheating: its rooftops and under its water floor).  A player found
// in one is slain, as TAKP's Cazic Touch on them did.  Kept for the open world map and found from any instance copy of it
class EverQuestForbiddenArea
{
public:
    uint32 ID = 0;
    float MinX = 0;
    float MaxX = 0;
    float MinY = 0;
    float MaxY = 0;
    float MinZ = 0;
    float MaxZ = 0;
    uint32 SpellID = 0;     // Cast at the player for its look before they are slain, if set
    string Message;         // Sent to the player as they are slain, if set
    uint32 RequireCombatWithCreatureTemplateID = 0; // When set, the box only takes players fighting a creature of this template (Thall Va Xakra pulled outside)
};

class EverQuestPlayerForbiddenAreaState : public DataMap::Base
{
public:
    uint32 MSSinceCheck = 0;
};

// A timed port's token, taken as the player leaves and given back unless they land on the far side, since a far teleport can still be turned back on arrival
class EverQuestPlayerTimedPortTokenState : public DataMap::Base
{
public:
    uint32 ItemTemplateID = 0;
    uint32 DestinationMapID = 0;
    float DestinationX = 0.0f;
    float DestinationY = 0.0f;
    float DestinationZ = 0.0f;
};

class EverQuestDiscipline
{
public:
    uint32 SpellID = 0;
    uint32 ReuseInSeconds = 0;
    bool IsTimed = true;                                    // One at a time: a running timed discipline holds the next one back, a waiting one is replaced
    unordered_map<uint8, uint8> UseLevelsByEQClassID;
};

class EverQuestAutoLearnSpell
{
public:
    uint8 EQClassID = 0;
    uint8 RaceID = 0;
    uint8 WOWClassID = 0;
    uint32 SpellID = 0;
    uint8 Level = 1;
    uint32 ReqSpellID = 0;                                  // Learned only once this spell is learned, 0 = none (research 27, 27-T3, D1067: Piercing Backstab (Feral) needs 86922)
};

class EverQuestForageZoneItem
{
public:
    uint32 MapID = 0;
    uint32 ItemTemplateID = 0;
    uint32 Chance = 0;
    uint32 ForageType = EQ_FORAGE_TYPE_FOOD;
};

class EverQuestAdventurerLossSnapshot
{
public:
    bool Exists = false;
    uint32 LossTimestamp = 0;
    uint8 LossSecondaryClass = EQ_EQCLASS_NONE;
    uint8 LevelsByEQClass[EQ_EQCLASS_HIGHEST_ID + 1] = {};
};

class EverQuestAdventurerRestoreReport
{
public:
    bool Succeeded = false;
    std::string FailureReason;
    // Set when the restore's commit failed after the live items were taken off: the caller logs the character out WITHOUT a save, so the
    // in-memory state (items gone) is never written over what the database still holds
    bool NeedsLogoutWithoutSave = false;
    bool HadLevelSnapshot = false;
    uint32 ItemsMailed = 0;
    uint32 MailsSent = 0;
    uint32 ClassLevelsChanged = 0;
    vector<std::string> Notes;
};

// MW-DEV stage 8 chunk 8.7: what the Adventurer restore does with one Norrath class's recorded level (EverQuestMod::GetAdventurerRestoreLevelActionForPlayer)
enum EverQuestAdventurerLevelAction : uint8
{
    EQ_ADVENTURER_LEVEL_SAME        = 0,    // at the recorded level already
    EQ_ADVENTURER_LEVEL_PRIMARY     = 1,    // the active Primary: the character's level (GiveLevel)
    EQ_ADVENTURER_LEVEL_SECONDARY   = 2,    // the active Secondary: its own level (Player::SetClassRealLevel)
    EQ_ADVENTURER_LEVEL_HELD        = 3,    // held and not active: its record (Player::SetHeldClassLevel)
    EQ_ADVENTURER_LEVEL_NOTE        = 4     // nothing changed, said why (None, the Bonus, a class no longer held or never brought over)
};

class EverQuestAdventurerStrippedItem
{
public:
    Item* StrippedItem = nullptr;
    std::string SourceDescription;
    bool WasLiveOnPlayer = false;
};

class EverQuestZoneSafePoint
{
public:
    uint32 MapID = 0;
    float X = 0;
    float Y = 0;
    float Z = 0;
    float Orientation = 0;
};

// An EQ zone line's own values: which axes (and facing) it keeps from the player instead of the teleport row's values.  Every EQ zone
// line has one, since the mod places every EQ zone line arrival
class EverQuestZoneLineKeepFlags
{
public:
    bool KeepX = false;
    bool KeepY = false;
    bool KeepZ = false;
    bool KeepOrientation = false;
};

// An EQ zone line's area trigger box, which an arrival on its map has to land outside of
class EverQuestZoneLineBox
{
public:
    uint32 AreaTriggerID = 0;
    float X = 0.0f;
    float Y = 0.0f;
    float Z = 0.0f;
    float Length = 0.0f;
    float Width = 0.0f;
    float Height = 0.0f;
    float Orientation = 0.0f;
};

class EverQuestZone
{
public:
    uint32 MapID = 0;
    bool AllowBind = true;
    int32 ExpansionID = 0;
    float MaxAgroZDistance = -1.0f;
    bool AllowEQMount = true;
    bool AllowOutdoorCast = true; // EQ's castoutdoor.  Unread since MW-DEV round 40 (only mounts keep an indoor rule: AllowEQMount); kept loaded
    bool AllowEQLevitate = true;
    bool IsAirless = false;
    uint32 InstanceRaidLowMapID = 0;
    bool InstanceRaidLowCoordinatorOnly = false; // The raid instance copy is entered only through its coordinator: zone lines and zone teleports keep to the open world
    uint32 InstanceDungeonMapID = 0;
    uint32 RequiredKeyItemID = 0;
};

class EverQuestZoneTeleportDestination
{
public:
    float X = 0;
    float Y = 0;
    float Z = 0;
};

// Where a player is (or last was) with respect to the raid instance copies of zones.  The last visited instance is remembered after leaving,
// so a zone line can put a player back with their raid
class EverQuestPlayerRaidLowInstanceState
{
public:
    uint32 RaidLowMapID = 0;
    uint32 InstanceID = 0;
    bool IsInside = false;
};

// Mirror of the group totals that KillRewarder builds in _InitGroupData, but gathered for every group member in the zone
// instead of only those inside the core's group reward distance
struct EverQuestZoneWideKillReward
{
    bool IsValid = false;
    uint32 AliveMemberCount = 0;
    uint32 AliveSumLevel = 0;
    uint8 MaxLevel = 0;
    uint8 MaxLevelIncludingTethered = 0;
    Player* MaxNotGrayMember = nullptr;
    uint8 MaxNotGrayMemberLevel = 0;
    bool IsFullXP = false;
    uint32 BaseExperience = 0;
    float GroupRate = 1.0f;
};

// Group totals KillRewarder::_InitGroupData builds
struct EverQuestGroupKillLevels
{
    bool AnythingDiffers = false;
    bool HaveCoreReference = false;
    uint8 CoreMaxLevel = 0;
    uint8 CoreReferenceLevel = 0;
    uint8 IntendedMaxLevel = 0;
    uint8 IntendedReferenceLevel = 0;
    Player* IntendedReferenceMember = nullptr;
    uint8 MaxLevelIncludingTethered = 0;
};

class EverQuestFaction
{
public:
    uint32 FactionTemplateID = 0;
    uint32 FactionID = 0;
    uint8 BaseAlignment = EQ_FACTION_ALIGNMENT_NONE;
    uint32 PredominantEQRaceID = 0;
    bool WillDefendFriendlyPlayers = false;
    bool DefendersWillAttackToDefendPlayer = false;
    uint32 DefendCombatFactionTemplateID = 0;
};

struct EverQuestReputationFactionInfo
{
    uint8 BaseAlignment = EQ_FACTION_ALIGNMENT_NONE;
    uint32 PredominantEQRaceID = 0;
    uint32 FactionTemplateID = 0;
};

struct EverQuestPlayerTempFactionBonus
{
    uint32 FactionID = 0;
    int32 Amount = 0;
    uint32 SpellID = 0;
    ObjectGuid TargetCreatureGUID;
};

class EverQuestCreatureDefendPlayerWatchState : public DataMap::Base
{
public:
    uint32 RecheckTimerMS = 0;
};

struct EverQuestDruidFormDisplay
{
    uint32 DisplayID = 0;
    float DisplayScale = 1.0f;
};

struct EverQuestPlayerControllerData
{
    uint32 GUID = 0;
    uint8 CurrentSecondClass = 0;
    uint8 NextSecondClass = 0;
    uint32 SecondaryExpPool = 0;
    // POOL-KEEP (Nathan 2026-12-21; Lane Core's review M1): the kept bonus experience pool's balance, read from the settings row once, when this cache
    // entry loads.  Each `.class poolspend` lowers it before its transaction is queued, so a second command never reads a balance the first
    // has not committed yet.  Never SecondaryExpPool, which stays 0 (PlayerSettings, Classes SetInitialEQClassesForPlayer)
    uint32 BonusPoolBalance = 0;
    uint32 IllusionFaceID = 0;
    bool ShowBardPulse = true;
    uint32 IssuedIllusionItemID = 0;
    bool HideWoWGear = false;
    bool DungeonModeInstanced = false;
    bool HailWindowOnRightClick = false;
    bool ShowDispelMessage = false;
    uint32 DispelMessageColor = EQ_DISPEL_MESSAGE_DEFAULT_COLOR;
    bool ShowMezBreakMessage = true;
    bool MoveWhileCasting = true;
    bool MountInertia = true;
    bool AdventurerDisqualified = false;
    uint32 DeathExpLost = 0;
    uint32 DeathExpRestGranted = 0;
    uint8 DeathExpLostSecondaryClass = 0;
    uint8 PendingStartItemEQClass = 0;
    // MW-DEV stage 5b (chunk 5b.2): the Primary's EverQuest class when the Primary is a Norrath class, else EQ_EQCLASS_NONE.  A copy of the class set's
    // Primary for the visible gear patch, which runs while ANOTHER player's update is built: written by SyncControllerFromClassRecordForPlayer on this
    // player's own thread and read by TryGetGearSwapPlayerState, both under RuntimeStateMutex
    uint8 PrimaryNorrathEQClass = 0;
    // MW-DEV stage 8 chunk 8.2: the same copy of the class set's Secondary and Bonus when they are Norrath classes (else EQ_EQCLASS_NONE), so the
    // stand-ins take the wearer's EverQuest classes from its class set (CacheClassSetEQClassesForPlayer writes all three, under RuntimeStateMutex)
    uint8 SecondaryNorrathEQClass = 0;
    uint8 BonusNorrathEQClass = 0;
    uint8 DruidFormBear = EQ_DRUID_FORM_BEAR_FACTION_DEFAULT;
    uint8 DruidFormCat = EQ_DRUID_FORM_CAT_FACTION_DEFAULT;
    uint8 DruidFormTravel = EQ_DRUID_FORM_TRAVEL_AZEROTH_CHEETAH;
    uint8 DruidFormTree = EQ_DRUID_FORM_TREE_AZEROTH_TREANT;
    uint8 DruidFormMoonkin = EQ_DRUID_FORM_MOONKIN_ON;
    uint8 MentorshipRole = EQ_MENTORSHIP_ROLE_NONE;
    uint8 MentorshipRealLevel = 0;
    uint32 MentorshipRealExperience = 0;
    float MentorshipBankedProgress = 0.0f;
    uint32 MentorshipPetNumber = 0;
    uint8 MentorshipPetRealLevel = 0;
};

// Each side of a mentorship relatiorship have a record
struct EverQuestMentorshipState
{
    ObjectGuid PartnerGUID;
    string PartnerName = "";
    uint8 Role = EQ_MENTORSHIP_ROLE_NONE;

    // Only the level adjusted side fills these in
    uint8 RealLevel = 0;
    uint32 RealExperience = 0;
    uint8 BorrowedLevel = 0;    // The level ApplyMentorshipLevelForPlayer last set (the anchor's .mentor status line prints the partner's; 0 until set)

    // A hunter pet is dragged down to the borrowed level with its owner, and the core only ever puts it back to within five levels of them, so which pet it was and the level it came in at are kept here
    uint32 PetNumber = 0;
    uint8 PetRealLevel = 0;

    // Only an apprentice fills these in.  Progress is a level plus how far into it the experience bar is
    float AnchorStartProgress = 0.0f;
    float BankedProgress = 0.0f;
    float SavedBankedProgress = 0.0f;

    // Anchor values
    uint8 AnchorLevel = 0;
    uint32 AnchorExperience = 0;
    uint32 AnchorCappedExperience = 0;

    // Control in case the character switched off exp
    bool RestoreNoExperienceFlag = false;

    // Other
    uint32 PendingQuestStarterItemEntry = 0;
    bool EndRequested = false;
    string EndReason = "";
    uint32 RecheckTimerInMS = 0;
    uint32 SaveTimerInMS = 0;
};

struct EverQuestMentorshipRequest
{
    ObjectGuid RequesterGUID;
    string RequesterName = "";
    uint8 RequesterRole = EQ_MENTORSHIP_ROLE_NONE;
    time_t ExpiresAtUnixTime = 0;
};

class EverQuestPlayerClassInfoItem
{
public:
    uint8 ClassID = 0;
    string ClassName = "";
    uint8 Level = 1;
};

struct EverQuestUnitHasteAuraEffect
{
    uint32 SpellID;
    ObjectGuid CasterGUID;
    uint8 EffectIndex;
    uint32 AuraType;
    int32 NaturalAmount;    // The amount the effect would apply if there were no cap
    uint32 HasteType;
};

struct EverQuestUnitAttackPowerAuraEffect
{
    uint32 SpellID;
    ObjectGuid CasterGUID;
    uint8 EffectIndex;
    uint32 AuraType;
    int32 NaturalAmount;    // The amount the effect would apply if it were the strongest one of its direction on the unit
    bool IsBardSong;        // Bard song effects only compete with other bard song effects
};

class EverQuestClassMap
{
public:
    uint8 WOWClassID;
    uint8 EQClassIDBase;
    uint8 EQClassIDDefaultSecond;
    uint32 EQClassIDEligibleSecondMask;
};

class EverQuestPendingSwingTimerRestore
{
public:
    bool IsActive = false;
    const void* SpellToken = nullptr;   // Only ever compared, never dereferenced
    ObjectGuid CasterGUID;
    float RemainingPercentByAttackType[MAX_ATTACK] = { -1.0f, -1.0f, -1.0f };
};

class EverQuestMod
{
private:
    EverQuestMod();
    unordered_map<ObjectGuid, EverQuestPlayerControllerData> ActivePlayerClassControllerDataByGUID;
    unordered_map<ObjectGuid, uint64> PendingEquipmentStorageCommitMSByGUID;
    std::mutex PendingStorageTransactionMutex;
    unordered_map<ObjectGuid, TransactionCallback> PendingStorageTransactionCallbacksByGUID;

public:
    bool IsEnabled;

    // Configs (from database)
    float ConfigWorldScale;
    uint32 ConfigBardMaxConcurrentSongs;
    bool ConfigSpellBuffLevelRestrictionsEnabled;
    int32 ConfigRainTargetHitCap = 4; 
    int32 ConfigRainTargetHitCapNoDirectDamage = 5;
    uint32 ConfigSystemMapDBCIDMin;
    uint32 ConfigSystemMapDBCIDMax;
    uint32 ConfigSystemSpellDBCIDMin;
    uint32 ConfigSystemSpellDBCIDMax;
    uint32 ConfigSystemQuestSQLIDMin;
    uint32 ConfigSystemQuestSQLIDMax;
    uint32 ConfigSystemCreatureTemplateIDMin;
    uint32 ConfigSystemCreatureTemplateIDMax;
    bool ConfigDeathKnightsStartLikeOtherClasses;
    bool ConfigDazeEnabledInEQZones;
    uint32 ConfigSystemGameObjectTemplateIDMin;
    uint32 ConfigSystemGameObjectTemplateIDMax;
    uint32 ConfigSystemShipEntryTemplateIDMin;
    uint32 ConfigSystemShipEntryTemplateIDMax;
    uint32 ConfigSystemInvisVsUndeadDetectSpellID;
    uint32 ConfigSystemInvisVsAnimalsDetectSpellID;
    uint32 ConfigSystemRangedAttackSpellID;
    uint32 ConfigSystemResistAdjustmentSpellID;
    uint32 ConfigSystemBlindWanderSpellID;
    uint32 ConfigSystemRoguePoisonMarkerSpellID;
    uint32 ConfigSystemInstrumentTotemCategoryIDWind = 0;
    uint32 ConfigSystemInstrumentTotemCategoryIDString = 0;
    uint32 ConfigSystemInstrumentTotemCategoryIDBrass = 0;
    uint32 ConfigSystemInstrumentTotemCategoryIDPercussion = 0;
    uint32 ConfigSystemInstrumentTotemCategoryIDAll = 0;
    uint32 ConfigSystemLegacyAchievementID;
    string ConfigSystemLegacyAchievementAccountCreatedBefore;
    uint32 ConfigSystemItemTemplateIDMin;
    uint32 ConfigSystemItemTemplateIDMax;
    uint32 ConfigSystemAdventurerAchievementID;
    uint32 ConfigSystemAdventurerAuraSpellID;
    uint32 ConfigSystemMentorshipMentorAuraSpellID;
    uint32 ConfigSystemMentorshipApprenticeAuraSpellID;
    uint32 ConfigSystemHearthstoneTetherSpellID;
    uint32 ConfigSystemPriestOfDiscordPortalCooldownSpellID;
    uint32 ConfigSystemClassChangeSpellID = 0;
    uint32 ConfigSystemCastSpeedHelperSpellID = 0;      // Research 36-X2 (D1741): the cast speed helper aura (EverQuest_CastAdjustments.cpp)
    uint32 ConfigSystemVahShirInstinctsSpellID = 0;     // Research 36-X2 (D1741): the Vah Shir racial passive
    bool ConfigSystemClassAuraEnabled = false;
    uint32 ConfigSystemClassAuraSpellIDs[EQ_CLASSAURA_SPELL_TYPE_COUNT] = { 0 };
    uint32 ConfigSystemClassAuraSpellIDMin = 0;
    uint32 ConfigSystemClassAuraSpellIDMax = 0;
    uint32 ConfigSystemClassAuraPrivateSpellFamilyID = 0;
    uint32 ConfigSystemClassAuraEnchanterFocusManaThresholdPercent = 80;
    uint32 ConfigSystemClassAuraBardInstrumentMeleeAutoAttackDamagePercent = 33;
    uint32 ConfigSystemClassAuraMonkChiSurgeCastTimeReductionPercent = 50;
    uint32 ConfigSystemClassAuraMonkChiSurgeMaxBaseCastTimeInMS = 5000;
    uint32 ConfigSystemClassAuraMonkChiSurgeReturnInMS = 10000;
    uint32 ConfigSystemClassAuraRogueLuckyStrikeCritPercent = 100;
    uint32 ConfigSystemClassAuraRogueLuckyStrikeCooldownInMS = 8000;
    uint32 ConfigSystemClassAuraMonkDoubleToTripleAttackChancePercent = 50;
    uint32 ConfigSystemClassAuraRangerCompoundInjuryDamagePercentPerStack = 1;
    uint32 ConfigSystemClassAuraRangerFocusReactivateCooldownInMS = 20000;
    uint32 ConfigSystemClassAuraPaladinHealSelfPercent = 15;
    uint32 ConfigSystemClassAuraPaladinBlockDeflectionDamagePercent = 15;
    uint32 ConfigSystemClassAuraPaladinFullBlockPercent = 10;
    uint32 ConfigSystemClassAuraPaladinUndeadDemonDoubleDamageChancePercent = 20;
    uint32 ConfigSystemClassAuraWarriorRiposteChancePercent = 5;
    uint32 ConfigSystemClassAuraWarriorUnrelentingAssaultStackIntervalInMS = 4000;
    uint32 ConfigSystemClassAuraWizardFocusStacksLostPerMovementEvent = 1;
    uint32 ConfigSystemClassAuraWizardFocusMovementIntervalInMS = 1000;
    uint32 ConfigSystemClassAuraWizardFocusStillIntervalInMS = 2000;
    uint32 ConfigSystemClassAuraNecromancerShadowExchangeMaxDistanceInYards = 100;
    uint32 ConfigSystemClassAuraMagicianDetonateSummonedPetHealthCostPercent = 50;
    uint32 ConfigSystemClassAuraNecromancerMarkDirectDamagePercentPerStack = 1;
    uint32 ConfigSystemClassAuraNecromancerMarkDotDamagePercentPerStack = 2;
    uint32 ConfigSystemClassAuraClericCadenceReductionPercent = 33;
    uint32 ConfigSystemClassAuraClericRadianceDamagePercent = 10;
    uint32 ConfigSystemClassAuraClericRadianceFreeManaHealthPercent = 20;
    uint32 ConfigSystemClassAuraDruidDirectHealRegenPercent = 20;
    uint32 ConfigSystemClassAuraDruidDirectHealRegenTickCount = 4;
    uint32 ConfigSystemClassAuraDruidNaturesBalanceDamagePercentPerStack = 10;
    uint32 ConfigSystemClassAuraDruidNaturesBalanceMinBaseCastTimeInMS = 500;
    uint32 ConfigSystemClassAuraDruidEntangleStrikeDamageTakenPercentPerStack = 1;
    uint32 ConfigSystemClassAuraDruidEntangleStrikeBehindDamagePercentPerStack = 2;
    uint32 ConfigSystemClassAuraShamanDotExtendInMS = 3000;
    uint32 ConfigSystemClassAuraShadowKnightBloodDebtDamageTakenStoredPercent = 5;
    uint32 ConfigSystemClassAuraShadowKnightBloodDebtMaxHealthPercent = 50;
    uint32 ConfigSystemClassAuraShadowKnightBloodDebtStoreDurationInMS = 20000;
    uint32 ConfigSystemClassAuraShadowKnightBloodDebtFullSpellVisualKitID = 0;
    uint32 ConfigSystemClassAuraShadowKnightFocusSpellFamilyFlag = 0;
    uint32 ConfigSystemClassAuraShadowKnightFocusCooldownFromBaseCastTimePercent = 150;
    float ConfigSystemSlowBossEffectivenessMod = 0.5f;
    uint32 ConfigSystemRaidBossRespawnVarianceInSec;
    uint32 ConfigSystemRaidMiniBossRespawnVarianceInSec = 0;
    uint32 ConfigSystemIntenseHealingExhaustionSpellID = 0;
    uint32 ConfigSystemMovementCastSnareSpellID = 0;
    // EverQuest combat skills (research 38; written by the converter, read by 38-P and 38-B)
    uint32 ConfigSystemCombatSkillDisarmDebuffSpellID = 0;
    uint32 ConfigSystemCombatSkillRiposteEffectSpellID = 0; // T1294: what a riposte shows, cast by the holder on itself before the counter swing
    // 34-A5 group C: the combat skill spells an EverQuest AA handler reads (0: skills off, or a world converted before group C)
    uint32 ConfigSystemCombatSkillBashSpellID = 0;
    uint32 ConfigSystemCombatSkillPiercingBackstabSpellID = 0;
    uint32 ConfigSystemCombatSkillPiercingBackstabFeralSpellID = 0;
    uint32 ConfigSystemCombatSkillFeignDeathSpellID = 0;
    uint32 ConfigSystemCombatSkillMendSpellID = 0;
    bool IsPiercingBackstabSpell(uint32 spellID) const { return spellID != 0 && (spellID == ConfigSystemCombatSkillPiercingBackstabSpellID || spellID == ConfigSystemCombatSkillPiercingBackstabFeralSpellID); }
    // The converter always writes these from its configuration (research 38-T); the defaults here match its accepted defaults (T444)
    uint32 ConfigSystemCombatSkillDoubleAttackChanceScalePercent = 50; // Scales TAKP's 0-499 double attack roll value
    uint32 ConfigSystemCombatSkillRiposteChanceScalePercent = 100;
    uint32 ConfigSystemCombatSkillBlockBodyChanceScalePercent = 100;
    uint32 ConfigSystemCombatSkillDisarmMinChancePercent = 15;
    uint32 ConfigSystemCombatSkillDisarmMaxChancePercent = 95;
    uint32 ConfigSystemCombatSkillDisarmCreatureDamagePercent = 50;
    float ConfigSystemCombatSkillSafeFallYardsPerPoint = 0.2f;
    bool ConfigSystemCombatSkillFlyingKickLevelFloorEnabled = false;
    uint32 ConfigSystemIntenseHealingExhaustionManaCostPercentPerStack = 0;
    float ConfigSystemIllusionObjectMaxDistance = 0;
    float ConfigSystemIllusionObjectTreeMaxDistance = 0;
    uint32 ConfigSystemHarmTouchPlayerPvPDamagePercent = 50;
    uint32 ConfigSystemCrouchSpellID = 0;
    uint32 ConfigSystemCarriedLightSpellIDStart = 0;
    uint32 ConfigSystemClientDataVersion = 0;
    uint32 ConfigSystemFactionGoodClassMask;
    uint32 ConfigSystemFactionEvilClassMask;
    uint32 ConfigSystemFactionGoodRaceMask;
    uint32 ConfigSystemFactionEvilRaceMask;

    // Configs (from server file)
    bool ConfigMapRestrictPlayersToNorrath;
    int ConfigMapMaxExpansionID;
    // Research 34 section 9.3 (34-A3): EverQuest Alternate Advancement.  Re-read by .reload config, but AA's on/off and its era are latched at startup
    // (EverQuest_AltAdvancement.h, 13.L8)
    bool ConfigAAEnable = true;
    int ConfigAAMaxExpansionID = -2;                // -2 follows EverQuest.Map.MaxExpansionID, -1 every era (D1600)
    float ConfigAAExperiencePerPointRate = 1.0f;    // D1970: the price of a point past the top is the last level's experience times this
    uint32 ConfigAAMaxUnspentPoints = 0;            // D1971: 0 none; above 0 stops AA experience past the top at that many unspent
    uint32 ConfigAABonusSharePercent = 50;          // D1999: the Bonus's AA share of the raw award at the Primary's top (OnPlayerGiveXPToProgression)
    bool ConfigAAGrantReachedLevelsAtFirstLogin = true; // D1858
    bool ConfigAAResetEnable = true;                // D1861: the guildmaster's paid reset (C3)
    bool ConfigAASellUnhandledScripts = true;       // 34-A5 (D1629): 0 withholds a script ability no handler covers (latched with the catalog)
    uint32 ConfigMapRestrictedMapCheckIntervalInSeconds;
    bool ConfigDeathEnforceGraveyardDomain = true;
    uint32 ConfigDeathFallbackGraveyardID = 0;
    bool ConfigLoginReturnCharactersToNorrath = true;
    bool ConfigClientVersionCheckEnabled = false;
    bool ConfigSpellTalentAlignmentEnabled;
    bool ConfigQuestGrantExpOnRepeatCompletion;
    uint32 ConfigEventSpawnMaxLifetimeInSeconds = 1800;
    bool ConfigExpLossOnDeathEnabled;
    int ConfigExpLossOnDeathMinLevel;
    float ConfigExpLossOnDeathLossPercent;
    bool ConfigExpLossOnDeathAddLostExpToRestExp;
    float ConfigExpLossOnDeathResurrectRestorePercent;
    bool ConfigExpLossOnDeathKeepTalentPoints;
    bool ConfigAlternateGroupExperienceFormulaEnabled;
    float ConfigAlternateGroupExperienceAddPercentPerAddedMember;
    bool ConfigMentorshipEnabled;
    uint32 ConfigMentorshipMinLevelGap;
    uint32 ConfigMentorshipRequestTimeoutInSec;
    bool ConfigSpellDisableStackingOfSameDOT;
    bool ConfigSpellCrowdControlLevelRestrictionsEnabled;
    bool ConfigSpellHasteCapEnabled;
    float ConfigSpellHasteCapPercent;
    float ConfigSpellHasteCapMod;
    bool ConfigSpellAttackPowerHighestOnlyEnabled;
    bool ConfigSpellSlowsWeakerOnBossesEnabled;
    bool ConfigSpellBossInterruptImmunityEnabled;
    bool ConfigSpellBossSilenceImmunityEnabled;
    bool ConfigSpellCreatureWoWStunImmunityEnabled;
    bool ConfigSpellCreatureBanishEnabled;
    bool ConfigSpellBardFearDiminishingReturnsEnabled;
    uint32 ConfigSpellBardFearDiminishingReturnsResetTimeInMS;
    bool ConfigSpellPvPChainedCrowdControlDiminishingReturnsEnabled;
    uint32 ConfigSpellPvPCrowdControlMaxDurationInMS;
    uint32 ConfigSpellFearBreakCheckChance;
    uint32 ConfigSpellBlindBreakCheckChance;
    bool ConfigSpellEQResistRollEnabled;
    float ConfigSpellCreatureLossOfControlPlayerImmunityMultiplier;
    bool ConfigSpellPvPSnareDiminishingReturnsEnabled;
    bool ConfigSpellPvPSilenceCancelsBardSongsEnabled;
    bool ConfigSpellPvPEQCharmImmunityEnabled;
    bool ConfigSpellUnflaggedCasterSkipsPvPAlliesEnabled;
    bool ConfigSpellNoSwingTimerResetForEQSpells;
    bool ConfigSpellNoSwingTimerResetForWoWSpells;
    bool ConfigSpellMovementCastSnareEnabled;
    bool ConfigSpellMovementCastJumpCancelEnabled;
    bool ConfigSpellClassAurasEnabled = true;
    bool ConfigSpellDisciplinesEnabled = true;
    bool ConfigCombatSkillsDisableBashKickStunOnPlayers;
    bool ConfigCombatSkillsItemFocusExcludesMeleeAbilities = true; // O-278 (Nathan: on, as EverQuest): no item focus on any EQ melee or ranged ability (Bash, Slam, Piercing Backstab), as TAKP
    bool ConfigCombatSkillsDisabledBashKickStunInterruptsPlayerCast;
    bool ConfigCombatSkillsRangedAttackEnabled;
    float ConfigCombatSkillsRangedAttackDefaultMinRange;
    float ConfigCombatSkillsRangedAttackDefaultMaxRange;
    float ConfigCombatSkillsRangedAttackDamageMultiplier;
    bool ConfigCombatSkillsEnrageEnabled;
    uint32 ConfigCombatSkillsEnrageDefaultHPPct;
    uint32 ConfigCombatSkillsEnrageDefaultDurationInMS;
    uint32 ConfigCombatSkillsEnrageDefaultCooldownInMS;
    bool ConfigCombatSkillsFlurryEnabled;
    uint32 ConfigCombatSkillsFlurryDefaultChancePct;
    bool ConfigCombatSkillsRampageEnabled;
    uint32 ConfigCombatSkillsRampageDefaultChancePct;
    float ConfigCombatSkillsRampageDefaultRange;
    bool ConfigCombatSkillsWildRampageEnabled;
    uint32 ConfigCombatSkillsWildRampageDefaultChancePct;
    uint32 ConfigCombatSkillsWildRampageDefaultMaxTargets;
    bool ConfigCombatSkillsRaidBossSummonEnabled;
    uint32 ConfigCombatSkillsRaidBossSummonMaxHealthPct;
    uint32 ConfigCombatSkillsRaidBossSummonCooldownInMS;
    bool ConfigEvadeEnabled;
    float ConfigEvadeUnreachableSeconds;
    float ConfigEvadeUnstickStallSeconds;
    float ConfigEvadeUnstickSettleSeconds;
    float ConfigEvadeUnstickMoveThreshold;
    uint32 ConfigEvadeUnstickMaxAttempts;
    uint32 ConfigEvadeUnstickStepPercent;
    float ConfigEvadeNonEQMapLeashRadius;
    bool ConfigCharmCreatureCharmLimitsEnabled;
    float ConfigCharmUncharmedPlayerCheckRadius;
    bool ConfigFactionDefendFriendlyPlayersEnabled;
    bool ConfigPetDisableInitialCreatureAgro;
    bool ConfigCreatureEmotesEnabled;
    bool ConfigCreatureEmotesAmbientEnabled;
    bool ConfigCreatureWornEffectsHideAuraIcons;
    float ConfigCreatureWorldBossHealthMultiplier;
    float ConfigCreatureWorldBossDamageMultiplier;
    uint32 ConfigCreatureWorldBossLootMultiplier;
    bool ConfigCreatureWorldBossKillAnnouncementEnabled;
    uint32 ConfigIllusionGearRefreshTimeInMS;
    bool ConfigShowClassMessageOnLogin;
    uint32 ConfigPlayerLevelCap;
    uint32 ConfigExperienceBurningCrusadeBaseCreatureLevel;
    uint32 ConfigExperienceNorthrendBaseCreatureLevel;
    bool ConfigPlayerHeavyArmorIgnoresBearFormMultiplier;
    bool ConfigPlayerAddHearthstoneToNewCharacters;
    bool ConfigPlayerAddMasterTotemToShamans;
    bool ConfigPlayerAddRacialGuiseItemOnLogin;
    bool ConfigPlayerAddClassStartItems;
    uint32 ConfigAchievementAdventurerLevel;
    std::set<uint32> ConfigCrossClassIncludeSkillIDs;
    bool ConfigTrackingEnabled;
    float ConfigTrackingRangerYardsPerLevel;
    float ConfigTrackingDruidYardsPerLevel;
    float ConfigTrackingBardYardsPerLevel;
    float ConfigTrackingRangerMaxRange;
    float ConfigTrackingDruidMaxRange;
    float ConfigTrackingBardMaxRange;
    uint32 ConfigTrackingMaxResults;
    uint32 ConfigTrackingPulseIntervalInMS;
    bool ConfigSpellSummonPlayerAcrossZones;
    bool ConfigGroupZoneWideLootAndExperienceEnabled;

    // Guards the runtime state containers (the trackers keyed by creature/player GUID below). Maps update on parallel
    // worker threads, so any insert/erase/find on these must hold this lock. Never hold it across engine calls
    // (casts, teleports, evades, etc.), since those can re-enter mod hooks that also take it. Values obtained under
    // the lock stay valid after release (unordered containers do not move nodes), and are only mutated by the
    // owning entity's thread.
    std::mutex RuntimeStateMutex;

    unordered_map<uint32, EverQuestCreature> CreaturesByTemplateID;
    unordered_map<uint32, list<EverQuestCreatureOnkillReputation>> CreatureOnkillReputationsByCreatureTemplateID;
    unordered_map<uint32, vector<EverQuestCreatureKillSpawn>> CreatureKillSpawnsByTriggerCreatureTemplateID;
    unordered_map<uint32, vector<EverQuestCreaturePresenceGroup>> CreaturePresenceGroupsByMapID;
    std::mutex CreaturePresenceGroupStateMutex;
    unordered_map<uint64, unordered_map<uint32, int32>> PresenceGroupCheckTimerInMSByMapInstanceKeyThenGroupID;
    unordered_map<uint64, unordered_set<uint32>> SuppressedPresenceGroupIDsByMapInstanceKey;
    unordered_map<uint32, uint8> KillSpawnWatchFlagsByCreatureTemplateID; // Which per-tick kill spawn watches (EQ_KILLSPAWN_WATCH_FLAG_*) a creature template needs, so one lookup settles a creature tick
    unordered_map<uint32, float> ProximityKillSpawnRadiusByCreatureTemplateID; // The largest radius among the template's proximity rows
    unordered_set<uint32> OneTimeProximityKillSpawnCreatureTemplateIDs; // Templates whose proximity rows end with the creature depopping itself, so the first player to walk up is the only one who sets it off
    unordered_set<uint64> PersistentEventSpawnKeys; // Key is (open world mapID << 32) | creature template ID, for event spawns that stand in for a real spawn point and so never time out
    unordered_set<uint64> SelfDespawnOocTimerKeys; // Key is (open world mapID << 32) | creature template ID, for creatures whose own out-of-combat timer always despawns them there, so the event spawn lifetime backstop leaves them alone
    unordered_map<uint32, uint32> OocTimerKillSpawnDurationMSByCreatureTemplateID;
    unordered_map<uint32, uint32> CombatTimerKillSpawnIntervalMSByCreatureTemplateID; // The shortest interval among the template's combattimer rows
    unordered_map<uint32, unordered_map<uint32, vector<ObjectGuid::LowType>>> KillSpawnRequirementSpawnIDsByMapIDThenCreatureTemplateID; // The spawn points of every creature a kill spawn row requires dead or alive, per map (the raid instance copy has its own)
    unordered_map<uint32, vector<EverQuestForbiddenArea>> ForbiddenAreasByMapID; // Keyed by the open world map ID, so a zone's instance copies share them.  Filled at startup, and only read after
    unordered_map<uint32, vector<ObjectGuid::LowType>> VulakRequiredDragonSpawnIDsByMapID; // Keyed by map ID, since the raid instance copy of the zone has its own dragon spawn rows
    unordered_map<uint32, vector<EverQuestCreatureEmote>> CreatureEmotesByCreatureTemplateID;
    unordered_map<uint32, uint32> SilentFidgetDisplayIDsByDisplayID;
    unordered_map<uint32, EverQuestDruidFormDisplay> DruidFormDisplaysByFormTypeAndOptionKey; // Key is (formType << 8) | optionID

    std::mutex PendingKillSpawnActionsMutex;
    unordered_map<uint64, vector<EverQuestPendingKillSpawnAction>> PendingKillSpawnActionsByMapInstanceKey;
    std::mutex PendingArrivalActionsMutex;
    unordered_map<uint64, vector<EverQuestPendingArrivalAction>> PendingArrivalActionsByMapInstanceKey;
    std::set<std::pair<uint64, ObjectGuid>> ReactionWalkCreatureKeys; // Map instance key + creature GUID, since creature GUID counters are per map and repeat between a zone and its instanced copies
    std::atomic<uint32> ReactionWalkCreatureCount{ 0 };
    std::mutex ReactionSpawnedCreaturesMutex;
    unordered_map<uint64, vector<ObjectGuid::LowType>> ReactionSpawnedCreatureSpawnIDsByMapInstanceKey;
    vector<ObjectGuid::LowType> ReactionSpawnedCreatureSpawnIDsPendingGridRemoval;
    vector<EverQuestPendingReactionSpawn> ReactionSpawnsPendingCreation;
    std::mutex PendingGateReturnsMutex;
    vector<EverQuestPendingGateReturn> PendingGateReturns;
    std::mutex PendingWorldBossKillAnnouncementsMutex;
    vector<EverQuestPendingWorldBossKillAnnouncement> PendingWorldBossKillAnnouncements;
    std::atomic<uint32> ReactionSpawnedCreatureCount{ 0 };
    std::mutex EventSpawnLifetimesMutex;
    unordered_map<uint64, vector<EverQuestEventSpawnLifetime>> EventSpawnLifetimesByMapInstanceKey;
    std::atomic<uint32> EventSpawnLifetimeCount{ 0 };
    unordered_map<uint64, vector<EverQuestTriggeredQuestKillSpawn>> TriggeredQuestKillSpawnsByMapInstanceKey;
    unordered_map<uint32, EverQuestItemTemplate> ItemTemplatesByEntryID;
    unordered_map<uint32, EverQuestItemFocus> ItemFocusByItemTemplateID;
    unordered_map<uint32, unordered_map<uint8, uint32>> ScrollLearnLevelByEQClassIDBySpellID; // Filled at startup with the item focus data, and only read after
    unordered_map<uint32, EverQuestDiscipline> DisciplinesBySpellID;    // Filled at startup, and only read after
    unordered_map<uint32, vector<EverQuestTrap>> TrapsByMapID;          // Filled at startup, and only read after
    std::mutex TrapRearmTimesMutex;
    unordered_map<uint64, time_t> TrapRearmTimesByMapInstanceAndTrapKey;    // Under TrapRearmTimesMutex, as is the prune time
    time_t TrapRearmTimesNextPruneTime = 0;
    unordered_map<uint32, uint32> WarderLookCreatureTemplateIDsByKey; // (owner race, start option), filled at startup and only read after
    unordered_map<uint64, vector<EverQuestGearSwapCandidate>> GearSwapCandidatesByLookupKey;
    unordered_set<uint32> WornEffectSpellIDs;
    unordered_set<uint32> EQWeaponPoisonProcSpellIDs;
    unordered_map<uint32, SpellInfo*> LoadedEQSpellInfosBySpellID;
    unordered_set<uint32> PerCasterDoTSpellIDs; // Every converted spell that keeps one copy per caster so each caster's damage over time lands, built once at startup, read-only after
    unordered_map<uint32, EverQuestSpell> SpellDataBySpellID;
    // Research 38 (38-B): filled at startup, read-only after
    unordered_map<uint16, uint32> CombatSkillButtonSpellIDsByEQSkill;      // The pressed combat skills (not passives) by their TAKP skill ID
    unordered_map<uint16, uint32> CombatSkillPassiveSpellIDsByEQSkill;     // Research 38-P: Block Body, Double Attack, Riposte and Safe Fall by their TAKP skill ID
    unordered_map<uint32, std::array<uint16, EQ_SKILL_CAP_MAX_LEVEL + 1>> SkillCapsBySkillAndEQClass; // (skill << 8 | EQ class), cap by level 1-65, 0 = none
    uint32 ItemFocusMeleeAbilityCount = 0;                                  // EQ melee/ranged abilities the O-278 switch covers, counted at spell load for the log
    unordered_set<uint32> BardSongTickSpellIDs;
    unordered_set<uint32> BardSongEffectSpellIDs;
    vector<uint32> GateSpellIDs; // Every converted spell that gates to the EQ bind point, built once at startup, read-only after
    unordered_set<uint32> MovementCastSnareSpellIDs;
    unordered_map<uint64, EverQuestIllusionCharacter> IllusionCharactersByRaceAndGenderKey;
    unordered_map<uint64, uint32> IllusionNativeItemDisplayIDsByLookupKey; // (item display, ChrRaceID, gender) - that race's native armor display, loaded once at startup, read-only after
    unordered_map<uint64, uint32> IllusionGenericItemDisplayIDsByLookupKey; // (ChrRaceID, gender, WoW inventory type, WoW armor subclass) - untinted native display for WoW items worn in illusion forms, loaded once at startup, read-only after
    uint32 IllusionMaxFaceIndex; // Highest selectable illusion face index across the dressable character models
    unordered_set<uint32> IllusionFormSpellIDs;
    unordered_set<uint32> IdentityTraitSpellIDs; // Filled with the spell data and only read after
    unordered_set<uint32> OutdoorOnlySpellIDs; // EQ outdoor only spells (mounts only since MW-DEV round 40), from the custom spell attribute load.  Filled at startup and only read after
    uint32 OutdoorOnlyStrippedSpellCount = 0; // MW-DEV round 40: non-mount spells whose SPELL_ATTR0_ONLY_OUTDOORS came off at the load (older convert data)
    unordered_map<uint32, vector<EverQuestIllusionObject>> IllusionObjectsByMapID;
    unordered_map<ObjectGuid, EverQuestPlayerIllusionState> PlayerIllusionStatesByPlayerGUID;
    unordered_map<uint32, uint8> CarriedLightTypesByItemTemplateID; // EQ light type of every item that is a light source (nonzero only), loaded once at startup, read-only after
    bool CarriedLightSpellsAvailable = false; // All the light source aura spells were found in the spell store at startup, read-only after
    unordered_map<ObjectGuid, EverQuestPlayerCarriedLightState> PlayerCarriedLightStatesByPlayerGUID; // Guarded by RuntimeStateMutex
    unordered_map<uint32, list<EverQuestQuestCompletionReputation>> QuestCompletionReputationsByQuestTemplateID;
    unordered_map<uint32, list<EverQuestQuestReaction>> QuestReactionListByQuestTemplateID;
    unordered_map<uint32, EverQuestQuestFactionRequirement> QuestFactionRequirementByQuestTemplateID;
    unordered_map<uint32, vector<EverQuestGossipReaction>> GossipReactionsByGossipCreatureTemplateID;
    unordered_map<uint32, EverQuestPet> PetDataByCreatureTemplateID;
    // MW-DEV chunk 24-P2a (T306, T312): the EQ classes that own a pet, for the Norrath class handler's GetPetOwnerClass (bit eqclass - 1, as AllowedEQClassMask).
    // Filled at startup by LoadPetData (before the class handler's Build) and only read after, lock free, by every thread.  With no mod_everquest_pet
    // EQOwnerClassMask column (a world database from an older conversion) only the learners' masks are missing: the items' still load
    unordered_map<uint32, uint32> PetEQOwnerClassMaskBySpellID;         // CreatingSpellID -> the classes that learn the spell (mod_everquest_pet.EQOwnerClassMask)
    unordered_map<uint32, uint32> PetItemEQClassMaskBySpellID;          // CreatingSpellID -> OR of AllowedEQClassMask of the items that cast it on use or on hit
    unordered_map<uint32, uint32> PetEQOwnerClassMaskByCreatureTemplateID; // CreatureTemplateID -> OR of both masks over every pet spell that summons it
    unordered_map<uint8, unordered_map<uint8, EverQuestPlayerCreateInfo>> PlayerCreateInfoByRaceIDThenClassID;
    unordered_map<uint32, EverQuestPlayerCreateInfo> PlayerCreateInfoStartOptionsByKey;
    unordered_map<uint32, EverQuestPlayerCreateInfo> EQRaceStartsByKey; // (EQ race, EQ class, start choice), filled at startup and only read after
    unordered_map<uint32, uint32> EQRaceIDsByGuiseItemID; // Filled at startup and only read after
    // Research 18 chunk 18.5 (review L4): mod_everquest_character_settings.eqStartClass exists (ProbeEQStartClassColumn, startup only).  False until probed,
    // and without the column: every reader goes by the class byte, as before 18.5
    bool EQStartClassColumnPresent = false;
    // Research 18 chunk 18.5: mod_everquest_eqrace_alignment by EQ race, filled at startup and only read after.  Loaded false: the table is absent (a world
    // database not converted since, or Live): no creation is checked for its race's alignment
    unordered_map<uint32, EverQuestEQRaceAlignment> EQRaceAlignmentsByRace;
    bool EQRaceAlignmentTableLoaded = false;
    unordered_map<uint8, list<uint32>> PlayerAutoLearnSkillsByEQClassID;
    unordered_map<uint8, list<EverQuestAutoLearnSpell>> PlayerAutoLearnSpellsByClassID;
    unordered_set<uint32> PlayerAutoLearnReqSpellIDs;       // Every autolearn row's reqspell: learning one of these re-runs the autolearn (27-T3)
    unordered_map<uint8, vector<uint32>> PlayerClassStartItemWOWIDsByEQClassID;
    unordered_map<uint64, unordered_map<int, vector<Creature*>>> AllLoadedCreaturesByMapInstanceKeyThenCreatureEntryID;
    unordered_map<uint32, EverQuestCreatureSpawnPoint> CreatureSpawnPointsByCreatureGUID;
    unordered_map<uint64, unordered_map<uint32, vector<Creature*>>> AllLoadedCreaturesByMapInstanceKeyThenSpawnPointID;
    unordered_map<uint64, unordered_map<uint32, vector<Creature*>>> AllLoadedCreaturesByMapInstanceKeyThenSpawnGroupID;
    unordered_map<uint32, unordered_map<uint32, EverQuestCycleSpawnGroup>> CycleSpawnGroupsByMapIDThenSpawnGroupID;
    std::mutex CycleSpawnCheckTimerMutex;
    unordered_map<uint64, int32> CycleSpawnCheckTimerInMSByMapInstanceKey;
    uint32 RestrictedMapCheckTimerInMS = 0;
    vector<EverQuestTimedPort> TimedPorts;
    vector<EverQuestTimedPortWarning> TimedPortWarnings;
    uint32 TimedPortCheckTimerInMS = 0;
    // The client data version an account has to log in with, 0 when the check is off.  Logins read this on a network thread, while a live
    // ".reload config" rewrites the config values it comes from on the world thread, so it is its own atomic copy
    std::atomic<uint32> RequiredClientDataVersion{ 0 };
    unordered_map<ObjectGuid, deque<uint32>> PlayerCasterConcurrentBardSongs;
    unordered_set<ObjectGuid> PlayersWithAuctionUsableFilterActive;
    unordered_map<uint32, EverQuestAuctionRealmFilter> AuctionRealmFiltersByAccountID;
    unordered_map<ObjectGuid, EverQuestAuctionSearchScan> AuctionSearchScansByPlayerGUID;
    std::mutex AuctionScanMutex;
    unordered_set<ObjectGuid> PlayersGainingExperience;
    unordered_set<ObjectGuid> PlayersLastDeathWasNotPlayerKill;
    unordered_map<uint32, uint8> DeathPetTalentLevelsByPetNumber;
    unordered_set<ObjectGuid> PlayersPendingLevelCapExperiencePark;
    unordered_map<ObjectGuid, EverQuestMentorshipState> MentorshipStatesByPlayerGUID;
    unordered_map<ObjectGuid, EverQuestMentorshipRequest> MentorshipRequestsByTargetGUID;
    std::atomic<uint32> MentorshipStateCount{ 0 };
    std::atomic<uint32> MentorshipControllerRoleCount{ 0 }; // T799: controller cache entries with a mentorship role (a live tether's, or one a crash left on until the login restore), so TryGetMentorshipOwnLevelForPlayer costs nothing while there are none
    std::atomic<uint32> HarmonyAuraCreatureCount{ 0 }; // Lull auras on creatures anywhere, so the assist checks cost nothing while there are none
    unordered_map<uint64, unordered_map<ObjectGuid, vector<EverQuestUnitHasteAuraEffect>>> EQHasteAuraEffectsByMapInstanceKeyThenUnitGUID; // Map-instance keyed since creature GUIDs repeat across instance copies of a map
    unordered_map<uint64, unordered_map<ObjectGuid, vector<EverQuestUnitAttackPowerAuraEffect>>> EQAttackPowerAuraEffectsByMapInstanceKeyThenUnitGUID; // Map-instance keyed since creature GUIDs repeat across instance copies of a map
    unordered_map<ObjectGuid, uint32> BearFormArmorShiftAmountByPlayerGUID; // Shield, mail and plate armor moved out of the form-multiplied base value
    unordered_map<uint32, vector<EverQuestCreatureLootGroup>> CreatureLootGroupsByCreatureTemplateID;
    unordered_map<uint64, unordered_map<ObjectGuid, vector<uint32>>> PreloadedLootItemIDsByMapInstanceKeyThenCreatureGUID; // Map-instance keyed since creature GUIDs repeat across instance copies of a map
    unordered_map<uint64, unordered_map<ObjectGuid, unordered_map<uint32, uint32>>> PreloadedLootCountsByMapInstanceKeyThenCreatureGUID;
    unordered_map<uint64, unordered_map<ObjectGuid, EverQuestLoadedCreatureEquippedVisualItems>> VisualEquippedItemsByMapInstanceKeyThenCreatureGUID;
    unordered_map<uint64, unordered_set<ObjectGuid>> CreaturesResolvingEQMeleeExtraAttacksByMapInstanceKey; // Map-instance keyed since creature GUIDs repeat across instance copies of a map
    unordered_map<uint32, vector<EverQuestTransportShipTrigger>> ShipTriggersByTriggeringGameObjectTemplateEntryID;
    unordered_map<uint32, int> ShipWaitNodesByGameObjectTemplateEntryID;
    unordered_map<uint32, EverQuestRegisteredShip> ShipGameObjectsByTemplateEntryID;
    unordered_map<uint32, EverQuestCreatureInstance> CreatureInstancesByCreatureGUID;
    unordered_map<uint32, unordered_map<uint32, vector<EverQuestCreatureWaypoint>>> CreatureWaypointsByMapIDAndWaypointID;
    unordered_map<uint32, vector<EverQuestForageZoneItem>> ForageZoneItemsByMapID;
    unordered_map<uint32, uint32> ForageZoneItemTotalChanceByMapID;
    unordered_map<uint32, EverQuestZoneSafePoint> ZoneSafePointByMapID;
    unordered_map<uint32, EverQuestZoneLineKeepFlags> ZoneLineKeepFlagsByAreaTriggerID;
    unordered_map<uint32, vector<EverQuestZoneLineBox>> ZoneLineBoxesByMapID;
    unordered_map<uint32, EverQuestZone> ZoneByMapID;
    int32 HighestZoneExpansionID = -1; // The newest expansion any converted zone is from, set with ZoneByMapID at startup and only read after
    unordered_map<uint32, vector<EverQuestZoneTeleportDestination>> ZoneTeleportDestinationsByMapID;
    unordered_set<uint32> InstanceRaidLowMapIDs;
    unordered_set<uint32> InstanceDungeonMapIDs;
    unordered_map<uint32, uint32> OpenWorldMapIDByInstanceMapID;
    unordered_map<ObjectGuid, EverQuestPlayerRaidLowInstanceState> RaidLowInstanceStateByPlayerGUID;
    unordered_map<ObjectGuid, unordered_map<uint32, uint32>> InstanceDungeonIDByMapIDByPlayerGUID;
    unordered_map<uint32, EverQuestFaction> FactionsByFactionTemplateID;
    unordered_set<uint32> DefendCombatFactionTemplateIDs;
    unordered_map<uint32, EverQuestReputationFactionInfo> EQReputationFactionInfoByFactionID;
    unordered_map<ObjectGuid, EverQuestPlayerTempFactionBonus> TempFactionBonusByPlayerGUID;
    unordered_map<ObjectGuid, vector<uint32>> ForcedFactionReactionIDsByPlayerGUID;
    unordered_set<ObjectGuid> PlayersPendingTempFactionRecalculation;
    unordered_set<ObjectGuid> PlayersPendingFactionGatedQuestRefresh;
    unordered_map<ObjectGuid, EverQuestCorpseIllusionRestoreData> CorpseIllusionRestoreDataByPlayerGUID;
    unordered_map<ObjectGuid, EverQuestPendingSummonRequest> PendingSummonRequestByTargetPlayerGUID;
    unordered_map<uint8, EverQuestClassMap> ClassMapByWOWClassID;

    static EverQuestMod* instance()
    {
        static EverQuestMod instance;
        return &instance;
    }
    ~EverQuestMod();

    bool LoadConfigurationSystemDataFromDB();
    void LoadConfigurationFile();
    void LoadCreatureData();
    bool HasCreatureDataForCreatureTemplateID(uint32 creatureTemplateID);
    bool IsCreatureTemplateIDAnEQCreatureTemplateID(uint32 creatureTemplateID);
    void UpdateVendorItemBuyPrice(Creature const* vendor, ItemTemplate const* itemTemplate, uint32 count, uint32& price);
    void UpdateVendorItemSellPrice(Creature const* vendor, uint32& unitPrice);
    const EverQuestCreature& GetCreatureDataForCreatureTemplateID(uint32 creatureTemplateID);
    void LoadCreatureSpawnPoints();
    bool ShouldDespawnCreatureDueToSpawnRestrictions(Creature* creature);
    ObjectGuid::LowType RollCycleSpawnCreatureGUID(const EverQuestCycleSpawnGroup& cycleSpawnGroup, uint32 excludedSpawnPointID, Map* map);
    void ProcessCycleSpawnForCreatureDeath(Creature* deadCreature);
    uint32 GetRespawnTimeSecForSpawnOnMap(Map* map, ObjectGuid::LowType spawnID, uint32 respawnTimeSec, bool usesRaidLockout);
    void ApplyRaidBossRespawnVariance(Creature* deadCreature);
    void BindRaidInstanceOnCreatureKill(Creature* deadCreature, Unit* killer);
    void UpdateCycleSpawns(Map* map, uint32 diff);
    void LoadCreatureKillSpawnData();
    void ResolveKillSpawnRespawnTargetSpawnPoints();
    void LoadCreaturePresenceGroupData();
    void ResolveCreaturePresenceGroupSpawnPoints();
    void UpdateCreaturePresenceGroups(Map* map, uint32 diff);
    void ClearCreaturePresenceGroupStateForMap(Map* map);
    void SetPresenceGroupPrimaryRespawnTime(Map* map, const EverQuestCreaturePresenceGroup& presenceGroup, uint32 respawnTimeSec);
    bool IsPresenceGroupPrimaryGridLoaded(Map* map, const EverQuestCreaturePresenceGroup& presenceGroup);
    void LoadCreatureEmoteData();
    bool DoCreatureEmoteEvent(Creature* creature, uint8 emoteEventType, Unit* target);
    void EmitCreatureEmote(Creature* creature, const EverQuestCreatureEmote& emote, Unit* target);
    void SendCreatureChatToAllPlayersOnMap(Creature* creature, ChatMsg chatMsg, const string& text);
    string FormatCreatureEmoteText(Creature* creature, Unit* target, const string& text);
    void SetupCreatureEmoteState(Creature* creature);
    void RemoveCreatureEmoteState(Creature* creature);
    void UpdateCreatureEmotes(Creature* creature, uint32 diff);
    void ProcessKillSpawnsForCreatureEvent(Creature* eventCreature, Unit* otherUnit, uint8 triggerTypeID, uint32 sequenceIndex = 0);
    void ProcessHailKillSpawnsForCreature(Creature* creature, Player* player);
    void UpdateCreatureKillSpawnProximity(Creature* creature, EverQuestCreatureKillSpawnWatchState* state, uint32 diff);
    vector<Creature*> GetLivingCreaturesForKillSpawnAction(Map* map, uint32 creatureTemplateID);
    void UpdateCreatureKillSpawnCombatWatch(Creature* creature, uint32 diff);
    void RemoveCreatureKillSpawnCombatWatchState(Creature* creature);
    void ResolveVulakRequiredDragonSpawnPoints();
    void SetVulakLocked(Creature* creature, bool locked);
    bool AreAllVulakRequiredDragonsDead(Map* map);
    void UpdateVulakLock(Creature* creature, uint32 diff);
    void RemoveVulakLockState(Creature* creature);
    void ProcessTriggeredQuestKillSpawnsForCreatureDeath(Creature* deadCreature, Unit* killer);
    void TriggerQuestKillSpawn(Map* map, const EverQuestQuestReaction& questReaction);
    void EnqueuePendingKillSpawnAction(Map* map, EverQuestPendingKillSpawnAction& action);
    void UpdatePendingKillSpawnActions(Map* map, uint32 diff);
    bool StartReactionWalk(Creature* creature, float x, float y, float z, float orientation, bool hasOrientation, bool isRun, vector<EverQuestPendingKillSpawnAction>& actionsOnArrival, bool reissueMoveWhenStalled = false);
    bool StartEverQuestMoveToPoint(Creature* creature, float x, float y, float z, bool isRun);
    bool StartReactionGridWalk(Creature* creature, uint32 pathListID, vector<EverQuestPendingKillSpawnAction>& actionsOnArrival);
    void SetReactionWalkPreciseArrival(Creature* creature);
    void CastScriptedSpellAtUnit(Creature* caster, Unit* spellTarget, uint32 spellID);
    void SpawnReactionGameObject(Creature* summoner, uint32 gameObjectEntryID, float x, float y, float z, uint32 lifetimeSec);
    bool DoesPlayerMeetGossipRequirements(Player* player, Creature* creature, const EverQuestGossipReaction& gossipReaction);
    void UpdatePendingArrivalActions(Map* map, uint32 diff);
    bool IsCreatureInReactionWalk(Creature* creature);
    void SpeakReactionText(Creature* creature, uint8 actionType, const string& text, Player* listener);
    bool HasAliveCreatureWithEntryInMap(Map* map, uint32 creatureTemplateID, Creature* ignoreCreature);
    bool IsCreatureTemplateAliveInMapIncludingUnloaded(Map* map, uint32 creatureTemplateID);
    time_t GetLatestSpawnPointRespawnTimeInMap(Map* map, uint32 creatureTemplateID);
    time_t GetKillSpawnHoldUntilTime(Map* map, EverQuestPendingKillSpawnAction const& action);
    void SlayPlayer(Unit* slayer, Player* victim);
    void ExecuteKillSpawnAction(Map* map, EverQuestPendingKillSpawnAction& action);
    void LoadCreatureOnkillReputations();
    const list<EverQuestCreatureOnkillReputation>& GetOnkillReputationsForCreatureTemplate(uint32 creatureTemplateID);
    void LoadItemTemplateData();
    uint32 GetNPCEquipItemTemplateIDForItemTemplate(uint32 itemTemplateID);
    uint32 GetWornEffectSpellIDForItemTemplate(uint32 itemTemplateID);
    bool IsItemEQClassAllowedForPlayer(Player* player, uint32 itemTemplateID);
    bool IsItemTemplateIDAnEQItemTemplateID(uint32 itemTemplateID);
    bool IsSpellIDAnEQSpellID(uint32 spellID); // In Norrath by ID (the core's world), whether or not the module has a row for it (IsSpellAnEQSpell)
    void LoadItemWoWToEQSwapData();
    // The wearer's EverQuest classes from the controller cache's copy of its class set (MW-DEV stage 8 chunk 8.2): secondEQClassID the Secondary's
    // (SecondaryNorrathEQClass), primaryNorrathEQClassID (when given) the Primary's (PrimaryNorrathEQClass, stage 5b), bonusEQClassID (when given) the
    // Bonus's (BonusNorrathEQClass); EQ_EQCLASS_NONE for a slot that is empty or holds a class of another world
    bool TryGetGearSwapPlayerState(Player* player, bool& hideWoWGear, uint8& secondEQClassID, uint8* primaryNorrathEQClassID = nullptr, uint8* bonusEQClassID = nullptr);
    uint32 GetGearSwapItemTemplateIDForWornItem(uint32 wearingPlayerGUIDCounter, uint8 rolledEQClassID, uint8 fallbackEQClassID, uint8 equipSlot, uint32 itemTemplateID);
    void PatchVisibleGearFieldsInValuesUpdate(Player* wearingPlayer, ByteBuffer& valuesUpdateBuf, BuildValuesCachePosPointers& posPointers);
    void SetAuctionUsableFilterActiveForPlayer(ObjectGuid playerGUID, bool active);
    bool IsAuctionUsableFilterActiveForPlayer(ObjectGuid playerGUID);
    void LoadAuctionRealmFilterForPlayer(Player* player);
    void ClearAuctionRealmFilterForPlayer(Player* player);
    bool TryGetActiveAuctionRealmFilterForPlayer(Player* player, EverQuestAuctionRealmFilter& filter);
    bool SetAuctionRealmFilterForPlayer(Player* player, const string& payload);
    void SendAuctionRealmFilterToPlayer(Player* player);
    bool IsItemAllowedByAuctionRealmFilter(const EverQuestAuctionRealmFilter& filter, uint32 itemTemplateID);
    bool BuildFilteredAuctionListPacket(Player* player, WorldPacket const& packet, bool applyEQClassFilter, const EverQuestAuctionRealmFilter* realmFilter, WorldPacket& filteredPacket);
    bool TryGetEQClassFilterBitsForPlayer(Player* player, uint32& eqClassBits);
    bool IsItemEQClassAllowedForClassBits(uint32 itemTemplateID, uint32 eqClassBits, bool eqClassBitsKnown);
    bool IsSendingOwnAuctionResult();
    bool TakeOverAuctionListRequest(WorldSession* session, WorldPacket const& packet);
    bool ConsumeAuctionListResultForScan(WorldSession* session, WorldPacket const& packet);
    void ClearAuctionSearchScanForPlayer(Player* player);
    void QueueFullAuctionScan(EverQuestAuctionSearchScan& scan);
    void BuildAuctionScanResultPacket(EverQuestAuctionSearchScan& scan, WorldPacket& resultPacket);
    void SendAuctionScanResultPacket(WorldSession* session, WorldPacket& resultPacket);
    bool IsWornEffectSpell(uint32 spellID);
    bool IsNeverLootStackItem(uint32 itemTemplateEntryID);
    bool IsItemEquipAuraSpell(SpellInfo const* spellInfo);
    void RemoveOrphanedItemEquipAurasForPlayer(Player* player);
    uint32 GetSlotshiftNextItemTemplateEntryID(uint32 itemTemplateEntryID);
    bool AreItemTemplatesInSameSlotshiftRing(uint32 itemTemplateEntryID, uint32 otherItemTemplateEntryID);
    bool IsOtherSlotshiftVersionOfUniqueItemEquippedForPlayer(Player* player, Item* item, uint8 replacedEquipSlot);
    bool CanPlayerSlotshiftItem(Player* player, Item* item, bool sendFailMessage);
    void SlotshiftItemForPlayer(Player* player, Item* item, Spell* slotshiftSpell);
    char const* GetSlotshiftSlotName(uint32 inventoryType);
    Spell* GetActiveItemTransformSpellForPlayer(Player* player);
    bool DoesSpellConsumeAnItemForTransform(Spell* spell);
    bool IsItemConsumedByTransformSpell(Spell* spell, Item* item);
    bool IsItemCreatedByTransformSpell(Spell* spell, Item* item);
    EverQuestPlayerItemEnchantMemoryState* GetOrLoadItemEnchantMemoryForPlayer(Player* player);
    bool RestoreRememberedItemEnchantForItem(Player* player, Item* item);
    void RememberItemEnchantForTransformedItem(Player* player, Item* item);
    void RememberItemEnchantForItem(Player* player, Item* item);
    void RestoreRememberedItemEnchantForCreatedItem(Player* player, Item* item);
    void RestoreRememberedItemEnchantForLootedItem(Player* player, Item* item, ObjectGuid lootGUID);
    void RegisterEQWeaponPoisonProcSpells(SpellInfo* spellInfo);
    bool IsSpellAnEQWeaponPoisonProc(uint32 spellID);
    void LoadSpellData();
    bool IsHarmfulPeriodicAuraType(uint32 auraType);
    void RememberLoadedEQSpellInfo(SpellInfo* spellInfo);
    void BuildPerCasterDoTSpells();
    bool DoesSpellHaveEffectUnsafeToDuplicate(SpellInfo const* spellInfo);
    bool IsPerCasterDoTSpell(uint32 spellID);
    void LoadBardSongEffectSpellIDs();
    void LoadGateSpellIDs();
    const EverQuestSpell& GetSpellDataForSpellID(uint32 spellID);
    void LoadSpellMovementCastSnareData();
    bool IsMovementCastSpell(uint32 spellID);
    bool IsMovementCastSnareSpell(uint32 spellID);
    Spell* GetActiveMovementCastSpellForPlayer(Player* player);
    bool IsMovementCastStartBlockedForPlayer(Player* player, Spell* spell);
    void CancelMovementCastForJumpingPlayer(Player* player);
    void CancelMovementCastForMovingPlayer(Player* player, bool isMoving);
    void ApplyMovementCastSnareForPlayer(Player* player, Spell* spell);
    void ApplyMovementCastSnareForPlayerCurrentCast(Player* player);
    void ClearMovementCastSnareForPlayer(Player* player);
    void UpdateMovementCastSnareForPlayer(Player* player);
    bool IsIllusionFormSpell(uint32 spellID);
    void UpdateEQIdentityTraitsForPlayer(Player* player);
    uint32 GetActiveShapeshiftModelIDForPlayer(Player* player);
    void LoadIllusionCharacterData();
    void LoadIllusionItemDisplayData();
    void LoadIllusionGenericItemDisplayData();
    uint64 GetIllusionGenericItemDisplayLookupKey(uint8 chrRaceID, uint8 gender, uint8 inventoryType, uint8 armorSubClass);
    uint32 GetIllusionGenericItemDisplayID(uint8 chrRaceID, uint8 gender, uint8 inventoryType, uint8 armorSubClass);
    uint64 GetIllusionNativeItemDisplayLookupKey(uint32 itemDisplayID, uint8 chrRaceID, uint8 gender);
    uint8 GetIllusionHelmHairStyleForPlayer(Player* player);
    uint8 GetIllusionHelmHairStyleForHeadItem(Item const* headItem);
    uint8 GetIllusionHelmHairStyleForHeadItem(ItemTemplate const* headItemTemplate);
    uint32 GetIllusionNativeItemDisplayID(uint32 itemDisplayID, uint8 chrRaceID, uint8 gender);
    const EverQuestIllusionCharacter* GetIllusionCharacterForRaceAndGender(uint32 eqRaceID, uint8 gender);
    void GetMirrorImageItemDisplayIDsForPlayer(Player* player, uint8 chrRaceID, uint32* itemDisplayIDsOut);
    void GetMirrorImageItemDisplayIDs(Item const* const* lookItems, uint8 chrRaceID, uint8 gender, uint32* itemDisplayIDsOut);
    void GetMirrorImageItemDisplayIDs(ItemTemplate const* const* lookItemTemplates, uint8 chrRaceID, uint8 gender, uint32* itemDisplayIDsOut);
    bool BuildCharacterEnumLook(uint32 lowGuid, EverQuestEnumLookRow const& row, std::vector<uint8>& lookOut);
    uint64 CalculateIllusionCharacterGearSignature(Player* player, uint8 chrRaceID, uint8 faceByte);
    void BuildMirrorImageDataPacketForPlayer(Player* subject, uint8 chrRaceID, uint8 eqFaceByte, WorldPacket& dataOut);
    void BuildMirrorImageDataPacket(ObjectGuid guid, uint32 displayID, uint8 chrRaceID, uint8 gender, uint8 classID, uint8 skin, uint8 eqFaceByte, uint8 hairStyle,
        uint8 hairColor, uint8 facialHair, uint32 guildID, uint32 const* itemDisplayIDs, WorldPacket& dataOut);
    bool TryResolveEQIdentityForApparition(Player* player, uint8 classSlot, EverQuestApparitionIdentity& identityOut, std::string* reasonOut = nullptr);
    void BuildApparitionMirrorDataPacket(Player* player, ObjectGuid apparitionGUID, uint8 classSlot, EverQuestApparitionIdentity const& identity, WorldPacket& dataOut);
    void SendMirrorImageDataToNearbyPlayers(Player* player, EverQuestPlayerIllusionState* illusionState);
    bool TryGetIllusionCharacterMirrorDataForPlayer(Player* subject, uint8& chrRaceIDOut, uint8& eqFaceByteOut);
    void ApplyIllusionCharacterDisplayIfChanged(Player* player, EverQuestPlayerIllusionState* illusionState);
    float GetObjectScaleWithSizeAuras(Player* player, float baseScale);
    bool IsSpellASizeChangeSpell(SpellInfo const* spellInfo);
    void ApplyIllusionGearDisplayIfChanged(Player* player, EverQuestPlayerIllusionState* illusionState);
    void ApplyIllusionGearDisplayOnFormAuraApply(Player* player, uint32 formSpellID);
    void HandleIllusionFormAuraRemove(Player* player, uint32 spellID);
    void RefreshIllusionGearDisplayForPlayer(Player* player);
    void UpdatePlayerIllusionGearDisplay(Player* player, uint32 diffInMS);
    void ClearIllusionTrackingForPlayer(ObjectGuid playerGUID);
    void LoadIllusionObjectData();
    uint8 GetIllusionObjectClassForSpellID(uint32 spellID);
    uint8 GetIllusionObjectClassForFormSpellID(uint32 spellID);
    float GetIllusionObjectMaxDistanceForClass(uint8 illusionObjectClass);
    bool TryGetNearestIllusionObject(uint32 mapID, float x, float y, float z, uint8 illusionObjectClass, EverQuestIllusionObject& illusionObjectOut);
    bool HasIllusionObjectInRangeForCaster(Unit* caster, uint32 spellID);
    void ApplyIllusionObjectDisplayOnFormAuraApply(Player* player, uint32 formSpellID);
    void RefreshIllusionObjectDisplayForPlayer(Player* player);
    bool IsUnitInIllusionObjectForm(Unit* unit);
    bool IsUnitLevitating(Unit* unit);
    bool DoesSpellApplyLevitation(SpellInfo const* spellInfo);
    bool IsLevitationBlockedByIllusionObjectForm(SpellInfo const* spellInfo, Unit* target);
    bool IsLevitationBlockedByZone(SpellInfo const* spellInfo, Unit* target);
    void RemoveEQLevitationWhereNotAllowed(Player* player);
    void UpdateAirlessZoneForPlayer(Player* player);
    bool IsIllusionObjectFormBlockedByLevitation(uint32 spellID, Unit* target);
    void ClearStaleMirrorImageFlagForPlayer(Player* player);
    bool IsSpellBlockedByMinTargetLevel(uint32 spellID, Unit* target, Unit* caster, bool isCastFromItem);
    bool IsSpellBlockedByMaxCreatureTargetLevel(uint32 spellID, Unit* target, Unit* caster);
    bool IsSpellBlockedOnRaidBossTarget(uint32 spellID, Unit* target, Unit* caster);
    void CastWeaponProcSpell(Player* player, Unit* victim, uint32 spellID);
    bool IsCastingWeaponProcSpell();
    bool IsCreatureCharmBlockedByCharmLimits(uint32 spellID, Unit* target, Unit* caster);
    uint32 GetCharmProtectedDispelEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target);
    bool IsHealingSpell(SpellInfo const* spellInfo);
    bool IsGateSpell(SpellInfo const* spellInfo);
    bool IsDispelSpell(SpellInfo const* spellInfo);
    bool IsUnitCastingHealingSpell(Unit* unit);
    bool IsUnitCastingGateSpell(Unit* unit);
    bool IsUnitCastingDispelSpell(Unit* unit);
    bool IsEQBossTierCreature(Unit* unit);
    uint32 GetBossInterruptProtectedEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target);
    uint32 GetBossSilenceProtectedEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target);
    uint32 GetCreatureStunProtectedEffectMaskForTarget(SpellInfo const* spellInfo, Unit* target, Unit* caster);
    bool ApplyBardSongFearDiminishingReturnsOnAuraApply(Unit* target, Aura* aura);
    void RemoveCreatureFearDiminishingReturnState(Creature* creature);
    DiminishingGroup GetEQCrowdControlDiminishingGroup(SpellInfo const* spellInfo);
    bool IsPvPCrowdControlDurationCappedForTarget(Unit* target, Unit* caster);
    bool IsCrowdControlAppliedPastCoreDiminishingReturns(SpellInfo const* spellInfo, DiminishingGroup group, Unit* target, Unit* caster);
    void ApplyPvPCrowdControlRulesToAuraMaxDuration(Aura const* aura, int32& maxDuration);
    uint32 GetPvPChainedCrowdControlImmuneEffectMaskForTarget(Spell* spell, Unit* target);
    bool HandlePvPChainedCrowdControlDiminishingReturnsOnAuraApply(Unit* target, Aura* aura);
    bool IsEQSnareSpell(SpellInfo const* spellInfo);
    bool IsPvPSnareAuraApplication(Unit* target, Unit* caster);
    void ApplyPvPSnareRulesToAuraMaxDuration(Unit* target, Unit* caster, int32& maxDuration);
    bool HandlePvPSnareDiminishingReturnsOnAuraApply(Unit* target, Aura* aura);
    void ClearPvPSnareDiminishingReturnState(Unit* unit);
    void CancelBardSongsOnPvPSilenceAuraApply(Unit* target, Aura* aura);
    void SetInstrumentTotemCategoryIDFromConfigKey(const string& instrumentTypeName, uint32 totemCategoryID);
    uint8 GetInstrumentMaskForItem(Item* item);
    uint8 GetRangedSlotRestrictedInstrumentMaskForPlayer(Player* player);
    bool IsBardSongPlayableWithInstrumentMask(uint32 spellID, uint8 allowedInstrumentMask);
    bool IsBardSongBlockedByRangedSlotInstrumentForPlayer(Player* player, uint32 spellID);
    bool HandleBardSongRangedSlotInstrumentOnCheckCast(Player* player, Spell* spell, SpellCastResult& result);
    void CancelBardSongsBlockedByRangedSlotInstrumentForPlayer(Player* player);
    uint32 GetEQCharmEffectMask(SpellInfo const* spellInfo);
    bool IsEQCharmBlockedInPvP(SpellInfo const* spellInfo, Unit* target, Unit* caster);
    uint32 GetPvPEQCharmImmuneEffectMaskForTarget(Spell* spell, Unit* target);
    uint32 GetLossOfControlCategoryForSpellEffect(SpellInfo const* spellInfo, uint8 effectIndex);
    bool IsEQCreatureLossOfControlOnPlayer(SpellInfo const* spellInfo, Unit* caster, Unit* target);
    uint32 GetCreatureLossOfControlImmuneEffectMaskForTarget(Spell* spell, Unit* target, bool& isWholeSpellImmune);
    bool HandleCreatureLossOfControlOnPlayerAuraApply(Unit* target, Aura* aura);
    void ProcessEQFearBreakChecksForPlayer(Player* player, uint32 diff);
    SpellMissInfo RollEQSpellHitResultWithResistDiff(Unit* caster, Unit* target, SpellInfo const* spellInfo);
    bool RollEQBlindBreakCheck(Unit* caster, Unit* target, SpellInfo const* spellInfo);
    bool IsUnitInEQResistContext(Unit* unit);
    bool RollEQResist(Unit* caster, Unit* target, SpellInfo const* spellInfo);
    bool IsBlindWanderAllowedForUnit(Unit* target);
    void ApplyBlindWander(Unit* target, Aura* blindAura);
    void RemoveBlindWanderIfNoBlindRemains(Unit* target, Aura* removedBlindAura);
    int32 GetWipeHateListChanceOnLanding(Unit* target, int32 baseChance);
    void RollWipeHateListOnUnit(Unit* caster, Unit* target, int32 chance);
    void TurnPlayerToFaceNorth(Player* player);
    SpellCastResult GetCallPetCastResult(Unit* caster, bool quiet = false);
    // CoH-Q3 (29-L C6): a cast check of a dry Spell (Spell::IsMWDryCheck) gives the same answer as a real one but sends, counts and removes nothing.  The reason a
    // real cast would put in chat goes to the log here instead.  Word it without errgate's problem words
    void LogQuietSpellCheck(Player* player, uint32 spellID, char const* reason);
    bool IsPvPEQCharmAuraApplication(Unit* target, Aura* aura);
    bool WouldAssistFlagUnflaggedPlayerForPvP(Player* caster, Unit* target);
    bool IsFriendlySpellTargetSkippedToAvoidPvPFlag(Spell* spell, Unit* target);
    uint64 GetAuraEffectTrackingKeyForUnit(Unit* unit);
    AuraEffect* GetTrackedAuraEffectOnUnit(Unit* unit, uint32 spellID, uint8 effectIndex, ObjectGuid casterGUID);
    void TrackEQHasteAurasAndEnforceCapOnAuraApply(Unit* unit, Aura* aura);
    void UntrackEQHasteAurasAndEnforceCapOnAuraRemove(Unit* unit, Aura* aura);
    void EnforceEQHastePercentCapOnUnit(Unit* unit, vector<EverQuestUnitHasteAuraEffect>& trackedHasteAuraEffects);
    float GetEQHasteCapPercentForUnit(Unit* unit);
    int32 GetExclusiveAuraAmountForEffect(Unit const* target, AuraEffect const* auraEffect);
    bool DoesAuraHaveAttackPowerEffect(Aura* aura);
    bool IsHighestOnlyAttackPowerSpell(uint32 spellID);
    void TrackAttackPowerAurasAndEnforceHighestOnlyOnAuraApply(Unit* unit, Aura* aura);
    void UntrackAttackPowerAurasAndEnforceHighestOnlyOnAuraRemove(Unit* unit, Aura* aura);
    void EnforceHighestOnlyAttackPowerOnUnit(Unit* unit, vector<EverQuestUnitAttackPowerAuraEffect>& trackedAttackPowerAuraEffects);
    void ApplyEQSlowBossReductionOnAuraApply(Unit* unit, Aura* aura);
    bool TryGetEQSlowBossReducedAmount(Unit* unit, uint32 spellID, uint32 auraType, int32 naturalAmount, int32& reducedAmount);
    bool IsPerCasterDoTSharedAuraType(uint32 auraType);
    void EnforcePerCasterDoTCopyRulesOnAuraApply(Unit* unit, Aura* aura);
    void EnforcePerCasterDoTCopyRulesOnAuraRemove(Unit* unit, Aura* aura);
    void EnforceSharedEffectsAcrossPerCasterDoTCopies(Unit* unit, uint32 spellID, Aura* appliedAura, Aura* removedAura);
    void EnforceSharedEffectsOnAuraLinkedPerCasterDoTSpells(Unit* unit, uint32 spellID, ObjectGuid casterGUID, uint8 depth);
    void PreserveEQAuraAmountsThroughSaveAndLoadOnAuraApply(Aura* aura);
    bool IsItemArmorExcludedFromBearFormMultiplier(ItemTemplate const* itemTemplate);
    uint32 GetEquippedItemBaseArmorExcludedFromBearFormMultiplier(Item* item);
    uint32 GetEquippedBaseArmorExcludedFromBearFormMultiplierForPlayer(Player* player);
    void RefreshBearFormArmorShiftForPlayer(Player* player);
    void ClearBearFormArmorShiftForPlayer(ObjectGuid playerGUID);

    // EQ cast time: the worn cast time focus, the bard song rule and the cast speed helper (EverQuest_CastAdjustments.cpp; research 36-X2)
    void ApplyEQCastTimeOnCheckCast(Player* player, Spell* spell, bool strict);
    void ApplyCastSpeedHelperToPlayer(Player* player, uint32 helperSpellID, float castTimeMultiplier);
    void FinishEQCastTimeOnPrepare(Player* player, Spell* spell);
    void HandleEQCastTimeOnCancel(Player* player, Spell* spell);
    void ClearEQCastTimeForPlayer(Player* player);
    void HandleEQCastTimeOnCast(Player* player, Spell* spell);

    // EQ Class Auras (EverQuest_ClassAuras.cpp)
    void SetClassAuraSpellIDFromConfigKey(const string& spellTypeName, uint32 spellID);
    bool IsClassAuraSystemEnabled();
    uint32 GetClassAuraSpellID(EverQuestClassAuraSpellType spellType);
    void AddModOwnedClassAuraSpellIDs(std::unordered_set<uint32>& spellIDs); // MW-DEV stage 6 chunk 6.5: the class switch's derived auras
    uint8 GetEQClassForClassAuraSpellType(EverQuestClassAuraSpellType spellType);
    bool IsClassAuraSpell(uint32 spellID);
    bool PlayerHasClassAura(Player* player, EverQuestClassAuraSpellType auraSpellType);
    EverQuestPlayerClassAuraState* GetClassAuraStateForPlayer(Player* player);
    Unit* GetActiveClassAuraPetForPlayer(Player* player);
    void ReapplyClassAurasForPlayer(Player* player);
    void RefreshClassAurasForPlayer(Player* player);
    void RefreshClassAuraGearAurasForPlayer(Player* player);
    void UpdateClassAurasForPlayer(Player* player, uint32 diffInMS);
    void ClearClassAuraStateForPlayer(Player* player);
    void RefreshMonkArmorAuraForPlayer(Player* player);
    void RefreshBardInstrumentAuraForPlayer(Player* player);
    void UpdateEnchanterFocusForPlayer(Player* player);
    void UpdateWarriorClassAuraForPlayer(Player* player);
    void UpdateMonkChiSurgeForPlayer(Player* player);
    void UpdateRogueLuckyStrikeForPlayer(Player* player);
    void UpdateClericUnbrokenRadianceForPlayer(Player* player);
    void HandleClassAuraShadowKnightBloodDebtOnDamage(Unit* attacker, Unit* victim, uint32 damage);
    void UpdateShadowKnightBloodDebtForPlayer(Player* player);
    uint32 GetClassAuraShadowKnightBloodDebtAmount(Player* player);
    uint32 SpendClassAuraShadowKnightBloodDebt(Player* player);
    void SpendClassAuraRogueLuckyStrike(Player* player);
    void HandleClassAuraRogueLuckyStrikeOnCheckCast(Player* player, Spell* spell, bool strict);
    void RemoveClassAuraRogueLuckyStrikeHelper(Player* player);
    void HandleClassAuraWarriorMeleeAttackedOnRoll(Player* warrior, Unit const* attacker, int32& missChance, int32& dodgeChance, int32& parryChance, int32& blockChance, int32& critChance);
    void HandleClassAuraPaladinFullBlockOnMeleeDamage(Unit* attacker, Unit* victim, uint32& damage);
    bool HandleClassAuraPaladinFullBlockOnRoll(Player* paladin, Unit const* attacker, int32& blockChance);
    uint32 ConsumeClassAuraPaladinFullBlockAmount(Player* paladin, Unit* attacker);
    bool HandlePaladinFullBlockSwingLogPacketSend(WorldSession* session, WorldPacket const& packet);
    void UpdateWizardFocusMovementForPlayer(Player* player, uint32 diffInMS);
    void RefreshClassPetAurasForPlayer(Player* player);
    void ApplyClassPetAurasToPet(Pet* pet);
    void HandleClassAuraPetStrike(Unit* attacker, Unit* victim);
    void HandleClassAuraRangerDirectDamage(Unit* attacker, Unit* victim, SpellInfo const* spellInfo);
    void HandleClassAuraShamanStrike(Unit* attacker, Unit* victim);
    void ApplyClassAuraMeleeDamageMods(Unit* attacker, Unit* victim, uint32& damage);
    uint32 GetWeaponBaneDamage(Unit* attacker, Unit* victim, WeaponAttackType attackType);
    uint32 GetSpellWeaponBaneDamage(Unit* attacker, Unit* victim, SpellInfo const* spellInfo);
    uint32 GetBanishEffectMask(SpellInfo const* spellInfo);
    bool IsCreatureBanishCast(Spell const* spell, SpellCastTargets const* targets);
    void ApplyClassAuraDirectSpellDamageMods(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    void ApplyClassAuraCompoundInjuryDamageBonus(Unit* attacker, Unit* victim, int32& damage);
    void ApplyClassAuraRangerCompoundInjury(Player* ranger, Unit* target);
    void ApplyClassAuraPaladinUndeadDemonDamageBonus(Unit* attacker, Unit* victim, int32& damage);
    void ApplyClassAuraClericUnbrokenRadianceDamageBonus(Unit* attacker, int32& damage);
    void ApplyClassAuraEntangleStrikeDamageMods(Unit* attacker, Unit* victim, int32& damage, bool isMeleeDamage, bool isPhysicalDamage);
    uint32 GetClassAuraDruidNaturesBalanceBonusPercent(Player* druid, uint32 castBalanceType);
    void RecordClassAuraDruidNaturesBalanceRainPayout(EverQuestPlayerClassAuraState* state, SpellInfo const* rainSpellInfo, uint32 percent);
    uint32 GetRainWaveSpellID(uint32 rainSpellID, uint32& cloudDurationInMS);
    void RemoveClassAuraDruidNaturesBalanceStacks(Player* druid, uint32 castBalanceType);
    void ApplyClassAuraDruidNaturesBalanceDamageBonus(Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    void HandleClassAuraDruidNaturesBalanceOnCheckCast(Player* druid, SpellInfo const* spellInfo);
    void HandleClassAuraDruidNaturesBalanceOnSpellCast(Player* druid, SpellInfo const* spellInfo);
    void ApplyClassAuraPeriodicTickMods(Unit* target, Unit* attacker, uint32& amount, SpellInfo const* spellInfo);
    Unit* GetClassAuraNecromancerShadowExchangePet(Player* player, bool& isOutOfRange);
    void TransferClassAuraNecromancerDebuffsToPet(Player* player, Unit* pet);
    void DoClassAuraNecromancerShadowExchange(Player* player);
    Pet* GetClassAuraMagicianDetonatePet(Player* player);
    void DoClassAuraMagicianDetonateSummoned(Player* player);
    void ApplyClassAuraCastAdjustmentsOnCheckCast(Player* player, Spell* spell, bool strict);
    void FinishClassAuraCastAdjustmentsOnPrepare(Player* player, Spell* spell);
    void HandleClassAuraSpellCastCancel(Player* player, Spell* spell);
    void ClearClassAuraCastAdjustmentsForPlayer(Player* player);
    void HandleClassAuraSpellCast(Player* player, Spell* spell);
    bool IsMovementCastSnareExemptForPlayer(Player* player);
    void RefreshClassAuraTogglesForPlayer(Player* player);
    bool HandleClassAuraToggleOnCheckCast(Player* player, Spell* spell, SpellCastResult& result);
    bool IsCrouchSpell(uint32 spellID);
    bool IsPlayerCrouched(Player* player);
    bool HasRoomToStandUpFromCrouch(Player* player);
    bool HandleCrouchOnCheckCast(Player* player, Spell* spell, SpellCastResult& result);
    void HandleCrouchAuraApply(Unit* unit, Aura* aura);
    void HandleCrouchAuraRemove(Unit* unit, Aura* aura);
    bool IsCrouchHoldingUnitFlags(Unit const* unit);
    bool SyncCrouchFlags(Player* player);
    void RemoveCrouchAtLogin(Player* player);
    void RemoveCrouchOnDeathOrResurrect(Player* player);
    bool HandleCrouchCancelAuraPacketReceive(WorldSession* session, WorldPacket const& packet);
    bool HandleCrouchAttackSwingPacketReceive(WorldSession* session, WorldPacket const& packet);
    bool IsCarriedLightSpell(uint32 spellID);
    void ValidateCarriedLightSpells();
    uint8 GetCarriedLightTypeForItemTemplateID(uint32 itemTemplateID);
    uint8 GetCarriedLightLevelForLightType(uint8 lightType);
    uint8 CalculateCarriedLightTypeForPlayer(Player* player);
    uint8 CalculateCarriedLightTypeForItemTemplateIDs(const vector<uint32>& itemTemplateIDs);
    void ApplyCarriedLightAuraForUnit(Unit* unit, uint8 lightType);
    void RefreshCarriedLightForPlayer(Player* player);
    bool IsCarriedLightItemInEffectForPlayer(Player* player, uint32 itemTemplateID);
    bool ChooseCarriedLightForPlayer(Player* player, uint32 itemTemplateID);
    void SendCarriedLightDataToPlayer(Player* player);
    void RefreshCarriedLightForCreatureFromPreloadedLoot(Creature* creature);
    void RefreshCarriedLightForCreatureCorpse(Creature* creature);
    void QueueCarriedLightRefreshForPlayer(Player* player);
    void QueueCarriedLightCorpseRefreshForPlayer(Player* player, ObjectGuid corpseGUID);
    void UpdateCarriedLightForPlayer(Player* player, uint32 diffInMS);
    void ClearCarriedLightTrackingForPlayer(ObjectGuid playerGUID);
    void HandleClassAuraShamanWarspiritRemove(Unit* unit, Aura* aura);
    void HandleClassAuraShamanWarspiritApply(Player* player, Aura* aura);
    void HandleEQDeathKnightTalentsOnSpellCast(Player* player, Spell* spell);
    bool IsClassAuraShadowKnightFocusSpell(SpellInfo const* spellInfo);
    bool IsClassAuraShadowKnightFocusActiveForPlayer(Player* player);
    bool IsClassAuraShadowKnightFocusStockSpell(Spell* spell, SpellInfo const* spellInfo);
    bool HandleClassAuraShadowKnightFocusRangeOnCheckCast(Player* player, Spell* spell, bool strict, SpellCastResult& result);
    void HandleClassAuraShadowKnightFocusApply(Player* player, Aura* aura);
    void ApplyClassAuraShadowKnightFocusCooldown(Player* player, Spell* spell, SpellInfo const* spellInfo);
    void HandleClassAuraRangerFocusIgnoreMinRange(Spell* spell, bool& ignoreMinRange);
    void HandleClassAuraRangerFocusDeactivate(Player* player);

    void LoadQuestCompletionReputations();
    const list<EverQuestQuestCompletionReputation>& GetQuestCompletionReputationsForQuestTemplate(uint32 questTemplateID);
    void LoadQuestReactions();
    const list<EverQuestQuestReaction>& GetQuestReactions(uint32 questTemplateID);
    void LoadQuestFactionRequirements();
    bool IsQuestBlockedByFactionStandingForPlayer(Player* player, Quest const* quest);
    void SendFactionGatedQuestRefusalToPlayer(Player* player, Quest const* quest);
    void QueueFactionGatedQuestRefreshForPlayer(ObjectGuid playerGUID);
    void UpdateFactionGatedQuestsForPlayer(Player* player, uint32 diffInMS);
    void RefreshFactionGatedQuestsForPlayer(Player* player);
    bool AreNonFactionQuestObjectivesMetForPlayer(Player* player, Quest const* quest, uint16 questLogSlot);
    void LoadGossipReactions();
    void LoadTimedPortData();
    bool HandleGossipHello(Player* player, Creature* creature);
    bool HandleGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action);
    string FormatGossipTextForPlayer(Player* player, const string& text);
    void LoadPetData();
    void LoadPetOwnerClassData();
    void LoadPetSilentDisplayData();
    void LoadWarderLookData();
    void LoadEQRaceStartData();
    void ProbeEQStartClassColumn();
    void LoadEQRaceAlignmentData();
    void ApplyWarderLookToPet(Pet* pet);
    void RefreshPetScalingFromOwner(Pet* pet);
    bool ShouldPetLoadAtOwnerWhenPositionInvalid(Pet const* pet);
    void RemoveDisciplineStandInsOnAuraRemove(Player* player, Aura const* aura, AuraRemoveMode mode);
    void SendDisciplineCooldownsToClient(Player* player, uint32 skipSpellID, uint32 lockoutInMS);
    void RemoveInvalidPetSilentDisplays();
    void LoadDruidFormDisplayData();
    void RemoveInvalidDruidFormDisplays();
    uint32 GetSilentFidgetDisplayIDForDisplayID(uint32 displayID) const;
    void UpdatePetFidgetSilence(Creature* creature);
    bool HasPetDataForCreatureTemplateID(uint32 creatureTemplateID);
    const EverQuestPet& GetPetDataForCreatureTemplateID(uint32 creatureTemplateID);
    void TryResummonTemporaryUnsummonedEQPet(Player* player);
    void FixInvalidCharacterPetModelIDs();
    void RemoveStaleSavedPetSpells();
    bool CanPetCreatureTemplateTeachSpell(uint32 creatureTemplateID, uint32 spellID);
    void TeachPetOverflowTemplateSpells(Player* player);
    void LoadCreatePlayerData();
    bool HasCreatePlayerData(uint8 raceID, uint8 classID);
    const EverQuestPlayerCreateInfo& GetPlayerCreateInfo(uint8 raceID, uint8 classID);
    const EverQuestPlayerCreateInfo& GetPlayerCreateInfoForPlayer(Player* player);
    uint32 GetPlayerCreateInfoStartOptionKey(uint8 raceID, uint8 classID, uint8 startOption);
    uint8 GetPlayerStartOption(Player* player);
    EverQuestPlayerStartOptionState GetPlayerOriginState(Player* player);
    bool TryGetCachedPlayerOriginState(Player* player, EverQuestPlayerStartOptionState& stateOut);
    uint32 GetEQIdentityRaceIDForPlayer(Player* player, EverQuestPlayerStartOptionState const& originState, uint32* guiseItemIDOut = nullptr, uint32* guiseFormSpellIDOut = nullptr);
    uint32 GetEQRaceStartKey(uint32 eqRaceID, uint8 eqClassID, uint8 startChoice) const;
    // Research 18 chunk 18.5: the gender of the character's EverQuest identity (world 5's, Player::GetIdentityGender; the native gender with no
    // identity row, so every older character is unchanged).  Read on the thread that owns the player
    uint8 GetEQIdentityGender(Player* player) const;
    // Review L3: the same for a character that is not in the world (the race change): its world 5 identity row's gender, else nativeGender
    uint8 GetEQIdentityGenderForCharacter(uint32 lowGuid, uint8 nativeGender);
    // The EverQuest page's start row actually found for the character (eqStartClass, else the class byte's base class); null for none
    EverQuestPlayerCreateInfo const* FindEQRaceStartForPlayer(Player* player);
    bool ReadPlayerCreateData(std::vector<uint8> const& modData, EverQuestPlayerCreateData& createDataOut) const;
    void ValidatePlayerCreateLook(uint32 eqRaceID, uint8 gender, EverQuestPlayerCreateData& createData);
    bool SetEQRaceStartForNewPlayer(Player* player, EverQuestPlayerCreateData createData);
    void HandleCharacterFactionOrRaceChange(ObjectGuid guid, std::vector<uint8> const& modData);
    void DeleteRacialGuiseAurasForCharacter(uint32 lowGuid, uint32 eqRaceID);
    // MW-DEV 18.27a: the guise spells of eqRaceID's guise items, or with everyRaceBut of every other race's (startup data only)
    void CollectRacialGuiseSpellIDs(uint32 eqRaceID, bool everyRaceBut, std::vector<uint32>& spellIDsOut);
    void HandleCharacterCustomize(ObjectGuid guid, uint8 oldGender, uint8 newGender);
    bool HandleCombinerItemUse(Player* player, Item* item, SpellCastTargets const& targets, uint8 castCount, uint32 glyphIndex);
    void AddCharacterOriginsToEnumPacket(std::vector<ObjectGuid> const& guids, WorldPacket& data);
    void AddCharacterLooksToEnum(std::vector<ObjectGuid> const& guids, std::unordered_map<uint32, std::map<uint8, std::vector<uint8>>>& looks);
    void ClearCharacterEnumLookRows();
    uint32 GetEQIdentityRaceIDForCharacter(EverQuestEnumLookRow const& row);
    uint32 GetEQRaceIDForGuiseItem(uint32 guiseItemID) const;
    uint32 GetRaceMaskForAlignment(uint8 alignment) const;
    int32 GetBaseReputationForMasks(FactionEntry const* factionEntry, uint32 raceMask, uint32 classMask) const;
    void ApplyEQOriginFactionStandingForPlayer(Player* player);
    void GetIllusionLookBytesForPlayer(Player* player, uint8 chrRaceID, uint8& hairStyleOut, uint8& hairColorOut, uint8& facialHairOut, uint8& skinOut);
    void GetIllusionLookBytes(EverQuestPlayerStartOptionState const& originState, uint8 nativeGender, uint8 chrRaceID, uint8 helmHairStyle, uint8& hairStyleOut,
        uint8& hairColorOut, uint8& facialHairOut, uint8& skinOut);
    bool IsIllusionFaceValid(EverQuestIllusionCharacter const* illusionCharacter, uint32 faceID) const;
    void LoadAutoLearnSkillsData();
    const list<uint32>& GetAutoLearnSkillsForClass(uint8 classID);
    void LoadAutoLearnSpellsData();
    const list<EverQuestAutoLearnSpell>& GetAutoLearnSpellsForClass(uint8 classID);
    void LoadPlayerClassStartItemData();
    bool GrantClassStartItemsForPlayer(Player* player, uint8 eqClassID);
    void GrantPendingClassStartItemsForPlayer(Player* player);
    void SetPendingStartItemEQClassForPlayer(Player* player, uint8 eqClassID);
    void ApplyAutoLearnedClassSkillsAndSpells(Player* player);
    void GrantDeathKnightStarterAbilitiesIfNeeded(Player* player);
    void GrantDeathKnightDungeonFinderQuestIfNeeded(Player* player);
    void LowerDeathKnightGlyphRequiredLevels();
    void AddHearthstoneForNewCharacter(Player* player);
    bool IsItemTemplateAMasterTotem(Player* player, ItemTemplate const* itemTemplate);
    bool IsPlayerCarryingMasterTotem(Player* player);
    void AddMasterTotemForShaman(Player* player);
    void AddRacialGuiseItemForPlayer(Player* player);
    void ApplyCorpseIllusionNativeDisplayOnDeath(Player* player);
    void ApplyIllusionCharacterLookToNewCorpse(Corpse* corpse);
    void RestoreNativeDisplayAfterCorpseIllusion(Player* player);
    void GrantLegacyAchievementIfEligible(Player* player);
    void GrantStartAchievementIfMissing(Player* player);
    uint8 GetLevelForEQRules(Unit const* unit);
    uint8 GetContentLevelsForEQCreatureKill(Unit const* victim, uint8 contentLevels);
    void GrantCreatureGossipHelloAchievement(Player* player, Creature* creature);
    void ApplyAdventurerAuraStateOnLogin(Player* player);
    void UpdateAdventurerAuraAfterGameIdentityForm(Player* player);
    bool IsInGameIdentityForm(Player* player);
    bool IsMapIDAnEverQuestMap(uint32 mapID);
    bool IsZoneWideGroupRewardEnabledForMap(uint32 mapID);
    bool IsInZoneWideGroupRewardRange(Player* member, WorldObject* rewardSource);
    void BuildZoneWideKillReward(Group* group, Player* killer, Unit* victim, EverQuestZoneWideKillReward& outReward);
    float GetZoneWideGroupExperienceRate(Player* player, const EverQuestZoneWideKillReward& reward);
    bool IsAlternateGroupExperienceFormulaActive(uint32 aliveMemberCount);
    float GetAlternateGroupExperienceRate(uint8 memberLevel, uint32 aliveMemberCount, uint32 aliveSumLevel);
    static float GetRetailGroupExperienceRate(uint8 memberLevel, uint32 aliveMemberCount, uint32 aliveSumLevel, bool isRaid);
    void BuildGroupKillLevels(Player* killer, Unit* victim, EverQuestGroupKillLevels& outLevels);
    float GetGroupExperienceCorrectionForKill(Player* killer, Unit* victim);
    float GetGroupExperienceRateForMember(Player* member, const EverQuestZoneWideKillReward& reward);
    uint32 GetExperienceGainAtRealLevel(Player* player, Unit* victim, bool isBattleGround);
    uint32 GetKillExperienceForLevelCappedPlayer(Player* player, Player* killer, Unit* victim, float shareRate);
    bool CanPetGainExperienceFromOwner(Player* owner);
    void GiveKillExperienceToPetOfPlayer(Player* owner, uint32 ownerExperience);
    void ApplyEQOnkillReputationsForPlayer(Player* player, Unit* victim);
    void GrantZoneWideGroupRewardsForKill(Player* killer, Unit* victim, const EverQuestZoneWideKillReward& reward);
    void ApplyZoneWideGroupLootAccess(Loot* loot, Player* lootOwner, bool personal);
    void SplitNeverLootStackItems(Loot* loot);
    void ApplyZoneWideGroupMoneyShare(Player* looter, Loot* loot);
    bool IsCreatureKillDisqualifyingForAdventurer(Player* player, Unit* victim);
    bool DoesCreatureKillOfferExperienceForAdventurer(Player* player, Unit* victim);
    void ArmAdventurerKillReputationWatch(Player* player);
    void DisarmAdventurerKillReputationWatch();
    bool IsAdventurerKillReputationWatchArmedForPlayer(Player* player);
    bool IsQuestDisqualifyingForAdventurer(Player* player, uint32 questID);
    bool IsPlayerDisqualifiedFromAdventurer(Player* player);
    bool DisqualifyPlayerFromAdventurer(Player* player);
    void SaveAdventurerDisqualifiedForPlayer(Player* player);
    void SaveAdventurerLevelSnapshotForPlayer(Player* player);
    bool TryGetAdventurerLevelSnapshotForPlayerGUID(uint32 playerGUIDCounter, EverQuestAdventurerLossSnapshot& snapshotOut);
    bool RestoreAdventurerForPlayer(Player* targetPlayer, Player* gmPlayer, EverQuestAdventurerRestoreReport& reportOut);
    // MW-DEV stage 8 chunk 8.7: the restore on the class sets (the stock slots and class containers, the stored sets of the classes that are not
    // active, the bags), its notes of what it leaves, and the level half's rule for one class (shared with .eqadventurer info)
    void CollectNonEverQuestItemsFromLiveInventory(Player* player, vector<EverQuestAdventurerStrippedItem>& strippedItems, EverQuestAdventurerRestoreReport& report,
        CharacterDatabaseTransaction& transaction);
    bool CollectNonEverQuestItemsFromStoredClassSets(Player* player, Player* gmPlayer, std::vector<std::pair<uint8, uint32>> const& storedClasses,
        vector<MWClassEquipmentMailPlan>& plans, EverQuestAdventurerRestoreReport& report, std::string& refusal);
    // MW-DEV stage 9 chunk 9.7 (EverQuest_AdventurerRestoreBags.cpp): the restore over the four carried inventories (every loaded one, contents before
    // bags; a stored class inventory's lines and kept bags), and the refusals of the bags
    void CollectNonEverQuestItemsFromCarriedContents(Player* player, vector<EverQuestAdventurerStrippedItem>& strippedItems, EverQuestAdventurerRestoreReport& report,
        CharacterDatabaseTransaction& transaction);
    void CollectNonEverQuestBagsFromCarriedInventories(Player* player, vector<EverQuestAdventurerStrippedItem>& strippedItems, EverQuestAdventurerRestoreReport& report,
        CharacterDatabaseTransaction& transaction);
    std::string GetAdventurerRestoreCarriedPlaceText(Player* player, Item* item, uint8 inventory);
    std::string GetAdventurerRestoreStoredInventoryPlaceText(MWClassMailItemSource const& source);
    void AddAdventurerRestoreKeptStoredBagNotes(MWClassEquipmentMailPlan const& plan, std::string const& className, EverQuestAdventurerRestoreReport& report);
    bool GetAdventurerRestoreCarriedRefusal(Player* player, std::string& refusal);
    void AddAdventurerRestoreNotTakenNotes(Player* player, EverQuestAdventurerRestoreReport& report);
    EverQuestAdventurerLevelAction GetAdventurerRestoreLevelActionForPlayer(Player* player, uint8 eqClassID, uint8 snapshotLevel, uint8& currentLevelOut, std::string& reasonOut);
    void GrantAdventurerAchievementIfAccountEarned(Player* player);
    void ProcessAdventurerStateOnLevelChange(Player* player);
    void LoadCreatureLootData();
    bool HasCreatureLootDataForCreatureTemplateEntryID(uint32 creatureTemplateEntryID);
    bool HasPreloadedLootItemIDsForCreatureGUID(Map* map, ObjectGuid creatureGUID);
    bool HasPreloadedLootItemIDForCreatureGUID(Map* map, ObjectGuid creatureGUID, uint32 itemTemplateID);
    uint32 GetPreloadedLootCountForCreatureGUID(Map* map, ObjectGuid creatureGUID, uint32 itemTemplateID);
    const vector<uint32>& GetPreloadedLootIDsForCreatureGUID(Map* map, ObjectGuid creatureGUID);
    void ClearPreloadedLootIDsForCreatureGUID(Map* map, ObjectGuid creatureGUID);
    void TrackVisualEquippedItemsForCreatureGUID(Map* map, ObjectGuid creatureGUID, uint32 mainhandItemID, uint32 offhandItemID, bool isDualWielding);
    void ClearVisualEquippedItemsForCreatureGUID(Map* map, ObjectGuid creatureGUID);
    bool IsCreatureDualWielding(Map* map, ObjectGuid creatureGUID);
    uint32 GetEQNPCMeleeWeaponSkillForLevel(uint32 level);
    void TryDoCreatureEQMeleeExtraAttacks(Unit* attacker, Unit* victim);
    void StoreCreatureRangedAttackState(Creature* creature, float minRange, float maxRange, int32 damageModPct);
    void RemoveCreatureRangedAttackState(Creature* creature);
    void UpdateCreatureRangedAttack(Creature* creature, uint32 diff);
    void SetupCreatureCombatAbilities(Creature* creature);
    void RemoveCreatureCombatAbilityState(Creature* creature);
    void UpdateCreatureCombatAbilities(Creature* creature, uint32 diff);
    void UpdateCreatureEnrage(Creature* creature, EverQuestCreatureCombatAbilityState* state, uint32 diff);
    void UpdateCreatureSpecialAttacks(Creature* creature, EverQuestCreatureCombatAbilityState* state, uint32 diff);
    void SetupCreatureSummon(Creature* creature);
    void RemoveCreatureSummonState(Creature* creature);
    void UpdateCreatureSummon(Creature* creature, uint32 diff);
    void DoCreatureCombatAbilitySwingRound(Creature* creature, Unit* target, uint32 damagePct);
    void DoCreatureFlurry(Creature* creature, Unit* victim);
    void DoCreatureRampage(Creature* creature, Unit* victim, float range, uint32 damagePct);
    void DoCreatureWildRampage(Creature* creature, Unit* victim, uint32 maxTargets, uint32 damagePct);
    bool IsCreatureAreaSwingRoundInProgress();
    bool IsCreatureOffHandRoundInProgress();
    bool IsCreatureEnragedForRiposte(Unit const* unit, Unit const* attacker);
    void TryDoCreatureEnrageRiposteCounter(Unit* victim, Unit* attacker);
    bool IsSpellRipostedByCreatureEnrage(Spell* spell, Unit* target, SpellMissInfo missCondition);
    void HandleCreatureEnrageRiposteOnSpellCast(Spell* spell, Unit* caster);
    void ApplyCreatureCombatAbilityDamageMod(Unit* attacker, uint32& damage);
    float GetCreatureSpellDamageMultiplier(Unit const* attacker, SpellInfo const* spellInfo);
    bool IsEQWorldBossTierCreature(Unit const* unit);
    void ApplyWorldBossHealthMultiplier(Creature* creature);
    void ApplyWorldBossMeleeDamageMultiplier(Unit* attacker, uint32& damage);
    uint32 GetWorldBossLootRollPassCount(Creature* creature);
    void QueueWorldBossKillAnnouncement(Creature* deadCreature, Unit* killer);
    void ProcessPendingWorldBossKillAnnouncements();
    void RemoveCreatureUnstickState(Creature* creature);
    void CalculateUnstickTeleportPosition(Creature* creature, Unit* victim, float& xOut, float& yOut, float& zOut);
    void UpdateCreatureUnstick(Creature* creature, uint32 diff);
    void UpdateNonEQCreatureLeash(Creature* creature);
    bool TryGetCustomSocialAggroScale(Creature* creature, float& scaleOut);
    void DoScaledSocialAggroSearch(Creature* caller, Unit* victim, float scale, float maxAgroZDistance);
    void ApplyScaledCreatureSocialAggroOnEngage(Creature* creature, Unit* victim);
    void ProcessCreatureRetaliationOnDamage(Unit* attacker, Unit* victim);
    void RemoveCreatureCrowdControlAurasFromPlayersOnDeath(Creature* deadCreature);
    void UpdateCreatureScaledSocialAggro(Creature* creature, uint32 diff);
    void RemoveCreatureSocialAggroState(Creature* creature);
    bool IsCreatureAssistBlockedByHarmony(Creature* assistant, Creature* caller);
    bool IsHarmonySocialAggroTakeoverNeeded(Creature* creature);
    int32 GetSmallestLullAggroRangeInHundredths(Unit* unit, Aura const* excludedAura, AuraEffect const** smallestEffectOut);
    int32 GetLullAggroRangeAuraAmount(Unit* unit, int32 lullAggroRangeInHundredths);
    int32 GetLullAggroRangeAmountForNewEffect(Unit* unit, AuraEffect const* newLullEffect);
    void RefreshLullAggroRanges(Unit* unit, Aura const* excludedAura);
    float GetMaxAgroZDistanceForMap(uint32 mapID);

    // EQ horses: they stay on EQ maps and off indoor zones, and fade where they can't go
    bool HandleEQMountOnCheckCast(Player* player, Spell* spell, SpellCastResult& res);

    // Worn item focus effects: the best worn focus of a type that covers the spell, as a percent.  Only the strongest counts, as in EQ.  34-A4
    // (research 34 D1628, D27): the AA ranks in effect are a second source beside the worn items, the best AA focus added to the best item focus
    // (EQ_AA_FOCUS_ADDS_TO_ITEM_FOCUS); the name stays, every caller asks it for "the focus" of a type
    void LoadItemFocusDataFromDB();
    uint32 GetItemFocusPercentForPlayer(Player* player, uint32 focusType, SpellInfo const* spellInfo);
    // 34-A4: the same lookup with where its answer came from (.eqaa focus).  Skipped names the gate that gave 0 before any source was read
    struct FocusBreakdown
    {
        uint32 Percent = 0;
        uint32 ItemPercent = 0;
        uint32 ItemTemplateID = 0;
        uint32 AAPercent = 0;
        uint16 AAID = 0;
        uint8 AARank = 0;
        char const* Skipped = nullptr;
    };
    void GetFocusBreakdownForPlayer(Player* player, uint32 focusType, SpellInfo const* spellInfo, FocusBreakdown& out);
    // Whether a focus's limits cover a spell (the spell level and the duration at the caster's level worked out by the caller)
    // (D28: an AA focus passes the spell's cast time before the buff cap, which a minimum cast time limit is checked against when longer)
    static bool DoesFocusCoverSpell(EverQuestItemFocus const& focus, SpellInfo const* spellInfo, EverQuestSpell const& spellData, uint32 spellLevel,
        int32 durationAtCasterLevel, uint32 castTimeForMinimumInMS = 0);
    bool IsReagentExemptFromConservation(uint32 itemTemplateID);
    uint32 GetSpellLevelForPlayerEQClasses(Player* player, SpellInfo const* spellInfo, EverQuestSpell const& spellData);
    int32 GetEQSpellAuraDurationInMSForLevel(EverQuestSpell const& spellData, uint8 level);
    void RefreshItemFocusRangeAuraForPlayer(Player* player);
    void LoadDisciplineData();
    void HandleDeathSaveOnDamage(Unit* attacker, Unit* victim, uint32& damage);
    bool IsEQDestroySpell(SpellInfo const* spellInfo);
    bool IsDestroySpellBlockedByTarget(SpellInfo const* spellInfo, Unit* target);
    bool HandleDestroySpellHit(Spell* spell, Unit* target);
    void ShadowStepPlayer(Player* player);
    void ReclaimPetForPlayer(Player* player);
    void UpdateEQMountRulesForPlayer(Player* player);
    void LoadTrapData();
    void UpdateTrapsForPlayer(Player* player, uint32 diffInMS);
    void LoadForbiddenAreaData();
    void UpdateForbiddenAreasForPlayer(Player* player, uint32 diffInMS);
    bool IsDisciplineSpell(uint32 spellID);
    bool HandleDisciplineOnCheckCast(Player* player, Spell* spell, SpellCastResult& res);
    // EverQuest combat skills (research 38-B, EverQuest_CombatSkills.cpp): the skill value from the TAKP cap table, the button rules, Disarm
    void LoadSkillCapData();
    void ValidateRiposteEffectSpell();
    uint16 GetEQSkillForSpell(uint32 spellID);
    bool IsEQCombatSkillButton(uint32 spellID);
    bool IsEQMonkAttackSkill(uint16 eqSkill);
    uint16 GetEQSkillCap(uint16 eqSkill, uint8 eqClassID, uint8 level);
    uint8 GetEQSkillLevelForEQClass(Player* player, uint8 eqClassID);
    uint16 GetEQSkillValue(Player* player, uint16 eqSkill);
    // Research 38-P (EverQuest_CombatSkills.cpp): the passives Block Body, Riposte, Double Attack and Safe Fall
    uint16 GetEQSkillValueAndLevel(Player* player, uint16 eqSkill, uint8& level, uint8& eqClassID);
    uint32 GetEQCombatSkillPassiveSpellID(uint16 eqSkill);
    bool HasEQPassive(Player* player, uint16 eqSkill);
    EverQuestPlayerCombatSkillState* GetCombatSkillStateForPlayer(Player* player);
    bool IsInEQModuleSwing(Unit* unit);
    bool IsEQRiposteForced(Player* player);
    bool IsEQDoubleAttackForced(Player* player);
    bool IsEQCombatSkillAvoidanceAllowed(Player* holder);
    bool RollEQBlockBody(Player* holder, Unit* attacker, bool isSpell, uint32 detail, uint32 rolled);
    bool RollEQRiposte(Player* holder, Unit* attacker, bool isSpell, uint32 detail, uint32 rolled);
    char const* GetEQModuleSwingRefusal(Player* player, Unit* target, WeaponAttackType attType);
    bool DoEQModuleSwing(Player* player, ObjectGuid const& targetGUID, WeaponAttackType attType, char const* kind, uint32 effectSpellID = 0);
    void QueueEQRiposteCounterSwing(Player* holder, Unit* attacker);
    void HandleCombatSkillsOnMeleeOutcome(Unit* attacker, Unit* victim, WeaponAttackType attType, MeleeHitOutcome& outcome, uint8& mwOutcomeFlags);
    SpellMissInfo HandleCombatSkillsOnSpellHitResult(Spell* spell, Unit* target, SpellMissInfo missCondition);
    void HandleEQDoubleAttackOnSwing(Player* player, Unit* victim, WeaponAttackType attType, MeleeHitOutcome outcome);
    void UpdateCombatSkillsForPlayer(Player* player);
    void OnEQRiposte(Player* holder, Unit* attacker);
    uint32 GetEQAcrobaticsYards(Player* player);
    void UpdateEQSafeFallAmountForPlayer(Player* player);
    void BuildCombatSkillPassiveLines(Player* player, std::vector<std::string>& lines);
    bool HandleCombatSkillOnCheckCast(Player* player, Spell* spell, bool strict, SpellCastResult& res);
    bool IsEQCombatSkillStunAllowed(Unit* caster, uint16 eqSkill);
    bool IsEQCombatSkillStunStripped(SpellInfo const* spellInfo, Unit* caster);
    bool IsEQCombatSkillStunBlockedOnTarget(SpellInfo const* spellInfo, Unit* target);
    uint32 GetEQCombatSkillStunEffectMaskToStrip(SpellInfo const* spellInfo, Unit* caster, Unit* target);
    void PrepareEQCombatSkillSpellInfoOnLoad(SpellInfo* spellInfo);
    uint32 GetEQNPCOffenseForDisarm(Unit* creature, uint8 eqLevel);
    void HandleCombatSkillDisarmOnDummyEffect(WorldObject* caster, uint32 spellID, Creature* target);
    void ApplyCombatSkillDisarmMeleeDamageCut(Unit* attacker, WeaponAttackType attackType, uint32& damage);
    void ApplyCombatSkillSpellDamageRules(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    void OnEQMonkAttackLanded(Player* player, Unit* target, uint16 eqSkill);
    bool IsSpellExcludedFromItemFocus(SpellInfo const* spellInfo, EverQuestSpell const& spellData);
    void HandleDisciplineCast(Player* player, SpellInfo const* spellInfo);
    uint32 GetDisciplineReuseInSecondsForPlayer(Player* player, uint32 spellID);
    void SendDisciplineReusesToPlayer(Player* player);
    void RemoveActiveDisciplines(Player* player);
    int32 GetDisciplineMeleeCritChanceBonus(Unit const* attacker, Unit const* victim);
    void ApplyItemFocusToSpellAmount(Unit* caster, uint32 focusType, SpellInfo const* spellInfo, int32& amount);
    void RemoveEQMountWhereNotAllowed(Player* player);
    void RegisterOutdoorOnlySpell(SpellInfo* spellInfo);
    void RemoveEQMountAtLogin(Player* player);
    bool IsBlockedByAgroZDistance(WorldObject const* source, WorldObject const* target, float maxAgroZDistance);
    bool IsSocialAggroOverrideNeededForCreature(Creature* creature, float& scaleOut, float& maxAgroZDistanceOut);
    void MarkCreatureAgroZBlockOnEngage(Creature* creature, Unit* victim);
    void UpdateCreatureAgroZBlock(Creature* creature, uint32 diff);
    void RemoveCreatureAgroZBlockState(Creature* creature);
    bool ShouldBlockCreatureInitialAgroOnPet(Unit const* unit, Unit const* target);
    void StoreCreatureAggroPosition(Creature* creature);
    void RemoveCreatureAggroPositionState(Creature* creature);
    void TeleportCreatureToLastAggroPosition(Creature* creature, uint32 gateSpellID);
    void RemoveVisualEquippedItemForCreatureGUIDIfExists(Map* map, ObjectGuid creatureGUID, uint32 itemTemplateID);
    void LoadShipTriggerData();
    const vector<EverQuestTransportShipTrigger>& GetShipTriggersForShip(int triggeringGameObjectTemplateEntryID);
    void LoadCreatureInstanceData();
    const EverQuestCreatureInstance& GetCreatureInstanceData(uint32 creatureInstanceGUID);
    void LoadCreatureWaypointData();
    const vector<EverQuestCreatureWaypoint>& GetWaypoints(uint32 mapID, uint32 waypointListID);
    void LoadForageData();
    const vector<EverQuestForageZoneItem>& GetForageZoneItemsInMap(uint32 mapID);
    void LoadZoneSafePointData();
    void LoadZoneLineData();
    void SendPlayerToZoneSafePoint(Player* player, bool includeGroup);
    void ValidateGraveyardDomainConfiguration();
    uint32 GetNearestEverQuestGraveyardIDForPosition(uint32 mapID, float x, float y, float z);
    uint32 GetFallbackEverQuestGraveyardID();
    void EnforceGraveyardDomainForDeath(Player* player, TeamId teamId, bool nearCorpse, uint32& graveyardOverride);
    void EnforceWorldDomainAtLogin(Player* player);
    bool TryReturnGhostToNorrathGraveyardAtLogin(Player* player, uint32 arrivalMapID);
    bool TryReturnCharacterToNorrathAtLogin(Player* player, uint32 arrivalMapID);
    void LoadZoneData();
    void AlignRaidInstanceResetTimes();
    void LoadZoneTeleportDestinationData();
    bool IsZoneTeleportDestination(uint32 mapID, float x, float y, float z);
    uint32 GetInstanceMapIDForZoneTeleport(Player* player, uint32 destinationMapID);
    bool TryRerouteZoneTeleportIntoInstance(Player* player, uint32 destinationMapID, float x, float y, float z, float orientation, uint32 options);
    uint32 GetInstanceRaidLowMapIDForMap(uint32 mapID);
    uint32 GetOpenWorldMapIDForMapID(uint32 mapID);
    bool IsMapInstanceRaidLow(uint32 mapID);
    void UpdateRaidLowInstanceStateForPlayer(Player* player);
    void ClearRaidLowInstanceStateForPlayer(ObjectGuid playerGUID);
    bool HasOccupiedRaidLowInstanceForMap(ObjectGuid playerGUID, uint32 raidLowMapID);
    bool ShouldZoneLineEnterInstanceRaidLow(Player* player, uint32 raidLowMapID);
    // Where a zone line sends the player: the trigger's teleport row, with the axes the EQ zone line keeps taken from the player, set on the
    // ground and moved out of any zone line box there.  False when the trigger has no teleport row
    bool GetZoneLineDestination(Player* player, AreaTrigger const* trigger, uint32& mapID, float& x, float& y, float& z, float& orientation);
    bool IsEverQuestZoneLine(uint32 areaTriggerID);
    bool AlignZoneLineArrivalToGround(EQZoneMap const* zoneMap, float x, float y, float& z);
    void MoveZoneLineArrivalOutOfZoneLines(uint32 mapID, EQZoneMap const* zoneMap, float& x, float& y, float& z, float orientation);
    bool HandleZoneLineAreaTrigger(Player* player, AreaTrigger const* trigger);
    bool TryZoneLineIntoInstanceRaidLow(Player* player, AreaTrigger const* trigger);
    uint32 GetInstanceDungeonMapIDForMap(uint32 mapID);
    bool IsMapInstanceDungeon(uint32 mapID);
    void UpdateInstanceDungeonStateForPlayer(Player* player);
    void ClearInstanceDungeonStateForPlayer(ObjectGuid playerGUID);
    void ForgetInstanceDungeonForPlayer(ObjectGuid playerGUID, uint32 dungeonMapID);
    uint32 GetLastInstanceDungeonIDForPlayer(ObjectGuid playerGUID, uint32 dungeonMapID);
    void TryRestoreInstanceDungeonBindForPlayer(Player* player, uint32 dungeonMapID);
    bool IsCreatureBlockedFromInstanceMap(uint32 creatureTemplateID, Map* map);
    void SpawnGameEventCreaturesIntoLiveInstances(int16 eventID);
    void SpawnGameEventCreatureIntoInstanceMap(Map* map, ObjectGuid::LowType spawnID, CreatureData const* creatureData);
    bool TryZoneLineIntoInstanceDungeon(Player* player, AreaTrigger const* trigger);
    void SendInstanceDungeonEntryMessageToPlayer(Player* player);
    void RestoreInstanceValidityOutsideInstances(Player* player);
    bool TeleportPlayerOutOfInstanceForEviction(Player* player);
    bool HandleInstanceEvictionRepop(Player* player);
    bool IsBindAllowedForMap(uint32 mapID);
    uint32 GetRequiredKeyItemIDForMap(uint32 mapID);
    bool DoesPlayerHaveRequiredKeyForMap(Player* player, uint32 mapID);
    std::string GetRequiredKeyItemName(uint32 requiredKeyItemID);
    std::string GetZoneNameForMap(uint32 mapID);
    bool IsMapRestrictedByExpansion(uint32 mapID);
    bool IsLuclinServer() const;
    bool IsMapRestrictedForPlayers(uint32 mapID);
    bool RelocatePlayerOutOfRestrictedMap(Player* player);
    void UpdateRestrictedMapPlayerCheck(uint32 diff);
    void UpdateTimedPorts(uint32 diff);
    void ApplyTimedPortToPlayer(Player* player, const EverQuestTimedPort& timedPort);
    void SettleTimedPortTokenOnMapChange(Player* player);
    void GiveBackTimedPortToken(Player* player, uint32 itemTemplateID);
    void UpdateRequiredClientDataVersion();
    bool IsClientDataVersionAllowed(AccountTypes security, uint32 clientDataVersion, uint32& expectedClientDataVersion) const;
    void LoadFactionData();
    void ResolveDefendCombatFactionTemplates();
    void ResolveEQReputationFactions();
    void HandleModFactionAuraApplyOnCreature(Creature* creature, Aura* aura);
    void HandleModFactionAuraRemoveFromCreature(Creature* creature, AuraApplication* aurApp);
    void RecalculateTemporaryFactionReactionsForPlayer(Player* player);
    void QueueTemporaryFactionRecalculationForPlayer(ObjectGuid playerGUID);
    void ConsumePendingTemporaryFactionRecalculation(Player* player);
    uint8 GetPlayerBaselineFactionAlignment(Player* player);
    ReputationRank GetEffectiveFactionRankForPlayer(Player* player, uint32 factionID);
    void GetIllusionFactionBandSteps(uint8 playerAlignment, uint8 illusionAlignment, int32& stepsTowardGoodOut, int32& stepsTowardEvilOut);
    void ClearTemporaryFactionStateForPlayer(ObjectGuid playerGUID);
    void ClearTempFactionBonusForPlayer(Player* player);
    void UpdateCreatureDefendFriendlyPlayers(Creature* creature, uint32 diff);
    bool IsPlayerFriendlyWithCreatureByReputation(Creature* creature, Player* player);
    void DoDefendFriendlyPlayersSearch(Creature* attacker, Player* attackedPlayer);
    void RemoveCreatureDefendPlayerWatchState(Creature* creature);
    void UpdateCreatureDefendFactionRestore(Creature* creature);
    void LoadClassMapData();
    const EverQuestClassMap& GetClassMapForWOWClassID(uint8 wowClassID);
    bool IsEQClassABaseEQClass(uint8 eqClassID);
    bool DoesPlayerHaveEQClassOfWOWClass(Player* player, uint8 wowClassID);
    // MW-DEV stage 5b (chunk 5b.2, research 10 section 7.6, D80; EverQuest_ClassHandler.cpp): THE character's EverQuest classes.  The Norrath classes of
    // the core's class set in slot order (Primary, Secondary, Bonus), each with its slot (MW_CLASS_SLOT_*), so a caller can ask the level it plays at.
    // forPermission (what the character may wear, use, learn from a scroll, the level a spell or a discipline is had at, tracking, the auction filter,
    // "has the EQ class of a WoW class"): for a WoW Primary only, that class's class map base EQ class is added when it is not in the list already
    // (Slot = MAX_MW_CLASS_SLOTS): the pre-rewrite rule kept until stage 8 (D17, TODO T64c), so a character with no Norrath class still may use its
    // base class's things.  Without it (what GRANTS: autolearn): only the classes the character holds.  For a Norrath Primary the class byte is a
    // stand-in and its class map base is never consulted.  A character whose class set is not loaded (being created, the first lines of a login):
    // the class byte's class map base and the settings' secondary class, as every site read them before.  Reads the player's own class set on the
    // thread that runs the player (no lock); never call it for ANOTHER player (the visible gear site keeps its cached copy)
    struct EverQuestPlayerEQClass
    {
        uint8 EQClassID = 0;
        uint8 Slot = 0;
    };
    std::vector<EverQuestPlayerEQClass> GetEQClassesForPlayer(Player* player, bool forPermission);
    // The EQ class shown as the character's EverQuest Primary in texts (the class page's header, .class info, the login text, $C in emotes, GM
    // .mwclass info): the Primary itself when it is a Norrath class, else the class map base of the WoW Primary (the class byte before the set loads)
    uint8 GetDisplayPrimaryEQClassForPlayer(Player* player);
    // MW-DEV stage 5b (chunk 5b.2, coordinator point 4, D76): a character whose Primary is not a WoW class and whose roles and alignment are not all
    // set has no pre-rewrite secondary list: its classes are set by a game master (GM .mwclass) and the player's own Secondary switch is refused
    bool IsSecondaryClassSetByGameMasterOnlyForPlayer(Player* player);
    // The WoW class whose pre-rewrite eligible secondary list applies to this character: its WoW Primary's (the class byte before the set loads);
    // 0 for a Primary of another world, which has none (D76)
    uint8 GetSecondaryListWOWClassIDForPlayer(Player* player);

    const char* GetTetherColumnPrefix(uint8 tetherType);
    const char* GetTetherDisplayName(uint8 tetherType);
    uint8 GetTetherTypeForSpell(SpellInfo const* spellInfo);
    void StorePositionAsTether(Player* player, uint8 tetherType, uint32 tetherAuraSpellID);
    void SendPlayerToTether(Player* player, uint8 tetherType);
    void ApplyHearthstoneTether(Player* player);
    std::string GetTetherAreaName(Player* player, uint32 areaID);
    void SendTetherAreaNameToPlayer(Player* player, uint8 tetherType, uint32 areaID, uint32 tetherAuraSpellID);
    void SendTetherLocationsToPlayer(Player* player, bool showChatMessage);
    void SendBindAreaNameToPlayer(Player* player, bool hasBind, uint32 areaID);
    void SendGateSpellIDsToPlayer(Player* player);
    void QueuePendingGateReturn(Player* player, uint8 tetherType, uint32 mapID, uint32 instanceID, float x, float y, float z, float orientation);
    void ClearPendingGateReturnForPlayer(ObjectGuid playerGUID);
    void ProcessPendingGateReturns();
    void ExecuteGateReturn(const EverQuestPendingGateReturn& pendingGateReturn);
    bool IsGateReturnInstanceStillAvailableForPlayer(Player* player, uint32 mapID, uint32 instanceID);
    void SendPlayerToGateReturnFallback(Player* player, uint8 tetherType, uint32 mapID, float x, float y, float z, float orientation);
    bool TryGetEQBindHomePosition(Player* player, uint32& mapIDOut, float& xOut, float& yOut, float& zOut);
    void SendPlayerToEQBindHome(Player* player);
    void SetNewBindHome(Player* player);
    void SetNewBindHome(Player* player, uint32 playerGUIDCounter, int mapID, int zoneID, float playerX, float playerY, float playerZ);
    void DeletePlayerBindHome(ObjectGuid guid);
    uint64 GetMapInstanceKey(Map* map);
    void AddCreatureAsLoaded(Creature* creature);
    void RemoveCreatureAsLoaded(Creature* creature);
    vector<Creature*> GetLoadedCreaturesWithEntryID(Map* map, uint32 entryID);
    Creature* GetNearestLoadedCreatureWithEntryID(Map* map, uint32 entryID, WorldObject* referenceObject);
    void RollLootItemsForCreature(Creature* creature);
    void RollLootGroupIntoCounts(const EverQuestCreatureLootGroup& lootGroup, unordered_map<uint32, uint32>& counts);
    void RollLootTableIntoCounts(const vector<EverQuestCreatureLootGroup>& lootGroups, unordered_map<uint32, uint32>& counts);
    uint32 GetLootWindowSlotCountForItem(uint32 itemTemplateID, uint32 count);
    void AddBonusLootCountsWithinLootWindow(const unordered_map<uint32, uint32>& bonusCounts, unordered_map<uint32, uint32>& counts, uint32& usedLootWindowSlots);
    void SpawnCreature(uint32 entryID, Map* map, float x, float y, float z, float orientation, bool enforceUniqueSpawn);
    void ExecutePendingReactionSpawn(const EverQuestPendingReactionSpawn& pendingSpawn);
    void ProcessPendingReactionSpawnCreations();
    void TrackReactionSpawnedCreature(Creature* creature);
    void RefreshReactionSpawnedCreatureCount();
    void RetireReactionSpawnedCreature(Map* map, ObjectGuid::LowType spawnID);
    void ProcessPendingReactionSpawnGridRemovals();
    void UpdateReactionSpawnedCreatures(Map* map);
    void ClearReactionSpawnedCreaturesForMap(Map* map);
    void TrackEventSpawnLifetime(Creature* creature);
    void RefreshEventSpawnLifetimeCount();
    void UpdateEventSpawnLifetimes(Map* map);
    void ClearEventSpawnLifetimesForMap(Map* map);
    void ClearPerMapRuntimeStateForMap(Map* map);
    void DespawnCreature(uint32 entryID, Map* map);
    void MakeCreatureAttackPlayer(uint32 entryID, Map* map, Player* player);
    void MakeCreaturesAssaultCreature(uint32 entryID, Map* map, Creature* victim);
    void EngageScriptedAssault(Creature* attacker, Creature* victim);
    bool IsSpellAnEQSpell(uint32 spellID);
    bool IsSpellDamageFixed(uint32 spellID);
    float GetSpellIntensifyingRampStartMultiplier(uint32 spellID, uint8 effectIndex);
    void ClampHealToSpellMaximumHealthIncrease(Unit* caster, uint32& heal, SpellInfo const* spellInfo);
    bool ShouldSpellPreserveSwingTimers(uint32 spellID);
    void StashSwingTimersBeforeSpellCast(Player* player, Spell* spell);
    void RestoreSwingTimersAfterSpellCast(Unit* caster, Spell* spell);
    float GetFullSwingTimeInMS(Unit* unit, uint8 attackType);
    float GetSwingTimerRemainingPercent(Unit* unit, uint8 attackType);
    bool IsSpellAnEQBardSong(uint32 spellID);
    bool RollBashKickStunLands(Unit* attacker, Unit* defender);
    bool ShouldSuppressBashKickStunOnDefender(uint32 spellID, Unit* defender);
    bool ShouldStripBashKickStunBeforeItLands(uint32 spellID, Unit* defender);
    uint32 CalculateSpellFocusBoostValue(Unit* caster, uint32 spellID);
    void ProcessForage(Player* player);
    bool IsSummonPlayerSpellBlockedByTarget(uint32 spellID, Unit* target, Unit* caster);
    bool IsSummonPlayerSpell(SpellInfo const* spellInfo);
    bool IsSummonPlayerSpellBlockedByRequiredKey(SpellInfo const* spellInfo, Unit* target, Unit* caster, std::string& outDeniedMessage);
    void ProcessSummonPlayerToCaster(Player* caster, Unit* target);
    Player* ResolveSummonPlayerTarget(Player* caster, Unit* target);
    void SendSummonRequestToPlayer(Player* targetPlayer, ObjectGuid summonerGUID, uint32 summonerZoneID, uint32 mapID, float x, float y, float z);
    void QueueCrossZoneSummonRequest(Player* caster, Player* targetPlayer);
    void ConsumePendingSummonRequest(Player* player);
    void ClearPendingSummonRequestForPlayer(ObjectGuid playerGUID);

    float GetTrackingRangeForEQClassAtLevel(uint8 eqClassID, uint8 level);
    float GetTrackingMaxDistanceForPlayer(Player* player);
    void HandleTrackingRangeChangeForPlayer(Player* player);
    void SendTrackingAddonMessageToPlayer(Player* player, const std::string& payload);
    void SendTrackingListToPlayer(Player* player);
    void StartTrackingForPlayer(Player* player, uint64 rawCreatureGUID);
    void StopTrackingForPlayer(Player* player, bool sendMessage);
    void UpdatePlayerTracking(Player* player, uint32 diffInMS);

    uint8 GetCurrentSecondEQClassForPlayer(Player* player);
    uint8 GetNextSecondEQClassForPlayer(Player* player);
    void BeginSecondaryClassChangeForPlayer(Player* player, uint8 eqClassID);
    void AbandonSecondaryClassChangeForPlayer(Player* player, bool interruptCast);
    void SendClassInfoAddonMessageToPlayer(Player* player);
    // feed50 / O-315 (T957): a seated EverQuest Secondary or Bonus can still use experience while the Primary is at its maximum (below its level top, or at
    // it and below its AA top), so a quest pays experience, not money (the core's OnPlayerCanUseExperienceAtMax).  A query only
    bool CanUseExperienceAtMaxForPlayer(Player const* player);
    // POOL-KEEP: `.class poolspend`; the experience spent (0 on a refusal); messageOut is the line for the player either way
    uint32 SpendBonusPoolOnPrimaryForPlayer(Player* player, std::string& messageOut);
    // POOL-KEEP (the Integrator's readout): `.class pool`, the balance and where it can go, with nothing spent
    std::string GetBonusPoolReadoutForPlayer(Player* player);
    // The Integrator's ruling (a) (EQ Bonus AA, 2026-12-15): the Primary's real level at its top (the server's max and its class's), not the LevelCap
    // park's reported cap, the world clamp or a trial account held below it.  The capped-bar branch of OnPlayerGiveXP reports primaryTakes from it
    bool IsPrimaryAtRealTopForPlayer(Player* player);
    uint32 GetIllusionFaceIDForPlayer(Player* player);
    uint32 GetCachedIllusionFaceIDForPlayer(Player* player);
    void SetIllusionFaceIDForPlayer(Player* player, uint32 faceID);
    void SaveIllusionFaceIDForPlayer(Player* player);
    bool GetShowBardPulseForPlayer(Player* player);
    void SetShowBardPulseForPlayer(Player* player, bool showBardPulse);
    void SaveShowBardPulseForPlayer(Player* player);
    bool GetHideWoWGearForPlayer(Player* player);
    void SetHideWoWGearForPlayer(Player* player, bool hideWoWGear);
    void SaveHideWoWGearForPlayer(Player* player);
    bool GetDungeonModeInstancedForPlayer(Player* player);
    void SetDungeonModeInstancedForPlayer(Player* player, bool dungeonModeInstanced);
    void SaveDungeonModeInstancedForPlayer(Player* player);
    bool GetHailWindowOnRightClickForPlayer(Player* player);
    void SetHailWindowOnRightClickForPlayer(Player* player, bool hailWindowOnRightClick);
    void SaveHailWindowOnRightClickForPlayer(Player* player);
    bool TryGetHailWindowOnRightClickForPlayer(Player* player, bool& hailWindowOnRightClick);
    bool GetMoveWhileCastingForPlayer(Player* player);
    void SetMoveWhileCastingForPlayer(Player* player, bool moveWhileCasting);
    void SaveMoveWhileCastingForPlayer(Player* player);
    void RefreshMoveWhileCastingStateForPlayer(Player* player);
    bool IsMoveWhileCastingEnabledForPlayer(Player* player);
    bool GetMountInertiaForPlayer(Player* player);
    void SetMountInertiaForPlayer(Player* player, bool mountInertia);
    void SaveMountInertiaForPlayer(Player* player);
    void RefreshMountInertiaStateForPlayer(Player* player);
    bool IsMountInertiaEnabledForPlayer(Player* player);
    bool GetShowDispelMessageForPlayer(Player* player);
    void SetShowDispelMessageForPlayer(Player* player, bool showDispelMessage);
    void SaveShowDispelMessageForPlayer(Player* player);
    uint32 GetDispelMessageColorForPlayer(Player* player);
    void SetDispelMessageColorForPlayer(Player* player, uint32 dispelMessageColor);
    void SaveDispelMessageColorForPlayer(Player* player);
    bool TryGetDispelMessageSettingsForPlayer(Player* player, bool& showDispelMessage, uint32& dispelMessageColor);
    bool GetShowMezBreakMessageForPlayer(Player* player);
    void SetShowMezBreakMessageForPlayer(Player* player, bool showMezBreakMessage);
    void SaveShowMezBreakMessageForPlayer(Player* player);
    bool TryGetShowMezBreakMessageForPlayer(Player* player, bool& showMezBreakMessage);
    bool IsSpellAnEQMesmerize(SpellInfo const* spellInfo);
    bool HasEQMesmerizeAura(Unit* unit);
    void RecordMesmerizeBreakerOnDamage(Unit* attacker, Unit* victim, DamageEffectType damageType);
    void RecordMesmerizeDispeller(Unit* victim, Aura const* mesmerizeAura, Unit* dispeller, uint32 dispellerSpellID);
    void SnapshotMesmerizeDrainTicksOnUnitUpdate(Unit* unit);
    void ResolvePendingMesmerizeRemovalsOnAuraApply(Unit* unit, Aura* aura);
    void NotifyCasterOfBrokenMesmerize(Unit* target, AuraApplication* auraApplication, AuraRemoveMode removeMode);
    uint8 GetDruidFormOptionForPlayer(Player* player, uint8 formType);
    void SetDruidFormOptionForPlayer(Player* player, uint8 formType, uint8 optionID);
    void SaveDruidFormOptionsForPlayer(Player* player);
    bool TryGetDruidFormOptionForPlayer(Player* player, uint8 formType, uint8& optionID);
    bool TryGetDruidFormDisplayForPlayer(Player* player, uint8 formType, uint32& displayID, float& displayScale);
    static uint8 GetDruidFormTypeForShapeshiftForm(uint8 shapeshiftForm);
    static uint8 GetDruidFormFactionDefaultOption(Player const* player, uint8 formType);
    static uint8 GetMaxDruidFormOption(uint8 formType);
    void ApplyDruidFormDisplayForPlayerOnDisplayChange(Unit* unit, uint32 displayID);
    void RecordPreShapeshiftDisplayIDForUnit(Unit* unit, uint8 shapeshiftForm);
    void RefreshDruidFormDisplayForPlayer(Player* player, uint8 formType);
    void NotifyPlayerOfDispelledAura(Player* player, AuraApplication* auraApplication);
    bool IsAuraASpentAbsorb(Aura* aura);
    void SendPlayerOptionsToPlayer(Player* player);
    bool IsCreatureGossipOnlyFromHailText(uint32 creatureTemplateID);
    void ResendNpcFlagsOfNearbyCreaturesToPlayer(Player* player);
    void SendDungeonModeStateToPlayer(Player* player, bool showChatMessage);
    void ResendVisibleGearOfNearbyPlayersToPlayer(Player* player);
    uint32 GetIssuedIllusionItemIDForPlayer(Player* player);
    void SetIssuedIllusionItemIDForPlayer(Player* player, uint32 itemID);
    void SaveIssuedIllusionItemIDForPlayer(Player* player);
    void RecordDeathKillerKindForPlayer(Player* player, Unit* killer);
    void ClearDeathKillerKindForPlayer(ObjectGuid playerGUID);
    bool WasLastDeathPlayerVersusPlayerForPlayer(Player* player);
    void LowerPlayerLevelWithFullRefreshForPlayer(Player* player, uint8 newLevel);
    void ApplyExpLossForSpiritReleaseForPlayer(Player* player);
    void RestoreDeathExpLossOnResurrectForPlayer(Player* player);
    void ClearDeathExpLossForPlayer(Player* player);
    void SaveDeathExpLossForPlayer(Player* player);
    // The pre-rewrite death-held talent level, read only: carried onto the Primary's class record once (stage 3b-1, TODO T29)
    uint8 LoadDeathTalentLevelForPlayerGUIDAndEQClass(uint32 playerGUIDCounter, uint8 eqClassID);
    void CarryLegacyDeathTalentLevelForPlayer(Player* player);
    void LoadDeathPetTalentLevelsForPlayerGUID(uint32 playerGUIDCounter);
    uint8 GetDeathPetTalentLevelForPetNumber(uint32 petNumber);
    void RecordDeathTalentLevelsForPlayer(Player* player, uint8 newLevel);
    void RecordDeathPetTalentLevelForPlayer(Player* player, uint32 petNumber, uint8 petLevel, uint8 newOwnerLevel);
    void ClearRegainedDeathTalentLevelForPlayer(Player* player);
    void ClearDeathPetTalentLevelForPetNumber(uint32 petNumber);
    bool IsPlayerReportingLevelCap(Player const* player);
    static uint8 GetGroupExperienceLevelForPlayer(Player const* player);
    void HandleLevelCapOnBeforeExperienceGain(Player const* player, uint8& levelForExpGain);
    bool HandleLevelCapOnCanGiveLevel(Player* player, uint8 newLevel);
    void ProcessLevelCapStateForPlayer(Player* player);

    // Mentorship (TODO: Make a separate module for this)
    static float GetLevelProgressFromLevelAndExperience(uint8 level, uint32 experience);
    static uint32 GetExperienceSpanForLevelOrNearestBelow(uint8 level);
    uint8 GetLevelCapForExperienceAwards();
    bool IsPlayerExperienceBarCapped(Player* player);
    void AddCappedAnchorExperienceForPlayer(Player* player, uint32 grantedExperience);
    bool IsMentorshipEnabled();
    uint8 GetMentorshipRoleForPlayerGUID(ObjectGuid playerGUID);
    bool IsPlayerMentorshipLevelAdjusted(Player* player);
    bool TryGetMentorshipRealLevelForPlayer(Player const* player, uint8& outRealLevel);
    bool TryGetMentorshipOwnLevelForPlayer(Player const* player, uint8& outOwnLevel, uint32& outOwnExperience); // T799: the core's OnPlayerGetOwnLevel
    void NoteControllerMentorshipRoleChange(uint8 oldRole, uint8 newRole); // T799: keeps MentorshipControllerRoleCount
    void AdjustTalentPointsForHeldLevel(Player const* player, uint32& talentPointsForLevel);
    void AdjustPetTalentPointsForHeldLevel(Pet* pet, uint8 level, uint8& talentPointsForLevel);
    bool IsQuestBlockedByMentorshipForPlayer(Player* player, Quest const* quest);
    bool IsTrainerInteractionBlockedByMentorshipForPlayer(Player* player);
    bool HandleMentorshipTrainerPacketReceive(WorldSession* session, WorldPacket const& packet);
    bool IsStableInteractionBlockedByMentorshipForPlayer(Player* player);
    bool HandleMentorshipStablePacketReceive(WorldSession* session, WorldPacket const& packet);
    bool HandleMentorshipStablePacketSend(WorldSession* session, WorldPacket const& packet);
    void SendMentorshipStableBlockedMessageToPlayer(Player* player);
    void RefuseMentorshipBlockedQuestForPlayer(Player* player, Quest const* quest);
    uint32 FindQuestStarterItemEntryForPlayer(Player* player, uint32 questID);
    void ReturnRefusedQuestStarterItemToPlayer(Player* player, uint32 itemEntry);
    bool IsPlayerExcludedFromGroupExperienceShare(Player* player);
    bool RequestMentorshipForPlayer(Player* requester, Player* target, uint8 requestedRole);
    void AcceptMentorshipRequestForPlayer(Player* player);
    void DeclineMentorshipRequestForPlayer(Player* player);
    void ClearMentorshipRequestsInvolvingPlayerGUID(ObjectGuid playerGUID);
    void EndMentorshipForPlayer(Player* player, const string& reason, bool tellPartner);
    void UpdateMentorshipForPlayer(Player* player, uint32 diffInMS);
    void RestoreMentorshipStateOnLoginForPlayer(Player* player);
    bool HasPendingMentorshipLevelRestoreForPlayer(Player* player);
    uint8 GetEarnedLevelForPlayer(Player* player);
    // The level an EQ class of the character is measured at for what it has (autolearn, class scrolls, discipline use levels; stage 3b-1): the
    // Secondary at min(its own level, the earned level), the Bonus and the class map's base class at the earned level, any other class it has a
    // record or a pre-rewrite profile of at min(that level, the earned level), and one it never had at the start level
    uint8 GetEarnedLevelForPlayerEQClass(Player* player, uint8 eqClassID);
    // A class scroll (an EQ item limited to EQ classes that teaches a spell): met when one of the character's EQ classes it is for has reached
    // its required level (GetEarnedLevelForPlayerEQClass); levelOut and eqClassOut name the best of them
    bool IsClassScrollRequiredLevelMetForPlayer(Player* player, ItemTemplate const* itemTemplate, uint8& levelOut, uint8& eqClassOut);
    void RebuildLevelDerivedStateAfterMentorshipForPlayer(Player* player);
    void ReportMentorshipStatusToPlayer(Player* player);
    void SendMentorshipStateToPlayer(Player* player);
    void SendMentorshipRequestPromptToPlayer(Player* player, const EverQuestMentorshipRequest& request);
    void ApplyMentorshipLevelForPlayer(Player* player, uint8 newLevel);
    void GetHunterPetToRestoreAfterMentorshipForPlayer(Player* player, uint32& outPetNumber, uint8& outPetLevel);
    void RestorePetLevelAfterMentorshipForPlayer(Player* player, uint32 petNumber, uint8 petRealLevel);
    void ApplyMentorshipAuraForPlayer(Player* player, uint8 role);
    void RemoveMentorshipAurasFromPlayer(Player* player);
    void AwardBankedMentorshipProgressToPlayer(Player* player, float bankedProgress);
    bool SetMentorshipStateInControllerDataForPlayer(Player* player, uint8 role, uint8 realLevel, uint32 realExperience, float bankedProgress, uint32 petNumber, uint8 petRealLevel);
    void SaveMentorshipStateForPlayer(Player* player, uint8 role, uint8 realLevel, uint32 realExperience, float bankedProgress, uint32 petNumber, uint8 petRealLevel, CharacterDatabaseTransaction transaction = nullptr);
    void SaveCharacterAfterMentorshipForPlayer(Player* player);

    void SetInitialEQClassesForPlayer(Player* player);
    // MergedWorlds class system (stage 3a-2, DESIGN.md B.0): the core's class record is the truth for the secondary EQ class, and
    // mod_everquest_character_settings.currentSecondaryClass a mirror this module writes from it.  SyncClassRecordSecondaryForPlayer pushes the
    // settings' class onto the record only for a character that had no mw_character row (the stage 2 bootstrap at login) and for the first
    // login's initial classes; SyncControllerFromClassRecordForPlayer puts the record's class in the controller cache and the mirror
    void SyncClassRecordSecondaryForPlayer(Player* player);
    void SyncControllerFromClassRecordForPlayer(Player* player, bool atLogin);
    // MW-DEV stage 8 chunk 8.2: the class set's Norrath Primary, Secondary and Bonus into the controller cache for the visible gear stand-ins (on the
    // player's own thread; written under RuntimeStateMutex).  Called by both functions above
    void CacheClassSetEQClassesForPlayer(Player* player);
    void WriteSecondaryClassMirrorForPlayer(Player* player);
    // The Norrath world handler's switch work (EverQuest_ClassHandler.cpp calls these; the core's class switch engine calls the handler).
    // CanSwitchNorrathClassForPlayer is in EverQuest_ClassHandler.cpp (stage 4, step 0a: the slot and the whole request)
    bool CanSwitchNorrathClassForPlayer(Player* player, uint8 slot, MWClassId from, MWClassId to, MWClassSwitchRequest const& request, std::string& reasonOut);
    // Whether an EQ class may be this character's Secondary under a Primary of that WoW class (EverQuest_ClassHandler.cpp; MW-DEV stage 2b, D42).  For a
    // character whose two roles and alignment are set (Player::HasClassMatrixAttributes) the core's class matrix alone decides (Player::IsClassOpen) and the
    // class map's eligible list is not asked; for every other character the class map's eligible list, as before.  None and an id past the EQ classes: false
    // MW-DEV stage 5b (chunk 5b.2): primaryWOWClassID 0 (a Primary of another world, GetSecondaryListWOWClassIDForPlayer) has no list: false unless the
    // matrix is in force; with the matrix, a Norrath Primary's own class is never eligible (a class sits in one slot only, D61)
    bool IsEQClassEligibleSecondaryForPlayer(Player* player, uint8 primaryWOWClassID, uint8 eqClassID);
    // MW-DEV stage 2c: the same for a class switch, judged by the roles and alignment the switch is judged by (the new ones for a switch that lands a change
    // of them; else exactly the above).  The Norrath handler's CanSwitch asks it
    bool IsEQClassEligibleSecondaryForSwitch(Player* player, MWClassSwitchRequest const& request, uint8 primaryWOWClassID, uint8 eqClassID);
    // The EQ class this character gets its WoW class's base EQ class abilities as (stage 4, step 0e, D17; EverQuest_ClassHandler.cpp): the class set's
    // Bonus when that is a Norrath class, else none (no Secondary, or the Secondary is that class itself).  For a character whose class set is not
    // loaded (being created) the class map's base EQ class of its WoW class, as before.  MW-DEV stage 5b (chunk 5b.2): no site asks it any more; the
    // grants and the permissions ask the class list (GetEQClassesForPlayer)
    uint8 GetBonusEQClassForPlayer(Player* player);
    bool PrepareLegacyClassImportForPlayer(Player* player, MWClassId primary, MWClassId cls, MWClassImport& importOut, std::string& refusalOut);
    // The refusal when a pre-rewrite profile (eqClassID, EQ_EQCLASS_NONE for having no Secondary) was made under another WoW class than the
    // current Primary (stage 4, step 0i, TODO T40; EverQuest_ClassHandler.cpp)
    std::string GetLegacyProfileOtherPrimaryRefusal(uint8 eqClassID, uint8 profileWOWClassID);
    void HandleNorrathClassDeactivatedForPlayer(Player* player, uint8 slot, MWClassId cls);
    void HandleNorrathClassActivatedForPlayer(Player* player, uint8 slot, MWClassId cls, bool firstTime);
    void HandleNorrathClassSwitchEndedForPlayer(Player* player, uint8 outcome);
    // A character that became a Death Knight by a class switch gets the first-login Death Knight extras (stage 4 chunk 4.4; EverQuest_ClassHandler.cpp)
    void GrantDeathKnightStartAfterClassSwitchForPlayer(Player* player);
    void HandleNorrathClassLevelChangedForPlayer(Player* player, uint8 slot, MWClassId cls, uint8 oldRealLevel);
    void SetInitialCreatePositionForPlayer(Player* player);
    // Research 18 chunk 18.5 (EverQuest_PlayerCreate.cpp): a creation with the core create block.  ValidateCreateBlockForEQ: the hook
    // CanCreateCharacterWithSections (world thread, startup data only).  AppendCreateBlockRows: the hook OnPlayerCreateSave, the module's rows in the
    // creation's transaction.  IsClassSetMadeAtCreate: MW_CHARACTER_FLAG_SET_AT_CREATE in memory.  GetEQStartGateClassForPlayer: the WoW class the
    // module's start data goes by (a set made at creation: its seated Azeroth class, never an EverQuest Primary's stand-in byte; else the class byte).
    // GetMWAlignmentForEQAlignment: EQ_FACTION_ALIGNMENT_* to MWClassAlignment (None reads as Neutral, as the glue reads it).
    // MW-DEV 18.27a: ValidateCreateBlockForEQ takes the block and the EQ bytes, so the character service's Full reset (the hook CanMWCharacterService)
    // checks by the same rule (subject names the character in its log line).  AppendFullResetRows: the hook OnMWCharacterService for a Full reset, the
    // module's read-free rows in the service's transaction (the look, the identity, the start class, the EQ bind unless bound, the other
    // races' guise auras) and the controller cache entry dropped
    bool ValidateCreateBlockForEQ(MWCreateBlock const& block, std::vector<uint8> const& modData, std::string const& subject, std::string& reason);
    void AppendCreateBlockRows(Player* player, CharacterDatabaseTransaction trans);
    void AppendFullResetRows(ObjectGuid guid, CharacterCreateInfo const& info, CharacterDatabaseTransaction trans);
    // MW-DEV 18.27a2 (BUILD-PLAN-27a2): EverQuest's section of the character service's state answer (op 0), id EQ_STATE_SECTION_ID
    void AppendCharacterServiceState(ObjectGuid guid, std::vector<MWStateSection>& sections);
    bool IsClassSetMadeAtCreate(Player* player) const;
    uint8 GetEQStartGateClassForPlayer(Player* player) const;
    // Review L5: the gate of the first-login EQ bind and extra item, the Vah Shir check and the start achievement (any other character than a set made at
    // creation: HasCreatePlayerData by the class byte, as before)
    bool HasStartDataForPlayer(Player* player, uint8 raceID);
    uint8 GetMWAlignmentForEQAlignment(uint8 eqAlignment) const;
    void MarkFirstLoginStartItemsGivenForPlayer(Player* player, uint8 eqClassID);
    bool WereFirstLoginStartItemsGivenForPlayer(Player* player, uint8 eqClassID) const;
    void ClearFirstLoginStartItemsForPlayer(Player* player);
    EverQuestPlayerControllerData GetPlayerControllerData(Player* player);
    EverQuestPlayerControllerData* GetOrLoadActivePlayerClassControllerData(Player* player);
    std::map<std::string, EverQuestPlayerClassInfoItem> GetPlayerClassInfoByClassNameForPlayer(Player* player);
    std::map<uint8, uint8> GetClassLevelsByClassForPlayer(Player* player);

    std::unordered_set<uint32> GetAuraSpellIDsKeptOnSecondaryClassSwitch();
    // MergedWorlds class ownership (EverQuest_ClassHandler.cpp): registers the Norrath class handler and the character-wide skills and spells with the core.
    // At startup only, after the module's tables load
    void RegisterClassOwnershipData();
    // MW-DEV 66f: world 5's transmog handler (EverQuest_Transmog.cpp), at startup only
    void RegisterNorrathAppearanceHandler();
    void UpdateShownIdentityWorldForIllusion(Player* player, bool showsEverQuestBody);

    // The pending equipment storage commit (a transaction queued by the Adventurer restore, which chunk 8.7 rebuilds; CanSwitch waits for it).  The
    // Secondary Class Equipment window that also used it was removed in MW-DEV stage 8 chunk 8.2 with its five .class commands and its storage
    // functions: each class's equipment is the core's now (Player::CanClassWearItem; research 12)
    bool IsEquipmentStorageCommitPendingForPlayer(Player* player);
    void SetEquipmentStorageCommitPendingForPlayerGUID(ObjectGuid playerGUID, bool pending);
    void QueuePendingEquipmentStorageTransaction(Player* player, uint8 eqClassID, CharacterDatabaseTransaction& transaction);
    void ProcessPendingEquipmentStorageTransactions();
    void WaitForPendingEquipmentStorageCommitForPlayer(ObjectGuid playerGUID);
    void AppendCharacterRowLockAnchor(CharacterDatabaseTransaction& transaction, uint32 playerGUIDCounter);
    Item* LoadDetachedItemForPlayer(uint32 itemGUIDCounter, Player* player);
    void RefreshPlayerAfterSecondaryClassChange(Player* player);
    bool PerformPlayerDelete(ObjectGuid guid);
    void AppendPlayerDeleteStatements(CharacterDatabaseTransaction transaction, uint32 playerGUID);
};

std::string GetEQClassStringFromID(uint8 classID);
std::string GetEQClassCommandNameFromID(uint8 classID);
std::set<uint32> GetSetFromConfigString(string configStringName);
// Helpers that more than one of the module's source files use (they were file-private while all of it was in EverQuest.cpp)
void ReplaceAllInString(string& subject, const string& token, const string& replacement);
string GetRaceNameForPlayerRaceID(uint8 raceID);
uint32 GetStretchedLevelForEQLevel(uint32 eqLevel);

// For other modules (mod-rowow calls it behind its __has_include("EverQuest.h") guard): whether mod-everquest holds this unit flag on the unit, so another
// module's clear must leave it.  True when flag includes UNIT_FLAG_PACIFIED or UNIT_FLAG_SILENCED and the unit is a living player with the Crouch aura
// applied.  mod-rowow's reciprocal is ROWOWHoldsUnitFlag, which SyncCrouchFlags asks before clearing either flag
bool EverQuestHoldsUnitFlag(Unit const* unit, uint32 flag);
#define EVERQUEST_HAS_HOLDS_UNIT_FLAG 1

#define EverQuest EverQuestMod::instance()

#endif //EVERQUEST
