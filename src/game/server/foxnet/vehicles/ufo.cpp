// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#include "ufo.h"

#include <base/log.h>
#include <base/vmath.h>

#include <engine/server.h>
#include <engine/shared/config.h>

#include <game/gamecore.h>
#include <game/server/entities/character.h>
#include <game/server/entity.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>

#include <algorithm>
#include <iterator>

CGameContext *CVUfo::GameServer() const { return m_pCharacter->GameServer(); }
IServer *CVUfo::Server() const { return GameServer()->Server(); }

void CVUfo::OnSpawn(CCharacter *pChr)
{
	m_pCharacter = pChr;
	m_Active = false;
}

void CVUfo::OnPlayerDeath()
{
	SetActive(false);
}

void CVUfo::SetActive(bool Active)
{
	if(!Active)
	{
		Reset();
		return;
	}

	if(m_Active)
		return;

	for(int i = 0; i < NUM_PARTS; i++)
	{
		m_Visual.m_aIds[i] = Server()->SnapNewId();
		if(!m_Visual.m_aIds[i].has_value())
		{
			for(int j = 0; j < i; j++)
			{
				Server()->SnapFreeId(m_Visual.m_aIds[j].value());
				m_Visual.m_aIds[j].reset();
			}
			return;
		}
	}

	std::sort(std::begin(m_Visual.m_aIds), std::end(m_Visual.m_aIds), [](const std::optional<int> &a, const std::optional<int> &b) { return a.value() < b.value(); });

	m_pCharacter->SetPosition(m_pCharacter->m_Pos);

	if(m_pCharacter->m_Snake.Active())
		m_pCharacter->m_Snake.SetActive(false);

	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_Gravity, 0.0f);
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_GroundControlSpeed, 0.0f);
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_GroundJumpImpulse, 0.0f);
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_GroundControlAccel, 0.0f);
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_AirControlSpeed, 0.0f);
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_AirJumpImpulse, 0.0f);
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_AirControlAccel, 0.0f);
	// ufo applies its own friction on both axes
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_GroundFriction, 1.0f);
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_AirFriction, 1.0f);
	// velramp only slows x
	m_pCharacter->SetTune(ETuneSource::Ufo, &CTuningParams::m_VelrampStart, 100000.0f);

	m_ThrustVel = m_pCharacter->Core()->m_Vel;
	m_PushVel = vec2(0, 0);
	m_LastVel = m_pCharacter->Core()->m_Vel;
	m_pVel = m_LastVel;
	m_Immovable = false;

	m_Active = true;
}

void CVUfo::Reset()
{
	if(!m_Active)
		return;

	if(g_Config.m_SvLogExtra >= 2)
		log_info("ufo", "ufo");

	for(int i = 0; i < NUM_PARTS; i++)
	{
		if(m_Visual.m_aIds[i].has_value())
		{
			Server()->SnapFreeId(m_Visual.m_aIds[i].value());
			m_Visual.m_aIds[i].reset();
		}
	}

	m_pCharacter->ResetTunes(ETuneSource::Ufo);

	m_Active = false;
}

void CVUfo::SetUfoVisual()
{
	// right dome
	m_Visual.m_aFrom[0] = vec2(32.0f, -15.0f);
	m_Visual.m_aFrom[1] = vec2(20.0f, -30.0f);
	// middle
	m_Visual.m_aFrom[2] = vec2(0, -37.0f);
	// left dome
	m_Visual.m_aFrom[3] = vec2(-20.0f, -30.0f);
	m_Visual.m_aFrom[4] = vec2(-32.0f, -15.0f);

	m_Visual.m_aFrom[5] = vec2(-50.0f, -10.0f);

	m_Visual.m_aFrom[6] = vec2(-60.0f, 0.0f);
	m_Visual.m_aFrom[7] = vec2(-50.0f, 10.0f);
	m_Visual.m_aFrom[8] = vec2(0.0f, 12.0f);

	m_Visual.m_aFrom[9] = vec2(50.0f, 10.0f);
	m_Visual.m_aFrom[10] = vec2(60.0f, 0.0f);

	m_Visual.m_aFrom[11] = vec2(50.0f, -10.0f);
	m_Visual.m_aFrom[12] = m_Visual.m_aTo[12] = vec2(50.0f, -10.0f);

	for(int i = 0; i < NUM_PARTS; i++)
	{
		int Offset = 1;
		if(i == 0)
			Offset = -NUM_PARTS + 1;
		if(i == NUM_PARTS - 1)
			continue;

		m_Visual.m_aTo[i] = m_Visual.m_aFrom[i - Offset];
	}
}

void CVUfo::Snap(int SnappingClient)
{
	if(!m_Active)
		return;

	const int UfoLaserType = g_Config.m_SvUfoLaserType;
	if(UfoLaserType == -1)
		return;

	if(NetworkClipped(GameServer(), SnappingClient, m_pCharacter->m_Pos))
		return;

	int ClientId = m_pCharacter->GetPlayer()->GetCid();

	CCharacter *pChr = m_pCharacter;
	CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];

	if(!pChr || !pSnapPlayer)
		return;

	if(pSnapPlayer->GetCharacter() && pChr)
		if(!pChr->CanSnapCharacter(SnappingClient))
			return;

	if(pChr->GetPlayer()->m_Vanish && SnappingClient != ClientId && SnappingClient != -1)
		if(!pSnapPlayer->m_Vanish && Server()->GetAuthedState(SnappingClient) < AUTHED_ADMIN)
			return;

	for(int i = 0; i < NUM_PARTS; i++)
	{
		if(!m_Visual.m_aIds[i].has_value())
			continue;
		if(SnappingClient == SERVER_DEMO_CLIENT || !pSnapPlayer->m_SupportsCosmeticSnaps)
		{
			vec2 PredPos = pChr->Core()->m_Pos - m_pVel / 4.0f;

			if(SnappingClient == ClientId && !pChr->IsPaused() && !pChr->GetPlayer()->IsPaused())
			{
				int Ping = (pChr->GetPlayer()->m_Latency.m_Avg) / 2.0f;
				PredPos = pChr->Core()->m_Pos + m_pVel * Ping / g_Config.m_SvReversePrediction;
			}

			vec2 From = PredPos + m_Visual.m_aFrom[i];
			vec2 To = PredPos + m_Visual.m_aTo[i];

			int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
			const bool SixUp = Server()->IsSixup(SnappingClient); // FoxNet
			GameServer()->SnapLaserObject(CSnapContext(SnappingClientVersion, SixUp, SnappingClient),
				m_Visual.m_aIds[i].value(), To, From, Server()->Tick(), ClientId, UfoLaserType, -1, -1, LASERFLAG_NO_PREDICT);
		}
		else
		{
			CNetObj_CosmeticLaser Laser = {};
			Laser.m_FromX = round_to_int(m_Visual.m_aFrom[i].x);
			Laser.m_FromY = round_to_int(m_Visual.m_aFrom[i].y);
			Laser.m_ToX = round_to_int(m_Visual.m_aTo[i].x);
			Laser.m_ToY = round_to_int(m_Visual.m_aTo[i].y);
			Laser.m_TickOffset = 0;
			Laser.m_Type = UfoLaserType;
			Laser.m_Owner = ClientId;
			Laser.m_Alpha = -1;
			Laser.m_Flags = COSMETIC_LASER_FLAG_TO_HEAD | COSMETIC_FLAG_ANCHORED;
			if(i == NUM_PARTS - 1)
			{
				Laser.m_Flags |= COSMETIC_LASER_FLAG_FROM_HEAD;
			}
			Server()->SnapNewItem(m_Visual.m_aIds[i].value(), Laser);
		}
	}
}

void CVUfo::Tick()
{
	if(!m_Active)
		return;

	CCharacter *pChr = GameServer()->GetPlayerChar(m_pCharacter->GetPlayer()->GetCid());

	if(!pChr)
		return;

	m_CanMove = true;
	if(!g_Config.m_SvUfoDisableFreeze && (pChr->m_FreezeTime > 0 || pChr->Core()->m_DeepFrozen || pChr->Core()->m_LiveFrozen))
		m_CanMove = false;

	if(HandleInput())
		SetUfoVisual();
}

void CVUfo::OnInput(CNetObj_PlayerInput pInput)
{
	m_Input = pInput;
}

bool CVUfo::HandleInput()
{
	const float Friction = (float)g_Config.m_SvUfoFriction / 100.0f;
	const float Accel = (float)g_Config.m_SvUfoAccel / 10.0f;
	const float MaxSpeed = (float)g_Config.m_SvUfoMaxSpeed;
	const float PushForce = (float)g_Config.m_SvUfoPushForce / 100.0f;
	const float PushFriction = (float)g_Config.m_SvUfoPushFriction / 100.0f;

	CCharacter *pChr = m_pCharacter;
	if(!pChr)
		return false;

	const bool Up = m_Input.m_Jump;
	const bool Down = pChr->GetPlayer()->m_PlayerFlags & PLAYERFLAG_AIM;
	const bool HoldingFire = m_Input.m_Fire % 2 != 0;

	// whatever changed the core vel since last tick (hooks, explosions, walls, tiles)
	const vec2 CoreVel = pChr->Core()->m_Vel;
	if(!m_Immovable)
	{
		m_pPrevPos = pChr->m_Pos;
		for(int Axis = 0; Axis < 2; Axis++)
		{
			const float Last = m_LastVel[Axis];
			const float Now = CoreVel[Axis];
			if(Last != 0.0f && Now * Last <= 0.0f)
			{
				// stopped or bounced by something solid
				m_ThrustVel[Axis] = 0.0f;
				m_PushVel[Axis] = Now;
			}
			else
				m_PushVel[Axis] += (Now - Last) * PushForce;
		}
	}

	vec2 Dir = vec2(0, 0);

	m_Immovable = false;
	m_AllowHookColl = false;
	if(m_CanMove)
	{
		Dir = vec2(m_Input.m_Direction, 0);
		if(Up)
			Dir.y += -1;
		if(Down)
			Dir.y += 1;

		if(Up && Down)
			m_AllowHookColl = true;

		if(Up && Down && HoldingFire && g_Config.m_SvUfoBrakes)
		{
			pChr->SetPosition(m_pPrevPos);
			pChr->ResetVelocity();
			m_pVel = m_ThrustVel = m_PushVel = m_LastVel = vec2(0, 0);
			m_Immovable = true;
			return true; // still update visuals
		}
	}

	if(m_CanMove)
	{
		// idle axes slow thrust and push equally so stopping stays straight
		for(int Axis = 0; Axis < 2; Axis++)
		{
			if(Dir[Axis] == 0.0f)
			{
				m_ThrustVel[Axis] *= Friction;
				m_PushVel[Axis] *= std::min(Friction, PushFriction);
			}
			else
				m_PushVel[Axis] *= PushFriction;
		}

		if(Dir.x != 0.0f || Dir.y != 0.0f)
		{
			// same accel and top speed in every direction
			const float PrevSpeed = length(m_ThrustVel);
			m_ThrustVel += normalize(Dir) * Accel;
			const float Speed = length(m_ThrustVel);
			const float Limit = std::max(MaxSpeed, PrevSpeed);
			if(Speed > Limit)
				m_ThrustVel *= Limit / Speed;
		}
	}
	else
	{
		m_AllowHookColl = true;
		// no control while frozen, coast and sink
		const float FreezeFriction = (float)g_Config.m_SvUfoFreezeFriction / 100.0f;
		m_ThrustVel *= FreezeFriction;
		m_ThrustVel.y = std::min(m_ThrustVel.y + 0.30f * Accel, MaxSpeed);
		m_PushVel *= std::max(FreezeFriction, PushFriction);
	}

	if(length(m_PushVel) < 0.01f)
		m_PushVel = vec2(0, 0);

	m_pVel = m_ThrustVel + m_PushVel;
	if(length(m_pVel) > 6000.0f)
		m_pVel = normalize(m_pVel) * 6000.0f;

	pChr->SetVelocity(m_pVel);
	m_LastVel = pChr->Core()->m_Vel;

	return true;
}
