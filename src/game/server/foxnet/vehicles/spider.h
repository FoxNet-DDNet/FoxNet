// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_VEHICLES_SPIDER_H
#define GAME_SERVER_FOXNET_VEHICLES_SPIDER_H

#include <base/vmath.h>

#include <generated/protocol.h>

#include <optional>
#include <vector>

class CCharacter;
class CGameContext;
class CQuadData;
class IServer;

class CVSpider
{
	enum
	{
		NUM_LEGS = 8,
		NUM_PARTS = NUM_LEGS * 2,
	};

	class CLeg
	{
	public:
		vec2 m_Foot;
		vec2 m_StepFrom;
		vec2 m_StepTo;
		int m_StepTick = 0; // 0 while planted
		bool m_Attached = false;
	};

	class CSurface
	{
	public:
		float m_Distance;
		vec2 m_Normal; // from the surface to the body
		vec2 m_Motion;
	};

	CCharacter *m_pCharacter = nullptr;
	bool m_Active = false;

	CNetObj_PlayerInput m_Input = {};
	int m_LastJump = 0;
	int m_LastDirection = 0;

	bool m_Gripped = false;
	vec2 m_Normal = vec2(0, -1);
	vec2 m_SurfaceVel = vec2(0, 0);
	int m_CrawlDir = 0; // along Tangent(m_Normal), kept around corners while the key is held
	int m_GripCooldown = 0;
	float m_Pull = 0.0f;
	vec2 m_LastVel = vec2(0, 0);
	vec2 m_LastPos = vec2(0, 0);

	vec2 m_Up = vec2(0, -1); // smoothed normal
	CLeg m_aLegs[NUM_LEGS];
	std::optional<int> m_aIds[NUM_PARTS];

	std::vector<const CQuadData *> m_vpQuads; // solid quads around the body, only valid during Tick
	std::vector<int> m_vQuadIds;
	std::vector<CSurface> m_vSurfaces;

	CGameContext *GameServer() const;
	IServer *Server() const;

	bool CanMove() const;
	float Scale() const;
	float RideHeight() const;
	int StepTicks() const;
	void CollectQuads();
	void CollectSurfaces(float Reach);
	const CSurface *CurrentSurface() const;
	const CSurface *LandingSurface(vec2 Vel, vec2 Push) const;

	void Grip(const CSurface &Surface);
	void Release(int Cooldown);
	void HandleMovement();
	void MoveGripped(const CSurface &Surface, vec2 Vel);
	void MoveAirborne(vec2 Vel);
	bool HandleJump(vec2 &Vel);

	bool RayCast(vec2 From, vec2 To, vec2 *pHit) const;
	std::optional<vec2> FindFoothold(int Leg, vec2 Vel) const;
	vec2 LegDirection(int Leg) const;
	float LegLength(int Leg) const;
	vec2 KneePos(int Leg, vec2 Hip, vec2 Foot) const;
	void ResetLegs();
	void TurnUp(vec2 Target, float MaxAngle);
	void UpdateLegs();

public:
	bool Active() const { return m_Active; }

	void OnSpawn(CCharacter *pChr);
	void OnPlayerDeath();
	void OnInput(const CNetObj_PlayerInput &Input) { m_Input = Input; }

	void SetActive(bool Active);
	void FreeIds();
	void Tick();
	void Snap(int SnappingClient);
};

#endif // GAME_SERVER_FOXNET_VEHICLES_SPIDER_H
