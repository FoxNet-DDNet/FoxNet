/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
// FoxNet modifications: Copyright (C) 2025-2026 qxdFox, AGPL-3.0-or-later

// This file can be included several times.

#ifndef MACRO_CONFIG_INT
#error "The config macros must be defined"
// This helps IDEs properly syntax highlight the uses of the macro below.
#define MACRO_CONFIG_INT(Name, ScriptName, Def, Min, Max, Save, Desc)
#define MACRO_CONFIG_INT64(Name, ScriptName, Def, Min, Max, Save, Desc)
#define MACRO_CONFIG_COL(Name, ScriptName, Def, Save, Desc)
#define MACRO_CONFIG_STR(Name, ScriptName, Len, Def, Save, Desc)
#endif

MACRO_CONFIG_INT(FoxExampleInt, fox_example_int, 2, 0, 100, CFGFLAG_SERVER, "Example integer config variable")
MACRO_CONFIG_STR(FoxExampleStr, fox_example_str, 100, "FoxNet", CFGFLAG_SERVER, "Example string config variable")

MACRO_CONFIG_INT(SvFoxNetType, sv_foxnet_type, 0, 0, 1, CFGFLAG_SERVER, "0=Gores | 1=Hide&Seek")

MACRO_CONFIG_INT(SvRandomMapVoteOnStart, sv_random_map_vote_on_start, 0, 0, 1, CFGFLAG_SERVER, "Call a random map vote on server startup")
MACRO_CONFIG_INT(SvJoinVoteKickDelay, sv_join_vote_kick_delay, 300, 0, 9999, CFGFLAG_SERVER, "Add a delay before recently joined players can call or participate in a kick/spec vote (in seconds, at least sv_join_vote_delay)")
MACRO_CONFIG_INT(SvVoteSkipPrefix, sv_vote_skip_prefix, 1, 0, 1, CFGFLAG_SERVER, "Skips Prefixes for the vote message when calling a vote")
MACRO_CONFIG_INT(SvVoteVetoRequireRace, sv_vote_veto_require_race, 1, 0, 1, CFGFLAG_SERVER, "Only grant veto rights for a long active race, ignoring time spent connected (see sv_vote_veto_time)")
MACRO_CONFIG_INT(SvVoteVetoMapOnly, sv_vote_veto_map_only, 0, 0, 1, CFGFLAG_SERVER, "Only allow votes that change the current map to be vetoed (see sv_vote_veto_time)")
MACRO_CONFIG_INT(SvVoteVetoActiveTime, sv_vote_veto_active_time, 5, 0, 1000, CFGFLAG_SERVER, "Minutes of active playtime that grant veto rights against votes called by newcomers (0 = disabled)")
MACRO_CONFIG_INT(SvVoteVetoNewcomerTime, sv_vote_veto_newcomer_time, 10, 0, 1000, CFGFLAG_SERVER, "Vote callers with less active playtime than this (minutes) count as newcomers (see sv_vote_veto_active_time)")
MACRO_CONFIG_INT(SvVoteVetoIdleTime, sv_vote_veto_idle_time, 30, 1, 9999, CFGFLAG_SERVER, "Seconds without input after which a player stops gaining active playtime and loses newcomer veto rights")

MACRO_CONFIG_INT(SvCustomVoteMenu, sv_custom_vote_menu, 1, 0, 1, CFGFLAG_SERVER, "Whether to use the custom vote menu or just show votes")

MACRO_CONFIG_INT(SvTeamCaptain, sv_team_captain, 1, 0, 1, CFGFLAG_SERVER, "Whether teams can have a captain who controls the team settings (/teamcaptain)")

// Accounts & Currency
MACRO_CONFIG_INT(SvAccounts, sv_accounts, 0, 0, 1, CFGFLAG_SERVER, "Enable player accounts")
MACRO_CONFIG_INT(SvAccountsForced, sv_accounts_forced, 0, 0, 1, CFGFLAG_SERVER, "Whether an account is necessary to play or not")
MACRO_CONFIG_INT(SvAccountsForcedMinPlaytime, sv_accounts_forced_min_playtime, 0, 0, 2097152, CFGFLAG_SERVER, "Minimum account playtime in minutes needed to play when accounts are forced (0 = disabled)")
MACRO_CONFIG_INT(SvAccountsAllowRegister, sv_accounts_allow_register, 1, 0, 1, CFGFLAG_SERVER, "Whether to allow new account registrations")
MACRO_CONFIG_INT(SvAccountsMaxLoginAttempts, sv_accounts_max_login_attempts, 5, 1, 10, CFGFLAG_SERVER, "Maximum number of login attempts before a ban")
MACRO_CONFIG_INT(SvAccountsMaxRegister, sv_accounts_max_register, 2, 1, 10, CFGFLAG_SERVER, "Maximum number of accounts that can be registered per IP address")
MACRO_CONFIG_STR(SvAccountsInstance, sv_accounts_instance, 16, "", CFGFLAG_SERVER, "Unique account instance/region identifier for shared databases (e.g. eu-1, us-1)")

MACRO_CONFIG_INT(SvLevelUpMoney, sv_levelup_money, 1000, 0, 5000, CFGFLAG_SERVER, "Minimum money a player gets for a level up, scales with the XP the level needed")
MACRO_CONFIG_INT64(SvMaxBet, sv_max_bet, 0, 0, 9223372036854775807, CFGFLAG_SERVER, "Largest wager allowed in a gambling zone (0 = no limit)")

// /pay
MACRO_CONFIG_INT(SvPayCooldown, sv_pay_cooldown, 300, 0, 86400, CFGFLAG_SERVER, "Seconds a player must wait between transactions, kept per account in the database")
MACRO_CONFIG_INT(SvPayMinLevel, sv_pay_min_level, 10, 0, 1000, CFGFLAG_SERVER, "Level needed before a player may transfer money")

// Daily login rewards
MACRO_CONFIG_INT(SvDailyReward, sv_daily_reward, 1, 0, 1, CFGFLAG_SERVER, "Mail a login reward once per day, growing with the login streak")
MACRO_CONFIG_INT(SvDailyRewardResetHour, sv_daily_reward_reset_hour, 0, 0, 23, CFGFLAG_SERVER, "Hour in UTC at which the daily reward resets")
MACRO_CONFIG_INT(SvDailyRewardMaxDays, sv_daily_reward_max_days, 30, 1, 365, CFGFLAG_SERVER, "Streak day at which the reward stops growing")
MACRO_CONFIG_INT64(SvDailyRewardMoney, sv_daily_reward_money, 500, 0, 9223372036854775807, CFGFLAG_SERVER, "Money the first day of a streak pays")
MACRO_CONFIG_INT64(SvDailyRewardMoneyStep, sv_daily_reward_money_step, 50, 0, 9223372036854775807, CFGFLAG_SERVER, "Extra money per streak day past the first")
// Keep these small, a level costs at most NeededXP() = 500 and playtime pays 1 XP per minute
MACRO_CONFIG_INT64(SvDailyRewardXp, sv_daily_reward_xp, 10, 0, 9223372036854775807, CFGFLAG_SERVER, "XP the first day of a streak pays")
MACRO_CONFIG_INT64(SvDailyRewardXpStep, sv_daily_reward_xp_step, 2, 0, 9223372036854775807, CFGFLAG_SERVER, "Extra XP per streak day past the first")
// Streak days 7, 30, 100 and 365 also roll random items, see CAccounts::SendDailyRewardMail

// Daily quests, reset with sv_daily_reward_reset_hour
MACRO_CONFIG_INT(SvDailyQuests, sv_daily_quests, 1, 0, 1, CFGFLAG_SERVER, "Hand out three daily quests, the same for every player")
MACRO_CONFIG_STR(SvDailyQuestsSalt, sv_daily_quests_salt, 64, "", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, "Secret mixed into the daily quest roll, must match on every server sharing the database")
// These change the roll too, keep them the same on every server sharing the database
MACRO_CONFIG_INT(SvDailyQuestsRoulette, sv_daily_quests_roulette, 0, 0, 1, CFGFLAG_SERVER, "Allow daily quests for winning at roulette")
MACRO_CONFIG_INT(SvDailyQuestsMoneyWheel, sv_daily_quests_money_wheel, 0, 0, 1, CFGFLAG_SERVER, "Allow daily quests for winning at the money wheel")
MACRO_CONFIG_INT(SvDailyQuestsHideSeek, sv_daily_quests_hide_seek, 0, 0, 1, CFGFLAG_SERVER, "Allow daily quests for winning hide and seek rounds")

// Advent calendar, ranges per day live in g_aAdventDays
MACRO_CONFIG_INT(SvAdventCalendar, sv_advent_calendar, 1, 0, 1, CFGFLAG_SERVER, "Offer one advent calendar reward per day in December")
MACRO_CONFIG_INT(SvAdventCalendarDays, sv_advent_calendar_days, 24, 1, 24, CFGFLAG_SERVER, "Number of December days the calendar covers")
MACRO_CONFIG_INT(SvAdventCalendarResetHour, sv_advent_calendar_reset_hour, 0, 0, 23, CFGFLAG_SERVER, "Hour in UTC at which the calendar rolls over to the next day")
MACRO_CONFIG_INT(SvAdventCalendarForceDay, sv_advent_calendar_force_day, 0, 0, 24, CFGFLAG_SERVER, "Pretend it is this December day, for testing. 0 uses the real date")
MACRO_CONFIG_INT(SvAdventCalendarForceYear, sv_advent_calendar_force_year, 0, 0, 9999, CFGFLAG_SERVER, "Year the forced day claims against. 0 uses the real year")

// Bot Detection
MACRO_CONFIG_INT(SvSetupDestroyer, sv_setup_destroyer, 0, 0, 1, CFGFLAG_SERVER, "Nudges players")
MACRO_CONFIG_INT(SvAutoBanJSClient, sv_auto_ban_jsclient, 1, 0, 1, CFGFLAG_SERVER, "JS Client is a bot client commonly used for chat spamming")

// Prediction
MACRO_CONFIG_INT(SvReversePrediction, sv_prediction_test, 14, 1, 200, CFGFLAG_SERVER, "Reverse prediction margin")
MACRO_CONFIG_INT(SvExperimentalPrediction, sv_experimental_prediction, 1, 0, 1, CFGFLAG_SERVER, "Experimental Prediction for cosmetics, tries to use clients ping to nudge cosmetics to the correct position")

// snake
MACRO_CONFIG_INT(SvSnakeAutoMove, sv_snake_auto_move, 0, 0, 1, CFGFLAG_SERVER, "Whether snake keeps last input or can stand still if no inputs applied")
MACRO_CONFIG_INT(SvSnakeSpeed, sv_snake_speed, 6, 1, 50, CFGFLAG_SERVER, "Snake blocks per second speed")
MACRO_CONFIG_INT(SvSnakeDiagonal, sv_snake_diagonal, 1, 0, 1, CFGFLAG_SERVER, "Whether snake can move diagonally")
MACRO_CONFIG_INT(SvSnakeSmooth, sv_snake_smooth, 1, 0, 1, CFGFLAG_SERVER, "Whether snake moves smoothly")
MACRO_CONFIG_INT(SvSnakeTeePickup, sv_snake_tee_pickup, 1, 0, 1, CFGFLAG_SERVER, "Whether to add tees to the snake on touch or not")
MACRO_CONFIG_INT(SvSnakeCollision, sv_snake_collision, 1, 0, 1, CFGFLAG_SERVER, "Whether to have collision with blocks or not")

// Ufo
MACRO_CONFIG_INT(SvUfoMaxSpeed, sv_ufo_max_speed, 16, 1, 50, CFGFLAG_SERVER, "Ufos maximum speed")
MACRO_CONFIG_INT(SvUfoFriction, sv_ufo_friction, 90, 0, 100, CFGFLAG_SERVER, "Ufos friction (how fast it slows down when theres no movement)")
MACRO_CONFIG_INT(SvUfoAccel, sv_ufo_accel, 12, 1, 200, CFGFLAG_SERVER, "Ufos acceleration in any direction")
MACRO_CONFIG_INT(SvUfoPushForce, sv_ufo_push_force, 100, 0, 200, CFGFLAG_SERVER, "How strongly hooks, explosions etc. push the UFO (in percent)")
MACRO_CONFIG_INT(SvUfoPushFriction, sv_ufo_push_friction, 95, 0, 100, CFGFLAG_SERVER, "How fast pushes from hooks, explosions etc. fade out")
MACRO_CONFIG_INT(SvUfoFreezeFriction, sv_ufo_freeze_friction, 96, 0, 100, CFGFLAG_SERVER, "How much speed a frozen UFO keeps per tick")
MACRO_CONFIG_INT(SvUfoDisableFreeze, sv_ufo_disable_freeze, 0, 0, 1, CFGFLAG_SERVER, "Whether the character gets affected by freeze (cant move)")
MACRO_CONFIG_INT(SvAutoUfo, sv_auto_ufo, 0, 0, 1, CFGFLAG_SERVER, "Automatically gives every player an UFO (always)")
MACRO_CONFIG_INT(SvUfoLaserType, sv_ufo_laser_type, 0, -1, 6, CFGFLAG_SERVER, "Ufos laser type")
MACRO_CONFIG_INT(SvUfoHideHookColl, sv_ufo_hide_hook_coll, 2, 0, 2, CFGFLAG_SERVER, "Whether other people see UFO players hookcoll when flying down")
MACRO_CONFIG_INT(SvUfoBrakes, sv_ufo_brakes, 0, 0, 1, CFGFLAG_SERVER, "Allows the UFO to instantly stop and stay still if player is flying up, down, and holding Fire")

// Spider
MACRO_CONFIG_INT(SvSpiderSpeed, sv_spider_speed, 10, 1, 30, CFGFLAG_SERVER, "Spiders maximum walking speed")
MACRO_CONFIG_INT(SvSpiderHeight, sv_spider_height, 38, 16, 60, CFGFLAG_SERVER, "How far the spiders body stays away from the surface it walks on")
MACRO_CONFIG_INT(SvSpiderSize, sv_spider_size, 100, 40, 300, CFGFLAG_SERVER, "Size of the spider in percent, scales the legs and the height")
MACRO_CONFIG_INT(SvSpiderDisableFreeze, sv_spider_disable_freeze, 0, 0, 1, CFGFLAG_SERVER, "Whether a frozen player can still move the spider")
MACRO_CONFIG_INT(SvSpiderGrip, sv_spider_grip, 10, 1, 1000, CFGFLAG_SERVER, "How strongly hooks, explosions etc. have to pull to tear the spider off a surface")
MACRO_CONFIG_INT(SvSpiderLaserType, sv_spider_laser_type, 1, -1, 6, CFGFLAG_SERVER, "Spider legs laser type")

// Quiet Join
MACRO_CONFIG_INT(SvQuietJoin, sv_quiet_join, 0, 0, 1, CFGFLAG_SERVER, "Whether to disable the join message for players with the right password")
MACRO_CONFIG_STR(SvQuietJoinPassword, sv_quiet_join_password, 128, "", CFGFLAG_SERVER, "Password if QuietJoin is enabled")

// Quads
// MACRO_CONFIG_INT(SvMovingTiles, sv_moving_tiles, 0, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether to use moving tiles using quads or not")

MACRO_CONFIG_INT(SvMovingTilesStopTime, sv_moving_tiles_stop_time, 0, 0, 1, CFGFLAG_SERVER, "Stops every quad")

// MACRO_CONFIG_INT(SvTeleGrenade, sv_tele_grenade, 0, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether to use tele grenade")

MACRO_CONFIG_INT(SvInstantCoreUpdate, sv_instant_core_update, 0, 0, 1, CFGFLAG_SERVER, "Sends Info about a player every tick, even if not doing anything")
MACRO_CONFIG_INT(SvQStopaGivesDj, sv_qstopa_gives_dj, 0, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether the QStopa quad should give dj back")
MACRO_CONFIG_INT(SvQuadFreezePath, sv_quad_freeze_path, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether QFr and QUnFr act on the whole path of a tick (1) or only where it ended (0, lets a quad be skipped at speed)")
MACRO_CONFIG_INT(SvQuadSolidBox, sv_quad_solid_box, 0, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether QHook and QUnHook are tested against the whole tee box (1) or only its four corners (0, the default, lets a tee sink into a slanted quad)")
MACRO_CONFIG_INT(SvQuadSolidSmooth, sv_quad_solid_smooth, 0, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether QHook and QUnHook use the better physics: moving with them in every direction, walking on slopes, never pushed through tiles (1), or the ones that older maps were made for (0)")

// Debug Id Pool
MACRO_CONFIG_INT(SvDebugIdPool, sv_debug_id_pool, 0, 0, 1, CFGFLAG_SERVER, "Debug Id allocation")

// Weapon Drops
MACRO_CONFIG_INT(SvWeaponDrops, sv_weapondrops, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Turns on functionality for /weapondrop")
MACRO_CONFIG_INT(SvWeaponDropsVoteNo, sv_weapondrops_vote_no, 1, 0, 1, CFGFLAG_SERVER, "requires sv_allow_weapon_drops, drop weapons using f4 (vote no)")
MACRO_CONFIG_INT(SvWeaponDropsResetOnLeave, sv_weapondrops_reset_on_leave, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "If a player leaves while he was weapons dropped, they get reset")
MACRO_CONFIG_INT(SvWeaponDropsResetOnDeath, sv_weapondrops_reset_on_death, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "If a player dies while he was weapons dropped, they get reset")
MACRO_CONFIG_INT(SvWeaponDropsOnDeath, sv_weapondrops_drop_on_death, 0, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Requires sv_allow_weapon_drops")
MACRO_CONFIG_INT(SvWeaponDropsInFreezeFloat, sv_weapondrops_in_freeze_float, 0, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Make Weapon Drops in freeze float up")
MACRO_CONFIG_INT(SvWeaponDropsHammerable, sv_weapondrops_hammerable, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether drops can be hammered")
MACRO_CONFIG_INT(SvWeaponDropsMaxPerPlayer, sv_weapondrops_max_per_player, 4, 0, 8, CFGFLAG_SERVER | CFGFLAG_GAME, "How many weapons a player can have dropped")
MACRO_CONFIG_INT(SvWeaponDropsCooldown, sv_weapondrops_cooldown, 10, 0, 500, CFGFLAG_SERVER | CFGFLAG_GAME, "Cooldown for weapon drops in ticks (50 ticks = 1 second)")
MACRO_CONFIG_INT(SvGetWeaponsCooldown, sv_getweapons_cooldown, 30, 0, 3600, CFGFLAG_SERVER | CFGFLAG_GAME, "Cooldown for /getweapons in seconds")

// PowerUps
MACRO_CONFIG_INT(SvPowerUps, sv_powerups, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether to spawn powerups randomly in the map")
MACRO_CONFIG_INT(SvPowerUpsMax, sv_powerups_max, 20, 1, 100, CFGFLAG_SERVER, "Upper cap on powerups per team, the real max scales with the map's spawn candidates")
MACRO_CONFIG_INT(SvPowerUpsMin, sv_powerups_min, 3, 1, 100, CFGFLAG_SERVER, "Lower cap on powerups per team on small maps")
MACRO_CONFIG_INT(SvPowerUpsCandidatesPer, sv_powerups_candidates_per, 1500, 1, 1000000, CFGFLAG_SERVER, "Spawn candidates per allowed powerup")
MACRO_CONFIG_INT(SvPowerUpsSpawnDelay, sv_powerups_spawn_delay, 150, 1, 10000, CFGFLAG_SERVER, "Delay between powerup spawns in deciseconds (1 = 0.1 seconds)")

// Solo on Spawn
MACRO_CONFIG_INT(SvSoloOnSpawn, sv_solo_on_spawn, 0, 0, 15, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether Players Should be solod on spawn + how long in seconds")

// Flags
MACRO_CONFIG_INT(SvAllowZoom, sv_allow_zoom, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether to allow zoom or not")
MACRO_CONFIG_INT(SvAllowHookColl, sv_allow_hook_coll, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether to allow hook coll or not")
MACRO_CONFIG_INT(SvAllowEyeWheel, sv_allow_eye_wheel, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether to allow eye wheel or not")
MACRO_CONFIG_INT(SvAllowDummy, sv_allow_dummy, 1, 0, 1, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether to allow dummy or not (only applies for new players)")

// Cosmetics
MACRO_CONFIG_INT(SvCosmetics, sv_cosmetics, 1, 0, 1, CFGFLAG_SERVER, "Whether to allow cosmetics")
MACRO_CONFIG_INT(SvCosmeticLimit, sv_cosmetic_limit, 6, 0, 25, CFGFLAG_SERVER, "How many cosmetics a player can have at a time")

// Dummies
MACRO_CONFIG_INT(SvAddDummies, add_dummies, 0, 0, SERVER_MAX_CLIENTS, CFGFLAG_SERVER, "Add debug dummies to server")

// Multimap
MACRO_CONFIG_INT(SvMultimap, sv_multimaps, 0, 0, 1, CFGFLAG_SERVER, "Whether to enable multimap functionality")
MACRO_CONFIG_INT(SvMultimapAllowInteraction, sv_multimap_allow_interaction, 0, 0, 1, CFGFLAG_SERVER, "Allow entities from different maps to interact with each other")
MACRO_CONFIG_INT(SvMultimapShowOthers, sv_multimap_show_others, 0, 0, 1, CFGFLAG_SERVER, "Allow players to see entities from different maps")

// Ban Syncing
MACRO_CONFIG_INT(SvBanSyncing, sv_ban_syncing, 0, 0, 1, CFGFLAG_SERVER, "Whether to Sync bans every fs_ban_syncing_delay mins across servers")
MACRO_CONFIG_INT(SvBanSyncingDelay, sv_ban_syncing_delay, 15, 1, 500, CFGFLAG_SERVER, "How long the server waits between syncs")
MACRO_CONFIG_INT(SvQuietBanExpire, sv_quiet_ban_expire, 0, 0, 1, CFGFLAG_SERVER, "Whether the server should log ban expirations in the console")

// Lissajous
MACRO_CONFIG_INT(SvLissajousA, sv_lissajous_a, 2, 0, 15, CFGFLAG_SERVER, "Lissajous A")
MACRO_CONFIG_INT(SvLissajousB, sv_lissajous_b, 3, 0, 15, CFGFLAG_SERVER, "Lissajous B")

// Social
MACRO_CONFIG_STR(SvGithubRepo, sv_github_repo, 128, "github.com/FoxNet-DDNet/FoxNet", CFGFLAG_SERVER, "GitHub repository URL")
MACRO_CONFIG_STR(SvDiscordLink, sv_discord_link, 128, "", CFGFLAG_SERVER, "Discord Server Link")

// Force
MACRO_CONFIG_STR(SvForceSkin, sv_force_skin, 128, "", CFGFLAG_SERVER, "Force skin for all players (Leave empty to disable)")

// Discord Webhooks
MACRO_CONFIG_STR(DcCommandsWebhookUrl, dc_commands_webhook_url, 256, "", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, "Discord webhook for RCON commands")
MACRO_CONFIG_STR(DcModerationWebhookUrl, dc_moderation_webhook_url, 256, "", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, "Discord webhook for moderation events")
MACRO_CONFIG_STR(DcReportsWebhookUrl, dc_reports_webhook_url, 256, "", CFGFLAG_SERVER, "What webhook reports get sent to")
MACRO_CONFIG_STR(DcRecordsWebhookUrl, dc_records_webhook_url, 256, "", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, "Discord webhook for completed run demos; empty disables recording and upload")

MACRO_CONFIG_INT(SvReportsMinAccountAge, sv_reports_min_account_age, 30, 0, 1000, CFGFLAG_SERVER, "Minimum account age in Minutes required to report")
MACRO_CONFIG_INT(SvReportsDelay, sv_reports_delay, 60, 0, 10000, CFGFLAG_SERVER, "Minimum account age in Seconds required to report")
MACRO_CONFIG_INT(SvReportsPlaytimeBypass, sv_reports_playtime_bypass, 1, 0, 1, CFGFLAG_SERVER, "Whether to bypass playtime requirement for reporting")
MACRO_CONFIG_INT(SvReportsMinPlaytimeForBypass, sv_reports_min_playtime_for_bypass, 1, 0, 1000, CFGFLAG_SERVER, "Minimum playtime required to bypass reporting in Hours")

// Logging
MACRO_CONFIG_INT(SvLogWhispers, sv_log_whispers, 0, 0, 1, CFGFLAG_SERVER, "Whether to enable logging of whispers")
MACRO_CONFIG_INT(SvLogExtra, sv_log_extra, 0, 0, 2, CFGFLAG_SERVER, "Whether to enable extra logging")

// Random Stuff
MACRO_CONFIG_INT(SvTeeCursor, sv_tee_cursor, 0, 0, 1, CFGFLAG_SERVER, "Display everyones position at their cursor")
MACRO_CONFIG_INT(SvNoVel, sv_no_vel, 0, 0, 1, CFGFLAG_SERVER, "Set everyones snapping velocity to 0 (disables interpolation on the client)")

// Hide and Seek
MACRO_CONFIG_INT(SvMinigamesSameIp, sv_minigames_same_ip, 0, 0, 1, CFGFLAG_SERVER, "Whether to allow the same ip in minigames")

MACRO_CONFIG_INT(SvHideSeekGiveXp, sv_hide_seek_give_xp, 1, 0, 1, CFGFLAG_SERVER, "Whether the minigame should give xp on game finish")
MACRO_CONFIG_INT(SvHideSeekTuneZone, sv_hide_seek_tune_zone, 252, 1, 252, CFGFLAG_SERVER, "First of the 4 tune zones hide and seek uses, they get written into the map so clients can predict them")
MACRO_CONFIG_INT(SvHideSeekWarmupTime, sv_hide_seek_warmup_time, 10, 1, 60, CFGFLAG_SERVER, "Delay in seconds before the game starts")
MACRO_CONFIG_INT(SvHideSeekFreezeDuration, sv_hide_seek_freeze_duration, 10, 1, 30, CFGFLAG_SERVER | CFGFLAG_GAME, "How long seekers are frozen on game start")
MACRO_CONFIG_INT(SvHideSeekSeekersTime, sv_hide_seek_seekers_time, 60, 1, 500, CFGFLAG_SERVER | CFGFLAG_GAME, "Base seek time in seconds, the time seekers get when every seeker has one hider to find")
MACRO_CONFIG_INT(SvHideSeekSeekersTimePerHider, sv_hide_seek_seekers_time_per_hider, 10, 0, 100, CFGFLAG_SERVER | CFGFLAG_GAME, "Extra seek time in seconds for every hider a seeker has to find beyond the first")
MACRO_CONFIG_INT(SvHideSeekSeekersGunCooldown, sv_hide_seek_seekers_gun_cooldown, 5000, 1, 10000, CFGFLAG_SERVER | CFGFLAG_GAME, "How long the cooldown for the seekers gun is (like normal weapons)")
MACRO_CONFIG_INT(SvHideSeekSeekersGunFreeze, sv_hide_seek_seekers_gun_freeze, 0, 0, 10000, CFGFLAG_SERVER | CFGFLAG_GAME, "Whether the gun should freeze hit hiders and how long (in ticks, 50 ticks in a second)")
MACRO_CONFIG_INT(SvHideSeekSeekersHammerDelay, sv_hide_seek_seekers_hammer_delay, 275, 1, 10000, CFGFLAG_SERVER | CFGFLAG_GAME, "How long the cooldown for the seekers hammer is (like normal weapons)")
MACRO_CONFIG_INT(SvHideSeekHidersGhostDuration, sv_hide_seek_hiders_ghost_duration, 35, 1, 1000, CFGFLAG_SERVER | CFGFLAG_GAME, "How long hiders remain in ghost mode in second Seconds (30 -> 3 seconds)")
MACRO_CONFIG_INT(SvHideSeekHidersGhostCooldown, sv_hide_seek_hiders_ghost_cooldown, 55, 1, 1000, CFGFLAG_SERVER | CFGFLAG_GAME, "Cooldown time for hiders' ghost mode in second Seconds (30 -> 3 seconds)")
MACRO_CONFIG_INT(SvHideSeekHidersDashes, sv_hide_seek_hiders_dashes, 1, 0, 10, CFGFLAG_SERVER | CFGFLAG_GAME, "How many dashes a hider gets per seeker, 0 disables the dash")

// Weapon configs
MACRO_CONFIG_INT(SvPortalMaxDistance, sv_portal_max_distance, 50, 0, 1000, CFGFLAG_SERVER, "Max distance from player to portal")
MACRO_CONFIG_INT(SvPortalCheckLineOfSight, sv_portal_check_line_of_sight, 1, 0, 1, CFGFLAG_SERVER, "Whether to check line of sight with portal placement")

MACRO_CONFIG_INT(SvMeteorMaxDistance, sv_meteor_max_distance, 50, 0, 1000, CFGFLAG_SERVER, "Max distance from player to meteor")

// Scripting
MACRO_CONFIG_STR(SvScriptStartup, sv_script_startup, 128, "", CFGFLAG_SERVER, "Script that gets executed on server start")
MACRO_CONFIG_STR(SvScriptShutdown, sv_script_shutdown, 128, "", CFGFLAG_SERVER, "Script that gets executed on server shutdown")
MACRO_CONFIG_STR(SvScriptPlayerConnect, sv_script_player_connect, 128, "", CFGFLAG_SERVER, "Script that gets executed when a player connects")
MACRO_CONFIG_STR(SvScriptPlayerDisconnect, sv_script_player_disconnect, 128, "", CFGFLAG_SERVER, "Script that gets executed when a player disconnects")
MACRO_CONFIG_STR(SvCommandRelayUrl, sv_command_relay_url, 256, "", CFGFLAG_SERVER, "Local command relay base URL, e.g. http://127.0.0.1:666")
MACRO_CONFIG_STR(SvCommandRelayToken, sv_command_relay_token, 128, "", CFGFLAG_SERVER, "Command relay API bearer token")
MACRO_CONFIG_STR(SvScriptPlayerKicks, sv_script_player_kicks, 128, "", CFGFLAG_SERVER, "Script that gets executed after a player gets kicked")
MACRO_CONFIG_STR(SvScriptPlayerMutes, sv_script_player_mutes, 128, "", CFGFLAG_SERVER, "Script that gets executed after a player gets muted")
MACRO_CONFIG_INT(SvDemoReplayLength, sv_demo_replay_length, 300, 0, 1800, CFGFLAG_SERVER, "Seconds of every player that are always kept recorded for upload_demo, /report and moderation events, needs a records, reports or moderation webhook or the antibot (0 = off)")
MACRO_CONFIG_INT(SvDemoFullTickRate, sv_demo_full_tick_rate, 1, 0, 1, CFGFLAG_SERVER, "Record a snapshot in run/player demos on every tick, independently of the client's own snap rate (costs an extra snapshot build per recording client on ticks the client is not sent one)")
