-- T1627: Divine Stun's slow counts as Warcraft's own attack speed debuffs do (Thunder Clap, Frost Fever): only the strongest of them has an effect
DELETE FROM `spell_group` WHERE `id` = 1059 AND `spell_id` = 103454;
INSERT INTO `spell_group` (`id`, `spell_id`) VALUES
(1059, 103454);
