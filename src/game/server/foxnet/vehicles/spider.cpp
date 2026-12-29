// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#include "spider.h"

#include <base/math.h>
#include <base/vmath.h>

#include <engine/server.h>
#include <engine/shared/config.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/entity.h>
#include <game/server/foxnet/components/zones/zonemanager.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

static constexpr float BASE_RIDE_HEIGHT = 38.0f;
static constexpr float MAX_LEAD = 90.0f;

static constexpr int JUMP_COOLDOWN = 8;
static constexpr int PULL_COOLDOWN = 10;

// per side, from the innermost to the outermost leg
static constexpr float LEG_ANGLES[] = {20.0f, 42.0f, 60.0f, 85.0f};
static constexpr float LEG_LENGTHS[] = {62.0f, 80.0f, 96.0f, 108.0f};
static constexpr int STEP_TICKS = 5;
static constexpr float STEP_HEIGHT = 14.0f;

// Points right on floors, up on right walls, left on ceilings and down on left walls
static vec2 Tangent(vec2 Normal)
{
	return vec2(-Normal.y, Normal.x);
}

static int CrawlDirection(int Direction, vec2 Normal)
{
	return Normal.y > 0.5f ? -Direction : Direction;
}

static float LegSide(int Leg)
{
	return Leg % 2 == 0 ? 1.0f : -1.0f;
}

static int LegGroup(int Leg)
{
	return (Leg / 2 + Leg) % 2;
}

CGameContext *CVSpider::GameServer() const { return m_pCharacter->GameServer(); }
IServer *CVSpider::Server() const { return GameServer()->Server(); }

void CVSpider::OnSpawn(CCharacter *pChr)
{
	m_pCharacter = pChr;
	m_Active = false;
}

void CVSpider::OnPlayerDeath()
{
	SetActive(false);
}

void CVSpider::FreeIds()
{
	for(auto &Id : m_aIds)
	{
		if(Id.has_value())
			Server()->SnapFreeId(Id.value());
		Id.reset();
	}
}

void CVSpider::SetActive(bool Active)
{
	if(m_Active == Active)
		return;

	if(!Active)
	{
		m_Active = false;
		FreeIds();
		m_pCharacter->ResetTunes(ETuneSource::Spider);
		return;
	}

	for(auto &Id : m_aIds)
	{
		Id = Server()->SnapNewId();
		if(!Id.has_value())
		{
			FreeIds();
			return;
		}
	}

	for(const auto pParam : {
		    &CTuningParams::m_Gravity,
		    &CTuningParams::m_GroundControlSpeed,
		    &CTuningParams::m_GroundControlAccel,
		    &CTuningParams::m_GroundJumpImpulse,
		    &CTuningParams::m_AirControlSpeed,
		    &CTuningParams::m_AirControlAccel,
		    &CTuningParams::m_AirJumpImpulse,
	    })
		m_pCharacter->SetTune(ETuneSource::Spider, pParam, 0.0f);
	m_pCharacter->SetTune(ETuneSource::Spider, &CTuningParams::m_GroundFriction, 1.0f);
	m_pCharacter->SetTune(ETuneSource::Spider, &CTuningParams::m_AirFriction, 1.0f);

	m_Input = {};
	m_LastJump = 1; // a jump held while entering is not a new one
	m_GripCooldown = 0;
	m_LastPos = m_pCharacter->Core()->m_Pos;
	m_LastVel = m_pCharacter->Core()->m_Vel;
	m_Up = m_Normal = vec2(0, -1);
	Release(0);
	ResetLegs();

	m_Active = true;
}

float CVSpider::Scale() const
{
	return g_Config.m_SvSpiderSize / 100.0f;
}

float CVSpider::RideHeight() const
{
	// the tee itself does not shrink
	return std::max(16.0f, g_Config.m_SvSpiderHeight * Scale());
}

int CVSpider::StepTicks() const
{
	return std::clamp(round_to_int(STEP_TICKS * Scale()), 2, STEP_TICKS);
}

bool CVSpider::CanMove() const
{
	if(g_Config.m_SvSpiderDisableFreeze)
		return true;

	const CCharacterCore *pCore = m_pCharacter->Core();
	if(m_pCharacter->m_FreezeTime > 0)
		return false;
	return !pCore->m_LiveFrozen || pCore->m_Super || pCore->m_Invincible;
}

void CVSpider::CollectQuads()
{
	m_vpQuads.clear();

	const int MapIdx = m_pCharacter->MultiMapIdx();
	if(!GameServer()->GlobalTuning(MapIdx)->m_MovingTiles)
		return;

	const vec2 Pos = m_pCharacter->Core()->m_Pos;
	const float Reach = LegLength(NUM_LEGS - 1) + MAX_LEAD;
	const vec2 Min = Pos - vec2(Reach, Reach);
	const vec2 Max = Pos + vec2(Reach, Reach);

	const CCollision *pCollision = m_pCharacter->Collision();
	pCollision->QueryQuads(Min, Max, m_vQuadIds);
	for(int QuadId : m_vQuadIds)
		m_vpQuads.push_back(pCollision->Quad(QuadId));

	if(CQuadZone *pZone = GameServer()->m_ZoneManager.FindZoneByMapIndex(EZoneType::StopA, MapIdx))
	{
		pZone->QueryQuads(Min, Max, m_vQuadIds);
		for(int QuadId : m_vQuadIds)
			m_vpQuads.push_back(&pZone->Quads()[QuadId]);
	}
}

void CVSpider::CollectSurfaces(float Reach)
{
	m_vSurfaces.clear();

	const vec2 Pos = m_pCharacter->Core()->m_Pos;
	const CCollision *pCollision = m_pCharacter->Collision();

	const auto Add = [&](vec2 Point, vec2 Motion) {
		const float Distance = distance(Pos, Point);
		if(Distance > 0.01f && Distance <= Reach)
			m_vSurfaces.push_back({Distance, (Pos - Point) / Distance, Motion});
	};

	const auto SolidTile = [&](int x, int y) {
		const int Tile = pCollision->GetTile(x * 32 + 16, y * 32 + 16);
		return Tile == TILE_SOLID || Tile == TILE_NOHOOK;
	};

	const int BodyX = (int)std::floor(Pos.x / 32.0f);
	const int BodyY = (int)std::floor(Pos.y / 32.0f);
	const int Range = (int)std::ceil(Reach / 32.0f);
	for(int y = BodyY - Range; y <= BodyY + Range; y++)
	{
		for(int x = BodyX - Range; x <= BodyX + Range; x++)
		{
			if(!SolidTile(x, y))
				continue;
			// faces covered by a neighbour are not part of the surface
			if(x != BodyX && SolidTile(x + (x < BodyX ? 1 : -1), y))
				continue;
			if(y != BodyY && SolidTile(x, y + (y < BodyY ? 1 : -1)))
				continue;
			Add(vec2(std::clamp(Pos.x, x * 32.0f, x * 32.0f + 32.0f), std::clamp(Pos.y, y * 32.0f, y * 32.0f + 32.0f)), vec2(0, 0));
		}
	}

	for(const CQuadData *pQuad : m_vpQuads)
	{
		const vec2 aPoints[4] = {pQuad->m_aPoints[0], pQuad->m_aPoints[1], pQuad->m_aPoints[2], pQuad->m_aPoints[3]};
		if(!pQuad->AabbIntersects(Pos, vec2(Reach, Reach)) || InsideQuadrilateral(Pos, aPoints))
			continue;

		vec2 Closest = aPoints[0];
		for(int i = 0; i < 4; i++)
		{
			vec2 Point;
			if(closest_point_on_line(aPoints[i], aPoints[(i + 1) % 4], Pos, Point) && distance(Pos, Point) < distance(Pos, Closest))
				Closest = Point;
		}
		Add(Closest, pQuad->MotionAt(Closest));
	}
}

const CVSpider::CSurface *CVSpider::CurrentSurface() const
{
	const vec2 Pos = m_pCharacter->Core()->m_Pos;
	const vec2 Heading = Tangent(m_Normal) * m_CrawlDir;

	const CSurface *pBest = nullptr;
	float BestScore = std::numeric_limits<float>::max();
	for(const CSurface &Surface : m_vSurfaces)
	{
		const float Same = dot(Surface.m_Normal, m_Normal);
		if(Same < 0.7f)
		{
			// never flip to the other side of a tunnel, and only turn a corner that leads somewhere
			if(Same < -0.5f)
				continue;
			const vec2 Next = Pos + Tangent(Surface.m_Normal) * m_CrawlDir * 6.0f;
			if(m_CrawlDir != 0 && m_pCharacter->Collision()->TestBox(Next, CCharacterCore::PhysicalSizeVec2()))
				continue;
		}

		// stay on the same side, but prefer whatever is being walked into
		const float Into = std::max(0.0f, -dot(Surface.m_Normal, Heading));
		const bool Touching = Surface.m_Distance < CCharacterCore::PhysicalSize() / 2.0f + 4.0f;
		const float Score = Surface.m_Distance - Same * 16.0f - Into * (Touching ? 28.0f : 12.0f);
		if(Score < BestScore)
		{
			BestScore = Score;
			pBest = &Surface;
		}
	}
	return pBest;
}

const CVSpider::CSurface *CVSpider::LandingSurface(vec2 Vel, vec2 Push) const
{
	const CSurface *pBest = nullptr;
	for(const CSurface &Surface : m_vSurfaces)
	{
		if(Surface.m_Distance > RideHeight() + 4.0f)
			continue;
		if(dot(Vel - Surface.m_Motion, Surface.m_Normal) > 4.0f || dot(Push, Surface.m_Normal) > 0.5f)
			continue;
		if(!pBest || Surface.m_Distance < pBest->m_Distance)
			pBest = &Surface;
	}
	return pBest;
}

void CVSpider::Grip(const CSurface &Surface)
{
	m_Gripped = true;
	m_Normal = Surface.m_Normal;
	m_SurfaceVel = Surface.m_Motion;
	m_Pull = 0.0f;
	m_LastDirection = m_Input.m_Direction;
	m_CrawlDir = CrawlDirection(m_Input.m_Direction, m_Normal);

	// upside down left and right are swapped, so the legs swap too instead of crossing over
	if(dot(m_Up, m_Normal) < 0.0f)
	{
		for(int i = 0; i < NUM_LEGS; i += 2)
		{
			std::swap(m_aLegs[i], m_aLegs[i + 1]);
			std::swap(m_aIds[i * 2], m_aIds[i * 2 + 2]);
			std::swap(m_aIds[i * 2 + 1], m_aIds[i * 2 + 3]);
		}
	}
	m_Up = m_Normal;
}

void CVSpider::Release(int Cooldown)
{
	m_Gripped = false;
	m_GripCooldown = Cooldown;
	m_SurfaceVel = vec2(0, 0);
	m_Pull = 0.0f;
	m_CrawlDir = 0;
}

bool CVSpider::HandleJump(vec2 &Vel)
{
	const bool Pressed = m_Input.m_Jump && !m_LastJump;
	m_LastJump = m_Input.m_Jump;
	if(!Pressed)
		return false;

	const CCharacterCore *pCore = m_pCharacter->Core();
	const CTuningParams *pTuning = m_pCharacter->GetTuning(m_pCharacter->GetOverriddenTuneZone());

	if(m_Gripped)
	{
		if(pCore->m_Jumps == 0)
			return false;
		const vec2 Along = Tangent(m_Normal);
		Vel = m_SurfaceVel + Along * dot(Vel - m_SurfaceVel, Along) + m_Normal * (float)pTuning->m_GroundJumpImpulse;
		m_pCharacter->SetJumpState(pCore->m_Jumps > 1 ? 1 : 3, 0);
		Release(JUMP_COOLDOWN);
	}
	else
	{
		if(pCore->m_Jumped & 2)
			return false;
		Vel.y = -pTuning->m_AirJumpImpulse;
		m_pCharacter->SetJumpState(3, pCore->m_JumpedTotal + 1);
	}

	GameServer()->CreateSound(m_pCharacter->m_Pos, SOUND_PLAYER_JUMP, m_pCharacter->TeamMask());
	return true;
}

void CVSpider::MoveGripped(const CSurface &Surface, vec2 Vel)
{
	const vec2 Rel = Vel - m_SurfaceVel;
	float Along = dot(Rel, Tangent(m_Normal));
	float Away = dot(Surface.m_Normal, m_Normal) < 0.7f ? 0.0f : dot(Rel, m_Normal);

	const float MaxSpeed = g_Config.m_SvSpiderSpeed;
	if(m_CrawlDir != 0)
		Along = SaturatedAdd(-MaxSpeed, MaxSpeed, Along, m_CrawlDir * 2.0f);
	else
		Along *= 0.5f;

	const float Error = RideHeight() - Surface.m_Distance;
	const float Target = absolute(Error) < 1.0f ? 0.0f : std::clamp(Error * 0.3f, -8.0f, 8.0f);
	Away += (Target - Away) * 0.5f;

	m_Normal = Surface.m_Normal;
	m_SurfaceVel = Surface.m_Motion;
	m_pCharacter->SetVelocity(m_SurfaceVel + Tangent(m_Normal) * Along + m_Normal * Away);
}

void CVSpider::MoveAirborne(vec2 Vel)
{
	const CTuningParams *pTuning = m_pCharacter->GetTuning(m_pCharacter->GetOverriddenTuneZone());
	const bool Grounded = m_pCharacter->IsGrounded();

	Vel.y += pTuning->m_Gravity;

	const float MaxSpeed = Grounded ? pTuning->m_GroundControlSpeed : pTuning->m_AirControlSpeed;
	const float Accel = Grounded ? pTuning->m_GroundControlAccel : pTuning->m_AirControlAccel;
	if(m_Input.m_Direction != 0)
		Vel.x = SaturatedAdd(-MaxSpeed, MaxSpeed, Vel.x, m_Input.m_Direction * Accel);
	else
		Vel.x *= Grounded ? pTuning->m_GroundFriction : pTuning->m_AirFriction;

	m_pCharacter->SetVelocity(Vel);
}

void CVSpider::HandleMovement()
{
	const CCharacterCore *pCore = m_pCharacter->Core();
	vec2 Vel = pCore->m_Vel;

	if(!CanMove())
	{
		if(m_Gripped)
			Release(0);
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
	}

	if(m_GripCooldown > 0)
		m_GripCooldown--;

	if(!HandleJump(Vel) && CanMove())
	{
		if(m_Gripped)
		{
			// hooks and hits pulling away from the surface tear the legs off
			const float LastAway = std::max(0.0f, dot(m_LastVel, m_Normal));
			m_Pull = std::max(0.0f, m_Pull * 0.8f + dot(Vel, m_Normal) - LastAway);

			const bool OwnHook = pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() == -1;
			if(m_Pull > (OwnHook ? 3.0f : (float)g_Config.m_SvSpiderGrip))
				Release(PULL_COOLDOWN);
		}
		else if(m_GripCooldown == 0)
		{
			if(const CSurface *pSurface = LandingSurface(Vel, Vel - m_LastVel))
				Grip(*pSurface);
		}
	}

	if(m_Gripped)
	{
		if(m_Input.m_Direction != m_LastDirection)
			m_CrawlDir = CrawlDirection(m_Input.m_Direction, m_Normal);
		m_LastDirection = m_Input.m_Direction;

		if(const CSurface *pSurface = CurrentSurface())
		{
			if(pCore->m_Jumped != 0)
				m_pCharacter->SetJumpState(0, 0);
			MoveGripped(*pSurface, Vel);
		}
		else
			Release(0);
	}

	if(!m_Gripped)
		MoveAirborne(Vel);

	m_LastVel = pCore->m_Vel;
}

bool CVSpider::RayCast(vec2 From, vec2 To, vec2 *pHit) const
{
	bool Hit = m_pCharacter->Collision()->IntersectLine(From, To, nullptr, pHit) != 0;
	if(!Hit)
		*pHit = To;

	// QStopa quads are not part of the collision
	for(const CQuadData *pQuad : m_vpQuads)
	{
		for(int i = 0; i < 4; i++)
		{
			const vec2 A = pQuad->m_aPoints[i];
			const vec2 Edge = pQuad->m_aPoints[(i + 1) % 4] - A;
			const vec2 Ray = *pHit - From;
			const float Cross = Ray.x * Edge.y - Ray.y * Edge.x;
			if(absolute(Cross) < 0.001f)
				continue;
			const vec2 Offset = A - From;
			const float RayAmount = (Offset.x * Edge.y - Offset.y * Edge.x) / Cross;
			const float EdgeAmount = (Offset.x * Ray.y - Offset.y * Ray.x) / Cross;
			if(RayAmount < 0.0f || RayAmount > 1.0f || EdgeAmount < 0.0f || EdgeAmount > 1.0f)
				continue;
			*pHit = From + Ray * RayAmount;
			Hit = true;
		}
	}
	return Hit;
}

vec2 CVSpider::LegDirection(int Leg) const
{
	const float Angle = LEG_ANGLES[Leg / 2] * pi / 180.0f;
	return Tangent(m_Up) * LegSide(Leg) * std::sin(Angle) - m_Up * std::cos(Angle);
}

float CVSpider::LegLength(int Leg) const
{
	return LEG_LENGTHS[Leg / 2] * Scale() * std::max(1.0f, g_Config.m_SvSpiderHeight / BASE_RIDE_HEIGHT);
}

std::optional<vec2> CVSpider::FindFoothold(int Leg, vec2 Vel) const
{
	const vec2 Pos = m_pCharacter->Core()->m_Pos;

	// aim ahead by the time the step takes plus half of the time the foot stays planted
	vec2 Lead = Vel * (StepTicks() + 2);
	if(length(Lead) > MAX_LEAD)
		Lead = normalize(Lead) * MAX_LEAD;

	vec2 Reach = LegDirection(Leg) * LegLength(Leg) + Lead;

	// swing the leg towards the ground until it finds something to stand on
	const float Side = dot(Reach, Tangent(m_Up)) >= 0.0f ? 1.0f : -1.0f;
	for(int i = 0; i < 14; i++)
	{
		vec2 Hit;
		if(RayCast(Pos, Pos + Reach, &Hit))
			return Hit;
		Reach = RotateVec(Reach, Side * 9.0f * pi / 180.0f);
	}
	return std::nullopt;
}

vec2 CVSpider::KneePos(int Leg, vec2 Hip, vec2 Foot) const
{
	const vec2 Delta = Foot - Hip;
	const float Distance = length(Delta);
	const vec2 Out = m_Up + Tangent(m_Up) * LegSide(Leg) * 0.6f;
	if(Distance < 0.01f)
		return Hip + Out * LegLength(Leg) * 0.5f;

	const float Bone = std::max(LegLength(Leg) * 0.55f, Distance * 0.51f);
	const float Height = std::sqrt(Bone * Bone - Distance * Distance * 0.25f);
	vec2 Side = vec2(-Delta.y, Delta.x) / Distance;
	if(dot(Side, Out) < 0.0f)
		Side = -Side;
	return (Hip + Foot) * 0.5f + Side * Height;
}

void CVSpider::ResetLegs()
{
	for(int i = 0; i < NUM_LEGS; i++)
	{
		m_aLegs[i] = CLeg();
		m_aLegs[i].m_Foot = m_pCharacter->Core()->m_Pos + LegDirection(i) * LegLength(i) * 0.6f;
	}
}

void CVSpider::TurnUp(vec2 Target, float MaxAngle)
{
	const float Angle = std::atan2(m_Up.x * Target.y - m_Up.y * Target.x, dot(m_Up, Target));
	m_Up = normalize(RotateVec(m_Up, std::clamp(Angle, -MaxAngle, MaxAngle)));
}

void CVSpider::UpdateLegs()
{
	const vec2 Pos = m_pCharacter->Core()->m_Pos;
	const vec2 Vel = m_pCharacter->Core()->m_Vel;

	TurnUp(m_Gripped ? m_Normal : vec2(0, -1), 0.4f);

	if(!m_Gripped)
	{
		vec2 Drag = Vel * 1.5f;
		if(length(Drag) > 30.0f)
			Drag = normalize(Drag) * 30.0f;
		for(int i = 0; i < NUM_LEGS; i++)
		{
			CLeg &Leg = m_aLegs[i];
			const vec2 Goal = Pos + LegDirection(i) * LegLength(i) * 0.65f - Drag;
			Leg.m_Foot += Vel;
			Leg.m_Foot += (Goal - Leg.m_Foot) * 0.4f;
			Leg.m_StepTick = 0;
			Leg.m_Attached = false;
		}
		return;
	}

	bool aStepping[2] = {false, false};
	for(int i = 0; i < NUM_LEGS; i++)
		aStepping[LegGroup(i)] |= m_aLegs[i].m_StepTick > 0;

	const vec2 WalkVel = Vel - m_SurfaceVel;
	const float Speed = length(WalkVel);
	const float StepDistance = (Speed > 1.0f ? 26.0f : 14.0f) * Scale();

	for(int i = 0; i < NUM_LEGS; i++)
	{
		CLeg &Leg = m_aLegs[i];

		for(const CQuadData *pQuad : m_vpQuads)
		{
			const vec2 aPoints[4] = {pQuad->m_aPoints[0], pQuad->m_aPoints[1], pQuad->m_aPoints[2], pQuad->m_aPoints[3]};
			const vec2 Stand = Leg.m_StepTick > 0 ? Leg.m_StepTo : Leg.m_Foot;
			if(!pQuad->m_Animated || !Leg.m_Attached || !InsideQuadrilateral(Stand, aPoints, vec2(3, 3)))
				continue;
			const vec2 Motion = pQuad->MotionAt(Stand);
			Leg.m_Foot += Motion;
			Leg.m_StepFrom += Motion;
			Leg.m_StepTo += Motion;
			break;
		}

		if(Leg.m_StepTick == 0)
		{
			const bool Stretched = distance(Leg.m_Foot, Pos) > LegLength(i) * 1.3f;
			const int Group = LegGroup(i);
			if(Leg.m_Attached && !Stretched && aStepping[1 - Group])
				continue;

			const std::optional<vec2> Foothold = FindFoothold(i, WalkVel);
			if(!Foothold.has_value())
			{
				Leg.m_Attached = false;
				Leg.m_Foot += (Pos + LegDirection(i) * LegLength(i) * 0.65f - Leg.m_Foot) * 0.3f;
				continue;
			}
			if(Leg.m_Attached && distance(Leg.m_Foot, Foothold.value()) < StepDistance)
				continue;

			aStepping[Group] = true;
			Leg.m_StepTick = Leg.m_Attached ? 0 : 1; // land a bit faster
			Leg.m_Attached = true;
			Leg.m_StepFrom = Leg.m_Foot;
			Leg.m_StepTo = Foothold.value();
		}

		Leg.m_StepTick++;
		const float Amount = Leg.m_StepTick / (float)StepTicks();
		Leg.m_Foot = mix(Leg.m_StepFrom, Leg.m_StepTo, Amount) + m_Up * std::sin(Amount * pi) * STEP_HEIGHT * Scale();
		if(Leg.m_StepTick >= StepTicks())
		{
			Leg.m_Foot = Leg.m_StepTo;
			Leg.m_StepTick = 0;
		}
	}
}

void CVSpider::Tick()
{
	if(!m_Active)
		return;

	const vec2 Pos = m_pCharacter->Core()->m_Pos;
	if(distance(Pos, m_LastPos) > length(m_LastVel) + 64.0f)
	{
		// teleported
		Release(0);
		ResetLegs();
	}
	m_LastPos = Pos;

	CollectQuads();
	CollectSurfaces(RideHeight() + 24.0f);
	HandleMovement();
	UpdateLegs();
}

void CVSpider::Snap(int SnappingClient)
{
	if(!m_Active || g_Config.m_SvSpiderLaserType == -1)
		return;

	const CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];
	if(!pSnapPlayer)
		return;

	const int ClientId = m_pCharacter->GetPlayer()->GetCid();
	int Owner = ClientId;
	if(!Server()->Translate(Owner, SnappingClient))
		return;

	const bool Cosmetic = pSnapPlayer->m_SupportsCosmeticSnaps;
	const bool Predicted = SnappingClient == ClientId && !m_pCharacter->IsPaused() && !m_pCharacter->GetPlayer()->IsPaused();
	// anchored legs always sit on the tee, a wrong prediction only moves the feet
	const vec2 Body = Cosmetic && !Predicted ? m_pCharacter->GetPos() : m_pCharacter->GetPredictedPos(SnappingClient, false);
	const CSnapContext Context(GameServer()->GetClientVersion(SnappingClient), Server()->IsSixup(SnappingClient), SnappingClient);

	const auto SnapPart = [&](int Part, vec2 From, vec2 To) {
		if(!Cosmetic)
		{
			GameServer()->SnapLaserObject(Context, m_aIds[Part].value(), To, From, Server()->Tick(), ClientId, g_Config.m_SvSpiderLaserType, -1, -1, LASERFLAG_NO_PREDICT);
			return;
		}

		CNetObj_CosmeticLaser Laser = {};
		Laser.m_FromX = round_to_int(From.x - Body.x);
		Laser.m_FromY = round_to_int(From.y - Body.y);
		Laser.m_ToX = round_to_int(To.x - Body.x);
		Laser.m_ToY = round_to_int(To.y - Body.y);
		Laser.m_TickOffset = 0;
		Laser.m_Type = g_Config.m_SvSpiderLaserType;
		Laser.m_Owner = Owner;
		Laser.m_Alpha = -1;
		Laser.m_Flags = COSMETIC_LASER_FLAG_TO_HEAD | COSMETIC_FLAG_ANCHORED;
		Server()->SnapNewItem(m_aIds[Part].value(), Laser);
	};

	for(int i = 0; i < NUM_LEGS; i++)
	{
		const vec2 Hip = Body + Tangent(m_Up) * LegSide(i) * 8.0f;
		const vec2 Foot = m_aLegs[i].m_Foot;
		const vec2 Knee = KneePos(i, Hip, Foot);
		SnapPart(i * 2, Hip, Knee);
		SnapPart(i * 2 + 1, Knee, Foot);
	}
}
