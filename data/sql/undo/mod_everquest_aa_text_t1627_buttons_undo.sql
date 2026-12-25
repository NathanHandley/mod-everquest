-- MergedWorlds 2026-12-25, T1627: takes back db-world/updates/mod_everquest_aa_text_t1627_buttons.sql (the old texts).  Run by hand on the world
-- database, with the server stopped; the updater never reads this folder.
-- It lasts only with a module that no longer has the update file: with the file still there the server applies it again at its next start.
UPDATE `mod_everquest_aa_text` SET `description` = 'Increases the duration of your beneficial spells by 5/15/30%, and the duration of your heal-over-time spells by 3/6/10% with the same healing per tick.' WHERE `aa_id` = 86;
UPDATE `mod_everquest_aa_text` SET `description` = 'Your songs act as if you were 1/2/3 levels higher, though you still cannot sing songs above your own level, and your attack speed is increased by 2/4/6% while a song plays.' WHERE `aa_id` = 225;
UPDATE `mod_everquest_aa_text` SET `description` = 'Removes all negative effects except fear, charm and resurrection effects, and increases your attack speed by 30% for 20 seconds. Reuse: 3 minutes.' WHERE `aa_id` = 233;
UPDATE `mod_everquest_aa_text` SET `description` = 'Reduces the reuse time of your Feign Death by 1/3/5 seconds.' WHERE `aa_id` = 237;
UPDATE `mod_everquest_aa_text` SET `description` = 'Increases the duration of your beneficial spells by 50%, and the duration of your heal-over-time spells by a further 10%.' WHERE `aa_id` = 266;
UPDATE `mod_everquest_aa_text` SET `description` = 'Sends you into a frenzy, increasing your attack speed by 30% and your damage by 10% for 45 seconds. Reuse: 3 minutes.' WHERE `aa_id` = 290;
DELETE FROM `updates` WHERE `name` = 'mod_everquest_aa_text_t1627_buttons.sql';
