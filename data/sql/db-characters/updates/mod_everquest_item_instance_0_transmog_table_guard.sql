-- MergedWorlds 66f (research 20 section 2.3 row 8; golive 2.3; Integrator ruling Q1 = A, 2026-12-16): mod_everquest_item_instance_shadowed_ball_book_mainhand.sql
-- and mod_everquest_item_instance_sword_of_truth_mainhand.sql (both applied on Live, never edited: lanes README "never edit an applied update file",
-- TODO T263/T697) write mod-transmog's `custom_unlocked_appearances`.  A characters database that never had mod-transmog (a new realm, a lab
-- database) has no such table, so the updater would stop at them.  This file sorts before both (the updater orders every update file by its bare
-- name) and makes an empty table with mod-transmog's own definition where none exists.  Where the table exists (Live, every env built from Live) it
-- does nothing.  Safe to run again.  The table is an orphan once the core transmog replaces mod-transmog: research 20 section 9 reads it once
CREATE TABLE IF NOT EXISTS `custom_unlocked_appearances` (
  `account_id` int unsigned NOT NULL,
  `item_template_id` mediumint unsigned NOT NULL DEFAULT '0',
  PRIMARY KEY (`account_id`,`item_template_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb3;
