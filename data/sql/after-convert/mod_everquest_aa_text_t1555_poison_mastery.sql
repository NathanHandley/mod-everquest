-- MergedWorlds 2026-12-25, T1555: Poison Mastery (244) works, and its text says what it does: its time is a share, as our poisons take 4 seconds and not 10.
-- The text is the one the game's window and the website show.  No tree changes, so nobody's abilities are reset.  The file may run twice, and changes
-- nothing on data converted with the new text.
-- The way back: data/sql/undo/mod_everquest_aa_text_t1555_poison_mastery_undo.sql, by hand only.
UPDATE `mod_everquest_aa_text` SET `description` = 'Your EverQuest poisons do 15/30/45% more damage, and you apply them 25/50/75% faster. Other games'' poisons are not affected.' WHERE `aa_id` = 244;
