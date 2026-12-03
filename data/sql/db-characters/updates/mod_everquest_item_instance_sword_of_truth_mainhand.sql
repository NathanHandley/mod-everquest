-- MergedWorlds 2026-12-02: Sword of Truth converted with no weapon damage, so it was a held item (119017) with a separate main hand
-- version (120836).  It is now a main hand weapon, and 120836 is no longer generated.  The core deletes an owned item whose entry is
-- unknown when its owner logs in, so the copies of 120836 become the item that remains.
UPDATE `item_instance` SET `itemEntry` = 119017 WHERE `itemEntry` = 120836;

-- As a held item it had no durability, and as a weapon it does, so a copy a character already held would load at 0 durability, broken.
-- The same goes for Longbow of the Stormcaller (119370), which got its weapon damage back in the same change.  1000 is above their
-- maximums (75 and 65), and the core brings it down to the item's maximum when it loads the item.
UPDATE `item_instance` SET `durability` = 1000 WHERE `durability` = 0 AND `itemEntry` IN (119017, 119370);

-- The transmogrification appearances an account has unlocked go by item entry too (key: account, entry).  An account that has only
-- the main hand version's keeps it as the remaining item's, and one that has both loses the row that no longer names an item.
UPDATE IGNORE `custom_unlocked_appearances` SET `item_template_id` = 119017 WHERE `item_template_id` = 120836;
DELETE FROM `custom_unlocked_appearances` WHERE `item_template_id` = 120836;
