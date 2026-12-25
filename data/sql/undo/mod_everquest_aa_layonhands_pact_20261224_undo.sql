-- MergedWorlds 2026-12-24, T1555: takes back db-world/updates/mod_everquest_aa_layonhands_pact_20261224.sql.  Run by hand on the world database, with the
-- server stopped; the updater never reads this folder.  Both abilities can then be bought again and do nothing, and nobody loses one.
-- It lasts only with a module that no longer has the update file: with the file still there the server applies it again at its next start.
DELETE FROM `mod_everquest_aa_effect` WHERE (`aa_id` = 182 AND `spa` IN (1002, 1003)) OR (`aa_id` = 189 AND `spa` = 1001);
DELETE FROM `updates` WHERE `name` = 'mod_everquest_aa_layonhands_pact_20261224.sql';
