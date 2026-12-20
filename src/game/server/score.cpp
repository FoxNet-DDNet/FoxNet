#include "score.h"

#include "player.h"
#include "save.h"
#include "scoreworker.h"

#include <base/dbg.h>
#include <base/io.h>
#include <base/log.h>
#include <base/secure.h>
#include <base/str.h>

#include <engine/server.h>
#include <engine/server/databases/connection_pool.h>
#include <engine/shared/config.h>
#include <engine/shared/console.h>
#include <engine/shared/linereader.h>
#include <engine/storage.h>

#include <generated/wordlist.h>

#include <game/server/gamecontext.h>
#include <game/server/gamemodes/ddnet.h>
#include <game/team_state.h>

#include <memory>

class IDbConnection;

std::shared_ptr<CScorePlayerResult> CScore::NewSqlPlayerResult(int ClientId)
{
	CPlayer *pCurPlayer = GameServer()->m_apPlayers[ClientId];
	if(pCurPlayer->m_ScoreQueryResult != nullptr) // TODO: send player a message: "too many requests"
		return nullptr;
	pCurPlayer->m_ScoreQueryResult = std::make_shared<CScorePlayerResult>();
	return pCurPlayer->m_ScoreQueryResult;
}

void CScore::ExecPlayerThread(
	bool (*pFuncPtr)(IDbConnection *, const ISqlData *, char *pError, int ErrorSize),
	const char *pThreadName,
	int ClientId,
	const char *pName,
	int Offset)
{
	constexpr int MaxOffset = 1000000000;
	if(Offset < -MaxOffset || Offset > MaxOffset)
	{
		GameServer()->SendChatTarget(ClientId, "Rank offset is out of bounds");
		return;
	}

	auto pResult = NewSqlPlayerResult(ClientId);
	if(pResult == nullptr)
		return;
	auto Tmp = std::make_unique<CSqlPlayerRequest>(pResult);
	str_copy(Tmp->m_aName, pName);
	str_copy(Tmp->m_aMap, GameServer()->MapName(ClientId));
	str_copy(Tmp->m_aServer, g_Config.m_SvSqlServerName);
	str_copy(Tmp->m_aRequestingPlayer, Server()->ClientName(ClientId));
	Tmp->m_Offset = Offset;

	m_pPool->Execute(pFuncPtr, std::move(Tmp), pThreadName);
}

bool CScore::RateLimitPlayer(int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer == nullptr)
		return true;
	if(pPlayer->m_LastSqlQuery + (int64_t)g_Config.m_SvSqlQueriesDelay * Server()->TickSpeed() >= Server()->Tick())
		return true;
	pPlayer->m_LastSqlQuery = Server()->Tick();
	return false;
}

void CScore::GeneratePassphrase(char *pBuf, int BufSize)
{
	for(int i = 0; i < 3; i++)
	{
		if(i != 0)
			str_append(pBuf, " ", BufSize);
		// TODO: decide if the slight bias towards lower numbers is ok
		int Rand = m_Prng.RandomBits() % m_vWordlist.size();
		str_append(pBuf, m_vWordlist[Rand].c_str(), BufSize);
	}
}

CScore::CScore(CGameContext *pGameServer, CDbConnectionPool *pPool) :
	m_pPool(pPool),
	m_pGameServer(pGameServer),
	m_pServer(pGameServer->Server())
{
	LoadBestTime();

	uint64_t aSeed[2];
	secure_random_fill(aSeed, sizeof(aSeed));
	m_Prng.Seed(aSeed);

	CLineReader LineReader;
	if(LineReader.OpenFile(GameServer()->Storage()->OpenFile("wordlist.txt", IOFLAG_READ, IStorage::TYPE_ALL)))
	{
		while(const char *pLine = LineReader.Get())
		{
			char aWord[32] = {0};
			sscanf(pLine, "%*s %31s", aWord);
			aWord[31] = 0;
			m_vWordlist.emplace_back(aWord);
		}
	}
	else
	{
		dbg_msg("sql", "failed to open wordlist, using fallback");
		m_vWordlist.assign(std::begin(g_aFallbackWordlist), std::end(g_aFallbackWordlist));
	}

	if(m_vWordlist.size() < 1000)
	{
		dbg_msg("sql", "too few words in wordlist");
		Server()->SetErrorShutdown("sql too few words in wordlist");
		return;
	}
}

void CScore::LoadBestTime()
{
	if(m_pGameServer->m_pController->m_pLoadBestTimeResult)
		return; // already in progress

	auto LoadBestTimeResult = std::make_shared<CScoreLoadBestTimeResult>();
	m_pGameServer->m_pController->m_pLoadBestTimeResult = LoadBestTimeResult;

	auto Tmp = std::make_unique<CSqlLoadBestTimeRequest>(LoadBestTimeResult);
	str_copy(Tmp->m_aMap, GameServer()->Map()->BaseName());
	m_pPool->Execute(CScoreWorker::LoadBestTime, std::move(Tmp), "load best time");
}

void CScore::LoadMapInfo()
{
	if(m_pGameServer->m_pLoadMapInfoResult)
		return; // already in progress

	auto pResult = std::make_shared<CScorePlayerResult>();
	m_pGameServer->m_pLoadMapInfoResult = pResult;

	auto Tmp = std::make_unique<CSqlPlayerRequest>(pResult);
	str_copy(Tmp->m_aName, GameServer()->Map()->BaseName());
	Tmp->m_aRequestingPlayer[0] = '\0'; // no player, so no "your time" in result
	m_pPool->Execute(CScoreWorker::MapInfo, std::move(Tmp), "load map info");
}

void CScore::LoadPlayerData(int ClientId, const char *pName)
{
	ExecPlayerThread(CScoreWorker::LoadPlayerData, "load player data", ClientId, pName, 0);
}

void CScore::LoadPlayerTimeCp(int ClientId, const char *pName)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::LoadPlayerTimeCp, "load player timecp", ClientId, pName, 0);
}

void CScore::MapVote(int ClientId, const char *pMapName)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::MapVote, "map vote", ClientId, pMapName, 0);
}

void CScore::MapInfo(int ClientId, const char *pMapName)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::MapInfo, "map info", ClientId, pMapName, 0);
}

void CScore::SaveScore(int ClientId, int TimeTicks, const char *pTimestamp, const float aTimeCp[NUM_CHECKPOINTS], bool NotEligible)
{
	CConsole *pCon = (CConsole *)GameServer()->Console();
	if(pCon->Cheated() || NotEligible)
		return;

	GameServer()->TeehistorianRecordPlayerFinish(ClientId, TimeTicks);

	CPlayer *pCurPlayer = GameServer()->m_apPlayers[ClientId];
	if(pCurPlayer->m_ScoreFinishResult != nullptr)
		dbg_msg("sql", "WARNING: previous save score result didn't complete, overwriting it now");
	pCurPlayer->m_ScoreFinishResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlScoreData>(pCurPlayer->m_ScoreFinishResult);
	str_copy(Tmp->m_aMap, GameServer()->MapName(ClientId));
	FormatUuid(GameServer()->GameUuid(), Tmp->m_aGameUuid, sizeof(Tmp->m_aGameUuid));
	Tmp->m_ClientId = ClientId;
	const CAccountSession &Account = GameServer()->m_aAccounts[ClientId];
	if(Account.m_LoggedIn)
		str_copy(Tmp->m_aAccountUsername, Account.m_aUsername);
	str_copy(Tmp->m_aName, Server()->ClientName(ClientId));
	Tmp->m_Time = (float)(TimeTicks) / (float)Server()->TickSpeed();
	str_copy(Tmp->m_aTimestamp, pTimestamp);
	for(int i = 0; i < NUM_CHECKPOINTS; i++)
		Tmp->m_aCurrentTimeCp[i] = aTimeCp[i];

	m_pPool->ExecuteWrite(CScoreWorker::SaveScore, std::move(Tmp), "save score");
}

void CScore::SaveTeamScore(int Team, int *pClientIds, unsigned int Size, int TimeTicks, const char *pTimestamp)
{
	CConsole *pCon = (CConsole *)GameServer()->Console();
	if(pCon->Cheated())
		return;
	int OneClientId = pClientIds[0];
	for(unsigned int i = 0; i < Size; i++)
	{
		if(GameServer()->m_apPlayers[pClientIds[i]]->m_NotEligibleForFinish)
			return;
	}

	GameServer()->TeehistorianRecordTeamFinish(Team, TimeTicks);

	auto Tmp = std::make_unique<CSqlTeamScoreData>();
	for(unsigned int i = 0; i < Size; i++)
	{
		str_copy(Tmp->m_aaNames[i], Server()->ClientName(pClientIds[i]));
		const CAccountSession &Account = GameServer()->m_aAccounts[pClientIds[i]];
		if(Account.m_LoggedIn)
			str_copy(Tmp->m_aaAccountUsernames[i], Account.m_aUsername);
	}
	Tmp->m_Size = Size;
	Tmp->m_Time = (float)TimeTicks / (float)Server()->TickSpeed();
	str_copy(Tmp->m_aTimestamp, pTimestamp);
	FormatUuid(GameServer()->GameUuid(), Tmp->m_aGameUuid, sizeof(Tmp->m_aGameUuid));
	str_copy(Tmp->m_aMap, GameServer()->MapName(OneClientId));
	Tmp->m_TeamrankUuid = RandomUuid();

	m_pPool->ExecuteWrite(CScoreWorker::SaveTeamScore, std::move(Tmp), "save team score");
}

void CScore::ShowRank(int ClientId, const char *pName)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowRank, "show rank", ClientId, pName, 0);
}

std::shared_ptr<std::atomic<int>> CScore::QueryRunRank(int ClientId, float Time, bool ScoreQueued)
{
	auto pRank = std::make_shared<std::atomic<int>>(-1);
	auto Tmp = std::make_unique<CSqlPlayerRequest>(std::make_shared<CScorePlayerResult>());
	str_copy(Tmp->m_aMap, GameServer()->MapName(ClientId));
	Tmp->m_RunTime = Time;
	Tmp->m_pRunRank = pRank;
	if(ScoreQueued)
		Tmp->m_pRunScoreSave = GameServer()->m_apPlayers[ClientId]->m_ScoreFinishResult;
	m_pPool->Execute(CScoreWorker::RunRank, std::move(Tmp), "run rank");
	return pRank;
}

void CScore::ShowTeamRank(int ClientId, const char *pName)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowTeamRank, "show team rank", ClientId, pName, 0);
}

void CScore::ShowTop(int ClientId, int Offset)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowTop, "show top5", ClientId, "", Offset);
}

void CScore::ShowTeamTop5(int ClientId, int Offset)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowTeamTop5, "show team top5", ClientId, "", Offset);
}

void CScore::ShowPlayerTeamTop5(int ClientId, const char *pName, int Offset)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowPlayerTeamTop5, "show team top5 player", ClientId, pName, Offset);
}

void CScore::ShowTimes(int ClientId, int Offset)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowTimes, "show times", ClientId, "", Offset);
}

void CScore::ShowTimes(int ClientId, const char *pName, int Offset)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowTimes, "show times", ClientId, pName, Offset);
}

void CScore::ShowPoints(int ClientId, const char *pName)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowPoints, "show points", ClientId, pName, 0);
}

void CScore::ShowTopPoints(int ClientId, int Offset)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::ShowTopPoints, "show top points", ClientId, "", Offset);
}

static void CopyRandomMapSizes(CSqlRandomMapRequest *pRequest, const std::vector<std::string> &vSizes)
{
	pRequest->m_NumSizes = std::min<int>(vSizes.size(), MAX_RANDOM_MAP_SIZES);
	for(int i = 0; i < pRequest->m_NumSizes; i++)
		str_copy(pRequest->m_aaSizes[i], vSizes[i].c_str());
}

void CScore::RandomMap(int ClientId, int MinStars, int MaxStars, const std::vector<std::string> &vSizes)
{
	auto pResult = std::make_shared<CScoreRandomMapResult>(ClientId);
	GameServer()->m_SqlRandomMapResult = pResult;

	auto Tmp = std::make_unique<CSqlRandomMapRequest>(pResult);
	Tmp->m_MinStars = MinStars;
	Tmp->m_MaxStars = MaxStars;
	CopyRandomMapSizes(Tmp.get(), vSizes);
	str_copy(Tmp->m_aCurrentMap, GameServer()->Map()->BaseName());
	str_copy(Tmp->m_aServerType, g_Config.m_SvServerType);
	str_copy(Tmp->m_aRequestingPlayer, ClientId == -1 ? "nameless tee" : GameServer()->Server()->ClientName(ClientId));

	m_pPool->Execute(CScoreWorker::RandomMap, std::move(Tmp), "random map");
}

void CScore::RandomUnfinishedMap(int ClientId, int MinStars, int MaxStars, const std::vector<std::string> &vSizes)
{
	auto pResult = std::make_shared<CScoreRandomMapResult>(ClientId);
	GameServer()->m_SqlRandomMapResult = pResult;

	auto Tmp = std::make_unique<CSqlRandomMapRequest>(pResult);
	Tmp->m_MinStars = MinStars;
	Tmp->m_MaxStars = MaxStars;
	CopyRandomMapSizes(Tmp.get(), vSizes);
	str_copy(Tmp->m_aCurrentMap, GameServer()->Map()->BaseName());
	str_copy(Tmp->m_aServerType, g_Config.m_SvServerType);
	str_copy(Tmp->m_aRequestingPlayer, ClientId == -1 ? "nameless tee" : GameServer()->Server()->ClientName(ClientId));

	m_pPool->Execute(CScoreWorker::RandomUnfinishedMap, std::move(Tmp), "random unfinished map");
}

void CScore::SaveTeam(int ClientId, const char *pCode, const char *pServer)
{
	if(RateLimitPlayer(ClientId))
		return;
	auto *pController = GameServer()->m_pController;
	int Team = pController->Teams().m_Core.Team(ClientId);
	if(pController->Teams().GetSaving(Team))
	{
		GameServer()->SendChatTarget(ClientId, "Team save already in progress");
		return;
	}
	if(pController->Teams().IsPractice(Team))
	{
		GameServer()->SendChatTarget(ClientId, "Team save disabled for teams in practice mode");
		return;
	}

	auto SaveResult = std::make_shared<CScoreSaveResult>(ClientId, Server()->ClientName(ClientId), pServer);
	SaveResult->m_SaveId = RandomUuid();
	ESaveResult Result = SaveResult->m_SavedTeam.Save(GameServer(), Team);
	if(CSaveTeam::HandleSaveError(Result, ClientId, GameServer()))
		return;
	pController->Teams().SetSaving(Team, SaveResult);

	auto Tmp = std::make_unique<CSqlTeamSaveData>(SaveResult);
	str_copy(Tmp->m_aCode, pCode);
	str_copy(Tmp->m_aMap, GameServer()->MapName(ClientId));
	str_copy(Tmp->m_aServer, pServer);
	str_copy(Tmp->m_aClientName, this->Server()->ClientName(ClientId));
	Tmp->m_aGeneratedCode[0] = '\0';
	GeneratePassphrase(Tmp->m_aGeneratedCode, sizeof(Tmp->m_aGeneratedCode));

	pController->Teams().KillCharacterOrTeam(ClientId, Team);

	GameServer()->SendSaveCode(
		Team,
		SaveResult->m_SavedTeam.GetMembersCount(),
		SAVESTATE_PENDING,
		"",
		SaveResult->m_aRequestingPlayer,
		Tmp->m_aServer,
		Tmp->m_aGeneratedCode,
		Tmp->m_aCode);

	m_pPool->ExecuteWrite(CScoreWorker::SaveTeam, std::move(Tmp), "save team");
}

void CScore::LoadTeam(const char *pCode, int ClientId)
{
	if(RateLimitPlayer(ClientId))
		return;
	auto *pController = GameServer()->m_pController;
	int Team = pController->Teams().m_Core.Team(ClientId);
	if(pController->Teams().GetSaving(Team))
	{
		GameServer()->SendChatTarget(ClientId, "Team load already in progress");
		return;
	}
	if(!pController->Teams().IsValidTeamNumber(Team) || (g_Config.m_SvTeam != SV_TEAM_FORCED_SOLO && Team == TEAM_FLOCK))
	{
		GameServer()->SendChatTarget(ClientId, "You have to be in a team (from 1-127)");
		return;
	}
	if(pController->Teams().GetTeamState(Team) != ETeamState::OPEN)
	{
		GameServer()->SendChatTarget(ClientId, "Team can't be loaded while racing");
		return;
	}
	if(pController->Teams().TeamFlock(Team))
	{
		GameServer()->SendChatTarget(ClientId, "Team can't be loaded while in team 0 mode");
		return;
	}
	if(pController->Teams().IsPractice(Team))
	{
		GameServer()->SendChatTarget(ClientId, "Team can't be loaded while practice is enabled");
		return;
	}
	auto SaveResult = std::make_shared<CScoreSaveResult>(ClientId, Server()->ClientName(ClientId), g_Config.m_SvSqlServerName);
	SaveResult->m_Status = CScoreSaveResult::LOAD_FAILED;
	pController->Teams().SetSaving(Team, SaveResult);
	auto Tmp = std::make_unique<CSqlTeamLoadRequest>(SaveResult);
	str_copy(Tmp->m_aCode, pCode);
	str_copy(Tmp->m_aMap, GameServer()->MapName(ClientId));
	str_copy(Tmp->m_aRequestingPlayer, Server()->ClientName(ClientId));
	Tmp->m_NumPlayer = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(pController->Teams().m_Core.Team(i) == Team)
		{
			// put all names at the beginning of the array
			str_copy(Tmp->m_aClientNames[Tmp->m_NumPlayer], Server()->ClientName(i));
			Tmp->m_aClientId[Tmp->m_NumPlayer] = i;
			Tmp->m_NumPlayer++;
		}
	}
	m_pPool->ExecuteWrite(CScoreWorker::LoadTeam, std::move(Tmp), "load team");
}

void CScore::GetSaves(int ClientId)
{
	if(RateLimitPlayer(ClientId))
		return;
	ExecPlayerThread(CScoreWorker::GetSaves, "get saves", ClientId, "", 0);
}
// <FoxNet
void CScore::InsertMapEntry(const char *pMapName, const char *pServer, const char *pMapper, int Points, int Stars, const char *pSize, const char *pTimestamp)
{
	auto pResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlNewMapEntry>(pResult);

	str_copy(Tmp->m_aMap, pMapName, sizeof(Tmp->m_aMap));
	str_copy(Tmp->m_aServer, pServer, sizeof(Tmp->m_aServer));
	str_copy(Tmp->m_aMapper, pMapper, sizeof(Tmp->m_aMapper));
	Tmp->m_Points = Points;
	Tmp->m_Stars = Stars;
	str_copy(Tmp->m_aSize, pSize, sizeof(Tmp->m_aSize));
	str_copy(Tmp->m_aTimestamp, pTimestamp, sizeof(Tmp->m_aTimestamp));

	m_pPool->ExecuteWrite(CScoreWorker::InsertMapEntry, std::move(Tmp), "insert map entry");
}

void CScore::UpdateMapEntrySize(const char *pMapName, const char *pSize)
{
	auto pResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlUpdateMapEntrySize>(pResult);

	str_copy(Tmp->m_aMapName, pMapName, sizeof(Tmp->m_aMapName));
	str_copy(Tmp->m_aSize, pSize, sizeof(Tmp->m_aSize));

	m_pPool->ExecuteWrite(CScoreWorker::UpdateMapEntrySize, std::move(Tmp), "update map entry size");
}

void CScore::RemoveMapEntry(const char *pMapName)
{
	auto pResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlRemoveMapEntry>(pResult);

	str_copy(Tmp->m_aMapName, pMapName, sizeof(Tmp->m_aMapName));

	m_pPool->ExecuteWrite(CScoreWorker::RemoveMapEntry, std::move(Tmp), "remove map entry");
}

void CScore::InsertPlayerRecord(int ClientId, const char *pName, const char *pMap, float Time)
{
	CPlayer *pCurPlayer = GameServer()->m_apPlayers[ClientId];
	if(pCurPlayer->m_ScoreFinishResult != nullptr)
		dbg_msg("sql", "WARNING: previous save score result didn't complete, overwriting it now");
	pCurPlayer->m_ScoreFinishResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlScoreData>(pCurPlayer->m_ScoreFinishResult);

	str_copy(Tmp->m_aMap, pMap, sizeof(Tmp->m_aMap));
	str_copy(Tmp->m_aName, pName, sizeof(Tmp->m_aName));
	FormatUuid(GameServer()->GameUuid(), Tmp->m_aGameUuid, sizeof(Tmp->m_aGameUuid));

	Tmp->m_ClientId = ClientId;
	Tmp->m_Time = Time;

	char aTimestamp[TIMESTAMP_STR_LENGTH];
	str_timestamp_format(aTimestamp, sizeof(aTimestamp), TimestampFormat::SPACE);
	str_copy(Tmp->m_aTimestamp, aTimestamp, sizeof(Tmp->m_aTimestamp));

	for(float &TimeCp : Tmp->m_aCurrentTimeCp)
		TimeCp = 0.0f;

	m_pPool->ExecuteWrite(CScoreWorker::SaveScore, std::move(Tmp), "save score");
}

void CScore::RemovePlayerRecords(const char *pName, const char *pMap)
{
	auto pResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlPlayerRequest>(pResult);

	str_copy(Tmp->m_aName, pName, sizeof(Tmp->m_aName));
	str_copy(Tmp->m_aMap, pMap, sizeof(Tmp->m_aMap));
	str_copy(Tmp->m_aRequestingPlayer, pName, sizeof(Tmp->m_aRequestingPlayer));

	m_pPool->ExecuteWrite(CScoreWorker::RemovePlayerMapRecords, std::move(Tmp), "remove player map records");
}

void CScore::RemovePlayerRecordWithTime(const char *pName, const char *pMap, int64_t TimeCentiseconds)
{
	auto pResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlScoreData>(pResult);

	str_copy(Tmp->m_aName, pName, sizeof(Tmp->m_aName));
	str_copy(Tmp->m_aMap, pMap, sizeof(Tmp->m_aMap));
	Tmp->m_RecordTimeCentiseconds = TimeCentiseconds;

	m_pPool->ExecuteWrite(CScoreWorker::RemovePlayerRecordWithTime, std::move(Tmp), "remove player record with time");
}

void CScore::RemoveAllPlayerRecords(const char *pName)
{
	auto pResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlPlayerRequest>(pResult);

	str_copy(Tmp->m_aName, pName, sizeof(Tmp->m_aName));
	str_copy(Tmp->m_aRequestingPlayer, pName, sizeof(Tmp->m_aRequestingPlayer));

	m_pPool->ExecuteWrite(CScoreWorker::RemoveAllPlayerRecords, std::move(Tmp), "remove all player map records");
}

void CScore::RestorePlayerRecords(const char *pName, const char *pMap)
{
	auto Tmp = std::make_unique<CSqlPlayerRequest>(std::make_shared<CScorePlayerResult>());
	str_copy(Tmp->m_aName, pName);
	str_copy(Tmp->m_aMap, pMap);
	m_pPool->ExecuteWrite(CScoreWorker::RestorePlayerMapRecords, std::move(Tmp), "restore player map records");
}

void CScore::RestorePlayerRecordWithTime(const char *pName, const char *pMap, int64_t TimeCentiseconds)
{
	auto Tmp = std::make_unique<CSqlScoreData>(std::make_shared<CScorePlayerResult>());
	str_copy(Tmp->m_aName, pName);
	str_copy(Tmp->m_aMap, pMap);
	Tmp->m_RecordTimeCentiseconds = TimeCentiseconds;
	m_pPool->ExecuteWrite(CScoreWorker::RestorePlayerRecordWithTime, std::move(Tmp), "restore player record with time");
}

void CScore::RestoreAllPlayerRecords(const char *pName)
{
	auto Tmp = std::make_unique<CSqlPlayerRequest>(std::make_shared<CScorePlayerResult>());
	str_copy(Tmp->m_aName, pName);
	m_pPool->ExecuteWrite(CScoreWorker::RestoreAllPlayerRecords, std::move(Tmp), "restore all player records");
}

void CScore::ListDeletedRecords(const char *pName, int Page)
{
	if(GameServer()->m_pDeletedRecordsResult != nullptr)
	{
		log_info("score", "Already loading deleted records, try again in a moment");
		return;
	}
	auto pResult = std::make_shared<CScoreDeletedRecordsResult>();
	GameServer()->m_pDeletedRecordsResult = pResult;
	auto Tmp = std::make_unique<CSqlDeletedRecordsRequest>(pResult);
	str_copy(Tmp->m_aName, pName);
	Tmp->m_Page = Page;
	m_pPool->Execute(CScoreWorker::ListDeletedRecords, std::move(Tmp), "list deleted records");
}

void CScore::CacheMapInfo()
{
	GameServer()->m_MapInfoCache = CGameContext::CCachedMapInfo();

	auto pResult = std::make_shared<CScorePlayerResult>();
	auto Tmp = std::make_unique<CSqlMapCacheRequest>(pResult);

	str_copy(Tmp->m_aMap, GameServer()->Map()->BaseName(), sizeof(Tmp->m_aMap));
	str_copy(Tmp->m_aServer, g_Config.m_SvSqlServerName, sizeof(Tmp->m_aServer));
	Tmp->m_pGameServer = GameServer();

	m_pPool->ExecuteWrite(CScoreWorker::CacheMapInfo, std::move(Tmp), "cache map info");
}
// FoxNet>
