// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "entities/pickupdrop.h"

#include <base/log.h>
#include <base/net.h>
#include <base/str.h>
#include <base/system.h>
#include <base/time.h>
#include <base/types.h>
#include <base/vmath.h>

#include <engine/console.h>
#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/gamecore.h>
#include <game/server/entities/character.h>
#include <game/server/foxnet/components/votemenu.h>
#include <game/server/foxnet/components/zones/gambling/roulette.h>
#include <game/server/foxnet/entities/text/text.h>
#include <game/server/foxnet/entities/worm.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>
#include <game/server/score.h>

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <limits>

static bool ParseRecordTimeCentiseconds(const char *pTime, int64_t &TimeCentiseconds)
{
	// Record times are stored with two decimal places. Parse those digits directly
	// so large times do not lose centiseconds through a float conversion.
	if(!*pTime)
		return false;
	int64_t Seconds = 0;
	bool HasSeconds = false;
	while(*pTime >= '0' && *pTime <= '9')
	{
		HasSeconds = true;
		const int Digit = *pTime++ - '0';
		if(Seconds > (std::numeric_limits<int64_t>::max() / 100 - Digit) / 10)
			return false;
		Seconds = Seconds * 10 + Digit;
	}
	if(!HasSeconds)
		return false;
	int Centiseconds = 0;
	if(*pTime == '.')
	{
		++pTime;
		if(*pTime < '0' || *pTime > '9')
			return false;
		Centiseconds = (*pTime++ - '0') * 10;
		if(*pTime >= '0' && *pTime <= '9')
			Centiseconds += *pTime++ - '0';
	}
	if(*pTime)
		return false;
	if(Seconds > (std::numeric_limits<int64_t>::max() - Centiseconds) / 100)
		return false;
	TimeCentiseconds = Seconds * 100 + Centiseconds;
	return true;
}

void CGameContext::ConToggleItem(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];

	if(!pPlayer)
		return;

	const char *pItem = pResult->GetString(0);
	const int Value = pResult->NumArguments() > 1 ? pResult->GetInteger(1) : -1;

	pPlayer->UseItem(pItem, Value);
}

void CGameContext::ConRainbowBody(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_RainbowBody;
	pPlayer->SetRainbowBody(Set);
	log_info("cosmetics", "Set rainbow body to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConRainbowFeet(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_RainbowFeet;
	pPlayer->SetRainbowFeet(Set);
	log_info("cosmetics", "Set rainbow feet to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConRainbowSpeed(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	if(pResult->NumArguments() < 2)
	{
		log_info("cosmetics", "Speed: %d", pPlayer->Cosmetics()->m_RainbowSpeed);
	}
	else
	{
		int Speed = std::clamp(pResult->GetInteger(1), 1, 200);
		log_info("cosmetics", "Rainbow speed for '%s' changed to %d", pSelf->Server()->ClientName(Victim), Speed);
		pPlayer->Cosmetics()->m_RainbowSpeed = Speed;
	}
}

void CGameContext::ConSparkle(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_Sparkle;
	pPlayer->SetSparkle(Set);
	log_info("cosmetics", "Set sparkle to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConDotTrail(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];
	if(!pPlayer)
		return;

	int Trail = pPlayer->Cosmetics()->m_Trail == TRAILTYPE_DOT ? TRAILTYPE_NONE : TRAILTYPE_DOT;

	pPlayer->SetTrail(Trail);
	log_info("cosmetics", "Set trail to %d for player %s", Trail, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConStarTrail(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Trail = pPlayer->Cosmetics()->m_Trail == TRAILTYPE_STAR ? TRAILTYPE_NONE : TRAILTYPE_STAR;

	pPlayer->SetTrail(Trail);
	log_info("cosmetics", "Set star trail to %d for player %s", Trail, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConInverseAim(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_InverseAim;
	pPlayer->SetInverseAim(Set);
	log_info("cosmetics", "Set inverse aim to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConLovely(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_Lovely;
	pPlayer->SetLovely(Set);
	log_info("cosmetics", "Set lovely to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConRotatingBall(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_RotatingBall;
	pPlayer->SetRotatingBall(Set);
	log_info("cosmetics", "Set rotating ball to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConEpicCircle(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_EpicCircle;
	pPlayer->SetEpicCircle(Set);
	log_info("cosmetics", "Set epic circle to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConBloody(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_Bloody;
	pPlayer->SetBloody(Set);
	log_info("cosmetics", "Set bloody to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConHeartHat(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_HeartHat;
	pPlayer->SetHeartHat(Set);
	log_info("cosmetics", "Set heart hat to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConDeathEffect(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Type = pResult->NumArguments() < 1 ? 0 : pResult->GetInteger(0);
	pPlayer->SetDeathEffect(static_cast<EDeathEffect>(Type));
	log_info("cosmetics", "Set death effect to %d for player %s", Type, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConDamageIndType(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Type = pResult->NumArguments() < 1 ? 0 : pResult->GetInteger(0);
	pPlayer->SetDamageIndType(Type);
	log_info("cosmetics", "Set damage ind to %d for player %s", Type, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConGunType(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Type = pResult->NumArguments() < 1 ? 0 : pResult->GetInteger(0);
	pPlayer->SetGunType((EGunType)Type);
	log_info("cosmetics", "Set gun type to %d for player %s", Type, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConHatType(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Type = pResult->NumArguments() > 0 ? pResult->GetInteger(0) : 0;
	pPlayer->SetHatType((EHatType)Type);
	log_info("cosmetics", "Set hat type to %d for player %s", Type, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConPetType(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Type = pResult->NumArguments() > 0 ? pResult->GetInteger(0) : 0;
	pPlayer->SetPetType((EPetType)Type);
	log_info("cosmetics", "Set pet type to %d for player %s", Type, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConNameEffect(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Type = pResult->NumArguments() > 0 ? pResult->GetInteger(0) : 0;
	pPlayer->Cosmetics()->m_NameEffect = (ENameEffect)Type;
	log_info("cosmetics", "Set name effect to %d for player %s", Type, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConStaffInd(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_StaffInd;
	pPlayer->SetStaffInd(Set);
	log_info("cosmetics", "Set staff indicator to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConLissajous(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_Lissajous;
	pPlayer->SetLissajous(Set);
	log_info("cosmetics", "Set lissajous to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConHalo(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_Halo;
	pPlayer->SetHalo(Set);
	log_info("cosmetics", "Set halo to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConTesseract(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_Tesseract;
	pPlayer->SetTesseract(Set);
	log_info("cosmetics", "Set tesseract to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConHookPower(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Power = -1;
	if(pResult->NumArguments() && pSelf->IsValidHookPower(pResult->GetInteger(0)))
		Power = pResult->GetInteger(0);
	if(Power == -1)
	{
		log_info("console", "~~~ Hook Powers ~~~");
		for(int i = 0; i < NUM_HOOKTYPES; i++)
		{
			log_info("hook-power", "%d = %s", i, pSelf->HookTypeName(i));
		}
	}
	else
	{
		if(pPlayer->Cosmetics()->m_HookPower == Power)
			Power = HOOKTYPE_NORMAL;
		pPlayer->HookPower(Power);
		log_info("hook-power", "%s", pSelf->HookTypeName(Power));
	}
}

void CGameContext::ConInvisible(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->m_Invisible;
	pPlayer->SetInvisible(Set);
	log_info("cosmetics", "Set invisible to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConStrongBloody(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_StrongBloody;
	pPlayer->SetStrongBloody(Set);
	log_info("cosmetics", "Set strong bloody to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConSnake(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;
	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr)
		return;

	bool Set = !pChr->m_Snake.Active();
	pChr->SetSnake(!pChr->m_Snake.Active());
	log_info("cosmetics", "Set snake to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConHidePowerUps(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;
	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Acc()->m_Configs.m_HidePowerUps;
	pPlayer->SetHidePowerUps(Set);
	log_info("cosmetics", "Set hide powerups to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConSetEmoticonGun(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	int Set = pResult->GetInteger(0);
	pPlayer->SetEmoticonGun(Set);
	log_info("cosmetics", "Set emote gun to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConPhaseGun(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Set = !pPlayer->Cosmetics()->m_PhaseGun;
	pPlayer->SetPhaseGun(Set);
	log_info("cosmetics", "Set phase gun to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConSetConfettiGun(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;
	bool Set = !pPlayer->Cosmetics()->m_ConfettiGun;
	pPlayer->SetConfettiGun(Set);
	log_info("cosmetics", "Set confetti gun to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConSetUfo(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr || g_Config.m_SvAutoUfo)
		return;

	bool Set = !pChr->m_Ufo.Active();
	pChr->SetUfo(Set);
	log_info("cosmetics", "Set ufo to %d for player %s", Set, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConSetSpider(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);
	if(!pChr)
		return;

	pChr->SetSpider(!pChr->m_Spider.Active());
	log_info("cosmetics", "Set spider to %d for player %s", pChr->m_Spider.Active(), pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConSetPlayerName(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr)
		return;

	pChr->Server()->OverrideClientName(Victim, pResult->GetString(1));
	log_info("server", "changed player '%s's changed name to '%s'", pSelf->Server()->ClientName(Victim), pResult->GetString(1));
}

void CGameContext::ConSetPlayerClan(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	pSelf->Server()->SetClientClan(Victim, pResult->GetString(1));
	log_info("server", "changed player '%s's changed clan to '%s'", pSelf->Server()->ClientName(Victim), pResult->GetString(1));
}

void CGameContext::ConSetPlayerSkin(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	CTeeInfo TeeInfos = pPlayer->TeeInfos();
	str_copy(TeeInfos.m_aSkinName, pResult->GetString(1));
	pPlayer->SetTeeInfos(TeeInfos);
	log_info("server", "changed player '%s's changed skin to '%s'", pSelf->Server()->ClientName(Victim), pResult->GetString(1));
}

void CGameContext::ConSetPlayerCustomColor(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	CTeeInfo TeeInfos = pPlayer->TeeInfos();
	TeeInfos.m_UseCustomColor = pResult->GetInteger(1);
	pPlayer->SetTeeInfos(TeeInfos);
	log_info("server", "changed player '%s's changed custom color to '%d'", pSelf->Server()->ClientName(Victim), pResult->GetInteger(1));
}

void CGameContext::ConSetPlayerColorBody(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	CTeeInfo TeeInfos = pPlayer->TeeInfos();
	TeeInfos.m_ColorBody = pResult->GetInteger(1);
	pPlayer->SetTeeInfos(TeeInfos);
	log_info("server", "changed player '%s's changed body color to '%d'", pSelf->Server()->ClientName(Victim), pResult->GetInteger(1));
}

void CGameContext::ConSetPlayerColorFeet(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	CTeeInfo TeeInfos = pPlayer->TeeInfos();
	TeeInfos.m_ColorFeet = pResult->GetInteger(1);
	pPlayer->SetTeeInfos(TeeInfos);
	log_info("server", "changed player '%s's changed feet color to '%d'", pSelf->Server()->ClientName(Victim), pResult->GetInteger(1));
}

void CGameContext::ConSetPlayerAfk(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	bool Afk = !pPlayer->IsAfk();
	if(pResult->NumArguments() > 1)
		Afk = pResult->GetInteger(1);

	pPlayer->SetInitialAfk(Afk);
	log_info("server", "changed player '%s's afk status to '%d'", pSelf->Server()->ClientName(Victim), Afk);
}

void CGameContext::ConSetExtraPing(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;
	int Amount = pResult->GetInteger(1);

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	pPlayer->m_ExtraPing = Amount;
	log_info("server", "changed player '%s's extra ping to '%d'", pSelf->Server()->ClientName(Victim), Amount);
}

void CGameContext::ConSetAbility(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	const EAbility Ability = (EAbility)pResult->GetInteger(0);
	pPlayer->SetAbility(Ability);
	log_info("server", "Set ability to %d for player '%s'", (int)Ability, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConIgnoreGameLayer(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	pPlayer->SetIgnoreGameLayer(!pPlayer->m_IgnoreGamelayer);
	log_info("server", "Set ignore game layer to %d for player %s", pPlayer->m_IgnoreGamelayer, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConSetVanish(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	pPlayer->m_Vanish = !pPlayer->m_Vanish;

	char aBuf[128];

	if(!pPlayer->m_Vanish)
	{
		char PlayerInfo[24] = " (No Client Info)";

		int ClientVersion = pSelf->Server()->GetClientVersion(Victim);
		if(ClientVersion >= 0)
			str_format(PlayerInfo, sizeof(PlayerInfo), "(%s %d)", pSelf->Server()->GetCustomClient(Victim), ClientVersion);
		else
			str_format(PlayerInfo, sizeof(PlayerInfo), "(%s)", pSelf->Server()->GetCustomClient(Victim));

		str_format(aBuf, sizeof(aBuf), "'%s' entered and joined the %s %s", pSelf->Server()->ClientName(Victim), pSelf->m_pController->GetTeamName(pPlayer->GetTeam()), PlayerInfo);
	}
	else
		str_format(aBuf, sizeof(aBuf), "'%s' has left the game", pSelf->Server()->ClientName(Victim));

	pSelf->SendChat(-1, TEAM_ALL, aBuf, -1, CGameContext::FLAG_SIX);
}

void CGameContext::ConSetVanishQuiet(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	pPlayer->m_Vanish = !pPlayer->m_Vanish;
}

void CGameContext::ConIncludeInServerInfo(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];
	if(!pPlayer)
		return;

	int Include = pResult->NumArguments() > 1 ? pResult->GetInteger(1) : -1;

	if(Include == -1)
		pPlayer->m_IncludeServerInfo = !pPlayer->m_IncludeServerInfo;
	else
		pPlayer->m_IncludeServerInfo = Include;
	pSelf->Server()->ExpireServerInfo();
	log_info("server", "Set include in server info to %d for player '%s'", pPlayer->m_IncludeServerInfo, pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConRedirectClient(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;
	if(!CheckClientId(Victim))
		return;
	if(pSelf->Server()->ClientSlotEmpty(Victim))
		return;

	pSelf->Server()->RedirectClient(Victim, pResult->GetInteger(1));
}

void CGameContext::ConSetPassive(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr)
		return;

	pChr->SetPassive(!pChr->Core()->m_Passive);
}

void CGameContext::ConSetHittable(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr)
		return;

	pChr->SetHittable(!pChr->Core()->m_Hittable);
}

void CGameContext::ConSetHookable(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr)
		return;

	pChr->SetHookable(!pChr->Core()->m_Hookable);
}

void CGameContext::ConSetCollidable(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr)
		return;

	pChr->SetCollidable(!pChr->Core()->m_Collidable);
}

void CGameContext::ConSetTuneOverride(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() > 1 ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);

	if(!pChr)
		return;

	pChr->SetTuneOverride(pResult->GetInteger(0));
}

void CGameContext::ConTunePlayer(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() > 2 ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);
	if(!pChr)
		return;

	const int Index = CTuneOverrides::IndexOf(pResult->GetString(0));
	if(Index < 0)
		log_info("tuning", "No such tuning parameter: %s", pResult->GetString(0));
	else if(!pChr->SetTune(ETuneSource::Console, Index, pResult->GetFloat(1)))
		log_info("tuning", "%s can't be changed per player, use tune zones", CTuningParams::Name(Index));
	else
		log_info("tuning", "%s changed to %.2f for player %s", CTuningParams::Name(Index), pResult->GetFloat(1), pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConTunePlayerReset(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() > 0 ? pResult->GetVictim() : pResult->m_ClientId;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);
	if(!pChr)
		return;

	pChr->ResetTunes(ETuneSource::Console);
	log_info("tuning", "Reset tunings of player %s", pSelf->Server()->ClientName(Victim));
}

void CGameContext::ConTelekinesisImmunity(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() > 1 ? pResult->m_ClientId : pResult->GetVictim();

	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];

	if(!pPlayer)
		return;

	pPlayer->SetTelekinesisImmunity(!pPlayer->m_TelekinesisImmunity);
	log_info("server", "Set telekinesis immunity to %d for player %s", pPlayer->m_TelekinesisImmunity, pSelf->Server()->ClientName(Victim));
}

void CGameContext::SetCustomWeapon(int ClientId, int Weapon)
{
	CCharacter *pChr = GetPlayerChar(ClientId);

	if(!pChr)
		return;

	const bool GotWeapon = pChr->GetWeaponGot(Weapon);

	if(GotWeapon)
		pChr->GiveWeapon(Weapon, true);
	else
	{
		pChr->GiveWeapon(Weapon);
		pChr->SetActiveWeapon(Weapon);
	}
}
void CGameContext::ConTelekinesis(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int Victim = pResult->NumArguments() > 1 ? pResult->m_ClientId : pResult->GetVictim();

	pSelf->SetCustomWeapon(Victim, WEAPON_TELEKINESIS);
}

void CGameContext::ConHeartGun(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int Victim = pResult->NumArguments() > 1 ? pResult->m_ClientId : pResult->GetVictim();

	pSelf->SetCustomWeapon(Victim, WEAPON_HEARTGUN);
}

void CGameContext::ConLightsaber(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int Victim = pResult->NumArguments() > 1 ? pResult->m_ClientId : pResult->GetVictim();

	pSelf->SetCustomWeapon(Victim, WEAPON_LIGHTSABER);
}

void CGameContext::ConPortalGun(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int Victim = pResult->NumArguments() > 1 ? pResult->m_ClientId : pResult->GetVictim();

	pSelf->SetCustomWeapon(Victim, WEAPON_PORTALGUN);
}

void CGameContext::ConMeteorGun(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int Victim = pResult->NumArguments() > 1 ? pResult->m_ClientId : pResult->GetVictim();

	pSelf->SetCustomWeapon(Victim, WEAPON_METEOR);
}

void CGameContext::ConSetObfuscated(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int ClientId = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	pPlayer->SetObfuscated(!pPlayer->m_Obfuscated);
	log_info("server", "Set obfuscated to %d for '%s' (%d)", pPlayer->m_Obfuscated, pSelf->Server()->ClientName(ClientId), ClientId);
}

void CGameContext::ConSetSpiderHook(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int ClientId = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	pPlayer->m_SpiderHook = !pPlayer->m_SpiderHook;
	log_info("server", "Set spider hook to %d for '%s' (%d)", pPlayer->m_SpiderHook, pSelf->Server()->ClientName(ClientId), ClientId);
}

void CGameContext::ConSetSpazzing(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int ClientId = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	pPlayer->m_Spazzing = !pPlayer->m_Spazzing;
	log_info("server", "Set spazzing to %d for '%s' (%d)", pPlayer->m_Spazzing, pSelf->Server()->ClientName(ClientId), ClientId);
}

void CGameContext::ConToggleMapVoteLock(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	pSelf->m_MapVoteLock = !pSelf->m_MapVoteLock;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(pSelf->m_apPlayers[ClientId])
		{
			const int VoteMenuPage = pSelf->m_VoteMenu.GetPage(ClientId);
			if(VoteMenuPage == PAGE_VOTES || !g_Config.m_SvCustomVoteMenu)
				pSelf->ClearVotes(ClientId);
		}
	}
}

void CGameContext::ConInsertMapEntry(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pMap = pResult->GetString(0);
	const char *pServer = pResult->GetString(1);
	const char *pMapper = pResult->GetString(2);
	int Points = pResult->GetInteger(3);
	int Stars = pResult->GetInteger(4);
	const char *pSize = pResult->GetString(5);
	char aTimestamp[32];
	if(pResult->NumArguments() > 6)
		str_copy(aTimestamp, pResult->GetString(6), sizeof(aTimestamp));
	else
	{
		time_t Now = time(0);
		str_timestamp_ex(Now, aTimestamp, sizeof(aTimestamp), "%Y-%m-%d");
	}

	if(!pMap)
	{
		log_info("score", "ConInsertMapEntry: no map specified");
		return;
	}
	if(!pServer)
	{
		log_info("score", "ConInsertMapEntry: no server specified");
		return;
	}
	if(!pMapper)
	{
		log_info("score", "ConInsertMapEntry: no mapper(s) specified");
		return;
	}

	pSelf->Score()->InsertMapEntry(pMap, pServer, pMapper, Points, Stars, pSize, aTimestamp);
}

void CGameContext::ConUpdateMapEntrySize(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pMapName = pResult->GetString(0);
	const char *pSize = pResult->GetString(1);

	if(!pMapName)
	{
		log_info("score", "ConUpdateMapEntrySize: no map specified");
		return;
	}

	pSelf->Score()->UpdateMapEntrySize(pMapName, pSize);
}

void CGameContext::ConRemoveMapEntry(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pMapName = pResult->GetString(0);

	if(!pMapName)
	{
		log_info("score", "ConRemoveMapEntry: no map specified");
		return;
	}

	pSelf->Score()->RemoveMapEntry(pMapName);
}

void CGameContext::ConInsertRecord(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pName = pResult->GetString(0);
	float Time = pResult->GetFloat(1);
	const char *pMap = pResult->NumArguments() > 2 ? pResult->GetString(2) : pSelf->Map()->BaseName();
	pSelf->Score()->InsertPlayerRecord(pResult->m_ClientId, pName, pMap, Time);

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(pSelf->Server()->ClientIngame(ClientId) && !str_comp(pName, pSelf->Server()->ClientName(ClientId)))
		{
			pSelf->Score()->PlayerData(ClientId)->Reset();
			pSelf->Score()->LoadPlayerData(ClientId);
			return;
		}
	}
}

void CGameContext::ConRemoveRecord(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pName = pResult->GetString(0);
	const char *pMap = pResult->NumArguments() > 1 ? pResult->GetString(1) : pSelf->Map()->BaseName();
	pSelf->Score()->RemovePlayerRecords(pName, pMap);

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(pSelf->Server()->ClientIngame(ClientId) && !str_comp(pName, pSelf->Server()->ClientName(ClientId)))
		{
			pSelf->Score()->PlayerData(ClientId)->Reset();
			pSelf->Score()->LoadPlayerData(ClientId);
			return;
		}
	}
}
void CGameContext::ConRemoveRecordWithTime(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pName = pResult->GetString(0);
	int64_t TimeCentiseconds;
	if(!ParseRecordTimeCentiseconds(pResult->GetString(1), TimeCentiseconds))
	{
		pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "score", "Invalid time: use seconds with at most two decimal places");
		return;
	}
	const char *pMap = pResult->NumArguments() > 2 ? pResult->GetString(2) : pSelf->Map()->BaseName();
	pSelf->Score()->RemovePlayerRecordWithTime(pName, pMap, TimeCentiseconds);

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(pSelf->Server()->ClientIngame(ClientId) && !str_comp(pName, pSelf->Server()->ClientName(ClientId)))
		{
			pSelf->Score()->PlayerData(ClientId)->Reset();
			pSelf->Score()->LoadPlayerData(ClientId);
			return;
		}
	}
}

void CGameContext::ConRemoveAllRecords(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pName = pResult->GetString(0);
	pSelf->Score()->RemoveAllPlayerRecords(pName);

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(pSelf->Server()->ClientIngame(ClientId) && !str_comp(pName, pSelf->Server()->ClientName(ClientId)))
		{
			pSelf->Score()->PlayerData(ClientId)->Reset();
			pSelf->Score()->LoadPlayerData(ClientId);
			return;
		}
	}
}

void CGameContext::ConRestoreRecord(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pName = pResult->GetString(0);
	const char *pMap = pResult->NumArguments() > 1 ? pResult->GetString(1) : pSelf->Map()->BaseName();
	pSelf->Score()->RestorePlayerRecords(pName, pMap);
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(pSelf->Server()->ClientIngame(ClientId) && !str_comp(pName, pSelf->Server()->ClientName(ClientId)))
		{
			pSelf->Score()->PlayerData(ClientId)->Reset();
			pSelf->Score()->LoadPlayerData(ClientId);
			return;
		}
	}
}

void CGameContext::ConRestoreRecordWithTime(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pName = pResult->GetString(0);
	int64_t TimeCentiseconds;
	if(!ParseRecordTimeCentiseconds(pResult->GetString(1), TimeCentiseconds))
	{
		pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "score", "Invalid time: use seconds with at most two decimal places");
		return;
	}
	const char *pMap = pResult->NumArguments() > 2 ? pResult->GetString(2) : pSelf->Map()->BaseName();
	pSelf->Score()->RestorePlayerRecordWithTime(pName, pMap, TimeCentiseconds);
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(pSelf->Server()->ClientIngame(ClientId) && !str_comp(pName, pSelf->Server()->ClientName(ClientId)))
		{
			pSelf->Score()->PlayerData(ClientId)->Reset();
			pSelf->Score()->LoadPlayerData(ClientId);
			return;
		}
	}
}

void CGameContext::ConRestoreAllRecords(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pName = pResult->GetString(0);
	pSelf->Score()->RestoreAllPlayerRecords(pName);
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(pSelf->Server()->ClientIngame(ClientId) && !str_comp(pName, pSelf->Server()->ClientName(ClientId)))
		{
			pSelf->Score()->PlayerData(ClientId)->Reset();
			pSelf->Score()->LoadPlayerData(ClientId);
			return;
		}
	}
}

void CGameContext::ConListDeletedRecords(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int Page = pResult->NumArguments() > 1 ? pResult->GetInteger(1) : 1;
	pSelf->Score()->ListDeletedRecords(pResult->GetString(0), Page);
}

void CGameContext::ConDropWeapon(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	CCharacter *pChr = pSelf->GetPlayerChar(pResult->m_ClientId);
	if(!pChr)
		return;

	vec2 Dir = normalize(vec2(pChr->Input()->m_TargetX, pChr->Input()->m_TargetY));
	int Type = pChr->Core()->m_ActiveWeapon;

	pChr->DropWeapon(Type, pChr->Core()->m_Vel * 0.7f + Dir * vec2(5.0f, 6.0f));
}

void CGameContext::ConGetWeapons(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	CCharacter *pChr = pSelf->GetPlayerChar(pResult->m_ClientId);
	if(!pPlayer || !pChr)
		return;

	if(pSelf->m_ZoneManager.InMinigame(pResult->m_ClientId))
	{
		pPlayer->SendChat("You can't use this in a minigame.");
		return;
	}

	if(pSelf->m_Quests.NoWeaponPickup(pResult->m_ClientId))
	{
		pPlayer->SendChat("Weapon pickups are disabled, use /weaponpickup to turn them back on first.");
		return;
	}

	if(pChr->GetWeaponGot(WEAPON_HAMMER) && pChr->GetWeaponGot(WEAPON_GUN))
	{
		pPlayer->SendChat("You already have your hammer and gun.");
		return;
	}

	const int64_t ReadyTick = pPlayer->m_LastGetWeapons + (int64_t)pSelf->Server()->TickSpeed() * g_Config.m_SvGetWeaponsCooldown;
	if(pPlayer->m_LastGetWeapons && ReadyTick > pSelf->Server()->Tick())
	{
		const int Secs = (ReadyTick - pSelf->Server()->Tick()) / pSelf->Server()->TickSpeed() + 1;
		pPlayer->SendChatFmt("You can use this again in %d second%s.", Secs, Secs == 1 ? "" : "s");
		return;
	}
	pPlayer->m_LastGetWeapons = pSelf->Server()->Tick();

	for(int Weapon : {WEAPON_HAMMER, WEAPON_GUN})
	{
		if(pChr->GetWeaponGot(Weapon))
			continue;

		// copy, Reset() erases from the owner's list
		std::vector<CPickupDrop *> vDrops = pPlayer->m_vPickupDrops;
		for(CPickupDrop *pDrop : vDrops)
			if(pDrop && pDrop->Type() == Weapon)
				pDrop->Reset(false);

		pChr->GiveWeapon(Weapon);
	}

	if(pChr->GetActiveWeapon() == WEAPON_NONE)
		pChr->SetActiveWeapon(WEAPON_GUN);

	pSelf->CreateSound(pChr->GetPos(), SOUND_PICKUP_HEALTH, pChr->TeamMask());
	pPlayer->SendChat("You got your hammer and gun back.");
}

void CGameContext::ConCleanDroppedPickups(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];
		if(pPlayer)
			pPlayer->m_vPickupDrops.clear();
	}
	// clean all existing pickupdrops
	pSelf->m_World.RemoveEntities(CGameWorld::ENTTYPE_PICKUPDROP);
}

void CGameContext::ConNewPickupDrop(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;
	CCharacter *pChr = pSelf->GetPlayerChar(pResult->m_ClientId);
	if(!pChr)
		return;
	const int Type = pResult->GetInteger(0);
	if(!CPickupDrop::ValidWeaponDrop(Type))
	{
		log_info("pickupdrop", "invalid weapon drop type");
		return;
	}

	const vec2 Pos = pChr->m_Pos;
	const vec2 Dir = vec2(0, 0);
	const int TeleCheck = pChr->m_TeleCheckpoint;
	const int Team = pChr->Team();

	const int Lifetime = 300; // Seconds

	new CPickupDrop(&pSelf->m_World, pPlayer->MultiMapIdx(), pResult->m_ClientId, Pos, Team, TeleCheck, Dir, Lifetime, Type); // NOLINT(clang-analyzer-unix.Malloc)
}

void CGameContext::ConBatchNewPickupDrop(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	if(pResult->NumArguments() < 2)
		return;

	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;
	CCharacter *pChr = pSelf->GetPlayerChar(pResult->m_ClientId);
	if(!pChr)
		return;

	const int Type = pResult->GetInteger(0);
	if(!CPickupDrop::ValidWeaponDrop(Type))
	{
		log_info("pickupdrop", "invalid weapon drop type");
		return;
	}

	const vec2 Pos = pChr->m_Pos;
	const int TeleCheck = pChr->m_TeleCheckpoint;
	const int Team = pChr->Team();
	const int Amount = pResult->GetInteger(1);
	if(Amount <= 0) // Division by 0
		return;

	const int Lifetime = 300; // Seconds
	const int CurTick = pSelf->Server()->Tick();
	for(int i = 0; i < Amount; i++)
	{
		const float a = float(CurTick % 100) / 100.0f;

		vec2 Dir = CircleDirection(i, Amount) * (7.0f + a);
		new CPickupDrop(&pSelf->m_World, pPlayer->MultiMapIdx(), pResult->m_ClientId, Pos, Team, TeleCheck, Dir, Lifetime, Type); // NOLINT(clang-analyzer-unix.Malloc)
	}
}

void CGameContext::ConCleanWorms(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	pSelf->m_World.RemoveEntities(CGameWorld::ENTTYPE_WORM);
}

void CGameContext::ConNewWorm(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	if(pResult->m_ClientId < 0 || pResult->m_ClientId >= MAX_CLIENTS)
		return;
	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;
	CCharacter *pChr = pSelf->GetPlayerChar(pResult->m_ClientId);
	if(!pChr)
		return;

	const vec2 Pos = pChr->m_Pos;

	CWormConfig Config;
	auto ReadInt = [&](int Index, int Min, int Max, const char *pName, int &Value) {
		if(pResult->NumArguments() <= Index)
			return true;
		const int Input = pResult->GetInteger(Index);
		if(Input < Min || Input > Max)
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), "new_worm: %s must be between %d and %d", pName, Min, Max);
			pPlayer->SendChat(aBuf);
			return false;
		}
		Value = Input;
		return true;
	};
	auto ReadFloat = [&](int Index, float Min, float Max, const char *pName, float &Value) {
		if(pResult->NumArguments() <= Index)
			return true;
		const float Input = pResult->GetFloat(Index);
		if(!std::isfinite(Input) || Input < Min || Input > Max)
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), "new_worm: %s must be between %.2f and %.2f", pName, Min, Max);
			pPlayer->SendChat(aBuf);
			return false;
		}
		Value = Input;
		return true;
	};

	// Keep the no-argument command's existing closest-in-front target mode.
	int TargetType = 0;
	if(!ReadInt(0, 0, 2, "target", TargetType) ||
		!ReadInt(1, 1, 32, "segments", Config.m_Segments) ||
		!ReadFloat(2, 4.0f, 128.0f, "length", Config.m_Length) ||
		!ReadFloat(3, 0.1f, 64.0f, "speed", Config.m_Speed) ||
		!ReadFloat(4, 0.0f, 4.0f, "ground acceleration", Config.m_GroundAcceleration) ||
		!ReadFloat(5, 1.0f, 50.0f, "ground turn radius tiles", Config.m_GroundTurnRadiusTiles) ||
		!ReadFloat(6, 0.0f, 4.0f, "air gravity", Config.m_AirGravity) ||
		!ReadFloat(7, 0.2f, 120.0f, "tee retarget seconds", Config.m_TeeRetargetSeconds) ||
		!ReadFloat(8, 0.2f, 120.0f, "random position timeout", Config.m_RandomPositionTimeoutSeconds) ||
		!ReadFloat(9, 2.0f, 100.0f, "search radius tiles", Config.m_RandomSearchRadiusTiles) ||
		!ReadFloat(10, 1.0f, 50.0f, "nearby solid range tiles", Config.m_NearbySolidRangeTiles))
		return;
	Config.m_TargetType = (EWormTargetType)TargetType;

	new CWorm(&pSelf->m_World, pPlayer->MultiMapIdx(), Pos, Config); // NOLINT(clang-analyzer-unix.Malloc)
}

static bool CheckCaptainTeam(const CGameTeams &Teams, int Team)
{
	if(!g_Config.m_SvTeamCaptain)
	{
		log_info("chatresp", "Team captains are disabled on this server.");
		return false;
	}
	if(!Teams.CaptainAvailable(Team))
	{
		log_info("chatresp", "Join a team first.");
		return false;
	}
	return true;
}

static int FindTeamMember(CGameContext *pSelf, const char *pName, int ClientId)
{
	const CGameTeams &Teams = pSelf->m_pController->Teams();
	const int Target = pSelf->FindClientIdByName(pName).value_or(-1);
	if(Target == -1)
		log_info("chatresp", "Player not found");
	else if(Target == ClientId)
		log_info("chatresp", "You can't use this on yourself");
	else if(Teams.m_Core.Team(Target) != Teams.m_Core.Team(ClientId))
		log_info("chatresp", "Player is on a different team");
	else
		return Target;
	return -1;
}

void CGameContext::ConTeamCaptain(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId) || !pSelf->m_apPlayers[ClientId])
		return;

	CGameTeams &Teams = pSelf->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(!CheckCaptainTeam(Teams, Team))
		return;

	char aBuf[256];
	if(!Teams.HasCaptain(Team))
	{
		if(pResult->NumArguments() > 0)
		{
			log_info("chatresp", "Your team has no captain yet. Use /teamcaptain without a name to become captain.");
			return;
		}
		if(!Teams.CanClaimCaptain(ClientId))
		{
			log_info("chatresp", "Only the first 3 players who joined the team can become captain.");
			return;
		}

		Teams.SetCaptain(Team, ClientId);
		Teams.SetTeamSettings(Team, pSelf->m_aAccounts[ClientId].m_Configs.m_TeamSettings);
		str_format(aBuf, sizeof(aBuf), "'%s' is now the team captain.", pSelf->Server()->ClientName(ClientId));
		pSelf->SendChatTeam(Team, aBuf);
		log_info("chatresp", "Use /teamsettings or the vote menu to change what members can do. See also /promote, /demote and /kick.");
		return;
	}

	if(!Teams.IsCaptain(ClientId))
	{
		const int Captain = Teams.Captain(Team);
		str_format(aBuf, sizeof(aBuf), "Your team captain is '%s'.", Captain >= 0 ? pSelf->Server()->ClientName(Captain) : "?");
		log_info("chatresp", "%s", aBuf);
		return;
	}
	if(pResult->NumArguments() == 0)
	{
		log_info("chatresp", "You are the team captain. Use /teamcaptain <name> to pass on the role.");
		return;
	}

	const int Target = FindTeamMember(pSelf, pResult->GetString(0), ClientId);
	if(Target == -1)
		return;

	Teams.SetCaptain(Team, Target);
	str_format(aBuf, sizeof(aBuf), "'%s' made '%s' the team captain.", pSelf->Server()->ClientName(ClientId), pSelf->Server()->ClientName(Target));
	pSelf->SendChatTeam(Team, aBuf);
}

static void SetTeamPromotion(CGameContext *pSelf, IConsole::IResult *pResult, bool Promote)
{
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId) || !pSelf->m_apPlayers[ClientId])
		return;

	CGameTeams &Teams = pSelf->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(!CheckCaptainTeam(Teams, Team))
		return;
	if(!Teams.IsCaptain(ClientId))
	{
		log_info("chatresp", "Only the team captain can do this.");
		return;
	}

	const int Target = FindTeamMember(pSelf, pResult->GetString(0), ClientId);
	if(Target == -1)
		return;
	if(Teams.IsPromoted(Target) == Promote)
	{
		log_info("chatresp", Promote ? "Player is already promoted" : "Player isn't promoted");
		return;
	}

	Teams.SetPromoted(Target, Promote);
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "'%s' %s '%s'.", pSelf->Server()->ClientName(ClientId), Promote ? "promoted" : "demoted", pSelf->Server()->ClientName(Target));
	pSelf->SendChatTeam(Team, aBuf);
}

void CGameContext::ConTeamPromote(IConsole::IResult *pResult, void *pUserData)
{
	SetTeamPromotion((CGameContext *)pUserData, pResult, true);
}

void CGameContext::ConTeamDemote(IConsole::IResult *pResult, void *pUserData)
{
	SetTeamPromotion((CGameContext *)pUserData, pResult, false);
}

void CGameContext::ConTeamKick(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId) || !pSelf->m_apPlayers[ClientId])
		return;

	CGameTeams &Teams = pSelf->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(!CheckCaptainTeam(Teams, Team))
		return;
	if(!Teams.IsPrivileged(ClientId))
	{
		log_info("chatresp", "Only the team captain and promoted members can do this.");
		return;
	}
	if(Teams.GetSaving(Team))
	{
		log_info("chatresp", "You can't kick while team save or load is in progress");
		return;
	}

	const int Target = FindTeamMember(pSelf, pResult->GetString(0), ClientId);
	if(Target == -1)
		return;
	if(Teams.IsPrivileged(Target) && !Teams.IsCaptain(ClientId))
	{
		log_info("chatresp", "You can't kick the team captain or promoted members");
		return;
	}

	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "'%s' kicked '%s' from the team.", pSelf->Server()->ClientName(ClientId), pSelf->Server()->ClientName(Target));
	pSelf->SendChatTeam(Team, aBuf);
	Teams.KickFromTeam(Target);
}

void CGameContext::ConTeamLeave(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId) || !pSelf->m_apPlayers[ClientId])
		return;

	CGameTeams &Teams = pSelf->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(Team == TEAM_FLOCK || Team == TEAM_SUPER || pSelf->ForcedSoloFor(ClientId))
	{
		log_info("chatresp", "You are not in a team you can leave");
		return;
	}
	if(Teams.GetSaving(Team))
	{
		log_info("chatresp", "You can't leave while team save or load is in progress");
		return;
	}
	if(pSelf->IsRunningKickOrSpecVote(ClientId))
	{
		log_info("chatresp", "You are running a vote, please try again after the vote is done!");
		return;
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "'%s' left the team.", pSelf->Server()->ClientName(ClientId));
	pSelf->SendChatTeam(Team, aBuf);

	Teams.RemoveFromTeam(ClientId);
	if(!pSelf->m_apPlayers[ClientId]->GetCharacter())
		pSelf->m_apPlayers[ClientId]->Respawn();
}

void CGameContext::ConTeamSettings(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId) || !pSelf->m_apPlayers[ClientId])
		return;

	CGameTeams &Teams = pSelf->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(!CheckCaptainTeam(Teams, Team))
		return;
	if(!Teams.HasCaptain(Team))
	{
		log_info("chatresp", "Your team has no captain. Use /teamcaptain to become captain.");
		return;
	}

	if(pResult->NumArguments() == 0)
	{
		for(int i = 0; i < NUM_TEAM_SETTINGS; i++)
			log_info("chatresp", "%s: %s (%s)", g_aTeamSettingInfos[i].m_pCommand, Teams.TeamSettings(Team).m_aAllowed[i] ? "on" : "off", g_aTeamSettingInfos[i].m_pDescription);
		return;
	}
	if(!Teams.IsCaptain(ClientId))
	{
		log_info("chatresp", "Only the team captain can do this.");
		return;
	}

	const char *pSetting = pResult->GetString(0);
	if(str_comp_nocase(pSetting, "saved") == 0)
	{
		Teams.LoadSavedTeamSettings(ClientId);
		return;
	}
	for(int i = 0; i < NUM_TEAM_SETTINGS; i++)
	{
		if(str_comp_nocase(pSetting, g_aTeamSettingInfos[i].m_pCommand) != 0)
			continue;
		const bool Allowed = pResult->NumArguments() > 1 ? pResult->GetInteger(1) != 0 : !Teams.TeamSettings(Team).m_aAllowed[i];
		Teams.ChangeTeamSetting(ClientId, (ETeamSetting)i, Allowed);
		return;
	}
	log_info("chatresp", "Unknown setting. Use /teamsettings to list them.");
}

void CGameContext::ConRepredict(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;

	if(!pResult->NumArguments())
	{
		pPlayer->SendChat("You need to specify your client prediction margin");
		pPlayer->SendChat("10 is the default.");
		return;
	}

	int PredMargin = pResult->GetInteger(0);

	pPlayer->Repredict(PredMargin);
}

void CGameContext::ConPowerups(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;

	pPlayer->SetHidePowerUps(!pPlayer->Acc()->m_Configs.m_HidePowerUps);
	if(pPlayer->Acc()->m_Configs.m_HidePowerUps)
		pPlayer->SendChat("Powerups are now hidden");
	else
		pPlayer->SendChat("Powerups are now shown");
}

void CGameContext::ConSpawnSolo(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;

	pPlayer->SetUseSpawnSolo(!pPlayer->Acc()->m_Configs.m_UseSpawnSolo);
	if(pPlayer->Acc()->m_Configs.m_UseSpawnSolo)
		pPlayer->SendChat("Spawn-solo is now enabled");
	else
		pPlayer->SendChat("Spawn-solo is now disabled");
}

void CGameContext::ConDistractingEffects(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;

	pPlayer->SetHideDistractingEffects(!pPlayer->Acc()->m_Configs.m_HideDistractingEffects);
	if(pPlayer->Acc()->m_Configs.m_HideDistractingEffects)
		pPlayer->SendChat("Distracting effects are now hidden");
	else
		pPlayer->SendChat("Distracting effects are now shown");
}

void CGameContext::ConCosmetics(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;

	pPlayer->Acc()->m_Configs.ToggleCosmetics();
	if(pPlayer->Acc()->m_Configs.m_Cosmetics.m_ShowRainbow)
		pPlayer->SendChat("All Cosmetics are now shown");
	else
		pPlayer->SendChat("All Cosmetics are now hidden");
}

void CGameContext::ConSetBet(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(!CheckClientId(ClientId))
		return;

	if(!g_Config.m_SvAccounts)
		return;

	CPlayer *pPlayer = pSelf->m_apPlayers[pResult->m_ClientId];
	if(!pPlayer)
		return;

	if(!pPlayer->Acc()->m_LoggedIn)
	{
		pPlayer->SendChat("You need to be logged in for this");
		return;
	}

	IMinigame *pMinigame = pSelf->m_ZoneManager.MinigameOf(pPlayer->GetCid());
	if(!pMinigame || !pMinigame->TakesWager())
	{
		pPlayer->SendChat("You need to be in an area where you can place a bet");
		return;
	}

	const char *pStr = pResult->GetString(0);
	const int64_t Money = pPlayer->Acc()->m_Money;
	std::optional<int64_t> Amount;

	if(!str_comp_nocase(pStr, "a") || !str_comp_nocase(pStr, "all"))
		Amount = Money;
	else if(!str_comp_nocase(pStr, "h") || !str_comp_nocase(pStr, "half"))
		Amount = Money * 0.5f;
	else if(!str_comp_nocase(pStr, "t") || !str_comp_nocase(pStr, "third"))
		Amount = Money * 0.333f;
	else if(!str_comp_nocase(pStr, "q") || !str_comp_nocase(pStr, "quarter"))
		Amount = Money * 0.25f;
	else
		Amount = ParseMoneyValue(pStr);

	if(!Amount.has_value())
	{
		pPlayer->SendChat("You need to write a valid amount.");
		return;
	}

	if(Amount.value() > Money)
	{
		pPlayer->SendChat("You don't have enough money to place that bet");
		return;
	}

	const int64_t MaxBet = g_Config.m_SvMaxBet;
	if(MaxBet > 0 && Amount.value() > MaxBet)
	{
		Amount = MaxBet;
		pPlayer->SendChatFmt("The maximum bet is %s", FormatMoney(MaxBet).c_str());
	}

	if(Amount.value() <= 0)
		return;
	if(pPlayer->m_Wager == Amount.value())
		return;

	if(pPlayer->m_Wager <= 0)
		pPlayer->SendChatFmt("You wagered %s", FormatMoney(Amount.value()).c_str());
	else
		pPlayer->SendChatFmt("You changed your wager to %s", FormatMoney(Amount.value()).c_str());

	pPlayer->m_Wager = Amount.value();
}

void CGameContext::ConNextRouletteTile(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int MapIdx = -1;
	if(pResult->NumArguments())
	{
		const int Victim = pResult->GetVictim();
		if(!CheckClientId(Victim) || !pSelf->m_apPlayers[Victim])
		{
			pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "roulette", "Invalid player id");
			return;
		}
		MapIdx = pSelf->m_apPlayers[Victim]->MultiMapIdx();
	}
	else
	{
		const int ClientId = pResult->m_ClientId;
		if(!CheckClientId(ClientId) || !pSelf->m_apPlayers[ClientId])
		{
			pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "roulette", "Specify a player id (e.g. next_roulette_tile <id>)");
			return;
		}
		MapIdx = pSelf->m_apPlayers[ClientId]->MultiMapIdx();
	}

	CRouletteZone *pRoulette = pSelf->m_ZoneManager.FindMinigame<CRouletteZone>(MapIdx);
	if(!pRoulette)
	{
		pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "roulette", "No roulette on that map");
		return;
	}

	const int Field = pRoulette->EndingField();
	if(Field < 0)
	{
		pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "roulette", "No spin is prepared yet, the next tile isn't decided");
		return;
	}

	const int Number = pRoulette->FieldNumber(Field);
	const int Color = pRoulette->FieldColor(Field);
	const char *pColor = Color == COLOR_RED ? "Red" : (Color == COLOR_GREEN ? "Green" : "Black");

	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "Next tile: %d (%s)", Number, pColor);
	pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "roulette", aBuf);
}

void CGameContext::ConLaserText(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;

	if(!CheckClientId(ClientId))
		return;

	CCharacter *pChr = pSelf->GetPlayerChar(ClientId);
	if(!pChr)
		return;

	const vec2 Pos = pChr->m_Pos + vec2(0, -100);

	const char *pText = pResult->NumArguments() ? pResult->GetString(0) : "noob";

	new CLaserText(&pSelf->m_World, pChr->MultiMapIdx(), ClientId, Pos, 250, pText); // NOLINT(clang-analyzer-unix.Malloc)
}

void CGameContext::ConProjectileText(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;

	if(!CheckClientId(ClientId))
		return;

	CCharacter *pChr = pSelf->GetPlayerChar(ClientId);
	if(!pChr)
		return;

	const vec2 Pos = pChr->m_Pos + vec2(0, -60);
	const char *pText = pResult->GetString(0);
	new CProjectileText(&pSelf->m_World, pChr->MultiMapIdx(), ClientId, Pos, 250, pText, WEAPON_HAMMER); // NOLINT(clang-analyzer-unix.Malloc)
}

void CGameContext::ConSendAsPlayer(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int ClientId = pResult->GetVictim();

	if(!CheckClientId(ClientId))
		return;

	CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	const char *pText = pResult->GetString(1);

	if(pText[0] == '/')
	{
		const char *pWhisper;
		if((pWhisper = str_startswith_nocase(pText + 1, "w ")))
		{
			pSelf->Whisper(pPlayer->GetCid(), const_cast<char *>(pWhisper));
		}
		else if((pWhisper = str_startswith_nocase(pText + 1, "whisper ")))
		{
			pSelf->Whisper(pPlayer->GetCid(), const_cast<char *>(pWhisper));
		}
		else if((pWhisper = str_startswith_nocase(pText + 1, "c ")))
		{
			pSelf->Converse(pPlayer->GetCid(), const_cast<char *>(pWhisper));
		}
		else if((pWhisper = str_startswith_nocase(pText + 1, "converse ")))
		{
			pSelf->Converse(pPlayer->GetCid(), const_cast<char *>(pWhisper));
		}
		else
		{
			if(g_Config.m_SvSpamprotection && !str_startswith(pText + 1, "timeout ") && pPlayer->m_aLastCommands[0] && pPlayer->m_aLastCommands[0] + pSelf->Server()->TickSpeed() > pSelf->Server()->Tick() && pPlayer->m_aLastCommands[1] && pPlayer->m_aLastCommands[1] + pSelf->Server()->TickSpeed() > pSelf->Server()->Tick() && pPlayer->m_aLastCommands[2] && pPlayer->m_aLastCommands[2] + pSelf->Server()->TickSpeed() > pSelf->Server()->Tick() && pPlayer->m_aLastCommands[3] && pPlayer->m_aLastCommands[3] + pSelf->Server()->TickSpeed() > pSelf->Server()->Tick())
				return;

			int64_t Now = pSelf->Server()->Tick();
			pPlayer->m_aLastCommands[pPlayer->m_LastCommandPos] = Now;
			pPlayer->m_LastCommandPos = (pPlayer->m_LastCommandPos + 1) % 4;

			for(CServerComponent *pComponent : pSelf->m_vpComponents)
			{
				if(!pComponent->CanUseCommand(pPlayer, pText + 1))
					return;
			}

			pSelf->Console()->SetFlagMask(CFGFLAG_CHAT);
			pSelf->Console()->ExecuteLine(pText + 1, ClientId, false);

			// m_apPlayers[ClientId] can be NULL, if the player used a
			// timeout code and replaced another client.
			// log_info("chat-command", "%d used %s", ClientId, pText);

			pSelf->Console()->SetFlagMask(CFGFLAG_SERVER);
		}
	}
	else
	{
		// pPlayer->UpdatePlaytime();
		char aCensoredMessage[256];
		pSelf->CensorMessage(aCensoredMessage, pText, sizeof(aCensoredMessage));
		pSelf->SendChat(ClientId, TEAM_ALL, aCensoredMessage, ClientId);
	}
}

void CGameContext::ConPlaySoundGlobal(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	int Sound = pResult->NumArguments() ? pResult->GetInteger(0) : -1;

	if(Sound < 0 || Sound >= NUM_SOUNDS)
	{
		log_info("foxnet", "0  = Gun Fire");
		log_info("foxnet", "1  = Shot Gun Fire");
		log_info("foxnet", "2  = Grenade Fire");
		log_info("foxnet", "3  = Hammer Fire");
		log_info("foxnet", "4  = Hammer Hit");
		log_info("foxnet", "5  = Ninja Fire");
		log_info("foxnet", "6  = Grenade Explosion");
		log_info("foxnet", "7  = Ninja Hit");
		log_info("foxnet", "8  = Laser Fire");
		log_info("foxnet", "9  = Laser Bounce");
		log_info("foxnet", "10 = Weapon Switch");
		log_info("foxnet", "11 = Player Pain Short");
		log_info("foxnet", "12 = Player Pain Long");
		log_info("foxnet", "13 = Body Land");
		log_info("foxnet", "14 = Player Airjump");
		log_info("foxnet", "15 = Player Jump");
		log_info("foxnet", "16 = Player Die");
		log_info("foxnet", "17 = Player Spawn");
		log_info("foxnet", "18 = Player Skid");
		log_info("foxnet", "19 = Tee Cry");
		log_info("foxnet", "20 = Hook Loop");
		log_info("foxnet", "21 = Hook Attach Ground");
		log_info("foxnet", "22 = Hook Attach Player");
		log_info("foxnet", "23 = Hook Sound No-Attach");
		log_info("foxnet", "24 = Pickup Health");
		log_info("foxnet", "25 = Pickup Armor");
		log_info("foxnet", "26 = Pickup Grenade");
		log_info("foxnet", "27 = Pickup Shotgun");
		log_info("foxnet", "28 = Pickup Ninja");
		log_info("foxnet", "29 = Weapon Spawn");
		log_info("foxnet", "30 = Weapon No-Ammo");
		log_info("foxnet", "31 = Hit");
		log_info("foxnet", "32 = Chat Server");
		log_info("foxnet", "33 = Chat Client");
		log_info("foxnet", "34 = Chat Highlight");
		log_info("foxnet", "35 = CTF Drop");
		log_info("foxnet", "36 = CTF Return");
		log_info("foxnet", "37 = CTF grab PL");
		log_info("foxnet", "37 = CTF grab PL");
		log_info("foxnet", "38 = CTF Grab EN");
		log_info("foxnet", "39 = CTF Flag Capture");
		log_info("foxnet", "40 = Menu");
		return;
	}

	pSelf->CreateSoundGlobal(Sound);
}

void CGameContext::ConLoadMultiMap(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	if(pResult->NumArguments() != 2)
	{
		log_info("foxnet", "Usage: load_map <type> <map-name>");
		log_info("foxnet", "Types:");
		log_info("foxnet", "0 = Any");
		log_info("foxnet", "1 = Casino");
		return;
	}
	const char *pMapName = pResult->GetString(1);
	EMapType Type = (EMapType)pResult->GetInteger(0);
	if(!pMapName[0])
		return;

	pSelf->LoadMapByName(pMapName, Type);
}

void CGameContext::ConUnloadMultiMap(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	char aMapName[IO_MAX_PATH_LENGTH];
	if(pResult->NumArguments())
	{
		str_copy(aMapName, pResult->GetString(0), sizeof(aMapName));
	}
	else
	{
		int UserId = pResult->m_ClientId;
		if(CheckClientId(UserId) && !pSelf->Server()->ClientSlotEmpty(UserId))
		{
			int MultiMapIndex = pSelf->GetMultiMapIdx(UserId);
			if(MultiMapIndex > DefaultMapIndex && pSelf->MultiMapLoaded(MultiMapIndex))
				str_copy(aMapName, pSelf->m_vMultiMaps[MultiMapIndex]->m_pMap->BaseName(), sizeof(aMapName));
		}
	}

	pSelf->UnloadMapByName(aMapName);
}

void CGameContext::ConReloadMultiMap(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	char aMapName[IO_MAX_PATH_LENGTH] = "";
	if(pResult->NumArguments())
	{
		str_copy(aMapName, pResult->GetString(0), sizeof(aMapName));
	}
	else
	{
		int UserId = pResult->m_ClientId;
		if(CheckClientId(UserId) && !pSelf->Server()->ClientSlotEmpty(UserId))
		{
			int MultiMapIndex = pSelf->GetMultiMapIdx(UserId);
			if(MultiMapIndex > DefaultMapIndex && pSelf->MultiMapLoaded(MultiMapIndex))
			{
				str_copy(aMapName, pSelf->m_vMultiMaps[MultiMapIndex]->m_pMap->BaseName(), sizeof(aMapName));
			}
		}
	}

	pSelf->ReloadMapByName(aMapName);
}

void CGameContext::ConListMultiMaps(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Idx = 0;
	for(const auto &MultiMap : pSelf->m_vMultiMaps)
	{
		if(pSelf->MultiMapLoaded(Idx))
			log_info("multimap", "%d: %s (Type: %d)", Idx, MultiMap->m_pMap->BaseName(), (int)MultiMap->m_MapType);
		Idx++;
	}
}

void CGameContext::ConAddRandomMapSize(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	char aSize[64];
	const char *pRest = pResult->GetString(0);
	while((pRest = str_next_token(pRest, " ", aSize, sizeof(aSize))))
	{
		if(!aSize[0])
			continue;
		bool Valid = str_length(aSize) < RANDOM_MAP_SIZE_LENGTH;
		for(const char *p = aSize; *p && Valid; p++)
			Valid = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z');
		if(!Valid)
		{
			log_info("random_map", "Invalid size '%s', use 1-%d letters", aSize, RANDOM_MAP_SIZE_LENGTH - 1);
			continue;
		}
		auto It = std::find_if(pSelf->m_vRandomMapSizes.begin(), pSelf->m_vRandomMapSizes.end(), [&](const std::string &Size) { return str_comp_nocase(Size.c_str(), aSize) == 0; });
		if(It != pSelf->m_vRandomMapSizes.end())
			continue;
		if((int)pSelf->m_vRandomMapSizes.size() >= MAX_RANDOM_MAP_SIZES)
		{
			log_info("random_map", "Can't add '%s', at most %d sizes", aSize, MAX_RANDOM_MAP_SIZES);
			return;
		}
		pSelf->m_vRandomMapSizes.emplace_back(aSize);
	}
}

void CGameContext::ConRemoveRandomMapSize(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const char *pSize = pResult->GetString(0);
	std::erase_if(pSelf->m_vRandomMapSizes, [&](const std::string &Size) { return str_comp_nocase(Size.c_str(), pSize) == 0; });
}

void CGameContext::ConClearRandomMapSizes(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	pSelf->m_vRandomMapSizes.clear();
}

void CGameContext::ConListRandomMapSizes(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Idx = 0;
	for(const std::string &Size : pSelf->m_vRandomMapSizes)
		log_info("random_map", "%d: %s", Idx++, Size.c_str());
	if(pSelf->m_vRandomMapSizes.empty())
		log_info("random_map", "No sizes set");
}

void CGameContext::ConSendToMultiMap(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;
	const char *pMapName = pResult->GetString(1);
	if(!pMapName[0])
		return;

	int Idx = pSelf->GetMapIndexByMapName(pMapName);

	if(!pSelf->MultiMapLoaded(Idx))
	{
		log_error("multimap", "Map '%s' isn't loaded", pMapName);
		return;
	}

	if(!CheckClientId(Victim))
		return;
	if(pSelf->Server()->ClientSlotEmpty(Victim))
		return;
	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];
	if(!pPlayer)
		return;

	pPlayer->SendToMap(Idx);
}

void CGameContext::ConCasino(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int UserId = pResult->m_ClientId;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : UserId;
	if(UserId >= 0 || UserId < MAX_CLIENTS)
	{
		if(!pSelf->CanUseCmd(UserId, pResult->GetCommand()))
		{
			Victim = UserId;
		}
	}

	int Idx = pSelf->GetMapIndexByType(EMapType::Casino);

	if(!pSelf->MultiMapLoaded(Idx))
	{
		log_error("multimap", "Casino map isn't loaded");
		return;
	}

	if(!CheckClientId(Victim))
		return;
	if(pSelf->Server()->ClientSlotEmpty(Victim))
		return;
	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];
	if(!pPlayer)
		return;

	pPlayer->SendToMap(Idx);
}

void CGameContext::ConMainMap(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	int UserId = pResult->m_ClientId;
	int Victim = pResult->NumArguments() ? pResult->GetVictim() : UserId;
	if(UserId >= 0 || UserId < MAX_CLIENTS)
	{
		if(!pSelf->CanUseCmd(UserId, pResult->GetCommand()))
		{
			Victim = UserId;
		}
	}
	const int MainMapIdx = DefaultMapIndex; // might change in the future

	if(!CheckClientId(Victim))
		return;
	if(pSelf->Server()->ClientSlotEmpty(Victim))
		return;
	CPlayer *pPlayer = pSelf->m_apPlayers[Victim];
	if(!pPlayer)
		return;

	pPlayer->SendToMap(MainMapIdx);
}

void CGameContext::ConRandomPlayerSpread(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	const int Victim = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	if(!CheckClientId(Victim))
		return;

	CCharacter *pChr = pSelf->GetPlayerChar(Victim);
	if(!pChr)
		return;

	std::optional<vec2> RandomPos = pSelf->m_PowerUps.GetRandomAccessiblePos();

	constexpr int MaxTries = 8;
	int Tries = 0;
	while(Tries < MaxTries && !RandomPos.has_value())
	{
		RandomPos = pSelf->m_PowerUps.GetRandomAccessiblePos();
		Tries++;
	}

	if(!RandomPos.has_value())
		return;

	pChr->ForceSetPos(RandomPos.value());
}

void CGameContext::ConPracticeToggleUfo(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	auto *pChr = pSelf->GetPracticeCharacter(pResult);
	if(!pChr)
		return;

	pChr->SetUfo(!pChr->m_Ufo.Active());
}

void CGameContext::ConPracticeToggleSpider(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;
	auto *pChr = pSelf->GetPracticeCharacter(pResult);
	if(!pChr)
		return;

	pChr->SetSpider(!pChr->m_Spider.Active());
}

void CGameContext::RegisterFoxNetCommands()
{
	// MultiMaps
	Console()->Register("load_map", "?i[type] ?r[map-name]", CFGFLAG_SERVER, ConLoadMultiMap, this, "Load a map of type (leave empty for help text)");
	Console()->Register("unload_map", "?r[map-name]", CFGFLAG_SERVER, ConUnloadMultiMap, this, "Unload a map by name");
	Console()->Register("reload_map", "?r[map-name]", CFGFLAG_SERVER, ConReloadMultiMap, this, "Reload a map by name");
	Console()->Register("list_maps", "", CFGFLAG_SERVER, ConListMultiMaps, this, "List all loaded maps");

	Console()->Register("add_random_map_size", "r[sizes]", CFGFLAG_SERVER, ConAddRandomMapSize, this, "Append map sizes, smallest first, e.g. XS S M L XL XXL WTF");
	Console()->Register("remove_random_map_size", "s[size]", CFGFLAG_SERVER, ConRemoveRandomMapSize, this, "Remove a map size from the random map size order");
	Console()->Register("clear_random_map_sizes", "", CFGFLAG_SERVER, ConClearRandomMapSizes, this, "Clear the random map size order");
	Console()->Register("list_random_map_sizes", "", CFGFLAG_SERVER, ConListRandomMapSizes, this, "List the random map size order");

	Console()->Register("send_to_main_map", "?v[id]", CFGFLAG_SERVER, ConMainMap, this, "Send player to the main map");
	Console()->Register("send_to_map", "v[id] r[map-name]", CFGFLAG_SERVER, ConSendToMultiMap, this, "Send player to a different loaded map");

	Console()->Register("playsound", "?i[sound_id]", CFGFLAG_SERVER, ConPlaySoundGlobal, this, "Play a sound globally for everyone");

	Console()->Register("send_as", "v[id] r[message]", CFGFLAG_SERVER, ConSendAsPlayer, this, "Send a chat message as player (id)");

	Console()->Register("lasertext", "r[string]", CFGFLAG_SERVER, ConLaserText, this, "laser text");
	Console()->Register("projectiletext", "r[string]", CFGFLAG_SERVER, ConProjectileText, this, "projectile text");

	Console()->Register("snake", "?v[id]", CFGFLAG_SERVER, ConSnake, this, "Makes a player (id) a Snake");
	Console()->Register("ufo", "?v[id]", CFGFLAG_SERVER, ConSetUfo, this, "Puts player (id) into an UFO");
	Console()->Register("spider", "?v[id]", CFGFLAG_SERVER, ConSetSpider, this, "Puts player (id) into a wall climbing spider");

	Console()->Register("set_name", "v[id] r[name]", CFGFLAG_SERVER, ConSetPlayerName, this, "Set a players (id) Name");
	Console()->Register("set_clan", "v[id] r[clan]", CFGFLAG_SERVER, ConSetPlayerClan, this, "Set a players (id) Clan");
	Console()->Register("set_skin", "v[id] r[skin]", CFGFLAG_SERVER, ConSetPlayerSkin, this, "Set a players (id) Skin");
	Console()->Register("set_custom_color", "v[id] i[int]", CFGFLAG_SERVER, ConSetPlayerCustomColor, this, "Whether a player (id) uses custom color (1 = true | 0 = false)");
	Console()->Register("set_color_body", "v[id] i[color]", CFGFLAG_SERVER, ConSetPlayerColorBody, this, "Set a players (id) Body Color");
	Console()->Register("set_color_feet", "v[id] i[color]", CFGFLAG_SERVER, ConSetPlayerColorFeet, this, "Set a players (id) Feet Color");
	Console()->Register("set_afk", "v[id] ?i[afk]", CFGFLAG_SERVER, ConSetPlayerAfk, this, "Set a players (id) afk status");
	Console()->Register("set_extra_ping", "v[id] i[amount]", CFGFLAG_SERVER, ConSetExtraPing, this, "Set a players (id) extra ping");

	Console()->Register("set_ability", "i[ability] ?v[id]", CFGFLAG_SERVER, ConSetAbility, this, "Set a players (id) Ability");

	Console()->Register("ignore_gamelayer", "?v[id]", CFGFLAG_SERVER, ConIgnoreGameLayer, this, "Turns off the kill-border for (id)");
	Console()->Register("invisible", "?v[id]", CFGFLAG_SERVER, ConInvisible, this, "Makes a players (id) Invisible");
	Console()->Register("vanish", "?v[id]", CFGFLAG_SERVER, ConSetVanish, this, "Completely hide player (id) from everyone on the server");
	Console()->Register("vanish_quiet", "?v[id]", CFGFLAG_SERVER, ConSetVanishQuiet, this, "Completely hide player (id) from everyone on the server without the chat join/leave message");
	Console()->Register("include_serverinfo", "?v[id] ?i[include]", CFGFLAG_SERVER, ConIncludeInServerInfo, this, "whether a player should be in the serverinfo (true by default for everyone)");
	Console()->Register("redirect", "v[id] i[port]", CFGFLAG_SERVER, ConRedirectClient, this, "Redirect player (id) to a different Server (port)");

	Console()->Register("passive", "?v[id]", CFGFLAG_SERVER, ConSetPassive, this, "Put player (id) into passive");
	Console()->Register("hittable", "?v[id]", CFGFLAG_SERVER, ConSetHittable, this, "whether player (id) can be hit by other players");
	Console()->Register("hookable", "?v[id]", CFGFLAG_SERVER, ConSetHookable, this, "whether player (id) can be hooked by other players");
	Console()->Register("collidable", "?v[id]", CFGFLAG_SERVER, ConSetCollidable, this, "whether player (id) can collide with others");

	Console()->Register("set_tune_override", "i[zone] ?v[id]", CFGFLAG_SERVER, ConSetTuneOverride, this, "Sets the tune override for the player (id)");
	Console()->Register("tune_player", "s[tuning] f[value] ?v[id]", CFGFLAG_SERVER, ConTunePlayer, this, "Changes a single tuning for the player (id) until they die");
	Console()->Register("tune_player_reset", "?v[id]", CFGFLAG_SERVER, ConTunePlayerReset, this, "Resets all tunings changed with tune_player for the player (id)");

	Console()->Register("telekinesis_immunity", "?v[id]", CFGFLAG_SERVER, ConTelekinesisImmunity, this, "Makes player (id) immunte to telekinesis");

	Console()->Register("telekinesis", "?v[id]", CFGFLAG_SERVER, ConTelekinesis, this, "Gives/Takes telekinses to/from player (id)");
	Console()->Register("heartgun", "?v[id]", CFGFLAG_SERVER, ConHeartGun, this, "Gives/Takes a heartgun to/from player (id)");
	Console()->Register("lightsaber", "?v[id]", CFGFLAG_SERVER, ConLightsaber, this, "Gives/Takes a lightsaber to/from player (id)");
	Console()->Register("portalgun", "?v[id]", CFGFLAG_SERVER, ConPortalGun, this, "Gives/Takes the portal gun to/from player (id)");
	Console()->Register("meteorgun", "?v[id]", CFGFLAG_SERVER, ConMeteorGun, this, "Gives/Takes the meteor gun to/from player (id)");

	Console()->Register("obfuscate", "?v[id]", CFGFLAG_SERVER, ConSetObfuscated, this, "Makes players (id) name obfuscated");
	Console()->Register("spider_hook", "?v[id]", CFGFLAG_SERVER, ConSetSpiderHook, this, "whether player (id) has spider hook");
	Console()->Register("spazzing", "?v[id]", CFGFLAG_SERVER, ConSetSpazzing, this, "Makes players (id) spazzing");

	Console()->Register("map_vote_lock", "", CFGFLAG_SERVER, ConToggleMapVoteLock, this, "Toggle Map Vote Locking");

	// Cosmetics
	Console()->Register("c_lovely", "?v[id]", CFGFLAG_SERVER, ConLovely, this, "Makes a player (id) Lovely");
	Console()->Register("c_epic_circle", "?v[id]", CFGFLAG_SERVER, ConEpicCircle, this, "Gives a player (id) an Epic Circle");
	Console()->Register("c_rotating_ball", "?v[id]", CFGFLAG_SERVER, ConRotatingBall, this, "Gives a player (id) a Rotating Ball");
	Console()->Register("c_bloody", "?v[id]", CFGFLAG_SERVER, ConBloody, this, "Gives a player (id) the Bloody Effect");
	Console()->Register("c_strongbloody", "?v[id]", CFGFLAG_SERVER, ConStrongBloody, this, "Gives a player (id) the Strong Bloody Effect");
	Console()->Register("c_sparkle", "?v[id]", CFGFLAG_SERVER, ConSparkle, this, "Gives a player (id) the Sparkle");
	Console()->Register("c_inverse_aim", "?v[id]", CFGFLAG_SERVER, ConInverseAim, this, "Makes a players (id) aim be inversed");
	Console()->Register("c_heart_hat", "?v[id]", CFGFLAG_SERVER, ConHeartHat, this, "Gives a player (id) a heart hat");
	Console()->Register("c_hookpower", "?i[power] ?v[id]", CFGFLAG_SERVER, ConHookPower, this, "Sets hook power for player (id)");

	Console()->Register("c_staff_ind", "?v[id]", CFGFLAG_SERVER, ConStaffInd, this, "Gives a player (id) a Staff Indicator");
	Console()->Register("c_lissajous", "?v[id]", CFGFLAG_SERVER, ConLissajous, this, "Gives player (id) a lissajous figure");
	Console()->Register("c_halo", "?v[id]", CFGFLAG_SERVER, ConHalo, this, "Gives player (id) a halo");
	Console()->Register("c_tesseract", "?v[id]", CFGFLAG_SERVER, ConTesseract, this, "Gives player (id) a tesseract");

	Console()->Register("c_star_trail", "?v[id]", CFGFLAG_SERVER, ConStarTrail, this, "Gives a player (id) a Star Trail");
	Console()->Register("c_dot_trail", "?v[id]", CFGFLAG_SERVER, ConDotTrail, this, "Gives a player (id) a Dot Trail");

	Console()->Register("c_rainbow_body", "?v[id]", CFGFLAG_SERVER, ConRainbowBody, this, "Makes a players (id) Body Rainbow");
	Console()->Register("c_rainbow_feet", "?v[id]", CFGFLAG_SERVER, ConRainbowFeet, this, "Makes a players (id) Feet Rainbow");
	Console()->Register("c_rainbow_speed", "?v[id] ?i[speed]", CFGFLAG_SERVER, ConRainbowSpeed, this, "Makes a players (id) Rainbow");

	Console()->Register("c_phase_gun", "?v[id]", CFGFLAG_SERVER, ConPhaseGun, this, "Gives player (id) a gun that shoots trough walls");
	Console()->Register("c_emote_gun", "i[type] ?v[id]", CFGFLAG_SERVER, ConSetEmoticonGun, this, "Set a players (id) Emoticon Gun to i[type] (1-12)");
	Console()->Register("c_confetti_gun", "?v[id]", CFGFLAG_SERVER, ConSetConfettiGun, this, "Set a players (id) Gun to shoot confetti");

	Console()->Register("c_death_type", "i[type] ?v[id]", CFGFLAG_SERVER, ConDeathEffect, this, "Set players (id) Death Type");
	Console()->Register("c_damageind_type", "i[type] ?v[id]", CFGFLAG_SERVER, ConDamageIndType, this, "Set players (id) Damage Ind Type");
	Console()->Register("c_gun_type", "i[type] ?v[id]", CFGFLAG_SERVER, ConGunType, this, "Set players (id) Gun Type");
	Console()->Register("c_hat_type", "i[type] ?v[id]", CFGFLAG_SERVER, ConHatType, this, "Set players (id) Hat Type");
	Console()->Register("c_pet_type", "i[type] ?v[id]", CFGFLAG_SERVER, ConPetType, this, "Set players (id) Pet Type");

	Console()->Register("c_name_effect", "i[type] ?v[id]", CFGFLAG_SERVER, ConNameEffect, this, "Set players (id) Name Effect");
	
	// Player configs
	// Console()->Register("hide_cosmetics", "?v[id]", CFGFLAG_SERVER, ConHideCosmetics, this, "Hides Cosmetics for Player (id)");
	// Console()->Register("hide_powerups", "?v[id]", CFGFLAG_SERVER, ConHidePowerUps, this, "Hides Powerups for Player (id)");

	// Records
	Console()->Register("map_entry_insert", "s[mapname] s[server] s[mapper] i[points] i[stars] s[size] ?r[timestamp]", CFGFLAG_SERVER, ConInsertMapEntry, this, "Insert a new map entry into the ddnet_maps sql table");
	Console()->Register("update_map_entry_size", "s[mapname] s[size]", CFGFLAG_SERVER, ConUpdateMapEntrySize, this, "Update the size field of a map entry in the ddnet_maps sql table");
	Console()->Register("map_entry_remove", "s[mapname]", CFGFLAG_SERVER, ConRemoveMapEntry, this, "Remove a map entry from the ddnet_maps sql table");

	Console()->Register("record_insert", "s[name] f[time] ?r[mapname]", CFGFLAG_SERVER, ConInsertRecord, this, "Insert a new record for that name on the given map with given time");
	Console()->Register("record_remove", "s[name] ?r[mapname]", CFGFLAG_SERVER, ConRemoveRecord, this, "Archive all records a name has on the given map");
	Console()->Register("record_remove_time", "s[name] s[time] ?r[mapname]", CFGFLAG_SERVER, ConRemoveRecordWithTime, this, "Archive records a name has on given map with given time");
	Console()->Register("record_remove_all", "r[name]", CFGFLAG_SERVER, ConRemoveAllRecords, this, "Archive all records a name has");
	Console()->Register("record_restore", "s[name] ?r[mapname]", CFGFLAG_SERVER, ConRestoreRecord, this, "Restore archived records for a name on the given map");
	Console()->Register("record_restore_time", "s[name] s[time] ?r[mapname]", CFGFLAG_SERVER, ConRestoreRecordWithTime, this, "Restore archived records for a name with the given time");
	Console()->Register("record_restore_all", "r[name]", CFGFLAG_SERVER, ConRestoreAllRecords, this, "Restore all archived records for a name");
	Console()->Register("record_list_deleted", "s[name] ?i[page]", CFGFLAG_SERVER, ConListDeletedRecords, this, "List archived records for a name, 20 per page");

	// Casino/Multi-Map related
	Console()->Register("bet", "r[amount]", CFGFLAG_CHAT, ConSetBet, this, "set your wager in a gambling zone");
	Console()->Register("next_roulette_tile", "?v[id]", CFGFLAG_SERVER, ConNextRouletteTile, this, "Reveal the next roulette tile on the given player's map (defaults to your own)");
	Console()->Register("casino", "?v[id]", CFGFLAG_CHAT | CMDFLAG_CONDITIONAL, ConCasino, this, "Send players (id) to the casino map (if loaded)");
	Console()->Register("leave", "?v[id]", CFGFLAG_CHAT | CMDFLAG_CONDITIONAL, ConMainMap, this, "leave to the main map");
	Console()->Register("exit", "?v[id]", CFGFLAG_CHAT | CMDFLAG_CONDITIONAL, ConMainMap, this, "leave to the main map");

	// Shop
	Console()->Register("toggleitem", "s[item] ?i[value]", CFGFLAG_CHAT, ConToggleItem, this, "Toggle an Item, value is only needed for 2 items");
	
	Console()->Register("dropweapon", "", CFGFLAG_CHAT, ConDropWeapon, this, "Drops the weapon you're currently holding");
	Console()->Register("getweapons", "", CFGFLAG_CHAT, ConGetWeapons, this, "Gives back your hammer and gun, retrieving them if dropped");

	// Team captain
	Console()->Register("teamcaptain", "?r[player name]", CFGFLAG_CHAT, ConTeamCaptain, this, "Become the captain of your team, or pass on the role to player r");
	Console()->Register("promote", "r[player name]", CFGFLAG_CHAT, ConTeamPromote, this, "Give a team member the same abilities as the team captain, except changing settings");
	Console()->Register("demote", "r[player name]", CFGFLAG_CHAT, ConTeamDemote, this, "Take away the abilities of a promoted team member");
	Console()->Register("kick", "r[player name]", CFGFLAG_CHAT, ConTeamKick, this, "Move a team member to team 0 (team captain and promoted members only)");
	Console()->Register("leaveteam", "", CFGFLAG_CHAT, ConTeamLeave, this, "Leave your team without killing the other members, restarts you if you already started");
	Console()->Register("teamsettings", "?s[setting] ?i['0'|'1']", CFGFLAG_CHAT, ConTeamSettings, this, "Show or change the team settings, 'saved' loads the settings saved to your account");

	Console()->Register("repredict", "?i[predmargin]", CFGFLAG_CHAT, ConRepredict, this, "Recalculates the Server-Side prediction (based on Ping + pred margin)");

	Console()->Register("powerups", "", CFGFLAG_CHAT, ConPowerups, this, "Hide/show powerups");
	Console()->Register("cosmetics", "", CFGFLAG_CHAT, ConCosmetics, this, "Hide/show all cosmetics");
	Console()->Register("spawnsolo", "", CFGFLAG_CHAT, ConSpawnSolo, this, "Enable/disable getting solo on spawn");
	Console()->Register("hidedistracting", "", CFGFLAG_CHAT, ConDistractingEffects, this, "Hide/show distracting effects");

	// Misc
	Console()->Register("random_pos", "?v[id]", CFGFLAG_SERVER, ConRandomPlayerSpread, this, "Set player' (id) position to a random one");

	// entities
	Console()->Register("cleanup_pickupdrops", "", CFGFLAG_SERVER, ConCleanDroppedPickups, this, "Removes all dropped pickups");
	Console()->Register("new_pickupdrop", "i[type]", CFGFLAG_SERVER, ConNewPickupDrop, this, "Spawns a new pickup drop on your position");
	Console()->Register("batch_pickupdrops", "i[type] i[amount]", CFGFLAG_SERVER, ConBatchNewPickupDrop, this, "Spawns a new pickup drop on your position");

	Console()->Register("new_worm", "?i[target] ?i[segments] ?f[length] ?f[speed] ?f[ground-accel] ?f[turn-radius-tiles] ?f[air-gravity] ?f[tee-retarget-sec] ?f[random-timeout-sec] ?f[search-radius-tiles] ?f[solid-range-tiles]", CFGFLAG_SERVER, ConNewWorm, this, "new worm 0=closest in front, 1=random tee, 2=random air; smaller turn radius turns tighter");
	Console()->Register("cleanup_worms", "", CFGFLAG_SERVER, ConCleanWorms, this, "Removes all worms");
	
	// Practice
	Console()->Register("ufo", "", CFGFLAG_CHAT | CMDFLAG_PRACTICE, ConPracticeToggleUfo, this, "Toggles ufo");
	Console()->Register("spider", "", CFGFLAG_CHAT | CMDFLAG_PRACTICE, ConPracticeToggleSpider, this, "Toggles spider");

	Console()->Chain("sv_solo_on_spawn", ConchainSoloOnSpawn, this);
	Console()->Chain("sv_cosmetics", ConchainCosmetics, this);
	Console()->Chain("sv_accounts", ConchainAccounts, this);
	Console()->Chain("sv_custom_vote_menu", ConchainResendVoteMenu, this);
	Console()->Chain("sv_accounts_forced", ConchainAccountsForced, this);

	Console()->Chain("sv_multimaps", ConchainMultimap, this);
}
void CGameContext::ConchainMultimap(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	CGameContext *pSelf = (CGameContext *)pUserData;
	int NumArgs = pResult->NumArguments();
	if(NumArgs)
		return;
	pSelf->UnloadMapsAll();
}

void CGameContext::ConchainSoloOnSpawn(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(!pResult->NumArguments() || !pResult->GetInteger(0))
		return;

	CGameContext *pSelf = (CGameContext *)pUserData;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CCharacter *pChr = pSelf->GetPlayerChar(ClientId);
		if(pChr && pChr->Core()->m_SpawnSolo)
			pChr->SetSpawnSolo(false);
	}
}

void CGameContext::ConchainCosmetics(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(!pResult->NumArguments())
		return;

	CGameContext *pSelf = (CGameContext *)pUserData;
	const bool Value = pResult->GetInteger(0) != 0;
	if(!Value)
	{
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		{
			CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];
			if(pPlayer)
			{
				pPlayer->DisableAllCosmetics();
			}
		}
	}
}

void CGameContext::ConchainAccounts(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(!pResult->NumArguments())
		return;

	CGameContext *pSelf = (CGameContext *)pUserData;
	const bool Value = pResult->GetInteger(0) != 0;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CPlayer *pPlayer = pSelf->m_apPlayers[ClientId];
		if(pPlayer)
		{
			if(!Value)
			{
				pPlayer->SetPage(PAGE_MAIN);
				if(pPlayer->Acc()->m_LoggedIn && pSelf->m_AccountManager.Logout(ClientId))
					pPlayer->SendChat("You have been logged out because accounts have been disabled on this server.");

				pSelf->m_AccountManager.Logout(ClientId);
			}
			else
				pSelf->m_AccountManager.AutoLogin(ClientId); // try to login all clients
		}
	}
	// While the config is loading there is no database yet, CAccounts::OnInit does this later
	if(pSelf->m_pController)
		pSelf->m_AccountManager.LogoutAllAccountsPort(pSelf->Server()->Port(), g_Config.m_SvAccountsInstance);
}

void CGameContext::ConchainResendVoteMenu(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(!pResult->NumArguments())
		return;

	CGameContext *pSelf = (CGameContext *)pUserData;
	pSelf->ClearVotes(-1);
}

void CGameContext::ConchainAccountsForced(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(!pResult->NumArguments())
		return;
	if(!g_Config.m_SvAccounts)
	{
		log_info("accounts", "Cannot force accounts when accounts are disabled. Disabling forced accounts.");
		g_Config.m_SvAccountsForced = 0;
		return;
	}

	CGameContext *pSelf = (CGameContext *)pUserData;

	int Value = pResult->GetInteger(0);

	if(Value)
	{
		for(CPlayer *pPl : pSelf->m_apPlayers)
		{
			if(!pPl)
				continue;
			if(pPl->GetTeam() == TEAM_SPECTATORS)
				continue;
			if(pPl->Acc()->m_LoggedIn)
				continue;
			pPl->SendChat("You have been moved to spectators because accounts are now forced on this server.");
			pPl->SetTeam(TEAM_SPECTATORS, false);
		}
	}
}
