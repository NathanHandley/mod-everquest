-- MergedWorlds 2026-12-24, T1462: 74 EverQuest book pages changed (mod_everquest_book_quotes_20261224.sql).  With a higher cache number every client asks
-- for its saved pages, creatures, items and quests again (worldserver.conf ClientCacheVersion = 0 reads it here), also one that saved the old text late.
UPDATE `version` SET `cache_id` = 22 WHERE `cache_id` < 22;
