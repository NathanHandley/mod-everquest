-- MergedWorlds 2026-12-24, T1462: 74 EverQuest book pages kept their source file's quoting: a pair of quotes around the whole page, and every quote inside
-- doubled.  The pair goes first, then each doubled quote becomes one, as the converter now writes them.  A page without both is left alone, so a second run
-- changes nothing.  Warcraft has pages that rightly begin and end with a quote; the list holds none of them.
UPDATE `page_text` SET `Text` = REPLACE(SUBSTRING(`Text`, 2, CHAR_LENGTH(`Text`) - 2), '""', '"')
WHERE `Text` LIKE '"%"' AND INSTR(`Text`, '""') > 0 AND `ID` IN (
3806, 3863, 3865, 3866, 3867, 3869, 3895, 3912, 3926, 3927, 4048, 4049, 4097, 4098, 4106, 4110, 4111, 4112, 4140, 4142, 4150, 4152, 4171,
4176, 4200, 4202, 4211, 4224, 4283, 4300, 4301, 4306, 4307, 4308, 4309, 4310, 4311, 4312, 4313, 4315, 4316, 4317, 4324, 4325, 4326, 4337,
4355, 4370, 4373, 4392, 4395, 4478, 4479, 4480, 4481, 4482, 4497, 4499, 4547, 4594, 4607, 4613, 4620, 4645, 4648, 4652, 4654, 4655, 4666,
4670, 4738, 4739, 4764, 4765
);

-- The same in the line five goblins of Norrath say when they die
UPDATE `mod_everquest_creature_emote` SET `EmoteText` = 'Flarglegrump ak murgledoo!  That is Goblin for ''I hate you!'''
WHERE `EmoteText` = '''Flarglegrump ak murgledoo!  That is Goblin for ''''I hate you!''''''';
