-- MergedWorlds 2026-12-25, T1555: Pet Discipline (288) works, and its text says what it does.
-- The text is the one the game's window and the website show.  No tree changes, so nobody's abilities are reset.  The file may run twice, and changes
-- nothing on data converted with the new text.
-- The way back: data/sql/undo/mod_everquest_aa_text_t1555_pet_discipline_undo.sql, by hand only.
UPDATE `mod_everquest_aa_text` SET `description` = 'Adds the command /pet hold: all your pets stop fighting and stay out of fights, even when they are hit, until your next attack order. /pethold does the same.' WHERE `aa_id` = 288;
