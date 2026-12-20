-- MW-DEV EQ-GSQL (2026-12-20): was DROP TABLE IF EXISTS + CREATE TABLE.  The updater reruns a file whose bytes change, so any edit wiped
-- this table's player data; a rerun of this file is now a no-op on an existing table.  Never add a DROP or TRUNCATE here (sqldroplint.sh)
CREATE TABLE IF NOT EXISTS `mod_everquest_character_class_queststatus` (
	`guid` INT(10) UNSIGNED NOT NULL DEFAULT '0',
	`eqclass` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`quest` INT(10) UNSIGNED NOT NULL DEFAULT '0',
	`status` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`explored` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`timer` INT(10) UNSIGNED NOT NULL DEFAULT '0',
	`mobcount1` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`mobcount2` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`mobcount3` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`mobcount4` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`itemcount1` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`itemcount2` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`itemcount3` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`itemcount4` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`itemcount5` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`itemcount6` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	`playercount` SMALLINT(5) UNSIGNED NOT NULL DEFAULT '0',
	PRIMARY KEY (`guid`, `eqclass`, `quest`) USING BTREE,
	INDEX `idx_guidclass` (`guid`, `eqclass`) USING BTREE,
	INDEX `idx_guid` (`guid`) USING BTREE
);






