-- MergedWorlds 2026-11-30: five Akhevan Warders in Vex Thal changed rank from raid mini boss to normal, so a client's cached copy of them
-- is out of date.  A higher cache number makes every client ask for its creatures and items again (worldserver.conf ClientCacheVersion = 0 reads it here).
UPDATE `version` SET `cache_id` = 19 WHERE `cache_id` < 19;
