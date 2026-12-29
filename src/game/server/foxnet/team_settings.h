// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_TEAM_SETTINGS_H
#define GAME_SERVER_FOXNET_TEAM_SETTINGS_H

#include <array>
#include <iterator>

// What regular members may do in a team that has a captain
enum class ETeamSetting
{
	INVITE,
	LOCK,
	TEAM0MODE,
	START,
	KILL,
	VOTES,
	PRACTICE,
	SAVE,
	NUM
};

constexpr int NUM_TEAM_SETTINGS = (int)ETeamSetting::NUM;

class CTeamSettingInfo
{
public:
	const char *m_pCommand;
	const char *m_pConfigKey;
	const char *m_pDescription;
};

constexpr CTeamSettingInfo g_aTeamSettingInfos[] = {
	{"invite", "TeamMemberInvite", "Members can invite"},
	{"lock", "TeamMemberLock", "Members can lock and unlock"},
	{"team0mode", "TeamMemberTeam0Mode", "Members can use team 0 mode"},
	{"start", "TeamMemberStart", "Members can start the map"},
	{"kill", "TeamMemberKill", "Members can kill the team"},
	{"votes", "TeamMemberVotes", "Members can start kick/pause votes"},
	{"practice", "TeamMemberPractice", "Members can start practice votes"},
	{"save", "TeamMemberSave", "Members can save and load"},
};
static_assert(std::size(g_aTeamSettingInfos) == NUM_TEAM_SETTINGS);

class CTeamSettings
{
public:
	std::array<bool, NUM_TEAM_SETTINGS> m_aAllowed;

	CTeamSettings() { m_aAllowed.fill(true); }
	bool Allowed(ETeamSetting Setting) const { return m_aAllowed[(int)Setting]; }
	bool operator==(const CTeamSettings &Other) const { return m_aAllowed == Other.m_aAllowed; }
	bool operator!=(const CTeamSettings &Other) const { return !(*this == Other); }
};

#endif // GAME_SERVER_FOXNET_TEAM_SETTINGS_H
