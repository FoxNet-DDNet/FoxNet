// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_COSMETICS_PICKUP_PET_H
#define GAME_SERVER_FOXNET_COSMETICS_PICKUP_PET_H

#include <base/vmath.h>

#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gameworld.h>

#include <optional>

class CPickupPet : public CEntityOwned
{
	vec2 m_Vel = vec2(0.0f, 0.0f);
	// Relative to the owner
	vec2 m_Spot = vec2(0.0f, 0.0f);
	vec2 m_LastOwnerPos = vec2(0.0f, 0.0f);

	bool m_HasCharacter = false;
	int m_Side = -1;
	int m_StillTicks = 0;

	// Switched on teleport, so clients don't interpolate it
	std::optional<int> m_SecondId;
	bool m_UseSecondId = false;

	bool Blocked(const vec2 &Pos);
	vec2 FreePos(const vec2 &From, const vec2 &To);
	void UpdateSpot(const vec2 &OwnerPos);
	vec2 CursorTarget(const vec2 &OwnerPos);
	vec2 HoverTarget(const vec2 &OwnerPos);
	void Move(const vec2 &Target, const vec2 &OwnerVel, bool Collide);
	void Warp(const vec2 &Pos);

public:
	CPickupPet(CGameWorld *pGameWorld, int Owner, vec2 Pos);
	~CPickupPet() override;

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_FOXNET_COSMETICS_PICKUP_PET_H
