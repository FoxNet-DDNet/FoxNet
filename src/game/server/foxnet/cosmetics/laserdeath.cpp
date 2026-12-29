// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#include "laserdeath.h"

#include <base/log.h>
#include <base/vmath.h>

#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/server/entity.h>
#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gamecontext.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>

#include <random>

CLaserDeath::CLaserDeath(CGameWorld *pGameWorld, int Owner, vec2 Pos, CClientMask Mask) :
	CEntityOwned(pGameWorld, Owner, CGameWorld::ENTTYPE_LASERDEATH, Pos)
{
	m_Pos = Pos;
	m_Mask = Mask;

	m_Vanish = GetPlayer() && GetPlayer()->m_Vanish;

	std::random_device rd;
	std::uniform_int_distribution<long> dist(5.0, 50.0);
	for(int i = 0; i < MAX_PARTICLES; i++)
	{
		m_SnapData.m_aIds[i] = Server()->SnapNewId();

		long Random = dist(rd) + i;

		m_SnapData.m_StartTick[i] = Server()->Tick() + TICKDELAY * i;

		m_SnapData.m_aPos[i] = m_Pos + random_direction() * Random;
	}
	m_EndTick = Server()->Tick() + TICKDELAY * MAX_PARTICLES;
	std::sort(std::begin(m_SnapData.m_aIds), std::end(m_SnapData.m_aIds), [](const std::optional<int> &a, const std::optional<int> &b) { return a.has_value() && (!b.has_value() || a.value() < b.value()); });

	GameWorld()->InsertEntity(this);
}

CLaserDeath::~CLaserDeath()
{
	for(const auto &Id : m_SnapData.m_aIds)
		if(Id.has_value())
			Server()->SnapFreeId(Id.value());
}

void CLaserDeath::Reset()
{
	if(m_MarkedForDestroy)
		return;

	if(g_Config.m_SvLogExtra >= 2)
		log_info("laserdeath", "Reset");
	m_MarkedForDestroy = true;
}

void CLaserDeath::Tick()
{
	if(m_MarkedForDestroy)
		return;

	if(Server()->Tick() > m_EndTick + Server()->TickSpeed())
	{
		Reset();
		return;
	}

	for(int i = 0; i < MAX_PARTICLES; i++)
	{
		// Create sound when new particle appears
		if(Server()->Tick() == m_SnapData.m_StartTick[i])
			GameServer()->CreateSound(m_Pos, SOUND_BODY_LAND, m_Mask);
	}
}

void CLaserDeath::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient))
		return;

	CPlayer *pSnapPlayer;
	if(!CanSnapEntity(SnappingClient, &pSnapPlayer))
		return;

	if(!m_Mask.test(SnappingClient))
		return;

	for(int i = 0; i < MAX_PARTICLES; i++)
	{
		if(Server()->Tick() < m_SnapData.m_StartTick[i])
			continue;

		vec2 LaserPos = m_SnapData.m_aPos[i];

		if(!m_SnapData.m_aIds[i].has_value())
			continue;
		SnapCosmeticLaserPos(SnappingClient, m_SnapData.m_aIds[i].value(), -1, LaserPos, LaserPos, 0, LASERTYPE_GUN, 100, COSMETIC_LASER_FLAG_FROM_HEAD);
	}
}
