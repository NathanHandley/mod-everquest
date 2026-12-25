-- MergedWorlds 2026-12-25, T1555: takes back db-world/updates/mod_everquest_aa_enhanced_root_text_20261225.sql (the old text).  Run by hand on the world
-- database, with the server stopped; the updater never reads this folder.
-- It lasts only with a module that no longer has the update file: with the file still there the server applies it again at its next start.
UPDATE `mod_everquest_aa_text` SET `description` = 'This ability reduces the chance that a rooted NPC will be freed by your damage spells by 50 percent.' WHERE `aa_id` = 144;
DELETE FROM `updates` WHERE `name` = 'mod_everquest_aa_enhanced_root_text_20261225.sql';
