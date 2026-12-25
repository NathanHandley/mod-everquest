-- MergedWorlds 2026-12-25, T1555: takes back db-world/updates/mod_everquest_aa_text_t1555_dire_charm.sql (the old text).  Run by hand on the world
-- database, with the server stopped; the updater never reads this folder.
-- It lasts only with a module that no longer has the update file: with the file still there the server applies it again at its next start.
UPDATE `mod_everquest_aa_text` SET `description` = 'Permanently charms a creature up to level 68 that is not a boss. Enchanters can charm any creature, Druids animals only, Necromancers undead only. Reuse: 10 minutes.' WHERE `aa_id` = 145;
DELETE FROM `updates` WHERE `name` = 'mod_everquest_aa_text_t1555_dire_charm.sql';
