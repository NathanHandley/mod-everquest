-- T1627: Frenzied Burnout no longer gives attack power, armor or strength but 60 % more damage, so it has nothing in common any more with the pet buffs
-- it shared these stacking groups with.  Left in them, it would take those buffs off the pet.
-- 1500 to 1999 are the converter's stacking groups for EverQuest's spells, whose numbers can change with a conversion
DELETE FROM `spell_group` WHERE `spell_id` IN (103435, -103435) AND `id` BETWEEN 1500 AND 1999;
