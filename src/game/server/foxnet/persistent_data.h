// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_PERSISTENT_DATA_H
#define GAME_SERVER_FOXNET_PERSISTENT_DATA_H

#include <base/system.h>

#include <game/server/foxnet/components/accounts/accounts.h>

#include <vector>

class CPlayer;

class CSavePlayerData
{
public:
	CSavePlayerData() = default;
	~CSavePlayerData() = default;
	void Save(CPlayer *pPlayer);
	bool Load(CPlayer *pPlayer) const;

private:
	CAccConfigs m_Configs;
	char m_aUsername[ACC_MAX_USERNAME_LENGTH] = "";

	EAbility m_Ability = EAbility::None;

	int m_AccLoginAttempts = 0;
	int m_AccRegisters = 0;

	bool m_Invisible = false;
	bool m_Vanish = false;
	int m_ExtraPing = 0;
	bool m_IgnoreGamelayer = false;
	bool m_TelekinesisImmunity = false;
	bool m_IncludeServerInfo = true;

	bool m_Obfuscated = false;
	bool m_SpiderHook = false;
	bool m_Spazzing = false;

	int m_Page = 0;
	int m_SubPage = 0;
	bool m_SupportsCosmeticSnaps = false;
};

#endif // GAME_SERVER_FOXNET_PERSISTENT_DATA_H
