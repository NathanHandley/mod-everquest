-- MergedWorlds 2026-11-29: 84 EverQuest items changed from Miscellaneous armor to Cloth or Leather, so a client's cached copy of them
-- is out of date.  A higher cache number makes every client ask for its items again (worldserver.conf ClientCacheVersion = 0 reads it here).
UPDATE `version` SET `cache_id` = 18 WHERE `cache_id` < 18;
