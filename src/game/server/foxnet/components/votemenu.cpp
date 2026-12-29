// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox, heavily inspired by Fokkonauts implementation

#include "votemenu.h"

#include "shop.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/console.h>
#include <engine/message.h>
#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/gamecore.h>
#include <game/server/entities/character.h>
#include <game/server/foxnet/components/accounts/accounts.h>
#include <game/server/foxnet/fontconvert.h>
#include <game/server/foxnet/item_registry.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/player.h>
#include <game/server/teams.h>
#include <game/version.h>
#include <game/voting.h>

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

constexpr const char *RAINBOW_SPEED = "Rainbow Speed";

constexpr const char *SETTINGS_DEFAULT_PAGE = "Default Page:";

constexpr const char *SETTINGS_AUTO_LOGIN = "Auto Login";
constexpr const char *SETTINGS_SPAWN_SOLO = "Use spawn-solo";
constexpr const char *SETTINGS_HIDE_POWERUPS = "Hide PowerUps";
constexpr const char *SETTINGS_HIDE_DISTRACTING_EFFECTS = "Hide Distracting Effects";

constexpr const char *SETTINGS_FAST_INPUTS = "Using Fast Inputs?";

constexpr const char *SETTINGS_HIDE_WEAPON_DROPS = "Hide Weapon drops";
constexpr const char *SETTINGS_ALLOW_DROPPING_WEAPONS = "Allow dropping weapons with F4";

constexpr const char *SETTINGS_COSMETICS_ANY = "Any Type";
constexpr const char *SETTINGS_COSMETICS_RAINBOW = "Rainbow";
constexpr const char *SETTINGS_COSMETICS_GUNS = "Guns";
constexpr const char *SETTINGS_COSMETICS_GUNHITS = "Gun Hits";
constexpr const char *SETTINGS_COSMETICS_DEATHS = "Deaths";
constexpr const char *SETTINGS_COSMETICS_TRAILS = "Trails";
constexpr const char *SETTINGS_COSMETICS_HATS = "Hats";
constexpr const char *SETTINGS_COSMETICS_EFFECTS = "Effects";
constexpr const char *SETTINGS_COSMETICS_PETS = "Pets";

constexpr const char *SETTINGS_0_ROTATION = "0°";
constexpr const char *SETTINGS_90_ROTATION = "90°";
constexpr const char *SETTINGS_180_ROTATION = "180°";
constexpr const char *SETTINGS_270_ROTATION = "270°";

constexpr const char *TEAM_LOAD_SAVED = "Change to saved settings";

// Admin SubPages
constexpr const char *ADMIN_UTIL = "Util Page";
constexpr const char *ADMIN_MISC = "Misc Page";

// Admin Util
constexpr const char *ADMIN_UTIL_VANISH = "Vanish";

constexpr const char *ADMIN_UTIL_INVINCIBLE = "Invincible";
constexpr const char *ADMIN_UTIL_SPIDERHOOK = "Spider Hook";
constexpr const char *ADMIN_UTIL_PASSIVE = "Passive";

constexpr const char *ADMIN_UTIL_TELEKINESIS = "Telekinesis";
constexpr const char *ADMIN_UTIL_TELEK_IMMUNITY = "Telekinesis Immunity";

constexpr const char *ADMIN_UTIL_COLLIDABLE = "Collidable";
constexpr const char *ADMIN_UTIL_HITTABLE = "Hittable";
constexpr const char *ADMIN_UTIL_HOOKABLE = "Hookable";

// Admin Misc
constexpr const char *ADMIN_MISC_SNAKE = "Snake";
constexpr const char *ADMIN_MISC_UFO = "Ufo";
constexpr const char *ADMIN_MISC_SPIDER = "Spider";

constexpr const char *ADMIN_MISC_OBFUSCATED = "Obfuscate Name";
constexpr const char *ADMIN_MISC_IGN_KILL_BORDER = "Ignore Kill Border";

constexpr const char *ADMIN_MISC_HEARTGUN = "Heart Gun";
constexpr const char *ADMIN_MISC_LIGHTSABER = "Lightsaber";
constexpr const char *ADMIN_MISC_PORTALGUN = "Portal gun";

// Mailbox
constexpr const char *MAIL_ONLY_UNREAD = "Only show unread mails";

constexpr const char *MAIL_MARK_ALL_READ = "✔ Mark all as read";
constexpr const char *MAIL_CLAIM_ALL_REWARDS = "⬇️ Claim all Rewards";
constexpr const char *MAIL_DELETE_ALL_READ = "✘ Delete all read Mails";

constexpr const char *MAIL_CLAIM_REWARD = "⬇️ Claim Reward";
constexpr const char *MAIL_DELETE = "✘ Delete Mail";

// Shop
constexpr const char *SHOP_ONLY_AFFORDABLE = "Only show Affordable Items";

// Advent calendar. Today's unopened door is the only clickable row and the only
// one carrying the open marker, so the click identifies itself without an index.
// Vanilla DDNet ships no emoji font, see data/fonts/index.json, so it gets
// markers DejaVu Sans can draw. ✔ and ✘ are in DejaVu, those need no variant.
constexpr const char *ADVENT_OPEN_MARKER = "🎁";
constexpr const char *ADVENT_OPEN_MARKER_PLAIN = "★";
constexpr const char *ADVENT_LOCKED_MARKER = "🔒";
constexpr const char *ADVENT_LOCKED_MARKER_PLAIN = "□";
constexpr const char *ADVENT_HIDDEN_REWARD = "???";

// Navigation
constexpr const char *MAIN_MENU_PAGE = "↩ Main Menu ↩";
constexpr const char *BACKPAGE = "↩ Back ↩";

// Stable suffix of the profile multiplier line; clicking it opens the Boosters page
constexpr const char *MULTIPLIER_LABEL = "XP & Money";

// Info Page
constexpr const char *INFO_DISCORD = "Discord:";
constexpr const char *INFO_CONTRIBUTE = "Contribute:";

constexpr const char *INFO_ACCOUNTS = "Accounts";
constexpr const char *INFO_LEVELING = "Leveling";

template<size_t N, size_t M>
constexpr auto concat(
	const std::array<std::string_view, N> &a,
	const std::array<std::string_view, M> &b)
{
	std::array<std::string_view, N + M> result{};

	for(size_t i = 0; i < N; ++i)
		result[i] = a[i];

	for(size_t i = 0; i < M; ++i)
		result[N + i] = b[i];

	return result;
}

constexpr std::array<std::string_view, 11> VotePrefixes = {"•", "─", "➤", ">", "›", "⇨", "‣", "⁃", "◆", "◇", "│"};

constexpr size_t LongestVotePrefix()
{
	size_t Longest = 0;
	for(const auto &Prefix : VotePrefixes)
		Longest = Prefix.size() > Longest ? Prefix.size() : Longest;
	return Longest;
}
// AddVoteText appends a prefix and a space, MAX_VOTE_LENGTH is derived from this
static_assert((int)LongestVotePrefix() + 1 <= MAX_VOTE_PREFIX_LENGTH, "MAX_VOTE_PREFIX_LENGTH is too small for VotePrefixes");

constexpr std::array<std::string_view, 3> ExtraPrefixes = {
	"☒", "☐", "╭"};

constexpr auto VotePrefixesToClean = concat(VotePrefixes, ExtraPrefixes);

static const char *str_skip_voting_menu_prefixes(const char *pVote)
{
	if(!pVote || !pVote[0])
		return 0;

	const char *pTemp = pVote;
	while(true)
	{
		bool Break = true;
		for(size_t p = 0; p < VotePrefixesToClean.size(); p++)
		{
			const char *pPrefix = str_utf8_find_nocase(pTemp, VotePrefixesToClean[p].data());
			if(pPrefix)
			{
				int NewCursor = str_utf8_forward(pPrefix, 0);
				if(NewCursor != 0)
				{
					pTemp = pPrefix + NewCursor;
					Break = false;
					break;
				}
			}
		}
		if(Break)
			break;
	}

	return str_skip_whitespaces_const(pTemp);
}

void CVoteMenu::OnConsoleInit()
{
	str_copy(m_aPages[PAGE_MAIN], ConvertToSmallCaps("Main Menu")); // Not shown

	str_copy(m_aPages[PAGE_BOOSTERS], ConvertToSmallCaps("Boosters"));
	str_copy(m_aPages[PAGE_ADVENT], ConvertToSmallCaps("Advent Calendar"));
	str_copy(m_aPages[PAGE_QUESTS], ConvertToSmallCaps("Quests"));
	str_copy(m_aPages[PAGE_SERVERINFO], ConvertToSmallCaps("Info"));
	str_copy(m_aPages[PAGE_VOTES], ConvertToSmallCaps("Votes"));
	str_copy(m_aPages[PAGE_SETTINGS], ConvertToSmallCaps("Settings"));
	str_copy(m_aPages[PAGE_SHOP], ConvertToSmallCaps("Shop"));
	str_copy(m_aPages[PAGE_INVENTORY], ConvertToSmallCaps("Inventory"));
	str_copy(m_aPages[PAGE_MAILBOX], ConvertToSmallCaps("Mailbox"));
	str_copy(m_aPages[PAGE_TEAM], ConvertToSmallCaps("Team Settings"));
	str_copy(m_aPages[PAGE_ADMIN], ConvertToSmallCaps("Admin"));
}

bool CVoteMenu::OnCallVote(const CNetMsg_Cl_CallVote *pMsg, int ClientId)
{
	if(!g_Config.m_SvCustomVoteMenu)
		return false;

	if(str_comp_nocase(pMsg->m_pType, "option") != 0)
		return false;

	const char *pVote = str_skip_voting_menu_prefixes(pMsg->m_pValue);

	if(!pVote || IsOption(pVote, ""))
		return true;

	// The chooser lists page names, which would otherwise navigate
	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	if(GetPage(ClientId) == PAGE_SETTINGS && GetSubPage(ClientId) == SUB_SETTINGS_DEFAULT_PAGE && Acc.m_LoggedIn)
	{
		for(int i = 0; i < NUM_PAGES; i++)
		{
			if(IsDefaultPageEligible(i) && IsOption(pVote, m_aPages[i]))
			{
				Acc.m_Configs.m_DefaultPage = i;
				GameServer()->ClearVotes(ClientId);
				return true;
			}
		}
	}

	for(int i = 0; i < NUM_PAGES; i++)
	{
		if(IsOptionWithSuffix(pVote, m_aPages[i]))
		{
			if(!IsPageAllowed(ClientId, i))
				return true;

			SetPage(ClientId, i);
			return true;
		}
	}

	// Clicking the profile multiplier line opens the Boosters breakdown page
	if(str_find(pVote, MULTIPLIER_LABEL) && IsPageAllowed(ClientId, PAGE_BOOSTERS))
	{
		SetPage(ClientId, PAGE_BOOSTERS);
		return true;
	}

	if(IsCustomVoteOption(pMsg, ClientId))
	{
		GameServer()->ClearVotes(ClientId);
		return true;
	}
	return false;
}

bool CVoteMenu::IsCustomVoteOption(const CNetMsg_Cl_CallVote *pMsg, int ClientId)
{
	CVoteMenu::CClientData &Data = m_aClientData[ClientId];
	const int Page = Data.m_Page;
	const int SubPage = Data.m_aSubPage[Page];
	const char *pVote = str_skip_voting_menu_prefixes(pMsg->m_pValue);
	const char *pReason = pMsg->m_pReason;

	std::optional<int> ReasonInt = std::nullopt;
	if(pReason[0] && str_isallnum(pReason))
		ReasonInt = str_toint(pReason);

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	CCharacter *pChr = pPlayer->GetCharacter();

	if(!pVote || !pPlayer)
		return false;

	if(Page < 0 || Page >= NUM_PAGES)
		return false;

	if(!IsPageAllowed(ClientId, Page))
	{
		SetPage(ClientId, PAGE_MAIN);
		return true;
	}

	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];

	if(IsOption(pVote, MAIN_MENU_PAGE))
	{
		SetPage(ClientId, 0);
		SetSubPage(ClientId, 0);
		return true;
	}
	if(IsOption(pVote, BACKPAGE))
	{
		if(Page == PAGE_ADMIN)
		{
			SetPage(ClientId, PAGE_MAIN);
			return true;
		}

		if(Page == PAGE_SERVERINFO)
		{
			if(SubPage == SUB_INFO_MAIN)
				SetPage(ClientId, PAGE_MAIN);
			SetSubPage(ClientId, SUB_INFO_MAIN);
			return true;
		}

		int WantedSubPage = SubPage - 1;
		if(WantedSubPage < 0)
		{
			WantedSubPage = 0;
			SetPage(ClientId, PAGE_MAIN);
		}

		SetSubPage(ClientId, WantedSubPage);
		return true;
	}

	if(Page == PAGE_VOTES)
		return false;

	if(!IsPageAllowed(ClientId, Page))
	{
		return false;
	}

	if(Page == PAGE_MAIN)
	{
		// Nothing
	}
	else if(Page == PAGE_TEAM)
	{
		CGameTeams &Teams = GameServer()->m_pController->Teams();
		if(IsOption(pVote, TEAM_LOAD_SAVED))
		{
			if(Acc.m_LoggedIn && Teams.IsCaptain(ClientId))
				Teams.LoadSavedTeamSettings(ClientId);
			return true;
		}
		for(int i = 0; i < NUM_TEAM_SETTINGS; i++)
		{
			if(!IsOption(pVote, g_aTeamSettingInfos[i].m_pDescription))
				continue;
			if(Teams.IsCaptain(ClientId))
				Teams.ChangeTeamSetting(ClientId, (ETeamSetting)i, !Teams.TeamSettings(Teams.m_Core.Team(ClientId)).m_aAllowed[i]);
			else
				GameServer()->SendChatTarget(ClientId, "Only the team captain can change the team settings.");
			return true;
		}
	}
	else if(Page == PAGE_SETTINGS)
	{
		if(Acc.m_LoggedIn && IsOptionWithSuffix(pVote, SETTINGS_DEFAULT_PAGE))
		{
			SetSubPage(ClientId, SUB_SETTINGS_DEFAULT_PAGE);
			return true;
		}

		if(Acc.m_LoggedIn && IsOption(pVote, SETTINGS_AUTO_LOGIN))
		{
			Acc.m_Configs.m_AutoLogin = !Acc.m_Configs.m_AutoLogin;
			return true;
		}
		if(IsOption(pVote, SETTINGS_HIDE_POWERUPS))
		{
			pPlayer->SetHidePowerUps(!pPlayer->Acc()->m_Configs.m_HidePowerUps);
			return true;
		}
		if(IsOption(pVote, SETTINGS_SPAWN_SOLO))
		{
			pPlayer->SetUseSpawnSolo(!Acc.m_Configs.m_UseSpawnSolo);
			return true;
		}
		if(IsOption(pVote, SETTINGS_HIDE_DISTRACTING_EFFECTS))
		{
			pPlayer->SetHideDistractingEffects(!Acc.m_Configs.m_HideDistractingEffects);
			return true;
		}
		if(IsOption(pVote, SETTINGS_FAST_INPUTS))
		{
			const char *pClient = Server()->ClientName(ClientId);

			if(!str_comp(pClient, "DDNet")) // DDNet doesn't have fast inputs
			{
				Acc.m_Configs.m_FastInputs = false;
				GameServer()->SendChatTarget(ClientId, "DDNet Client does not have Fast Inputs.");
				GameServer()->SendChatTarget(ClientId, "Download a Custom Client like:");
				GameServer()->SendChatTarget(ClientId, "'entityclient.net', 'tclient.app'");
				return true;
			}

			Acc.m_Configs.m_FastInputs = !Acc.m_Configs.m_FastInputs;
			return true;
		}

		if(IsOption(pVote, SETTINGS_HIDE_WEAPON_DROPS))
		{
			Acc.m_Configs.m_ShowWeaponDrops = !Acc.m_Configs.m_ShowWeaponDrops;
			return true;
		}
		if(Acc.m_LoggedIn && IsOption(pVote, SETTINGS_ALLOW_DROPPING_WEAPONS))
		{
			Acc.m_Configs.m_WeaponDropsUsingVoteNo = !Acc.m_Configs.m_WeaponDropsUsingVoteNo;
			return true;
		}

		if(IsOption(pVote, SETTINGS_COSMETICS_ANY))
		{
			Acc.m_Configs.ToggleCosmetics();
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_RAINBOW))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowRainbow = !Acc.m_Configs.m_Cosmetics.m_ShowRainbow;
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_GUNS))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowGuns = !Acc.m_Configs.m_Cosmetics.m_ShowGuns;
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_GUNHITS))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowIndicators = !Acc.m_Configs.m_Cosmetics.m_ShowIndicators;
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_DEATHS))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowDeaths = !Acc.m_Configs.m_Cosmetics.m_ShowDeaths;
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_TRAILS))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowTrails = !Acc.m_Configs.m_Cosmetics.m_ShowTrails;
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_HATS))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowHats = !Acc.m_Configs.m_Cosmetics.m_ShowHats;
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_EFFECTS))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowEffects = !Acc.m_Configs.m_Cosmetics.m_ShowEffects;
			return true;
		}
		if(IsOption(pVote, SETTINGS_COSMETICS_PETS))
		{
			Acc.m_Configs.m_Cosmetics.m_ShowPets = !Acc.m_Configs.m_Cosmetics.m_ShowPets;
			return true;
		}

		if(IsOption(pVote, SETTINGS_0_ROTATION))
		{
			Acc.m_Configs.m_HatItemFlags = 0;
			return true;
		}
		if(IsOption(pVote, SETTINGS_90_ROTATION))
		{
			Acc.m_Configs.m_HatItemFlags = PICKUPFLAG_ROTATE | PICKUPFLAG_XFLIP | PICKUPFLAG_YFLIP;
			return true;
		}
		if(IsOption(pVote, SETTINGS_180_ROTATION))
		{
			Acc.m_Configs.m_HatItemFlags = PICKUPFLAG_XFLIP | PICKUPFLAG_YFLIP;
			return true;
		}
		if(IsOption(pVote, SETTINGS_270_ROTATION))
		{
			Acc.m_Configs.m_HatItemFlags = PICKUPFLAG_ROTATE;
			return true;
		}
	}
	else if(Page == PAGE_ADVENT)
	{
		if(!g_Config.m_SvAccounts)
			return false;

		int Today = 0;
		if(!CAccounts::AdventWindow(&Today, nullptr))
		{
			SetPage(ClientId, PAGE_MAIN);
			return true;
		}

		// Only today's door carries an open marker, and ClaimAdventDay derives
		// the day itself, so nothing is read out of the description. Both
		// variants are accepted, a client can announce itself between the page
		// being drawn and the click. A missed or still locked door is swallowed
		// here rather than falling through.
		if(IsOptionWithSuffix(pVote, ADVENT_OPEN_MARKER) || IsOptionWithSuffix(pVote, ADVENT_OPEN_MARKER_PLAIN))
			GameServer()->m_AccountManager.ClaimAdventDay(ClientId, Today);
		return true;
	}
	else if(Page == PAGE_MAILBOX)
	{
		if(!g_Config.m_SvAccounts)
			return false;

		if(SubPage == SUB_MAILBOX_MAIN)
		{
			if(IsOption(pVote, MAIL_ONLY_UNREAD))
			{
				Data.m_OnlyUnreadMails = !Data.m_OnlyUnreadMails;
				return true;
			}

			if(IsOption(pVote, MAIL_MARK_ALL_READ))
			{
				for(auto &Mail : Acc.m_MailBox.m_vMails)
					Mail.m_Unread = false;
				GameServer()->m_AccountManager.MarkAllMailsRead(Acc.m_aUsername);
				return true;
			}

			if(IsOption(pVote, MAIL_CLAIM_ALL_REWARDS))
			{
				for(auto &Mail : Acc.m_MailBox.m_vMails)
				{
					const bool HasUnclaimedReward = !Mail.m_UsedCmd && !Mail.m_ClaimPending && Mail.m_aCmdName[0] && Mail.m_aCmd[0];
					if(HasUnclaimedReward)
						ClaimMailReward(ClientId, Mail.m_MailId, false);
				}
				return true;
			}
			if(IsOption(pVote, MAIL_DELETE_ALL_READ))
			{
				auto &Mails = Acc.m_MailBox.m_vMails;
				for(int i = (int)Mails.size() - 1; i >= 0; --i)
				{
					const CMailBox::CMail &Mail = Mails[i];
					const bool HasReward = Mail.m_aCmd[0] != '\0';
					const bool RewardClaimed = Mail.m_UsedCmd;

					if(!Mail.m_Unread && (!HasReward || RewardClaimed))
					{
						Mails.erase(Mails.begin() + i);
					}
				}
				GameServer()->m_AccountManager.DeleteAllReadMails(Acc.m_aUsername);
				return true;
			}

			for(int i = 0; i < (int)Acc.m_MailBox.m_vMails.size(); i++)
			{
				char aBuf[VOTE_DESC_LENGTH];
				str_format(aBuf, sizeof(aBuf), "%d.", i + 1);

				if(str_startswith(pVote, aBuf))
				{
					str_copy(Data.m_aMetaData, std::to_string(i).c_str());
					SetSubPage(ClientId, SUB_MAILBOX_VIEW);

					if(Acc.m_MailBox.m_vMails[i].m_Unread)
						GameServer()->m_AccountManager.SetMailRead(Acc.m_aUsername, Acc.m_MailBox.m_vMails[i].m_MailId, true);
					Acc.m_MailBox.m_vMails[i].m_Unread = false;
					return true;
				}
			}
		}
		else if(SubPage == SUB_MAILBOX_VIEW)
		{
			if(!Data.m_aMetaData[0])
				return false;

			int MailIdx = str_toint(Data.m_aMetaData);
			if(MailIdx < 0 || MailIdx >= (int)Acc.m_MailBox.m_vMails.size())
				return false;

			CMailBox::CMail &TargetMail = Acc.m_MailBox.m_vMails[MailIdx];

			if(IsOption(pVote, MAIL_CLAIM_REWARD))
			{
				if(TargetMail.m_UsedCmd)
				{
					GameServer()->SendChatTarget(ClientId, "This mails rewards have already been claimed.");
				}
				else if(TargetMail.m_ClaimPending)
				{
					GameServer()->SendChatTarget(ClientId, "This mail reward claim is still being processed.");
				}
				else
					ClaimMailReward(ClientId, TargetMail.m_MailId);

				return true;
			}
			if(IsOption(pVote, MAIL_DELETE))
			{
				GameServer()->m_AccountManager.DeleteMail(Acc.m_aUsername, TargetMail.m_MailId);
				Acc.m_MailBox.m_vMails.erase(Acc.m_MailBox.m_vMails.begin() + MailIdx);
				SetSubPage(ClientId, SUB_MAILBOX_MAIN);
				return true;
			}
		}
	}
	else if(Page == PAGE_SHOP)
	{
		if(!g_Config.m_SvAccounts)
			return false;

		if(IsOption(pVote, SHOP_ONLY_AFFORDABLE))
		{
			Data.m_OnlyAffordable = !Data.m_OnlyAffordable;
			return true;
		}
		if(SubPage == SUB_SHOP_MAIN)
		{
			for(int i = 0; i < (int)EItemType::COUNT; i++)
			{
				EItemType Type = static_cast<EItemType>(i);
				const char *pTypeName = ItemTypeToName(Type);
				if(IsOptionWithSuffix(pVote, pTypeName))
				{
					str_copy(Data.m_aMetaData, pTypeName);
					SetSubPage(ClientId, SUB_SHOP_SELECT);
				}
			}
		}
		else if(SubPage == SUB_SHOP_SELECT)
		{
			for(const auto &kv : GameServer()->m_Shop.Registry().Map())
			{
				const CItemConfig &Item = kv.second;
				if(IsOption(Item.m_pName, ""))
					continue;
				if(Item.m_Price == UnbuyablePrice)
					continue;
				const char *pVoteName = Item.m_pName;

				if(IsOptionWithSuffix(pVote, pVoteName))
				{
					Data.m_pLastItemInfo = &Item;
					SetSubPage(ClientId, SUB_SHOP_ITEMINFO);
					return true;
				}
			}
		}
		else if(SubPage == SUB_SHOP_ITEMINFO)
		{
			if(Data.m_pLastItemInfo && IsOption(pVote, FormatItemVote(pPlayer, *Data.m_pLastItemInfo)))
			{
				GameServer()->m_Shop.BuyItem(pPlayer, Data.m_pLastItemInfo->m_pName);
				SetSubPage(ClientId, SUB_SHOP_MAIN);
				return true;
			}
		}
	}
	else if(Page == PAGE_INVENTORY)
	{
		if(!g_Config.m_SvAccounts)
			return false;
		if(IsOptionWithSuffix(pVote, RAINBOW_SPEED))
		{
			if(ReasonInt.has_value())
			{
				int Val = std::clamp(ReasonInt.value(), 1, 20);
				pPlayer->Cosmetics()->m_RainbowSpeed = Val;
			}
			else
				GameServer()->SendChatTarget(ClientId, "Please specify the rainbow speed using the reason field");
			return true;
		}
		const char *pEmoticonGunName = GameServer()->m_Shop.GetItemName(EItemId::EmoticonGun);
		if(IsOptionWithSuffix(pVote, pEmoticonGunName))
		{
			if(ReasonInt.has_value())
				pPlayer->UseItem(pEmoticonGunName, ReasonInt.value());
			else
				GameServer()->SendChatTarget(ClientId, "Please specify the emote type using the reason field (e.g '1' for oop emote)");
			return true;
		}

		// Options that use the reason field go above
		for(const auto &kv : GameServer()->m_Shop.Registry().Map())
		{
			const CItemConfig &Item = kv.second;

			if(IsOptionWithSuffix(pVote, Item.m_pName))
			{
				pPlayer->UseItem(Item.m_pName, -1);
				return true;
			}
		}
	}
	if(Page == PAGE_SERVERINFO)
	{
		if(g_Config.m_SvAccounts)
		{
			if(IsOption(pVote, INFO_ACCOUNTS))
			{
				SetSubPage(ClientId, SUB_INFO_ACCOUNTS);
				return true;
			}
			if(IsOption(pVote, INFO_LEVELING))
			{
				SetSubPage(ClientId, SUB_INFO_LEVELING);
				return true;
			}
		}
		if(IsOptionWithSuffix(pVote, INFO_CONTRIBUTE))
		{
			GameServer()->SendChatTarget(ClientId, g_Config.m_SvGithubRepo);
			return true;
		}
		else if(IsOptionWithSuffix(pVote, INFO_DISCORD))
		{
			GameServer()->SendChatTarget(ClientId, g_Config.m_SvDiscordLink);
			return true;
		}
	}
	if(Page == PAGE_ADMIN)
	{
		if(IsOption(pVote, ADMIN_UTIL))
		{
			SetSubPage(ClientId, SUB_ADMIN_UTIL);
			return true;
		}
		if(IsOption(pVote, ADMIN_MISC))
		{
			SetSubPage(ClientId, SUB_ADMIN_MISC);
			return true;
		}

		if(SubPage == SUB_ADMIN_UTIL)
		{
			if(IsOption(pVote, ADMIN_UTIL_INVINCIBLE))
			{
				if(pChr)
					pChr->SetInvincible(!pChr->Core()->m_Invincible);
				return true;
			}
			if(IsOption(pVote, ADMIN_UTIL_VANISH))
			{
				pPlayer->m_Vanish = !pPlayer->m_Vanish;
				return true;
			}
			if(IsOption(pVote, ADMIN_UTIL_SPIDERHOOK))
			{
				pPlayer->m_SpiderHook = !pPlayer->m_SpiderHook;
				return true;
			}
			if(IsOption(pVote, ADMIN_UTIL_PASSIVE))
			{
				if(pChr)
					pChr->SetPassive(!pChr->Core()->m_Passive);
				return true;
			}

			if(IsOption(pVote, ADMIN_UTIL_TELEKINESIS))
			{
				if(pChr)
					pChr->GiveWeapon(WEAPON_TELEKINESIS, pChr->GetWeaponGot(WEAPON_TELEKINESIS));
				return true;
			}
			if(IsOption(pVote, ADMIN_UTIL_TELEK_IMMUNITY))
			{
				pPlayer->SetTelekinesisImmunity(!pPlayer->m_TelekinesisImmunity);
				return true;
			}

			if(IsOption(pVote, ADMIN_UTIL_COLLIDABLE))
			{
				if(pChr)
					pChr->SetCollidable(!pChr->Core()->m_Collidable);
				return true;
			}
			if(IsOption(pVote, ADMIN_UTIL_HITTABLE))
			{
				if(pChr)
					pChr->SetHittable(!pChr->Core()->m_Hittable);
				return true;
			}
			if(IsOption(pVote, ADMIN_UTIL_HOOKABLE))
			{
				if(pChr)
					pChr->SetHookable(!pChr->Core()->m_Hookable);
				return true;
			}
		}

		if(SubPage == SUB_ADMIN_MISC)
		{
			if(IsOption(pVote, ADMIN_MISC_SNAKE) && pChr)
			{
				pChr->SetSnake(!pChr->m_Snake.Active());
				return true;
			}

			if(IsOption(pVote, ADMIN_MISC_UFO) && pChr)
			{
				pChr->SetUfo(!pChr->m_Ufo.Active());
				return true;
			}

			if(IsOption(pVote, ADMIN_MISC_SPIDER) && pChr)
			{
				pChr->SetSpider(!pChr->m_Spider.Active());
				return true;
			}

			if(IsOption(pVote, ADMIN_MISC_IGN_KILL_BORDER))
			{
				pPlayer->m_IgnoreGamelayer = !pPlayer->m_IgnoreGamelayer;
				return true;
			}
			if(IsOption(pVote, ADMIN_MISC_OBFUSCATED))
			{
				pPlayer->SetObfuscated(!pPlayer->m_Obfuscated);
				return true;
			}
			if(IsOption(pVote, ADMIN_MISC_HEARTGUN))
			{
				if(pChr)
				{
					pChr->GiveWeapon(WEAPON_HEARTGUN, pChr->GetWeaponGot(WEAPON_HEARTGUN));
					pChr->SetActiveWeapon(WEAPON_HEARTGUN);
				}
				return true;
			}
			if(IsOption(pVote, ADMIN_MISC_LIGHTSABER))
			{
				if(pChr)
				{
					pChr->GiveWeapon(WEAPON_LIGHTSABER, pChr->GetWeaponGot(WEAPON_LIGHTSABER));
					pChr->SetActiveWeapon(WEAPON_LIGHTSABER);
				}
				return true;
			}
			if(IsOption(pVote, ADMIN_MISC_PORTALGUN))
			{
				if(pChr)
				{
					pChr->GiveWeapon(WEAPON_PORTALGUN, pChr->GetWeaponGot(WEAPON_PORTALGUN));
					pChr->SetActiveWeapon(WEAPON_PORTALGUN);
				}
				return true;
			}
		}
	}

	if(Page != PAGE_VOTES)
		return true;
	return false;
}

void CVoteMenu::OnTick()
{
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			return;
		if(Server()->ClientSlotEmpty(ClientId) || !GameServer()->m_apPlayers[ClientId])
			continue;

		CClientData &Data = m_aClientData[ClientId];
		if(Data.m_AwaitMailExpireTick != -1 && Server()->Tick() >= Data.m_AwaitMailExpireTick)
		{
			// The mail never arrived, the database write must have failed
			Data.m_aAwaitMailSubject[0] = '\0';
			Data.m_AwaitMailExpireTick = -1;
		}

		if((GameServer()->m_apPlayers[ClientId]->m_PlayerFlags & PLAYERFLAG_IN_MENU) && !(GameServer()->m_apPlayers[ClientId]->m_PrevPlayerFlags & PLAYERFLAG_IN_MENU))
			GameServer()->ClearVotes(ClientId); // Update the menu when the player opens it

		if(m_aClientData[ClientId].m_RetryTick == Server()->Tick() && m_aClientData[ClientId].m_RetryTick != -1)
		{
			if(GetPage(ClientId) == PAGE_VOTES)
				GameServer()->ClearVotes(ClientId);
			m_aClientData[ClientId].m_RetryTick = -1;
			continue;
		}

		if(GameServer()->m_apPlayers[ClientId]->m_PlayerFlags & PLAYERFLAG_IN_MENU)
			UpdatePages(ClientId);
	}
}

void CVoteMenu::OnClientEnter(int ClientId)
{
	// A custom client announces itself with a NETMSG_IAM_* message and they all
	// carry Noto Emoji. A client that announced nothing is vanilla DDNet.
	const bool CustomClient = str_comp(Server()->GetCustomClient(ClientId), "DDNet") != 0;
	const bool ClientRecentEnough = Server()->GetClientVersion(ClientId) >= 19050;
	m_aClientData[ClientId].m_EmojiSupport = CustomClient && ClientRecentEnough;
}

void CVoteMenu::OnClientDrop(int ClientId, const char *pReason)
{
	// The slot is handed to the next player as it is left here, nothing
	// re-initializes it on connect, so clear all of it
	m_aClientData[ClientId] = CClientData();
}

void CVoteMenu::UpdatePages(int ClientId)
{
	const int Page = GetPage(ClientId);

	bool Changes = false;

	if(!IsPageAllowed(ClientId, Page))
	{
		if(Page != PAGE_MAIN)
			SetPage(ClientId, PAGE_MAIN);
		return;
	}
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];
	CAccountSession &OldAcc = m_aClientData[ClientId].m_Account;

	if(pAcc->m_LoggedIn != m_aClientData[ClientId].m_Account.m_LoggedIn) // Check login status change
		Changes = true;

	if(Page == PAGE_VOTES)
		return;

	const float StatMultiplier = pPlayer->StatMultiplier();

	if(Page == PAGE_SETTINGS)
	{
		if(memcmp(&pAcc->m_Configs, &OldAcc.m_Configs, sizeof(pAcc->m_Configs)) != 0)
			Changes = true;
	}
	if(Page == PAGE_MAIN)
	{
		if(pAcc->m_Level != OldAcc.m_Level)
			Changes = true;
		if(pAcc->m_XP != OldAcc.m_XP)
			Changes = true;
		if(pAcc->m_Playtime != OldAcc.m_Playtime)
			Changes = true;
		if(pAcc->m_Money != OldAcc.m_Money)
			Changes = true;
		if(pAcc->m_Deaths != OldAcc.m_Deaths)
			Changes = true;
		if(StatMultiplier != m_aClientData[ClientId].m_StatMultiplier)
			Changes = true;
	}
	if(Page == PAGE_MAILBOX || Page == PAGE_MAIN)
	{
		if(pAcc->m_MailBox.m_vMails.size() != OldAcc.m_MailBox.m_vMails.size())
			Changes = true;
		else
		{
			for(size_t i = 0; i < pAcc->m_MailBox.m_vMails.size(); i++)
			{
				const CMailBox::CMail &NewMail = pAcc->m_MailBox.m_vMails[i];
				const CMailBox::CMail &OldMail = OldAcc.m_MailBox.m_vMails[i];
				if(NewMail.m_Unread != OldMail.m_Unread || NewMail.m_UsedCmd != OldMail.m_UsedCmd || NewMail.m_ClaimPending != OldMail.m_ClaimPending)
				{
					Changes = true;
					break;
				}
			}
		}
	}
	if(Page == PAGE_SHOP)
	{
		if(pAcc->m_Money != OldAcc.m_Money)
			Changes = true;
	}
	if(Page == PAGE_ADVENT || Page == PAGE_MAIN)
	{
		if(pAcc->m_AdventMask != OldAcc.m_AdventMask)
			Changes = true;
		if(pAcc->m_AdventYear != OldAcc.m_AdventYear)
			Changes = true;
		if(pAcc->m_AdventClaimPending != OldAcc.m_AdventClaimPending)
			Changes = true;

		// Redraw at the rollover, the page itself has nothing else to go by
		int Today = 0;
		CAccounts::AdventWindow(&Today, nullptr);
		if(Today != m_aClientData[ClientId].m_AdventDay)
		{
			m_aClientData[ClientId].m_AdventDay = Today;
			Changes = true;
		}
	}
	if(Page == PAGE_MAIN)
	{
		if(pAcc->m_QuestPeriod != OldAcc.m_QuestPeriod || memcmp(pAcc->m_aQuestClaimed, OldAcc.m_aQuestClaimed, sizeof(pAcc->m_aQuestClaimed)) != 0)
			Changes = true;
	}
	// Travel moves progress nearly every tick, so this only looks once per second
	if(Page == PAGE_QUESTS && Server()->Tick() % Server()->TickSpeed() == 0)
	{
		if(pAcc->m_QuestPeriod != OldAcc.m_QuestPeriod ||
			memcmp(pAcc->m_aQuestProgress, OldAcc.m_aQuestProgress, sizeof(pAcc->m_aQuestProgress)) != 0 ||
			memcmp(pAcc->m_aQuestClaimed, OldAcc.m_aQuestClaimed, sizeof(pAcc->m_aQuestClaimed)) != 0)
			Changes = true;

		const int64_t Minute = time(0) / 60;
		if(Minute != m_aClientData[ClientId].m_QuestMinute)
		{
			m_aClientData[ClientId].m_QuestMinute = Minute;
			Changes = true;
		}

		for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
		{
			const int64_t Completed = GameServer()->m_Quests.CompletedToday(Slot);
			if(Completed != m_aClientData[ClientId].m_aQuestCompletedToday[Slot])
			{
				m_aClientData[ClientId].m_aQuestCompletedToday[Slot] = Completed;
				Changes = true;
			}
		}
	}
	if(Page == PAGE_INVENTORY || Page == PAGE_ADMIN)
	{
		if(pAcc->m_Inventory.m_Map != OldAcc.m_Inventory.m_Map)
			Changes = true;
		if(memcmp(&pAcc->m_Inventory.m_Cosmetics, &OldAcc.m_Inventory.m_Cosmetics, sizeof(pAcc->m_Inventory.m_Cosmetics)) != 0)
			Changes = true;
	}
	if(Page == PAGE_TEAM)
	{
		const int Revision = GameServer()->m_pController->Teams().CaptainRevision();
		if(Revision != m_aClientData[ClientId].m_CaptainRevision)
		{
			m_aClientData[ClientId].m_CaptainRevision = Revision;
			Changes = true;
		}
	}
	if(Page == PAGE_MAIN)
	{
		const bool Listed = IsPageAllowed(ClientId, PAGE_TEAM);
		if(Listed != m_aClientData[ClientId].m_TeamPageListed)
		{
			m_aClientData[ClientId].m_TeamPageListed = Listed;
			Changes = true;
		}
	}
	if(Page == PAGE_BOOSTERS)
	{
		// Refresh once per second so the cycling Server Booster credit and the
		// PowerUp countdown stay up to date.
		if(Server()->Tick() % Server()->TickSpeed() == 0)
			Changes = true;
	}

	if(Changes)
	{
		m_aClientData[ClientId].m_Account = GameServer()->m_aAccounts[ClientId];
		m_aClientData[ClientId].m_Cosmetics = *pPlayer->Cosmetics();

		m_aClientData[ClientId].m_StatMultiplier = pPlayer->StatMultiplier();

		GameServer()->ClearVotes(ClientId);
	}
}

bool CVoteMenu::IsPageAllowed(int ClientId, int Page) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	if(Server()->ClientSlotEmpty(ClientId) || !GameServer()->m_apPlayers[ClientId])
		return false;

	if(Page < 0 || Page >= NUM_PAGES)
		return true;

	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];

	if(Page == PAGE_MAIN || Page == PAGE_SERVERINFO || Page == PAGE_SETTINGS || Page == PAGE_VOTES)
		return true;

	if(Page == PAGE_ADMIN && Server()->GetAuthedState(ClientId) >= AUTHED_MOD) // Allow Mod Access
		return true;

	if(pAcc->m_LoggedIn && (Page == PAGE_INVENTORY || Page == PAGE_MAILBOX || Page == PAGE_SHOP || Page == PAGE_BOOSTERS))
		return true;

	if(Page == PAGE_TEAM)
	{
		const CGameTeams &Teams = GameServer()->m_pController->Teams();
		return Teams.CaptainAvailable(Teams.m_Core.Team(ClientId));
	}

	// The page disappears once December is over
	if(Page == PAGE_ADVENT)
		return pAcc->m_LoggedIn && CAccounts::AdventWindow(nullptr, nullptr);

	if(Page == PAGE_QUESTS)
		return pAcc->m_LoggedIn && g_Config.m_SvDailyQuests && GameServer()->m_Quests.Period() >= 0;

	return false;
}

void CVoteMenu::PrepareVoteOptions(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	const int Page = GetPage(ClientId);
	if(Page < 0 || Page >= NUM_PAGES)
		return;

	if(Server()->ClientSlotEmpty(ClientId) || !GameServer()->m_apPlayers[ClientId])
		return;

	if(!g_Config.m_SvCustomVoteMenu)
	{
		m_vDescriptions.clear();
		PrepareNormalVotes(ClientId);
		SendVotes(ClientId, m_vDescriptions);
		return;
	}

	m_vDescriptions.clear();

	if(Page != PAGE_MAIN)
	{
		AddVoteText(MAIN_MENU_PAGE);
		AddVoteText(BACKPAGE);
		AddVoteSeparator();
	}

	switch(Page)
	{
	case PAGE_MAIN: PrepareMainMenu(ClientId); break;
	case PAGE_BOOSTERS: PrepareBoosters(ClientId); break;
	case PAGE_ADVENT: PrepareAdvent(ClientId); break;
	case PAGE_QUESTS: PrepareQuests(ClientId); break;
	case PAGE_VOTES: PrepareNormalVotes(ClientId); break;
	case PAGE_SETTINGS: PrepareSettings(ClientId); break;
	case PAGE_TEAM: PrepareTeam(ClientId); break;
	case PAGE_MAILBOX: PrepareMailbox(ClientId); break;
	case PAGE_SHOP: PrepareShop(ClientId); break;
	case PAGE_INVENTORY: PrepareInventory(ClientId); break;
	case PAGE_SERVERINFO: PrepareServerInfo(ClientId); break;
	case PAGE_ADMIN: PrepareAdmin(ClientId); break;
	}

	if(Page != PAGE_MAIN)
	{
		AddVoteSeparator();
		AddVoteText(BACKPAGE);
	}

	SendVotes(ClientId, m_vDescriptions);
}

void CVoteMenu::SendVotes(int ClientId, const std::vector<std::string> &vDescriptions)
{
	const int NumVotesToSend = vDescriptions.size();
	int TotalVotesSent = 0;

	CMsgPacker Msg(NETMSGTYPE_SV_VOTEOPTIONLISTADD);
	while(TotalVotesSent < NumVotesToSend)
	{
		const int VotesLeft = std::min(NumVotesToSend - TotalVotesSent, g_Config.m_SvSendVotesPerTick);
		Msg.AddInt(VotesLeft);

		int CurIndex = 0;

		while(CurIndex < VotesLeft)
		{
			Msg.AddString(vDescriptions.at(TotalVotesSent).c_str(), VOTE_DESC_LENGTH);
			CurIndex++;
			TotalVotesSent++;
		}

		if(!Server()->IsSixup(ClientId))
		{
			while(CurIndex < 15)
			{
				Msg.AddString("", VOTE_DESC_LENGTH);
				CurIndex++;
			}
		}
		Server()->SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
		Msg.Reset();
	}
}

int CVoteMenu::GetPage(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return PAGE_VOTES;
	return m_aClientData[ClientId].m_Page;
}

void CVoteMenu::SetPage(int ClientId, int Page)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(Page < 0 || Page >= NUM_PAGES)
		return;

	m_aClientData[ClientId].m_Page = Page;

	GameServer()->ClearVotes(ClientId);
}

void CVoteMenu::AwaitMail(int ClientId, const char *pSubject)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pSubject || !pSubject[0])
		return;

	CClientData &Data = m_aClientData[ClientId];
	str_copy(Data.m_aAwaitMailSubject, pSubject, sizeof(Data.m_aAwaitMailSubject));
	// Give up rather than yank the player into an unrelated mail much later
	Data.m_AwaitMailExpireTick = Server()->Tick() + 10 * Server()->TickSpeed();
}

void CVoteMenu::OnNewMail(int ClientId, int64_t MailId, const char *pSubject)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	CClientData &Data = m_aClientData[ClientId];
	if(!Data.m_aAwaitMailSubject[0] || str_comp(Data.m_aAwaitMailSubject, pSubject) != 0)
		return;

	Data.m_aAwaitMailSubject[0] = '\0';
	Data.m_AwaitMailExpireTick = -1;

	if(!IsPageAllowed(ClientId, PAGE_MAILBOX))
		return;

	const CMailBox &MailBox = GameServer()->m_aAccounts[ClientId].m_MailBox;
	int Index = -1;
	for(int i = 0; i < (int)MailBox.m_vMails.size(); i++)
	{
		if(MailBox.m_vMails[i].m_MailId == MailId)
		{
			Index = i;
			break;
		}
	}
	if(Index < 0)
		return;

	// The view page reads the index out of the metadata, and SetSubPage writes
	// into whichever page is current, so the page has to be set first
	str_copy(Data.m_aMetaData, std::to_string(Index).c_str(), sizeof(Data.m_aMetaData));
	SetPage(ClientId, PAGE_MAILBOX);
	SetSubPage(ClientId, SUB_MAILBOX_VIEW, true);
}

int CVoteMenu::GetSubPage(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return 0;
	const int Page = m_aClientData[ClientId].m_Page;
	return m_aClientData[ClientId].m_aSubPage[Page];
}

void CVoteMenu::SetSubPage(int ClientId, int SubPage, bool SendVotes)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	const int Page = m_aClientData[ClientId].m_Page;
	if(Page < 0 || Page >= NUM_PAGES)
		return;

	m_aClientData[ClientId].m_aSubPage[Page] = SubPage;
	if(SendVotes)
		GameServer()->ClearVotes(ClientId);
}

static void FormatMultiplier(char *pBuffer, size_t BufferSize, CPlayer *pPlayer, bool ArrowHead)
{
	str_format(pBuffer, BufferSize, "%s%.1fx %s", ArrowHead ? "› " : "", pPlayer->StatMultiplier(), MULTIPLIER_LABEL);
}

void CVoteMenu::PrepareMainMenu(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	if(Server()->ClientSlotEmpty(ClientId))
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];

	char aBuf[VOTE_DESC_LENGTH];
	if(g_Config.m_SvAccounts)
	{
		if(!pAcc->m_LoggedIn)
		{
			AddVoteText("You are not logged in.");
			AddVoteSeparator();
			AddVoteText("1 - use /register <Name> <Password>");
			AddVoteText("2 - login using /login <Name> <Password>");
			AddVoteSeparator();
		}
		else
		{
			AddVoteText(ConvertToSmallCaps("╭─────────    Profile"));
			str_format(aBuf, sizeof(aBuf), "│ Account Name: %s", pAcc->m_aUsername);
			AddVoteText(aBuf);
			str_format(aBuf, sizeof(aBuf), "│ Last Ign: %s", pAcc->m_aLastName);
			AddVoteText(aBuf);
			// Register Date
			if(pAcc->m_RegisterDate > 0)
			{
				str_timestamp_ex(pAcc->m_RegisterDate, aBuf, sizeof(aBuf), "│ Register Date: %Y-%m-%d");
				AddVoteText(aBuf);
			}
			else
			{
				AddVoteText("│ Register Date: n/a");
			}
			AddVoteText(ConvertToSmallCaps("├─────────   Stats"));
			str_format(aBuf, sizeof(aBuf), "│ Level [%" PRId64 "]", pAcc->m_Level);
			AddVoteText(aBuf);
			int64_t CurXp = pAcc->m_XP;
			int NeededXp = GameServer()->m_AccountManager.NeededXP((int)pAcc->m_Level);
			str_format(aBuf, sizeof(aBuf), "│ XP [%" PRId64 "/%d]", CurXp, NeededXp);
			AddVoteText(aBuf);
			str_format(aBuf, sizeof(aBuf), "│ Playtime: %s", FormatPlaytime(pAcc->m_Playtime));
			AddVoteText(aBuf);
			str_format(aBuf, sizeof(aBuf), "│ Money: $%" PRId64, pAcc->m_Money);
			AddVoteText(aBuf);
			str_format(aBuf, sizeof(aBuf), "│ Deaths: %" PRId64, pAcc->m_Deaths);
			AddVoteText(aBuf);
			AddVoteText(ConvertToSmallCaps("├─────────   Boosters"));
			FormatMultiplier(aBuf, sizeof(aBuf), pPlayer, true);
			AddVoteText(aBuf, EPrefix::LONG_LINE);
			AddVoteText("╰────────────────────");
			AddVoteSeparator();
		}
	}
	for(int i = 0; i < NUM_PAGES; i++)
	{
		if(!IsPageAllowed(ClientId, i))
			continue;
		if(i == PAGE_MAIN)
			continue;
		if(i == PAGE_BOOSTERS)
			continue; // Reached via the profile multiplier line, not the page list

		std::string PageName = m_aPages[i];

		if(i == PAGE_MAILBOX)
		{
			int UnreadMails = 0;
			for(const auto &Mail : pAcc->m_MailBox.m_vMails)
			{
				const bool HasUnclaimedReward = !Mail.m_UsedCmd && Mail.m_aCmdName[0] && Mail.m_aCmd[0];

				if(Mail.m_Unread || HasUnclaimedReward)
					UnreadMails++;
			}
			if(UnreadMails > 0)
				PageName += " [" + std::to_string(UnreadMails) + "]";
		}

		if(i == PAGE_ADVENT)
		{
			int Today = 0;
			int64_t Year = 0;
			if(CAccounts::AdventWindow(&Today, &Year))
			{
				const int Mask = pAcc->m_AdventYear == Year ? pAcc->m_AdventMask : 0;
				if(!(Mask & (1 << (Today - 1))))
					PageName += " [!]";
			}
		}

		if(i == PAGE_QUESTS && pAcc->m_QuestPeriod == GameServer()->m_Quests.Period())
		{
			int Total = 0;
			int Done = 0;
			for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
			{
				if(!GameServer()->m_Quests.Quest(Slot).Valid())
					continue;
				Total++;
				Done += pAcc->m_aQuestClaimed[Slot];
			}
			PageName += " [" + std::to_string(Done) + "/" + std::to_string(Total) + "]";
		}

		AddVoteText(PageName.c_str(), EPrefix::SMALL_GREATER_THAN);
	}
}

void CVoteMenu::PrepareBoosters(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	if(Server()->ClientSlotEmpty(ClientId))
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	if(!pPlayer->Acc()->m_LoggedIn)
		return;

	char aBuf[VOTE_DESC_LENGTH];

	AddVoteText(ConvertToSmallCaps("╭────────   Total Booster"));
	FormatMultiplier(aBuf, sizeof(aBuf), pPlayer, false);
	AddVoteText(aBuf, EPrefix::LONG_LINE);
	AddVoteText(ConvertToSmallCaps("├───────   Listed"));

	bool AnyBooster = false;

	// Weekend boost applies to everyone
	if(GameServer()->IsWeekend())
	{
		AddVoteText("│ +1.0x Weekend Boost");
		AnyBooster = true;
	}

	// PowerUp boost is global and time-limited
	if(GameServer()->m_BoostData.m_Ticks > 0)
	{
		const int Seconds = GameServer()->m_BoostData.m_Ticks / Server()->TickSpeed();
		const float Boost = GameServer()->m_BoostData.m_Boost;
		if(Seconds >= 3600)
			str_format(aBuf, sizeof(aBuf), "│ +%.1fx PowerUp Booster for %.1f Hours", Boost, Seconds / 3600.0f);
		else if(Seconds >= 60)
			str_format(aBuf, sizeof(aBuf), "│ +%.1fx PowerUp Booster for %.1f Minutes", Boost, Seconds / 60.0f);
		else
			str_format(aBuf, sizeof(aBuf), "│ +%.1fx PowerUp Booster for %d Seconds", Boost, Seconds);
		AddVoteText(aBuf);
		AnyBooster = true;
	}

	// Account-based boosters only apply while logged in (see CPlayer::StatMultiplier)

	// Server Booster grants a flat +1.5x if anyone owns the Booster item.
	// Cycle the crediting player once per second so everyone providing it is shown.
	std::vector<int> vBoosterIds;
	float BoostAmount = 0.0f;
	for(int i = 0; i < Server()->MaxClients(); i++)
	{
		if(Server()->ClientSlotEmpty(i))
			continue;
		CPlayer *pOther = GameServer()->m_apPlayers[i];
		if(pOther && pOther->OwnsItem(EItemId::Booster))
		{
			if(vBoosterIds.empty())
				BoostAmount += 1.5f;
			else
				BoostAmount += 0.5f;
			vBoosterIds.push_back(i);
		}
	}
	if(!vBoosterIds.empty())
	{
		const int Cycle = (int)((Server()->Tick() / Server()->TickSpeed()) % (int)vBoosterIds.size());

		str_format(aBuf, sizeof(aBuf), "│ +%.1fx Server Booster by %s (%" PRIzu "x)", BoostAmount, Server()->ClientName(vBoosterIds[Cycle]), vBoosterIds.size());
		AddVoteText(aBuf);
		AnyBooster = true;
	}

	if(pPlayer->OwnsItem(EItemId::VIP))
	{
		AddVoteText("│ +2.5x VIP Booster");
		AnyBooster = true;
	}
	if(pPlayer->OwnsItem(EItemId::MVP))
	{
		AddVoteText("│ +3.5x MVP Booster");
		AnyBooster = true;
	}

	if(!AnyBooster)
		AddVoteText("│ No active boosters");

	AddVoteText("╰────────────────────");
}

bool CVoteMenu::CanRenderEmoji(int ClientId) const
{
	return m_aClientData[ClientId].m_EmojiSupport;
}

void CVoteMenu::PrepareAdvent(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];

	int Today = 0;
	int64_t Year = 0;
	if(!CAccounts::AdventWindow(&Today, &Year))
	{
		SetPage(ClientId, PAGE_MAIN);
		return;
	}

	// A mask read for another year says nothing about this one
	const int Mask = pAcc->m_AdventYear == Year ? pAcc->m_AdventMask : 0;
	const int MaxDay = std::min(g_Config.m_SvAdventCalendarDays, ADVENT_MAX_DAYS);

	const bool Emoji = CanRenderEmoji(ClientId);
	const char *pOpenMarker = Emoji ? ADVENT_OPEN_MARKER : ADVENT_OPEN_MARKER_PLAIN;
	const char *pLockedMarker = Emoji ? ADVENT_LOCKED_MARKER : ADVENT_LOCKED_MARKER_PLAIN;

	int Opened = 0;
	for(int Day = 1; Day <= MaxDay; Day++)
	{
		if(Mask & (1 << (Day - 1)))
			Opened++;
	}

	char aBuf[VOTE_DESC_LENGTH];
	// Small caps makes every letter multi byte, so this title gets fewer
	// leading dashes than the other pages to stay under VOTE_DESC_LENGTH
	AddVoteText(ConvertToSmallCaps("╭─────  Advent Calendar"));
	str_format(aBuf, sizeof(aBuf), "│ December %" PRId64, Year);
	AddVoteText(aBuf);
	str_format(aBuf, sizeof(aBuf), "│ Doors opened: %d/%d", Opened, MaxDay);
	AddVoteText(aBuf);
	AddVoteText("╰────────────────────");
	AddVoteSeparator();

	if(pAcc->m_AdventClaimPending)
		AddVoteText("Opening your door...");
	else if(Mask & (1 << (Today - 1)))
		AddVoteText("Today's door is open, come back tomorrow.");
	else
		AddVoteText("Click today's door to open it!");
	AddVoteSeparator();

	for(int Day = 1; Day <= MaxDay; Day++)
	{
		const CAdventDay &Cfg = CAccounts::AdventDay(Day);

		if(Mask & (1 << (Day - 1)))
		{
			// Money and XP roll back to the same numbers. The items are not
			// re-rolled, the mail is what lists those.
			int64_t Money = 0;
			int64_t Xp = 0;
			GameServer()->m_AccountManager.RollAdventReward(pAcc->m_aUsername, Year, Day, &Money, &Xp, nullptr);

			char aItems[32] = "";
			if(Cfg.m_Items > 0)
				str_format(aItems, sizeof(aItems), " + %d Item%s", Cfg.m_Items, Cfg.m_Items > 1 ? "s" : "");

			str_format(aBuf, sizeof(aBuf), "✔ Dec %d - %s, %" PRId64 " XP%s",
				Day, FormatMoney(Money).c_str(), Xp, aItems);
		}
		else if(Day == Today)
			str_format(aBuf, sizeof(aBuf), "%s Dec %d - %s", pOpenMarker, Day, ADVENT_HIDDEN_REWARD);
		else if(Day < Today)
			str_format(aBuf, sizeof(aBuf), "✘ Dec %d - missed", Day);
		else
			str_format(aBuf, sizeof(aBuf), "%s Dec %d", pLockedMarker, Day);

		AddVoteText(aBuf);
	}
}

// Shortest a wrapped quest's last line may be, words move down from the line above to reach it
constexpr int MIN_LAST_LINE_LENGTH = 20;

static void StrWrapQuest(char *pText, int MaxLength)
{
	StrNewlineExceedLength(pText, MaxLength);
	const int Length = str_length(pText);
	const char *pLastBreak = str_rchr(pText, '\n');
	if(!pLastBreak)
		return;
	const int Break = (int)(pLastBreak - pText);
	if(Length - Break - 1 >= MIN_LAST_LINE_LENGTH)
		return;

	for(int i = Break - 1; i > 0 && pText[i] != '\n'; i--)
	{
		if(pText[i] != ' ')
			continue;
		if(Length - i - 1 > MaxLength)
			return;
		if(Length - i - 1 >= MIN_LAST_LINE_LENGTH)
		{
			pText[Break] = ' ';
			pText[i] = '\n';
			return;
		}
	}
}

void CVoteMenu::PrepareQuests(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];
	const CQuests &Quests = GameServer()->m_Quests;
	const bool Tracked = pAcc->m_QuestPeriod == Quests.Period();

	int Total = 0;
	int Done = 0;
	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		if(!Quests.Quest(Slot).Valid())
			continue;
		Total++;
		Done += pAcc->m_aQuestClaimed[Slot];
	}

	const int64_t Left = Quests.SecondsUntilReset();
	char aBuf[VOTE_DESC_LENGTH];
	AddVoteText(ConvertToSmallCaps("╭──────  Daily Quests"));
	str_format(aBuf, sizeof(aBuf), "│ New quests in %" PRId64 "h %" PRId64 "m", Left / 3600, (Left / 60) % 60);
	AddVoteText(aBuf);
	if(Tracked)
	{
		str_format(aBuf, sizeof(aBuf), "│ Completed: %d/%d", Done, Total);
		AddVoteText(aBuf);
	}
	AddVoteText("╰────────────────────");

	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		const CQuest &Quest = Quests.Quest(Slot);
		if(!Quest.Valid())
			continue;

		AddVoteSeparator();
		const bool Claimed = Tracked && pAcc->m_aQuestClaimed[Slot];
		str_format(aBuf, sizeof(aBuf), "%s[%s] %s, %" PRId64 " XP", Claimed ? "✔ " : "",
			CQuests::DifficultyName(Quest.m_Difficulty), FormatMoney(Quest.m_Money).c_str(), Quest.m_Xp);
		AddVoteText(aBuf);

		char aQuest[256];
		Quests.FormatQuest(Quest, aQuest, sizeof(aQuest));
		StrWrapQuest(aQuest, MAX_VOTE_LENGTH);
		for(const char *pLine : StrSplit(aQuest, '\n'))
		{
			AddVoteText(pLine, EPrefix::LONG_LINE);
			free((void *)pLine);
		}

		Quests.FormatExcluded(Quest, aQuest, sizeof(aQuest));
		if(aQuest[0])
		{
			StrWrapQuest(aQuest, MAX_VOTE_LENGTH);
			for(const char *pLine : StrSplit(aQuest, '\n'))
			{
				AddVoteText(pLine, EPrefix::LONG_LINE);
				free((void *)pLine);
			}
		}

		if(!Tracked)
			str_copy(aBuf, "╰ Loading progress...");
		else if(Claimed)
			str_copy(aBuf, "╰ Done");
		else
			str_format(aBuf, sizeof(aBuf), "╰ Progress: %" PRId64 "/%" PRId64, std::min(pAcc->m_aQuestProgress[Slot], Quest.m_Target), Quest.m_Target);
		AddVoteText(aBuf);
	}

	AddVoteSeparator();
	AddVoteText(ConvertToSmallCaps("╭─────  Today's Stats"));
	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		const CQuest &Quest = Quests.Quest(Slot);
		if(!Quest.Valid())
			continue;
		const int64_t Completed = Quests.CompletedToday(Slot);
		str_format(aBuf, sizeof(aBuf), "│ %d. [%s]: %" PRId64 " player%s", Slot + 1, CQuests::DifficultyName(Quest.m_Difficulty), Completed, Completed == 1 ? "" : "s");
		AddVoteText(aBuf);
	}
	AddVoteText("╰────────────────────");
}

void CVoteMenu::PrepareNormalVotes(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	if(Server()->ClientSlotEmpty(ClientId))
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	char aBuf[VOTE_DESC_LENGTH];

	if(GameServer()->m_pVoteOptionFirst == nullptr)
	{
		AddVoteText("No vote options available.");
		return;
	}

	for(CVoteOptionServer *pOption = GameServer()->m_pVoteOptionFirst; pOption; pOption = pOption->m_pNext)
	{
		str_copy(aBuf, pOption->m_aDescription);
		if(!str_comp(pOption->m_aCommand, "map_vote_lock"))
			str_format(aBuf, sizeof(aBuf), "%s%s", pOption->m_aDescription, GameServer()->m_MapVoteLock ? "ALLOW Map Changing" : "LOCK Map Changing");
		AddVoteText(aBuf);
	}
}

void CVoteMenu::PrepareSettings(int ClientId)
{
	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];

	if(GetSubPage(ClientId) == SUB_SETTINGS_DEFAULT_PAGE)
	{
		if(!pAcc->m_LoggedIn)
		{
			SetSubPage(ClientId, SUB_SETTINGS_MAIN);
			PrepareSettings(ClientId);
			return;
		}
		AddVoteText(ConvertToSmallCaps("Default Page:"));
		for(int i = 0; i < NUM_PAGES; i++)
		{
			if(IsDefaultPageEligible(i))
				AddVoteCheckBox(m_aPages[i], pAcc->m_Configs.m_DefaultPage == i);
		}
		return;
	}

	AddVoteText(ConvertToSmallCaps("Settings:"));

	if(pAcc->m_LoggedIn)
	{
		char aBuf[VOTE_DESC_LENGTH];
		const int DefaultPage = pAcc->m_Configs.m_DefaultPage;
		str_format(aBuf, sizeof(aBuf), "%s %s", SETTINGS_DEFAULT_PAGE, DefaultPage >= 0 && DefaultPage < NUM_PAGES ? m_aPages[DefaultPage] : "?");
		AddVoteText(aBuf, EPrefix::SMALL_GREATER_THAN);

		AddVoteSeparator();

		AddVoteCheckBox(SETTINGS_AUTO_LOGIN, pAcc->m_Configs.m_AutoLogin);

	}
	AddVoteCheckBox(SETTINGS_SPAWN_SOLO, pAcc->m_Configs.m_UseSpawnSolo);
	AddVoteCheckBox(SETTINGS_HIDE_POWERUPS, pAcc->m_Configs.m_HidePowerUps);
	AddVoteCheckBox(SETTINGS_HIDE_DISTRACTING_EFFECTS, pAcc->m_Configs.m_HideDistractingEffects);

	AddVoteSeparator();

	AddVoteCheckBox(SETTINGS_HIDE_WEAPON_DROPS, !pAcc->m_Configs.m_ShowWeaponDrops);
	if(pAcc->m_LoggedIn)
		AddVoteCheckBox(SETTINGS_ALLOW_DROPPING_WEAPONS, pAcc->m_Configs.m_WeaponDropsUsingVoteNo);

	AddVoteSeparator();

	AddVoteText(ConvertToSmallCaps("Show Cosmetics:"));
	AddVoteCheckBox(SETTINGS_COSMETICS_ANY, pAcc->m_Configs.m_Cosmetics.m_ShowRainbow && pAcc->m_Configs.m_Cosmetics.m_ShowGuns && pAcc->m_Configs.m_Cosmetics.m_ShowIndicators && pAcc->m_Configs.m_Cosmetics.m_ShowDeaths && pAcc->m_Configs.m_Cosmetics.m_ShowTrails && pAcc->m_Configs.m_Cosmetics.m_ShowHats && pAcc->m_Configs.m_Cosmetics.m_ShowEffects && pAcc->m_Configs.m_Cosmetics.m_ShowPets);
	AddVoteCheckBox(SETTINGS_COSMETICS_RAINBOW, pAcc->m_Configs.m_Cosmetics.m_ShowRainbow);
	AddVoteCheckBox(SETTINGS_COSMETICS_GUNS, pAcc->m_Configs.m_Cosmetics.m_ShowGuns);
	AddVoteCheckBox(SETTINGS_COSMETICS_GUNHITS, pAcc->m_Configs.m_Cosmetics.m_ShowIndicators);
	AddVoteCheckBox(SETTINGS_COSMETICS_DEATHS, pAcc->m_Configs.m_Cosmetics.m_ShowDeaths);
	AddVoteCheckBox(SETTINGS_COSMETICS_TRAILS, pAcc->m_Configs.m_Cosmetics.m_ShowTrails);
	AddVoteCheckBox(SETTINGS_COSMETICS_HATS, pAcc->m_Configs.m_Cosmetics.m_ShowHats);
	AddVoteCheckBox(SETTINGS_COSMETICS_EFFECTS, pAcc->m_Configs.m_Cosmetics.m_ShowEffects);
	AddVoteCheckBox(SETTINGS_COSMETICS_PETS, pAcc->m_Configs.m_Cosmetics.m_ShowPets);

	int ClientVersion = Server()->GetClientVersion(ClientId);
	if(ClientVersion >= VERSION_DDNET_PICKUP_ROTATION || ClientVersion == -1)
	{
		AddVoteSeparator();

		AddVoteText(ConvertToSmallCaps("Hat Rotation:"));
		AddVoteCheckBox(SETTINGS_0_ROTATION, !pAcc->m_Configs.m_HatItemFlags);
		AddVoteCheckBox(SETTINGS_90_ROTATION, pAcc->m_Configs.m_HatItemFlags == (PICKUPFLAG_ROTATE | PICKUPFLAG_XFLIP | PICKUPFLAG_YFLIP));
		AddVoteCheckBox(SETTINGS_180_ROTATION, pAcc->m_Configs.m_HatItemFlags == (PICKUPFLAG_XFLIP | PICKUPFLAG_YFLIP));
		AddVoteCheckBox(SETTINGS_270_ROTATION, pAcc->m_Configs.m_HatItemFlags == PICKUPFLAG_ROTATE);
	}
}

void CVoteMenu::PrepareTeam(int ClientId)
{
	if(!IsPageAllowed(ClientId, PAGE_TEAM))
	{
		AddVoteText("You are not in a team.");
		return;
	}

	const CGameTeams &Teams = GameServer()->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(!Teams.HasCaptain(Team))
	{
		AddVoteText("Your team has no captain.");
		AddVoteText("Use /teamcaptain to become captain.");
		return;
	}

	AddVoteText(ConvertToSmallCaps("Team Settings:"));
	for(int i = 0; i < NUM_TEAM_SETTINGS; i++)
		AddVoteCheckBox(g_aTeamSettingInfos[i].m_pDescription, Teams.TeamSettings(Team).m_aAllowed[i]);

	const CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	if(Acc.m_LoggedIn && Teams.IsCaptain(ClientId) && Acc.m_Configs.m_TeamSettings != Teams.TeamSettings(Team))
	{
		AddVoteSeparator();
		AddVoteText(TEAM_LOAD_SAVED, EPrefix::SMALL_GREATER_THAN);
	}

	AddVoteSeparator();
	AddVoteText(ConvertToSmallCaps("╭────────  Captain:"));
	const int Captain = Teams.Captain(Team);
	if(Captain >= 0)
		AddVoteText(Server()->ClientName(Captain), EPrefix::LONG_LINE);

	AddVoteText(ConvertToSmallCaps("├───────  Promoted:"));
	size_t NumPromoted = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(Teams.m_Core.Team(i) == Team && Teams.IsPromoted(i))
		{
			AddVoteText(Server()->ClientName(i), EPrefix::LONG_LINE);
			NumPromoted++;
		}
	}
	if(NumPromoted == 0)
		AddVoteText("No one is promoted.", EPrefix::LONG_LINE);


	AddVoteText("╰────────────────────");
}

void CVoteMenu::PrepareMailbox(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	CVoteMenu::CClientData &Data = m_aClientData[ClientId];
	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];

	const int SubPage = GetSubPage(ClientId);

	if(SubPage == SUB_MAILBOX_MAIN)
	{
		AddVoteText(ConvertToSmallCaps("╭───────  Actions"));
		AddVoteText(MAIL_MARK_ALL_READ, EPrefix::LONG_LINE);
		AddVoteText(MAIL_CLAIM_ALL_REWARDS, EPrefix::LONG_LINE);
		AddVoteText(MAIL_DELETE_ALL_READ, EPrefix::LONG_LINE);
		AddVoteText("╰────────────────────");
		AddVoteSeparator();

		if(pAcc->m_MailBox.m_vMails.empty())
		{
			AddVoteText("No mails in your mailbox.");
			return;
		}

		AddVoteSubheader(ConvertToSmallCaps("Filters"));
		AddVoteCheckBox(MAIL_ONLY_UNREAD, Data.m_OnlyUnreadMails);
		AddVoteSeparator();

		AddVoteText(ConvertToSmallCaps("Mails:"));
		int Idx = 0;

		if(pAcc->m_MailBox.m_vMails.empty())
		{
			AddVoteText("You have no mails in your mailbox.");
			return;
		}

		int ShownMails = 0;

		for(const CMailBox::CMail &Mail : pAcc->m_MailBox.m_vMails)
		{
			const bool UsedCmd = Mail.m_UsedCmd || Mail.m_aCmd[0] == '\0';
			if(Data.m_OnlyUnreadMails && !Mail.m_Unread && UsedCmd)
			{
				Idx++;
				continue;
			}
			ShownMails++;

			char aSuffix[10] = "";
			if(Mail.m_Unread)
				str_copy(aSuffix, " [!]", sizeof(aSuffix));
			else if(!UsedCmd)
				str_copy(aSuffix, " [⬇️]", sizeof(aSuffix));

			char aBuf[VOTE_DESC_LENGTH];
			str_format(aBuf, sizeof(aBuf), "%d. %s%s", Idx + 1, Mail.m_aSubject, aSuffix);

			AddVoteText(aBuf);
			Idx++;
		}
		if(ShownMails == 0)
			AddVoteText("No Mails available with the current filters.");
	}
	else if(SubPage == SUB_MAILBOX_VIEW)
	{
		const char *pMeta = Data.m_aMetaData;
		if(!pMeta[0])
		{
			SetSubPage(ClientId, SUB_MAILBOX_MAIN, true);
			return;
		}
		int MailIdx = str_toint(pMeta);
		if(MailIdx < 0 || MailIdx >= (int)pAcc->m_MailBox.m_vMails.size())
		{
			SetSubPage(ClientId, SUB_MAILBOX_MAIN, true);
			return;
		}
		const auto &Mail = pAcc->m_MailBox.m_vMails[MailIdx];

		const bool HasReward = Mail.m_aCmdName[0] && Mail.m_aCmd[0];

		AddVoteText(ConvertToSmallCaps("╭───────── Mail Details"));
		if(!Mail.m_UsedCmd && !Mail.m_ClaimPending && HasReward)
			AddVoteText(MAIL_CLAIM_REWARD, EPrefix::LONG_LINE);
		AddVoteText(MAIL_DELETE, EPrefix::LONG_LINE);
		AddVoteText("╰────────────────────");
		AddVoteSeparator();
		AddVoteSubheader(Mail.m_aSubject);
		char aUnescaped[1024] = "";
		str_copy(aUnescaped, Mail.m_aMessage, sizeof(aUnescaped));
		UnescapeNewlines(aUnescaped);
		StrNewlineExceedLength(aUnescaped, MAX_VOTE_LENGTH);
		std::vector<const char *> Lines = StrSplit(aUnescaped, '\n');
		for(const auto &Line : Lines)
		{
			AddVoteText(Line);
			free((void *)Line);
		}

		if(HasReward)
		{
			AddVoteSeparator();
			AddVoteSubheader(ConvertToSmallCaps("Reward"));

			str_copy(aUnescaped, Mail.m_aCmdName, sizeof(aUnescaped));
			UnescapeNewlines(aUnescaped);
			Lines = StrSplit(aUnescaped, '\n');

			for(const auto &Line : Lines)
			{
				AddVoteText(Line);
				free((void *)Line);
			}
		}
	}
}

void CVoteMenu::PrepareShop(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	if(!g_Config.m_SvAccounts)
	{
		SetPage(ClientId, PAGE_MAIN);
		return;
	}

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	CVoteMenu::CClientData &Data = m_aClientData[ClientId];
	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];

	const int SubPage = GetSubPage(ClientId);

	if(!pAcc->m_LoggedIn)
	{
		AddVoteText("You are not logged in.");
		AddVoteSeparator();
		AddVoteText("1 - use /register <Name> <Password>");
		AddVoteText("2 - login using /login <Name> <Password>");
		return;
	}

	char aBuf[VOTE_DESC_LENGTH];
	AddVoteText(ConvertToSmallCaps("╭─────── Account Info"));
	str_format(aBuf, sizeof(aBuf), "│ Money: %s | Level %" PRId64, FormatMoney(pAcc->m_Money).c_str(), pAcc->m_Level);
	AddVoteText(aBuf);
	AddVoteText("╰────────────");
	AddVoteSeparator();

	if(SubPage != SUB_SHOP_ITEMINFO)
	{
		AddVoteSubheader(ConvertToSmallCaps("Filters"));
		AddVoteCheckBox(SHOP_ONLY_AFFORDABLE, Data.m_OnlyAffordable);
		AddVoteSeparator();
	}

	auto TypeHasSeasonalItem = [this](const EItemType &Type) -> bool {
		for(const auto &kv : GameServer()->m_Shop.Registry().Map())
		{
			const CItemConfig &Item = kv.second;
			if(Item.m_Type != Type)
				continue;
			if(!GameServer()->m_Shop.ItemBuyable(Item))
				continue;
			if(Item.m_Season == EItemSeason::None)
				continue;
			return true;
		}
		return false;
	};

	auto HasAnyItemOfType = [this](const EItemType &Type) -> bool {
		for(const auto &kv : GameServer()->m_Shop.Registry().Map())
		{
			const CItemConfig &Item = kv.second;
			if(Item.m_Type != Type)
				continue;
			if(!GameServer()->m_Shop.ItemBuyable(Item))
				continue;
			return true;
		}
		return false;
	};

	auto CanBuyAnyOfType = [this, pAcc, pPlayer](const EItemType &Type) -> bool {
		for(const auto &kv : GameServer()->m_Shop.Registry().Map())
		{
			const CItemConfig &Item = kv.second;
			if(Item.m_Type != Type)
				continue;
			if(!GameServer()->m_Shop.ItemBuyable(Item))
				continue;
			if(pPlayer->GetDiscountedPrice(Item.m_Price) <= pAcc->m_Money)
				return true;
		}
		return false;
	};

	if(SubPage == SUB_SHOP_MAIN)
	{
		const EPrefix Prefix = EPrefix::LONG_LINE;

		std::vector<std::string> AvailableCategories;

		for(int i = 0; i < (int)EItemType::COUNT; i++)
		{
			EItemType Type = static_cast<EItemType>(i);

			if(!HasAnyItemOfType(Type))
				continue;

			std::string TypeName = ItemTypeToName(Type);
			if(TypeHasSeasonalItem(Type))
				TypeName += " ⟳";

			if(Data.m_OnlyAffordable)
			{
				if(CanBuyAnyOfType(Type))
					AvailableCategories.push_back(TypeName);
			}
			else
				AvailableCategories.push_back(TypeName);
		}
		if(AvailableCategories.empty())
		{
			AddVoteText("No categories available with the current filters.");
			return;
		}
		AddVoteText(ConvertToSmallCaps("╭───────── Categories"));
		for(const auto &pCategory : AvailableCategories)
			AddVoteText(pCategory.c_str(), Prefix);
		AddVoteText("╰────────────");
	}
	else if(SubPage == SUB_SHOP_SELECT)
	{
		const char *pMeta = Data.m_aMetaData;
		if(!pMeta[0])
		{
			SetSubPage(ClientId, SUB_SHOP_MAIN, true);
			return;
		}
		int AmountShown = 0;

		bool HasSeasonalItem = false;
		for(const auto *pItem : GameServer()->m_Shop.Registry().SortedMap())
		{
			if(str_comp(ItemTypeToName(pItem->m_Type), pMeta) != 0)
				continue;
			
			if(!GameServer()->m_Shop.ItemBuyable(*pItem))
				continue;

			if(Data.m_OnlyAffordable && pPlayer->GetDiscountedPrice(pItem->m_Price) > pAcc->m_Money)
				continue;

			char aName[VOTE_DESC_LENGTH];
			const int MaxOfThisType = pItem->m_MaxOfThisType;
			const auto Entry = pAcc->m_Inventory.m_Map.find(pItem->m_pName);
			bool OwnsMax = Entry != pAcc->m_Inventory.m_Map.end() && Entry->second.m_Quantity >= MaxOfThisType;
			if(MaxOfThisType > 0 && OwnsMax)
				str_format(aName, sizeof(aName), "%s [MAXXED]", pItem->m_pName);
			else
				str_format(aName, sizeof(aName), "%s (%s) [lvl %d]", pItem->m_pName, FormatMoney(pPlayer->GetDiscountedPrice(pItem->m_Price)).c_str(), pItem->m_MinLevel);

			if(pItem->m_Season != EItemSeason::None)
			{
				if(!HasSeasonalItem)
				{
					AddVoteSubheader(ConvertToSmallCaps("Seasonal"));
				}
				HasSeasonalItem = true;
			}
			else if(HasSeasonalItem)
			{
				AddVoteSeparator();
				HasSeasonalItem = false; // Seasonal Items all appear at the top
			}

			AddVoteText(aName, EPrefix::SMALL_GREATER_THAN);

			AmountShown++;
		}
		if(AmountShown == 0)
		{
			AddVoteText("No items available in this category with the current filters.");
		}
	}
	else if(GetSubPage(ClientId) == SUB_SHOP_ITEMINFO)
	{
		if(!Data.m_pLastItemInfo)
		{
			SetSubPage(ClientId, SUB_SHOP_MAIN, true);
			return;
		}

		const CItemConfig *pItem = Data.m_pLastItemInfo;

		AddVoteText(ConvertToSmallCaps("╭─────── Item Info"));
		str_format(aBuf, sizeof(aBuf), "│ %s ⌬", pItem->m_pName);
		AddVoteText(aBuf);

		char aUnescaped[1024] = "";
		str_copy(aUnescaped, pItem->m_pDescription, sizeof(aUnescaped));
		UnescapeNewlines(aUnescaped);
		std::vector<const char *> Lines = StrSplit(aUnescaped, '\n');
		for(const auto &Line : Lines)
		{
			AddVoteText(Line, EPrefix::LONG_LINE);
			free((void *)Line);
		}

		AddVoteText(ConvertToSmallCaps("├────── Rarity"));
		str_format(aBuf, sizeof(aBuf), "│ %s %s", RarityToName(pItem->m_Rarity), StarsString(pItem->m_Stars).c_str());
		AddVoteText(aBuf);
		AddVoteText("╰────────────────────");
		AddVoteSeparator();

		const int MaxOfThisType = pItem->m_MaxOfThisType;
		if(MaxOfThisType > 0)
		{
			const auto Entry = pAcc->m_Inventory.m_Map.find(pItem->m_pName);
			bool OwnsMax = Entry != pAcc->m_Inventory.m_Map.end() && Entry->second.m_Quantity >= MaxOfThisType;
			if(OwnsMax)
			{
				if(MaxOfThisType > 1)
				{
					AddVoteText("You already own the Max Amount of this Item!");
				}
				else
				{
					AddVoteText("You already own the this Item!");
				}
				return;
			}
		}

		str_copy(aBuf, FormatItemVote(pPlayer, *pItem));
		AddVoteText(aBuf);

		str_format(aBuf, sizeof(aBuf), "↳ Requires level %d", pItem->m_MinLevel);
		AddVoteText(aBuf);
	}
}

void CVoteMenu::PrepareInventory(int ClientId)
{
	if(!g_Config.m_SvAccounts)
	{
		SetPage(ClientId, PAGE_MAIN);
		return;
	}

	// CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	CAccountSession Acc = GameServer()->m_aAccounts[ClientId];
	if(!Acc.m_LoggedIn)
	{
		AddVoteText("You are not logged in.");
		AddVoteSeparator();
		AddVoteText("1 - use /register <Name> <Password>");
		AddVoteText("2 - login using /login <Name> <Password>");
		return;
	}

	if(!g_Config.m_SvCosmetics)
	{
		AddVoteText("Cosmetics are currently disabled");
		return;
	}
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];

	std::vector<CVoteData> Votes;
	int OwnedItems = 0;

	const int NumItemTypes = (int)EItemType::COUNT;
	for(int i = 0; i < NumItemTypes; i++)
	{
		EItemType Type = static_cast<EItemType>(i);
		// Type | ItemType | ItemName | VoteName
		if(!OwnsAnyOfType(ClientId, Type))
			continue;

		{
			CVoteData Data;
			Data.m_ItemType = Type;
			Data.m_VoteType = VOTE_TYPE_SUBHEADER;
			str_copy(Data.m_aVoteName, ItemTypeToName(Type));
			Votes.push_back(Data);
		}

		if(Type == EItemType::Rainbow)
		{
			CVoteData Data;
			Data.m_ItemType = Type;
			Data.m_VoteType = VOTE_TYPE_VALUE_OPTION;
			str_copy(Data.m_aVoteName, RAINBOW_SPEED);
			Data.m_Value = pPlayer->Cosmetics()->m_RainbowSpeed;
			Data.m_Max = 20;
			Votes.push_back(Data);
		}

		for(const auto *pItem : GameServer()->m_Shop.Registry().SortedMap())
		{
			const char *pItemName = pItem->m_pName;

			if(!Acc.m_Inventory.Has(pItemName))
				continue;
			CInventoryEntry &InvEntry = Acc.m_Inventory.Entry(pItemName);

			if(pItem->m_Type != Type)
				continue;
			if(!str_comp(pItemName, ""))
				continue;
			if(!(pPlayer->OwnsItem(pItemName)))
				continue;

			OwnedItems++;

			int64_t Now = time(0);
			int64_t Expiry = InvEntry.m_ExpiresAt;
			int64_t Remaining = Expiry - Now;

			char TimeBuf[20] = "";
			char aVoteName[VOTE_DESC_LENGTH];
			str_copy(aVoteName, pItemName);
			if(Remaining > 0)
			{
				FormatItemTime(Remaining, TimeBuf, sizeof(TimeBuf));
				str_format(aVoteName, sizeof(aVoteName), "%s [→ %s]", pItemName, TimeBuf);
			}
			else
			{
				if(HasFlag(pItem->m_Flags, EItemFlag::Upgrade))
					str_format(aVoteName, sizeof(aVoteName), "%s", pItemName);
				else
					str_format(aVoteName, sizeof(aVoteName), "%s [→ ∞]", pItemName);
			}

			if(HasFlag(pItem->m_Flags, EItemFlag::Stackable))
			{
				int OwnsAmount = InvEntry.m_Quantity;
				CVoteData Data;
				Data.m_ItemType = Type;
				Data.m_pItem = pItem;
				Data.m_VoteType = VOTE_TYPE_TEXT;
				str_format(aVoteName, sizeof(aVoteName), "%s [%dx]", pItemName, OwnsAmount);
				str_copy(Data.m_aVoteName, aVoteName);
				Votes.push_back(Data);
			}
			else if(!HasFlag(pItem->m_Flags, EItemFlag::Equippable))
			{
				CVoteData Data;
				Data.m_ItemType = Type;
				Data.m_pItem = pItem;
				Data.m_VoteType = VOTE_TYPE_TEXT;
				str_copy(Data.m_aVoteName, aVoteName);
				Votes.push_back(Data);
			}
			else if(pItem->m_Id == EItemId::EmoticonGun)
			{
				CVoteData Data;
				Data.m_ItemType = Type;
				Data.m_pItem = pItem;
				Data.m_VoteType = VOTE_TYPE_VALUE_OPTION;
				str_copy(Data.m_aVoteName, pItemName);
				Data.m_Value = pPlayer->Cosmetics()->m_EmoticonGun;
				Data.m_Prefix = EPrefix::NONE;
				Data.m_Max = NUM_EMOTICONS;
				if(Remaining > 0)
				{
					char Suffix[VOTE_DESC_LENGTH];
					str_format(Suffix, sizeof(Suffix), "[→ %s]", TimeBuf);
					str_copy(Data.m_aSuffixDesc, Suffix);
				}
				else
				{
					Data.m_aSuffixDesc[0] = '\0';
				}
				Votes.push_back(Data);
			}
			else
			{
				CVoteData Data;
				Data.m_ItemType = Type;
				Data.m_pItem = pItem;
				Data.m_VoteType = VOTE_TYPE_CHECKBOX;
				str_copy(Data.m_aVoteName, aVoteName);
				Data.m_Value = pPlayer->ItemEnabled(pItemName);
				Votes.push_back(Data);
			}
		}

		if(i != NumItemTypes - 1)
		{
			CVoteData Data;
			Data.m_ItemType = Type;
			Data.m_VoteType = VOTE_TYPE_TEXT;
			str_copy(Data.m_aVoteName, "");
			Votes.push_back(Data);
		}
	}

	if(!OwnedItems)
	{
		AddVoteText("You don't own any cosmetics.");
		return;
	}

	for(const auto &Vote : Votes)
	{
		if(Vote.m_VoteType == VOTE_TYPE_TEXT)
		{
			AddVoteText(Vote.m_aVoteName);
		}
		else if(Vote.m_VoteType == VOTE_TYPE_SUBHEADER)
		{
			AddVoteSubheader(Vote.m_aVoteName);
		}
		else if(Vote.m_VoteType == VOTE_TYPE_CHECKBOX)
		{
			AddVoteCheckBox(Vote.m_aVoteName, Vote.m_Value);
		}
		else if(Vote.m_VoteType == VOTE_TYPE_VALUE_OPTION)
		{
			if(Vote.m_aSuffixDesc[0] != '\0')
				AddVoteValueOption(Vote.m_aVoteName, Vote.m_Value, Vote.m_Max, Vote.m_aSuffixDesc);
			else
				AddVoteValueOption(Vote.m_aVoteName, Vote.m_Value, Vote.m_Max, Vote.m_Prefix);
		}
	}
}

void CVoteMenu::PrepareServerInfo(int ClientId)
{
	const int SubPage = GetSubPage(ClientId);

	bool Printed = false;

	char *apRuleLines[] = {
		g_Config.m_SvRulesLine1,
		g_Config.m_SvRulesLine2,
		g_Config.m_SvRulesLine3,
		g_Config.m_SvRulesLine4,
		g_Config.m_SvRulesLine5,
		g_Config.m_SvRulesLine6,
		g_Config.m_SvRulesLine7,
		g_Config.m_SvRulesLine8,
		g_Config.m_SvRulesLine9,
		g_Config.m_SvRulesLine10,
	};

	if(SubPage == SUB_INFO_MAIN)
	{
		AddVoteText(ConvertToSmallCaps("╭───────    Info"));
		AddVoteText("Version: " FOXNET_VERSION, EPrefix::LONG_LINE);
		char aBuf[VOTE_DESC_LENGTH] = "";
		if(g_Config.m_SvDiscordLink[0])
			str_format(aBuf, sizeof(aBuf), "%s %s", INFO_DISCORD, g_Config.m_SvDiscordLink);
		else
			str_format(aBuf, sizeof(aBuf), "%s Not set up", INFO_DISCORD);
		AddVoteText(aBuf, EPrefix::LONG_LINE);
		if(g_Config.m_SvGithubRepo[0])
			str_format(aBuf, sizeof(aBuf), "%s %s", INFO_CONTRIBUTE, g_Config.m_SvGithubRepo);
		else
			str_format(aBuf, sizeof(aBuf), "%s Not set up", INFO_CONTRIBUTE);
		AddVoteText(aBuf, EPrefix::LONG_LINE);
		AddVoteText(ConvertToSmallCaps("├───────    Rules"));
		if(g_Config.m_SvDDRaceRules)
		{
			AddVoteText("Be nice.", EPrefix::LONG_LINE);
		}
		else
		{
			for(auto &pRuleLine : apRuleLines)
			{
				if(pRuleLine[0])
				{
					char aUnescaped[1024] = "";
					str_copy(aUnescaped, pRuleLine, sizeof(aUnescaped));
					UnescapeNewlines(aUnescaped);
					StrNewlineExceedLength(aUnescaped, MAX_VOTE_LENGTH);
					std::vector<const char *> Lines = StrSplit(aUnescaped, '\n');
					for(const auto &Line : Lines)
					{
						AddVoteText(Line, EPrefix::LONG_LINE);
						free((void *)Line);
					}
					Printed = true;
				}
			}
			if(!Printed)
			{
				AddVoteText("No Rules Defined.", EPrefix::LONG_LINE);
			}
		}
		AddVoteText("╰────────────────────");

		if(g_Config.m_SvAccounts)
		{
			AddVoteSeparator();
			AddVoteText(INFO_ACCOUNTS, EPrefix::SMALL_GREATER_THAN);
			AddVoteText(INFO_LEVELING, EPrefix::SMALL_GREATER_THAN);
		}
	}
	else if(SubPage == SUB_INFO_ACCOUNTS)
	{
		AddVoteText(ConvertToSmallCaps("╭───────    Accounts"));
		AddVoteText("│ Accounts save your progress, money and items.");
		AddVoteText("│ Spend money on cosmetics and more in the shop.");
		AddVoteText("│ Rewards are sent to your mailbox.");
		AddVoteText("├───────────────");
		AddVoteText("│ /register <name> <password> to create one");
		AddVoteText("│ /profile <name> to view a profile");
		AddVoteText("╰────────────────────");
	}
	else if(SubPage == SUB_INFO_LEVELING)
	{
		AddVoteText(ConvertToSmallCaps("╭───────    Leveling"));
		AddVoteText("│ Earn XP by playing and finishing maps.");
		if(g_Config.m_SvPowerUps)
			AddVoteText("│ Powerups give XP, money or a boost for everyone.");
		if(g_Config.m_SvDailyQuests)
			AddVoteText("│ Complete daily quests for extra rewards.");
		if(g_Config.m_SvDailyReward)
			AddVoteText("│ Log in every day to build up a reward streak.");
		AddVoteText("│ Level ups give money, some also give items.");
		AddVoteText("├───────────────");
		AddVoteText("│ 2x XP and money multiplier from Friday to Sunday");
		AddVoteText("╰────────────────────");
	}
}

void CVoteMenu::PrepareAdmin(int ClientId)
{
	if(!IsPageAllowed(ClientId, PAGE_ADMIN))
	{
		SetPage(ClientId, PAGE_MAIN);
		return;
	}

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	CCharacter *pChr = GameServer()->GetPlayerChar(ClientId);

	AddVoteSubheader(ConvertToSmallCaps("Admin Pages"));
	AddVoteText(ADMIN_UTIL, GetSubPage(ClientId) == SUB_ADMIN_UTIL ? EPrefix::BLACK_DIAMOND : EPrefix::WHITE_DIAMOND);
	AddVoteText(ADMIN_MISC, GetSubPage(ClientId) == SUB_ADMIN_MISC ? EPrefix::BLACK_DIAMOND : EPrefix::WHITE_DIAMOND);
	AddVoteSeparator();
	if(GetSubPage(ClientId) == SUB_ADMIN_UTIL)
	{
		if(pChr && GameServer()->CanUseCmd(ClientId, "invincible"))
			AddVoteCheckBox(ADMIN_UTIL_INVINCIBLE, pChr->Core()->m_Invincible);
		if(GameServer()->CanUseCmd(ClientId, "spider_hook"))
			AddVoteCheckBox(ADMIN_UTIL_SPIDERHOOK, pPlayer->m_SpiderHook);
		if(GameServer()->CanUseCmd(ClientId, "vanish"))
			AddVoteCheckBox(ADMIN_UTIL_VANISH, pPlayer->m_Vanish);
		if(pChr)
		{
			if(GameServer()->CanUseCmd(ClientId, "telekinesis"))
				AddVoteCheckBox(ADMIN_UTIL_TELEKINESIS, pChr->GetWeaponGot(WEAPON_TELEKINESIS));
			if(GameServer()->CanUseCmd(ClientId, "telekinesis_immunity"))
				AddVoteCheckBox(ADMIN_UTIL_TELEK_IMMUNITY, pPlayer->m_TelekinesisImmunity);
			AddVoteSeparator();

			if(GameServer()->CanUseCmd(ClientId, "passive"))
			{
				AddVoteCheckBox(ADMIN_UTIL_PASSIVE, pChr->Core()->m_Passive);
				AddVoteSeparator();
			}

			if(GameServer()->CanUseCmd(ClientId, "collidable") && GameServer()->CanUseCmd(ClientId, "hittable") && GameServer()->CanUseCmd(ClientId, "hookable"))
			{
				AddVoteText("Should your own character be:");
				AddVoteCheckBox(ADMIN_UTIL_COLLIDABLE, pChr->Core()->m_Collidable);
				AddVoteCheckBox(ADMIN_UTIL_HITTABLE, pChr->Core()->m_Hittable);
				AddVoteCheckBox(ADMIN_UTIL_HOOKABLE, pChr->Core()->m_Hookable);
			}
		}
	}
	if(GetSubPage(ClientId) == SUB_ADMIN_MISC)
	{
		AddVoteSubheader(ConvertToSmallCaps("Miscellaneous"));
		if(pChr)
		{
			if(GameServer()->CanUseCmd(ClientId, "snake"))
				AddVoteCheckBox(ADMIN_MISC_SNAKE, pChr->m_Snake.Active());
			if(GameServer()->CanUseCmd(ClientId, "ufo"))
				AddVoteCheckBox(ADMIN_MISC_UFO, pChr->m_Ufo.Active());
			if(GameServer()->CanUseCmd(ClientId, "spider"))
				AddVoteCheckBox(ADMIN_MISC_SPIDER, pChr->m_Spider.Active());
		}

		AddVoteSeparator();
		if(GameServer()->CanUseCmd(ClientId, "obfuscate"))
			AddVoteCheckBox(ADMIN_MISC_OBFUSCATED, pPlayer->m_Obfuscated);

		if(GameServer()->CanUseCmd(ClientId, "ignore_gamelayer"))
			AddVoteCheckBox(ADMIN_MISC_IGN_KILL_BORDER, pPlayer->m_IgnoreGamelayer);

		AddVoteSeparator();
		if(pChr)
		{
			if(GameServer()->CanUseCmd(ClientId, "heartgun"))
				AddVoteCheckBox(ADMIN_MISC_HEARTGUN, pChr->GetWeaponGot(WEAPON_HEARTGUN));
			if(GameServer()->CanUseCmd(ClientId, "lightsaber"))
				AddVoteCheckBox(ADMIN_MISC_LIGHTSABER, pChr->GetWeaponGot(WEAPON_LIGHTSABER));
			if(GameServer()->CanUseCmd(ClientId, "Portalgun"))
				AddVoteCheckBox(ADMIN_MISC_PORTALGUN, pChr->GetWeaponGot(WEAPON_PORTALGUN));
		}
	}
}

bool CVoteMenu::OwnsAnyOfType(int ClientId, EItemType ItemType) const
{
	const CAccountSession *pAcc = &GameServer()->m_aAccounts[ClientId];
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pAcc || !pAcc->m_LoggedIn)
		return false;
	for(const auto &kv : GameServer()->m_Shop.Registry().Map())
	{
		const CItemConfig &Item = kv.second;

		if(Item.m_Type != ItemType)
			continue;
		if(pPlayer->OwnsItem(Item.m_pName))
			return true;
	}
	return false;
}

void CVoteMenu::ClaimMailReward(int ClientId, int64_t MailId, bool NotifyAlreadyClaimed)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || Server()->ClientSlotEmpty(ClientId))
		return;

	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	auto FindMail = [&Acc, MailId]() {
		return std::find_if(Acc.m_MailBox.m_vMails.begin(), Acc.m_MailBox.m_vMails.end(), [MailId](const CMailBox::CMail &Mail) {
			return Mail.m_MailId == MailId;
		});
	};

	auto It = FindMail();
	if(It == Acc.m_MailBox.m_vMails.end() || It->m_UsedCmd || It->m_ClaimPending || !It->m_aCmdName[0] || !It->m_aCmd[0])
		return;

	It->m_ClaimPending = true;
	const CMailBox::CMail Mail = *It;
	const std::string Username = Acc.m_aUsername;

	GameServer()->m_AccountManager.ClaimMailReward(ClientId, MailId, [this, ClientId, MailId, Mail, Username, NotifyAlreadyClaimed](bool DbSuccess, bool Claimed) {
		CAccountSession &CurrentAcc = GameServer()->m_aAccounts[ClientId];
		auto CurrentIt = std::find_if(CurrentAcc.m_MailBox.m_vMails.begin(), CurrentAcc.m_MailBox.m_vMails.end(), [MailId](const CMailBox::CMail &CurrentMail) {
			return CurrentMail.m_MailId == MailId;
		});

		if(CurrentIt != CurrentAcc.m_MailBox.m_vMails.end())
			CurrentIt->m_ClaimPending = false;

		if(!DbSuccess)
		{
			GameServer()->SendChatTarget(ClientId, "The database could not claim this mail reward. It remains available.");
			return;
		}

		if(!Claimed)
		{
			if(CurrentIt != CurrentAcc.m_MailBox.m_vMails.end())
				CurrentIt->m_UsedCmd = true;
			if(NotifyAlreadyClaimed)
				GameServer()->SendChatTarget(ClientId, "This mail reward has already been claimed.");
			return;
		}

		// Only grant the reward after the conditional database update succeeded.
		if(ExecMailCmd(ClientId, Mail))
		{
			if(CurrentIt != CurrentAcc.m_MailBox.m_vMails.end())
				CurrentIt->m_UsedCmd = true;
		}
		else
		{
			// Command validation failed, so restore the mail's previous state.
			GameServer()->m_AccountManager.SetMailUsedCmd(Username.c_str(), MailId, false);
		}
	});
}

const char *CVoteMenu::FormatItemVote(CPlayer *pPlayer, const CItemConfig &Item)
{
	int64_t Price = pPlayer->GetDiscountedPrice(Item.m_Price);
	static char aBuf[64];
	if(Item.m_DefaultDays == ForeverDays)
		str_format(aBuf, sizeof(aBuf), "Buy Item [%s]", FormatMoney(Price).c_str());
	else
		str_format(aBuf, sizeof(aBuf), "Buy Item for %d days [%s]", Item.m_DefaultDays, FormatMoney(Price).c_str());
	return aBuf;
}

bool CVoteMenu::ExecMailCmd(int ClientId, const CMailBox::CMail &Mail)
{
	if(!CheckClientId(ClientId))
		return false;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->Acc()->m_LoggedIn)
		return false;

	const char *pTemplate = Mail.m_aCmd;
	char aCmd[sizeof(Mail.m_aCmd)] = "";
	char *pDst = aCmd;
	size_t DstRemain = sizeof(aCmd) - 1;
	const char *p = pTemplate;
	bool Truncated = false;
	for(; *p && DstRemain;)
	{
		if(*p == '%')
		{
			if(p[1] == '%')
			{
				if(DstRemain)
				{
					*pDst++ = '%';
					--DstRemain;
				}
				p += 2;
				continue;
			}
			else if(p[1] == 'd' || p[1] == 'i')
			{
				std::string Id = std::to_string(ClientId);
				size_t IdLen = str_length(Id.c_str());
				if(IdLen > DstRemain)
				{
					Truncated = true;
					break;
				}
				if(IdLen)
				{
					mem_copy(pDst, Id.c_str(), IdLen);
					pDst += IdLen;
					DstRemain -= IdLen;
				}
				p += 2;
				continue;
			}
			if(DstRemain)
			{
				*pDst++ = *p++;
				--DstRemain;
			}
			continue;
		}

		*pDst++ = *p++;
		--DstRemain;
	}
	*pDst = '\0';

	if(*p)
		Truncated = true;
	if(Truncated)
	{
		log_error("mail", "Reward command for mail %" PRId64 " was too long for client %d", Mail.m_MailId, ClientId);
		GameServer()->SendChatTarget(ClientId, "This mail reward command is too long. It was not claimed.");
		return false;
	}
	if(aCmd[0] == '\0')
		return false;

	GameServer()->Console()->ExecuteLine(aCmd, IConsole::CLIENT_ID_UNSPECIFIED);
	return true;
}

void CVoteMenu::AddVoteImpl(const char *pDesc)
{
	const int Length = str_length(pDesc);
	if(Length >= VOTE_DESC_LENGTH)
	{
		// config and account data reach this, truncate instead of aborting
		char aBuf[VOTE_DESC_LENGTH];
		str_copy(aBuf, pDesc, sizeof(aBuf));
		log_error("votemenu", "Vote description too long (%d), truncated: '%s'", Length, pDesc);
		m_vDescriptions.emplace_back(aBuf);
		return;
	}
	m_vDescriptions.emplace_back(pDesc);
}

void CVoteMenu::AddVoteText(const char *pDesc, EPrefix Prefix)
{
	if((int)Prefix <= (int)EPrefix::NONE || (int)Prefix >= (int)EPrefix::NUM)
	{
		AddVoteImpl(pDesc);
		return;
	}
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%s %s", VotePrefixes[(int)Prefix].data(), pDesc);
	AddVoteImpl(aBuf);
}

void CVoteMenu::AddVoteValueOption(const char *pDescription, int Value, int Max, EPrefix Prefix)
{
	char aBuf[VOTE_DESC_LENGTH];
	if(Max == -1)
	{
		str_format(aBuf, sizeof(aBuf), "%s: %d", pDescription, Value);
	}
	else
	{
		str_format(aBuf, sizeof(aBuf), "%s: %d/%d", pDescription, Value, Max);
	}
	AddVoteText(aBuf, Prefix);
}

void CVoteMenu::AddVoteValueOption(const char *pDescription, int Value, int Max, const char *pSuffixDesc)
{
	char aBuf[VOTE_DESC_LENGTH];
	if(Max == -1)
	{
		str_format(aBuf, sizeof(aBuf), "%s: %d %s", pDescription, Value, pSuffixDesc);
	}
	else
	{
		str_format(aBuf, sizeof(aBuf), "%s: %d/%d %s", pDescription, Value, Max, pSuffixDesc);
	}
	AddVoteText(aBuf);
}

void CVoteMenu::AddVoteSubheader(const char *pDesc)
{
	char aBuf[128];
	// str_format(aBuf, sizeof(aBuf), "═─═ %s ═─═", pDesc);
	str_format(aBuf, sizeof(aBuf), "─── %s ───", pDesc);
	AddVoteText(aBuf);
}

void CVoteMenu::AddVoteCheckBox(const char *pDesc, bool Checked)
{
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%s %s", Checked ? "☒" : "☐", pDesc);
	AddVoteText(aBuf);
}
