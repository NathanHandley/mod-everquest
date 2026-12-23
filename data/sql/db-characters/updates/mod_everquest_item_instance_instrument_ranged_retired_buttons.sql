-- MergedWorlds MW-DEV T1174-E (2026-12-22): the action buttons that hold one of EverQuest's 66 retired ranged instruments (DevOps, on a copy of Live: three
-- buttons were gone after the first login).  An item's button holds the item's id, so it has to follow the item, which became the one it was a version of in
-- mod_everquest_item_instance_instrument_ranged_retired.sql (same list).  Item buttons only (type 128): a spell with the same number stays.  Runs before the
-- first login on the new version, since the core drops a button whose item has no template.  Safe to run again
DROP TEMPORARY TABLE IF EXISTS `t1174_retired_button`;
CREATE TEMPORARY TABLE `t1174_retired_button` (`old_entry` int unsigned NOT NULL PRIMARY KEY, `new_entry` int unsigned NOT NULL);
INSERT INTO `t1174_retired_button` (`old_entry`, `new_entry`) VALUES
    (120589, 87079), (120590, 87308), (120591, 89240), (120592, 90516), (120593, 92606), (120594, 92607), (120595, 92610), (120596, 92767),
    (120597, 92946), (120598, 93180), (120599, 93692), (120600, 93718), (120601, 93736), (120602, 93751), (120603, 93798), (120604, 94456),
    (120605, 94556), (120606, 94557), (120607, 94558), (120608, 94630), (120609, 94906), (120610, 94957), (120611, 94958), (120612, 94968),
    (120613, 94969), (120614, 94970), (120615, 95030), (120616, 95050), (120617, 95096), (120618, 95622), (120619, 95623), (120626, 95737),
    (120627, 96327), (120628, 96575), (120629, 96576), (120630, 96577), (120631, 96578), (120632, 96579), (120633, 99803), (120634, 100445),
    (120635, 100968), (120636, 101091), (120637, 101097), (120638, 101351), (120639, 101356), (120640, 103105), (120641, 104695), (120642, 106955),
    (120643, 106957), (120644, 107194), (120645, 107195), (120646, 107222), (120647, 107269), (120648, 107512), (120649, 107513), (120650, 107516),
    (120651, 108145), (120652, 109101), (120653, 109102), (120686, 113685), (120732, 113361), (120740, 113377), (120753, 113801), (120781, 113597),
    (120929, 119380), (120932, 119381);

UPDATE `character_action` a JOIN `t1174_retired_button` r ON r.`old_entry` = a.`action` SET a.`action` = r.`new_entry` WHERE a.`type` = 128;
UPDATE `mod_everquest_character_class_action` a JOIN `t1174_retired_button` r ON r.`old_entry` = a.`action` SET a.`action` = r.`new_entry` WHERE a.`type` = 128;

-- Tables that may not exist when this file runs (the updater orders every file by its bare name)
SET @t1174Sql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'mw_character_combo_action') = 1,
    'UPDATE `mw_character_combo_action` a JOIN `t1174_retired_button` r ON r.`old_entry` = a.`action` SET a.`action` = r.`new_entry` WHERE a.`type` = 128',
    'SELECT ''mw_character_combo_action missing, skipped'' AS status');
PREPARE t1174Statement FROM @t1174Sql;
EXECUTE t1174Statement;
DEALLOCATE PREPARE t1174Statement;

-- The other worlds' bars hold the button as the client sends it: the id, and the type in the highest byte (128 << 24 = 2147483648 for an item)
SET @t1174Sql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'mod_rowow_identity_action') = 1,
    'UPDATE `mod_rowow_identity_action` a JOIN `t1174_retired_button` r ON a.`action` = r.`old_entry` + 2147483648 SET a.`action` = r.`new_entry` + 2147483648',
    'SELECT ''mod_rowow_identity_action missing, skipped'' AS status');
PREPARE t1174Statement FROM @t1174Sql;
EXECUTE t1174Statement;
DEALLOCATE PREPARE t1174Statement;

SET @t1174Sql = IF((SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'mod_cityofheroes_identity_action') = 1,
    'UPDATE `mod_cityofheroes_identity_action` a JOIN `t1174_retired_button` r ON a.`action` = r.`old_entry` + 2147483648 SET a.`action` = r.`new_entry` + 2147483648',
    'SELECT ''mod_cityofheroes_identity_action missing, skipped'' AS status');
PREPARE t1174Statement FROM @t1174Sql;
EXECUTE t1174Statement;
DEALLOCATE PREPARE t1174Statement;

DROP TEMPORARY TABLE `t1174_retired_button`;
