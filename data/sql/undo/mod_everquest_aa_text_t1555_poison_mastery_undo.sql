-- MergedWorlds 2026-12-25, T1555: takes back db-world/updates/mod_everquest_aa_text_t1555_poison_mastery.sql (the old text).  Run by hand on the world
-- database, with the server stopped; the updater never reads this folder.
-- It lasts only with a module that no longer has the update file: with the file still there the server applies it again at its next start.
UPDATE `mod_everquest_aa_text` SET `description` = 'Increases the damage of your poisons by 15/30/45%, and reduces the time to apply a poison by 2.5/5/7.5 seconds.' WHERE `aa_id` = 244;
DELETE FROM `updates` WHERE `name` = 'mod_everquest_aa_text_t1555_poison_mastery.sql';
