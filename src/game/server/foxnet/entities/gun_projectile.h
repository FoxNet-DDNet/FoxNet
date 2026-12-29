// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_ENTITIES_GUN_PROJECTILE_H
#define GAME_SERVER_FOXNET_ENTITIES_GUN_PROJECTILE_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/player.h>

#include <array>
#include <optional>

class CGameWorld;
class CCharacter;

class CGunProjectile : public CEntityOwned
{
public:
	CGunProjectile(CGameWorld *pGameWorld, int Owner, vec2 Pos, vec2 Dir, vec2 MouseTarget, int Span, bool CosmeticOnly = false);
	~CGunProjectile() override;

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
	void SwapClients(int Client1, int Client2) override;

private:
	enum class EWallBehavior
	{
		Die = 0,
		Bounce,
		Phase,
	};

	vec2 m_Direction;
	int m_StartTick;
	int m_LifeSpan;
	int m_VanillaLifeTicks;
	int m_TuneZone;

	vec2 m_SpawnPos;
	vec2 m_SpawnDir;
	vec2 m_MouseTarget;
	int m_SpawnTick;

	vec2 m_VanillaPrevPos;
	bool m_VanillaDead;
	bool m_CosmeticDead;
	bool m_CosmeticOnly;

	EGunType m_GunType;
	bool m_PhaseGun;
	bool m_ConfettiGun;
	int m_EmoteGun;
	int m_DamageIndEffect;
	bool m_MixedShield;

	int m_DeathEffectTick;

	vec2 m_WantedDirection = vec2(0, 0);

	CClientMask m_MaskGun;
	CClientMask m_MaskGunOpp;
	CClientMask m_MaskInd;
	CClientMask m_MaskIndOpp;

	std::optional<int> m_ExtraId;

	static constexpr int NUM_CUBE_EDGES = 12;
	std::array<std::optional<int>, NUM_CUBE_EDGES> m_aCubeIds; // ascending, higher ids are drawn on top
	vec3 m_CubeAngles = vec3(0, 0, 0);
	vec3 m_CubeSpin = vec3(0, 0, 0); // radians per tick
	vec2 m_CosmeticDeathPos = vec2(0, 0);
	int m_CosmeticDeathTick = 0;

	bool m_Phasing;
	EWallBehavior m_WallBehavior;
	EWallBehavior WallBehavior() const;

	vec2 RealPos(float Time);
	vec2 RealDirection(float Time);
	vec2 VanillaPos(int Tick);
	float GunSpeed();
	float GunCurvature();
	float SpeedFactor() const;

	void TickVanillaPhantom();
	void TickSway();
	void TickControl();

	void KillCosmetic(vec2 Pos);
	bool CubeShrinking();

	void EmitHitEffect(bool HitPlayer, vec2 NewPos, vec2 CurPos, vec2 Direction, CClientMask Audience);

	void SnapCosmeticBullet(int SnappingClient);
	void SnapCube(int SnappingClient);
	void SnapVanillaBullet(int SnappingClient);

	void SnapProjectileNetObj(int SnappingClient);

	void SnapGunProjectile(int SnapId, int SnappingClient, int Owner, vec2 Pos, vec2 Direction);
};

#endif // GAME_SERVER_FOXNET_ENTITIES_GUN_PROJECTILE_H
