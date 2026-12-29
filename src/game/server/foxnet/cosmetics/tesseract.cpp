// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#include "tesseract.h"

#include <base/log.h>
#include <base/math.h>
#include <base/vmath.h>

#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/server/entities/character.h>
#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gamecontext.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>

#include <algorithm>

constexpr float Scale = 32.0f;
constexpr float ViewDistance4D = 3.0f;
constexpr float ViewDistance3D = 6.0f;
constexpr float Tilt = 0.35f;
constexpr float SpinXW = 0.02f; // radians per tick
constexpr float SpinXZ = 0.008f;

static void RotatePlane(float &a, float &b, vec2 Dir)
{
	const float OldA = a;
	a = OldA * Dir.x - b * Dir.y;
	b = OldA * Dir.y + b * Dir.x;
}

CTesseract::CTesseract(CGameWorld *pGameWorld, int Owner, vec2 Pos) :
	CEntityOwned(pGameWorld, Owner, CGameWorld::ENTTYPE_TESSERACT, Pos)
{
	m_StartTick = Server()->Tick();
	UpdateCorners();

	AllocIds();

	GameWorld()->InsertEntity(this);
}

CTesseract::~CTesseract()
{
	FreeIds();
}

void CTesseract::AllocIds()
{
	for(auto &Id : m_aIds)
		Id = Server()->SnapNewId();
	std::sort(m_aIds.begin(), m_aIds.end());
}

void CTesseract::FreeIds()
{
	for(const auto &Id : m_aIds)
		if(Id.has_value())
			Server()->SnapFreeId(Id.value());
}

void CTesseract::Reset()
{
	if(m_MarkedForDestroy)
		return;

	if(g_Config.m_SvLogExtra >= 2)
		log_info("tesseract", "Reset");

	m_MarkedForDestroy = true;
}

void CTesseract::Tick()
{
	if(m_MarkedForDestroy)
		return;

	if(!GetPlayer() || !GetPlayer()->Cosmetics()->m_Tesseract)
	{
		Reset();
		return;
	}
	if(!GetCharacter())
		return;

	if(m_Paused != GetCharacter()->IsPaused())
	{
		// New ids so clients don't interpolate between offsets and world positions
		m_Paused = !m_Paused;
		FreeIds();
		AllocIds();
	}

	m_Pos = GetCharacter()->GetPos();
	UpdateCorners();
}

void CTesseract::UpdateCorners()
{
	const int Tick = Server()->Tick() - m_StartTick;
	const vec2 RotXW = direction(Tick * SpinXW);
	const vec2 RotXZ = direction(Tick * SpinXZ);
	const vec2 RotYZ = direction(Tilt);

	for(int i = 0; i < NUM_CORNERS; i++)
	{
		// Each bit is the sign of one axis
		float x = i & 1 ? 1.0f : -1.0f;
		float y = i & 2 ? 1.0f : -1.0f;
		float z = i & 4 ? 1.0f : -1.0f;
		float w = i & 8 ? 1.0f : -1.0f;

		RotatePlane(x, w, RotXW);
		const float Depth4D = ViewDistance4D / (ViewDistance4D - w);
		x *= Depth4D;
		y *= Depth4D;
		z *= Depth4D;

		RotatePlane(x, z, RotXZ);
		RotatePlane(y, z, RotYZ);
		const float Depth3D = ViewDistance3D / (ViewDistance3D - z);

		const vec2 Corner = vec2(x, y) * Depth3D * Scale;
		m_aCorners[i] = vec2(round_to_int(Corner.x), round_to_int(Corner.y));
	}
}

void CTesseract::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient))
		return;

	CPlayer *pSnapPlayer;
	if(!GetCharacter() || !CanSnapEntityNoChar(SnappingClient, &pSnapPlayer))
		return;

	if(SnappingClient != SERVER_DEMO_CLIENT && !pSnapPlayer->ShowsCosmetic(EItemType::Effect, m_Owner))
		return;

	int Edge = 0;
	for(int From = 0; From < NUM_CORNERS; From++)
	{
		for(int Axis = 1; Axis < NUM_CORNERS; Axis <<= 1)
		{
			if(From & Axis)
				continue;
			const auto &Id = m_aIds[Edge++];
			if(!Id.has_value())
				continue;
			const vec2 &FromPos = m_aCorners[From];
			const vec2 &ToPos = m_aCorners[From | Axis];
			// Spec chars can't be anchored to
			if(m_Paused)
				SnapCosmeticLaserPos(SnappingClient, Id.value(), m_Owner, m_Pos + FromPos, m_Pos + ToPos, 4, LASERTYPE_RIFLE);
			else
				SnapCosmeticLaser(SnappingClient, Id.value(), m_Owner, FromPos, ToPos, 4, LASERTYPE_RIFLE, -1, COSMETIC_FLAG_ANCHORED);
		}
	}
}
