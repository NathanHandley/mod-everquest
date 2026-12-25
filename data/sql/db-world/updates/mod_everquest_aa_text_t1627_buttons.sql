-- MergedWorlds 2026-12-25, T1627: six abilities whose text changes with the repair of the buttons: Spell Casting Reinforcement (86) and its Mastery (266),
-- Jam Fest (225), Purify Body (233), Rapid Feign (237; only its text was wrong) and Frenzy of Spirit (290).
-- The text is the one the game's window and the website show.  No tree changes, so nobody's abilities are reset.  The file may run twice, and changes
-- nothing on data converted with the new text.
-- The way back: data/sql/undo/mod_everquest_aa_text_t1627_buttons_undo.sql, by hand only.
UPDATE `mod_everquest_aa_text` SET `description` = 'Increases the duration of your beneficial spells by 5/15/30%. Your heal-over-time spells last 3/6/10% longer and heal that much more in all.' WHERE `aa_id` = 86;
UPDATE `mod_everquest_aa_text` SET `description` = 'Your songs act as if you were 1/2/3 levels higher, though you still cannot sing songs above your own level, and your attack speed is increased by 2/4/6% while a song plays, on top of other haste. Only the strongest such bonus counts, so a song that gives one does not add to it.' WHERE `aa_id` = 225;
UPDATE `mod_everquest_aa_text` SET `description` = 'Removes all negative effects except fear, charm and resurrection effects, and increases your attack speed by 25% for 20 seconds, on top of other haste. Only the strongest such bonus counts, so a bard song that gives one does not add to it. Reuse: 3 minutes.' WHERE `aa_id` = 233;
UPDATE `mod_everquest_aa_text` SET `description` = 'Reduces the reuse time of your Feign Death by 10/25/50%.' WHERE `aa_id` = 237;
UPDATE `mod_everquest_aa_text` SET `description` = 'Increases the duration of your beneficial spells by 50%. Your heal-over-time spells last 10% longer in all and heal that much more.' WHERE `aa_id` = 266;
UPDATE `mod_everquest_aa_text` SET `description` = 'Sends you into a frenzy, increasing your damage by 10% and your attack speed by 25% for 45 seconds, on top of other haste. Only the strongest such bonus counts, so a bard song that gives one does not add to it. Reuse: 3 minutes.' WHERE `aa_id` = 290;
