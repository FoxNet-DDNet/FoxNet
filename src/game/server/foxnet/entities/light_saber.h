// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_ENTITIES_LIGHT_SABER_H
#define GAME_SERVER_FOXNET_ENTITIES_LIGHT_SABER_H

#include <base/vmath.h>

#include <game/collision.h>
#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gameworld.h>

constexpr float LIGHT_SABER_SPEED = 10.0f;
constexpr float LIGHT_SABER_MAX_LENGTH = 220.0f;

class CLightSaber : public CEntityOwned
{
	MACRO_ALLOC_POOL_ID()

	vec2 m_From;
	vec2 m_To;

	float m_Length = 0;

	enum States
	{
		STATE_RETRACTED = 0,
		STATE_RETRACTING,
		STATE_EXTENDING,
		STATE_EXTENDED,
	};

	int m_State = 0;

public:
	CLightSaber(CGameWorld *pGameWorld, int Owner, vec2 Pos);

	void OnFire();

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_FOXNET_ENTITIES_LIGHT_SABER_H
