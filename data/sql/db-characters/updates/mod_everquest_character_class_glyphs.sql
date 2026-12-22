-- MW-DEV EQ-GSQL (2026-12-20): was DROP TABLE IF EXISTS + CREATE TABLE.  The updater reruns a file whose bytes change, so any edit wiped
-- this table's player data; a rerun of this file is now a no-op on an existing table.  Never add a DROP or TRUNCATE here (sqldroplint.sh)
CREATE TABLE IF NOT EXISTS `mod_everquest_character_class_glyphs` (
	`guid` INT(10) UNSIGNED NOT NULL,
	`class` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`eqclass` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`talentGroup` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0',
	`glyph1` SMALLINT(5) UNSIGNED NULL DEFAULT '0',
	`glyph2` SMALLINT(5) UNSIGNED NULL DEFAULT '0',
	`glyph3` SMALLINT(5) UNSIGNED NULL DEFAULT '0',
	`glyph4` SMALLINT(5) UNSIGNED NULL DEFAULT '0',
	`glyph5` SMALLINT(5) UNSIGNED NULL DEFAULT '0',
	`glyph6` SMALLINT(5) UNSIGNED NULL DEFAULT '0',
	PRIMARY KEY (`guid`, `eqclass`, `talentGroup`) USING BTREE,
	INDEX `idx_guidclass` (`guid`, `eqclass`) USING BTREE
);