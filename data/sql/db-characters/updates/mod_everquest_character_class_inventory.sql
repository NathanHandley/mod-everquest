-- MW-DEV EQ-GSQL (2026-12-20): was DROP TABLE IF EXISTS + CREATE TABLE.  The updater reruns a file whose bytes change, so any edit wiped
-- this table's player data; a rerun of this file is now a no-op on an existing table.  Never add a DROP or TRUNCATE here (sqldroplint.sh)
CREATE TABLE IF NOT EXISTS `mod_everquest_character_class_inventory` (
	`guid` INT(10) UNSIGNED NOT NULL DEFAULT '0' COMMENT 'Global Unique Identifier',
	`class` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`eqclass` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`bag` INT(10) UNSIGNED NOT NULL DEFAULT '0',
	`slot` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`item` INT(10) UNSIGNED NOT NULL DEFAULT '0' COMMENT 'Item Global Unique Identifier',
	PRIMARY KEY (`item`) USING BTREE,
	UNIQUE INDEX `guid` (`guid`, `eqclass`, `bag`, `slot`) USING BTREE,
	INDEX `idx_guid` (`guid`) USING BTREE,
	INDEX `idx_guidclass` (`guid`, `eqclass`) USING BTREE
);