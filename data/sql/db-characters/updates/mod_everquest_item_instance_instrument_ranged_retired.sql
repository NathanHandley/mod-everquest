-- MergedWorlds MW-DEV T1174-E (2026-12-22): EverQuest's instruments have a class place of their own (equipment group 22, the Bard's), so their ranged
-- versions are no longer generated.  Each copy becomes the item it was a version of: for a clickable instrument (113361, 113377, 113597, 113685,
-- 113801) that is its worn form, not the container that carries the item's first id.  Every store holds an item's guid, so the one update of
-- item_instance reaches all of them (bags, banks, mail, auctions, class sets, the other games' put-away items).  A copy that was worn in a ranged
-- place is moved by the core when its owner's equipment loads: to the Bard's Instrument place, else to the bags or the mail.
-- The ids stay reserved (ItemTemplates.csv, wowid_ranged).  Neither form has durability or a bag family.  Safe to run again
DROP TEMPORARY TABLE IF EXISTS `t1174_retired`;
CREATE TEMPORARY TABLE `t1174_retired` (`old_entry` int unsigned NOT NULL PRIMARY KEY, `new_entry` int unsigned NOT NULL);
INSERT INTO `t1174_retired` (`old_entry`, `new_entry`) VALUES
    (120589, 87079), (120590, 87308), (120591, 89240), (120592, 90516), (120593, 92606), (120594, 92607), (120595, 92610), (120596, 92767),
    (120597, 92946), (120598, 93180), (120599, 93692), (120600, 93718), (120601, 93736), (120602, 93751), (120603, 93798), (120604, 94456),
    (120605, 94556), (120606, 94557), (120607, 94558), (120608, 94630), (120609, 94906), (120610, 94957), (120611, 94958), (120612, 94968),
    (120613, 94969), (120614, 94970), (120615, 95030), (120616, 95050), (120617, 95096), (120618, 95622), (120619, 95623), (120626, 95737),
    (120627, 96327), (120628, 96575), (120629, 96576), (120630, 96577), (120631, 96578), (120632, 96579), (120633, 99803), (120634, 100445),
    (120635, 100968), (120636, 101091), (120637, 101097), (120638, 101351), (120639, 101356), (120640, 103105), (120641, 104695), (120642, 106955),
    (120643, 106957), (120644, 107194), (120645, 107195), (120646, 107222), (120647, 107269), (120648, 107512), (120649, 107513), (120650, 107516),
    (120651, 108145), (120652, 109101), (120653, 109102), (120686, 113685), (120732, 113361), (120740, 113377), (120753, 113801), (120781, 113597),
    (120929, 119380), (120932, 119381), (120935, 119386);

UPDATE `item_instance` i JOIN `t1174_retired` r ON r.`old_entry` = i.`itemEntry` SET i.`itemEntry` = r.`new_entry`;

-- The tables that name an entry.  Where the new entry has a row already, the old one goes
UPDATE `character_gifts` g JOIN `t1174_retired` r ON r.`old_entry` = g.`entry` SET g.`entry` = r.`new_entry`;
UPDATE `recovery_item` d JOIN `t1174_retired` r ON r.`old_entry` = d.`ItemEntry` SET d.`ItemEntry` = r.`new_entry`;
UPDATE IGNORE `mod_everquest_character_item_enchant_memory` e JOIN `t1174_retired` r ON r.`old_entry` = e.`itemEntry` SET e.`itemEntry` = r.`new_entry`;
DELETE e FROM `mod_everquest_character_item_enchant_memory` e JOIN `t1174_retired` r ON r.`old_entry` = e.`itemEntry`;
UPDATE IGNORE `mw_character_appearance_learned` a JOIN `t1174_retired` r ON r.`old_entry` = a.`item` SET a.`item` = r.`new_entry`;
DELETE a FROM `mw_character_appearance_learned` a JOIN `t1174_retired` r ON r.`old_entry` = a.`item`;
UPDATE IGNORE `custom_unlocked_appearances` u JOIN `t1174_retired` r ON r.`old_entry` = u.`item_template_id` SET u.`item_template_id` = r.`new_entry`;
DELETE u FROM `custom_unlocked_appearances` u JOIN `t1174_retired` r ON r.`old_entry` = u.`item_template_id`;

-- A look set on the ranged slot: a held item's look does not fit there, so the slot shows its own item again
DELETE a FROM `mw_character_appearance_applied` a JOIN `t1174_retired` r ON r.`old_entry` = a.`item`;
DELETE o FROM `mw_character_outfit_slot` o JOIN `t1174_retired` r ON r.`old_entry` = o.`item`;

DROP TEMPORARY TABLE `t1174_retired`;
