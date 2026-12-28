/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
/* Based on Race mod stuff and tweaked by GreYFoX@GTi and others to fit our DDRace needs. */
#include "ddnet.h"

#include <base/time.h>

#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>
#include <engine/shared/protocol7.h>

#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>
#include <game/server/score.h>
#include <game/version.h>

//<FoxNet
#define GAME_TYPE_NAME "FoxNetwork"
#define TEST_TYPE_NAME "TestFoxNetwork"
// FoxNet>

CGameControllerDDNet::CGameControllerDDNet(class CGameContext *pGameServer) :
	IGameController(pGameServer)
{
	m_pGameType = g_Config.m_SvTestingCommands ? TEST_TYPE_NAME : GAME_TYPE_NAME;
	m_GameFlags = protocol7::GAMEFLAG_RACE;
}

CGameControllerDDNet::~CGameControllerDDNet() = default;

CScore *CGameControllerDDNet::Score()
{
	return GameServer()->Score();
}

void CGameControllerDDNet::HandleCharacterTiles(CCharacter *pChr, int MultiMapIdx)
{
	CPlayer *pPlayer = pChr->GetPlayer();
	const int ClientId = pPlayer->GetCid();

	int TileIndex = pChr->Collision()->GetTileIndex(MultiMapIdx);
	int TileFIndex = pChr->Collision()->GetFrontTileIndex(MultiMapIdx);

	//Sensitivity
	int S1 = pChr->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x + pChr->GetProximityRadius() / 3.f, pChr->GetPos().y - pChr->GetProximityRadius() / 3.f));
	int S2 = pChr->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x + pChr->GetProximityRadius() / 3.f, pChr->GetPos().y + pChr->GetProximityRadius() / 3.f));
	int S3 = pChr->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x - pChr->GetProximityRadius() / 3.f, pChr->GetPos().y - pChr->GetProximityRadius() / 3.f));
	int S4 = pChr->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x - pChr->GetProximityRadius() / 3.f, pChr->GetPos().y + pChr->GetProximityRadius() / 3.f));
	int Tile1 = pChr->Collision()->GetTileIndex(S1);
	int Tile2 = pChr->Collision()->GetTileIndex(S2);
	int Tile3 = pChr->Collision()->GetTileIndex(S3);
	int Tile4 = pChr->Collision()->GetTileIndex(S4);
	int FTile1 = pChr->Collision()->GetFrontTileIndex(S1);
	int FTile2 = pChr->Collision()->GetFrontTileIndex(S2);
	int FTile3 = pChr->Collision()->GetFrontTileIndex(S3);
	int FTile4 = pChr->Collision()->GetFrontTileIndex(S4);

	const ERaceState PlayerDDRaceState = pChr->m_DDRaceState;
	bool IsOnStartTile = (TileIndex == TILE_START) || (TileFIndex == TILE_START) || FTile1 == TILE_START || FTile2 == TILE_START || FTile3 == TILE_START || FTile4 == TILE_START || Tile1 == TILE_START || Tile2 == TILE_START || Tile3 == TILE_START || Tile4 == TILE_START;
	// start
	if(IsOnStartTile && PlayerDDRaceState != ERaceState::CHEATED)
	{
		const int Team = GameServer()->GetDDRaceTeam(ClientId);
		if(Teams().GetSaving(Team))
		{
			GameServer()->SendStartWarning(ClientId, "You can't start while loading/saving of team is in progress");
			pChr->Die(ClientId, WEAPON_WORLD);
			return;
		}
		// <FoxNet
		if(PlayerDDRaceState != ERaceState::FINISHED && Teams().StartBlocked(ClientId))
		{
			GameServer()->SendStartWarning(ClientId, "Your team captain has to start first");
			Teams().KillAtStart(ClientId);
			return;
		}
		// FoxNet>
		if(g_Config.m_SvTeam == SV_TEAM_MANDATORY && (Team == TEAM_FLOCK || Teams().TeamSize(Team) <= 1))
		{
			GameServer()->SendStartWarning(ClientId, "You have to be in a team with other tees to start");
			pChr->Die(ClientId, WEAPON_WORLD);
			return;
		}
		if(g_Config.m_SvTeam != SV_TEAM_FORCED_SOLO && Team != TEAM_FLOCK && Teams().IsValidTeamNumber(Team) && Teams().TeamSize(Team) < g_Config.m_SvMinTeamSize && !Teams().TeamFlock(Team))
		{
			if(pPlayer && (pPlayer->m_LastSoloTeamWarning == -1 || pPlayer->m_LastSoloTeamWarning < Server()->Tick() - 120 * Server()->TickSpeed()))
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), "Your team has fewer than %d players, so your team rank won't count", g_Config.m_SvMinTeamSize);
				GameServer()->SendStartWarning(ClientId, aBuf);

				pPlayer->m_LastSoloTeamWarning = Server()->Tick(); // FoxNet
			}
		}
		if(g_Config.m_SvResetPickups)
		{
			pChr->ResetPickups();
		}

		Teams().OnCharacterStart(ClientId);
		pChr->m_LastTimeCp = -1;
		pChr->m_LastTimeCpBroadcasted = -1;
		for(float &CurrentTimeCp : pChr->m_aCurrentTimeCp)
		{
			CurrentTimeCp = 0.0f;
		}
	}

	// finish
	if(((TileIndex == TILE_FINISH) || (TileFIndex == TILE_FINISH) || FTile1 == TILE_FINISH || FTile2 == TILE_FINISH || FTile3 == TILE_FINISH || FTile4 == TILE_FINISH || Tile1 == TILE_FINISH || Tile2 == TILE_FINISH || Tile3 == TILE_FINISH || Tile4 == TILE_FINISH) && PlayerDDRaceState == ERaceState::STARTED)
		Teams().OnCharacterFinish(ClientId);

	// unlock team
	else if(((TileIndex == TILE_UNLOCK_TEAM) || (TileFIndex == TILE_UNLOCK_TEAM)) && Teams().TeamLocked(GameServer()->GetDDRaceTeam(ClientId)))
	{
		Teams().SetTeamLock(GameServer()->GetDDRaceTeam(ClientId), false);
		GameServer()->SendChatTeam(GameServer()->GetDDRaceTeam(ClientId), "Your team was unlocked by an unlock team tile");
	}

	// solo part
	if((TileIndex == TILE_SOLO_ENABLE) || (TileFIndex == TILE_SOLO_ENABLE))
	{
		pChr->SetSpawnSolo(false);
		if(!Teams().m_Core.GetSolo(ClientId))
		{
			GameServer()->SendChatTarget(ClientId, "You are now in a solo part");
			pChr->SetSolo(true);
		}
	}
	else if((TileIndex == TILE_SOLO_DISABLE) || (TileFIndex == TILE_SOLO_DISABLE))
	{
		pChr->SetSpawnSolo(false);
		if(Teams().m_Core.GetSolo(ClientId))
		{
			GameServer()->SendChatTarget(ClientId, "You are now out of the solo part");
			pChr->SetSolo(false);
		}
	}
}

void CGameControllerDDNet::SetArmorProgress(CCharacter *pCharacter, int Progress)
{
	pCharacter->SetArmor(std::clamp(10 - (Progress / 15), 0, 10));
}

int CGameControllerDDNet::SnapPlayerScore(int SnappingClient, CPlayer *pPlayer)
{
	bool HideScore = g_Config.m_SvHideScore && SnappingClient != pPlayer->GetCid();
	std::optional<float> Score = GameServer()->Score()->PlayerData(pPlayer->GetCid())->m_BestTime;

	if(Server()->IsSixup(SnappingClient))
	{
		if(!Score.has_value() || HideScore)
			return protocol7::FinishTime::NOT_FINISHED;

		// Times are in milliseconds for 0.7
		return static_cast<int>(time_milliseconds_from_seconds(Score.value()));
	}

	// This is the time sent to the player while ingame (do not confuse to the one reported to the master server).
	// Due to clients expecting this as a negative value, we have to make sure it's negative.
	// Special numbers:
	// -9999 or FinishTime::NOT_FINISHED_TIMESCORE: means no time and isn't displayed in the scoreboard.
	if(!Score.has_value() || HideScore)
		return FinishTime::NOT_FINISHED_TIMESCORE;

	// Times are in seconds for 0.6
	int ScoreSeconds = Score.value();

	// shift the time by a second if the player actually took 9999
	// seconds to finish the map.
	if(-ScoreSeconds == FinishTime::NOT_FINISHED_TIMESCORE)
		return -ScoreSeconds - 1;
	return -ScoreSeconds;
}

IGameController::CFinishTime CGameControllerDDNet::SnapPlayerTime(int SnappingClient, CPlayer *pPlayer)
{
	std::optional<float> BestTime = GameServer()->Score()->PlayerData(pPlayer->GetCid())->m_BestTime;
	if(BestTime.has_value() && (!g_Config.m_SvHideScore || SnappingClient == pPlayer->GetCid()))
	{
		// don't make the clients believe, we support times in milliseconds.
		int64_t TimeCentiseconds = time_even_centiseconds_from_seconds(BestTime.value());
		return CFinishTime(static_cast<int>(TimeCentiseconds / 100), static_cast<int>(TimeCentiseconds % 100) * 10);
	}
	return CFinishTime::NotFinished();
}

IGameController::CFinishTime CGameControllerDDNet::SnapMapBestTime(int SnappingClient)
{
	if(m_CurrentRecord.has_value() && !g_Config.m_SvHideScore)
	{
		// don't make the clients believe, we support times in milliseconds.
		int64_t TimeCentiseconds = time_even_centiseconds_from_seconds(m_CurrentRecord.value());
		return CFinishTime(static_cast<int>(TimeCentiseconds / 100), static_cast<int>(TimeCentiseconds % 100) * 10);
	}
	return CFinishTime::NotFinished();
}

void CGameControllerDDNet::OnPlayerConnect(CPlayer *pPlayer)
{
	IGameController::OnPlayerConnect(pPlayer);
	int ClientId = pPlayer->GetCid();

	// init the player
	Score()->PlayerData(ClientId)->Reset();

	// Can't set score here as LoadScore() is threaded, run it in
	// LoadScoreThreaded() instead
	Score()->LoadPlayerData(ClientId);

	if(!Server()->ClientPrevIngame(ClientId))
	{
		// <FoxNet
		char PlayerInfo[24] = " (No Client Info)";

		int ClientVersion = Server()->GetClientVersion(ClientId);
		if(ClientVersion >= 0)
			str_format(PlayerInfo, sizeof(PlayerInfo), "(%s %d)", Server()->GetCustomClient(ClientId), ClientVersion);
		else
			str_format(PlayerInfo, sizeof(PlayerInfo), "(%s)", Server()->GetCustomClient(ClientId));
		char aBuf[512];
		str_format(aBuf, sizeof(aBuf), "'%s' entered and joined the %s %s", Server()->ClientName(ClientId), GetTeamName(pPlayer->GetTeam()), PlayerInfo);
		if(!Server()->QuietJoin(ClientId))
		{
			GameServer()->SendChat(-1, TEAM_ALL, aBuf, -1);
		}
		else
		{
			for(CPlayer *pRec : GameServer()->m_apPlayers)
			{
				if(!pRec)
					continue;
				if(Server()->ClientSlotEmpty(pRec->GetCid()))
					continue;
				if(Server()->QuietJoin(pRec->GetCid()) || Server()->IsRconAuthed(pRec->GetCid()))
					pRec->SendChat(aBuf);
			}
		}

		pPlayer->SendChatFmt("FoxNetwork Mod %s", GameServer()->Version());

		if(GameServer()->IsWeekend())
			pPlayer->SendChat("2x XP/Money weekend");
	}
	GameServer()->SendMovingTilesInfo(ClientId);
	// FoxNet>
}

void CGameControllerDDNet::OnPlayerDisconnect(CPlayer *pPlayer, const char *pReason)
{
	int ClientId = pPlayer->GetCid();
	bool WasModerator = pPlayer->m_Moderating && Server()->ClientIngame(ClientId);

	IGameController::OnPlayerDisconnect(pPlayer, pReason);

	if(!GameServer()->PlayerModerating() && WasModerator)
		GameServer()->SendChat(-1, TEAM_ALL, "Server kick/spec votes are no longer actively moderated.");

	if(g_Config.m_SvTeam != SV_TEAM_FORCED_SOLO)
		Teams().SetForceCharacterTeam(ClientId, TEAM_FLOCK);

	for(int Team = TEAM_FLOCK + 1; Team < TEAM_SUPER; Team++)
		if(Teams().IsInvited(Team, ClientId))
			Teams().SetClientInvited(Team, ClientId, false);

	// <FoxNet
	for(int Team = TEAM_FLOCK + 1; Team < TEAM_SUPER; Team++)
		Teams().SetKicked(Team, ClientId, false);
	// FoxNet>
}

void CGameControllerDDNet::OnReset()
{
	IGameController::OnReset();
	Teams().Reset();
}

void CGameControllerDDNet::Tick()
{
	IGameController::Tick();
	Teams().ProcessSaveTeam();
	Teams().Tick();
}

void CGameControllerDDNet::DoTeamChange(class CPlayer *pPlayer, int Team, bool DoChatMsg)
{
	if(!IsValidTeam(Team))
		return;

	if(Team == pPlayer->GetTeam())
		return;

	CCharacter *pCharacter = pPlayer->GetCharacter();

	if(Team == TEAM_SPECTATORS)
	{
		if(g_Config.m_SvTeam != SV_TEAM_FORCED_SOLO && pCharacter)
		{
			Teams().OnCharacterDeath(pPlayer->GetCid(), WEAPON_GAME);
			// Joining spectators should not kill a locked team, but should still
			// check if the team finished by you leaving it.
			int DDRTeam = pCharacter->Team();
			Teams().SetForceCharacterTeam(pPlayer->GetCid(), TEAM_FLOCK);
			Teams().CheckTeamFinished(DDRTeam);
		}
	}

	IGameController::DoTeamChange(pPlayer, Team, /* Suppress chat message */ false);
}
