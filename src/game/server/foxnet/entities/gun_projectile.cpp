// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#include "gun_projectile.h"

#include "foxnet_entity.h"

#include <base/log.h>
#include <base/math.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/server.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/gamecore.h>
#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <utility>

constexpr float CubeHalfSize = 24.0f;
constexpr float CubeViewDistance = 96.0f;
constexpr float CubeMinSpin = 0.03f;
constexpr float CubeMaxSpin = 0.07f;
constexpr int CubeShrinkTicks = 9;

CGunProjectile::CGunProjectile(CGameWorld *pGameWorld, int Owner, vec2 Pos, vec2 Dir, vec2 MouseTarget, int Span, bool CosmeticOnly) :
	CEntityOwned(pGameWorld, Owner, CGameWorld::ENTTYPE_GUN_PROJECTILE, Pos)
{
	m_Pos = Pos;
	m_Direction = Dir;
	m_WantedDirection = Dir; // already "reached", so the first sway tick picks a fresh target
	m_StartTick = Server()->Tick();

	m_SpawnPos = Pos;
	m_SpawnDir = Dir;
	m_MouseTarget = MouseTarget;
	m_SpawnTick = Server()->Tick();

	m_VanillaPrevPos = Pos;
	m_CosmeticOnly = CosmeticOnly;
	m_VanillaDead = CosmeticOnly;
	m_CosmeticDead = false;
	m_Phasing = false;
	m_DeathEffectTick = 0;

	CCharacter *pOwnerChar = GetCharacter();
	m_TuneZone = pOwnerChar ? pOwnerChar->GetOverriddenTuneZone() : Collision()->IsTune(Collision()->GetMapIndex(m_Pos));

	const bool Telegun = pOwnerChar && pOwnerChar->HasTelegunGun();
	CCosmetics *pCosmetics = GetPlayer() && !Telegun ? GetPlayer()->Cosmetics() : nullptr;
	m_GunType = pCosmetics ? pCosmetics->m_GunType : EGunType::None;

	if(pOwnerChar && m_GunType == EGunType::Randomizer)
	{
		constexpr size_t MaxGunType = (size_t)EGunType::Randomizer;
		int RandomGunType = rand() % MaxGunType;
		m_GunType = (EGunType)RandomGunType;
	}

	m_PhaseGun = pCosmetics && pCosmetics->m_PhaseGun;
	m_ConfettiGun = pCosmetics && pCosmetics->m_ConfettiGun;
	m_EmoteGun = pCosmetics ? pCosmetics->m_EmoticonGun : 0;
	m_DamageIndEffect = pCosmetics ? pCosmetics->m_DamageIndType : 0;

	// The vanilla bullet dies at the normal gun range; special gun types (which visibly
	// travel differently) live a little longer, matching the previous behaviour.
	m_VanillaLifeTicks = Span;

	m_MaskGun = m_MaskInd = CClientMask().set();
	m_MaskGunOpp = m_MaskIndOpp = CClientMask();
	if(pOwnerChar)
	{
		m_MaskGun = pOwnerChar->CosmeticMask(EItemType::Gun);
		m_MaskGunOpp = pOwnerChar->OppositeCosmeticMask(EItemType::Gun);
		m_MaskInd = pOwnerChar->CosmeticMask(EItemType::Indicator);
		m_MaskIndOpp = pOwnerChar->OppositeCosmeticMask(EItemType::Indicator);

		m_MixedShield = pOwnerChar->m_MixedShield;
		pOwnerChar->m_MixedShield = !pOwnerChar->m_MixedShield;
	}
	else
		m_MixedShield = false;

	const bool ExtraIdNeeded = m_GunType == EGunType::Laser || m_GunType == EGunType::Intertwine;

	if(ExtraIdNeeded)
		m_ExtraId = Server()->SnapNewId();

	if(m_GunType == EGunType::Cube)
	{
		for(auto &Id : m_aCubeIds)
			Id = Server()->SnapNewId();
		std::sort(m_aCubeIds.begin(), m_aCubeIds.end());

		auto RandomSpin = []() { return random_float(CubeMinSpin, CubeMaxSpin) * (random_float() < 0.5f ? -1.0f : 1.0f); };
		m_CubeAngles = vec3(random_float(2.0f * pi), random_float(2.0f * pi), random_float(2.0f * pi));
		m_CubeSpin = vec3(RandomSpin(), RandomSpin(), RandomSpin());
	}

	if(pOwnerChar && m_GunType == EGunType::Spooky)
	{
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(m_MaskGun.test(i))
			{
				GameServer()->SendEmote(Owner, EMOTICON_GHOST, i);
			}
		}
	}

	m_LifeSpan = Span;
	m_WallBehavior = EWallBehavior::Die;

	if(m_GunType == EGunType::Sway || m_GunType == EGunType::Control)
		m_LifeSpan = Span * 1.25f;
	else if(m_GunType == EGunType::Intertwine || m_GunType == EGunType::Spooky)
		m_LifeSpan = Span * 1.2f;
	else if(m_GunType == EGunType::Cube)
		m_LifeSpan = Span * 0.6f;

	if(m_PhaseGun || m_GunType == EGunType::Spooky)
		m_WallBehavior = EWallBehavior::Phase;

	GameWorld()->InsertEntity(this);
}

CGunProjectile::~CGunProjectile()
{
	if(m_ExtraId.has_value())
		Server()->SnapFreeId(m_ExtraId.value());
	for(const auto &Id : m_aCubeIds)
		if(Id.has_value())
			Server()->SnapFreeId(Id.value());
}

void CGunProjectile::Reset()
{
	if(m_MarkedForDestroy)
		return;

	m_MarkedForDestroy = true;
}

CGunProjectile::EWallBehavior CGunProjectile::WallBehavior() const
{
	return m_WallBehavior;
}

float CGunProjectile::GunSpeed()
{
	return GetTuning(m_TuneZone)->m_GunSpeed;
}

float CGunProjectile::GunCurvature()
{
	if(m_GunType == EGunType::Snowflake)
		return 5.0f;

	return GetTuning(m_TuneZone)->m_GunCurvature;
}

float CGunProjectile::SpeedFactor() const
{
	if(m_GunType == EGunType::Sway || m_GunType == EGunType::Control)
		return 0.7f;
	if(m_GunType == EGunType::Intertwine)
		return 0.8f;
	if(m_GunType == EGunType::Spooky)
		return 0.3f; // very slow
	if(m_GunType == EGunType::Cube)
		return 0.25f;

	return 1.0f;
}

vec2 CGunProjectile::RealPos(float Time)
{
	if(m_GunType == EGunType::Sway || m_GunType == EGunType::Control)
	{
		return m_Pos + m_Direction * (GunSpeed() * SpeedFactor() * Time);
	}
	else if(m_GunType == EGunType::Intertwine)
	{
		return CalcPos(m_Pos, m_Direction, GunCurvature(), GunSpeed() * SpeedFactor(), Time);
	}
	else if(m_GunType == EGunType::Spooky || m_GunType == EGunType::Cube)
	{
		return CalcPos(m_Pos, m_Direction, GunCurvature(), GunSpeed() * SpeedFactor(), Time);
	}

	return CalcPos(m_Pos, m_Direction, GunCurvature(), GunSpeed(), Time);
}

vec2 CGunProjectile::RealDirection(float Time)
{
	if(m_GunType == EGunType::Sway || m_GunType == EGunType::Control)
		return m_Direction;

	const float Speed = GunSpeed() * SpeedFactor();
	vec2 Direction = m_Direction;
	Direction.y += 2.0f * GunCurvature() / 10000.0f * Speed * Time;
	return normalize(Direction);
}

vec2 CGunProjectile::VanillaPos(int Tick)
{
	float Time = (Tick - m_SpawnTick) / (float)Server()->TickSpeed();
	return CalcPos(m_SpawnPos, m_SpawnDir, GunCurvature(), GunSpeed(), Time);
}

void CGunProjectile::TickVanillaPhantom()
{
	if(m_VanillaDead)
		return;

	if(Server()->Tick() - m_SpawnTick >= m_VanillaLifeTicks)
	{
		m_VanillaDead = true;
		return;
	}

	vec2 CurPos = VanillaPos(Server()->Tick());
	vec2 ColPos, BeforePos;
	const int Collide = Collision()->IntersectLine(m_VanillaPrevPos, CurPos, &ColPos, &BeforePos);
	CCharacter *pOwnerChar = GetCharacter();
	CCharacter *pTargetChr = nullptr;
	if(pOwnerChar && !pOwnerChar->GrenadeHitDisabled())
		pTargetChr = GameWorld()->IntersectCharacter(m_VanillaPrevPos, ColPos, 6.0f, ColPos, pOwnerChar, m_Owner);

	if((pTargetChr && pTargetChr->Core()->m_Passive) || (pOwnerChar && pOwnerChar->Core()->m_Passive))
		pTargetChr = nullptr;
	if(pTargetChr && !pTargetChr->Core()->m_Hittable)
		pTargetChr = nullptr;

	const bool IsWeaponCollide = pTargetChr && pTargetChr->IsAlive() && !pTargetChr->CanCollide(m_Owner);
	if((pTargetChr || Collide) && !IsWeaponCollide)
	{
		m_VanillaDead = true;

		vec2 Direction = normalize(CurPos - m_VanillaPrevPos);
		if(Direction == vec2(0, 0))
			Direction = m_SpawnDir;
		EmitHitEffect(pTargetChr != nullptr, BeforePos, ColPos, Direction, m_MaskGunOpp);
		return;
	}

	m_VanillaPrevPos = CurPos;
}

void CGunProjectile::EmitHitEffect(bool HitPlayer, vec2 NewPos, vec2 CurPos, vec2 Direction, CClientMask Audience)
{
	CClientMask FancyMask = Audience & m_MaskInd;
	CClientMask PlainMask = Audience & m_MaskIndOpp;

	GameServer()->CreateDamageInd(CurPos, -std::atan2(Direction.x, Direction.y), 10, PlainMask);

	const bool NoDamageInd = m_EmoteGun || m_GunType == EGunType::Spooky;

	if(NoDamageInd && HitPlayer)
		return;

	if(m_ConfettiGun)
	{
		vec2 AirPos;
		GetNearestAirPos(NewPos, CurPos, &AirPos);
		GameServer()->CreateBirthdayEffect(AirPos, FancyMask);
	}
	else
	{
		GameServer()->CreateIndEffect(m_DamageIndEffect, CurPos, Direction, FancyMask);
	}
}

void CGunProjectile::TickSway()
{
	constexpr float TurnSpeed = 0.055f;
	constexpr float MinTurn = 0.25f;
	constexpr float MaxTurn = 0.90f;
	constexpr float MaxConeFromSpawn = 1.0f;

	auto WrapPi = [](float a) { return std::remainder(a, 2.0f * pi); };
	auto Clamp = [](float v, float Lo, float Hi) { return v < Lo ? Lo : (v > Hi ? Hi : v); };

	const float CurAngle = angle(m_Direction);
	float ToWanted = WrapPi(angle(m_WantedDirection) - CurAngle);

	if(absolute(ToWanted) <= TurnSpeed)
	{
		std::uniform_real_distribution<float> Dis(-MinTurn, MaxTurn);

		const float Sign = random_float() < 0.5f ? -1.0f : 1.0f;

		const float Target = CurAngle + Sign * Dis(Rng());
		const float FromSpawn = Clamp(WrapPi(Target - angle(m_SpawnDir)), -MaxConeFromSpawn, MaxConeFromSpawn);
		m_WantedDirection = direction(angle(m_SpawnDir) + FromSpawn);
		ToWanted = WrapPi(angle(m_WantedDirection) - CurAngle);
	}

	const float Step = Clamp(ToWanted, -TurnSpeed, TurnSpeed);
	m_Direction = direction(CurAngle + Step);
}

void CGunProjectile::TickControl()
{
	constexpr float TurnSpeed = 0.16f;

	CCharacter *pOwnerChar = GetCharacter();
	if(!pOwnerChar)
		return;

	vec2 Aim = pOwnerChar->GetCursorPos() - pOwnerChar->m_Pos;
	if(length(Aim) < 0.001f)
		return;

	const float CurAngle = angle(m_Direction);
	const float Diff = std::remainder(angle(Aim) - CurAngle, 2.0f * pi);
	const float Step = Diff < -TurnSpeed ? -TurnSpeed : (Diff > TurnSpeed ? TurnSpeed : Diff);
	m_Direction = direction(CurAngle + Step);
}

void CGunProjectile::KillCosmetic(vec2 Pos)
{
	m_CosmeticDead = true;
	m_CosmeticDeathPos = Pos;
	m_CosmeticDeathTick = Server()->Tick();

	if(m_VanillaDead && !CubeShrinking())
		Reset();
}

bool CGunProjectile::CubeShrinking()
{
	return m_GunType == EGunType::Cube && m_CosmeticDead && Server()->Tick() - m_CosmeticDeathTick < CubeShrinkTicks;
}

void CGunProjectile::Tick()
{
	if(m_MarkedForDestroy)
		return;

	CCharacter *pOwnerChar = GetCharacter();
	CPlayer *pOwner = GetPlayer();

	TickVanillaPhantom();
	if(!pOwner)
	{
		Reset();
		return;
	}
	if(m_CosmeticDead)
	{
		if(m_VanillaDead && !CubeShrinking())
			Reset();
		return;
	}

	if(m_GunType == EGunType::Sway || m_GunType == EGunType::Control)
	{
		if(m_GunType == EGunType::Sway)
			TickSway();
		else
			TickControl();

		m_Pos += m_Direction * (GunSpeed() * 0.7f / (float)Server()->TickSpeed());
		m_StartTick = Server()->Tick();
	}

	float Pt = (Server()->Tick() - m_StartTick - 1) / (float)Server()->TickSpeed();
	float Ct = (Server()->Tick() - m_StartTick) / (float)Server()->TickSpeed();
	vec2 PrevPos = RealPos(Pt);
	vec2 CurPos = RealPos(Ct);
	vec2 ColPos;
	vec2 NewPos;
	int Collide = Collision()->IntersectLine(PrevPos, CurPos, &ColPos, &NewPos);

	CCharacter *pTargetChr = nullptr;
	if(pOwnerChar && !pOwnerChar->GrenadeHitDisabled())
		pTargetChr = GameServer()->m_World.IntersectCharacter(PrevPos, ColPos, 6.0f, ColPos, pOwnerChar, m_Owner);

	if((pTargetChr && pTargetChr->Core()->m_Passive) || (pOwnerChar && pOwnerChar->Core()->m_Passive))
		pTargetChr = nullptr;
	if(pTargetChr && !pTargetChr->Core()->m_Hittable)
		pTargetChr = nullptr;

	bool GLClipped = GameLayerClipped(CurPos) && (!pOwner || !pOwner->m_IgnoreGamelayer);

	if(m_LifeSpan > -1)
		m_LifeSpan--;

	if(m_LifeSpan == -1)
	{
		KillCosmetic(CurPos);
		return;
	}

	const bool IsWeaponCollide = pTargetChr && pTargetChr->IsAlive() && !pTargetChr->CanCollide(m_Owner);

	const EWallBehavior &Behavior = WallBehavior();

	if((pTargetChr || Collide || GLClipped) && !IsWeaponCollide)
	{
		if(pTargetChr && !m_CosmeticOnly)
			pTargetChr->TakeDamage(vec2(0, 0), 0, m_Owner, WEAPON_GUN);

		// Telegun, cosmetic bullets shot before it got enabled don't teleport
		if(!GLClipped && !m_CosmeticOnly && pOwnerChar && pOwnerChar->HasTelegunGun() && m_GunType == EGunType::None && !m_PhaseGun)
		{
			int MapIdx = Collision()->GetPureMapIndex(pTargetChr ? pTargetChr->m_Pos : ColPos);
			int TileFIndex = Collision()->GetFrontTileIndex(MapIdx);
			bool IsSwitchTeleGun = Collision()->GetSwitchType(MapIdx) == TILE_ALLOW_TELE_GUN;
			bool IsBlueSwitchTeleGun = Collision()->GetSwitchType(MapIdx) == TILE_ALLOW_BLUE_TELE_GUN;

			if(IsSwitchTeleGun || IsBlueSwitchTeleGun)
			{
				int Delay = Collision()->GetSwitchDelay(MapIdx);
				if(Delay == 2 || Delay == 3)
					IsSwitchTeleGun = IsBlueSwitchTeleGun = false;
			}

			if(TileFIndex == TILE_ALLOW_TELE_GUN || TileFIndex == TILE_ALLOW_BLUE_TELE_GUN || IsSwitchTeleGun || IsBlueSwitchTeleGun || pTargetChr)
			{
				bool Found;
				vec2 PossiblePos;

				if(!Collide)
					Found = GetNearestAirPosPlayer(pTargetChr ? pTargetChr->m_Pos : ColPos, &PossiblePos);
				else
					Found = GetNearestAirPos(NewPos, CurPos, &PossiblePos);

				if(Found)
				{
					pOwnerChar->m_TeleGunPos = PossiblePos;
					pOwnerChar->m_TeleGunTeleport = true;
					pOwnerChar->m_IsBlueTeleGunTeleport = TileFIndex == TILE_ALLOW_BLUE_TELE_GUN || IsBlueSwitchTeleGun;
				}
			}
		}

		bool WallOnly = Collide && !pTargetChr;

		if(WallOnly && Behavior == EWallBehavior::Bounce)
		{
			vec2 Vel = CurPos - PrevPos;
			const float MaxStep = 16.0f;
			if(length(Vel) > MaxStep)
				Vel = normalize(Vel) * MaxStep;

			m_StartTick = Server()->Tick();
			m_Pos = NewPos;
			Collision()->MovePoint(&m_Pos, &Vel, 1.0f, nullptr);
			if(length_squared(Vel) > 0.0f)
				m_Direction = normalize(Vel);
			return;
		}

		if(WallOnly && Behavior == EWallBehavior::Phase)
		{
			m_Phasing = true;
			if(m_GunType == EGunType::Spooky && m_DeathEffectTick <= Server()->Tick())
			{
				// This calculates a position for CreateDeath which will not splatter all over
				// The death effect will be contained inside the solid block and not spill out
				const vec2 IdxPos = vec2(round_to_int(ColPos.x) / 32 * 32.0f + 16, round_to_int(ColPos.y) / 32 * 32.0f + 16);
				constexpr float DeadZone = 14.8f;
				vec2 DeathPos = vec2(IdxPos.x - std::clamp((IdxPos.x - ColPos.x), -DeadZone, DeadZone), IdxPos.y - std::clamp((IdxPos.y - CurPos.y), -DeadZone, DeadZone));

				GameServer()->CreateDeath(DeathPos, m_Owner, m_MaskGun);

				m_DeathEffectTick = Server()->Tick() + Server()->TickSpeed() * 0.16f;
			}

			return;
		}

		vec2 Direction = normalize(NewPos - PrevPos);
		if(Direction == vec2(0, 0))
			Direction = m_Direction;

		int EmoteType = -1;

		if(pTargetChr)
		{
			if(m_EmoteGun)
				EmoteType = m_EmoteGun - 1;
			else if(m_GunType == EGunType::Spooky)
				EmoteType = EMOTICON_GHOST;

			const int TargetId = pTargetChr->GetPlayer()->GetCid();
			if(EmoteType != -1)
			{
				for(int i = 0; i < MAX_CLIENTS; i++)
				{
					if(m_MaskGun.test(i))
					{
						GameServer()->SendEmote(TargetId, EmoteType, i);
					}
				}
			}
		}

		// Each audience gets its impact effect when the projectile it sees hits.
		EmitHitEffect(pTargetChr != nullptr, NewPos, CurPos, Direction, m_MaskGun);
		KillCosmetic(NewPos);
		return;
	}

	if(!Collide && Behavior == EWallBehavior::Phase && m_Phasing && m_GunType == EGunType::Spooky)
	{
		m_WallBehavior = EWallBehavior::Die;
	}

	m_Phasing = false;

	int x = Collision()->GetIndex(PrevPos, CurPos);
	int z;
	if(g_Config.m_SvOldTeleportWeapons)
		z = Collision()->IsTeleport(x);
	else
		z = Collision()->IsTeleportWeapon(x);
	if(z && !Collision()->TeleOuts(z - 1).empty())
	{
		int TeleOut = GameServer()->m_World.m_Core.RandomOr0(Collision()->TeleOuts(z - 1).size());
		m_Pos = Collision()->TeleOuts(z - 1)[TeleOut];
		m_StartTick = Server()->Tick();
	}
}

void CGunProjectile::SnapCube(int SnappingClient)
{
	float Size = CubeHalfSize;
	vec2 Center;
	if(m_CosmeticDead)
	{
		if(!CubeShrinking())
			return;

		const float Progress = (Server()->Tick() - m_CosmeticDeathTick) / (float)CubeShrinkTicks;
		Size *= 1.0f - Progress * Progress * (3.0f - 2.0f * Progress);
		Center = m_CosmeticDeathPos;
	}
	else
		Center = RealPos((Server()->Tick() - m_StartTick) / (float)Server()->TickSpeed());

	if(NetworkClipped(SnappingClient, Center))
		return;

	const vec3 Angles = m_CubeAngles + m_CubeSpin * (float)(Server()->Tick() - m_SpawnTick);
	const vec2 RotX = direction(Angles.x);
	const vec2 RotY = direction(Angles.y);
	const vec2 RotZ = direction(Angles.z);

	static constexpr int CORNERS[8][3] = {
		{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
		{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
	static constexpr int EDGES[NUM_CUBE_EDGES][2] = {
		{0, 1}, {1, 2}, {2, 3}, {3, 0},
		{4, 5}, {5, 6}, {6, 7}, {7, 4},
		{0, 4}, {1, 5}, {2, 6}, {3, 7}};

	vec2 aCorners[8];
	float aDepths[8];
	for(int i = 0; i < 8; i++)
	{
		vec3 P = vec3(CORNERS[i][0], CORNERS[i][1], CORNERS[i][2]) * Size;
		P = vec3(P.x, P.y * RotX.x - P.z * RotX.y, P.y * RotX.y + P.z * RotX.x);
		P = vec3(P.x * RotY.x + P.z * RotY.y, P.y, P.z * RotY.x - P.x * RotY.y);
		P = vec3(P.x * RotZ.x - P.y * RotZ.y, P.x * RotZ.y + P.y * RotZ.x, P.z);

		const vec2 Corner = Center + vec2(P.x, P.y) * (CubeViewDistance / (CubeViewDistance - P.z));
		aCorners[i] = vec2(round_to_int(Corner.x), round_to_int(Corner.y));
		aDepths[i] = P.z;
	}

	std::array<int, NUM_CUBE_EDGES> aOrder;
	for(int i = 0; i < NUM_CUBE_EDGES; i++)
		aOrder[i] = i;
	std::sort(aOrder.begin(), aOrder.end(), [&](int a, int b) {
		return aDepths[EDGES[a][0]] + aDepths[EDGES[a][1]] < aDepths[EDGES[b][0]] + aDepths[EDGES[b][1]];
	});

	// Cosmetic lasers interpolate by id, which breaks when ids move between edges
	const CSnapContext Context(Server()->GetClientVersion(SnappingClient), Server()->IsSixup(SnappingClient), SnappingClient);
	for(int i = 0; i < NUM_CUBE_EDGES; i++)
	{
		if(!m_aCubeIds[i].has_value())
			continue;
		const int *pEdge = EDGES[aOrder[i]];
		GameServer()->SnapLaserObject(Context, m_aCubeIds[i].value(), aCorners[pEdge[1]], aCorners[pEdge[0]], Server()->Tick(), m_Owner, LASERTYPE_RIFLE, -1, -1, LASERFLAG_NO_PREDICT);
	}
}

void CGunProjectile::SnapCosmeticBullet(int SnappingClient)
{
	if(m_GunType == EGunType::Cube)
	{
		SnapCube(SnappingClient);
		return;
	}

	if(m_CosmeticDead)
		return;

	const int Ct = Server()->Tick() - m_StartTick;
	const float Time = Ct / (float)Server()->TickSpeed();
	vec2 SnapPos = RealPos(Time);

	if(NetworkClipped(SnappingClient, SnapPos))
		return;

	const int Owner = m_Owner;

	switch(m_GunType)
	{

	case EGunType::Heart:
	case EGunType::Mixed:
	{
		int Type = POWERUP_HEALTH;
		if(m_GunType == EGunType::Mixed)
			Type = m_MixedShield;

		SnapCosmeticPickupPos(SnappingClient, GetId().value(), PICKUPFLAG_NO_PREDICT, Owner, SnapPos, Type, 0, 0, -1, 0);
		return;
	}

	case EGunType::Laser:
	{
		float Pt = (Server()->Tick() - m_StartTick - 1.5f) / (float)Server()->TickSpeed();
		vec2 PrevSnapPos = RealPos(Pt);

		bool Supports = SnappingClient != SERVER_DEMO_CLIENT && GameServer()->m_apPlayers[SnappingClient]->m_SupportsCosmeticSnaps;
		if(Supports)
		{
			SnapCosmeticLaserPos(SnappingClient, GetId().value(), Owner, SnapPos, PrevSnapPos, 0, LASERTYPE_DOOR, -1, COSMETIC_LASER_FLAG_FROM_HEAD | COSMETIC_LASER_FLAG_TO_HEAD);
		}
		else
		{
			if(!m_ExtraId.has_value())
			{
				SnapCosmeticLaserPos(SnappingClient, GetId().value(), Owner, PrevSnapPos, SnapPos, 0, LASERTYPE_DOOR, -1, 0);
				return;
			}
			std::array<int, 2> LaserIds = {m_ExtraId.value(), GetId().value()};
			if(LaserIds[0] > LaserIds[1])
				std::swap(LaserIds[0], LaserIds[1]);

			SnapCosmeticLaserPos(SnappingClient, LaserIds[0], Owner, PrevSnapPos, SnapPos, 0, LASERTYPE_DOOR, -1, 0);
			SnapCosmeticLaserPos(SnappingClient, LaserIds[1], Owner, SnapPos, SnapPos, 0, LASERTYPE_DOOR, -1, 0);
		}
		return;
	}

	case EGunType::Snowflake:
	{
		SnapCosmeticLaserPos(SnappingClient, GetId().value(), Owner, SnapPos, SnapPos, 0, LASERTYPE_FREEZE, -1, COSMETIC_LASER_FLAG_FROM_HEAD);
		return;
	}

	case EGunType::Intertwine:
	{
		const vec2 Direction = RealDirection(Time);
		auto GetIntertwineOffset = [](float T, float Phase, vec2 Dir) -> vec2 {
			float Amplitude = 20.0f;
			float Frequency = 0.5f;

			vec2 PerpDir = vec2(-Dir.y, Dir.x);
			return PerpDir * Amplitude * std::sin(Frequency * T + Phase);
		};

		SnapGunProjectile(GetId().value(), SnappingClient, m_Owner, SnapPos + GetIntertwineOffset(Ct, 0, Direction), Direction);
		if(m_ExtraId.has_value())
			SnapGunProjectile(m_ExtraId.value(), SnappingClient, m_Owner, SnapPos + GetIntertwineOffset(Ct, pi, Direction), Direction);
		return;
	}

	case EGunType::Sway:
	case EGunType::Control:
	{
		SnapGunProjectile(GetId().value(), SnappingClient, m_Owner, SnapPos, m_Direction);
		return;
	}

	case EGunType::Spooky:
	{
		SnapCosmeticLaserPos(SnappingClient, GetId().value(), Owner, SnapPos, SnapPos, 0, LASERTYPE_RIFLE, -1, COSMETIC_LASER_FLAG_FROM_HEAD);
		return;
	}

	default:
		break;
	}

	SnapProjectileNetObj(SnappingClient);
}

void CGunProjectile::SnapVanillaBullet(int SnappingClient)
{
	// The vanilla bullet dies where a plain bullet would; stop drawing it after that.
	if(m_VanillaDead)
		return;

	SnapProjectileNetObj(SnappingClient);
}

void CGunProjectile::SnapProjectileNetObj(int SnappingClient)
{
	vec2 SnapPos = VanillaPos(Server()->Tick());
	if(NetworkClipped(SnappingClient, SnapPos))
		return;

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const int Id = GetId().value();

	const int MaxPos = 0x7fffffff / 100;
	bool LegacyCompatible = !(absolute((int)m_SpawnPos.y) + 1 >= MaxPos || absolute((int)m_SpawnPos.x) + 1 >= MaxPos);

	int Owner = m_Owner;
	if(!TranslateOwner(SnappingClient, &Owner))
		Owner = -1;

	if(Ver >= VERSION_DDNET_ENTITY_NETOBJS)
	{
		CNetObj_DDNetProjectile Proj = {};
		Proj.m_X = round_to_int(m_SpawnPos.x * 100.0f);
		Proj.m_Y = round_to_int(m_SpawnPos.y * 100.0f);
		Proj.m_VelX = round_to_int(m_MouseTarget.x);
		Proj.m_VelY = round_to_int(m_MouseTarget.y);
		Proj.m_Type = WEAPON_GUN;
		Proj.m_StartTick = m_SpawnTick;
		Proj.m_Owner = Owner;
		Proj.m_SwitchNumber = 0;
		Proj.m_TuneZone = m_TuneZone;
		Proj.m_Flags = PROJECTILEFLAG_NORMALIZE_VEL;
		Server()->SnapNewItem(Id, Proj);
	}
	else if(Ver >= VERSION_DDNET_ANTIPING_PROJECTILE && LegacyCompatible)
	{
		float Angle = -std::atan2(m_SpawnDir.x, m_SpawnDir.y);
		int Data = (absolute(Owner) & 255) << 0;
		if(Owner < 0)
			Data |= LEGACYPROJECTILEFLAG_NO_OWNER;
		Data |= LEGACYPROJECTILEFLAG_IS_DDNET;

		CNetObj_DDRaceProjectile Proj = {};
		Proj.m_X = (int)(m_SpawnPos.x * 100.0f);
		Proj.m_Y = (int)(m_SpawnPos.y * 100.0f);
		Proj.m_Angle = (int)(Angle * 1000000.0f);
		Proj.m_Data = Data;
		Proj.m_StartTick = m_SpawnTick;
		Proj.m_Type = WEAPON_GUN;

		if(Ver >= VERSION_DDNET_MSG_LEGACY)
		{
			Server()->SnapNewItem(Id, Proj);
		}
		else
		{
			CNetObj_Projectile Projectile = {};
			static_assert(sizeof(Proj) == sizeof(Projectile));
			mem_copy(&Projectile, &Proj, sizeof(Projectile));
			Server()->SnapNewItem(Id, Projectile);
		}
	}
	else
	{
		CNetObj_Projectile Proj = {};
		Proj.m_X = (int)m_SpawnPos.x;
		Proj.m_Y = (int)m_SpawnPos.y;
		Proj.m_VelX = (int)(m_SpawnDir.x * 100.0f);
		Proj.m_VelY = (int)(m_SpawnDir.y * 100.0f);
		Proj.m_StartTick = m_SpawnTick;
		Proj.m_Type = WEAPON_GUN;
		Server()->SnapNewItem(Id, Proj);
	}
}

void CGunProjectile::SnapGunProjectile(int SnapId, int SnappingClient, int Owner, vec2 Pos, vec2 Dir)
{
	if(NetworkClipped(SnappingClient, Pos))
		return;

	const int Id = SnapId;

	const int StartTick = Server()->Tick() - 1;

	if(length(Dir) > 0.00001f)
		Dir = normalize(Dir);

	bool Supports = SnappingClient != SERVER_DEMO_CLIENT && GameServer()->m_apPlayers[SnappingClient]->m_SupportsCosmeticSnaps;
	if(Supports)
	{
		int Rotation = round_to_int(angle(Dir) * 180.0f / pi);
		Rotation = ((Rotation % 360) + 360) % 360;

		int CosmeticOwner = m_Owner;
		if(!TranslateOwner(SnappingClient, &CosmeticOwner))
			return;

		CNetObj_CosmeticProjectile Projectile = {};
		Projectile.m_X = (int)Pos.x;
		Projectile.m_Y = (int)Pos.y;
		Projectile.m_Type = WEAPON_GUN;
		Projectile.m_Owner = CosmeticOwner;
		Projectile.m_Alpha = -1;
		Projectile.m_Rotation = Rotation;
		Projectile.m_Flags = 0;
		Server()->SnapNewItem(Id, Projectile);
		return;
	}

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const float Factor = SpeedFactor();
	const int MaxPos = 0x7fffffff / 100;
	bool LegacyCompatible = !(absolute((int)Pos.y) + 1 >= MaxPos || absolute((int)Pos.x) + 1 >= MaxPos);

	if(Ver >= VERSION_DDNET_ENTITY_NETOBJS)
	{
		CNetObj_DDNetProjectile Proj = {};
		Proj.m_X = round_to_int(Pos.x * 100.0f);
		Proj.m_Y = round_to_int(Pos.y * 100.0f);
		Proj.m_VelX = round_to_int(Dir.x * Factor * 1e6f);
		Proj.m_VelY = round_to_int(Dir.y * Factor * 1e6f);
		Proj.m_Type = WEAPON_GUN;
		Proj.m_StartTick = StartTick;
		Proj.m_Owner = -1;
		Proj.m_SwitchNumber = 0;
		Proj.m_TuneZone = m_TuneZone;
		Proj.m_Flags = 0;
		Server()->SnapNewItem(Id, Proj);
	}
	else if(Ver >= VERSION_DDNET_ANTIPING_PROJECTILE && LegacyCompatible)
	{
		float Angle = -std::atan2(Dir.x, Dir.y);
		int Data = LEGACYPROJECTILEFLAG_IS_DDNET | LEGACYPROJECTILEFLAG_NO_OWNER;

		CNetObj_DDRaceProjectile Proj = {};
		Proj.m_X = (int)(Pos.x * 100.0f);
		Proj.m_Y = (int)(Pos.y * 100.0f);
		Proj.m_Angle = (int)(Angle * 1000000.0f);
		Proj.m_Data = Data;
		Proj.m_StartTick = StartTick;
		Proj.m_Type = WEAPON_GUN;

		if(Ver >= VERSION_DDNET_MSG_LEGACY)
		{
			Server()->SnapNewItem(Id, Proj);
		}
		else
		{
			CNetObj_Projectile Projectile = {};
			static_assert(sizeof(Proj) == sizeof(Projectile));
			mem_copy(&Projectile, &Proj, sizeof(Projectile));
			Server()->SnapNewItem(Id, Projectile);
		}
	}
	else
	{
		CNetObj_Projectile Proj = {};
		Proj.m_X = (int)Pos.x;
		Proj.m_Y = (int)Pos.y;
		Proj.m_VelX = (int)(Dir.x * Factor * 100.0f);
		Proj.m_VelY = (int)(Dir.y * Factor * 100.0f);
		Proj.m_StartTick = StartTick;
		Proj.m_Type = WEAPON_GUN;
		Server()->SnapNewItem(Id, Proj);
	}
}

void CGunProjectile::Snap(int SnappingClient)
{
	if(!GetId().has_value())
		return;
	if(!CanSnapEntityNoChar(SnappingClient))
		return;

	bool SeesCosmetic = SnappingClient == SERVER_DEMO_CLIENT;
	if(!SeesCosmetic)
	{
		CPlayer *pSnapPl = GameServer()->m_apPlayers[SnappingClient];
		SeesCosmetic = pSnapPl && pSnapPl->ShowsCosmetic(EItemType::Gun, m_Owner);
	}

	if(SeesCosmetic)
		SnapCosmeticBullet(SnappingClient);
	else
		SnapVanillaBullet(SnappingClient);
}

void CGunProjectile::SwapClients(int Client1, int Client2)
{
	m_Owner = m_Owner == Client1 ? Client2 : (m_Owner == Client2 ? Client1 : m_Owner);
}
