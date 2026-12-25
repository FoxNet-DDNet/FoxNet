// Made by qxdFox
#include "pickup_pet.h"

#include <base/log.h>
#include <base/math.h>
#include <base/vmath.h>

#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>

#include <algorithm>
#include <cmath>
#include <optional>

const constexpr float PetSize = 24.0f;

// Share of the distance it wants to cover per tick, and how fast it gets up to that speed
const constexpr float FollowSpeed = 0.12f;
const constexpr float FollowAccel = 0.25f;
// Share of the owner's speed it matches, so it doesn't fall far behind
const constexpr float OwnerVelShare = 0.5f;
const constexpr float MaxOwnerVel = 60.0f;

// Further away than this it reappears at the owner
const constexpr float MaxDistance = 900.0f;

const constexpr float MaxCursorDistance = 500.0f;
const constexpr float FreePosStep = 24.0f;
const constexpr float CollisionStep = 4.0f;

const constexpr int SpotCheckTicks = 5;

const constexpr float BobHeight = 5.0f;
const constexpr float IdleAfterSeconds = 3.0f;
const constexpr float SwingSeconds = 6.0f;
const constexpr float SwingRadius = 58.0f;
const constexpr float SwingAngle = 75.0f * pi / 180.0f;

// Best first, x is mirrored to the side behind the owner
static constexpr vec2 s_aSpots[] = {
	vec2(45.0f, -55.0f),
	vec2(-45.0f, -55.0f),
	vec2(48.0f, -28.0f),
	vec2(-48.0f, -28.0f),
	vec2(0.0f, -58.0f),
	vec2(48.0f, 0.0f),
	vec2(-48.0f, 0.0f),
	vec2(45.0f, 45.0f),
	vec2(-45.0f, 45.0f),
	vec2(0.0f, 58.0f),
};

CPickupPet::CPickupPet(CGameWorld *pGameWorld, int Owner, vec2 Pos) :
	CEntityOwned(pGameWorld, Owner, CGameWorld::ENTTYPE_PICKUPPET, Pos)
{
	m_SecondId = Server()->SnapNewId();
	GameWorld()->InsertEntity(this);
}

CPickupPet::~CPickupPet()
{
	if(m_SecondId.has_value())
		Server()->SnapFreeId(m_SecondId.value());
}

void CPickupPet::Reset()
{
	if(m_MarkedForDestroy)
		return;

	if(g_Config.m_SvLogExtra >= 2)
		log_info("pickuppet", "Reset");
	m_MarkedForDestroy = true;
}

void CPickupPet::Tick()
{
	if(m_MarkedForDestroy)
		return;

	if(!GetPlayer() || GetPlayer()->Cosmetics()->m_PetType != EPetType::Pickup)
	{
		Reset();
		return;
	}

	CCharacter *pChr = GetCharacter();
	if(!pChr)
	{
		m_HasCharacter = false;
		return;
	}

	const vec2 OwnerPos = pChr->GetPos();
	const bool Spawned = !m_HasCharacter;
	if(Spawned)
	{
		m_HasCharacter = true;
		m_LastOwnerPos = OwnerPos;
		m_StillTicks = 0;
	}

	vec2 OwnerVel = OwnerPos - m_LastOwnerPos;
	m_LastOwnerPos = OwnerPos;
	m_StillTicks = length(OwnerVel) < 0.5f ? m_StillTicks + 1 : 0;
	if(length(OwnerVel) > MaxOwnerVel)
		OwnerVel = normalize(OwnerVel) * MaxOwnerVel;

	// Dead zone, so aiming straight up or down doesn't flip it back and forth
	const float LookX = std::cos(pChr->Core()->m_Angle / 256.0f);
	if(std::abs(LookX) > 0.25f)
		m_Side = LookX > 0.0f ? -1 : 1;

	const bool TooFar = distance(m_Pos, OwnerPos) > MaxDistance;
	if(Spawned || TooFar || (Server()->Tick() + m_Owner) % SpotCheckTicks == 0)
		UpdateSpot(OwnerPos);

	if(Spawned || TooFar)
		Warp(OwnerPos + m_Spot);
	else if((GetPlayer()->m_PlayerFlags & PLAYERFLAG_AIM) && pChr->IsGrounded())
		Move(CursorTarget(OwnerPos), OwnerVel, true);
	else
		Move(HoverTarget(OwnerPos), OwnerVel, false);
}

bool CPickupPet::Blocked(const vec2 &Pos)
{
	return GetCollision()->TestBox(Pos, vec2(PetSize, PetSize));
}

// First free position on the way
vec2 CPickupPet::FreePos(const vec2 &From, const vec2 &To)
{
	const int Steps = std::max(1, (int)std::ceil(distance(From, To) / FreePosStep));
	for(int i = 0; i < Steps; i++)
	{
		const vec2 Pos = mix(From, To, i / (float)Steps);
		if(!Blocked(Pos))
			return Pos;
	}
	return To;
}

void CPickupPet::UpdateSpot(const vec2 &OwnerPos)
{
	for(const vec2 &Spot : s_aSpots)
	{
		const vec2 Offset = vec2(Spot.x * m_Side, Spot.y);
		if(Blocked(OwnerPos + Offset))
			continue;
		m_Spot = Offset;
		return;
	}
	m_Spot = vec2(0.0f, 0.0f);
}

vec2 CPickupPet::CursorTarget(const vec2 &OwnerPos)
{
	vec2 Offset = GetCharacter()->GetCursorPos() - OwnerPos;
	if(length(Offset) > MaxCursorDistance)
		Offset = normalize(Offset) * MaxCursorDistance;

	// Has to get out of the wall first
	if(Blocked(m_Pos))
		return FreePos(OwnerPos + Offset, OwnerPos);
	return OwnerPos + Offset;
}

vec2 CPickupPet::HoverTarget(const vec2 &OwnerPos)
{
	// Swings from side to side over the owner while they stand still
	const int IdleTicks = m_StillTicks - (int)(IdleAfterSeconds * Server()->TickSpeed());
	if(IdleTicks > 0)
	{
		const float Angle = SwingAngle * std::sin(IdleTicks * 2.0f * pi / (SwingSeconds * Server()->TickSpeed()));
		const vec2 Pos = OwnerPos + vec2(std::sin(Angle), -std::cos(Angle)) * SwingRadius;
		if(!Blocked(Pos))
			return Pos;
	}

	const vec2 Pos = OwnerPos + m_Spot;
	const float Phase = (Server()->Tick() % (2 * Server()->TickSpeed())) * pi / Server()->TickSpeed();
	const vec2 BobPos = Pos + vec2(0.0f, BobHeight * std::sin(Phase));
	return Blocked(BobPos) ? Pos : BobPos;
}

void CPickupPet::Move(const vec2 &Target, const vec2 &OwnerVel, bool Collide)
{
	const vec2 WantedVel = (Target - m_Pos) * FollowSpeed + OwnerVel * OwnerVelShare;
	m_Vel += (WantedVel - m_Vel) * FollowAccel;

	if(!Collide || Blocked(m_Pos))
	{
		m_Pos += m_Vel;
		return;
	}

	// One axis at a time, so it slides along walls
	const int Steps = std::max(1, (int)std::ceil(length(m_Vel) / CollisionStep));
	for(int i = 0; i < Steps; i++)
	{
		const vec2 StepX = vec2(m_Vel.x / Steps, 0.0f);
		if(Blocked(m_Pos + StepX))
			m_Vel.x = 0.0f;
		else
			m_Pos += StepX;

		const vec2 StepY = vec2(0.0f, m_Vel.y / Steps);
		if(Blocked(m_Pos + StepY))
			m_Vel.y = 0.0f;
		else
			m_Pos += StepY;
	}
}

void CPickupPet::Warp(const vec2 &Pos)
{
	m_Pos = Pos;
	m_Vel = vec2(0.0f, 0.0f);
	m_UseSecondId = !m_UseSecondId;
}

void CPickupPet::Snap(int SnappingClient)
{
	const std::optional<int> SnapId = m_UseSecondId ? m_SecondId : GetId();
	if(!m_HasCharacter || !SnapId.has_value())
		return;

	if(NetworkClipped(SnappingClient))
		return;

	CPlayer *pSnapPlayer = nullptr;
	if(!CanSnapEntity(SnappingClient, &pSnapPlayer))
		return;

	if(m_Owner != SnappingClient && pSnapPlayer && !pSnapPlayer->Acc()->m_Configs.m_Cosmetics.m_ShowEffects)
		return;

	int Type = (Server()->Tick() / Server()->TickSpeed()) % 2 ? POWERUP_ARMOR : POWERUP_HEALTH;
	if(g_Config.m_SvCorruptPickupPet)
		Type = NUM_POWERUPS;

	SnapCosmeticPickupPos(SnappingClient, SnapId.value(), PICKUPFLAG_NO_PREDICT, m_Owner, m_Pos, Type, 0);
}
