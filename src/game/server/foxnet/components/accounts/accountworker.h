// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_COMPONENTS_ACCOUNTS_ACCOUNTWORKER_H
#define GAME_SERVER_FOXNET_COMPONENTS_ACCOUNTS_ACCOUNTWORKER_H

#include "accounts.h"

#include <engine/server/databases/connection_pool.h>
#include <engine/shared/protocol.h>

#include <game/server/player.h>

class CGameContext;
class IDbConnection;
class IGameController;

struct CAccResult : ISqlResult
{
	enum class ERegisterStatus
	{
		NONE,
		SUCCESS,
		USERNAME_TAKEN,
		IP_LIMIT_REACHED,
	};

	enum
	{
		MAX_MESSAGES = 15,
		MAX_MESSAGE_LEN = 256,
	};

	bool m_Found = false;
	ERegisterStatus m_RegisterStatus = ERegisterStatus::NONE;
	bool m_LoginStateUpdated = false;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_PlayerName[MAX_NAME_LENGTH] = "";
	char m_LastPlayerName[MAX_NAME_LENGTH] = "";
	char m_CurrentIP[46] = "";
	char m_LastIP[46] = "";
	int64_t m_RegisterDate = 0;
	int m_LoggedIn = 0;
	int64_t m_LastLogin = 0;
	int m_Port = 0;
	int m_ClientId = -1;
	int64_t m_Playtime = 0;
	int64_t m_Deaths = 0;
	int64_t m_Kills = 0;
	int64_t m_Level = 0;
	int64_t m_XP = 0;
	int64_t m_Money = 0;
	bool m_Disabled = false;
	CInventory m_Inventory;
	CMailBox m_MailBox;
	CAccConfigs m_Configs;

	std::atomic<int> m_NumMessages{0};
	char m_aaMessages[MAX_MESSAGES][MAX_MESSAGE_LEN]{};

	void AddMessage(const char *pMsg)
	{
		if(!pMsg || !pMsg[0])
			return;
		int Current = m_NumMessages.load(std::memory_order_acquire);
		if(Current >= MAX_MESSAGES)
			return;
		str_copy(m_aaMessages[Current], pMsg, sizeof(m_aaMessages[Current]));
		m_NumMessages.store(Current + 1, std::memory_order_release);
	}
};

struct CAccRegisterRequest : ISqlData
{
	CAccRegisterRequest(std::shared_ptr<CAccResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_PasswordHash[ACC_MAX_PASSW_LENGTH] = "";
	char m_RegisterIP[46] = "";
	int64_t m_RegisterDate = 0;
	int m_MaxAccountsPerIP = 2;
};
struct CAccLoginRequest : ISqlData
{
	CAccLoginRequest(std::shared_ptr<CAccResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_PasswordHash[256] = "";
};
struct CAccSelectByUser : ISqlData
{
	CAccSelectByUser(std::shared_ptr<ISqlResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};
struct CAccSelectByLastName : ISqlData
{
	CAccSelectByLastName(std::shared_ptr<ISqlResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_LastPlayerName[MAX_NAME_LENGTH] = "";
};
struct CAccSelectPortByUser : ISqlData
{
	CAccSelectPortByUser(std::shared_ptr<ISqlResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};
struct CAccUpdLoginState : ISqlData
{
	CAccUpdLoginState() :
		ISqlData(nullptr) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_PlayerName[MAX_NAME_LENGTH] = "";
	char m_CurrentIP[46] = "";
	char m_aInstance[16] = "";
	int64_t m_LastLogin = 0;
	int m_Port = 0;
	int m_ClientId = -1;
};
struct CAccSaveInfo : ISqlData
{
	CAccSaveInfo() :
		ISqlData(nullptr) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	int64_t m_Playtime = 0;
	int64_t m_Deaths = 0;
	int64_t m_Kills = 0;
	int64_t m_Level = 0;
	int64_t m_XP = 0;
	CInventory m_Inventory;
	CAccConfigs m_Configs;
};
struct CAccSetNameReq : ISqlData
{
	CAccSetNameReq() :
		ISqlData(nullptr) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_NewPlayerName[MAX_NAME_LENGTH] = "";
};
struct CAccShowTop5 : ISqlData
{
	CAccShowTop5(std::shared_ptr<CAccResult> pRes) :
		ISqlData(std::move(pRes)) {}
	int m_ClientId;
	char m_Type[16];
	int m_Offset = 0;
};
struct CAccDisable : ISqlData
{
	CAccDisable() :
		ISqlData(nullptr) {}
	bool m_Disable;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};
struct CAccDelete : ISqlData
{
	CAccDelete(std::shared_ptr<CAccResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};
struct CAccRemoveItem : ISqlData
{
	CAccRemoveItem() :
		ISqlData(nullptr) {}
	char m_aItemName[64];
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};

struct CAccChangePassword : ISqlData
{
	CAccChangePassword(std::shared_ptr<CAccResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH];
	char m_OldHash[ACC_MAX_PASSW_LENGTH];
	char m_NewHash[ACC_MAX_PASSW_LENGTH];
};

struct CAccSetPassword : ISqlData
{
	CAccSetPassword() :
		ISqlData(nullptr) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_aNewPasswordHash[ACC_MAX_PASSW_LENGTH] = "";
};

struct CAccMailAcknowledge : CAccResult
{
	int64_t m_MailId = 0;
};

// Request stays the same, carries a result ptr
struct CAccNewMail : ISqlData
{
	CAccNewMail(std::shared_ptr<CAccMailAcknowledge> pRes) :
		ISqlData(std::move(pRes))
	{
		m_MailId = 0;
		m_aUsername[0] = 0;
		m_aSubject[0] = 0;
		m_aMessage[0] = 0;
		m_aCmd[0] = 0;
		m_aCmdName[0] = 0;
		m_UsedCmd = false;
		m_Unread = true;
	}
	int64_t m_MailId;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH];
	char m_aSubject[64];
	char m_aMessage[1024];
	char m_aCmd[512];
	char m_aCmdName[512];
	bool m_UsedCmd;
	bool m_Unread;
};

struct CAccSetMailRead : ISqlData
{
	CAccSetMailRead() :
		ISqlData(nullptr) {}
	int64_t m_MailId = 0;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	int m_Read = 0;
};

struct CAccMarkAllMailsRead : ISqlData
{
	CAccMarkAllMailsRead() :
		ISqlData(nullptr) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};

struct CAccDeleteAllRead : ISqlData
{
	CAccDeleteAllRead() :
		ISqlData(nullptr) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH];
};

struct CAccSetMailUsedCmd : ISqlData
{
	CAccSetMailUsedCmd() :
		ISqlData(nullptr) {}
	int64_t m_MailId = 0;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	int m_UsedCmd = 0;
};

struct CAccClaimMailResult : CAccResult
{
	bool m_PrimarySucceeded = false;
	bool m_Claimed = false;
};

struct CAccClaimMailReward : ISqlData
{
	CAccClaimMailReward(std::shared_ptr<CAccClaimMailResult> pRes) :
		ISqlData(std::move(pRes)) {}
	int64_t m_MailId = 0;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};

struct CAccDeleteMail : ISqlData
{
	CAccDeleteMail() :
		ISqlData(nullptr) {}
	int64_t m_MailId = 0;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
};

struct CBulkMailResult : public CAccResult
{
	int m_Inserted = 0;
	char m_aSubject[64]{};

	CBulkMailResult()
	{
		m_Inserted = 0;
		m_aSubject[0] = 0;
		m_Success = false;
		m_Completed.store(false);
	}
};

struct CAccBulkNewMail : ISqlData
{
	CAccBulkNewMail(std::shared_ptr<CBulkMailResult> pRes) :
		ISqlData(std::move(pRes))
	{
		m_IncludeDisabled = false;
		m_OnlyLoggedIn = false;
		m_MinLevel = -1;
		m_aSubject[0] = 0;
		m_aMessage[0] = 0;
		m_aCmd[0] = 0;
		m_aCmdName[0] = 0;
	}
	char m_aSubject[64];
	char m_aMessage[512];
	char m_aCmd[256];
	char m_aCmdName[64];
	bool m_IncludeDisabled;
	bool m_OnlyLoggedIn;
	int m_MinLevel;
};

struct CAccPayResult : CAccResult
{
	enum class EStatus
	{
		FAILED,
		OK,
		ON_COOLDOWN,
		INSUFFICIENT_FUNDS,
		NO_RECEIVER,
	};
	bool m_PrimarySucceeded = false;
	EStatus m_Status = EStatus::FAILED;
	int64_t m_PayerMoney = 0;
	// Unix seconds the payer's cooldown runs until, when refused for that
	int64_t m_CooldownEndsAt = 0;
};

struct CAccPay : ISqlData
{
	CAccPay(std::shared_ptr<CAccPayResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aPayer[ACC_MAX_USERNAME_LENGTH] = "";
	char m_aReceiver[ACC_MAX_USERNAME_LENGTH] = "";
	int64_t m_Amount = 0;
	int64_t m_Now = 0;
	int64_t m_Cooldown = 0;
};

struct CAccMoneyDeltaResult : CAccResult
{
	bool m_PrimarySucceeded = false;
	// Whether the row was changed. Only a RequireFunds debit can report false.
	bool m_Applied = false;
	// The balance after the change goes in the inherited CAccResult::m_Money
};

struct CAccMoneyDelta : ISqlData
{
	CAccMoneyDelta(std::shared_ptr<CAccMoneyDeltaResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	int64_t m_Delta = 0;
	// Debits only: refuse instead of clamping when the balance is too low
	bool m_RequireFunds = false;
	// Overwrite the balance with m_Delta instead of adding to it. Only for an
	// admin set_money, where clobbering is the point.
	bool m_Absolute = false;
	// Read the resulting balance back into CAccResult::m_Money. Costs a second
	// statement plus a transaction to keep the two atomic, so it is only set
	// when a caller actually needs the number.
	bool m_ReadBack = false;
};

struct CAccDailyRewardResult : CAccResult
{
	bool m_PrimarySucceeded = false;
	bool m_Claimed = false;
	int64_t m_Streak = 0;
};

struct CAccClaimDailyReward : ISqlData
{
	CAccClaimDailyReward(std::shared_ptr<CAccDailyRewardResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	int64_t m_Period = 0;
	int64_t m_Now = 0;
};

struct CAccAdventResult : CAccResult
{
	bool m_PrimarySucceeded = false;
	bool m_Claimed = false;
	int m_Mask = 0; // collected days after the claim, bit 0 is December 1
};

struct CAccClaimAdventDay : ISqlData
{
	CAccClaimAdventDay(std::shared_ptr<CAccAdventResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_aKey[64] = ""; // advent_<year>
	int64_t m_Year = 0;
	int m_Day = 0; // 1 based
	int64_t m_Now = 0;
};

struct CAccLoadAdvent : ISqlData
{
	CAccLoadAdvent(std::shared_ptr<CAccAdventResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_aKey[64] = "";
};

struct CAccountsWorker
{
	static bool Register(IDbConnection *pSql, const ISqlData *pData, Write w, char *pError, int ErrorSize);
	static bool Login(IDbConnection *pSql, const ISqlData *pData, char *pError, int ErrorSize);
	static bool SelectByUsername(IDbConnection *pSql, const ISqlData *pData, char *pError, int ErrorSize);
	static bool SelectByLastPlayerName(IDbConnection *pSql, const ISqlData *pData, char *pError, int ErrorSize);
	static bool SelectPortByUsername(IDbConnection *pSql, const ISqlData *pData, char *pError, int ErrorSize);
	static bool UpdateLoginState(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool UpdateLogoutState(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool SetPlayerName(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool SaveInfo(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool ShowTop5(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool DisableAccount(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool DeleteAccount(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool RemoveItem(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool ChangePassword(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool SetPassword(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);

	static bool MarkAllMailsRead(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool DeleteAllReadMails(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);

	static bool SetMailRead(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool SetMailUsedCmd(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool ClaimMailReward(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool DeleteMail(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);

	static bool NewMail(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool NewGlobalMail(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);

	static bool ClaimDailyReward(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);

	static bool ClaimAdventDay(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
	static bool LoadAdvent(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);

	static bool MoneyDelta(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);

	static bool Pay(IDbConnection *pSql, const ISqlData *pData, Write, char *pError, int ErrorSize);
};

#endif // GAME_SERVER_FOXNET_COMPONENTS_ACCOUNTS_ACCOUNTWORKER_H
