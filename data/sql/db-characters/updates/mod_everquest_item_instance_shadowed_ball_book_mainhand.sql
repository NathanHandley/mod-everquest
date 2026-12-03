-- MergedWorlds 2026-12-03: an item no EverQuest class can use is no longer wearable, so Shadowed Ball (92910) and Shadowed Book (92911)
-- lose their main hand versions (120413 and 120414).  The core deletes an owned item whose entry is unknown when its owner logs in, so
-- the copies of those versions become the items that remain.  A copy that was held is mailed to its owner at login by the core.
UPDATE `item_instance` SET `itemEntry` = 92910 WHERE `itemEntry` = 120413;
UPDATE `item_instance` SET `itemEntry` = 92911 WHERE `itemEntry` = 120414;

-- The remaining items are not wearable, so they have no appearance to keep
DELETE FROM `custom_unlocked_appearances` WHERE `item_template_id` IN (120413, 120414);
