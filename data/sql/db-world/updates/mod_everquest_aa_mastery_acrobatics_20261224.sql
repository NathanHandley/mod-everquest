-- MergedWorlds 2026-12-24, T1555: two alternate abilities that could be bought and did nothing do what their text says.
-- 83 Spell Casting Mastery: EverQuest spells cost 3/6/10% less mana (SPA 132, the mana cost focus; the ability's kind changes from script to focus).
-- 283 Acrobatics: falls do 10/25/50% less damage (SPA 228, read by the module).
-- No tree changes, so nobody's abilities are reset.  The file may run twice, and does nothing new on data converted with these rows.
-- The way back: data/sql/undo/mod_everquest_aa_mastery_acrobatics_20261224_undo.sql, by hand only.
DELETE FROM `mod_everquest_aa_effect` WHERE `aa_id` IN (83, 283);
INSERT INTO `mod_everquest_aa_effect` (`aa_id`, `rank`, `slot`, `kind`, `carrier`, `spa`, `value`, `misc`) VALUES
(83, 1, 1, 2, 0, 132, 3, 3),
(83, 2, 1, 2, 0, 132, 6, 6),
(83, 3, 1, 2, 0, 132, 10, 10),
(283, 1, 1, 3, 0, 228, 10, 0),
(283, 2, 1, 3, 0, 228, 25, 0),
(283, 3, 1, 3, 0, 228, 50, 0);
UPDATE `mod_everquest_aa` SET `kind` = 2 WHERE `id` = 83 AND `kind` = 3;
