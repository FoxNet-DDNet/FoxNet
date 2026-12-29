// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#include "portal.h"

#include "foxnet_entity.h"

#include <base/log.h>
#include <base/math.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/gamecore.h>
#include <game/server/entities/character.h>
#include <game/server/entity.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>
#include <game/server/teams.h>
#include <game/teamscore.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

MACRO_ALLOC_POOL_ID_IMPL(CPortal, MAX_CLIENTS)

constexpr float MaxPortalRad = 56.0f;
constexpr float MinPortalRad = 15.0f;
constexpr int FadeOutTicks = SERVER_TICK_SPEED;
constexpr int GrowTicks = SERVER_TICK_SPEED / 4;
constexpr int Lifetime = 12.5 * (float)SERVER_TICK_SPEED;

CPortal::CPortal(CGameWorld *pGameWorld, int Owner, vec2 Pos) :
	CEntityOwned(pGameWorld, Owner, CGameWorld::ENTTYPE_PORTALS, Pos)
{
	m_Pos = Pos;
	m_State = EState::None;
	std::fill(std::begin(m_aCanTeleport), std::end(m_aCanTeleport), true);
	std::fill(std::begin(m_aBlockedPortal), std::end(m_aBlockedPortal), -1);

	for(int p = 0; p < NUM_PORTALS; p++)
	{
		m_aData[p].m_PortalRadius = MinPortalRad;

		for(int i = 0; i < NUM_IDS; i++)
			m_Snap[p].m_aIds[i] = Server()->SnapNewId();
		std::sort(std::begin(m_Snap[p].m_aIds), std::end(m_Snap[p].m_aIds), [](const std::optional<int> &a, const std::optional<int> &b) { return a.has_value() && (!b.has_value() || a.value() < b.value()); }); // Ensures lasers dont overlap weirdly
		for(int i = 0; i < NUM_PRTCL; i++)
			m_Snap[p].m_aParticleIds[i] = Server()->SnapNewId();
	}

	GameWorld()->InsertEntity(this);
}

CPortal::~CPortal()
{
	for(int p = 0; p < NUM_PORTALS; p++)
	{
		for(const auto &Id : m_Snap[p].m_aIds)
			if(Id.has_value())
				Server()->SnapFreeId(Id.value());
		for(const auto &Id : m_Snap[p].m_aParticleIds)
			if(Id.has_value())
				Server()->SnapFreeId(Id.value());
	}
}

void CPortal::Reset()
{
	if(m_MarkedForDestroy)
		return;

	if(g_Config.m_SvLogExtra >= 2)
		log_info("portal", "Reset");

	CCharacter *pOwnerChar = GameServer()->GetPlayerChar(m_Owner);
	if(pOwnerChar)
		pOwnerChar->m_pPortal = nullptr;

	m_MarkedForDestroy = true;
}

inline static bool PointInCircle(vec2 pos, vec2 center, float radius)
{
	return length_squared(pos - center) <= radius * radius;
}

void CPortal::Tick()
{
	if(m_MarkedForDestroy)
		return;

	m_Lifetime--;
	CCharacter *pOwnerChr = GameServer()->GetPlayerChar(m_Owner);

	if((!GameServer()->m_apPlayers[m_Owner] || (pOwnerChr && !pOwnerChr->GetWeaponGot(WEAPON_PORTALGUN))) && m_Lifetime <= 0)
	{
		Reset();
		return;
	}

	if(m_Lifetime > 0 && (m_State == EState::FirstSet || m_State == EState::BothSet))
	{
		for(int p = 0; p < NUM_PORTALS; p++)
		{
			if(!m_aData[p].m_Active)
				continue;

			if(m_Lifetime <= FadeOutTicks)
			{
				// Shrink phase (last FadeOutTicks)
				float a = static_cast<float>(m_Lifetime) / static_cast<float>(FadeOutTicks);
				m_aData[p].m_PortalRadius = MinPortalRad + (MaxPortalRad - MinPortalRad) * a;
				if(m_aData[p].m_PortalRadius < MinPortalRad)
					m_aData[p].m_PortalRadius = MinPortalRad;
			}
			else
			{
				if(m_aData[p].m_PortalRadius < MaxPortalRad)
				{
					float growPerTick = (MaxPortalRad - MinPortalRad) / static_cast<float>(GrowTicks);
					if(growPerTick < 0.001f)
						growPerTick = MaxPortalRad - MinPortalRad;
					m_aData[p].m_PortalRadius += growPerTick;
					if(m_aData[p].m_PortalRadius > MaxPortalRad)
						m_aData[p].m_PortalRadius = MaxPortalRad;
				}
				else
				{
					m_aData[p].m_PortalRadius = MaxPortalRad;
				}
			}
		}
	}
	else if(m_Lifetime <= 0)
	{
		for(int p = 0; p < NUM_PORTALS; p++)
			m_aData[p].m_PortalRadius = MinPortalRad;
		RemovePortals();
		return;
	}

	if(m_State == EState::FirstSet)
	{
		if(!pOwnerChr)
		{
			RemovePortals();
			return;
		}

		if(m_aData[0].m_Team != pOwnerChr->Team())
		{
			RemovePortals();
			return;
		}
	}
	else if(m_State == EState::BothSet)
	{
		if(m_aData[0].m_Team != m_aData[1].m_Team)
		{
			RemovePortals();
			return;
		}
	}

	HandleTele();
	SetPortalVisual();
}

void CPortal::HandleTele()
{
	if(!m_aData[0].m_Active || !m_aData[1].m_Active)
		return;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CCharacter *pChr = GameServer()->GetPlayerChar(ClientId);
		if(!pChr || !pChr->IsAlive())
			continue;
		if(pChr->MultiMapIdx() != MultiMapIdx())
			continue; // Different map

		if(m_aData[0].m_Team != TEAM_SUPER && pChr->Team() != TEAM_SUPER && pChr->Team() != m_aData[0].m_Team)
			continue;

		const bool InP0 = PointInCircle(pChr->m_Pos, m_aData[0].m_Pos, m_aData[0].m_PortalRadius);
		const bool InP1 = PointInCircle(pChr->m_Pos, m_aData[1].m_Pos, m_aData[1].m_PortalRadius);

		int &BlockedPortal = m_aBlockedPortal[ClientId];
		if(BlockedPortal != -1)
		{
			const bool InBlockedPortal = BlockedPortal == 0 ? InP0 : InP1;
			if(InBlockedPortal)
				continue;

			BlockedPortal = -1;
			m_aCanTeleport[ClientId] = true;
		}

		int EnterPortal = -1;
		if(InP0 && InP1)
		{
			const float DistP0 = length_squared(pChr->m_Pos - m_aData[0].m_Pos);
			const float DistP1 = length_squared(pChr->m_Pos - m_aData[1].m_Pos);
			EnterPortal = DistP0 <= DistP1 ? 0 : 1;
		}
		else if(InP0)
		{
			EnterPortal = 0;
		}
		else if(InP1)
		{
			EnterPortal = 1;
		}

		if(EnterPortal != -1)
		{
			bool &CanTele = m_aCanTeleport[ClientId];
			if(!CanTele)
				continue;

			const int ExitPortal = EnterPortal == 0 ? 1 : 0;
			const vec2 Target = m_aData[ExitPortal].m_Pos;

			pChr->m_PrevPos = Target;
			pChr->ForceSetPos(Target);
			vec2 Vel = pChr->GetVelocity();
			constexpr float MaxVel = 125.0f;
			if(std::abs(Vel.x) > MaxVel)
				pChr->SetRawVelocity(vec2(MaxVel * (Vel.x > 0 ? 1 : -1), Vel.y));
			if(std::abs(Vel.y) > MaxVel)
				pChr->SetRawVelocity(vec2(Vel.x, MaxVel * (Vel.y > 0 ? 1 : -1)));

			pChr->ReleaseHook();

			for(int i = 0; i < MAX_CLIENTS; i++)
			{
				if(!Server()->ClientIngame(i))
					continue;

				CCharacter *pOtherChr = GameServer()->GetPlayerChar(i);
				if(!pOtherChr || !pOtherChr->IsAlive() || i == ClientId)
					continue;

				if(pOtherChr->Core()->HookedPlayer() == ClientId)
					pOtherChr->ReleaseHook();
			}

			if(distance(m_aData[0].m_Pos, m_aData[1].m_Pos) > 650.0f)
			{
				GameServer()->CreateSound(m_aData[0].m_Pos, SOUND_WEAPON_SPAWN, pChr->TeamMask());
				GameServer()->CreateSound(m_aData[1].m_Pos, SOUND_WEAPON_SPAWN, pChr->TeamMask());
			}
			else
			{
				GameServer()->CreateSound(Target, SOUND_WEAPON_SPAWN, pChr->TeamMask());
			}

			CanTele = false;
			BlockedPortal = ExitPortal;
		}
		else
		{
			m_aCanTeleport[ClientId] = true;
			BlockedPortal = -1;
		}
	}
}

void CPortal::SetPortalVisual()
{
	for(int Portal = 0; Portal < NUM_PORTALS; Portal++)
	{
		for(int i = 0; i < SEGMENTS + 1; i++)
		{
			m_Snap[Portal].m_aTo[i] = CircleDirection(i, SEGMENTS) * m_aData[Portal].m_PortalRadius;
			m_Snap[Portal].m_aFrom[i] = CircleDirection(i + 1, SEGMENTS) * m_aData[Portal].m_PortalRadius;
		}
		m_Snap[Portal].m_aFrom[SEGMENTS] = CircleDirection(SEGMENTS, SEGMENTS) * m_aData[Portal].m_PortalRadius;
	}
}

void CPortal::OnFire()
{
	CCharacter *pOwnerChar = GameServer()->GetPlayerChar(m_Owner);
	if(TrySetPortal())
	{
		GameServer()->CreateSound(pOwnerChar->m_Pos, SOUND_PICKUP_HEALTH, m_StartTeamMask);
	}
	else
	{
		GameServer()->CreateSound(pOwnerChar->m_Pos, SOUND_WEAPON_NOAMMO, m_StartTeamMask);
		pOwnerChar->SetReloadTimer(250 * Server()->TickSpeed() / 1000);
	}
}

bool CPortal::TrySetPortal()
{
	CCharacter *pOwnerChr = GameServer()->GetPlayerChar(m_Owner);
	const vec2 CursorPos = pOwnerChr->GetCursorPos();
	const bool Authed = Server()->IsRconAuthed(m_Owner);

	if(Collision()->TestBox(CursorPos, CCharacterCore::PhysicalSizeVec2()))
		return false; // teleport position is inside a block
	if(!Authed)
	{
		if(!pOwnerChr->HasLineOfSight(CursorPos) && g_Config.m_SvPortalCheckLineOfSight)
			return false; // Theres blocks in the way
		if(g_Config.m_SvPortalMaxDistance != 0 && distance(pOwnerChr->m_Pos, CursorPos) > g_Config.m_SvPortalMaxDistance * 32.0f)
			return false; // Too far away

		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		{
			CCharacter *pChr = GameServer()->GetPlayerChar(ClientId);
			if(!pChr || !pChr->IsAlive())
				continue;
			if(pChr->Team() != pOwnerChr->Team())
				continue;
			if(ClientId == m_Owner)
				continue;
			if(PointInCircle(pChr->m_Pos, CursorPos, MaxPortalRad + CCharacterCore::PhysicalSize() - 6))
				return false; // Don't place portal on players
		}
	}

	if(m_State == EState::None)
	{
		m_aData[0].m_Active = true;
		m_aData[0].m_Pos = CursorPos;
		m_aData[0].m_Team = pOwnerChr->Team();
		m_Lifetime = Lifetime;
		m_State = EState::FirstSet;
	}
	else if(m_State == EState::FirstSet)
	{
		m_aData[1].m_Active = true;
		m_aData[1].m_Pos = CursorPos;
		m_aData[1].m_Team = pOwnerChr->Team();
		m_Lifetime = Lifetime;
		m_State = EState::BothSet;
	}
	else if(m_State == EState::BothSet)
		return false;
	return true;
}

void CPortal::RemovePortals()
{
	for(int i = 0; i < NUM_PORTALS; i++)
	{
		if(m_aData[i].m_Active)
		{
			GameServer()->CreateDeath(m_aData[i].m_Pos, m_Owner, m_StartTeamMask);
			m_aData[i].m_Active = false;
			m_aData[i].m_Pos = vec2(0, 0);
			m_State = EState::None;
		}
	}
}

inline vec2 GetRandomPointInCircle(vec2 center, float radius)
{
	const float angle = static_cast<float>(rand()) / (float)RAND_MAX * 2.0f * pi;
	const float r = radius * sqrtf(static_cast<float>(rand()) / (float)RAND_MAX);
	return center + vec2(cosf(angle), sinf(angle)) * r;
}

void CPortal::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient, m_aData[0].m_Pos) && NetworkClipped(SnappingClient, m_aData[1].m_Pos))
		return;

	if(SnappingClient != SERVER_DEMO_CLIENT)
	{
		const CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];
		if(!pSnapPlayer)
			return;

		if(pSnapPlayer->MultiMapIdx() != MultiMapIdx())
			return; // Different map

		CCharacter *pChr = GameServer()->GetPlayerChar(SnappingClient);
		if(pChr)
		{
			if(m_aData[0].m_Team != TEAM_SUPER && pChr->Team() != TEAM_SUPER && pChr->Team() != m_aData[0].m_Team)
				return;
		}
	}

	const int SnapVer = Server()->GetClientVersion(SnappingClient);
	const bool SixUp = Server()->IsSixup(SnappingClient);
	const int StartTick = Server()->Tick() + 2;

	for(int p = 0; p < NUM_PORTALS; ++p)
	{
		if(!m_aData[p].m_Active)
			continue;
		for(int i = 0; i < NUM_POS; ++i)
		{
			vec2 To = m_Snap[p].m_aTo[i];
			vec2 From = m_Snap[p].m_aFrom[i];

			const float Spin = (Server()->Tick() / 30.0) + (p * pi);
			Rotate(vec2(0, 0), &To, Spin);
			Rotate(vec2(0, 0), &From, Spin);

			To += m_aData[p].m_Pos;
			From += m_aData[p].m_Pos;

			if(m_Snap[p].m_aIds[i].has_value())
				GameServer()->SnapLaserObject(CSnapContext(SnapVer, SixUp, SnappingClient),
					m_Snap[p].m_aIds[i].value(), To, From, StartTick);
		}

		if(m_State == EState::BothSet)
		{
			for(size_t i = 0; i < NUM_PRTCL; i++)
			{
				CNetObj_DDNetProjectile Proj = {};

				const vec2 Pos = GetRandomPointInCircle(m_aData[i % 2].m_Pos, m_aData[p].m_PortalRadius - 6.0f);
				Proj.m_X = round_to_int(Pos.x * 100.0f);
				Proj.m_Y = round_to_int(Pos.y * 100.0f);
				Proj.m_StartTick = 0;
				Proj.m_VelX = 0;
				Proj.m_VelY = 0;
				Proj.m_Type = WEAPON_HAMMER;
				Proj.m_Owner = -1;

				if(m_Snap[p].m_aParticleIds[i].has_value())
					Server()->SnapNewItem(m_Snap[p].m_aParticleIds[i].value(), Proj);
			}
		}
	}
}
