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

// MergedWorlds EverQuest Alternate Advancement (AA), research 34 Revision 3 (MWDevNotes research 34; 34-A3, Lane CoH; scratch\lane\34A3-PLAN.md).
// The catalog (six world tables 34-A2 writes; section 9.2), its validator (6a.6) and checksums, and the per class record state of each player
// (two characters tables, section 9.1).  AA runs only when EverQuest.AA.Enable was 1 at startup, the catalog loaded and passed rules 1-5, and
// both characters tables exist (P-D1, 13.M4, 13.L1); that is latched at startup (13.L8)

#ifndef EVERQUEST_ALTADVANCEMENT_H
#define EVERQUEST_ALTADVANCEMENT_H

#include "Common.h"
#include "DataMap.h"
#include "DatabaseEnvFwd.h"
#include "EverQuest_Focus.h"
#include "Optional.h"

#include <list>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class Aura;
class Creature;
class Player;
class Item;
class Spell;
class SpellInfo;
enum WeaponAttackType : uint8;
enum SpellCastResult : uint8;
class Unit;
class WorldObject;
class WorldPacket;
struct MWProgressionSummary;

#define EQ_AA_LOG_CATEGORY                  "module.everquest.aa"       // SHARED's reserved name; falls back to "module" (P-D14)
#define EQ_PLAYER_CUSTOMDATA_AA             "EQAltAdvancement"
#define EQ_AA_HIGHEST_EQCLASS               15                          // EverQuest classes 1-15 (EQ_EQCLASS_HIGHEST_ID)
#define EQ_AA_BONUS_ACCOUNT_OFFSET          100                         // T1532: class_key 101-115: the class's account as the Bonus (100 + class id)
#define EQ_AA_GM_OWN_ACCOUNT_OFFSET         200                         // T1532: 201-215 in a GM's .eqaa: the class's own account, wherever it is seated
#define EQ_AA_TREES_PER_CLASS               3                           // 0x578 carries spentTree1..3 (spec 10.1)
#define EQ_AA_MAX_COLUMNS                   4                           // Validator rule 2 (TalentFrameBase.lua:3-5)
#define EQ_AA_MAX_TIERS                     15
#define EQ_AA_MAX_SLOTS_PER_TREE            40
#define EQ_AA_CAPSTONE_TIER                 7                           // Validator rule 5
#define EQ_AA_VALIDATOR_RULE_COUNT          5
#define EQ_AA_TREE_SCOPED_RULE              4                           // T727: a rule-4 case rejects only its tree (13.X)
#define EQ_AA_EXPANSION_FOLLOW_MAP          -2                          // EverQuest.AA.MaxExpansionID: follow EverQuest.Map.MaxExpansionID
#define EQ_AA_CLASS_FLAG_FIRST_GRANT_DONE   0x00000001                  // mod_everquest_character_aa.flags bit 1 (D1858)
#define EQ_AA_HAND_MADE_ID_MIN              64001                       // Research 36's hand-made AA band (36-X6, as kind 6): a slot naming one
#define EQ_AA_HAND_MADE_ID_MAX              64999                       // with no ability row waits for 36-X6 (coordinator's ruling, 13.V)
#define EQ_AA_HAND_BUILT_RANGERS_FOCUS      64001                       // 36-X6: the four hand-built abilities (64002 Spellsword needs no code
#define EQ_AA_HAND_BUILT_INTENSIFIED_SKYFALL 64003                      // of its own: the carrier pass puts its two auras on)
#define EQ_AA_HAND_BUILT_SHADOW_EXCHANGE    64004
#define EQ_AA_AREA_TAUNT                    259                         // T1308: a TAKP ability with no effect row, whose button casts two spells
#define EQ_AA_RAMPAGE                       258                         // T1554: three abilities whose button is one spell with an empty effect, which
#define EQ_AA_WARCRY                        260                         // this module fills in as the spell store loads
#define EQ_AA_ESCAPE                        243
#define EQ_AA_WARCRY_RANKS                  3
#define EQ_AA_MASS_GROUP_BUFF_WAITING_EFFECT 2
#define EQ_AA_MASS_GROUP_BUFF               128                         // T1555: the same, for a button that waits for the next group buff
#define EQ_AA_POISON_MASTERY                244                         // T1555: a passive ability with no effect row, its values are here
#define EQ_AA_POISON_MASTERY_DAMAGE_PERCENT 15                          // per rank, what an EverQuest poison on the weapon does
#define EQ_AA_POISON_MASTERY_FASTER_PERCENT 25                          // per rank, off the time to put one on
#define EQ_AA_ACT_OF_VALOR                  193                         // T1555: a button that gives half the health to the selected group member
#define EQ_AA_PET_DISCIPLINE                288                         // T1555: "/pet hold", a passive ability that allows a command
#define EQ_AA_DIRE_CHARM                    145                         // T1555: a button that casts the class's own charm on the selected creature
#define EQ_AA_DIRE_CHARM_CLASSES            3
// T1627 (EverQuest_AltAdvancementButtonRepair.cpp): the abilities whose spell rows get what their texts promise
#define EQ_AA_SPELL_CASTING_REINFORCEMENT   86
#define EQ_AA_SPELL_CASTING_REINFORCEMENT_MASTERY 266
#define EQ_AA_DIVINE_RESURRECTION           129
#define EQ_AA_CELESTIAL_REGENERATION        131
#define EQ_AA_TURN_UNDEAD                   133
#define EQ_AA_CANNIBALIZATION               146
#define EQ_AA_MANA_BURN                     154
#define EQ_AA_IMPROVED_FAMILIAR             155
#define EQ_AA_FRENZIED_BURNOUT              167
#define EQ_AA_ELEMENTAL_FORM_FIRE           168
#define EQ_AA_ELEMENTAL_FORM_WATER          171
#define EQ_AA_ELEMENTAL_FORM_EARTH          174
#define EQ_AA_ELEMENTAL_FORM_AIR            177
#define EQ_AA_ELEMENTAL_FORM_RANKS          3
#define EQ_AA_TURN_SUMMONED                 181
#define EQ_AA_LIFE_BURN                     183
#define EQ_AA_DEAD_MESMERIZATION            184
#define EQ_AA_FEARSTORM                     185
#define EQ_AA_DIVINE_STUN                   188
#define EQ_AA_PURIFY_BODY                   233
#define EQ_AA_RETURN_KICK                   240
#define EQ_AA_FRENZY_OF_SPIRIT              290
#define EQ_AA_PARAGON_OF_SPIRIT             291
#define EQ_AA_GOSSIP_SENDER_RESET           1002                        // C3 (13.M8): the guildmaster's paid reset item (EQ_GOSSIP_SENDER_VENDOR is 1001)
#define EQ_AA_BUDGET_ALL                    0xFFFF                      // D1982: every held rank in effect
#define EQ_AA_STATE_VERSION                 2                           // C5: 0x578 version 2 ends with the 12-byte apply echo (34A3-SHARED-TEXT.md)
#define EQ_AA_CATALOG_VERSION               1                           // C5: 0x579
#define EQ_AA_CATALOG_PAGE_BYTES            8192                        // C5: a 0x579 page's body at most (spec 10.2; one item past it goes alone)
#define EQ_AA_STATE_REQUEST_SPACING_MS      1000                        // C5: one 0x57A what 0 a second, the rest dropped
#define EQ_AA_CATALOG_STREAM_SPACING_MS     5000                        // C5: one catalog stream per 5 s
#define EQ_AA_APPLY_SPACING_MS              800                         // C5: one 0x57B per 0.8 s, else busy (8) (under the client's own 1 s)
#define EQ_AA_APPLY_FLOOD_WINDOW_MS         1000                        // C5 (review M1): at most EQ_AA_APPLY_FLOOD_MAX 0x57B a session in one
#define EQ_AA_APPLY_FLOOD_MAX               4                           // window; the rest are dropped unanswered, before they are read
#define EQ_AA_EXPERIENCE_PUSH_SPACING_MS    5000                        // C5: an aa_xp-only change is pushed at most once every 5 s

// The result of a buy (0x578 lastResult, spec 10.1); C5 echoes it for a 0x57B
enum EverQuestAAApplyResult : uint8
{
    EQ_AA_APPLY_OK              = 0,
    EQ_AA_APPLY_NOT_NEXT_RANK   = 1,    // Also the ability's highest rank already held
    EQ_AA_APPLY_TIER            = 2,
    EQ_AA_APPLY_PREREQUISITE    = 3,
    EQ_AA_APPLY_POINTS          = 5,
    EQ_AA_APPLY_COMBAT          = 6,    // Not alive, in combat, or in a battleground or arena
    EQ_AA_APPLY_STALE           = 7,    // C5 only: a catalogVersion mismatch (P-D12)
    EQ_AA_APPLY_BUSY            = 8,    // C5 only
    EQ_AA_APPLY_NOT_SEATED      = 9,
    EQ_AA_APPLY_DISABLED        = 10    // Disabled, its era not live, its tree rejected, or no slot for the class; also AA off
};

// One rank of a buy, in staged order
struct EverQuestAARankRequest
{
    uint16 AAID = 0;
    uint8 Rank = 0;
};

// Ability kind (mod_everquest_aa.kind and 0x579 part 0; P-D13, SHARED)
enum EverQuestAAKind : uint8
{
    EQ_AA_KIND_NONE             = 0,
    EQ_AA_KIND_AURA             = 1,
    EQ_AA_KIND_FOCUS            = 2,
    EQ_AA_KIND_SCRIPT           = 3,
    EQ_AA_KIND_ACTIVE           = 4,
    EQ_AA_KIND_ACTIVE_SCRIPT    = 5,
    EQ_AA_KIND_ACTIVE_TOGGLE    = 6     // 36-X6: an active whose spell is a toggle aura (cast it again to turn it off)
};

// Effect kind (mod_everquest_aa_effect.kind)
enum EverQuestAAEffectKind : uint8
{
    EQ_AA_EFFECT_KIND_AURA      = 1,
    EQ_AA_EFFECT_KIND_FOCUS     = 2,
    EQ_AA_EFFECT_KIND_SCRIPT    = 3
};

struct EverQuestAAAbility
{
    uint16 ID = 0;
    uint8 Tab = 0;
    uint32 ClassMask = 0;                   // EverQuest class c is bit (1 << c), classes 1-15 (34-A0's CSV; not EQ_EQCLASS_ALL_MASK's numbering)
    uint8 Ranks = 0;
    uint8 MinExpansion = 0;
    uint8 Kind = EQ_AA_KIND_NONE;
    bool Enabled = false;
    std::string Icon;
    uint16 Sort = 0;
    bool Live = false;                      // Enabled and its era is live (P-D4), and not withheld as not yet available (D1629, 34-A5)
    bool NotYetAvailable = false;           // 34-A5 (D1629): a script or active-script ability some effect of which no handler reads yet
    bool HasText = false;
    std::string Name;
    std::string Description;
};

struct EverQuestAARank
{
    uint16 AAID = 0;
    uint8 Rank = 0;
    uint32 SpellID = 0;
    uint32 ReuseSeconds = 0;
    uint8 Target = 0;
    uint16 Script = 0;
};

struct EverQuestAAEffect
{
    uint16 AAID = 0;
    uint8 Rank = 0;
    uint8 Slot = 0;
    uint8 Kind = 0;
    uint32 Carrier = 0;
    uint16 SPA = 0;
    int32 Value = 0;
    int32 Misc = 0;
};

struct EverQuestAATree
{
    uint8 EQClass = 0;
    uint8 Tree = 0;
    std::string Name;
    uint8 TierPoints = 0;
    uint8 Tiers = 0;
    std::string Background;
};

struct EverQuestAATreeSlot
{
    uint8 EQClass = 0;
    uint16 AAID = 0;
    uint8 Tree = 0;
    uint8 Tier = 0;
    uint8 Column = 0;
    uint16 PrereqAAID = 0;
    uint8 PrereqRanks = 0;
};

// 34-A4 (research 34 D1628): one focus block of an AA rank, translated once at startup into the item focus engine's record
struct EverQuestAAFocus
{
    uint16 AAID = 0;
    uint8 Rank = 0;
    uint8 Block = 0;                        // 1-based, in slot order
    uint16 SourceSPA = 0;                   // The focus SPA that starts the block
    bool IgnoresSongGate = false;           // SPA 114 (EQ's aggro bonus, not a GetFocusEffect focus): it reaches bard songs too
    EverQuestItemFocus Focus;
};

// The catalog, built once on the world thread at startup and never written after: read without a lock
struct EverQuestAACatalog
{
    std::map<uint16, EverQuestAAAbility> Abilities;
    std::map<std::pair<uint16, uint8>, EverQuestAARank> Ranks;
    std::map<std::tuple<uint16, uint8, uint8>, EverQuestAAEffect> Effects;
    std::map<std::pair<uint8, uint8>, EverQuestAATree> Trees;                // (eqclass, tree)
    std::map<std::pair<uint8, uint16>, EverQuestAATreeSlot> Slots;           // (eqclass, aa_id)
    std::map<uint16, std::pair<std::string, std::string>> TextRows;          // Every mod_everquest_aa_text row (name, description), for catalogVersion
    bool ClassHasTreeRows[EQ_AA_HIGHEST_EQCLASS + 1] = { };                  // P-D3: a class has AA when it has tree rows
    std::vector<EverQuestAATreeSlot> SlotsByClass[EQ_AA_HIGHEST_EQCLASS + 1]; // Each class's slots in (tree, tier, column) order
    uint32 CatalogVersion = 0;                                               // 13.M1: every row of the six tables in key order and the era
    uint32 TreeVersionByClass[EQ_AA_HIGHEST_EQCLASS + 1] = { };              // 13.M1: the layout columns only, per class
    int32 EffectiveMaxExpansionID = -1;                                      // -1: every era is live
    uint32 RuleFailureCounts[EQ_AA_VALIDATOR_RULE_COUNT + 1] = { };          // Index 1-5
    std::vector<std::string> RuleFailures;                                   // "rule N: ..." (validator 6a.6)
    std::vector<std::string> Findings;                                       // P-D4: never change what can be bought
    std::vector<std::string> SpellFindings;                                  // The same, needing the spell store (worked out at OnStartup)
    uint32 WaitingHandMadeSlotCount = 0;                                     // Slots in the hand-made band with no ability row (13.V)
    std::set<std::pair<uint8, uint8>> RejectedTrees;                         // T727 (13.X): (eqclass, tree) with a rule-4 case: not live
    std::set<uint32> CarrierSpellIDs;                                        // C4 (D1627): the carrier spells of live abilities in the spell store (OnStartup)
    std::map<uint32, uint32> ActiveSpellReuseSeconds;                        // C4 (D1631): a live active rank's spell -> its reuse_s (the highest when shared)
    std::set<uint32> SkippedActiveSpellIDs;                                  // C4 review L3: active rank spells with a learn-spell effect, never granted (OnStartup)
    // 34-A4: mod_everquest_aa_spell_group (optional: absent leaves a required group a finding and an excluded one excluding nothing), and the
    // focus blocks of every live focus ability's ranks; a block that cannot be translated is not here (a finding)
    bool SpellGroupTablePresent = false;
    std::map<uint32, std::vector<uint32>> SpellGroupMembers;                 // spell_group -> EQ spell ids
    std::map<std::pair<uint16, uint8>, std::vector<EverQuestAAFocus>> FocusesByAAIDAndRank;
    uint32 FocusBlockCount = 0;
    uint32 FocusBlockSkipCount = 0;
    // D28: mod_everquest_aa_spell_cast_time (optional): per player buff the cast cap shortened, its converted cast time before the cap
    bool SpellCastTimeTablePresent = false;
    std::unordered_map<uint32, uint32> UncappedCastTimeBySpellID;
    // 34-A5 (D1629): script and active-script abilities with every effect read by a handler, and those not yet available (with
    // EverQuest.AA.SellUnhandledScripts 0 the latter are withheld: not live, their held ranks kept and doing nothing)
    uint32 ScriptHandledCount = 0;
    uint32 ScriptUnhandledCount = 0;
    uint32 ScriptWithheldCount = 0;
    // T1554, EverQuest.AA.NotForSale: abilities no rank of which can be bought.  They stay live and in their trees, whoever has one keeps it, and an ability that
    // needs one is bought without it
    std::set<uint16> NotForSaleAAIDs;
    bool IsNotForSale(uint16 aaID) const { return NotForSaleAAIDs.count(aaID) != 0; }
    // The slot's prerequisite as a purchase asks for it: none (0) when it is not for sale
    uint16 GetPrereqToBuy(EverQuestAATreeSlot const& slot) const { return IsNotForSale(slot.PrereqAAID) == true ? 0 : slot.PrereqAAID; }
    // 34-A5 group B: spell modifier carriers that reach heals only (Healing Gift, SPA 274's crit chance).  The converter gives them a family and
    // bit no spell carries; OnIsAffectedBySpellModCheck aims them
    std::unordered_set<uint32> HealOnlyModifierCarrierSpellIDs;
    // 36-X6 (ResolveHandBuiltSpells, OnStartup): every active-toggle rank's spell, live or not (the sweep in RefreshAAEffects), every rank spell and
    // carrier of the hand-built band, and the spells the hooks test (0: no such rank)
    std::set<uint32> ToggleSpellIDs;
    std::unordered_set<uint32> HandBuiltSpellIDs;
    uint32 RangersFocusSpellID = 0;
    uint32 IntensifiedSkyfallSpellID = 0;
    uint32 ShadowExchangeSpellID = 0;
    uint32 AreaTauntButtonSpellID = 0;  // T1308: Area Taunt's button; 0 also when one of the two spells it casts is missing
    // T1554: the buttons whose empty spell row was filled in (ShapeButtonSpell, as the spell store loads).  0: no such rank, or its row was left alone
    uint32 RampageSpellID = 0;
    uint32 EscapeSpellID = 0;
    uint32 WarcrySpellIDs[EQ_AA_WARCRY_RANKS] = { };
    uint32 MassGroupBuffSpellID = 0;    // T1555
    uint32 ActOfValorSpellID = 0;       // T1555
    // T1555, Flesh to Bone: mod_everquest_aa_flesh_item (optional: absent, the ability refuses every item), and those of its items a quest asks for or gives (OnStartup)
    std::unordered_set<uint32> FleshItemTemplateIDs;
    std::unordered_set<uint32> FleshQuestItemTemplateIDs;
    // T1555, Dire Charm: its button (0: no such rank, or a charm is missing), the charms of Enchanter, Druid and Necromancer, and EverQuest's rare creatures
    uint32 DireCharmButtonSpellID = 0;
    uint32 DireCharmSpellIDs[EQ_AA_DIRE_CHARM_CLASSES] = { };
    std::unordered_set<uint32> DireCharmRareCreatureTemplateIDs;
    // T1627: the buttons whose spell row was repaired (0 or not listed: no such rank, or its row was left alone), and the heals over time Reinforcement treats apart
    uint32 ShapedButtonCount = 0;
    uint32 JamFestSongCount = 0;
    uint32 CannibalizationSpellID = 0;
    uint32 PurifyBodySpellID = 0;
    uint32 DivineStunSpellID = 0;
    uint32 ReturnKickCarrierSpellID = 0;
    uint32 ManaBurnSpellID = 0;
    uint32 LifeBurnSpellID = 0;
    std::unordered_set<uint32> OwnLevelLimitSpellIDs;   // Work on creatures up to the caster's own level, and never on a boss
    std::vector<uint32> ElementalFormSpellIDs;
    std::map<uint32, int32> ManaPerTickBySpellID;       // Hundredths of a percent of maximum mana every 5 seconds
    std::unordered_set<uint32> FixedDurationSpellIDs;
    std::unordered_set<uint32> HealOverTimeSpellIDs;

    static bool IsHandMadeAAID(uint16 aaID) { return aaID >= EQ_AA_HAND_MADE_ID_MIN && aaID <= EQ_AA_HAND_MADE_ID_MAX; }

    bool HasTrees(uint8 eqClass) const { return eqClass <= EQ_AA_HIGHEST_EQCLASS && ClassHasTreeRows[eqClass] == true; }
    EverQuestAAAbility const* GetAbility(uint16 aaID) const;
    EverQuestAARank const* GetRank(uint16 aaID, uint8 rank) const;
    EverQuestAATreeSlot const* GetSlot(uint8 eqClass, uint16 aaID) const;
    EverQuestAATree const* GetTree(uint8 eqClass, uint8 tree) const;
    bool IsTreeRejected(uint8 eqClass, uint8 tree) const { return RejectedTrees.count(std::make_pair(eqClass, tree)) != 0; }
    // A slot is live (sold, its ranks usable) while its ability is live and its tree is not rejected (13.X)
    bool IsSlotLive(EverQuestAATreeSlot const& slot) const;
};

// One bought rank (mod_everquest_character_aa_rank)
struct EverQuestAARankRow
{
    uint16 AAID = 0;
    uint8 Rank = 0;
    uint32 Seq = 0;
    uint8 LevelTaken = 0;
    uint32 TakenAt = 0;
};

// One AA account (mod_everquest_character_aa) and its ranks in seq order.  T1532: a class has up to two, its own (ClassKey 1-15, the class id) and the one
// it plays with as the Bonus (101-115).  EQClass is the class id in both
struct EverQuestAAClassState
{
    uint32 ClassKey = 0;
    uint8 EQClass = 0;
    uint8 LevelSeen = 1;
    uint16 LevelPoints = 0;
    uint32 AAPoints = 0;
    uint32 AAXP = 0;
    int32 GMPoints = 0;
    uint32 ResetCost = 0;
    uint32 ResetTime = 0;
    uint16 ResetCount = 0;
    uint32 CatalogVersion = 0;
    uint32 TreeVersion = 0;
    uint32 Flags = 0;
    bool Dirty = false;                     // The state row differs from the database; the save hook writes it (13.M3)
    bool ChangedThisSession = false;        // C2 (L6): earned this session; every full save (OnPlayerSave) marks it dirty again, so a money-only
                                            // transaction that carried the upsert and never committed cannot lose it
    std::vector<EverQuestAARankRow> Ranks;

    int64 GetUnspentPoints() const { return int64(LevelPoints) + int64(AAPoints) + int64(GMPoints) - int64(Ranks.size()); }
};

// A player's AA state, in player->CustomData (EQ_PLAYER_CUSTOMDATA_AA).  A new Player object at every login starts it empty.  Touched only by
// the player's own thread (its map thread, or the world thread at the login load, a command or a 0x57A/0x57B): no lock
class EverQuestAAPlayerState : public DataMap::Base
{
public:
    bool Loaded = false;
    bool ClientAsked = false;                       // 13.M6: the client sent a 0x57A this session (C5 pushes nothing before)
    bool CapLineShown = false;                      // D1971: the unspent-cap line, once a login (C2)
    bool HeldLineShown = false;                     // D1982: the "held until" lines, once a login (C3)
    uint8 ShownResetClassKey = 0;                   // Review L4: the account whose paid reset was last put in a gossip menu (0 none) and its price;
    uint32 ShownResetPrice = 0;                     // the select charges exactly that, or refuses and shows the menu again
    std::map<uint32, EverQuestAAClassState> Classes; // By class_key
    std::unordered_set<uint32> GrantedSpellIDs;      // 13.H3: the temporary spells this module granted (C4)
    std::unordered_set<uint32> SkippedSpellsLogged;  // 13.H3: a spell not granted (known, or a class gate owns it) is logged once a login
    std::vector<EverQuestAAFocus const*> Focuses;    // 34-A4: the focus blocks of the ranks in effect (into the catalog), rebuilt by RefreshAAEffects
    uint8 PoisonMasteryRank = 0;                     // T1555: the rank in effect, 0 none, by RefreshAAEffects
    std::map<uint64, uint8> HeldPetStances;          // T1555, Pet Discipline: the pets that hold, each with its stance from before
    std::map<uint16, int32> ScriptValues;            // 34-A5 (D1629): per handled SPA, the sum over the ranks in effect, rebuilt by RefreshAAEffects
    // 34-A5 group D: SPA 260 (Instrument Mastery, Singing Mastery) per instrument type (the row's base2: 23 wind, 24 string, 25 brass,
    // 26 percussion, 50 singing), never in ScriptValues, where the types would sum into a value no song has
    std::map<int32, int32> InstrumentValues;
    // Research 38-P: SPA 224 (GiveDoubleRiposte) per the row's base2 (0: a second counter swing, Double Riposte and Flash of Steel, summed;
    // 26: Return Kick's Flying Kick), never in ScriptValues, where the two would sum into a chance neither has
    std::map<int32, int32> DoubleRiposteValues;
    uint32 RegenTimerMS = 0;                         // 34-A5 group A: time toward the next regeneration tick
    uint32 RegenTicks = 0;                           // This login's ticks that gave something, and the last tick's gains (.eqaa script)
    int32 LastRegenHealth = 0;
    int32 LastRegenMana = 0;
    // T1555, Mass Group Buff: the group buff being cast that reaches everyone and costs twice its mana (only compared, never followed, as an ended
    // cast stays noted), and its spell.  Set and cleared together with the cost, so a wide buff is never a cheap one
    Spell const* MassGroupBuffCast = nullptr;
    uint32 MassGroupBuffCastSpellID = 0;
    // 34-A5 group C, this login (.eqaa script): Finishing Blows, Flurry rounds and their extra attacks, Dragon Punch knockbacks, superior Mends,
    // Feign Death cooldown cuts and the last one's cooldown and cut
    uint32 FinishingBlows = 0;
    uint32 FlurryChances = 0;                        // main-hand swings Flurry rolled for (not extra attacks)
    uint32 FlurryRounds = 0;
    uint32 FlurryExtraAttacks = 0;
    uint32 DragonPunchKnockbacks = 0;
    uint32 SuperiorMends = 0;
    uint32 FeignCooldownCuts = 0;
    uint32 LastFeignCooldownMS = 0;
    uint32 LastFeignCooldownCutMS = 0;
    uint32 BandageDamageKept = 0;                    // damage events a bandage (its aura or channel) outlasted through Bandage Wound
    uint32 BurnDamage = 0;                           // T1627: what the last Mana Burn or Life Burn deals at most (HandleBurnDamage)
    uint32 FirstAidTicks = 0;                        // 34-A5 group E: bandage heal ticks this player's First Aid raised, and the last one's heal
    uint32 LastFirstAidHealBefore = 0;               // before and after
    uint32 LastFirstAidHealAfter = 0;
    uint32 BashShieldAllowed = 0;                    // Bash casts the module let through: with a shield, with a two-hander (2 Hand Bash), refused
    uint32 BashTwoHandAllowed = 0;
    uint32 BashRefused = 0;
    uint32 BashCast = 0;                             // Bash casts that went through (OnSpellCast), after every core check
    uint32 BashDamageEvents = 0;                     // Bash damage the module's spell damage hook saw (any amount), and the last Bash's target
    std::string LastBashTarget;
    // C5 (the wire): a new Player object at every login starts these over
    uint32 StateSeq = 0;                            // The last 0x578's stateSeq (rises with every state sent)
    uint8 LastResult = 0;                           // The last 0x57B's result this login (0x578 lastResult)
    bool PushPending = false;                       // A change to push at the next update (only once ClientAsked)
    bool ExperiencePushPending = false;             // An aa_xp-only change (pushed at most every EQ_AA_EXPERIENCE_PUSH_SPACING_MS)
    uint32 LastStateSentMS = 0;
    bool StateRequestSeen = false;                  // The rate stamps (getMSTime) and whether each was ever set
    uint32 LastStateRequestMS = 0;
    bool CatalogStreamSeen = false;
    uint32 LastCatalogStreamMS = 0;
    bool ApplySeen = false;
    uint32 LastApplyMS = 0;
    bool ShortMessageLogged = false;                // One INFO line a login for a 0x57A/0x57B that could not be read
    uint32 ApplyFloodWindowMS = 0;                  // Review M1: the start of the current 0x57B count window and the count in it
    uint8 ApplyFloodCount = 0;
    bool ApplyFloodLogged = false;                  // One INFO line a login for dropped 0x57B
};

// C5: the apply echo of a 0x578 (all 0 on a state that answers no 0x57B)
struct EverQuestAAStateEcho
{
    uint8 Flags = 0;                                // 1: this state answers a 0x57B
    uint32 StateSeq = 0;
    uint16 EQClass = 0;
    uint8 Result = 0;
    uint32 ApplyID = 0;
};

class EverQuestAAMod
{
private:
    EverQuestAAMod() { }
    EverQuestAACatalog Catalog;
    bool Active = false;
    bool EnabledAtStartup = false;
    bool CatalogTablesPresent = false;
    std::string OffReason = "mod-everquest did not load its data at startup";
    // Both characters tables with every column read, for .eqaa check's records query (set by the startup load, else probed once on first use;
    // 13.L1): 0 not probed, 1 absent or incomplete, 2 present.  The world thread only
    uint8 CharacterTablesProbe = 0;
    // The delete path's own check, per table: the table and its guid column only, independent of the load's all-or-nothing check (same
    // values; index 0 mod_everquest_character_aa, 1 mod_everquest_character_aa_rank)
    uint8 CharacterTableDeleteProbe[2] = { 0, 0 };
    // C5: the 0x579 page bodies, built once on the world thread at the first catalog request (the catalog never changes after startup)
    std::vector<std::vector<uint8>> CatalogPages;
    bool CatalogPagesBuilt = false;
    void BuildCatalogPages();
    // 36-X6: the hand-built abilities' systemconfigs rows (the converter writes them; not in Catalog, which LoadCatalog starts over after they are read)
    uint32 HandBuiltRangersReflexSpellID = 0;
    uint32 HandBuiltRangersFocusReactivateCooldownInMS = 20000;
    uint32 HandBuiltShadowExchangeMaxDistanceInYards = 100;
    // T1308: the two spells Area Taunt's button casts (0: the converter's combat skills are off, or a world converted before T1308)
    uint32 AreaTauntSpellID = 0;
    uint32 AreaTauntGuardSpellID = 0;
    void ResolveHandBuiltSpells();
    bool IsAASpellGranted(Player* player, uint32 spellID);
    void HandleRangersFocusOff(Player* player);
    void HandleEscape(Player* player);
    Unit* GetShadowExchangePet(Player* player, bool& isOutOfRange);
    void MoveEnemyAurasToPet(Player* player, Unit* pet);
    // C5: one class's 0x578 block (and what the summary reads); false when the class has no trees
    bool AppendStateClassBlock(Player* player, EverQuestAAPlayerState* state, uint8 eqClass, std::vector<uint8>& out, uint16* unspentOut = nullptr,
        bool* canBuyRankOut = nullptr);

    bool ProbeWorldTables();
    bool ProbeCharacterTables(std::string& missingText);
    void LoadCatalogRows();
    void ValidateCatalog();
    void BuildCatalogFindings();
    void LoadNotForSaleList();
    void LoadSpellGroups();
    void LoadSpellCastTimes();
    void BuildCatalogFocuses();
    // 34-A5 (EverQuest_AltAdvancementScripts.cpp): marks the script and active-script abilities a handler does not cover (D1629), and withholds
    // them when EverQuest.AA.SellUnhandledScripts is 0.  Runs before ValidateCatalog, so the validator sees what is sold
    void MarkUnhandledAbilities();
    void ComputeChecksums();
    void AddRuleFailure(uint8 rule, std::string const& text);

public:
    static EverQuestAAMod* instance();

    // Startup only (the world thread, LoadConfigurationAndData; never on .reload config, 13.L8).  enableAtStartup is EverQuest.AA.Enable,
    // configMaxExpansionID EverQuest.AA.MaxExpansionID and mapMaxExpansionID EverQuest.Map.MaxExpansionID
    void LoadCatalog(bool enableAtStartup, int32 configMaxExpansionID, int32 mapMaxExpansionID);
    // OnStartup, once the spell store is loaded: the findings that need it (a rank's spell or a carrier that does not exist)
    void ResolveCatalogSpells();
    void FindTaughtActiveSpells(std::map<uint32, std::pair<uint16, uint8>> const& activeSpells);

    bool IsActive() const { return Active; }
    bool WasEnabledAtStartup() const { return EnabledAtStartup; }
    std::string const& GetOffReason() const { return OffReason; }
    EverQuestAACatalog const& GetCatalog() const { return Catalog; }

    // Characters tables
    bool AreCharacterTablesPresent();
    bool CanDeleteFromCharacterTable(uint8 tableIndex);
    void LoadPlayerState(Player* player);
    EverQuestAAPlayerState* GetPlayerState(Player* player);
    void AppendPlayerStateSave(Player* player, CharacterDatabaseTransaction trans);
    void AppendPlayerDeleteStatements(CharacterDatabaseTransaction trans, uint32 playerGUID);
    // Whole-row upserts with absolute values, safe to repeat in any transaction (13.M3)
    static void AppendClassStateUpsert(CharacterDatabaseTransaction trans, uint32 playerGUID, EverQuestAAClassState const& state);
    static void AppendRankUpsert(CharacterDatabaseTransaction trans, uint32 playerGUID, uint32 classKey, EverQuestAARankRow const& rankRow);

    // GM .eqaa (security 2; the core logs GM commands)
    void BuildCheckLines(std::vector<std::string>& lines);
    void BuildStateLines(Player* player, std::vector<std::string>& lines);

    // Earning (C2, EverQuest_AltAdvancementEarning.cpp; research 34 sections 5.1-5.3, plan 3.2 and 13).  The player's own thread only
    // D1853: every EverQuest class record (with trees) at its real level (never its peak, review H2) compared with its level_seen mark (the levels
    // already paid); a record's first sync is the D1858 grant.  Nothing while any mentorship role is held or in the class switch's reload.  A paying
    // sync writes its state row at once in its own transaction.  Returns the points paid
    uint32 SyncAALevelPoints(Player* player, char const* why);
    // Whether the class in that slot (Primary or Secondary; a Norrath class) stands at its top for AA (L6: the Primary as Player::GiveXP's own
    // top, trial cap included, or the LevelCap park); topLevel gets the level the price is read for
    bool IsClassAtAATop(Player* player, uint8 slot, uint8* topLevel = nullptr);
    // D1970: GetXPForLevel(top - 1) x EverQuest.AA.ExperiencePerPointRate, at least 1; 0 when the experience table has no row (credit nothing)
    uint32 GetAAPointPrice(Player* player, uint8 slot);
    // GiveXP's guards for a gain the module credits itself (the park paths), the Secondary's own, and 13.H2 (no mentorship role earns)
    bool CanEarnAAExperienceNow(Player* player, uint8 slot, Unit* victim, std::string* whyNot = nullptr);
    // AA on, a seated EverQuest class with trees, at its top, can earn now, and the unspent cap not reached.  The Bonus: false (P-D7, 37-E2).
    // announceCap shows the D1971 line once a login when the cap is what stops it
    bool WillCreditAA(Player* player, uint8 slot, Unit* victim, std::string* whyNot = nullptr, bool announceCap = false);
    // Adds to aa_xp, pays whole points (the "ability point" line), marks the state dirty (the character save writes it) and the summary.
    // Returns the points paid.  The caller has asked WillCreditAA
    uint32 CreditAAExperience(Player* player, uint8 slot, uint32 amount, char const* why);
    // M1: the state row of the slot's class into the caller's transaction (the Secondary's pool commits it with the pool's own row)
    void AppendSlotClassStateWrite(Player* player, uint8 slot, CharacterDatabaseTransaction trans);
    // M2: the other modules' OnPlayerGiveXP hooks run on a park credit (as a kill); mod-everquest's own hook returns at once while it runs
    uint32 ApplyOtherModuleXPHooks(Player* player, uint32 amount, Unit* victim);
    static bool IsRefiringOtherModuleXPHooks();
    // OnPlayerSave, before the character's save: every state earned this session is marked dirty again (L6)
    void MarkChangedStatesDirty(Player* player);
    // GM .eqaa grant and xp: lines for the GM
    void GMGrantPoints(Player* player, uint8 number, int32 points, std::vector<std::string>& lines);
    void GMCreditExperience(Player* player, uint8 eqClass, uint32 amount, std::vector<std::string>& lines);
    // The EverQuest class in a slot when it is a Norrath class (0: none)
    static uint8 GetSlotEQClass(Player* player, uint8 slot);
    // T1532: the only places that say which account belongs to a seat.  The Bonus's is apart from the same class's own (Primary, Secondary, not seated)
    static uint32 GetAccountKey(uint8 slot, uint8 eqClass);
    static bool IsBonusAccountKey(uint32 classKey) { return classKey > EQ_AA_BONUS_ACCOUNT_OFFSET; }
    // The account of the seat the class is in now, its own when it has none
    static uint32 GetAccountKeyForEQClass(Player* player, uint8 eqClass);
    // A GM's .eqaa number: 1-15 the seated account, 101-115 the Bonus's, 201-215 the class's own.  eqClass gets the class id
    static uint32 GetAccountKeyForGMNumber(Player* player, uint8 number, uint8& eqClass);
    // T1532, at the login's load: an account that was only ever earned in as the Bonus, under the class's own key, becomes the Bonus's account, once
    void MoveBonusEarningsToBonusAccount(Player* player, EverQuestAAPlayerState* state);

    // Buying (C3, EverQuest_AltAdvancementBuy.cpp; D1981, D1982, D1620a).  The world thread (.eqaa, and 0x57B in C5)
    // The slot (Primary, Secondary or Bonus; not lent) the EverQuest class is seated in, else MAX_MW_CLASS_SLOTS
    static uint8 GetBuyingSlotForEQClass(Player* player, uint8 eqClass);
    // D1981: checks the set in staged order on a scratch copy; one failure applies nothing.  force (GM) skips the tier, prerequisite, points,
    // liveness and combat rules.  On success: rank rows and the state row in one transaction, one line and one INFO line per rank
    uint8 ApplyAARankSet(Player* player, uint8 eqClass, std::vector<EverQuestAARankRequest> const& ranks, bool force, std::string& message);
    // D1982: the ranks in effect of one class record in its slot (liveRanks: aa_id -> rank in effect; a rank row past the budget is held).  A rank
    // of a slot that is not live is not in effect and uses no budget (13.X)
    void ComputeRanksInEffect(Player* player, EverQuestAAClassState const& classState, uint8 coreSlot, std::map<uint16, uint8>& liveRanks, uint16& budget,
        std::vector<std::pair<EverQuestAARankRow, uint8>>* heldRows = nullptr);
    // T1447: per seated EverQuest class (not lent; once, should it sit in two slots), its own ranks in effect: EQ class -> aa_id -> rank
    void ComputeClassRanksInEffect(Player* player, std::map<uint8, std::map<uint16, uint8>>& classRanks);
    // D1620a: across the seated EverQuest classes, each ability once at its highest rank in effect.  The abilities with a spell go by this; the
    // passive ones add up over the classes (T1447, CollectRanksForEffects)
    void ComputeEffectiveRanks(Player* player, std::map<uint16, uint8>& effectiveRanks);
    // D1982: "<name> rank R is held until your <class> plays at level L.", once a login
    void SendHeldRankLines(Player* player);
    // Resets (C3, EverQuest_AltAdvancementReset.cpp; D1861-D1863, D1983)
    // D1983 at login: a record with ranks whose layout changed, or holding an absent or disabled ability or a rank above its ranks, loses its
    // ranks for free (one line, one transaction); a record with no ranks takes the versions silently
    void ApplyFreeResets(Player* player);
    // The guildmaster's EverQuest class (trainer Type 4, Requirement (5 << 16) | eqclass), else 0
    static uint8 GetGuildmasterEQClass(Creature* creature);
    // D1861: whether the paid reset is offered at this guildmaster (whyNot for the select's refusal)
    bool CanOfferPaidReset(Player* player, uint8 eqClass, std::string* whyNot = nullptr);
    uint32 GetPaidResetPrice(EverQuestAAClassState const& classState) const;
    // Appends the reset item to the menu being built (13.M8); true when added
    bool AddPaidResetGossipItem(Player* player, Creature* creature);
    // The select (world thread): every test again, the money before anything is cleared, then one transaction (ranks, state row, gold)
    void PerformPaidReset(Player* player, Creature* creature, uint8 eqClass);
    // .eqaa reset <eqclass> (free, D1863) and .eqaa resetprice <eqclass> [cost time] (P18)
    void GMResetRanks(Player* player, uint8 number, std::vector<std::string>& lines);
    void GMResetPrice(Player* player, uint8 number, Optional<uint32> cost, Optional<uint32> resetTime, std::vector<std::string>& lines);
    // .eqaa learn <eqclass> <aa> [rank] [force]: the ranks from the next one up to rank (default the next) as one set
    void GMLearn(Player* player, uint8 eqClass, uint16 aaID, uint8 toRank, bool force, std::vector<std::string>& lines);

    // Temporary spells and carriers (C4, EverQuest_AltAdvancementEffects.cpp; D1624, D1627, D1630, D1631, 13.H3, 13.L5, 13.L10).  Nothing is
    // written to the database: the spells are temporary and the carriers derived.  Every entry does nothing while AA is off
    // OnPlayerBeforeLoadActions (the login and the class switch reload): 13.H3's rebuild (every tracked spell taken off, the set cleared, then
    // the grant pass), so the action bar loads with the buttons
    void RebuildAASpellsAtLoad(Player* player);
    // Idempotent: the temporary spells and the carrier amounts of the ranks in effect now (D1982, D1620a).  Called at the login (after the free
    // reset), after a buy, a GM learn, a paid or GM reset, at a level change, a class level change, a class set change and the switch end.  The
    // player must be in the world and not logging out
    void RefreshAAEffects(Player* player, char const* why);
    // 13.L10 (AllSpellScript::OnSpellCast, after the cast went through): a spell this module granted gets the catalog's reuse_s as its stock
    // cooldown, sent to the client
    void ApplyAASpellReuse(Player* player, uint32 spellID);

    // The hand-built abilities 64001-64004 (research 36-X6, EverQuest_AltAdvancementHandBuilt.cpp).  Every entry does nothing while AA is off, and each
    // tests its own spell id first, so another spell's cast creates no AA state
    // LoadConfigurationSystemDataFromDB: true when the row is one of theirs (AAHandBuilt*, and Area Taunt's two)
    bool HandleSystemConfigRow(std::string const& key, std::string const& value);
    // An ability this module handles without an effect row (MarkUnhandledAbilities)
    bool IsHandBuiltScriptHandled(uint16 aaID) const
    {
        return aaID == EQ_AA_HAND_BUILT_SHADOW_EXCHANGE || aaID == EQ_AA_DIRE_CHARM || aaID == EQ_AA_POISON_MASTERY || aaID == EQ_AA_PET_DISCIPLINE
            || (aaID == EQ_AA_AREA_TAUNT && AreaTauntSpellID != 0 && AreaTauntGuardSpellID != 0);
    }
    // Ruling Q6: the hand-built spells are exempt from the EQ haste cap and the per caster damage over time scans
    bool IsHandBuiltExemptSpell(uint32 spellID) const;
    // T1554: OnLoadSpellCustomAttr (after LoadCatalog): gives the empty spell rows of Rampage, Warcry and Escape their effects.  The client's rows stay as
    // they are, so their names and icons do too.  EverQuest.AA.ButtonEffectsEnable 0 leaves them empty
    void ShapeButtonSpell(SpellInfo* spellInfo);
    // T1627 (EverQuest_AltAdvancementButtonRepair.cpp): the same for buttons that have EverQuest's old effects, and what their rows can't say
    void ShapeRepairedButtonSpell(SpellInfo* spellInfo);
    void ResolveRepairedButtons();
    void HandleRepairedButtonCast(Player* player, uint32 spellID);
    bool HandleRepairedButtonCheckCast(Player* player, Spell const* spell, SpellCastResult& res) const;
    // Mana Burn and Life Burn: refused on a target one of them hit within the last minute; the damage at the cast's last check (OnSpellCheckCast), the cost after the hit (OnSpellCast); and
    // nothing on the target makes the damage more than that (ModifySpellDamageTaken)
    bool IsBurnSpell(uint32 spellID) const;
    bool HandleBurnCheckCast(Player* player, Spell const* spell, SpellCastResult& res) const;
    void HandleBurnDamage(Player* player, Spell* spell);
    void HandleBurnCast(Player* player, Spell* spell);
    void ApplyBurnDamageLimit(Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    // Turn Undead, Turn Summoned, Dead Mesmerization, Fearstorm
    bool IsOwnLevelLimitSpell(uint32 spellID) const { return Catalog.OwnLevelLimitSpellIDs.count(spellID) != 0; }
    void RemoveHarmfulEffects(Player* player);
    bool IsCannibalizationSpell(uint32 spellID) const;
    int32 GetCannibalizationHealthCost(Unit const* caster) const;
    int32 GetCannibalizationManaGain(Unit const* caster) const;
    int32 GetButtonManaPerTick(Player const* player) const;
    int32 GetJamFestHastePercent(Unit* caster);
    uint32 GetDurationFocusPercent(Player* player, SpellInfo const* spellInfo);
    uint32 GetHealOverTimeTick(Unit* target, Unit* caster, uint32 heal, SpellInfo const* spellInfo);
    // OnAuraApply: Warcry's extra health ends before its fear immunity at ranks 2 and 3, and only the strongest Warcry on a unit gives health
    void HandleWarcryAuraApply(Unit* unit, Aura const* aura) const;
    // True when the unit is done with (its last Warcry's health is off, or runs as long as the aura), else the time until the next look
    bool UpdateWarcryHealth(Unit* unit, uint32& nextLookInMS) const;
    // T1555, Mass Group Buff (EverQuest_AltAdvancementMassGroupBuff.cpp).  OnSpellCalcPowerCost: the next group buff costs twice its mana
    void HandleMassGroupBuffCost(Spell const* spell, int32& powerCost);
    // OnSpellAreaTargets: that buff also reaches every other player in its radius whom its caster may help
    void AddMassGroupBuffTargets(Spell* spell, std::list<WorldObject*>& targets, uint8 effectIndex);
    // OnSpellCast: that buff is out, so the one after it is an ordinary one again
    void HandleMassGroupBuffCast(Player* player, Spell const* spell);
    // OnAuraApply: the absorbs a player casts are 30 % bigger while the button's 20 seconds run (its damage and healing are the button spell's own auras)
    void HandleMassGroupBuffAbsorb(Unit* unit, Aura* aura) const;
    // T1555, Poison Mastery: the owner's EverQuest poisons do more damage and are put on the weapon faster.  A spell that is no poison's stays as it is
    uint32 GetPoisonMasteryDamage(Unit* attacker, uint32 damage, SpellInfo const* spellInfo);
    void ApplyPoisonMasteryCastTime(Player* player, SpellInfo const* spellInfo, int32& castTime);
    static bool IsMassGroupBuffSpell(SpellInfo const* spellInfo);
    // T1555, Dire Charm (EverQuest_AltAdvancementDireCharm.cpp)
    bool ResolveDireCharmSpells();
    void LoadDireCharmRareCreatures();
    // A boss in any world, a dungeon's for five players too.  One rule for every ability that spares bosses (Dire Charm, T1627's Turn Undead and its like)
    static bool IsBossCreature(Creature* creature);
    std::string GetDireCharmRefusal(Creature* creature) const;
    uint32 GetDireCharmSpell(Player* player, SpellCastResult& res, std::string& refusal);
    bool HandleDireCharmCheckCast(Player* player, Spell const* spell, SpellCastResult& res);
    bool HandleDireCharmCast(Player* player);
    // T1555, Pet Discipline (EverQuest_AltAdvancementPetHold.cpp)
    void HandlePetHold(Player* player);
    // T1555, Act of Valor (EverQuest_AltAdvancementActOfValor.cpp)
    Player* GetActOfValorTarget(Player* player, SpellCastResult& res) const;
    bool HandleActOfValorCheckCast(Player* player, SpellCastResult& res);
    bool HandleActOfValorCast(Player* player);
    // T1555, Flesh to Bone (EverQuest_AltAdvancementFleshToBone.cpp).  The button is the spell script EverQuest_FleshToBoneSpellScript's
    void LoadFleshItems();
    void ResolveFleshQuestItems();
    std::string GetFleshToBoneRefusal(Player* player, Item* item) const;
    SpellCastResult CheckFleshToBone(Player* player, Item* item, uint32 spellID, bool sendRefusal);
    void HandleFleshToBone(Player* player, Item* item, Spell* spell);
    void EndPetHold(Player* player, bool isLogout);
    bool IsDireCharmSpell(uint32 spellID) const // One of the charms, not the button
    {
        for (uint32 charmSpellID : Catalog.DireCharmSpellIDs)
            if (charmSpellID != 0 && charmSpellID == spellID)
                return true;
        return false;
    }
    // ResolveHandBuiltSpells: an ability whose spells the world lacks, as MarkUnhandledAbilities leaves one nothing handles
    void WithholdHandBuiltAbility(EverQuestAAAbility& ability);
    // OnSpellCheckCast: an active-toggle spell cast while its aura is up turns it off, and Shadow Exchange needs a pet in reach.  True when refused (res set)
    bool HandleHandBuiltCheckCast(Player* player, Spell const* spell, SpellCastResult& res);
    // OnSpellCast, after the cast went through: Shadow Exchange's swap, Area Taunt's two spells, and Dire Charm's charm.  False: the button did nothing,
    // so its reuse time must not start
    bool HandleHandBuiltCast(Player* player, uint32 spellID);
    // OnAuraRemove by the player's own cancel (a right click): Ranger's Focus turns off as by a recast
    void HandleHandBuiltAuraCancel(Player* player, uint32 spellID);
    void HandleRangersFocusIgnoreMinRange(Spell const* spell, bool& ignoreMinRange) const;
    bool IsIntensifiedSkyfallOn(Unit const* caster) const;

    // Focus abilities (34-A4, EverQuest_AltAdvancementFocus.cpp; research 34 D1628).  The player's AA foci, read by EverQuestMod's focus lookup on the
    // player's own thread: nullptr while AA is off or the state is not loaded
    std::vector<EverQuestAAFocus const*> const* GetPlayerFocuses(Player* player);
    // D28: a capped buff's cast time before the cap (0: not capped, or the table absent, or AA off), for an AA focus's minimum cast time
    uint32 GetUncappedCastTimeInMS(uint32 spellID) const;
    // .eqaa focus <spell id>: per focus type, the best item focus, the best AA focus and the answer under the rule in use
    void BuildFocusLines(Player* player, uint32 spellID, std::vector<std::string>& lines);

    // Script abilities (34-A5, EverQuest_AltAdvancementScripts.cpp; research 34 D1629).  A handler reads the SPAs it covers; the catalog marks an
    // ability not yet available while any of its effects has no handler
    static bool IsScriptSPAHandled(uint16 spa);
    // 34-A5 group B (Healing Gift): is this spell a heal-only modifier carrier, and is the checked spell a heal it reaches
    bool IsHealOnlyModifierCarrier(uint32 spellID) const;
    static bool IsSpellAHealForModifierCarrier(SpellInfo const* spellInfo);
    // The player's script value of a handled SPA (the sum over the ranks in effect), 0 while AA is off or the state is not loaded
    int32 GetPlayerScriptValue(Player* player, uint16 spa);
    // T1555: OnAuraApply (a new and a renewed aura): Enhanced Root.  A root breaks once it has taken its amount of damage, so half the chance is twice the amount
    void HandleEnhancedRootAuraApply(Unit* unit, Aura* aura);
    // 34-A5 group D: the player's SPA 260 value for one instrument type (EQ_AA_INSTRUMENT_TYPE_*), 0 while AA is off or the state is not loaded
    int32 GetPlayerInstrumentValue(Player* player, int32 instrumentType);
    // 34-A5 group D (Bard).  Each reads the caster's AA only for a player, and the song ones only for a bard song or what its pulses cast:
    // Instrument Mastery and Singing Mastery added to a song's boost (CalculateSpellFocusBoostValue), Extended Notes' area song radius,
    // and Jam Fest's levels for a song's level-scaled duration and amounts (Lane Core's C2: never another spell)
    int32 GetAAInstrumentBoost(Unit* caster, uint32 focusBoostType, bool instrumentPlayed);
    uint32 GetAASongRadius(Unit* caster, uint32 radius);
    uint8 GetAASongLevels(Unit* caster, uint32 spellID);
    int32 GetAASongLevelAmount(Unit* caster, SpellInfo const* spellInfo, uint8 effectIndex);
    // Research 38-P: the player's SPA 224 value for one base2 (EQ_AA_DOUBLE_RIPOSTE_SKILL_*), 0 while AA is off or the state is not loaded
    int32 GetPlayerDoubleRiposteValue(Player* player, int32 skill);
    // OnPlayerUpdate (the player's map thread): group A's regeneration tick
    void UpdateAAScriptsForPlayer(Player* player, uint32 diff);
    void BuildCritLines(Player* player, uint32 spellID, std::vector<std::string>& lines);
    // 34-A5 group D (.eqaa song): a spell's song boost, area radius and Jam Fest levels for the player, and the same for what its pulses cast
    void BuildSongLines(Player* player, uint32 spellID, std::vector<std::string>& lines);
    // 34-A5 group C (EverQuest_AltAdvancementCombat.cpp)
    static bool IsMeleeScriptSPA(uint16 spa);
    void ApplyAAMeleeScripts(Unit* attacker, Unit* target, WeaponAttackType attackType, uint32& damage);
    void ApplyAASpellDamageScripts(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    int32 GetDragonPunchDamagePercent(Player* player);
    void OnDragonPunchLanded(Player* player, Unit* target);
    bool CheckAACombatSkillCast(Player* player, Spell const* spell, SpellCastResult& res);
    void OnAACombatSkillCast(Player* player, Spell const* spell, SpellInfo const* spellInfo);
    // T1555 (EverQuest_AltAdvancementCombat.cpp): Improved Lay on Hands' heal and reuse, Elemental Pact's components and pet damage
    void ApplyAALayOnHandsHeal(Unit* caster, Unit* target, uint32& heal, SpellInfo const* spellInfo);
    void ApplyAALayOnHandsReuse(Player* player, SpellInfo const* spellInfo);
    bool IsPetComponentKept(Player* player, SpellInfo const* spellInfo);
    uint32 GetElementalPactDamage(Unit* attacker, uint32 damage);
    // T1555: Endless Quiver, the arrows only
    bool IsArrowKept(Player* player, uint32 ammoItemID);
    bool RollSuperiorMend(Player* player, uint32 spellID);
    bool IsBandageDamageExempt(Unit const* unit, SpellInfo const* spellInfo);
    // 34-A5 group E (ModifyHealReceived): First Aid (D29) and Bandage Wound (T1627) raise a bandage's heal tick by the sum of the bandager's values
    void ApplyAAFirstAid(Unit* healer, uint32& heal, SpellInfo const* spellInfo);
    // .eqaa script: the player's script values and the regeneration ticks of this login
    void BuildScriptLines(Player* player, std::vector<std::string>& lines);
    // The carrier spells (startup data, any thread), for AddClassSwitchDerivedAuras: the switch never parks them, the switch end puts them back
    void AddCarrierSpellIDs(std::unordered_set<uint32>& spellIDs) const;
    // .eqaa state: each active spell of the seated classes (known or not, granted or not) and each carrier's amount on the character
    void BuildEffectStateLines(Player* player, std::vector<std::string>& lines);

    // The wire (C5, EverQuest_AltAdvancementPackets.cpp; spec 10.1-10.3, 34A3-SHARED-TEXT.md, plan 3.5 and 13.H1, 13.M6, 13.L3)
    // A change to push: the next OnPlayerUpdate sends one 0x578 once the client has asked this session (13.M6).  experienceOnly: an aa_xp-only
    // change, pushed at most once every 5 s.  Any thread that owns the player; never sends itself
    void MarkAAStateChanged(Player* player, bool experienceOnly = false);
    // OnPlayerUpdate (the player's map thread): the pending push, if any
    void UpdateAAStateSends(Player* player);
    // OnPlayerProgressionPacket (the world thread, PROCESS_THREADUNSAFE): 0x57A and 0x57B.  Works with AA off too (the flag-2 answer)
    void HandleAAPacket(Player* player, WorldPacket& packet);
    // One 0x578 now (version 2, the echo always present); clears the pending pushes.  With AA off: flag 2, no classes
    void SendAAState(Player* player, EverQuestAAStateEcho const& echo);
    // Review L3: the one AA-on test of the wire, the push path's (OnPlayerUpdate runs only with EverQuest.Enable) and the answers' alike, so a
    // .reload config can never leave the two disagreeing
    bool IsWireOn() const;
    // D1871: kind 4 on each seated EverQuest class row, dormant records appended read-only (OnPlayerProgressionSummary, the player's thread)
    void AddAAProgressionSummary(Player* player, MWProgressionSummary& summary);
};

// 34-A5 group B: Improved Reclaim Energy (SPA 241), the most mana a Reclaim Energy gives back, % of the summon's cost; read by ReclaimPetForPlayer
#define EQ_AA_SPA_SCRIPT_IMPROVED_RECLAIM_ENERGY 241
// T1555: Acrobatics (SPA 228), % less damage from a fall; read by GetFallDamageAfterAcrobatics.  Several classes: each further one takes its share of what is left
#define EQ_AA_SPA_SCRIPT_REDUCE_FALL_DAMAGE 228
// T1555: Enhanced Root (SPA 244): the roots its owner casts on creatures hold against more damage before they break; read by HandleEnhancedRootAuraApply
#define EQ_AA_SPA_SCRIPT_ROOT_BREAK_CHANCE 244
// 34-A5 group D (Bard): SPA 260 per instrument type (base2), SPA 270 song range percent, SPA 272 song levels
#define EQ_AA_SPA_SCRIPT_INSTRUMENT_MOD 260
#define EQ_AA_SPA_SCRIPT_SONG_RANGE 270
#define EQ_AA_SPA_SCRIPT_SONG_LEVELS 272
#define EQ_AA_INSTRUMENT_TYPE_WIND 23
#define EQ_AA_INSTRUMENT_TYPE_STRING 24
#define EQ_AA_INSTRUMENT_TYPE_BRASS 25
#define EQ_AA_INSTRUMENT_TYPE_PERCUSSION 26
#define EQ_AA_INSTRUMENT_TYPE_SINGING 50
// Research 38-P (EverQuest_CombatSkills.cpp reads them): Ferocity and Knight's Advantage (177, % of the Double Attack value), Bestial Frenzy and
// Harmonious Attack (225, x5 added to it, and the roll without the spell), and SPA 224 by base2: Double Riposte and Flash of Steel (0, % chance of a
// second counter swing) and Return Kick (26, the Flying Kick skill: % chance of a Flying Kick after a riposte)
#define EQ_AA_SPA_SCRIPT_DOUBLE_ATTACK_CHANCE    177
#define EQ_AA_SPA_SCRIPT_GIVE_DOUBLE_RIPOSTE     224
#define EQ_AA_SPA_SCRIPT_GIVE_DOUBLE_ATTACK      225
#define EQ_AA_DOUBLE_RIPOSTE_SKILL_RIPOSTE       0
#define EQ_AA_DOUBLE_RIPOSTE_SKILL_FLYING_KICK   26
// 34-A5 group B: Healing Gift (SPA 274), crit chance on heals, a spell modifier carrier the module aims (IsHealOnlyModifierCarrier)
#define EQ_AA_SPA_HEAL_CRIT_CHANCE 274
// 34-A5 group C (EverQuest_AltAdvancementCombat.cpp): the melee and combat skill script SPAs
#define EQ_AA_SPA_SCRIPT_FINISHING_BLOW          278     // chance per 1000 (Finishing Blow)
#define EQ_AA_SPA_SCRIPT_FINISHING_BLOW_LEVEL    440     // the highest target level (Finishing Blow)
#define EQ_AA_SPA_SCRIPT_FLURRY                  279     // % chance of 1-2 extra main-hand attacks (Flurry)
#define EQ_AA_SPA_SCRIPT_CHAOTIC_STAB            253     // Backstab from any angle, +20% (Chaotic Stab)
#define EQ_AA_SPA_SCRIPT_DRAGON_PUNCH            288     // Dragon Punch damage %, and a knockback (Dragon Punch)
#define EQ_AA_SPA_SCRIPT_TWO_HAND_BASH           226     // Bash with a two-handed weapon (2 Hand Bash)
#define EQ_AA_SPA_SCRIPT_RAPID_FEIGN             227     // Feign Death's cooldown 10/25/50% shorter (Rapid Feign)
#define EQ_AA_SPA_SCRIPT_CRITICAL_MEND           275     // % chance of a superior (double) Mend (Critical Mend)
#define EQ_AA_SPA_SCRIPT_ARCHERY_MASTERY         301     // % ranged damage (Archery Mastery)
#define EQ_AA_SPA_SCRIPT_BANDAGE_WOUND           282     // damage does not end the player's bandage (D32; every rank the same), which heals value % more (Bandage Wound)
#define EQ_AA_SPA_SCRIPT_FIRST_AID               269     // 34-A5 group E: the player's bandages heal value % more (First Aid, D29)
#define EQ_AA_SPA_SCRIPT_ENDLESS_QUIVER          251     // T1555: value % of the arrows shot stay in the bags, always 100 (Endless Quiver)
// T1555: numbers from 1001 are MergedWorlds' own, for effects EverQuest has no number for.  EverQuest's own stay far below
#define EQ_AA_SPA_SCRIPT_MW_LAY_ON_HANDS         1001    // Lay on Hands heals for the target's most health too, and its reuse is value seconds at most (Improved Lay on Hands)
#define EQ_AA_SPA_SCRIPT_MW_PET_COMPONENTS       1002    // a Magician's pet spells keep their components (Elemental Pact)
#define EQ_AA_SPA_SCRIPT_MW_PET_DAMAGE           1003    // a Magician's pet deals value % more damage (Elemental Pact)

#define EverQuestAA EverQuestAAMod::instance()

#endif //EVERQUEST_ALTADVANCEMENT_H
