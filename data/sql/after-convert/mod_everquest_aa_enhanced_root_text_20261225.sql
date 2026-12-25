-- MergedWorlds 2026-12-25, T1555: Enhanced Root (144) does what its text says (the module reads its SPA 244), and the text says which roots it means.
-- The text is the one the game's window and the website show.  No tree changes, so nobody's abilities are reset.  The file may run twice, and changes
-- nothing on data converted with the new text.
-- The way back: data/sql/undo/mod_everquest_aa_enhanced_root_text_20261225_undo.sql, by hand only.
UPDATE `mod_everquest_aa_text` SET `description` = 'Your EverQuest roots on creatures hold against twice as much spell and ability damage before they break. Other games'' roots are not affected.' WHERE `aa_id` = 144;
