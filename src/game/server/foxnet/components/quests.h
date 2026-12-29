// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_COMPONENTS_QUESTS_H
#define GAME_SERVER_FOXNET_COMPONENTS_QUESTS_H

#include <base/vmath.h>

#include <engine/console.h>
#include <engine/shared/protocol.h>

#include <game/server/foxnet/component.h>
#include <game/server/foxnet/components/accounts/accounts.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

struct ISqlResult;

enum class EQuestType
{
	PLAYTIME,
	POWERUPS,
	FINISH,
	TRAVEL,
	CASINO_WINS,
	HIDESEEK_WINS,
	NUM_TYPES
};

enum class ECasinoGame
{
	ROULETTE,
	MONEY_WHEEL,
	NUM_GAMES
};

// Extra conditions a finish quest can stack, each adds difficulty points
enum EFinishModifier
{
	FINISH_MOD_NEW = 1 << 0,
	FINISH_MOD_NO_GROUND = 1 << 1,
	FINISH_MOD_FREEZES = 1 << 2,
	FINISH_MOD_NO_WEAPONS = 1 << 3,
	FINISH_MOD_SOLO_TEAM = 1 << 4,
	FINISH_MOD_TEAM = 1 << 5,
};
constexpr int NUM_FINISH_MODIFIERS = 6;

enum EQuestDifficulty
{
	QUEST_EASY,
	QUEST_MEDIUM,
	QUEST_HARD,
	QUEST_EXTREME,
	NUM_QUEST_DIFFICULTIES
};

class CQuest
{
public:
	EQuestType m_Type = EQuestType::NUM_TYPES;
	int m_Difficulty = QUEST_EASY;
	int64_t m_Target = 0;
	int64_t m_Param = 0;
	// Index into the map difficulty list, -1 for any map
	int m_MapDifficulty = -1;
	// EFinishModifier flags
	int m_Modifiers = 0;
	int m_MaxFreezes = 0;
	int m_MinTeamSize = 0;
	// Difficulty points, decide the label and the reward
	int m_Points = 0;
	int64_t m_Money = 0;
	int64_t m_Xp = 0;
	// Identifies the quest in the database, so progress never carries over to a different one
	int64_t m_Key = 0;

	bool Valid() const { return m_Type != EQuestType::NUM_TYPES; }
};

class CQuestMapDifficulty
{
public:
	std::string m_Name;
	// Difficulty points a finish quest asking for it gets
	int m_Tier = 0;
};

class CQuests : public CServerComponent
{
	class CPending
	{
	public:
		std::shared_ptr<ISqlResult> m_pRes;
		std::function<void(ISqlResult &)> m_Callback;
	};
	std::vector<CPending> m_vPending;

	// One race attempt, from the start line to the finish
	class CRun
	{
	public:
		bool m_Active = false;
		int m_Freezes = 0;
		// Tick the current freeze began, -1 once it counted or was excused
		int m_PendingFreezeTick = -1;
		bool m_WasFrozen = false;
		bool m_LeftGround = false;
		bool m_TouchedGround = false;
		bool m_SoloAtStart = false;
		bool m_HadWeapon = false;
	};

	enum class EFinishedMap
	{
		UNKNOWN,
		PENDING,
		NO,
		YES,
	};

	int64_t m_Period = -1;
	int m_Generation = 0;
	bool m_RerollPending = false;
	// Accounts that completed each of today's quests, across every server on the database
	int64_t m_aCompletedToday[NUM_DAILY_QUESTS] = {};
	int m_NextStatsTick = 0;
	bool m_StatsPending = false;
	CQuest m_aQuests[NUM_DAILY_QUESTS];
	std::vector<CQuestMapDifficulty> m_vMapDifficulties;
	// Map difficulties whose finishes never count for finish quests
	std::vector<std::string> m_vExcludedDifficulties;
	int m_aNextDbTick[MAX_CLIENTS] = {};
	CRun m_aRuns[MAX_CLIENTS];
	EFinishedMap m_aFinishedMap[MAX_CLIENTS] = {};
	bool m_aHasLastPos[MAX_CLIENTS] = {};
	vec2 m_aLastPos[MAX_CLIENTS];
	float m_aTravelled[MAX_CLIENTS] = {};
	bool m_aNoWeaponPickup[MAX_CLIENTS] = {};

	static void ConQuests(IConsole::IResult *pResult, void *pUserData);
	static void ConAddDifficulty(IConsole::IResult *pResult, void *pUserData);
	static void ConClearDifficulties(IConsole::IResult *pResult, void *pUserData);
	static void ConExcludeDifficulty(IConsole::IResult *pResult, void *pUserData);
	static void ConClearExcludedDifficulties(IConsole::IResult *pResult, void *pUserData);
	bool IsExcludedDifficulty(const char *pDifficulty) const;
	static void ConWeaponPickup(IConsole::IResult *pResult, void *pUserData);

	void Roll(int64_t Period);
	// Never repeats the modifiers and map difficulty of a finish quest rolled before NumRolled
	bool RollFinish(std::mt19937 &Rng, int MinPoints, int NumRolled, CQuest &Quest) const;
	void ResetSession(int ClientId);
	void Load(int ClientId);
	void LoadFinishedMap(int ClientId);
	void LoadTodayStats();
	void Claim(int ClientId, int Slot);
	void SendRewardMail(const char *pUsername, const CQuest &Quest);
	bool SameSession(int ClientId, const CPlayer *pExpectedPlayer, const char *pUsername) const;
	void RunPending();
	// Waits for in-flight results and runs their callbacks
	void SettlePending(int TimeoutSeconds);
	void FillKeys(int64_t *pKeys) const;
	void AddSlotProgress(int ClientId, int Slot, int64_t Amount);
	void TrackTravel();

public:
	const CQuest &Quest(int Slot) const { return m_aQuests[Slot]; }
	int64_t Period() const { return m_Period; }
	int64_t CompletedToday(int Slot) const { return m_aCompletedToday[Slot]; }
	int64_t SecondsUntilReset() const;
	static const char *DifficultyName(int Difficulty);
	void FormatQuest(const CQuest &Quest, char *pBuf, int Size) const;

	// Kept across map reloads by CGameContext::Clear, the component itself is rebuilt
	std::vector<CQuestMapDifficulty> &MapDifficulties() { return m_vMapDifficulties; }
	std::vector<std::string> &ExcludedDifficulties() { return m_vExcludedDifficulties; }
	// "(excluded: Easy, Main)" for a finish quest the excluded difficulties apply to, empty otherwise
	void FormatExcluded(const CQuest &Quest, char *pBuf, int Size) const;

	void AddProgress(int ClientId, EQuestType Type, int64_t Amount = 1);
	void OnLogin(int ClientId);
	// Writes progress that changed since the last save
	void SaveProgress(int ClientId, bool WaitForCompletion = false);
	// The component is rebuilt on map change, so in-flight results are settled first
	void OnPreReload();

	void OnRaceStart(int ClientId);
	void OnRaceFinish(int ClientId);
	void InvalidateRun(int ClientId);
	// A freeze undone by an unfreeze tile within a second was part of the map
	void OnUnfreezeTile(int ClientId);

	bool NoWeaponPickup(int ClientId) const { return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aNoWeaponPickup[ClientId]; }
	// Called once a drop leaves the character without any weapon
	void OnAllWeaponsDropped(int ClientId);
	void OnCharacterSpawned(CCharacter *pChr);
	void OnCasinoWin(int ClientId, ECasinoGame Game);

	void OnConsoleInit() override;
	void OnTick() override;
	void OnPostTick() override;
	void OnCharacterDie(int ClientId, int Killer, int Weapon, bool SendKillMsg) override;
	void OnClientDrop(int ClientId, const char *pReason) override;
};

#endif // GAME_SERVER_FOXNET_COMPONENTS_QUESTS_H
