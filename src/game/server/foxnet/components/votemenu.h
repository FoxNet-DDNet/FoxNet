// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_COMPONENTS_VOTEMENU_H
#define GAME_SERVER_FOXNET_COMPONENTS_VOTEMENU_H

#include "shop.h"

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/server/foxnet/component.h>
#include <game/server/foxnet/components/accounts/accounts.h>
#include <game/server/player.h>
#include <game/voting.h>

#include <array>

// longest prefix is a 3 byte utf8 glyph plus a space
constexpr int MAX_VOTE_PREFIX_LENGTH = 4;
// leaves room for a prefix and the null terminator
constexpr int MAX_VOTE_LENGTH = VOTE_DESC_LENGTH - MAX_VOTE_PREFIX_LENGTH - 1;

enum Pages
{
	PAGE_NONE = -1,

	PAGE_MAIN = 0,
	PAGE_BOOSTERS,
	PAGE_ADVENT, // only listed while the calendar window is open
	PAGE_SERVERINFO,
	PAGE_VOTES,
	PAGE_QUESTS,
	PAGE_SHOP,
	PAGE_INVENTORY,
	PAGE_MAILBOX,
	PAGE_SETTINGS,
	PAGE_TEAM,
	PAGE_ADMIN,
	NUM_PAGES,
};

// Pages visible whenever logged in, regardless of anything else
inline bool IsDefaultPageEligible(int Page)
{
	switch(Page)
	{
	case PAGE_MAIN:
	case PAGE_BOOSTERS:
	case PAGE_SERVERINFO:
	case PAGE_VOTES:
	case PAGE_SHOP:
	case PAGE_INVENTORY:
	case PAGE_MAILBOX:
	case PAGE_SETTINGS:
		return true;
	default:
		return false;
	}
}

enum SettingsSubPages
{
	SUB_SETTINGS_MAIN = 0,
	SUB_SETTINGS_DEFAULT_PAGE,
};

enum AdminSubPages
{
	SUB_ADMIN_UTIL = 0,
	SUB_ADMIN_MISC,
};

enum MailboxSubPages
{
	SUB_MAILBOX_MAIN = 0,
	SUB_MAILBOX_VIEW,
};

enum ShopSubPages
{
	SUB_SHOP_MAIN = 0,
	SUB_SHOP_SELECT,
	SUB_SHOP_ITEMINFO,
};
enum InfoSubPages
{
	SUB_INFO_MAIN = 0,
	SUB_INFO_ACCOUNTS,
	SUB_INFO_LEVELING,
};

enum class EPrefix
{
	NONE = -1,
	POINT, // •
	DASH, // ─
	ARROWHEAD, // ➤
	GREATER_THAN, // >
	SMALL_GREATER_THAN, // ›
	ARROW, // ⇨
	TRIANGLE, // ‣
	HYPHEN, // ⁃
	BLACK_DIAMOND, // ◆
	WHITE_DIAMOND, // ◇
	LONG_LINE, // │
	NUM
};

enum VoteTypes
{
	VOTE_TYPE_TEXT = 0,
	VOTE_TYPE_SUBHEADER,
	VOTE_TYPE_PREFIX,
	VOTE_TYPE_CHECKBOX,
	VOTE_TYPE_VALUE_OPTION,
};

class CVoteData
{
public:
	const CItemConfig *m_pItem = nullptr;

	EItemType m_ItemType = EItemType::COUNT;
	int m_VoteType = 0;
	char m_aVoteName[64] = "";
	int m_Max = -1;
	EPrefix m_Prefix = EPrefix::NONE;
	int m_Value = 0;
	char m_aSuffixDesc[64] = "";

	CVoteData() = default;

	CVoteData(int VoteType, const char *pVoteName)
	{
		str_copy(m_aVoteName, pVoteName);
		m_VoteType = VoteType;
	}
	CVoteData(int VoteType, const char *pVoteName, EPrefix Prefix)
	{
		str_copy(m_aVoteName, pVoteName);
		m_VoteType = VoteType;
		m_Prefix = Prefix;
	}

	CVoteData(CItemConfig *pItem, const char *pVoteName, EPrefix Prefix)
	{
		str_copy(m_aVoteName, pVoteName);
		m_pItem = pItem;
		m_VoteType = VOTE_TYPE_CHECKBOX;
		m_Prefix = Prefix;
	}
};

class CVoteMenu : public CServerComponent
{
	std::array<char[64], NUM_PAGES> m_aPages;
	class CClientData
	{
	public:
		int m_Page = PAGE_MAIN;
		int m_aSubPage[NUM_PAGES] = {0};

		// Comparison data for auto updates
		CAccountSession m_Account = CAccountSession();
		CCosmetics m_Cosmetics;

		bool m_OnlyUnreadMails = false;

		// OnClientDrop used to set this on, so a reused slot started with the
		// filter on and a fresh one off. The initializer decides it now.
		bool m_OnlyAffordable = true;

		char m_aMetaData[64] = "";
		const CItemConfig *m_pLastItemInfo = nullptr;
		// After executing a file with a bunch of votes, we need to resend after some ticks
		int64_t m_RetryTick = -1;

		float m_StatMultiplier = 1.0f;

		// Day the advent page was last drawn for, so it redraws at the rollover
		int m_AdventDay = 0;
		int64_t m_QuestMinute = 0;
		int m_CaptainRevision = 0;
		bool m_TeamPageListed = false;
		int64_t m_aQuestCompletedToday[NUM_DAILY_QUESTS] = {};
		bool m_EmojiSupport = false;

		// Mail to open as soon as the database hands it back, see AwaitMail
		char m_aAwaitMailSubject[64] = "";
		int64_t m_AwaitMailExpireTick = -1;
	};
	CClientData m_aClientData[MAX_CLIENTS];
	std::vector<std::string> m_vDescriptions;

	bool IsPageAllowed(int ClientId, int Page) const;

	bool IsOptionWithSuffix(const char *pDesc, const char *pWantedOption) { return str_startswith(pDesc, pWantedOption) != 0; }
	bool IsOption(const char *pDesc, const char *pWantedOption) { return !str_comp(pDesc, pWantedOption); }

	void SendVotes(int ClientId, const std::vector<std::string> &vDescriptions);

	bool ExecMailCmd(int ClientId, const CMailBox::CMail &Mail);
	void ClaimMailReward(int ClientId, int64_t MailId, bool NotifyAlreadyClaimed = true);
	const char *FormatItemVote(CPlayer *pPlayer, const CItemConfig &Item);

	void AddVoteImpl(const char *pDesc);
	void AddVoteText(const char *pDesc, EPrefix Prefix = EPrefix::NONE);
	void AddVoteSeparator() { m_vDescriptions.emplace_back(" "); }
	void AddVoteSubheader(const char *pDesc);
	void AddVoteCheckBox(const char *pDesc, bool Checked);
	void AddVoteValueOption(const char *pDescription, int Value, int Max, EPrefix Prefix = EPrefix::NONE);
	void AddVoteValueOption(const char *pDescription, int Value, int Max, const char *pSuffixDesc);

	void PrepareMainMenu(int ClientId);
	void PrepareBoosters(int ClientId);
	void PrepareAdvent(int ClientId);
	void PrepareQuests(int ClientId);
	void PrepareNormalVotes(int ClientId);
	void PrepareSettings(int ClientId);
	void PrepareTeam(int ClientId);
	void PrepareMailbox(int ClientId);
	void PrepareShop(int ClientId);
	void PrepareInventory(int ClientId);
	void PrepareServerInfo(int ClientId);
	void PrepareAdmin(int ClientId);

	void UpdatePages(int ClientId);

	bool OwnsAnyOfType(int ClientId, EItemType ItemType) const;

	// False for vanilla DDNet, which ships no emoji font. See data/fonts/index.json.
	bool CanRenderEmoji(int ClientId) const;

public:
	void SetRetryTick(int ClientId, int64_t Tick) { m_aClientData[ClientId].m_RetryTick = Tick; }

	void PrepareVoteOptions(int ClientId);

	int GetSubPage(int ClientId) const;
	void SetSubPage(int ClientId, int Page, bool SendVotes = false);
	int GetPage(int ClientId) const;
	void SetPage(int ClientId, int Page);

	// Open this mail as soon as it arrives, for a claim that should leave the
	// player on the mail it just created rather than making them find it
	void AwaitMail(int ClientId, const char *pSubject);
	// Called when a new mail has been pushed into a session's mailbox
	void OnNewMail(int ClientId, int64_t MailId, const char *pSubject);

	bool OnCallVote(const CNetMsg_Cl_CallVote *pMsg, int ClientId);

	bool IsCustomVoteOption(const CNetMsg_Cl_CallVote *pMsg, int ClientId);

	void OnClientEnter(int ClientId) override;
	void OnClientDrop(int ClientId, const char *pReason) override;
	void OnConsoleInit() override;
	void OnTick() override;
};

#endif // GAME_SERVER_FOXNET_COMPONENTS_VOTEMENU_H
