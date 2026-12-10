-- One row per rank bought, in order, with the level it was bought at (ask 13's record).  The held rank of an ability is its highest row.
-- Each row is one point (D1850): a refund or a reset gives back one point per row removed.
CREATE TABLE IF NOT EXISTS `mod_everquest_character_aa_rank` (
  `guid`        INT UNSIGNED      NOT NULL COMMENT 'Character',
  `class_key`   INT UNSIGNED      NOT NULL,
  `aa_id`       SMALLINT UNSIGNED NOT NULL COMMENT 'mod_everquest_aa.id (TAKP skill_id)',
  `rank`        TINYINT UNSIGNED  NOT NULL COMMENT '1 = first rank',
  `seq`         INT UNSIGNED      NOT NULL COMMENT 'Order bought within the class, rising',
  `level_taken` TINYINT UNSIGNED  NOT NULL COMMENT 'The class''s played level when bought',
  `taken_at`    INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT 'Unix time',
  PRIMARY KEY (`guid`, `class_key`, `aa_id`, `rank`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci COMMENT='EverQuest AA: ranks bought';
