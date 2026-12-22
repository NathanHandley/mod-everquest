-- MW-DEV EQ-GSQL (2026-12-20): was DROP TABLE IF EXISTS + CREATE TABLE.  The updater reruns a file whose bytes change, so any edit wiped
-- this table's player data; a rerun of this file is now a no-op on an existing table.  Never add a DROP or TRUNCATE here (sqldroplint.sh)
CREATE TABLE IF NOT EXISTS `mod_everquest_character_class_action` (
	`guid` INT(10) UNSIGNED NOT NULL DEFAULT '0',
	`eqclass` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`class` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`spec` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`button` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`action` INT(10) UNSIGNED NOT NULL DEFAULT '0',
	`type` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	PRIMARY KEY (`guid`, `eqclass`, `spec`, `button`) USING BTREE,
	INDEX `idx_guidclass` (`guid`, `eqclass`) USING BTREE
);