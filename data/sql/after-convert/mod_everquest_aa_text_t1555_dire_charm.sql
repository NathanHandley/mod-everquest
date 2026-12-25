-- MergedWorlds 2026-12-25, T1555: Dire Charm (145) works, and its text says how long it lasts and whom it never works on.
-- The text is the one the game's window and the website show.  No tree changes, so nobody's abilities are reset.  The file may run twice, and changes
-- nothing on data converted with the new text.
-- The way back: data/sql/undo/mod_everquest_aa_text_t1555_dire_charm_undo.sql, by hand only.
UPDATE `mod_everquest_aa_text` SET `description` = 'Charms a creature up to level 68 until you log out or change maps. It doesn''t work on bosses, rare creatures, quest givers, traders or guards. Enchanters can charm any creature, Druids animals only, Necromancers undead only. It doesn''t work in City of Heroes zones. Reuse: 10 minutes.' WHERE `aa_id` = 145;
