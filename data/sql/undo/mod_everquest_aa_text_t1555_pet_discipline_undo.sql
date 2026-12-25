-- MergedWorlds 2026-12-25, T1555: takes back db-world/updates/mod_everquest_aa_text_t1555_pet_discipline.sql (the old text).  Run by hand on the world
-- database, with the server stopped; the updater never reads this folder.
-- It lasts only with a module that no longer has the update file: with the file still there the server applies it again at its next start.
UPDATE `mod_everquest_aa_text` SET `description` = 'This ability will allow you to give your pet a ''hold'' command until explicitly told to attack. Usage: /pet hold.' WHERE `aa_id` = 288;
DELETE FROM `updates` WHERE `name` = 'mod_everquest_aa_text_t1555_pet_discipline.sql';
