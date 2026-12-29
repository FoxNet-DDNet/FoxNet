// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "antibob.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/shared/config.h>

#include <engine/console.h>

#include <game/collision.h>
#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>
#include <game/server/teams.h>

CAntibobContext g_AntibobContext;
static FAntibobBanHook s_pBanHook = nullptr;
static FAntibobUnbanHook s_pUnbanHook = nullptr;
static FAntibobClearBansHook s_pClearBansHook = nullptr;

void AntibobNotifyBan(int ClientId, int64_t Expires, const char *pReason, const char *pTarget, bool Range, int ActorClientId, bool VerbatimReason)
{
	if(s_pBanHook)
		s_pBanHook(ClientId, Expires, pReason, pTarget, Range, ActorClientId, VerbatimReason);
}

void AntibobNotifyUnban(const char *pTarget, bool Range)
{
	if(s_pUnbanHook)
		s_pUnbanHook(pTarget, Range);
}

void AntibobNotifyClearBans()
{
	if(s_pClearBansHook)
		s_pClearBansHook();
}

extern "C" {

void AntibobRegisterBanHooks(FAntibobBanHook pBanHook, FAntibobUnbanHook pUnbanHook, FAntibobClearBansHook pClearHook)
{
	s_pBanHook = pBanHook;
	s_pUnbanHook = pUnbanHook;
	s_pClearBansHook = pClearHook;
}

int AntibobVersion()
{
	// 12.00
	return 1200;
}

void AntibobRcon(const char *pLine)
{
	if(!g_AntibobContext.m_pConsole)
	{
		log_error("antibob", "console not initialized yet");
		return;
	}
	g_AntibobContext.m_pConsole->ExecuteLine(pLine, IConsole::CLIENT_ID_FOXNET);
}

bool AntibobBanIp(const char *pIp, int Seconds, const char *pReason)
{
	if(!g_AntibobContext.m_pGameServer || !pIp || !pReason)
		return false;
	NETADDR Addr;
	if(net_addr_from_str(&Addr, pIp) != 0)
		return false;
	return g_AntibobContext.m_pGameServer->Server()->BanAddr(&Addr, Seconds, pReason, false) >= 0;
}

bool AntibobPublishFingerprint(const char *pCommand)
{
	if(!g_AntibobContext.m_pGameServer || !pCommand || !str_startswith(pCommand, "antibot fingerprint_"))
		return false;
	if(!g_Config.m_SvCommandRelayUrl[0] || !g_Config.m_SvCommandRelayToken[0])
		return false;
	g_AntibobContext.m_pGameServer->Server()->PublishConsoleCommand(pCommand);
	return true;
}

static int AntibobMultiMapIndex(CGameContext *pGameServer, int ClientId)
{
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && pGameServer->m_apPlayers[ClientId])
		return pGameServer->m_apPlayers[ClientId]->MultiMapIdx();
	return DefaultMapIndex;
}

static CCollision *AntibobCollision(CGameContext *pGameServer, int ClientId)
{
	CCharacter *pCharacter = ClientId >= 0 && ClientId < MAX_CLIENTS ? pGameServer->GetPlayerChar(ClientId) : nullptr;
	return pCharacter ? pCharacter->Collision() : pGameServer->Collision(AntibobMultiMapIndex(pGameServer, ClientId));
}

bool AntibobMapSize(int ClientId, int *pWidth, int *pHeight)
{
	if(!g_AntibobContext.m_pGameServer || !pWidth || !pHeight)
		return false;
	CGameContext *pGameServer = g_AntibobContext.m_pGameServer;
	const CCollision *pCollision = AntibobCollision(pGameServer, ClientId);
	*pWidth = pCollision->GetWidth();
	*pHeight = pCollision->GetHeight();
	return true;
}

bool AntibobTile(int ClientId, int TileX, int TileY, CAntibobTileData *pData)
{
	if(!pData)
		return false;
	*pData = {};
	if(!g_AntibobContext.m_pGameServer)
		return false;
	CGameContext *pGameServer = g_AntibobContext.m_pGameServer;
	const int MultiMapIndex = AntibobMultiMapIndex(pGameServer, ClientId);
	const int Team = ClientId >= 0 && ClientId < MAX_CLIENTS && pGameServer->m_apPlayers[ClientId] ? pGameServer->GetDDRaceTeam(ClientId) : 0;
	const CCollision *pCollision = AntibobCollision(pGameServer, ClientId);
	if(TileX < 0 || TileY < 0 || TileX >= pCollision->GetWidth() || TileY >= pCollision->GetHeight())
		return false;

	const int Index = pCollision->GetPureMapIndex(TileX * 32, TileY * 32);
	const CTile *pFront = pCollision->FrontLayer();
	const CSwitchTile *pSwitch = pCollision->SwitchLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();
	pData->m_Game = pCollision->GetTileIndex(Index);
	pData->m_GameFlags = pCollision->GetTileFlags(Index);
	if(pFront)
	{
		pData->m_Front = pCollision->GetFrontTileIndex(Index);
		pData->m_FrontFlags = pCollision->GetFrontTileFlags(Index);
	}
	if(pSwitch)
	{
		pData->m_Switch = pSwitch[Index].m_Type;
		pData->m_SwitchFlags = pSwitch[Index].m_Flags;
		pData->m_SwitchNumber = pSwitch[Index].m_Number;
		pData->m_SwitchDelay = pSwitch[Index].m_Delay;
		pData->m_SwitchActive = pSwitch[Index].m_Number == 0;
		const auto &vMaps = pGameServer->Switchers();
		if(MultiMapIndex >= 0 && MultiMapIndex < (int)vMaps.size() && pSwitch[Index].m_Number > 0 && pSwitch[Index].m_Number < vMaps[MultiMapIndex].size() && Team >= 0 && Team < MAX_CLIENTS)
			pData->m_SwitchActive = vMaps[MultiMapIndex][pSwitch[Index].m_Number].m_aStatus[Team];
	}
	if(pTele)
	{
		pData->m_Tele = pTele[Index].m_Type;
		pData->m_TeleNumber = pTele[Index].m_Number;
	}
	return true;
}

unsigned int AntibobPlayerFlags(int ClientId)
{
	if(!g_AntibobContext.m_pGameServer || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return 0;
	unsigned int Flags = 0;
	// Checked before the character, a debug dummy must stay exempt even while it has
	// no character at all (joining, dead, dropping).
	if(g_AntibobContext.m_pGameServer->Server()->DebugDummy(ClientId))
		Flags |= ANTIBOB_PLAYERFLAG_DUMMY;

	CCharacter *pCharacter = g_AntibobContext.m_pGameServer->GetPlayerChar(ClientId);
	if(!pCharacter)
		return Flags;
	if(pCharacter->Teams()->IsPractice(pCharacter->Team()))
		Flags |= ANTIBOB_PLAYERFLAG_PRACTICE;
	if(pCharacter->Core()->m_DeepFrozen || pCharacter->m_FreezeTime > 0 || pCharacter->Core()->m_LiveFrozen)
		Flags |= ANTIBOB_PLAYERFLAG_FROZEN;

	// Other things that override movement in some way
	if(pCharacter->m_Ufo.Active() || pCharacter->m_Spider.Active() || pCharacter->m_InSnake)
		Flags |= ANTIBOB_PLAYERFLAG_FROZEN;
	return Flags;
}

int AntibobServerPort()
{
	if(!g_AntibobContext.m_pGameServer)
		return 0;
	return g_AntibobContext.m_pGameServer->Server()->Port();
}

void AntibobServerInstance(char *pBuf, int BufSize)
{
	if(!pBuf || BufSize <= 0)
		return;
	// Raw name, the module decides how to join it onto a title.
	str_copy(pBuf, g_Config.m_SvAccountsInstance, BufSize);
}

void AntibobKeepReplays()
{
	if(g_AntibobContext.m_pGameServer)
		g_AntibobContext.m_pGameServer->Server()->KeepReplays();
}

bool AntibobSendDemo(int ClientId, int Seconds, const char *pWebhookUrl, const char *pPayload, bool IgnoreCooldown)
{
	return g_AntibobContext.m_pGameServer && g_AntibobContext.m_pGameServer->Server()->SendAntibotDemo(ClientId, Seconds, pWebhookUrl, pPayload, IgnoreCooldown);
}

void AntibobMarkDemo(int ClientId, const char *pText)
{
	if(g_AntibobContext.m_pGameServer)
		g_AntibobContext.m_pGameServer->Server()->MarkAntibotDemo(ClientId, pText);
}
}
