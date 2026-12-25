-- MergedWorlds 2026-12-24, T1539: two Bard instruments were kept out of the Bard's Instrument place by their instrument type's "not playable" number.
-- Singing Short Sword: 209 -> 219 (all instruments).  Horn of Shadows: 207 -> 217 (brass).  Both numbers of a pair serve the same songs.
-- Each row changes only when it still has the old number, so the file may run twice, and does nothing on data converted with the new rule.
UPDATE `item_template` SET `TotemCategory` = 219 WHERE `entry` = 101098 AND `TotemCategory` = 209;
UPDATE `item_template` SET `TotemCategory` = 217 WHERE `entry` = 119432 AND `TotemCategory` = 207;
-- A client that saved either item keeps the old number until the cache number changes.
UPDATE `version` SET `cache_id` = 23 WHERE `cache_id` < 23;
