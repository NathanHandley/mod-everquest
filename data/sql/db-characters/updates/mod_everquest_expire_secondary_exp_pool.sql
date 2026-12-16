-- D16 (Nathan 2026-12-15, round 32): the retired Secondary experience pool expires wholly, unspent.  Every balance goes to 0.
-- The column stays: the module still writes it (as 0) in its settings rows, and a rollback reads it.  Idempotent
UPDATE `mod_everquest_character_settings` SET `secondaryExpPool` = 0 WHERE `secondaryExpPool` <> 0;
