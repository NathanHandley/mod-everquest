-- MergedWorlds 2026-11-29: these EverQuest bracelets, crowns, veils, masks and the like converted as Miscellaneous armor, which has no
-- durability.  They're now worn armor (cloth, Band of Tunare leather) that wears out, so a copy a character already held would load at 0
-- durability, broken.  1000 is above any of their maximums, and the core brings it down to the item's maximum when it loads the item.
UPDATE `item_instance` SET `durability` = 1000 WHERE `durability` = 0 AND `itemEntry` IN (
    90777, 90794, 90795, 90796, 90799, 92509, 92514, 95123, 95812, 96362, 96363, 96369,
    96372, 96378, 96379, 96385, 96388, 96406, 96407, 96410, 96411, 96422, 96423, 96426,
    96427, 96441, 96444, 96446, 96447, 96453, 96456, 96466, 96467, 98171, 98173, 98182,
    98188, 98198, 98200, 98211, 98217, 98249, 98251, 98255, 98257, 98277, 98279, 98284,
    98286, 98312, 98315, 98318, 98319, 98327, 98332, 98348, 98349, 98390, 101037, 101101,
    101102, 101108, 101111, 101113, 101114, 101125, 101126, 101133, 101134, 108835, 108836, 108841,
    108842, 108849, 108850, 108877, 108878, 108883, 108884, 108900, 108904, 119058, 119059, 119060);
