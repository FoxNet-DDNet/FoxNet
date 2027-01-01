### FoxNet, a DDNet server modification

> [!IMPORTANT]
> Do NOT launch a server with an existing database configured, it will not work!

Standalone command relay build and deployment: [docs/command-relay.md](docs/command-relay.md).

# Features
- Accounts
- Cosmetics
- Shop
- Inventory
- Custom vote menu
- UFO
- Spider
- Snake
- Moving tiles using quads (Fully KoG compatible!)
- Tele grenade (KoG Feature)
- Custom weapons
- Dropping weapons
- And much more!

# Commands/Configs

Everything FoxNet adds on top of DDNet.

## Configs

### General
|Config|Description|
|-|-|
|sv_foxnet_type|Game type of the server (0 = Gores, 1 = Hide&Seek)|
|sv_github_repo|Github repo link that will be used everywhere|
|sv_discord_link|Discord server link|
|sv_force_skin|Force a skin for all players (Leave empty to disable)|
|sv_allow_zoom|Whether to allow zoom or not|
|sv_allow_hook_coll|Whether to allow hook coll or not|
|sv_allow_eye_wheel|Whether to allow eye wheel or not|
|sv_allow_dummy|Whether to allow dummies or not (only applies to new players)|
|sv_solo_on_spawn|Whether to spawn players in solo for a set seconds (value is used as delay in seconds)|
|sv_quiet_join|Whether to hide the join message of players using the right password|
|sv_quiet_join_password|Password for sv_quiet_join|
|sv_preauth_timeout|Seconds a client has to complete pre-authentication, 0 for no limit|
|sv_auto_ban_jsclient|Automatically bans JS-Client, a bot client commonly used for chat spamming|
|sv_setup_destroyer|Slightly randomizes the hook fire speed every few seconds|

### Votes
|Config|Description|
|-|-|
|sv_custom_vote_menu|Whether to use the custom vote menu or just show votes|
|sv_vote_skip_prefix|Whether to skip prefixes in the vote message when calling a vote|
|sv_random_map_vote_on_start|Calls a random map vote on server start|
|sv_join_vote_kick_delay|Seconds before recently joined players can call or participate in a kick/spec vote (at least sv_join_vote_delay)|
|sv_vote_veto_require_race|Only grant veto rights for a long active race, ignoring time spent connected (see sv_vote_veto_time)|
|sv_vote_veto_map_only|Only allow votes that change the current map to be vetoed|
|sv_vote_veto_active_time|Minutes of active playtime that grant veto rights against votes called by newcomers, 0 to disable|
|sv_vote_veto_newcomer_time|Vote callers with less active playtime than this (in minutes) count as newcomers|
|sv_vote_veto_idle_time|Seconds without input after which a player stops gaining active playtime and loses newcomer veto rights|

### Accounts & Money
|Config|Description|
|-|-|
|sv_accounts|Whether accounts are enabled or not|
|sv_accounts_forced|Whether an account is necessary to play or not|
|sv_accounts_forced_min_playtime|Minimum account playtime in minutes needed to play when accounts are forced, 0 to disable|
|sv_accounts_allow_register|Whether to allow new account registrations|
|sv_accounts_max_login_attempts|Maximum number of login attempts before a ban|
|sv_accounts_max_register|Maximum number of accounts that can be registered per IP address|
|sv_accounts_instance|Unique instance/region identifier for shared databases (e.g. eu-1, us-1)|
|sv_levelup_money|Minimum money a player gets on level up, scales with the XP the level needed|
|sv_max_bet|Largest wager allowed in a gambling zone, 0 for no limit|
|sv_pay_cooldown|Seconds a player must wait between transactions|
|sv_pay_min_level|Level needed before a player can transfer money|

### Daily Rewards & Quests
|Config|Description|
|-|-|
|sv_daily_reward|Mail a login reward once per day, growing with the login streak|
|sv_daily_reward_reset_hour|Hour in UTC at which the daily reward and quests reset|
|sv_daily_reward_max_days|Streak day at which the reward stops growing|
|sv_daily_reward_money|Money the first day of a streak pays|
|sv_daily_reward_money_step|Extra money per streak day past the first|
|sv_daily_reward_xp|XP the first day of a streak pays|
|sv_daily_reward_xp_step|Extra XP per streak day past the first|
|sv_daily_quests|Hand out three daily quests, the same for every player|
|sv_daily_quests_salt|Secret mixed into the daily quest roll, must match on every server sharing the database|
|sv_daily_quests_roulette|Allow daily quests for winning at roulette|
|sv_daily_quests_money_wheel|Allow daily quests for winning at the money wheel|
|sv_daily_quests_hide_seek|Allow daily quests for winning hide and seek rounds|
|sv_advent_calendar|Offer one advent calendar reward per day in December|
|sv_advent_calendar_days|Number of December days the calendar covers|
|sv_advent_calendar_reset_hour|Hour in UTC at which the calendar rolls over to the next day|
|sv_advent_calendar_force_day|Pretend it is this December day, for testing, 0 uses the real date|
|sv_advent_calendar_force_year|Year the forced day claims against, 0 uses the real year|

### Cosmetics
|Config|Description|
|-|-|
|sv_cosmetics|Whether to allow cosmetics or not|
|sv_cosmetic_limit|How many cosmetics a player can have at a time|
|sv_experimental_prediction|Uses the clients ping to nudge cosmetics to the correct position|
|sv_lissajous_a|Use c_lissajous and try some combinations|
|sv_lissajous_b|Use c_lissajous and try some combinations|

### Snake
|Config|Description|
|-|-|
|sv_snake_auto_move|Whether the snake keeps moving without any inputs|
|sv_snake_speed|How fast the snake should move (blocks per second)|
|sv_snake_diagonal|Whether the snake can move diagonally|
|sv_snake_smooth|Whether the snake moves smoothly|
|sv_snake_tee_pickup|Whether the snake can pick up other players|
|sv_snake_collision|Whether the snake should collide with blocks|

### UFO
|Config|Description|
|-|-|
|sv_auto_ufo|Whether everyone always has an UFO|
|sv_ufo_max_speed|Ufos max speed|
|sv_ufo_friction|How fast the Ufo slows down|
|sv_ufo_accel|Ufos accel in any direction|
|sv_ufo_push_force|How strongly hooks, explosions etc. push the Ufo (percent)|
|sv_ufo_push_friction|How fast those pushes fade out|
|sv_ufo_freeze_friction|How much speed a frozen Ufo keeps|
|sv_ufo_disable_freeze|Whether a frozen player can still move the Ufo|
|sv_ufo_laser_type|Ufos laser type, -1 to hide it|
|sv_ufo_hide_hook_coll|Whether to hide the players hook coll (0 = never, 1 = always, 2 = while flying down)|
|sv_ufo_brakes|Whether holding up, down and fire should stop the ufo completely|
|sv_prediction_test|Reverse prediction margin, used so the ufo lasers are ontop of the player|

### Spider
|Config|Description|
|-|-|
|sv_spider_speed|Spiders max walking speed|
|sv_spider_height|How far the body stays away from the surface|
|sv_spider_size|Size of the Spider in percent, scales the legs and the height|
|sv_spider_disable_freeze|Whether a frozen player can still move the Spider|
|sv_spider_grip|How strongly hooks, explosions etc. have to pull to tear the Spider off a surface|
|sv_spider_laser_type|Spider legs laser type, -1 to hide them|

### Quads
|Config|Description|
|-|-|
|sv_moving_tiles_stop_time|Stops every quad|
|sv_qstopa_gives_dj|Whether standing on a QStopa quad gives back double jump|
|sv_quad_freeze_path|Whether QFr and QUnFr act on the whole path of a tick (1) or only where it ended (0)|
|sv_quad_solid_box|Whether QHook and QUnHook are tested against the whole tee box (1) or only its four corners (0)|

### Weapon Drops & Weapons
|Config|Description|
|-|-|
|sv_weapondrops|Whether weapons can be dropped, using /dropweapon|
|sv_weapondrops_vote_no|Whether players can drop weapons using vote no (f4)|
|sv_weapondrops_reset_on_leave|Whether to reset dropped weapons when a player leaves|
|sv_weapondrops_reset_on_death|Whether to reset dropped weapons when a player dies|
|sv_weapondrops_drop_on_death|Whether weapons are dropped on death|
|sv_weapondrops_in_freeze_float|Whether dropped weapons should float up inside freeze|
|sv_weapondrops_hammerable|Whether dropped weapons can be hammered|
|sv_weapondrops_max_per_player|How many weapons a player can have dropped|
|sv_weapondrops_cooldown|Cooldown for dropping weapons in ticks (50 ticks = 1 second)|
|sv_getweapons_cooldown|Cooldown for /getweapons in seconds|
|sv_portal_max_distance|Max distance in blocks from the player to a portal, 0 for no limit|
|sv_portal_check_line_of_sight|Whether placing a portal needs line of sight|
|sv_meteor_max_distance|Max distance in blocks from the player to a meteor, 0 for no limit|

### Powerups
|Config|Description|
|-|-|
|sv_powerups|Whether to spawn random powerups on the map|
|sv_powerups_max|Upper cap on powerups per team|
|sv_powerups_min|Lower cap on powerups per team on small maps|
|sv_powerups_candidates_per|Spawn candidates per allowed powerup|
|sv_powerups_spawn_delay|Delay between powerup spawns in deciseconds (1 = 0.1 seconds)|

### Hide and Seek
|Config|Description|
|-|-|
|sv_minigames_same_ip|Whether to allow the same ip in minigames|
|sv_hide_seek_give_xp|Whether finishing a game gives xp|
|sv_hide_seek_tune_zone|First of the 4 tune zones hide and seek uses|
|sv_hide_seek_warmup_time|Delay in seconds before the game starts|
|sv_hide_seek_freeze_duration|How long seekers are frozen on game start|
|sv_hide_seek_seekers_time|Base seek time in seconds, when every seeker has one hider to find|
|sv_hide_seek_seekers_time_per_hider|Extra seek time in seconds for every further hider a seeker has to find|
|sv_hide_seek_seekers_gun_cooldown|Cooldown of the seekers gun (like normal weapons)|
|sv_hide_seek_seekers_gun_freeze|How long the seekers gun freezes hiders in ticks, 0 to disable|
|sv_hide_seek_seekers_hammer_delay|Cooldown of the seekers hammer (like normal weapons)|
|sv_hide_seek_hiders_ghost_duration|How long hiders stay in ghost mode in deciseconds (30 = 3 seconds)|
|sv_hide_seek_hiders_ghost_cooldown|Cooldown of the hiders ghost mode in deciseconds (30 = 3 seconds)|
|sv_hide_seek_hiders_dashes|How many dashes a hider gets per seeker, 0 to disable|

### Multimap
|Config|Description|
|-|-|
|sv_multimaps|Whether to enable multimap functionality|
|sv_multimap_allow_interaction|Allow entities from different maps to interact with each other|
|sv_multimap_show_others|Allow players to see entities from different maps|

### Bans, Reports & Discord
|Config|Description|
|-|-|
|sv_ban_syncing|Whether to automatically exec and save bans across multiple servers|
|sv_ban_syncing_delay|How long to wait before syncing bans (in minutes)|
|sv_quiet_ban_expire|Hides ban expirations from the console|
|sv_reports_min_account_age|Minimum account age in minutes required to report|
|sv_reports_delay|Seconds a player must wait between reports|
|sv_reports_playtime_bypass|Whether enough playtime skips the account age and halves the report delay|
|sv_reports_min_playtime_for_bypass|Playtime in hours needed for that bypass|
|dc_commands_webhook_url|Discord webhook for rcon commands|
|dc_moderation_webhook_url|Discord webhook for moderation events, with a demo of the voted player or the rcon user who acted|
|dc_reports_webhook_url|Discord webhook for reports|
|dc_records_webhook_url|Discord webhook for demos of finished runs, leave empty to disable|
|sv_demo_replay_length|Seconds of every player that are always kept recorded for upload_demo, /report and moderation events, 0 to disable|
|sv_demo_full_tick_rate|Record run/player demos on every tick, independently of the clients own snap rate|

### Scripting & Command Relay
|Config|Description|
|-|-|
|sv_script_startup|Script that gets executed on server start|
|sv_script_shutdown|Script that gets executed on server shutdown|
|sv_script_player_connect|Script that gets executed when a player connects|
|sv_script_player_disconnect|Script that gets executed when a player disconnects|
|sv_script_player_kicks|Script that gets executed after a player gets kicked|
|sv_script_player_mutes|Script that gets executed after a player gets muted|
|sv_command_relay_url|Local command relay base URL, e.g. http://127.0.0.1:666|
|sv_command_relay_token|Command relay API bearer token|

### Debugging
|Config|Description|
|-|-|
|add_dummies|Add debug dummies to server|
|sv_instant_core_update|Sends an update to clients instantly, always|
|sv_debug_id_pool|Debug snap id allocation|
|sv_log_whispers|Whether to log whispers|
|sv_log_extra|Whether to enable extra logging (0-2)|
|sv_tee_cursor|Display everyones position at their cursor|
|sv_no_vel|Sends everyones velocity as 0 (disables interpolation on the client)|

## Tunings

|Tuning|Description|
|-|-|
|moving_tiles|Whether to use moving tiles using quads|
|tele_grenade|Whether to use tele grenade (KoG Feature)|
|player_hammering|Whether players can hammer others|

Maps can also turn these on in their settings, using `sv_moving_tiles 1` or `sv_kog_qquads_enable 1` for moving tiles and `sv_kog_grenade_tele 1` for tele grenade.

## Mapping

Names of quad layers that become interactable (needs moving_tiles):

|Quad Layer|Description|
|-|-|
|QFr|Freeze|
|QUnFr|Unfreeze|
|QDeath|Death|
|QHook|Solid and hookable|
|QUnHook|Solid and unhookable|
|QStopa|Pushes players out of the quad|
|QCfrm|Teleports to the last tele checkpoint|

Maps with `sv_quad_solid_smooth 1` in their settings get better physics for QHook and QUnHook: tees move with them in every direction, walk on slopes and are never pushed through tiles. It is off by default, since older maps were made without it.

Names of groups that turn their quads into a minigame:

|Group|Description|
|-|-|
|#Roulette|Roulette|
|#MoneyWheel|Money wheel|
|#HideNSeek|Hide and seek|

## Rcon Commands

### Players
|Command|Description|
|-|-|
|set_name|Set a clients name|
|set_clan|Set a clients clan|
|set_skin|Set a clients skin|
|set_custom_color|Set whether a client uses custom color|
|set_color_body|Set players custom body color|
|set_color_feet|Set players custom feet color|
|set_afk|Set players afk state|
|set_extra_ping|Set a players extra ping|
|set_ability|Set a players ability (0 = None, 1 = Telekinesis, 2 = Firework, 3 = Meteor)|
|set_tune_override|Set a players tune override|
|tune_player|Change a single tuning for a player until they die|
|tune_player_reset|Reset all tunings changed with tune_player|
|ignore_gamelayer|Makes a player able to go beyond the kill border|
|invisible|Hides a players character from everyone|
|vanish|Make a player seem offline|
|vanish_quiet|Same as vanish, without the join/leave message|
|include_serverinfo|Whether to include a player in the serverinfo|
|redirect|Redirect a player to another server (port)|
|random_pos|Moves a player to a random position|
|snake|Toggle Snake|
|ufo|Toggle UFO|
|spider|Toggle Spider, walks on walls and ceilings|
|passive|Make a player unable to interact with other players|
|hittable|Toggle whether a player can be hit by other players|
|hookable|Toggle whether a player can be hooked by other players|
|collidable|Toggle whether a player collides with other players|
|telekinesis|Toggle telekinesis for a player|
|telekinesis_immunity|Make a player immune to telekinesis|
|heartgun|Toggle heartgun for a player|
|lightsaber|Toggle lightsaber for a player|
|portalgun|Toggle portalgun for a player|
|meteorgun|Toggle meteorgun for a player|
|obfuscate|Makes a players name obfuscated|
|spider_hook|Toggle spider hook for a player|
|spazzing|Makes a players character spazz around|

### Accounts
|Command|Description|
|-|-|
|force_login|Log into any account|
|force_logout|Logout any account that is logged in on this port|
|acc_password|Change the password of an account|
|acc_disable|Disable an account, or enable it again with 0|
|acc_delete|Delete an account and all related data|
|give_money|Give a player money|
|set_money|Set a players money|
|give_xp|Give a player xp|
|set_xp|Set a players xp|
|give_playtime|Give a player playtime|
|set_playtime|Set a players playtime|
|set_level|Set a players level|
|set_deaths|Set a players deaths|
|new_mail|Send a mail to an account|
|new_global_mail|Send a mail to all accounts|

### Shop & Quests
|Command|Description|
|-|-|
|shop_list_items|Lists all shop items|
|shop_edit_item|Edit the price and minimum level of an item (price -1 makes it unbuyable)|
|shop_reset|Resets all shop items|
|give_item|Give a player an item|
|give_item_days|Give a player an item for a set amount of days|
|give_item_forever|Give a player an item forever|
|remove_item|Remove an item from a player|
|quests_add_difficulty|Add a map difficulty finish quests may ask for|
|quests_clear_difficulties|Clear the map difficulties finish quests may ask for|
|quests_exclude_difficulty|Maps of this difficulty never count for finish quests|
|quests_clear_excluded_difficulties|Clear the map difficulties finish quests ignore|

### Maps
|Command|Description|
|-|-|
|load_map|Load another map next to the main one (type 0 = Any, 1 = Casino)|
|unload_map|Unload a map by name|
|reload_map|Reload a map by name|
|list_maps|List all loaded maps|
|send_to_map|Send a player to a different loaded map|
|send_to_main_map|Send a player to the main map|
|send_map_visually|Sends a player a map, only visually|
|map_vote_lock|Lock changing maps through normal votes|
|add_random_map_size|Append map sizes for random map votes, smallest first (e.g. XS S M L XL)|
|remove_random_map_size|Remove a map size from the random map size order|
|clear_random_map_sizes|Clear the random map size order|
|list_random_map_sizes|List the random map size order|
|map_entry_insert|Insert a new map into the maps table|
|map_entry_remove|Remove a map from the maps table|
|update_map_entry_size|Update the size of a map in the maps table|

### Records
|Command|Description|
|-|-|
|record_insert|Insert a new record for that name on the given map with given time|
|record_remove|Archive all records a name has on the given map|
|record_remove_time|Archive records a name has on the given map with given time|
|record_remove_all|Archive all records a name has|
|record_restore|Restore archived records for a name on the given map|
|record_restore_time|Restore archived records for a name with the given time|
|record_restore_all|Restore all archived records for a name|
|record_list_deleted|List archived records for a name|

### Moderation & Server
|Command|Description|
|-|-|
|banid|Ban a player by client id|
|ban_timestamp|Ban an ip/client id until a UNIX timestamp|
|ban_range_timestamp|Ban an ip range until a UNIX timestamp|
|bans_save_old|Save the banlist using minutes instead of timestamps|
|upload_demo|Send a demo of a player to the records channel|
|client_infos|Prints what clients players are using|
|get_traffic|Prints the traffic of a player in KB/s|
|high_bandwidth|Set high bandwidth for yourself|
|chai|Execute a chai script|
|relay_local|Run a command on every instance on this VPS|
|relay_all|Run a command on every instance across all VPSs|
|relay_status|Show the command relay queue and connection state|

### Fun & Entities
|Command|Description|
|-|-|
|send_as|Send a chat message as a player|
|playsound|Play a sound for everyone, leave empty to list all sounds|
|lasertext|Write Text using Lasers|
|projectiletext|Write text using hammer hit projectiles|
|next_roulette_tile|Reveal the next roulette tile|
|new_pickupdrop|Spawns a weapon drop on your position|
|batch_pickupdrops|Spawns multiple weapon drops on your position|
|cleanup_pickupdrops|Deletes all dropped weapons|
|new_worm|Spawns a worm (target 0 = closest in front, 1 = random tee, 2 = random air)|
|cleanup_worms|Removes all worms|
|zones_debug_snap|Toggle showing zone quads|
|zones_num|Prints the amount of loaded zone quads|

### Cosmetics
|Command|Description|
|-|-|
|c_lovely|Toggle lovely|
|c_epic_circle|Toggle epic circle|
|c_rotating_ball|Toggle rotating ball|
|c_bloody|Toggle bloody|
|c_strongbloody|Toggle strong bloody|
|c_sparkle|Toggle sparkle|
|c_inverse_aim|Toggle inverse aim|
|c_heart_hat|Toggle heart hat|
|c_halo|Toggle halo|
|c_staff_ind|Toggle staff indicator|
|c_lissajous|Toggle lissajous figure|
|c_star_trail|Toggle star trail|
|c_dot_trail|Toggle dot trail|
|c_rainbow_body|Toggle rainbow body|
|c_rainbow_feet|Toggle rainbow feet|
|c_rainbow_speed|Set the rainbow speed (1-200)|
|c_phase_gun|Toggle a gun that shoots through walls|
|c_confetti_gun|Toggle a gun that shoots confetti|
|c_emote_gun|Set the emoticon gun type (1-12)|
|c_hookpower|0 = Normal, 1 = Bloody, 2 = Rainbow|
|c_death_type|0 = None, 1 = Hammer Hit, 2 = Explosion, 3 = Damage Indicator, 4 = Laser, 5 = Meteor|
|c_damageind_type|0 = None, 1 = Clockwise, 2 = Counterclockwise, 3 = Inward, 4 = Outward, 5 = Line, 6 = Crisscross|
|c_gun_type|0 = None, 1 = Heart, 2 = Mixed, 3 = Laser, 4 = Snowflake, 5 = Intertwine, 6 = Sway, 7 = Control, 8 = Spooky, 9 = Cube, 10 = Randomizer|
|c_hat_type|0 = None, 1 = Hammer, 2 = Gun, 3 = Shotgun, 4 = Grenade, 5 = Laser, 6 = Ninja, 7 = Party, 8 = Tophat, 9 = Antennae|
|c_pet_type|0 = None, 1 = Pixel, 2 = Pickup|
|c_name_effect|0 = None, 1 = Space Shift, 2 = Case Shift, 3 = Both|

## Chat Commands

|Command|Description|
|-|-|
|/register|Register an account|
|/login|Log into your account|
|/logout|Log out of your account|
|/password|Change your password|
|/profile|View anyones profile|
|/pay|Pay someone money|
|/top5money|Show top 5 accounts with most money|
|/top5level|Show top 5 accounts with highest level|
|/top5playtime|Show top 5 accounts with highest playtime|
|/quests|Show todays daily quests|
|/buyitem|Buy an Item from the shop|
|/toggleitem|Toggle any item you own|
|/bet|Set your wager in a gambling zone|
|/casino|Go to the casino map (if loaded)|
|/leave|Go back to the main map|
|/exit|Same as /leave|
|/dropweapon|Drop the weapon you're holding|
|/getweapons|Gives back your hammer and gun, retrieving them if dropped|
|/weaponpickup|Toggle picking up weapons|
|/powerups|Hide/show powerups|
|/cosmetics|Hide/show all cosmetics|
|/hidedistracting|Hide/show distracting effects|
|/spawnsolo|Toggle getting solo on spawn|
|/repredict|Use this command along side your prediction margin to better predict cosmetics|
|/report|Report a player|
|/spider|Toggle Spider (only in practice mode)|
|/ufo|Toggle UFO (only in practice mode)|

# License

FoxNet is a modified version of DDNet. The original Teeworlds/DDRace/DDNet code and data stay under their original licenses, see [license.txt](license.txt).

Unless noted below, all FoxNet-specific code and modifications are Copyright (C) 2025-2026 qxdFox and licensed under the GNU Affero General Public License, version 3 or (at your option) any later version, see [LICENSE-AGPL.txt](LICENSE-AGPL.txt).

If you distribute FoxNet code, or let players use a modified version on your server, you must offer them the complete source code of your version as the AGPL requires.

Not covered by the AGPL:
- Code based on [F-DDrace](https://github.com/fokkonaut/F-DDrace), Copyright (C) 2019-2026 fokkonaut (zlib license, same terms as in [license.txt](license.txt)):
  - `src/game/server/foxnet/entities/custom_projectile.*`
  - `src/game/server/foxnet/vehicles/snake.*`
  - `src/game/server/foxnet/entities/text`, original version by fstd, improved by jupeyy
  - `epic_circle.*`, `lovely.*`, `rotating_ball.*` and `staff_ind.*` in `src/game/server/foxnet/cosmetics`, original versions by ReiTw
- `src/game/server/foxnet/components/scripting`, based on the ChaiScript integration from T-Client, which keeps its original license
- `src/game/server/foxnet/fontconvert.*`, co-authored by ByFox
- `src/game/server/foxnet/integration/motion_abi.h`, the interface shared with the antibot module (zlib license, see [license.txt](license.txt))
- Third-party code in `src/engine/external` and `ddnet-libs`, which keeps its own licenses

FoxNet versions published before this section was added remain available under the license they were published with.
