// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_COSMETICS_LISSAJOUS_H
#define GAME_SERVER_FOXNET_COSMETICS_LISSAJOUS_H

#include <base/vmath.h>

#include <game/collision.h>
#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gameworld.h>

class CLissajous : public CEntityOwned
{
	enum
	{
		NUM_POINTS = 30,
		NUM_IDS = NUM_POINTS + 1,
	};

	class CSnapData
	{
	public:
		std::optional<int> m_Id;
		vec2 m_From;
		vec2 m_To;
	} m_aSnap[NUM_IDS];

	int m_StartTick;

	float Flow();
	vec2 LissajousPos(int Point);

public:
	CLissajous(CGameWorld *pGameWorld, int Owner, vec2 Pos);
	~CLissajous() override;

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_FOXNET_COSMETICS_LISSAJOUS_H
