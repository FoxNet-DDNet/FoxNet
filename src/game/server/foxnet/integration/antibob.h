// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_INTEGRATION_ANTIBOB_H
#define GAME_SERVER_FOXNET_INTEGRATION_ANTIBOB_H

#include "motion_abi.h"

#include <base/dynamic.h>

#include <cstdint>

class IConsole;
class CGameContext;

struct CAntibobTileData
{
	unsigned char m_Game;
	unsigned char m_GameFlags;
	unsigned char m_Front;
	unsigned char m_FrontFlags;
	unsigned char m_Switch;
	unsigned char m_SwitchFlags;
	unsigned char m_SwitchNumber;
	unsigned char m_SwitchDelay;
	unsigned char m_SwitchActive;
	unsigned char m_Tele;
	unsigned char m_TeleNumber;
};

enum
{
	ANTIBOB_PLAYERFLAG_PRACTICE = 1 << 0,
	ANTIBOB_PLAYERFLAG_FROZEN = 1 << 1,
	// Server side debug dummy (add_dummies). Inputs are generated locally and there
	// is no real client behind it, so it is exempt from every check and punishment.
	ANTIBOB_PLAYERFLAG_DUMMY = 1 << 2,
};

class CAntibobContext
{
public:
	IConsole *m_pConsole = nullptr;
	CGameContext *m_pGameServer = nullptr;
};

extern CAntibobContext g_AntibobContext;

using FAntibobBanHook = void (*)(int ClientId, int64_t Expires, const char *pReason, const char *pTarget, bool Range, int ActorClientId, bool VerbatimReason);
using FAntibobUnbanHook = void (*)(const char *pTarget, bool Range);
using FAntibobClearBansHook = void (*)();
void AntibobNotifyBan(int ClientId, int64_t Expires, const char *pReason, const char *pTarget, bool Range, int ActorClientId, bool VerbatimReason);
void AntibobNotifyUnban(const char *pTarget, bool Range);
void AntibobNotifyClearBans();

#ifndef ANTIBOBAPI
#define ANTIBOBAPI DYNAMIC_EXPORT
#endif

extern "C" {
ANTIBOBAPI bool AntibobMotionStateV1(int ClientId, CAntibobMotionStateV1 *pState, int Size);
ANTIBOBAPI bool AntibobMotionForecastV1(int ClientId, const CAntibobMotionInputV1 *pInput, CAntibobMotionForecastV1 *pForecast, int Size);
ANTIBOBAPI int AntibobVersion();
ANTIBOBAPI void AntibobRcon(const char *pLine);
ANTIBOBAPI bool AntibobBanIp(const char *pIp, int Seconds, const char *pReason);
ANTIBOBAPI bool AntibobMapSize(int ClientId, int *pWidth, int *pHeight);
ANTIBOBAPI bool AntibobTile(int ClientId, int TileX, int TileY, CAntibobTileData *pData);
ANTIBOBAPI unsigned int AntibobPlayerFlags(int ClientId);
// Not covered by AntibobVersion on purpose. The version check is an equality test, so
// bumping it would make an older module lose tiles and player flags entirely rather than
// just this. These resolve to null on an older server and the port is simply omitted.
ANTIBOBAPI int AntibobServerPort();
ANTIBOBAPI void AntibobServerInstance(char *pBuf, int BufSize);
ANTIBOBAPI bool AntibobPublishFingerprint(const char *pCommand);
ANTIBOBAPI void AntibobRegisterBanHooks(FAntibobBanHook pBanHook, FAntibobUnbanHook pUnbanHook, FAntibobClearBansHook pClearHook);
// The replay only covers what was recorded since this was first called.
ANTIBOBAPI void AntibobKeepReplays();
// Posts the payload to the webhook with a demo of the last seconds of this client, 0 for as
// much as fits. False means nothing was sent: no replay, or one was sent for this client a
// moment ago and IgnoreCooldown is not set.
ANTIBOBAPI bool AntibobSendDemo(int ClientId, int Seconds, const char *pWebhookUrl, const char *pPayload, bool IgnoreCooldown);
// Shows a chat message at this moment in the demos above. No client and no other demo gets it.
ANTIBOBAPI void AntibobMarkDemo(int ClientId, const char *pText);
}

#endif
