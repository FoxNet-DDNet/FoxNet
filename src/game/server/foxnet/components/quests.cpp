// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "quests.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>
#include <base/time.h>

#include <engine/server.h>
#include <engine/server/databases/connection.h>
#include <engine/server/databases/connection_pool.h>
#include <engine/server/server.h>
#include <engine/shared/config.h>

#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/player.h>
#include <game/server/teams.h>

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <ctime>
#include <iterator>
#include <random>
#include <string>
#include <thread>

// Bump whenever the tables below change, so a reworked table rolls fresh quests
static constexpr int QUEST_TABLE_VERSION = 0;
// Weight in percent of a finish option asking for a map difficulty it doesn't need
static constexpr int MAP_DIFFICULTY_WEIGHT = 15;
static constexpr int MAX_QUEST_POINTS = 12;
// Every day has at least one quest with this many points
static constexpr int GUARANTEED_POINTS = 3;
// Finishing a map is never easy, finish quests start at this many points before extra maps
static constexpr int MIN_FINISH_POINTS = 3;
// Freeze and no-ground modifiers never come with a map difficulty above this tier
static constexpr int MAX_STRICT_QUEST_TIER = 3;
static constexpr int MAX_FINISH_MODIFIERS = 3;
// Finish quests may fill this many of the daily slots
static constexpr int MAX_FINISH_QUESTS = 2;

// Per point: how often a quest with that many points rolls, and what it pays
static const int s_aPointWeights[MAX_QUEST_POINTS + 1] = {1000, 750, 563, 422, 316, 237, 178, 133, 100, 75, 56, 42, 32};
static const int64_t s_aPointMoney[MAX_QUEST_POINTS + 1] = {2500, 3500, 5000, 7000, 9000, 11000, 13000, 15000, 18000, 21000, 30000, 35000, 40000};
static const int64_t s_aPointXp[MAX_QUEST_POINTS + 1] = {30, 40, 50, 60, 80, 100, 120, 160, 200, 240, 280, 320, 360};
// Lowest points of each label, Extreme has no upper end
static const int s_aDifficultyPoints[NUM_QUEST_DIFFICULTIES] = {0, 3, 6, 9};
// Points per EFinishModifier bit, freezes and team size get theirs from their level
static const int s_aModifierPoints[NUM_FINISH_MODIFIERS] = {3, 4, 0, 3, 2, 0};
// Stored in the lifetime stats, never rename one
static const char *const s_apModifierKeys[NUM_FINISH_MODIFIERS] = {"finish_new", "finish_no_ground", "finish_freezes", "finish_no_weapons", "finish_solo_team", "finish_team"};

class CQuestRange
{
public:
	int64_t m_Min;
	int64_t m_Max;
	int64_t m_Step;
};

constexpr int NUM_TARGET_LEVELS = 3;

// The target ranges are worth 0 to 2, 3 to 5 and 6 to 8 points, finish quests roll theirs from modifiers
class CQuestDef
{
public:
	EQuestType m_Type;
	CQuestRange m_aTargets[NUM_TARGET_LEVELS];
};

static const CQuestDef g_aQuestDefs[] = {
	{EQuestType::PLAYTIME, {{35, 50, 5}, {60, 70, 5}, {110, 120, 5}}},
	{EQuestType::POWERUPS, {{4, 6, 1}, {8, 12, 1}, {15, 20, 5}}},
	{EQuestType::FINISH, {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}}},
	{EQuestType::TRAVEL, {{15000, 25000, 5000}, {40000, 50000, 5000}, {80000, 90000, 5000}}},
	{EQuestType::CASINO_WINS, {{8, 12, 1}, {15, 22, 1}, {0, 0, 0}}},
	{EQuestType::HIDESEEK_WINS, {{5, 6, 1}, {7, 8, 1}, {0, 0, 0}}},
};

// "Frozen at most" counts per point, 1 to 3
static const CQuestRange s_aFreezeRanges[3] = {{12, 15, 1}, {6, 9, 1}, {2, 5, 1}};
// "In a team of at least" sizes per point, 1 to 4
static const CQuestRange s_aTeamSizeRanges[] = {{2, 2, 1}, {3, 3, 1}, {4, 4, 1}, {5, 6, 1}};
constexpr int NUM_TEAM_LEVELS = (int)std::size(s_aTeamSizeRanges);

static bool CasinoGameEnabled(ECasinoGame Game)
{
	switch(Game)
	{
	case ECasinoGame::ROULETTE: return g_Config.m_SvDailyQuestsRoulette;
	case ECasinoGame::MONEY_WHEEL: return g_Config.m_SvDailyQuestsMoneyWheel;
	default: return false;
	}
}

static bool QuestTypeEnabled(EQuestType Type)
{
	switch(Type)
	{
	case EQuestType::CASINO_WINS: return g_Config.m_SvDailyQuestsRoulette || g_Config.m_SvDailyQuestsMoneyWheel;
	case EQuestType::HIDESEEK_WINS: return g_Config.m_SvDailyQuestsHideSeek;
	default: return true;
	}
}

// Solid tiles or a stopper under the feet, moving tiles don't count and neither does ground inside freeze
static bool OnSafeGround(CCharacter *pChr)
{
	const CCollision *pCollision = pChr->Collision();
	const vec2 Pos = pChr->GetPos();
	const float Size = pChr->GetProximityRadius();

	const int MapIndex = pCollision->GetMapIndex(Pos);
	const int Tile = pCollision->GetTileIndex(MapIndex);
	const int FrontTile = pCollision->GetFrontTileIndex(MapIndex);
	if(Tile == TILE_FREEZE || Tile == TILE_DFREEZE || FrontTile == TILE_FREEZE || FrontTile == TILE_DFREEZE)
		return false;

	const auto SolidAt = [&](float x, float y) {
		const int Index = pCollision->GetTile(round_to_int(x), round_to_int(y));
		return Index == TILE_SOLID || Index == TILE_NOHOOK;
	};
	if(SolidAt(Pos.x + Size / 2, Pos.y + Size / 2 + 5) || SolidAt(Pos.x - Size / 2, Pos.y + Size / 2 + 5))
		return true;
	return (pCollision->GetMoveRestrictions(Pos + vec2(0, Size / 2 + 4), 0.0f) & CANTMOVE_DOWN) != 0;
}

static bool HasAnyWeapon(const CCharacter *pChr)
{
	if(pChr->GetActiveWeapon() != WEAPON_NONE)
		return true;
	for(int i = 0; i < NUM_EXTRA_WEAPONS; i++)
		if(pChr->Core()->m_aWeapons[i].m_Got)
			return true;
	return false;
}

static const char *const s_apDifficultyNames[NUM_QUEST_DIFFICULTIES] = {"Easy", "Medium", "Hard", "Extreme"};

static int DifficultyForPoints(int Points)
{
	int Difficulty = QUEST_EASY;
	while(Difficulty + 1 < NUM_QUEST_DIFFICULTIES && Points >= s_aDifficultyPoints[Difficulty + 1])
		Difficulty++;
	return Difficulty;
}

// Picks an index out of the weights with one 64 bit draw
static int PickWeighted(std::mt19937 &Rng, const std::vector<uint64_t> &vWeights)
{
	uint64_t Total = 0;
	for(uint64_t Weight : vWeights)
		Total += Weight;
	uint64_t Pick = (((uint64_t)Rng() << 32) | Rng()) % Total;
	for(int i = 0; i < (int)vWeights.size(); i++)
	{
		if(Pick < vWeights[i])
			return i;
		Pick -= vWeights[i];
	}
	return (int)vWeights.size() - 1;
}

static bool RollTarget(std::mt19937 &Rng, const CQuestDef &Def, int MinPoints, CQuest &Quest)
{
	std::vector<int64_t> vTargets;
	std::vector<int> vPoints;
	std::vector<uint64_t> vWeights;
	for(int Level = 0; Level < NUM_TARGET_LEVELS; Level++)
	{
		const CQuestRange &Range = Def.m_aTargets[Level];
		if(Range.m_Min <= 0 || Range.m_Step <= 0)
			continue;
		const int64_t Steps = (Range.m_Max - Range.m_Min) / Range.m_Step;
		for(int64_t i = 0; i <= Steps; i++)
		{
			const int64_t Target = Range.m_Min + i * Range.m_Step;
			const int Points = Level * 3 + (Steps > 0 ? (int)(i * 2 / Steps) : 0);
			// Ranges sharing a target keep the easier one
			if(Points < MinPoints || std::find(vTargets.begin(), vTargets.end(), Target) != vTargets.end())
				continue;
			vTargets.push_back(Target);
			vPoints.push_back(Points);
			vWeights.push_back(s_aPointWeights[std::min(Points, MAX_QUEST_POINTS)]);
		}
	}
	if(vTargets.empty())
		return false;
	const int Pick = PickWeighted(Rng, vWeights);
	Quest.m_Target = vTargets[Pick];
	Quest.m_Points = vPoints[Pick];
	return true;
}

// Stored in the lifetime stats, never rename one
static const char *QuestTypeKey(EQuestType Type)
{
	switch(Type)
	{
	case EQuestType::PLAYTIME: return "playtime";
	case EQuestType::POWERUPS: return "powerups";
	case EQuestType::FINISH: return "finish";
	case EQuestType::TRAVEL: return "travel";
	case EQuestType::CASINO_WINS: return "casino_wins";
	case EQuestType::HIDESEEK_WINS: return "hideseek_wins";
	default: return "";
	}
}

// mt19937 output is portable, std distributions are not, so every server rolls the same
static int64_t RollRange(std::mt19937 &Rng, const CQuestRange &Range)
{
	const int64_t Steps = Range.m_Step > 0 ? (Range.m_Max - Range.m_Min) / Range.m_Step : 0;
	return Range.m_Min + (int64_t)(Rng() % (uint32_t)(Steps + 1)) * Range.m_Step;
}

static bool FinishModifiersAllowed(int Modifiers, bool HasMapDifficulty, int Tier)
{
	int Count = 0;
	for(int i = 0; i < NUM_FINISH_MODIFIERS; i++)
		Count += (Modifiers >> i) & 1;
	if(Count > MAX_FINISH_MODIFIERS)
		return false;
	if((Modifiers & FINISH_MOD_SOLO_TEAM) && (Modifiers & (FINISH_MOD_TEAM | FINISH_MOD_FREEZES)))
		return false;
	if((Modifiers & FINISH_MOD_NO_WEAPONS) && !g_Config.m_SvWeaponDrops)
		return false;
	if((Modifiers & (FINISH_MOD_NO_GROUND | FINISH_MOD_FREEZES)) && Tier > MAX_STRICT_QUEST_TIER)
		return false;
	// No ground on any map is too easy, an unfinished map is already the challenge
	if((Modifiers & FINISH_MOD_NO_GROUND) && !HasMapDifficulty)
		return false;
	if((Modifiers & FINISH_MOD_NEW) && ((Modifiers & FINISH_MOD_NO_GROUND) || HasMapDifficulty))
		return false;
	return true;
}

static uint64_t Fnv1a(const char *pStr)
{
	uint64_t Hash = 14695981039346656037ull;
	for(const char *pCur = pStr; *pCur; pCur++)
	{
		Hash ^= (uint64_t)(unsigned char)*pCur;
		Hash *= 1099511628211ull;
	}
	return Hash;
}

static std::mt19937 QuestRng(int64_t Period)
{
	char aSeed[128];
	str_format(aSeed, sizeof(aSeed), "%s|%" PRId64 "|%d", g_Config.m_SvDailyQuestsSalt, Period, QUEST_TABLE_VERSION);
	const uint64_t Hash = Fnv1a(aSeed);
	std::seed_seq Seq{(uint32_t)(Hash & 0xffffffffu), (uint32_t)(Hash >> 32)};
	return std::mt19937(Seq);
}

static int64_t GetInt64OrDefault(IDbConnection *pSql, int Col, int64_t DefaultValue = 0)
{
	return pSql->IsNull(Col) ? DefaultValue : pSql->GetInt64(Col);
}

struct CQuestResult : ISqlResult
{
	bool m_PrimarySucceeded = false;
	bool m_Claimed = false;
	bool m_AlreadyClaimed = false;
	int64_t m_aProgress[NUM_DAILY_QUESTS] = {};
	bool m_aClaimed[NUM_DAILY_QUESTS] = {};
};

struct CQuestLoadRequest : ISqlData
{
	CQuestLoadRequest(std::shared_ptr<CQuestResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	int64_t m_Period = 0;
	int64_t m_aKey[NUM_DAILY_QUESTS] = {};
};

struct CQuestWriteRequest : ISqlData
{
	CQuestWriteRequest(std::shared_ptr<ISqlResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	int64_t m_Period = 0;
	int64_t m_Now = 0;
	int64_t m_aKey[NUM_DAILY_QUESTS] = {};
	bool m_aWrite[NUM_DAILY_QUESTS] = {};
	int64_t m_aProgress[NUM_DAILY_QUESTS] = {};
	int m_ClaimSlot = -1;
	// Lifetime stats bumped by the claim, the quest type and each finish modifier
	char m_aaClaimTypes[1 + NUM_FINISH_MODIFIERS][32] = {};
	int m_NumClaimTypes = 0;
};

struct CQuestFinishedResult : ISqlResult
{
	bool m_Finished = false;
};

struct CQuestFinishedRequest : ISqlData
{
	CQuestFinishedRequest(std::shared_ptr<CQuestFinishedResult> pRes) :
		ISqlData(std::move(pRes)) {}
	char m_aMap[MAX_MAP_LENGTH] = "";
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";
	char m_aName[MAX_NAME_LENGTH] = "";
};

static bool LoadQuests(IDbConnection *pSql, const ISqlData *pData, Write w, char *pError, int ErrorSize)
{
	const auto *pReq = dynamic_cast<const CQuestLoadRequest *>(pData);
	auto *pRes = dynamic_cast<CQuestResult *>(pData->m_pResult.get());
	if(!pReq || !pRes)
	{
		str_copy(pError, "LoadQuests: bad request/result type", ErrorSize);
		return false;
	}

	if(w != Write::NORMAL)
		return true;

	char aSql[160];
	str_copy(aSql, "SELECT Slot, QuestKey, Progress, Claimed FROM foxnet_account_quests WHERE Username = ? AND Period = ?", sizeof(aSql));
	if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
		return false;
	pSql->BindString(1, pReq->m_aUsername);
	pSql->BindInt64(2, pReq->m_Period);

	bool End = true;
	if(!pSql->Step(&End, pError, ErrorSize))
		return false;
	while(!End)
	{
		const int64_t Slot = GetInt64OrDefault(pSql, 1, -1);
		// A row left by a different quest in this slot is stale
		if(Slot >= 0 && Slot < NUM_DAILY_QUESTS && GetInt64OrDefault(pSql, 2) == pReq->m_aKey[Slot])
		{
			pRes->m_aProgress[Slot] = GetInt64OrDefault(pSql, 3);
			pRes->m_aClaimed[Slot] = GetInt64OrDefault(pSql, 4) != 0;
		}
		if(!pSql->Step(&End, pError, ErrorSize))
			return false;
	}

	pRes->m_PrimarySucceeded = true;
	return true;
}

// Makes sure the slot's row exists and belongs to this quest, wiping an older day's or another quest's
static bool SeedQuestRow(IDbConnection *pSql, const CQuestWriteRequest *pReq, int Slot, char *pError, int ErrorSize)
{
	char aSql[256];
	str_format(aSql, sizeof(aSql),
		"%s INTO foxnet_account_quests (Username, Slot, Period, QuestKey, Progress, Claimed, UpdatedAt) VALUES (?, ?, ?, ?, 0, 0, ?)",
		pSql->InsertIgnore());
	if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
		return false;
	int Param = 1;
	pSql->BindString(Param++, pReq->m_aUsername);
	pSql->BindInt(Param++, Slot);
	pSql->BindInt64(Param++, pReq->m_Period);
	pSql->BindInt64(Param++, pReq->m_aKey[Slot]);
	pSql->BindInt64(Param++, pReq->m_Now);
	int NumChanged = 0;
	if(!pSql->ExecuteUpdate(&NumChanged, pError, ErrorSize))
		return false;

	str_copy(aSql,
		"UPDATE foxnet_account_quests SET Period = ?, QuestKey = ?, Progress = 0, Claimed = 0, UpdatedAt = ? "
		"WHERE Username = ? AND Slot = ? AND (Period < ? OR (Period = ? AND QuestKey <> ?))",
		sizeof(aSql));
	if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
		return false;
	Param = 1;
	pSql->BindInt64(Param++, pReq->m_Period);
	pSql->BindInt64(Param++, pReq->m_aKey[Slot]);
	pSql->BindInt64(Param++, pReq->m_Now);
	pSql->BindString(Param++, pReq->m_aUsername);
	pSql->BindInt(Param++, Slot);
	pSql->BindInt64(Param++, pReq->m_Period);
	pSql->BindInt64(Param++, pReq->m_Period);
	pSql->BindInt64(Param++, pReq->m_aKey[Slot]);
	return pSql->ExecuteUpdate(&NumChanged, pError, ErrorSize);
}

// Rolls back unless committed, so a claim never sticks without its stats
class CScopedQuestTransaction
{
	IDbConnection *m_pSql;
	bool m_Active = false;

public:
	explicit CScopedQuestTransaction(IDbConnection *pSql) :
		m_pSql(pSql) {}
	bool Begin(char *pError, int ErrorSize)
	{
		if(!m_pSql->BeginTransaction(pError, ErrorSize))
			return false;
		m_Active = true;
		return true;
	}
	bool Commit(char *pError, int ErrorSize)
	{
		int NumUpdated = 0;
		if(!m_pSql->PrepareStatement("COMMIT", pError, ErrorSize) || !m_pSql->ExecuteUpdate(&NumUpdated, pError, ErrorSize))
			return false;
		m_Active = false;
		return true;
	}
	~CScopedQuestTransaction()
	{
		if(!m_Active)
			return;
		char aError[256];
		int NumUpdated = 0;
		if(m_pSql->PrepareStatement("ROLLBACK", aError, sizeof(aError)))
			m_pSql->ExecuteUpdate(&NumUpdated, aError, sizeof(aError));
	}
};

static bool WriteQuests(IDbConnection *pSql, const ISqlData *pData, Write w, char *pError, int ErrorSize)
{
	const auto *pReq = dynamic_cast<const CQuestWriteRequest *>(pData);
	if(!pReq)
	{
		str_copy(pError, "WriteQuests: bad request type", ErrorSize);
		return false;
	}
	auto *pRes = dynamic_cast<CQuestResult *>(pData->m_pResult.get());

	// Quests are only ever read from the primary, and a backup-only claim could not be exclusive
	if(w != Write::NORMAL)
		return true;

	CScopedQuestTransaction Transaction(pSql);
	if(!Transaction.Begin(pError, ErrorSize))
		return false;

	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		if(!pReq->m_aWrite[Slot] && Slot != pReq->m_ClaimSlot)
			continue;
		if(!SeedQuestRow(pSql, pReq, Slot, pError, ErrorSize))
			return false;
		if(!pReq->m_aWrite[Slot])
			continue;

		char aSql[256];
		str_copy(aSql,
			"UPDATE foxnet_account_quests SET Progress = ?, UpdatedAt = ? "
			"WHERE Username = ? AND Slot = ? AND Period = ? AND QuestKey = ? AND Progress < ?",
			sizeof(aSql));
		if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
			return false;
		int Param = 1;
		pSql->BindInt64(Param++, pReq->m_aProgress[Slot]);
		pSql->BindInt64(Param++, pReq->m_Now);
		pSql->BindString(Param++, pReq->m_aUsername);
		pSql->BindInt(Param++, Slot);
		pSql->BindInt64(Param++, pReq->m_Period);
		pSql->BindInt64(Param++, pReq->m_aKey[Slot]);
		pSql->BindInt64(Param++, pReq->m_aProgress[Slot]);
		int NumUpdated = 0;
		if(!pSql->ExecuteUpdate(&NumUpdated, pError, ErrorSize))
			return false;
	}

	if(pReq->m_ClaimSlot >= 0 && pReq->m_ClaimSlot < NUM_DAILY_QUESTS)
	{
		char aSql[256];
		str_copy(aSql,
			"UPDATE foxnet_account_quests SET Claimed = 1, UpdatedAt = ? "
			"WHERE Username = ? AND Slot = ? AND Period = ? AND QuestKey = ? AND Claimed = 0",
			sizeof(aSql));
		if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
			return false;
		int Param = 1;
		pSql->BindInt64(Param++, pReq->m_Now);
		pSql->BindString(Param++, pReq->m_aUsername);
		pSql->BindInt(Param++, pReq->m_ClaimSlot);
		pSql->BindInt64(Param++, pReq->m_Period);
		pSql->BindInt64(Param++, pReq->m_aKey[pReq->m_ClaimSlot]);
		int NumUpdated = 0;
		if(!pSql->ExecuteUpdate(&NumUpdated, pError, ErrorSize))
			return false;
		if(pRes)
		{
			pRes->m_Claimed = NumUpdated == 1;
			pRes->m_AlreadyClaimed = NumUpdated == 0;
		}

		for(int i = 0; NumUpdated == 1 && i < pReq->m_NumClaimTypes; i++)
		{
			int NumStats = 0;
			str_format(aSql, sizeof(aSql), "%s INTO foxnet_account_quest_stats (Username, QuestType, Completed) VALUES (?, ?, 0)", pSql->InsertIgnore());
			if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
				return false;
			pSql->BindString(1, pReq->m_aUsername);
			pSql->BindString(2, pReq->m_aaClaimTypes[i]);
			if(!pSql->ExecuteUpdate(&NumStats, pError, ErrorSize))
				return false;

			str_copy(aSql, "UPDATE foxnet_account_quest_stats SET Completed = Completed + 1 WHERE Username = ? AND QuestType = ?", sizeof(aSql));
			if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
				return false;
			pSql->BindString(1, pReq->m_aUsername);
			pSql->BindString(2, pReq->m_aaClaimTypes[i]);
			if(!pSql->ExecuteUpdate(&NumStats, pError, ErrorSize))
				return false;
		}
	}

	if(!Transaction.Commit(pError, ErrorSize))
		return false;
	if(pRes)
		pRes->m_PrimarySucceeded = true;
	return true;
}

struct CQuestStatsResult : ISqlResult
{
	int64_t m_aCompleted[NUM_DAILY_QUESTS] = {};
};

struct CQuestStatsRequest : ISqlData
{
	CQuestStatsRequest(std::shared_ptr<CQuestStatsResult> pRes) :
		ISqlData(std::move(pRes)) {}
	int64_t m_Period = 0;
	int64_t m_aKey[NUM_DAILY_QUESTS] = {};
};

static bool ReadTodayStats(IDbConnection *pSql, const ISqlData *pData, char *pError, int ErrorSize)
{
	const auto *pReq = dynamic_cast<const CQuestStatsRequest *>(pData);
	auto *pRes = dynamic_cast<CQuestStatsResult *>(pData->m_pResult.get());
	if(!pReq || !pRes)
	{
		str_copy(pError, "ReadTodayStats: bad request/result type", ErrorSize);
		return false;
	}

	char aSql[192];
	str_copy(aSql, "SELECT Slot, QuestKey, COUNT(*) FROM foxnet_account_quests WHERE Period = ? AND Claimed = 1 GROUP BY Slot, QuestKey", sizeof(aSql));
	if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
		return false;
	pSql->BindInt64(1, pReq->m_Period);

	bool End = true;
	if(!pSql->Step(&End, pError, ErrorSize))
		return false;
	while(!End)
	{
		const int64_t Slot = GetInt64OrDefault(pSql, 1, -1);
		if(Slot >= 0 && Slot < NUM_DAILY_QUESTS && GetInt64OrDefault(pSql, 2) == pReq->m_aKey[Slot])
			pRes->m_aCompleted[Slot] = GetInt64OrDefault(pSql, 3);
		if(!pSql->Step(&End, pError, ErrorSize))
			return false;
	}
	return true;
}

static bool ReadFinishedMap(IDbConnection *pSql, const ISqlData *pData, char *pError, int ErrorSize)
{
	const auto *pReq = dynamic_cast<const CQuestFinishedRequest *>(pData);
	auto *pRes = dynamic_cast<CQuestFinishedResult *>(pData->m_pResult.get());
	if(!pReq || !pRes)
	{
		str_copy(pError, "ReadFinishedMap: bad request/result type", ErrorSize);
		return false;
	}

	char aSql[256];
	str_format(aSql, sizeof(aSql), "SELECT 1 FROM %s_race WHERE Map = ? AND (AccountUsername = ? OR Name = ?) LIMIT 1", pSql->GetPrefix());
	if(!pSql->PrepareStatement(aSql, pError, ErrorSize))
		return false;
	pSql->BindString(1, pReq->m_aMap);
	pSql->BindString(2, pReq->m_aUsername);
	pSql->BindString(3, pReq->m_aName);

	bool End = true;
	if(!pSql->Step(&End, pError, ErrorSize))
		return false;
	pRes->m_Finished = !End;
	while(!End)
	{
		if(!pSql->Step(&End, pError, ErrorSize))
			return false;
	}
	return true;
}

void CQuests::OnConsoleInit()
{
	Console()->Register("quests", "", CFGFLAG_CHAT, ConQuests, this, "Show today's daily quests");
	Console()->Register("weaponpickup", "", CFGFLAG_CHAT, ConWeaponPickup, this, "Toggle picking up weapons");
	Console()->Register("quests_add_difficulty", "s[difficulty] ?i[tier]", CFGFLAG_SERVER, ConAddDifficulty, this, "Add a map difficulty finish quests may ask for, as named in the maps table, the tier is its difficulty points");
	Console()->Register("quests_clear_difficulties", "", CFGFLAG_SERVER, ConClearDifficulties, this, "Clear the map difficulties finish quests may ask for");
	Console()->Register("quests_exclude_difficulty", "s[difficulty]", CFGFLAG_SERVER, ConExcludeDifficulty, this, "Finishing a map of this difficulty, as named in the maps table, never counts for finish quests");
	Console()->Register("quests_clear_excluded_difficulties", "", CFGFLAG_SERVER, ConClearExcludedDifficulties, this, "Clear the map difficulties finish quests ignore");
}

void CQuests::ConAddDifficulty(IConsole::IResult *pResult, void *pUserData)
{
	CQuests *pSelf = (CQuests *)pUserData;
	CQuestMapDifficulty Difficulty;
	Difficulty.m_Name = pResult->GetString(0);
	Difficulty.m_Tier = pResult->NumArguments() > 1 ? std::max(pResult->GetInteger(1), 0) : 0;
	pSelf->m_vMapDifficulties.push_back(Difficulty);
	if(pSelf->m_Period >= 0)
		pSelf->m_RerollPending = true;
}

void CQuests::ConWeaponPickup(IConsole::IResult *pResult, void *pUserData)
{
	CQuests *pSelf = (CQuests *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId))
		return;
	pSelf->m_aNoWeaponPickup[ClientId] = !pSelf->m_aNoWeaponPickup[ClientId];
	pSelf->SendChatTarget(ClientId, pSelf->m_aNoWeaponPickup[ClientId] ? "Weapon pickups disabled, you also spawn without weapons" : "Weapon pickups enabled");
}

void CQuests::ConClearDifficulties(IConsole::IResult *pResult, void *pUserData)
{
	CQuests *pSelf = (CQuests *)pUserData;
	pSelf->m_vMapDifficulties.clear();
	if(pSelf->m_Period >= 0)
		pSelf->m_RerollPending = true;
}

void CQuests::ConExcludeDifficulty(IConsole::IResult *pResult, void *pUserData)
{
	CQuests *pSelf = (CQuests *)pUserData;
	pSelf->m_vExcludedDifficulties.emplace_back(pResult->GetString(0));
	if(pSelf->m_Period >= 0)
		pSelf->m_RerollPending = true;
}

void CQuests::ConClearExcludedDifficulties(IConsole::IResult *pResult, void *pUserData)
{
	CQuests *pSelf = (CQuests *)pUserData;
	pSelf->m_vExcludedDifficulties.clear();
	if(pSelf->m_Period >= 0)
		pSelf->m_RerollPending = true;
}

void CQuests::FormatExcluded(const CQuest &Quest, char *pBuf, int Size) const
{
	pBuf[0] = '\0';
	if(Quest.m_Type != EQuestType::FINISH || (Quest.m_Modifiers & FINISH_MOD_NEW) || Quest.m_MapDifficulty >= 0 || m_vExcludedDifficulties.empty())
		return;
	str_copy(pBuf, "(excluded: ", Size);
	for(size_t i = 0; i < m_vExcludedDifficulties.size(); i++)
	{
		if(i > 0)
			str_append(pBuf, ", ", Size);
		str_append(pBuf, m_vExcludedDifficulties[i].c_str(), Size);
	}
	str_append(pBuf, ")", Size);
}

bool CQuests::IsExcludedDifficulty(const char *pDifficulty) const
{
	for(const std::string &Excluded : m_vExcludedDifficulties)
		if(str_comp_nocase(Excluded.c_str(), pDifficulty) == 0)
			return true;
	return false;
}

void CQuests::Roll(int64_t Period)
{
	m_Generation++;
	std::mt19937 Rng = QuestRng(Period);

	constexpr int NumDefs = (int)std::size(g_aQuestDefs);
	bool aUsed[NumDefs] = {};
	int NumFinish = 0;
	bool Challenging = false;

	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		CQuest &Quest = m_aQuests[Slot];
		Quest = CQuest();
		// The last quest makes up for a day that rolled nothing but easy ones
		const int MinPoints = Slot == NUM_DAILY_QUESTS - 1 && !Challenging ? GUARANTEED_POINTS : 0;

		int aCandidates[NumDefs];
		int NumCandidates = 0;
		for(int i = 0; i < NumDefs; i++)
		{
			if(aUsed[i])
				continue;
			if(g_aQuestDefs[i].m_Type == EQuestType::FINISH && NumFinish >= MAX_FINISH_QUESTS)
				continue;
			if(!QuestTypeEnabled(g_aQuestDefs[i].m_Type))
				continue;
			aCandidates[NumCandidates++] = i;
		}

		// A type with nothing left to roll drops out and another one is tried
		while(NumCandidates > 0)
		{
			const int Index = (int)(Rng() % (uint32_t)NumCandidates);
			const int DefIndex = aCandidates[Index];
			const CQuestDef &Def = g_aQuestDefs[DefIndex];
			Quest = CQuest();
			Quest.m_Type = Def.m_Type;
			const bool Rolled = Def.m_Type == EQuestType::FINISH ? RollFinish(Rng, MinPoints, Slot, Quest) : RollTarget(Rng, Def, MinPoints, Quest);
			if(Rolled)
			{
				if(Def.m_Type == EQuestType::FINISH)
					NumFinish++;
				else
					aUsed[DefIndex] = true;
				break;
			}
			Quest = CQuest();
			aCandidates[Index] = aCandidates[--NumCandidates];
		}
		if(!Quest.Valid())
			continue;

		Quest.m_Difficulty = DifficultyForPoints(Quest.m_Points);
		Quest.m_Money = s_aPointMoney[std::clamp(Quest.m_Points, 0, MAX_QUEST_POINTS)];
		Quest.m_Xp = s_aPointXp[std::clamp(Quest.m_Points, 0, MAX_QUEST_POINTS)];
		Challenging |= Quest.m_Points >= GUARANTEED_POINTS;
		if(Quest.m_Type == EQuestType::CASINO_WINS)
		{
			int aGames[(int)ECasinoGame::NUM_GAMES];
			int NumGames = 0;
			for(int Game = 0; Game < (int)ECasinoGame::NUM_GAMES; Game++)
				if(CasinoGameEnabled((ECasinoGame)Game))
					aGames[NumGames++] = Game;
			Quest.m_Param = aGames[Rng() % (uint32_t)NumGames];
		}

		char aKey[256];
		str_format(aKey, sizeof(aKey), "%d|%" PRId64 "|%" PRId64 "|%s|%d|%d|%d", (int)Quest.m_Type, Quest.m_Target, Quest.m_Param,
			Quest.m_MapDifficulty >= 0 ? m_vMapDifficulties[Quest.m_MapDifficulty].m_Name.c_str() : "",
			Quest.m_Modifiers, Quest.m_MaxFreezes, Quest.m_MinTeamSize);
		Quest.m_Key = (int64_t)(Fnv1a(aKey) & 0x7fffffffffffffffull);
	}

	// Listed from easiest to hardest
	std::stable_sort(std::begin(m_aQuests), std::end(m_aQuests), [](const CQuest &A, const CQuest &B) {
		if(A.Valid() != B.Valid())
			return A.Valid();
		return A.m_Points < B.m_Points;
	});
}

bool CQuests::RollFinish(std::mt19937 &Rng, int MinPoints, int NumRolled, CQuest &Quest) const
{
	class COption
	{
	public:
		int m_MapDifficulty;
		int m_Modifiers;
		int m_Target;
		int m_FreezeLevel;
		int m_TeamLevel;
		int m_Points;
		uint64_t m_Weight;
	};
	std::vector<COption> vOptions;
	std::vector<uint64_t> vWeights;

	// More than one map only comes without modifiers
	for(int MapDifficulty = -1; MapDifficulty < (int)m_vMapDifficulties.size(); MapDifficulty++)
	{
		const bool HasMap = MapDifficulty >= 0;
		if(HasMap && IsExcludedDifficulty(m_vMapDifficulties[MapDifficulty].m_Name.c_str()))
			continue;
		const int Tier = HasMap ? m_vMapDifficulties[MapDifficulty].m_Tier : 0;
		for(int Modifiers = 0; Modifiers < (1 << NUM_FINISH_MODIFIERS); Modifiers++)
		{
			if(!FinishModifiersAllowed(Modifiers, HasMap, Tier))
				continue;
			// Finishing one of today's finish quests must never complete another on the side
			bool Repeat = false;
			for(int i = 0; i < NumRolled; i++)
			{
				const CQuest &Other = m_aQuests[i];
				if(Other.m_Type != EQuestType::FINISH)
					continue;
				const bool CoveredByOther = (Modifiers & ~Other.m_Modifiers) == 0 && (MapDifficulty < 0 || MapDifficulty == Other.m_MapDifficulty);
				const bool CoversOther = (Other.m_Modifiers & ~Modifiers) == 0 && (Other.m_MapDifficulty < 0 || Other.m_MapDifficulty == MapDifficulty);
				Repeat |= CoveredByOther || CoversOther;
			}
			if(Repeat)
				continue;
			int Fixed = Tier;
			for(int i = 0; i < NUM_FINISH_MODIFIERS; i++)
				if(Modifiers & (1 << i))
					Fixed += s_aModifierPoints[i];
			const bool Freezes = Modifiers & FINISH_MOD_FREEZES;
			const bool Team = Modifiers & FINISH_MOD_TEAM;
			const int MaxTarget = Modifiers == 0 ? 3 : 1;
			for(int Target = 1; Target <= MaxTarget; Target++)
			{
				for(int Level = Freezes ? 1 : 0; Level <= (Freezes ? 3 : 0); Level++)
				{
					for(int TeamLevel = Team ? 1 : 0; TeamLevel <= (Team ? NUM_TEAM_LEVELS : 0); TeamLevel++)
					{
						const int Points = std::max(Fixed + Level + TeamLevel, MIN_FINISH_POINTS) + Target - 1;
						if(Points < MinPoints || Points > MAX_QUEST_POINTS)
							continue;
						uint64_t Weight = s_aPointWeights[Points];
						Weight *= HasMap && !(Modifiers & FINISH_MOD_NO_GROUND) ? MAP_DIFFICULTY_WEIGHT : 100;
						vOptions.push_back({MapDifficulty, Modifiers, Target, Level, TeamLevel, Points, Weight});
						vWeights.push_back(Weight);
					}
				}
			}
		}
	}
	if(vOptions.empty())
		return false;

	const COption *pOption = &vOptions[PickWeighted(Rng, vWeights)];
	Quest.m_MapDifficulty = pOption->m_MapDifficulty;
	Quest.m_Modifiers = pOption->m_Modifiers;
	Quest.m_Target = pOption->m_Target;
	Quest.m_Points = pOption->m_Points;
	if(pOption->m_FreezeLevel > 0)
		Quest.m_MaxFreezes = (int)RollRange(Rng, s_aFreezeRanges[pOption->m_FreezeLevel - 1]);
	if(pOption->m_TeamLevel > 0)
		Quest.m_MinTeamSize = (int)RollRange(Rng, s_aTeamSizeRanges[pOption->m_TeamLevel - 1]);
	return true;
}

void CQuests::FormatQuest(const CQuest &Quest, char *pBuf, int Size) const
{
	const char *pDifficulty = Quest.m_MapDifficulty >= 0 && Quest.m_MapDifficulty < (int)m_vMapDifficulties.size() ? m_vMapDifficulties[Quest.m_MapDifficulty].m_Name.c_str() : "";
	char aMap[96];
	if(pDifficulty[0])
	{
		const char First = pDifficulty[0] | 0x20;
		const bool Vowel = First == 'a' || First == 'e' || First == 'i' || First == 'o' || First == 'u';
		str_format(aMap, sizeof(aMap), "%s %s map", Vowel ? "an" : "a", pDifficulty);
	}
	else
		str_copy(aMap, "a map");

	switch(Quest.m_Type)
	{
	case EQuestType::PLAYTIME:
		str_format(pBuf, Size, "Play for %" PRId64 " minutes", Quest.m_Target);
		break;
	case EQuestType::POWERUPS:
		str_format(pBuf, Size, "Collect %" PRId64 " powerups", Quest.m_Target);
		break;
	case EQuestType::FINISH:
	{
		if(Quest.m_Target == 1)
			str_format(pBuf, Size, "Finish %s", aMap);
		else
			str_format(pBuf, Size, "Finish %" PRId64 " %s%smaps", Quest.m_Target, pDifficulty, pDifficulty[0] ? " " : "");

		bool First = true;
		auto AddClause = [&](const char *pClause) {
			str_append(pBuf, First ? " " : ", ", Size);
			str_append(pBuf, pClause, Size);
			First = false;
		};
		char aClause[64];
		if(Quest.m_Modifiers & FINISH_MOD_NEW)
			AddClause("you haven't finished before");
		if(Quest.m_Modifiers & FINISH_MOD_NO_GROUND)
			AddClause("without touching any platforms");
		if(Quest.m_Modifiers & FINISH_MOD_FREEZES)
		{
			if(Quest.m_MaxFreezes == 0)
				str_copy(aClause, "without getting frozen");
			else
				str_format(aClause, sizeof(aClause), "getting frozen at most %d time%s", Quest.m_MaxFreezes, Quest.m_MaxFreezes == 1 ? "" : "s");
			AddClause(aClause);
		}
		if(Quest.m_Modifiers & FINISH_MOD_NO_WEAPONS)
			AddClause("without any weapons");
		if(Quest.m_Modifiers & FINISH_MOD_SOLO_TEAM)
			AddClause("alone in a team");
		if(Quest.m_Modifiers & FINISH_MOD_TEAM)
		{
			str_format(aClause, sizeof(aClause), "in a team of at least %d", Quest.m_MinTeamSize);
			AddClause(aClause);
		}
		break;
	}
	case EQuestType::TRAVEL:
		str_format(pBuf, Size, "Travel %" PRId64 " blocks", Quest.m_Target);
		break;
	case EQuestType::CASINO_WINS:
		str_format(pBuf, Size, "Win %" PRId64 " times at %s", Quest.m_Target, Quest.m_Param == (int64_t)ECasinoGame::MONEY_WHEEL ? "the money wheel" : "roulette");
		break;
	case EQuestType::HIDESEEK_WINS:
		str_format(pBuf, Size, "Win %" PRId64 " rounds of hide and seek", Quest.m_Target);
		break;
	default:
		pBuf[0] = '\0';
		break;
	}
}

int64_t CQuests::SecondsUntilReset() const
{
	const int64_t ResetAt = (m_Period + 1) * 86400 + (int64_t)g_Config.m_SvDailyRewardResetHour * 3600;
	return std::max<int64_t>(ResetAt - time(0), 0);
}

const char *CQuests::DifficultyName(int Difficulty)
{
	return Difficulty >= 0 && Difficulty < NUM_QUEST_DIFFICULTIES ? s_apDifficultyNames[Difficulty] : "";
}

void CQuests::FillKeys(int64_t *pKeys) const
{
	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
		pKeys[Slot] = m_aQuests[Slot].m_Key;
}

bool CQuests::SameSession(int ClientId, const CPlayer *pExpectedPlayer, const char *pUsername) const
{
	if(!CheckClientId(ClientId) || Server()->ClientSlotEmpty(ClientId) || GameServer()->m_apPlayers[ClientId] != pExpectedPlayer)
		return false;
	const CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	return Acc.m_LoggedIn && str_comp(Acc.m_aUsername, pUsername) == 0;
}

void CQuests::OnLogin(int ClientId)
{
	m_aFinishedMap[ClientId] = EFinishedMap::UNKNOWN;
	if(m_Period >= 0)
		Load(ClientId);
}

void CQuests::OnClientDrop(int ClientId, const char *pReason)
{
	m_aNextDbTick[ClientId] = 0;
	m_aRuns[ClientId] = CRun();
	m_aFinishedMap[ClientId] = EFinishedMap::UNKNOWN;
	m_aHasLastPos[ClientId] = false;
	m_aTravelled[ClientId] = 0.0f;
	m_aNoWeaponPickup[ClientId] = false;
}

void CQuests::ResetSession(int ClientId)
{
	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	Acc.m_QuestPeriod = -1;
	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		Acc.m_aQuestProgress[Slot] = 0;
		Acc.m_aQuestSaved[Slot] = 0;
		Acc.m_aQuestClaimed[Slot] = false;
		Acc.m_aQuestClaimPending[Slot] = false;
	}
}

void CQuests::Load(int ClientId)
{
	CDbConnectionPool *pPool = ((CServer *)Server())->DbPool();
	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	if(!pPool || !Acc.m_LoggedIn || Acc.m_QuestLoadPending)
		return;

	Acc.m_QuestLoadPending = true;
	const int64_t Period = m_Period;
	const int Generation = m_Generation;
	const CPlayer *pExpectedPlayer = GameServer()->m_apPlayers[ClientId];
	const std::string Username = Acc.m_aUsername;

	auto pRes = std::make_shared<CQuestResult>();
	auto pReq = std::make_unique<CQuestLoadRequest>(pRes);
	str_copy(pReq->m_aUsername, Acc.m_aUsername, sizeof(pReq->m_aUsername));
	pReq->m_Period = Period;
	FillKeys(pReq->m_aKey);

	m_vPending.push_back({pRes, [this, ClientId, pExpectedPlayer, Username, Period, Generation](ISqlResult &BaseRes) {
				      if(!SameSession(ClientId, pExpectedPlayer, Username.c_str()))
					      return;
				      CAccountSession &Session = GameServer()->m_aAccounts[ClientId];
				      Session.m_QuestLoadPending = false;

				      auto &Res = static_cast<CQuestResult &>(BaseRes);
				      if(!Res.m_Success || !Res.m_PrimarySucceeded)
				      {
					      m_aNextDbTick[ClientId] = Server()->Tick() + Server()->TickSpeed() * 10;
					      return;
				      }
				      // The quests were rolled again while this was in flight
				      if(Generation != m_Generation)
					      return;

				      // Progress made while loading is added on top
				      for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
				      {
					      Session.m_aQuestProgress[Slot] = std::min(Session.m_aQuestProgress[Slot] + Res.m_aProgress[Slot], std::max(m_aQuests[Slot].m_Target, Res.m_aProgress[Slot]));
					      Session.m_aQuestSaved[Slot] = Res.m_aProgress[Slot];
					      Session.m_aQuestClaimed[Slot] = Res.m_aClaimed[Slot];
					      Session.m_aQuestClaimPending[Slot] = false;
				      }
				      Session.m_QuestPeriod = Period;
			      }});

	pPool->ExecuteWrite(LoadQuests, std::move(pReq), "quests load");
}

void CQuests::LoadFinishedMap(int ClientId)
{
	CDbConnectionPool *pPool = ((CServer *)Server())->DbPool();
	const CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	if(!pPool || !Acc.m_LoggedIn || m_aFinishedMap[ClientId] != EFinishedMap::UNKNOWN)
		return;

	m_aFinishedMap[ClientId] = EFinishedMap::PENDING;
	const CPlayer *pExpectedPlayer = GameServer()->m_apPlayers[ClientId];
	const std::string Username = Acc.m_aUsername;

	auto pRes = std::make_shared<CQuestFinishedResult>();
	auto pReq = std::make_unique<CQuestFinishedRequest>(pRes);
	str_copy(pReq->m_aMap, GameServer()->Map()->BaseName(), sizeof(pReq->m_aMap));
	str_copy(pReq->m_aUsername, Acc.m_aUsername, sizeof(pReq->m_aUsername));
	str_copy(pReq->m_aName, Server()->ClientName(ClientId), sizeof(pReq->m_aName));

	m_vPending.push_back({pRes, [this, ClientId, pExpectedPlayer, Username](ISqlResult &BaseRes) {
				      if(!SameSession(ClientId, pExpectedPlayer, Username.c_str()) || m_aFinishedMap[ClientId] != EFinishedMap::PENDING)
					      return;
				      auto &Res = static_cast<CQuestFinishedResult &>(BaseRes);
				      if(!Res.m_Success)
				      {
					      m_aFinishedMap[ClientId] = EFinishedMap::UNKNOWN;
					      m_aNextDbTick[ClientId] = Server()->Tick() + Server()->TickSpeed() * 10;
					      return;
				      }
				      m_aFinishedMap[ClientId] = Res.m_Finished ? EFinishedMap::YES : EFinishedMap::NO;
			      }});

	pPool->Execute(ReadFinishedMap, std::move(pReq), "quests finished map");
}

void CQuests::LoadTodayStats()
{
	CDbConnectionPool *pPool = ((CServer *)Server())->DbPool();
	if(!pPool || m_StatsPending)
		return;

	m_StatsPending = true;
	const int Generation = m_Generation;
	auto pRes = std::make_shared<CQuestStatsResult>();
	auto pReq = std::make_unique<CQuestStatsRequest>(pRes);
	pReq->m_Period = m_Period;
	FillKeys(pReq->m_aKey);

	m_vPending.push_back({pRes, [this, Generation](ISqlResult &BaseRes) {
				      m_StatsPending = false;
				      auto &Res = static_cast<CQuestStatsResult &>(BaseRes);
				      if(!Res.m_Success || Generation != m_Generation)
					      return;
				      for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
					      m_aCompletedToday[Slot] = Res.m_aCompleted[Slot];
			      }});

	pPool->Execute(ReadTodayStats, std::move(pReq), "quests today stats");
}

void CQuests::SaveProgress(int ClientId, bool WaitForCompletion)
{
	CDbConnectionPool *pPool = ((CServer *)Server())->DbPool();
	if(!pPool || !CheckClientId(ClientId))
		return;
	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	if(!Acc.m_LoggedIn || Acc.m_QuestPeriod < 0)
	{
		if(WaitForCompletion)
			SettlePending(10);
		return;
	}

	std::shared_ptr<ISqlResult> pRes;
	if(WaitForCompletion)
		pRes = std::make_shared<CQuestResult>();
	auto pReq = std::make_unique<CQuestWriteRequest>(pRes);
	str_copy(pReq->m_aUsername, Acc.m_aUsername, sizeof(pReq->m_aUsername));
	pReq->m_Period = Acc.m_QuestPeriod;
	pReq->m_Now = time(0);
	FillKeys(pReq->m_aKey);

	bool Any = false;
	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		if(Acc.m_aQuestProgress[Slot] <= Acc.m_aQuestSaved[Slot])
			continue;
		pReq->m_aWrite[Slot] = true;
		pReq->m_aProgress[Slot] = Acc.m_aQuestProgress[Slot];
		Acc.m_aQuestSaved[Slot] = Acc.m_aQuestProgress[Slot];
		Any = true;
	}
	if(Any)
	{
		if(pRes)
			m_vPending.push_back({pRes, [](ISqlResult &) {}});
		pPool->ExecuteWrite(WriteQuests, std::move(pReq), "quests save");
	}

	// Claims still in flight would otherwise mark the quest claimed without paying out
	if(WaitForCompletion)
		SettlePending(10);
}

void CQuests::SettlePending(int TimeoutSeconds)
{
	const int64_t Start = time_get();
	while(!m_vPending.empty())
	{
		RunPending();
		if(m_vPending.empty())
			break;
		if(time_get() - Start >= TimeoutSeconds * time_freq())
		{
			log_error("sql", "quests timed out waiting for the database");
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
}

void CQuests::Claim(int ClientId, int Slot)
{
	CDbConnectionPool *pPool = ((CServer *)Server())->DbPool();
	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	if(!pPool || Acc.m_aQuestClaimPending[Slot] || Acc.m_aQuestClaimed[Slot])
		return;

	Acc.m_aQuestClaimPending[Slot] = true;
	const int Generation = m_Generation;
	const CQuest Quest = m_aQuests[Slot];
	char aQuest[256];
	FormatQuest(Quest, aQuest, sizeof(aQuest));
	const std::string QuestText = aQuest;
	const CPlayer *pExpectedPlayer = GameServer()->m_apPlayers[ClientId];
	const std::string Username = Acc.m_aUsername;

	auto pRes = std::make_shared<CQuestResult>();
	auto pReq = std::make_unique<CQuestWriteRequest>(pRes);
	str_copy(pReq->m_aUsername, Acc.m_aUsername, sizeof(pReq->m_aUsername));
	pReq->m_Period = Acc.m_QuestPeriod;
	pReq->m_Now = time(0);
	pReq->m_ClaimSlot = Slot;
	str_copy(pReq->m_aaClaimTypes[pReq->m_NumClaimTypes++], QuestTypeKey(Quest.m_Type));
	for(int i = 0; i < NUM_FINISH_MODIFIERS; i++)
		if(Quest.m_Modifiers & (1 << i))
			str_copy(pReq->m_aaClaimTypes[pReq->m_NumClaimTypes++], s_apModifierKeys[i]);
	FillKeys(pReq->m_aKey);
	for(int i = 0; i < NUM_DAILY_QUESTS; i++)
	{
		if(Acc.m_aQuestProgress[i] <= Acc.m_aQuestSaved[i])
			continue;
		pReq->m_aWrite[i] = true;
		pReq->m_aProgress[i] = Acc.m_aQuestProgress[i];
		Acc.m_aQuestSaved[i] = Acc.m_aQuestProgress[i];
	}

	m_vPending.push_back({pRes, [this, ClientId, pExpectedPlayer, Username, Generation, Slot, Quest, QuestText](ISqlResult &BaseRes) {
				      auto &Res = static_cast<CQuestResult &>(BaseRes);
				      const bool DbSuccess = Res.m_Success && Res.m_PrimarySucceeded;
				      const bool Same = SameSession(ClientId, pExpectedPlayer, Username.c_str()) &&
							Generation == m_Generation && GameServer()->m_aAccounts[ClientId].m_QuestPeriod >= 0;
				      if(Same)
				      {
					      CAccountSession &Session = GameServer()->m_aAccounts[ClientId];
					      Session.m_aQuestClaimPending[Slot] = false;
					      if(DbSuccess && (Res.m_Claimed || Res.m_AlreadyClaimed))
						      Session.m_aQuestClaimed[Slot] = true;
					      if(!DbSuccess)
						      m_aNextDbTick[ClientId] = Server()->Tick() + Server()->TickSpeed() * 10;
				      }

				      if(!DbSuccess || !Res.m_Claimed)
					      return;

				      // Shows up right away, the next stats read catches up the other servers
				      if(Generation == m_Generation)
					      m_aCompletedToday[Slot]++;

				      // Claimed after the player left, so it goes to the mailbox instead of being lost
				      CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
				      if(!SameSession(ClientId, pExpectedPlayer, Username.c_str()) || !pPlayer)
				      {
					      SendRewardMail(Username.c_str(), Quest);
					      return;
				      }

				      char aBuf[256];
				      str_format(aBuf, sizeof(aBuf), "Daily quest complete: %s! +%s, +%" PRId64 " XP", QuestText.c_str(), FormatMoney(Quest.m_Money).c_str(), Quest.m_Xp);
				      GameServer()->SendChatTarget(ClientId, aBuf);
				      if(Quest.m_Money > 0)
					      pPlayer->GiveMoney(Quest.m_Money, false);
				      if(Quest.m_Xp > 0)
				      {
					      pPlayer->GiveXP(Quest.m_Xp, "", false);
					      GameServer()->m_AccountManager.SaveAccountsInfo(ClientId, GameServer()->m_aAccounts[ClientId]);
				      }
			      }});

	pPool->ExecuteWrite(WriteQuests, std::move(pReq), "quests claim");
}

void CQuests::SendRewardMail(const char *pUsername, const CQuest &Quest)
{
	CAccounts &Accounts = GameServer()->m_AccountManager;

	char aCmd[256] = "";
	char aCmdName[128] = "";
	char aPart[96];
	if(Quest.m_Money > 0)
	{
		str_format(aPart, sizeof(aPart), "give_money %%d %" PRId64 ";", Quest.m_Money);
		str_append(aCmd, aPart, sizeof(aCmd));
		str_format(aPart, sizeof(aPart), "%s\n", FormatMoney(Quest.m_Money).c_str());
		str_append(aCmdName, aPart, sizeof(aCmdName));
	}
	if(Quest.m_Xp > 0)
	{
		str_format(aPart, sizeof(aPart), "give_xp %%d %" PRId64 ";", Quest.m_Xp);
		str_append(aCmd, aPart, sizeof(aCmd));
		str_format(aPart, sizeof(aPart), "%" PRId64 " XP\n", Quest.m_Xp);
		str_append(aCmdName, aPart, sizeof(aCmdName));
	}
	if(!aCmd[0])
		return;

	char aSubject[64];
	str_format(aSubject, sizeof(aSubject), "Daily Quest - %s", s_apDifficultyNames[Quest.m_Difficulty]);

	char aQuest[256];
	FormatQuest(Quest, aQuest, sizeof(aQuest));
	char aMessage[256];
	str_format(aMessage, sizeof(aMessage), "You completed today's %s quest: %s", s_apDifficultyNames[Quest.m_Difficulty], aQuest);

	Accounts.NewMail(pUsername, aSubject, aMessage, aCmdName, aCmd);
}

void CQuests::AddSlotProgress(int ClientId, int Slot, int64_t Amount)
{
	CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	if(Acc.m_aQuestClaimed[Slot])
		return;
	Acc.m_aQuestProgress[Slot] = std::min(Acc.m_aQuestProgress[Slot] + Amount, m_aQuests[Slot].m_Target);
}

void CQuests::AddProgress(int ClientId, EQuestType Type, int64_t Amount)
{
	if(!g_Config.m_SvDailyQuests || !CheckClientId(ClientId) || Amount <= 0)
		return;
	if(!GameServer()->m_aAccounts[ClientId].m_LoggedIn)
		return;

	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
		if(m_aQuests[Slot].m_Type == Type)
			AddSlotProgress(ClientId, Slot, Amount);
}

void CQuests::OnRaceStart(int ClientId)
{
	if(!CheckClientId(ClientId))
		return;
	CCharacter *pChr = GameServer()->GetPlayerChar(ClientId);
	if(!pChr)
		return;

	CGameTeams &Teams = GameServer()->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);

	CRun &Run = m_aRuns[ClientId];
	Run = CRun();
	Run.m_Active = true;
	Run.m_WasFrozen = pChr->m_FreezeTime > 0;
	Run.m_SoloAtStart = Team != TEAM_FLOCK && Team != TEAM_SUPER && Teams.TeamSize(Team) == 1;
	Run.m_HadWeapon = HasAnyWeapon(pChr);
}

void CQuests::OnAllWeaponsDropped(int ClientId)
{
	if(!g_Config.m_SvDailyQuests || !CheckClientId(ClientId) || m_aNoWeaponPickup[ClientId])
		return;
	const CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
	CCharacter *pChr = GameServer()->GetPlayerChar(ClientId);
	if(!Acc.m_LoggedIn || !pChr || pChr->m_DDRaceState == ERaceState::STARTED)
		return;

	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		if(m_aQuests[Slot].m_Type != EQuestType::FINISH || !(m_aQuests[Slot].m_Modifiers & FINISH_MOD_NO_WEAPONS) || Acc.m_aQuestClaimed[Slot])
			continue;
		m_aNoWeaponPickup[ClientId] = true;
		SendChatTarget(ClientId, "Weapon pickups disabled for today's no-weapons quest, use /weaponpickup to turn them back on");
		return;
	}
}

void CQuests::OnCasinoWin(int ClientId, ECasinoGame Game)
{
	if(!g_Config.m_SvDailyQuests || !CheckClientId(ClientId) || !GameServer()->m_aAccounts[ClientId].m_LoggedIn)
		return;
	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
		if(m_aQuests[Slot].m_Type == EQuestType::CASINO_WINS && m_aQuests[Slot].m_Param == (int64_t)Game)
			AddSlotProgress(ClientId, Slot, 1);
}

void CQuests::OnCharacterSpawned(CCharacter *pChr)
{
	const int ClientId = pChr->GetPlayer()->GetCid();
	if(!NoWeaponPickup(ClientId))
		return;
	for(int i = 0; i < NUM_EXTRA_WEAPONS; i++)
		if(pChr->Core()->m_aWeapons[i].m_Got)
			pChr->GiveWeapon(i, true);
	pChr->SetActiveWeapon(WEAPON_NONE);
}

void CQuests::OnUnfreezeTile(int ClientId)
{
	if(!CheckClientId(ClientId))
		return;
	CRun &Run = m_aRuns[ClientId];
	if(Run.m_Active && Run.m_PendingFreezeTick >= 0 && Server()->Tick() - Run.m_PendingFreezeTick <= Server()->TickSpeed())
		Run.m_PendingFreezeTick = -1;
}

void CQuests::InvalidateRun(int ClientId)
{
	if(CheckClientId(ClientId))
		m_aRuns[ClientId].m_Active = false;
}

void CQuests::OnCharacterDie(int ClientId, int Killer, int Weapon, bool SendKillMsg)
{
	InvalidateRun(ClientId);
}

void CQuests::TrackTravel()
{
	int Slot = 0;
	while(Slot < NUM_DAILY_QUESTS && m_aQuests[Slot].m_Type != EQuestType::TRAVEL)
		Slot++;
	if(Slot == NUM_DAILY_QUESTS)
		return;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
		CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
		const CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
		if(!pChr || !Acc.m_LoggedIn || Acc.m_aQuestClaimed[Slot])
		{
			m_aHasLastPos[ClientId] = false;
			continue;
		}

		const vec2 Pos = pChr->GetPos();
		if(m_aHasLastPos[ClientId] && pChr->m_FreezeTime <= 0 && !pPlayer->IsAfk())
		{
			// Capped by speed, so teleports, loads and swaps travel nothing
			m_aTravelled[ClientId] += std::min(distance(Pos, m_aLastPos[ClientId]), length(pChr->GetVelocity()));
			if(m_aTravelled[ClientId] >= 32.0f)
			{
				const int Blocks = (int)(m_aTravelled[ClientId] / 32.0f);
				m_aTravelled[ClientId] -= Blocks * 32.0f;
				AddSlotProgress(ClientId, Slot, Blocks);
			}
		}
		m_aLastPos[ClientId] = Pos;
		m_aHasLastPos[ClientId] = true;
	}
}

void CQuests::OnPostTick()
{
	if(g_Config.m_SvDailyQuests)
		TrackTravel();

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CRun &Run = m_aRuns[ClientId];
		if(!Run.m_Active)
			continue;

		CCharacter *pChr = GameServer()->GetPlayerChar(ClientId);
		if(!pChr || pChr->m_DDRaceState != ERaceState::STARTED)
		{
			Run.m_Active = false;
			continue;
		}

		if(HasAnyWeapon(pChr))
			Run.m_HadWeapon = true;

		// Held back for a second, an unfreeze tile in that time excuses it
		const bool Frozen = pChr->m_FreezeTime > 0;
		if(Frozen && !Run.m_WasFrozen)
			Run.m_PendingFreezeTick = Server()->Tick();
		if(Run.m_PendingFreezeTick >= 0 && (!Frozen || Server()->Tick() - Run.m_PendingFreezeTick > Server()->TickSpeed()))
		{
			Run.m_Freezes++;
			Run.m_PendingFreezeTick = -1;
		}
		Run.m_WasFrozen = Frozen;

		// The ground the start line sits on is free, only landing after the first time in the air counts
		const bool Grounded = OnSafeGround(pChr);
		if(!Grounded)
			Run.m_LeftGround = true;
		else if(Run.m_LeftGround)
			Run.m_TouchedGround = true;
	}
}

void CQuests::OnRaceFinish(int ClientId)
{
	if(!g_Config.m_SvDailyQuests || !CheckClientId(ClientId))
		return;

	CRun Run = m_aRuns[ClientId];
	m_aRuns[ClientId] = CRun();
	const EFinishedMap FinishedMap = m_aFinishedMap[ClientId];
	if(FinishedMap == EFinishedMap::NO)
		m_aFinishedMap[ClientId] = EFinishedMap::YES;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !GameServer()->m_aAccounts[ClientId].m_LoggedIn)
		return;
	if(pPlayer->MultiMapIdx() != DefaultMapIndex || pPlayer->m_NotEligibleForFinish || Console()->Cheated())
		return;

	CGameTeams &Teams = GameServer()->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(Teams.IsPractice(Team))
		return;

	const char *pMapDifficulty = GameServer()->m_MapInfoCache.m_aServer;
	// A map never finished before is fine whatever its difficulty
	const bool Excluded = IsExcludedDifficulty(pMapDifficulty);

	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		const CQuest &Quest = m_aQuests[Slot];
		if(Quest.m_MapDifficulty >= 0 &&
			(Quest.m_MapDifficulty >= (int)m_vMapDifficulties.size() || str_comp_nocase(m_vMapDifficulties[Quest.m_MapDifficulty].m_Name.c_str(), pMapDifficulty) != 0))
			continue;

		if(Quest.m_Type != EQuestType::FINISH)
			continue;

		const int Mods = Quest.m_Modifiers;
		if(Excluded && !(Mods & FINISH_MOD_NEW))
			continue;
		const bool InTeam = Team != TEAM_FLOCK && Team != TEAM_SUPER;
		bool Done = true;
		if(Mods & FINISH_MOD_NEW)
			Done &= FinishedMap == EFinishedMap::NO;
		if(Mods & FINISH_MOD_NO_GROUND)
			Done &= Run.m_Active && !Run.m_TouchedGround;
		if(Mods & FINISH_MOD_FREEZES)
			Done &= Run.m_Active && Run.m_Freezes + (Run.m_PendingFreezeTick >= 0) <= Quest.m_MaxFreezes;
		if(Mods & FINISH_MOD_NO_WEAPONS)
			Done &= Run.m_Active && !Run.m_HadWeapon;
		if(Mods & FINISH_MOD_SOLO_TEAM)
			Done &= Run.m_Active && Run.m_SoloAtStart && InTeam && Teams.TeamSize(Team) == 1;
		if(Mods & FINISH_MOD_TEAM)
			Done &= InTeam && Teams.TeamSize(Team) >= Quest.m_MinTeamSize;
		if(Done)
			AddSlotProgress(ClientId, Slot, 1);
	}
}

void CQuests::RunPending()
{
	if(m_vPending.empty())
		return;
	std::vector<CPending> vReady;
	for(auto It = m_vPending.begin(); It != m_vPending.end();)
	{
		if(It->m_pRes->m_Completed.load())
		{
			vReady.push_back(std::move(*It));
			It = m_vPending.erase(It);
		}
		else
			++It;
	}
	for(CPending &Ready : vReady)
		Ready.m_Callback(*Ready.m_pRes);
}

void CQuests::OnPreReload()
{
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		SaveProgress(ClientId);

	SettlePending(5);
	m_vPending.clear();

	// The rebuilt component rolls again, so everyone reloads against it
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		GameServer()->m_aAccounts[ClientId].m_QuestLoadPending = false;
		ResetSession(ClientId);
	}
}

void CQuests::OnTick()
{
	RunPending();

	const int64_t Period = CAccounts::DailyPeriod(time(0));
	if(Period != m_Period || m_RerollPending)
	{
		const bool Rollover = m_Period >= 0 && Period != m_Period;
		// Saved against the quests it was made on, before they are replaced
		if(m_Period >= 0)
		{
			for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
			{
				SaveProgress(ClientId);
				ResetSession(ClientId);
			}
		}
		Roll(Period);
		m_Period = Period;
		m_RerollPending = false;
		for(int64_t &Completed : m_aCompletedToday)
			Completed = 0;
		m_NextStatsTick = 0;
		if(Rollover && g_Config.m_SvDailyQuests)
			GameServer()->SendChat(-1, TEAM_ALL, "New daily quests are out, check /quests");
	}

	if(!g_Config.m_SvDailyQuests || Server()->Tick() % Server()->TickSpeed() != 0)
		return;

	if(Server()->Tick() >= m_NextStatsTick)
	{
		m_NextStatsTick = Server()->Tick() + Server()->TickSpeed() * 60;
		LoadTodayStats();
	}

	const bool PeriodicSave = Server()->Tick() % (Server()->TickSpeed() * 60 * 5) == 0;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CAccountSession &Acc = GameServer()->m_aAccounts[ClientId];
		if(!Acc.m_LoggedIn || Acc.m_QuestLoadPending || m_aNextDbTick[ClientId] > Server()->Tick())
			continue;

		if(m_aFinishedMap[ClientId] == EFinishedMap::UNKNOWN)
			LoadFinishedMap(ClientId);

		if(Acc.m_QuestPeriod < 0)
		{
			Load(ClientId);
			continue;
		}

		for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
		{
			const CQuest &Quest = m_aQuests[Slot];
			if(Quest.Valid() && !Acc.m_aQuestClaimed[Slot] && Acc.m_aQuestProgress[Slot] >= Quest.m_Target)
				Claim(ClientId, Slot);
		}

		if(PeriodicSave)
			SaveProgress(ClientId);
	}
}

void CQuests::ConQuests(IConsole::IResult *pResult, void *pUserData)
{
	CQuests *pSelf = (CQuests *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId))
		return;

	if(!g_Config.m_SvDailyQuests || pSelf->m_Period < 0)
	{
		pSelf->SendChatTarget(ClientId, "Daily quests are disabled");
		return;
	}

	const CAccountSession &Acc = pSelf->GameServer()->m_aAccounts[ClientId];
	const bool Tracked = Acc.m_LoggedIn && Acc.m_QuestPeriod == pSelf->m_Period;

	const int64_t Left = pSelf->SecondsUntilReset();
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "Daily Quests, new ones in %" PRId64 "h %" PRId64 "m:", Left / 3600, (Left / 60) % 60);
	pSelf->SendChatTarget(ClientId, aBuf);

	for(int Slot = 0; Slot < NUM_DAILY_QUESTS; Slot++)
	{
		const CQuest &Quest = pSelf->m_aQuests[Slot];
		if(!Quest.Valid())
			continue;

		char aQuest[256];
		pSelf->FormatQuest(Quest, aQuest, sizeof(aQuest));
		char aProgress[64] = "";
		if(Tracked)
		{
			if(Acc.m_aQuestClaimed[Slot])
				str_copy(aProgress, " - done");
			else if(Quest.m_Target > 1)
				str_format(aProgress, sizeof(aProgress), " - %" PRId64 "/%" PRId64, Acc.m_aQuestProgress[Slot], Quest.m_Target);
		}
		str_format(aBuf, sizeof(aBuf), "[%s] %s%s (%s, %" PRId64 " XP)",
			s_apDifficultyNames[Quest.m_Difficulty], aQuest, aProgress,
			FormatMoney(Quest.m_Money).c_str(), Quest.m_Xp);
		pSelf->SendChatTarget(ClientId, aBuf);
	}

	if(!Acc.m_LoggedIn)
		pSelf->SendChatTarget(ClientId, "Log in to track your progress");
}
