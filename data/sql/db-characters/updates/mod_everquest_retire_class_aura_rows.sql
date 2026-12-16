-- Deletes the retired EverQuest class aura rows from the characters database (research 36, R1.10, D1727; Nathan's answer O-129: the old rows
-- "pollute the dbsite data").  Rows only: no table is dropped or altered, and no legacy SQL file is touched (D1746's other half stands).
-- The retired ids are 96000-96046 and 96048-96077.  96047 and 96078 are still in use and are never touched.
-- Pulled forward from 36-X2 as row 36-X1b on 2026-12-09; 36-X2 no longer carries this file.  It is safe to run before 36-X2: after 36-X1 the
-- retired spells no longer exist in the spell store, so nothing can read, cast or write these ids again, and the rows left are dead weight
-- (the core logs them at login as unknown spells and auras).
-- Safe to run again (Updates.Redundancy = 1): a second run finds nothing to delete.  Never edit this file once applied; add a new one.
-- Action bars: only spell buttons are deleted.  character_action, mw_character_combo_action and mod_everquest_character_class_action keep a
-- `type` column (0 = spell; a macro or item button with the same number is kept).  mod_rowow_identity_action and
-- mod_cityofheroes_identity_action hold the packed client form (action | type << 24), so a value in the retired ranges is a type 0 spell button.
-- The tables made by modules or by later MW updates may be missing (another order of updates, or a database from before them): each is deleted
-- from only when information_schema says it exists.  Written as plain top-level statements (no DELIMITER / stored procedure) so it runs the same
-- way through the mysql client as the updater pipes it, and pasted into a SQL window.

-- Core tables (always present)
DELETE FROM `character_spell` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077);
DELETE FROM `character_aura` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077);
DELETE FROM `character_spell_cooldown` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077);
DELETE FROM `character_action` WHERE `type` = 0 AND (`action` BETWEEN 96000 AND 96046 OR `action` BETWEEN 96048 AND 96077);
DELETE FROM `pet_aura` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077);
DELETE FROM `pet_spell` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077);
DELETE FROM `pet_spell_cooldown` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077);

-- Tables that may not exist: each DELETE runs only when its table is there
SET @dbname = DATABASE();

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mw_character_class_spell') = 1,
	'DELETE FROM `mw_character_class_spell` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077)',
	'SELECT ''mw_character_class_spell missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mw_character_learned_spell') = 1,
	'DELETE FROM `mw_character_learned_spell` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077)',
	'SELECT ''mw_character_learned_spell missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mw_character_combo_aura') = 1,
	'DELETE FROM `mw_character_combo_aura` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077)',
	'SELECT ''mw_character_combo_aura missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mw_character_combo_action') = 1,
	'DELETE FROM `mw_character_combo_action` WHERE `type` = 0 AND (`action` BETWEEN 96000 AND 96046 OR `action` BETWEEN 96048 AND 96077)',
	'SELECT ''mw_character_combo_action missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mod_everquest_character_class_spell') = 1,
	'DELETE FROM `mod_everquest_character_class_spell` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077)',
	'SELECT ''mod_everquest_character_class_spell missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mod_everquest_character_class_aura') = 1,
	'DELETE FROM `mod_everquest_character_class_aura` WHERE (`spell` BETWEEN 96000 AND 96046 OR `spell` BETWEEN 96048 AND 96077)',
	'SELECT ''mod_everquest_character_class_aura missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mod_everquest_character_class_action') = 1,
	'DELETE FROM `mod_everquest_character_class_action` WHERE `type` = 0 AND (`action` BETWEEN 96000 AND 96046 OR `action` BETWEEN 96048 AND 96077)',
	'SELECT ''mod_everquest_character_class_action missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mod_rowow_identity_action') = 1,
	'DELETE FROM `mod_rowow_identity_action` WHERE (`action` BETWEEN 96000 AND 96046 OR `action` BETWEEN 96048 AND 96077)',
	'SELECT ''mod_rowow_identity_action missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;

SET @retireSql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mod_cityofheroes_identity_action') = 1,
	'DELETE FROM `mod_cityofheroes_identity_action` WHERE (`action` BETWEEN 96000 AND 96046 OR `action` BETWEEN 96048 AND 96077)',
	'SELECT ''mod_cityofheroes_identity_action missing, skipped'' AS status');
PREPARE retireStatement FROM @retireSql;
EXECUTE retireStatement;
DEALLOCATE PREPARE retireStatement;
