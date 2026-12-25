-- MergedWorlds 2026-12-24, T1555: two alternate abilities that could be bought and did nothing do what their text says.
-- 189 Improved Lay on Hands: Lay on Hands heals for the target's most health where that is more than the Paladin's; its reuse is 240 seconds at most.
-- 182 Elemental Pact: a Magician's pet spells keep their components, and the Magician's pet deals 20% more damage.
-- The effect numbers 1001 to 1003 are MergedWorlds' own, read by the module; EverQuest has none for these.
-- No tree changes, so nobody's abilities are reset.  The file may run twice, and does nothing new on data converted with these rows.
-- The way back: data/sql/undo/mod_everquest_aa_layonhands_pact_20261224_undo.sql, by hand only.
DELETE FROM `mod_everquest_aa_effect` WHERE `aa_id` IN (182, 189);
INSERT INTO `mod_everquest_aa_effect` (`aa_id`, `rank`, `slot`, `kind`, `carrier`, `spa`, `value`, `misc`) VALUES
(182, 1, 1, 3, 0, 1002, 100, 0),
(182, 1, 2, 3, 0, 1003, 20, 0),
(189, 1, 1, 3, 0, 1001, 240, 0);
