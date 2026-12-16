SET @dbname = DATABASE();

DELIMITER //

CREATE PROCEDURE IF NOT EXISTS `update_mod_everquest_character_settings_eqstartclass`()
BEGIN
    IF (SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mod_everquest_character_settings' AND COLUMN_NAME = 'eqStartClass') = 0 THEN
        ALTER TABLE `mod_everquest_character_settings` ADD COLUMN `eqStartClass` TINYINT(3) UNSIGNED NOT NULL DEFAULT '0' COMMENT 'The EQ class the character was created with through the core create block (research 18 chunk 18.5), the class of its start row (eqRace, eqStartClass, eqStartChoice).  0 means the start goes by the class map base class of the class byte, as for every character made before';
        SELECT 'Added eqStartClass' AS status;
    ELSE
        SELECT 'eqStartClass exists' AS status;
    END IF;
END //

DELIMITER ;

CALL update_mod_everquest_character_settings_eqstartclass();
DROP PROCEDURE IF EXISTS update_mod_everquest_character_settings_eqstartclass;
