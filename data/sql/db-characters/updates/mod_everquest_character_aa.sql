-- MergedWorlds: EverQuest Alternate Advancement (research 34 Revisions 2 and 3), the state of each EverQuest class record.  Additive only: made
-- when missing, never altered or dropped by this file, no row written.  A row is made by the first level-point sync (D1853, D1858).
-- Unspent points are never stored: level_points + aa_points + gm_points - (rank rows of this record).  Every rank costs 1 (D1850).
CREATE TABLE IF NOT EXISTS `mod_everquest_character_aa` (
  `guid`            INT UNSIGNED      NOT NULL COMMENT 'Character',
  `class_key`       INT UNSIGNED      NOT NULL COMMENT 'Class key of the Norrath (world 5) class: the class id; no mw_character_class row needed (a Bonus, D1999)',
  `eqclass`         TINYINT UNSIGNED  NOT NULL COMMENT 'EverQuest class id 1-15',
  `level_seen`      TINYINT UNSIGNED  NOT NULL DEFAULT 1 COMMENT 'Highest level already counted: high-water of max(level, peak_level) (D1852)',
  `level_points`    SMALLINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'Points paid for levels (D1852, D1858)',
  `aa_points`       INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT 'Points from AA levels past the top level (D1854)',
  `aa_xp`           INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT 'Experience toward the next AA point past the top (raw)',
  `gm_points`       INT               NOT NULL DEFAULT 0 COMMENT 'Points given or taken by .eqaa grant (audit)',
  `reset_cost`      INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT 'Copper paid at the last paid reset (D1862; the talent reset keeps the same pair)',
  `reset_time`      INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT 'Unix time of the last paid reset (D1862)',
  `reset_count`     SMALLINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'Paid resets done (audit)',
  `catalog_version` INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT 'Catalog checksum the ranks were last checked against (D1863)',
  `tree_version`    INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT 'Checksum of this class''s tree layout the ranks were bought under (D1983)',
  `flags`           INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '1 first-login level grant done (D1858), others reserved',
  PRIMARY KEY (`guid`, `class_key`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='EverQuest AA: state per class record';
