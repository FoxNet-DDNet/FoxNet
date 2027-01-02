// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <base/log.h>
#include <base/str.h>

#include <engine/server.h>
#include <engine/shared/config.h>

#include <game/server/entities/character.h>
#include <game/server/foxnet/components/accounts/accounts.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>
#include <game/server/teams.h>

void CGameTeams::ResetCaptain(int Team)
{
	m_aCaptain[Team] = CAPTAIN_NONE;
	m_aTeamSettings[Team] = CTeamSettings();
	m_aKicked[Team].reset();
	m_CaptainRevision++;
}

void CGameTeams::OnMembershipChange(int ClientId, int OldTeam)
{
	m_aJoinOrder[ClientId] = ++m_OrderCounter;
	m_aPromoteOrder[ClientId] = 0;
	m_CaptainRevision++;

	if(OldTeam == TEAM_FLOCK || OldTeam == TEAM_SUPER || !IsValidTeamNumber(OldTeam))
		return;

	if(TeamSize(OldTeam) == 0)
		ResetCaptain(OldTeam);
	else if(m_aCaptain[OldTeam] == ClientId)
		m_aCaptain[OldTeam] = CAPTAIN_PENDING;
}

void CGameTeams::UpdateCaptains()
{
	for(int Team = TEAM_FLOCK + 1; Team < TEAM_SUPER; Team++)
	{
		// a save in progress may still disband the team
		if(m_aCaptain[Team] != CAPTAIN_PENDING || GetSaving(Team))
			continue;

		int Successor = -1;
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(m_Core.Team(i) != Team || !GetPlayer(i))
				continue;
			if(Successor == -1)
			{
				Successor = i;
				continue;
			}

			const bool Promoted = m_aPromoteOrder[i] != 0;
			const bool SuccessorPromoted = m_aPromoteOrder[Successor] != 0;
			if(Promoted != SuccessorPromoted)
			{
				if(Promoted)
					Successor = i;
			}
			else if(Promoted ? m_aPromoteOrder[i] < m_aPromoteOrder[Successor] : m_aJoinOrder[i] < m_aJoinOrder[Successor])
				Successor = i;
		}

		if(Successor == -1)
		{
			ResetCaptain(Team);
			continue;
		}

		SetCaptain(Team, Successor);
		if(g_Config.m_SvTeamCaptain)
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), "'%s' is now the team captain.", Server()->ClientName(Successor));
			GameServer()->SendChatTeam(Team, aBuf);
		}
	}
}

bool CGameTeams::CaptainAvailable(int Team) const
{
	return g_Config.m_SvTeamCaptain && g_Config.m_SvTeam != SV_TEAM_FORBIDDEN && g_Config.m_SvTeam != SV_TEAM_FORCED_SOLO &&
	       Team != TEAM_FLOCK && Team != TEAM_SUPER && IsValidTeamNumber(Team);
}

bool CGameTeams::HasCaptain(int Team) const
{
	return CaptainAvailable(Team) && m_aCaptain[Team] != CAPTAIN_NONE;
}

int CGameTeams::Captain(int Team) const
{
	return HasCaptain(Team) && m_aCaptain[Team] >= 0 ? m_aCaptain[Team] : -1;
}

bool CGameTeams::IsCaptain(int ClientId) const
{
	return Captain(m_Core.Team(ClientId)) == ClientId;
}

bool CGameTeams::IsPromoted(int ClientId) const
{
	return HasCaptain(m_Core.Team(ClientId)) && m_aPromoteOrder[ClientId] != 0;
}

bool CGameTeams::IsPrivileged(int ClientId) const
{
	return IsCaptain(ClientId) || IsPromoted(ClientId);
}

bool CGameTeams::CanClaimCaptain(int ClientId) const
{
	const int Team = m_Core.Team(ClientId);
	int JoinedBefore = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_Core.Team(i) == Team && m_aJoinOrder[i] < m_aJoinOrder[ClientId])
			JoinedBefore++;
	}
	return JoinedBefore < 3;
}

void CGameTeams::SetCaptain(int Team, int ClientId)
{
	m_aCaptain[Team] = ClientId;
	m_aPromoteOrder[ClientId] = 0;
	m_CaptainRevision++;
}

void CGameTeams::SetPromoted(int ClientId, bool Promoted)
{
	m_aPromoteOrder[ClientId] = Promoted ? ++m_OrderCounter : 0;
	m_CaptainRevision++;
}

const CTeamSettings &CGameTeams::TeamSettings(int Team) const
{
	return m_aTeamSettings[Team];
}

void CGameTeams::SetTeamSettings(int Team, const CTeamSettings &Settings)
{
	m_aTeamSettings[Team] = Settings;
	m_CaptainRevision++;
}

void CGameTeams::ChangeTeamSetting(int ClientId, ETeamSetting Setting, bool Allowed)
{
	const int Team = m_Core.Team(ClientId);
	m_aTeamSettings[Team].m_aAllowed[(int)Setting] = Allowed;
	GameServer()->m_aAccounts[ClientId].m_Configs.m_TeamSettings.m_aAllowed[(int)Setting] = Allowed;
	m_CaptainRevision++;

	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "'%s' changed a team setting: %s: %s", Server()->ClientName(ClientId), g_aTeamSettingInfos[(int)Setting].m_pDescription, Allowed ? "on" : "off");
	GameServer()->SendChatTeam(Team, aBuf);
}

void CGameTeams::LoadSavedTeamSettings(int ClientId)
{
	const int Team = m_Core.Team(ClientId);
	SetTeamSettings(Team, GameServer()->m_aAccounts[ClientId].m_Configs.m_TeamSettings);

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "'%s' loaded their saved team settings.", Server()->ClientName(ClientId));
	GameServer()->SendChatTeam(Team, aBuf);
}

bool CGameTeams::IsAllowed(int ClientId, ETeamSetting Setting) const
{
	const int Team = m_Core.Team(ClientId);
	if(!HasCaptain(Team) || m_aTeamSettings[Team].Allowed(Setting))
		return true;
	if(Setting == ETeamSetting::PRACTICE)
		return IsCaptain(ClientId);
	return IsPrivileged(ClientId);
}

bool CGameTeams::KillBlocked(int ClientId) const
{
	const int Team = m_Core.Team(ClientId);
	return TeamLocked(Team) && !TeamFlock(Team) && m_aTeamState[Team] != ETeamState::OPEN && !IsAllowed(ClientId, ETeamSetting::KILL);
}

bool CGameTeams::StartBlocked(int ClientId) const
{
	const int Team = m_Core.Team(ClientId);
	return !TeamFlock(Team) && m_aTeamState[Team] < ETeamState::STARTED && !IsAllowed(ClientId, ETeamSetting::START);
}

void CGameTeams::KillAtStart(int ClientId)
{
	m_StartKillId = ClientId;
	Character(ClientId)->Die(ClientId, WEAPON_WORLD);
	m_StartKillId = -1;
}

bool CGameTeams::IsKicked(int Team, int ClientId) const
{
	return CaptainAvailable(Team) && m_aKicked[Team].test(ClientId);
}

void CGameTeams::SetKicked(int Team, int ClientId, bool Kicked)
{
	m_aKicked[Team].set(ClientId, Kicked);
}

void CGameTeams::KickFromTeam(int ClientId)
{
	const int Team = m_Core.Team(ClientId);

	// the vote is limited to the creator's team, which is about to change
	GameServer()->AbortTeamVoteOnKick(ClientId);

	SetClientInvited(Team, ClientId, false);
	SetKicked(Team, ClientId, true);

	CCharacter *pChr = Character(ClientId);
	if(!pChr)
		OnCharacterDeath(ClientId, WEAPON_GAME); // marks the team unfinishable if needed
	else if(pChr->m_DDRaceState == ERaceState::STARTED || IsPractice(Team))
		GetPlayer(ClientId)->KillCharacter(WEAPON_GAME);

	if(m_Core.Team(ClientId) == Team)
		SetForceCharacterTeam(ClientId, TEAM_FLOCK);
}

void CGameTeams::LeaveByKill(int ClientId)
{
	const int Team = m_Core.Team(ClientId);
	if(GetSaving(Team))
	{
		log_info("chatresp", "You can't leave while team save or load is in progress");
		return;
	}
	if(GameServer()->IsRunningKickOrSpecVote(ClientId))
	{
		log_info("chatresp", "You are running a vote, please try again after the vote is done!");
		return;
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "'%s' left the team.", Server()->ClientName(ClientId));
	GameServer()->SendChatTeam(Team, aBuf);

	// WEAPON_GAME keeps the rest of the locked team alive
	GetPlayer(ClientId)->KillCharacter(WEAPON_GAME);
	GetPlayer(ClientId)->Respawn();
}

bool CGameTeams::PracticeVoteRunning(int Team) const
{
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		const CPlayer *pPlayer = GameServer()->m_apPlayers[i];
		if(pPlayer && m_Core.Team(i) == Team && pPlayer->m_VotedForPractice)
			return true;
	}
	return false;
}

void CGameTeams::CancelPracticeVote(int Team)
{
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		CPlayer *pPlayer = GetPlayer(i);
		if(pPlayer && m_Core.Team(i) == Team)
			pPlayer->m_VotedForPractice = false;
	}
}
