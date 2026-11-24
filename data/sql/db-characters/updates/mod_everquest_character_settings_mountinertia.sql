SET @dbname = DATABASE();

DELIMITER //

CREATE PROCEDURE IF NOT EXISTS `update_mod_everquest_character_settings_mountinertia`()
BEGIN
    IF (SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = @dbname AND TABLE_NAME = 'mod_everquest_character_settings' AND COLUMN_NAME = 'mountInertia') = 0 THEN
        ALTER TABLE `mod_everquest_character_settings` ADD COLUMN `mountInertia` TINYINT(3) UNSIGNED NOT NULL DEFAULT '1' COMMENT 'When 1, the EverQuest horse of this character builds up to speed and casting from its saddle on the move takes no slow; when 0, the horse has full speed from the first step';
        SELECT 'Added mountInertia' AS status;
    ELSE
        SELECT 'mountInertia exists' AS status;
    END IF;
END //

DELIMITER ;

CALL update_mod_everquest_character_settings_mountinertia();
DROP PROCEDURE IF EXISTS update_mod_everquest_character_settings_mountinertia;
