// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_COSMETICS_HEART_HAT_H
#define GAME_SERVER_FOXNET_COSMETICS_HEART_HAT_H

#include <base/vmath.h>

#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gameworld.h>

class CHeartHat : public CEntityOwned
{
	enum
	{
		NUM_HEARTS = 2
	};

	std::optional<int> m_aIds[NUM_HEARTS];
	float m_Dist;
	bool m_Switch;

public:
	CHeartHat(CGameWorld *pGameWorld, int Owner, vec2 Pos);
	~CHeartHat() override;

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_FOXNET_COSMETICS_HEART_HAT_H
