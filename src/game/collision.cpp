/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "gamecore.h"

#include <antibot/antibot_data.h>

#include <base/dbg.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/vmath.h>

#include <engine/map.h>
#include <engine/shared/config.h>

#include <game/collision.h>
#include <game/envelopes.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>
#include <vector>

vec2 ClampVel(int MoveRestriction, vec2 Vel)
{
	if(Vel.x > 0 && (MoveRestriction & CANTMOVE_RIGHT))
	{
		Vel.x = 0;
	}
	if(Vel.x < 0 && (MoveRestriction & CANTMOVE_LEFT))
	{
		Vel.x = 0;
	}
	if(Vel.y > 0 && (MoveRestriction & CANTMOVE_DOWN))
	{
		Vel.y = 0;
	}
	if(Vel.y < 0 && (MoveRestriction & CANTMOVE_UP))
	{
		Vel.y = 0;
	}
	return Vel;
}

CCollision::CCollision()
{
	m_pDoor = nullptr;
	Unload();
}

CCollision::~CCollision()
{
	Unload();
}

void CCollision::Init(class CLayers *pLayers)
{
	Unload();

	m_pLayers = pLayers;
	m_Width = m_pLayers->GameLayer()->m_Width;
	m_Height = m_pLayers->GameLayer()->m_Height;
	m_pTiles = static_cast<CTile *>(m_pLayers->Map()->GetData(m_pLayers->GameLayer()->m_Data));
	m_HasHookTeleIns = false;

	if(m_pLayers->TeleLayer())
	{
		m_pTele = static_cast<CTeleTile *>(m_pLayers->Map()->GetData(m_pLayers->TeleLayer()->m_Tele));
	}

	if(m_pLayers->SpeedupLayer())
	{
		m_pSpeedup = static_cast<CSpeedupTile *>(m_pLayers->Map()->GetData(m_pLayers->SpeedupLayer()->m_Speedup));
	}

	if(m_pLayers->SwitchLayer())
	{
		m_pSwitch = static_cast<CSwitchTile *>(m_pLayers->Map()->GetData(m_pLayers->SwitchLayer()->m_Switch));
		m_pDoor = new CDoorTile[m_Width * m_Height];
		mem_zero(m_pDoor, (size_t)m_Width * m_Height * sizeof(CDoorTile));
	}

	if(m_pLayers->TuneLayer())
	{
		m_pTune = static_cast<CTuneTile *>(m_pLayers->Map()->GetData(m_pLayers->TuneLayer()->m_Tune));
	}

	if(m_pLayers->FrontLayer())
	{
		m_pFront = static_cast<CTile *>(m_pLayers->Map()->GetData(m_pLayers->FrontLayer()->m_Front));
	}

	if(m_pSwitch)
	{
		for(int i = 0; i < m_Width * m_Height; i++)
		{
			if(m_pSwitch[i].m_Number > m_HighestSwitchNumber)
			{
				m_HighestSwitchNumber = m_pSwitch[i].m_Number;
			}

			m_pDoor[i].m_Number = m_pSwitch[i].m_Number;

			const unsigned char Index = m_pSwitch[i].m_Type;
			if(Index <= TILE_NPH_ENABLE)
			{
				if((Index >= TILE_JUMP && Index <= TILE_SUBTRACT_TIME) ||
					Index == TILE_ALLOW_TELE_GUN ||
					Index == TILE_ALLOW_BLUE_TELE_GUN)
				{
					m_pSwitch[i].m_Type = Index;
				}
				else
				{
					m_pSwitch[i].m_Type = 0;
				}
			}
		}
	}

	if(m_pTele)
	{
		for(int i = 0; i < m_Width * m_Height; i++)
		{
			const unsigned char Number = m_pTele[i].m_Number;
			const unsigned char Type = m_pTele[i].m_Type;
			if(Number && Type)
			{
				const vec2 TelePos = vec2(i % m_Width * 32.0f + 16.0f, i / m_Width * 32.0f + 16.0f);
				if(Type == TILE_TELEIN)
				{
					m_TeleIns[Number - 1].push_back(TelePos);
				}
				else if(Type == TILE_TELEOUT)
				{
					m_TeleOuts[Number - 1].push_back(TelePos);
				}
				else if(Type == TILE_TELECHECKOUT)
				{
					m_TeleCheckOuts[Number - 1].push_back(TelePos);
				}
				else
				{
					m_TeleOthers[Number - 1].push_back(TelePos);
					if(Type == TILE_TELEINHOOK)
						m_HasHookTeleIns = true;
				}
			}
		}
	}
}

void CCollision::Unload()
{
	m_pTiles = nullptr;
	m_Width = 0;
	m_Height = 0;
	m_pLayers = nullptr;

	m_HighestSwitchNumber = 0;

	m_TeleIns.clear();
	m_TeleOuts.clear();
	m_TeleCheckOuts.clear();
	m_TeleOthers.clear();

	m_pTele = nullptr;
	m_pSpeedup = nullptr;
	m_pFront = nullptr;
	m_pSwitch = nullptr;
	m_pTune = nullptr;
	delete[] m_pDoor;
	m_pDoor = nullptr;
	// <FoxNet
	UnloadQuads();
	// FoxNet>
}

void CCollision::FillAntibot(CAntibotMapData *pMapData) const
{
	pMapData->m_Width = m_Width;
	pMapData->m_Height = m_Height;
	pMapData->m_pTiles = (unsigned char *)malloc((size_t)m_Width * m_Height);
	for(int i = 0; i < m_Width * m_Height; i++)
	{
		pMapData->m_pTiles[i] = 0;
		if(m_pTiles[i].m_Index >= TILE_SOLID && m_pTiles[i].m_Index <= TILE_NOLASER)
		{
			pMapData->m_pTiles[i] = m_pTiles[i].m_Index;
		}
	}
}

enum
{
	MR_DIR_HERE = 0,
	MR_DIR_RIGHT,
	MR_DIR_DOWN,
	MR_DIR_LEFT,
	MR_DIR_UP,
	NUM_MR_DIRS
};

static int GetMoveRestrictionsRaw(int Direction, int Tile, int Flags)
{
	Flags = Flags & (TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE);
	switch(Tile)
	{
	case TILE_STOP:
		switch(Flags)
		{
		case ROTATION_0: return CANTMOVE_DOWN;
		case ROTATION_90: return CANTMOVE_LEFT;
		case ROTATION_180: return CANTMOVE_UP;
		case ROTATION_270: return CANTMOVE_RIGHT;

		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_0): return CANTMOVE_UP;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_90): return CANTMOVE_RIGHT;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_180): return CANTMOVE_DOWN;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_270): return CANTMOVE_LEFT;
		}
		break;
	case TILE_STOPS:
		switch(Flags)
		{
		case ROTATION_0:
		case ROTATION_180:
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_0):
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_180):
			return CANTMOVE_DOWN | CANTMOVE_UP;
		case ROTATION_90:
		case ROTATION_270:
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_90):
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_270):
			return CANTMOVE_LEFT | CANTMOVE_RIGHT;
		}
		break;
	case TILE_STOPA:
		return CANTMOVE_LEFT | CANTMOVE_RIGHT | CANTMOVE_UP | CANTMOVE_DOWN;
	}
	return 0;
}

static int GetMoveRestrictionsMask(int Direction)
{
	switch(Direction)
	{
	case MR_DIR_HERE: return 0;
	case MR_DIR_RIGHT: return CANTMOVE_RIGHT;
	case MR_DIR_DOWN: return CANTMOVE_DOWN;
	case MR_DIR_LEFT: return CANTMOVE_LEFT;
	case MR_DIR_UP: return CANTMOVE_UP;
	default: dbg_assert_failed("Invalid Direction: %d", Direction);
	}
}

static int GetMoveRestrictions(int Direction, int Tile, int Flags)
{
	int Result = GetMoveRestrictionsRaw(Direction, Tile, Flags);
	// Generally, stoppers only have an effect if they block us from moving
	// *onto* them. The one exception is one-way blockers, they can also
	// block us from moving if we're on top of them.
	if(Direction == MR_DIR_HERE && Tile == TILE_STOP)
	{
		return Result;
	}
	return Result & GetMoveRestrictionsMask(Direction);
}

int CCollision::GetMoveRestrictions(CALLBACK_SWITCHACTIVE pfnSwitchActive, void *pUser, vec2 Pos, float Distance, int OverrideCenterTileIndex) const
{
	static const vec2 DIRECTIONS[NUM_MR_DIRS] =
		{
			vec2(0, 0),
			vec2(1, 0),
			vec2(0, 1),
			vec2(-1, 0),
			vec2(0, -1)};
	dbg_assert(0.0f <= Distance && Distance <= 32.0f, "Invalid Distance: %f", Distance);
	int Restrictions = 0;
	for(int d = 0; d < NUM_MR_DIRS; d++)
	{
		vec2 ModPos = Pos + DIRECTIONS[d] * Distance;
		int ModMapIndex = GetPureMapIndex(ModPos);
		if(d == MR_DIR_HERE && OverrideCenterTileIndex >= 0)
		{
			ModMapIndex = OverrideCenterTileIndex;
		}
		for(int Front = 0; Front < 2; Front++)
		{
			int Tile;
			int Flags;
			if(!Front)
			{
				Tile = GetTileIndex(ModMapIndex);
				Flags = GetTileFlags(ModMapIndex);
			}
			else
			{
				Tile = GetFrontTileIndex(ModMapIndex);
				Flags = GetFrontTileFlags(ModMapIndex);
			}
			Restrictions |= ::GetMoveRestrictions(d, Tile, Flags);
		}
		if(pfnSwitchActive)
		{
			CDoorTile DoorTile;
			GetDoorTile(ModMapIndex, &DoorTile);
			if((int)DoorTile.m_Number <= m_HighestSwitchNumber &&
				pfnSwitchActive(DoorTile.m_Number, pUser))
			{
				Restrictions |= ::GetMoveRestrictions(d, DoorTile.m_Index, DoorTile.m_Flags);
			}
		}
	}
	return Restrictions;
}

int CCollision::GetTile(int x, int y) const
{
	if(!m_pTiles)
		return 0;

	int Nx = std::clamp(x / 32, 0, m_Width - 1);
	int Ny = std::clamp(y / 32, 0, m_Height - 1);
	const int Index = Ny * m_Width + Nx;

	if(m_pTiles[Index].m_Index >= TILE_SOLID && m_pTiles[Index].m_Index <= TILE_NOLASER)
		return m_pTiles[Index].m_Index;
	return 0;
}

// TODO: rewrite this smarter!
int CCollision::IntersectLine(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	float Distance = distance(Pos0, Pos1);
	int End(Distance + 1);
	vec2 Last = Pos0;
	for(int i = 0; i <= End; i++)
	{
		float a = i / (float)End;
		vec2 Pos = mix(Pos0, Pos1, a);
		// Temporary position for checking collision
		int ix = round_to_int(Pos.x);
		int iy = round_to_int(Pos.y);

		int HitQuadId = -1;
		if(CheckPoint(ix, iy, &HitQuadId))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;

			int Tile = GetCollisionAt(ix, iy);
			if(const CColQuadData *pHitQuad = Quad(HitQuadId))
				Tile = pHitQuad->m_TileIndex;
			return Tile;
		}

		Last = Pos;
	}
	if(pOutCollision)
		*pOutCollision = Pos1;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos1;
	return 0;
}

int CCollision::IntersectLineTeleHook(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr, int *pOutQuadId) const
{
	if(pOutQuadId)
		*pOutQuadId = -1;

	float Distance = distance(Pos0, Pos1);
	int End(Distance + 1);
	vec2 Last = Pos0;
	int dx = 0, dy = 0; // Offset for checking the "through" tile
	ThroughOffset(Pos0, Pos1, &dx, &dy);
	for(int i = 0; i <= End; i++)
	{
		float a = i / (float)End;
		vec2 Pos = mix(Pos0, Pos1, a);
		// Temporary position for checking collision
		int ix = round_to_int(Pos.x);
		int iy = round_to_int(Pos.y);

		int Index = GetPureMapIndex(Pos);
		if(pTeleNr)
		{
			if(g_Config.m_SvOldTeleportHook)
				*pTeleNr = IsTeleport(Index);
			else
				*pTeleNr = IsTeleportHook(Index);
		}
		if(pTeleNr && *pTeleNr)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return TILE_TELEINHOOK;
		}

		int Hit = 0;
		int HitQuadId = -1;
		if(CheckPoint(ix, iy, &HitQuadId))
		{
			if(!IsThrough(ix, iy, dx, dy, Pos0, Pos1))
			{
				Hit = GetCollisionAt(ix, iy);

				if(const CColQuadData *pHitQuad = Quad(HitQuadId))
				{
					if(pOutQuadId)
						*pOutQuadId = HitQuadId;
					Hit = pHitQuad->m_TileIndex;
				}
			}
		}
		else if(IsHookBlocker(ix, iy, Pos0, Pos1))
		{
			Hit = TILE_NOHOOK;
		}
		if(Hit)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return Hit;
		}

		Last = Pos;
	}
	if(pOutCollision)
		*pOutCollision = Pos1;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos1;
	return 0;
}

int CCollision::IntersectLineTeleWeapon(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr, int *pOutQuadId) const
{
	if(pOutQuadId)
		*pOutQuadId = -1;

	float Distance = distance(Pos0, Pos1);
	int End(Distance + 1);
	vec2 Last = Pos0;
	for(int i = 0; i <= End; i++)
	{
		float a = i / (float)End;
		vec2 Pos = mix(Pos0, Pos1, a);
		// Temporary position for checking collision
		int ix = round_to_int(Pos.x);
		int iy = round_to_int(Pos.y);

		int Index = GetPureMapIndex(Pos);
		if(pTeleNr)
		{
			if(g_Config.m_SvOldTeleportWeapons)
				*pTeleNr = IsTeleport(Index);
			else
				*pTeleNr = IsTeleportWeapon(Index);
		}
		if(pTeleNr && *pTeleNr)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			return TILE_TELEINWEAPON;
		}

		int HitQuadId = -1;
		if(CheckPoint(ix, iy, &HitQuadId))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;

			if(const CColQuadData *pHitQuad = Quad(HitQuadId))
			{
				if(pOutQuadId)
					*pOutQuadId = HitQuadId;
				return pHitQuad->m_TileIndex;
			}

			return GetCollisionAt(ix, iy);
		}

		Last = Pos;
	}
	if(pOutCollision)
		*pOutCollision = Pos1;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos1;
	return 0;
}

// TODO: OPT: rewrite this smarter!
void CCollision::MovePoint(vec2 *pInoutPos, vec2 *pInoutVel, float Elasticity, int *pBounces) const
{
	if(pBounces)
		*pBounces = 0;

	vec2 Pos = *pInoutPos;
	vec2 Vel = *pInoutVel;
	if(CheckPoint(Pos + Vel))
	{
		int Affected = 0;
		if(CheckPoint(Pos.x + Vel.x, Pos.y))
		{
			pInoutVel->x *= -Elasticity;
			if(pBounces)
				(*pBounces)++;
			Affected++;
		}

		if(CheckPoint(Pos.x, Pos.y + Vel.y))
		{
			pInoutVel->y *= -Elasticity;
			if(pBounces)
				(*pBounces)++;
			Affected++;
		}

		if(Affected == 0)
		{
			pInoutVel->x *= -Elasticity;
			pInoutVel->y *= -Elasticity;
		}
	}
	else
	{
		*pInoutPos = Pos + Vel;
	}
}

bool CCollision::TestBox(vec2 Pos, vec2 Size, int *pOutQuadId) const
{
	Size *= 0.5f;
	if(CheckPoint(Pos.x - Size.x, Pos.y - Size.y, pOutQuadId))
		return true;
	if(CheckPoint(Pos.x + Size.x, Pos.y - Size.y, pOutQuadId))
		return true;
	if(CheckPoint(Pos.x - Size.x, Pos.y + Size.y, pOutQuadId))
		return true;
	if(CheckPoint(Pos.x + Size.x, Pos.y + Size.y, pOutQuadId))
		return true;

	// <FoxNet
	/*
	 * A quad the box only reaches side-on passes clean between those four corners without any of
	 * them entering it -- on a slanted quad a tee can sink in by half its body and collide with
	 * nothing. A tile cannot do that, being 32 across where the box is 28, so only the quads are
	 * asked and only once the corners have already said no, which means this never takes a
	 * collision away. It is off by default all the same, since closing it moves where a tee
	 * stands on every map that has these layers: sv_quad_solid_box.
	 */
	if(m_HasSolidQuads && (g_Config.m_SvQuadSolidBox || SmoothSolids()))
	{
		const int QuadId = GetQuadIdOverlapping(Pos, Size);
		if(QuadId >= 0)
		{
			if(pOutQuadId)
				*pOutQuadId = QuadId;
			return true;
		}
	}
	// FoxNet>

	return false;
}

bool CCollision::IsOnGround(vec2 Pos, float Size, int *pOutQuadId) const
{
	if(CheckPoint(Pos.x + Size / 2, Pos.y + Size / 2 + 5, pOutQuadId))
		return true;
	if(CheckPoint(Pos.x - Size / 2, Pos.y + Size / 2 + 5, pOutQuadId))
		return true;

	// <FoxNet
	const int QuadId = GetGroundQuadIdAt(Pos, Size);
	if(QuadId >= 0)
	{
		if(pOutQuadId)
			*pOutQuadId = QuadId;
		return true;
	}
	// FoxNet>

	return false;
}

bool CCollision::MoveBox(vec2 *pInoutPos, vec2 *pInoutVel, vec2 Size, vec2 Elasticity, bool *pGrounded) const
{
	// <FoxNet
	if(m_UseMovingTiles && m_HasSolidQuads && SmoothSolids())
		return MoveBoxSmooth(pInoutPos, pInoutVel, Size, Elasticity, pGrounded);
	// FoxNet>

	// do the move
	vec2 Pos = *pInoutPos;
	vec2 Vel = *pInoutVel;

	float Distance = length(Vel);
	int Max = round_truncate(Distance);

	bool ReturnValue = false;

	/*
	 * Where the ground under the feet has moved to since the last tick. The contact point is
	 * taken into the quad's own frame and read back out of the new one, the way the hook
	 * anchors itself in CCharacterCore::Tick, so a quad that turns carries what stands on it
	 * and the pivot never has to stand in for the surface.
	 */
	auto QuadStepDeltaAt = [&](vec2 Probe, float StepFraction, int *pOutQuadId) -> vec2 {
		vec2 Delta = vec2(0, 0);
		if(!m_UseMovingTiles)
			return Delta;
		if(!m_HasSolidQuads)
			return Delta;
		if(m_vQuads.empty())
			return Delta;

		/*
		 * The very question grounding and towing ask, see GetGroundQuadIdAt. Two probes that
		 * disagree about whether a quad is underfoot are two different ticks for the ride to end
		 * on, and on any tick where they part company the handover fires while this is still
		 * carrying by position -- so the character leaves with the quad's step and its whole
		 * speed at once, at about twice the quad's own. Which tick that is comes down to sub
		 * unit positions, so the server picks one and the client picks another.
		 */
		const int QuadId = GetGroundQuadIdAt(Probe, Size.x);
		if(QuadId < 0)
			return Delta;

		if(pOutQuadId)
			*pOutQuadId = QuadId;

		// where the feet actually rest, which is what the carry below follows through the quad's
		// own frame -- the probe above only decides whether there is a quad to follow
		const vec2 FeetPos = vec2(Probe.x, Probe.y + Size.y * 0.55f);

		const CColQuadData *pCurQuad = Quad(QuadId);
		if(!pCurQuad)
			return Delta;

		const vec2 CurPivot = pCurQuad->m_aPoints[4];
		const vec2 PrevPivot = pCurQuad->m_PrevPivot;

		// Keep this only for left/right motion while standing on top.
		if(distance(CurPivot, PrevPivot) > 32.0f)
			return Delta;
		if(absolute(CurPivot.y - PrevPivot.y) > 1.0f)
			return Delta;

		/*
		 * The two pivots are what gets rounded, not the contact points either side of them.
		 * Quantize rounds the character's position to whole units at the end of every tick, so
		 * the carry has to come out whole or it is thrown away as fast as it is applied. Which
		 * pair is rounded decides whether that still averages out. The pivot walks on from tick
		 * to tick, so rounding it reads zero until the quad crosses a unit and one as it does,
		 * which over time is the quad's speed exactly. Rounding either side of the contact point
		 * instead pins both ends to the character, which never drifts, so the same answer comes
		 * back every tick and a slow quad carries a whole unit per tick or nothing at all.
		 */
		const vec2 RoundedCurPivot = vec2(round_to_int(CurPivot.x), round_to_int(CurPivot.y));
		const vec2 RoundedPrevPivot = vec2(round_to_int(PrevPivot.x), round_to_int(PrevPivot.y));

		const vec2 LocalContact = RotateVec(FeetPos - RoundedPrevPivot, -pCurQuad->m_PrevAngle);
		const vec2 MovedContact = RoundedCurPivot + RotateVec(LocalContact, pCurQuad->m_Angle);

		Delta.x += (MovedContact.x - FeetPos.x) * StepFraction;
		return Delta;
	};

	int HitQuadId = -1;

	// If we are not moving ourselves but are on a moving quad, we still want to be pushed along.
	// Peek full-frame quad displacement to decide whether to run at least one step.
	const vec2 FullQuadDelta = QuadStepDeltaAt(Pos, 1.0f, &HitQuadId);
	if(HitQuadId >= 0)
		ReturnValue = true;

	if(Distance > 0.00001f || FullQuadDelta != vec2(0, 0))
	{
		float Fraction = 1.f / (float)(Max + 1);
		float ElasticityX = std::clamp(Elasticity.x, -1.0f, 1.0f);
		float ElasticityY = std::clamp(Elasticity.y, -1.0f, 1.0f);

		for(int i = 0; i <= Max; i++)
		{
			if(Vel == vec2(0, 0) && FullQuadDelta == vec2(0, 0))
				break;

			const vec2 QuadDelta = QuadStepDeltaAt(Pos, Fraction, &HitQuadId);
			if(HitQuadId >= 0)
				ReturnValue = true;
			vec2 NewPos = Pos + Vel * Fraction;
			NewPos += QuadDelta;

			if(NewPos == Pos)
				break;

			if(TestBox(vec2(NewPos.x, NewPos.y), Size, &HitQuadId))
			{
				if(HitQuadId >= 0)
					ReturnValue = true;
				int Hits = 0;
				if(TestBox(vec2(Pos.x, NewPos.y), Size, &HitQuadId))
				{
					if(HitQuadId >= 0)
						ReturnValue = true;
					if(pGrounded && (ElasticityY > 0 || HitQuadId >= 0) && Vel.y > 0)
						*pGrounded = true;
					NewPos.y = Pos.y;
					Vel.y *= -ElasticityY;
					Hits++;
				}

				if(TestBox(vec2(NewPos.x, Pos.y), Size, &HitQuadId))
				{
					if(HitQuadId >= 0)
						ReturnValue = true;
					NewPos.x = Pos.x;
					Vel.x *= -ElasticityX;
					Hits++;
				}

				// neither of the tests got a collision.
				// this is a real _corner case_!
				if(Hits == 0)
				{
					if(pGrounded && (ElasticityY > 0 || HitQuadId >= 0) && Vel.y > 0)
						*pGrounded = true;
					NewPos.y = Pos.y;
					Vel.y *= -ElasticityY;
					NewPos.x = Pos.x;
					Vel.x *= -ElasticityX;
				}
			}

			Pos = NewPos;
		}
	}

	*pInoutPos = Pos;
	*pInoutVel = Vel;

	return ReturnValue;
}

// DDRace
int CCollision::IsSolid(int x, int y, int *pOutQuadId) const
{
	if(pOutQuadId)
		*pOutQuadId = -1;
	// GetQuadIdAt answers -1 while the feature is off, so the quads stop colliding with it
	// rather than being stranded wherever they last stopped
	if(m_HasSolidQuads)
	{
		const int QuadId = GetQuadIdAt(vec2((float)x, (float)y));
		if(const CColQuadData *pQuad = Quad(QuadId))
		{
			if(pOutQuadId)
				*pOutQuadId = QuadId;
			if(pQuad->m_TileIndex == TILE_SOLID || pQuad->m_TileIndex == TILE_NOHOOK)
				return pQuad->m_TileIndex;

			return TILE_SOLID;
		}
	}
	int Index = GetTile(x, y);
	return Index == TILE_SOLID || Index == TILE_NOHOOK;
}

bool CCollision::IsThrough(int x, int y, int OffsetX, int OffsetY, vec2 Pos0, vec2 Pos1) const
{
	const int Index = GetPureMapIndex(x, y);
	if(m_pFront && (m_pFront[Index].m_Index == TILE_THROUGH_ALL || m_pFront[Index].m_Index == TILE_THROUGH_CUT))
		return true;
	if(m_pFront && m_pFront[Index].m_Index == TILE_THROUGH_DIR && ((m_pFront[Index].m_Flags == ROTATION_0 && Pos0.y > Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_90 && Pos0.x < Pos1.x) || (m_pFront[Index].m_Flags == ROTATION_180 && Pos0.y < Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_270 && Pos0.x > Pos1.x)))
		return true;
	const int OffsetIndex = GetPureMapIndex(x + OffsetX, y + OffsetY);
	return m_pTiles[OffsetIndex].m_Index == TILE_THROUGH || (m_pFront && m_pFront[OffsetIndex].m_Index == TILE_THROUGH);
}

bool CCollision::IsHookBlocker(int x, int y, vec2 Pos0, vec2 Pos1) const
{
	const int Index = GetPureMapIndex(x, y);
	if(m_pTiles[Index].m_Index == TILE_THROUGH_ALL || (m_pFront && m_pFront[Index].m_Index == TILE_THROUGH_ALL))
		return true;
	if(m_pTiles[Index].m_Index == TILE_THROUGH_DIR && ((m_pTiles[Index].m_Flags == ROTATION_0 && Pos0.y < Pos1.y) ||
								  (m_pTiles[Index].m_Flags == ROTATION_90 && Pos0.x > Pos1.x) ||
								  (m_pTiles[Index].m_Flags == ROTATION_180 && Pos0.y > Pos1.y) ||
								  (m_pTiles[Index].m_Flags == ROTATION_270 && Pos0.x < Pos1.x)))
		return true;
	if(m_pFront && m_pFront[Index].m_Index == TILE_THROUGH_DIR && ((m_pFront[Index].m_Flags == ROTATION_0 && Pos0.y < Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_90 && Pos0.x > Pos1.x) || (m_pFront[Index].m_Flags == ROTATION_180 && Pos0.y > Pos1.y) || (m_pFront[Index].m_Flags == ROTATION_270 && Pos0.x < Pos1.x)))
		return true;
	return false;
}

int CCollision::IsWallJump(int Index) const
{
	if(Index < 0)
		return 0;

	return m_pTiles[Index].m_Index == TILE_WALLJUMP;
}

int CCollision::IsNoLaser(int x, int y) const
{
	return (CCollision::GetTile(x, y) == TILE_NOLASER);
}

int CCollision::IsFrontNoLaser(int x, int y) const
{
	return (CCollision::GetFrontTile(x, y) == TILE_NOLASER);
}

int CCollision::IsTeleport(int Index) const
{
	if(Index < 0 || !m_pTele)
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEIN)
		return m_pTele[Index].m_Number;

	return 0;
}

int CCollision::IsEvilTeleport(int Index) const
{
	if(Index < 0 || !m_pTele)
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEINEVIL)
		return m_pTele[Index].m_Number;

	return 0;
}

bool CCollision::IsCheckTeleport(int Index) const
{
	if(Index < 0 || !m_pTele)
		return false;
	return m_pTele[Index].m_Type == TILE_TELECHECKIN;
}

bool CCollision::IsCheckEvilTeleport(int Index) const
{
	if(Index < 0 || !m_pTele)
		return false;
	return m_pTele[Index].m_Type == TILE_TELECHECKINEVIL;
}

int CCollision::IsTeleCheckpoint(int Index) const
{
	if(Index < 0 || !m_pTele)
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELECHECK)
		return m_pTele[Index].m_Number;

	return 0;
}

int CCollision::IsTeleportWeapon(int Index) const
{
	if(Index < 0 || !m_pTele)
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEINWEAPON)
		return m_pTele[Index].m_Number;

	return 0;
}

int CCollision::IsTeleportHook(int Index) const
{
	if(Index < 0 || !m_pTele)
		return 0;

	if(m_pTele[Index].m_Type == TILE_TELEINHOOK)
		return m_pTele[Index].m_Number;

	return 0;
}

bool CCollision::IsSpeedup(int Index) const
{
	dbg_assert(Index >= 0, "Invalid speedup index %d", Index);
	return m_pSpeedup && m_pSpeedup[Index].m_Force > 0;
}

int CCollision::IsTune(int Index) const
{
	if(Index < 0 || !m_pTune)
		return 0;

	if(m_pTune[Index].m_Type)
		return m_pTune[Index].m_Number;

	return 0;
}

void CCollision::GetSpeedup(int Index, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType) const
{
	if(Index < 0 || !m_pSpeedup)
		return;
	float Angle = m_pSpeedup[Index].m_Angle * (pi / 180.0f);
	*pForce = m_pSpeedup[Index].m_Force;
	*pType = m_pSpeedup[Index].m_Type;
	*pDir = direction(Angle);
	if(pMaxSpeed)
		*pMaxSpeed = m_pSpeedup[Index].m_MaxSpeed;
}

int CCollision::GetSwitchType(int Index) const
{
	if(Index < 0 || !m_pSwitch)
		return 0;

	if(m_pSwitch[Index].m_Type > 0)
		return m_pSwitch[Index].m_Type;

	return 0;
}

int CCollision::GetSwitchNumber(int Index) const
{
	if(Index < 0 || !m_pSwitch)
		return 0;

	if(m_pSwitch[Index].m_Type > 0 && m_pSwitch[Index].m_Number > 0 && m_pSwitch[Index].m_Number <= m_HighestSwitchNumber)
		return m_pSwitch[Index].m_Number;

	return 0;
}

int CCollision::GetSwitchDelay(int Index) const
{
	if(Index < 0 || !m_pSwitch)
		return 0;

	if(m_pSwitch[Index].m_Type > 0)
		return m_pSwitch[Index].m_Delay;

	return 0;
}

int CCollision::MoverSpeed(int x, int y, vec2 *pSpeed) const
{
	int Nx = std::clamp(x / 32, 0, m_Width - 1);
	int Ny = std::clamp(y / 32, 0, m_Height - 1);
	int Index = m_pTiles[Ny * m_Width + Nx].m_Index;

	if(Index != TILE_CP && Index != TILE_CP_F)
	{
		return 0;
	}

	vec2 Target;
	switch(m_pTiles[Ny * m_Width + Nx].m_Flags)
	{
	case ROTATION_0:
		Target.x = 0.0f;
		Target.y = -4.0f;
		break;
	case ROTATION_90:
		Target.x = 4.0f;
		Target.y = 0.0f;
		break;
	case ROTATION_180:
		Target.x = 0.0f;
		Target.y = 4.0f;
		break;
	case ROTATION_270:
		Target.x = -4.0f;
		Target.y = 0.0f;
		break;
	default:
		Target = vec2(0.0f, 0.0f);
		break;
	}
	if(Index == TILE_CP_F)
	{
		Target *= 4.0f;
	}
	*pSpeed = Target;
	return Index;
}

bool CCollision::HasHookTeleIns() const
{
	return m_HasHookTeleIns || (g_Config.m_SvOldTeleportHook && !m_TeleIns.empty());
}

int CCollision::GetPureMapIndex(float x, float y) const
{
	int Nx = std::clamp(round_to_int(x) / 32, 0, m_Width - 1);
	int Ny = std::clamp(round_to_int(y) / 32, 0, m_Height - 1);
	return Ny * m_Width + Nx;
}

bool CCollision::TileExists(int Index) const
{
	if(Index < 0)
		return false;

	if((m_pTiles[Index].m_Index >= TILE_FREEZE && m_pTiles[Index].m_Index <= TILE_TELE_LASER_DISABLE) || (m_pTiles[Index].m_Index >= TILE_LFREEZE && m_pTiles[Index].m_Index <= TILE_LUNFREEZE))
		return true;
	if(m_pFront && ((m_pFront[Index].m_Index >= TILE_FREEZE && m_pFront[Index].m_Index <= TILE_TELE_LASER_DISABLE) || (m_pFront[Index].m_Index >= TILE_LFREEZE && m_pFront[Index].m_Index <= TILE_LUNFREEZE)))
		return true;
	if(m_pTele && (m_pTele[Index].m_Type == TILE_TELEIN || m_pTele[Index].m_Type == TILE_TELEINEVIL || m_pTele[Index].m_Type == TILE_TELECHECKINEVIL || m_pTele[Index].m_Type == TILE_TELECHECK || m_pTele[Index].m_Type == TILE_TELECHECKIN))
		return true;
	if(m_pSpeedup && m_pSpeedup[Index].m_Force > 0)
		return true;
	if(m_pDoor && m_pDoor[Index].m_Index)
		return true;
	if(m_pSwitch && m_pSwitch[Index].m_Type)
		return true;
	if(m_pTune && m_pTune[Index].m_Type)
		return true;
	return TileExistsNext(Index);
}

bool CCollision::TileExistsNext(int Index) const
{
	if(Index < 0)
		return false;
	int TileOnTheLeft = (Index - 1 > 0) ? Index - 1 : Index;
	int TileOnTheRight = (Index + 1 < m_Width * m_Height) ? Index + 1 : Index;
	int TileBelow = (Index + m_Width < m_Width * m_Height) ? Index + m_Width : Index;
	int TileAbove = (Index - m_Width > 0) ? Index - m_Width : Index;

	if((m_pTiles[TileOnTheRight].m_Index == TILE_STOP && m_pTiles[TileOnTheRight].m_Flags == ROTATION_270) || (m_pTiles[TileOnTheLeft].m_Index == TILE_STOP && m_pTiles[TileOnTheLeft].m_Flags == ROTATION_90))
		return true;
	if((m_pTiles[TileBelow].m_Index == TILE_STOP && m_pTiles[TileBelow].m_Flags == ROTATION_0) || (m_pTiles[TileAbove].m_Index == TILE_STOP && m_pTiles[TileAbove].m_Flags == ROTATION_180))
		return true;
	if(m_pTiles[TileOnTheRight].m_Index == TILE_STOPA || m_pTiles[TileOnTheLeft].m_Index == TILE_STOPA || ((m_pTiles[TileOnTheRight].m_Index == TILE_STOPS || m_pTiles[TileOnTheLeft].m_Index == TILE_STOPS)))
		return true;
	if(m_pTiles[TileBelow].m_Index == TILE_STOPA || m_pTiles[TileAbove].m_Index == TILE_STOPA || ((m_pTiles[TileBelow].m_Index == TILE_STOPS || m_pTiles[TileAbove].m_Index == TILE_STOPS) && m_pTiles[TileBelow].m_Flags | ROTATION_180 | ROTATION_0))
		return true;
	if(m_pFront)
	{
		if(m_pFront[TileOnTheRight].m_Index == TILE_STOPA || m_pFront[TileOnTheLeft].m_Index == TILE_STOPA || ((m_pFront[TileOnTheRight].m_Index == TILE_STOPS || m_pFront[TileOnTheLeft].m_Index == TILE_STOPS)))
			return true;
		if(m_pFront[TileBelow].m_Index == TILE_STOPA || m_pFront[TileAbove].m_Index == TILE_STOPA || ((m_pFront[TileBelow].m_Index == TILE_STOPS || m_pFront[TileAbove].m_Index == TILE_STOPS) && m_pFront[TileBelow].m_Flags | ROTATION_180 | ROTATION_0))
			return true;
		if((m_pFront[TileOnTheRight].m_Index == TILE_STOP && m_pFront[TileOnTheRight].m_Flags == ROTATION_270) || (m_pFront[TileOnTheLeft].m_Index == TILE_STOP && m_pFront[TileOnTheLeft].m_Flags == ROTATION_90))
			return true;
		if((m_pFront[TileBelow].m_Index == TILE_STOP && m_pFront[TileBelow].m_Flags == ROTATION_0) || (m_pFront[TileAbove].m_Index == TILE_STOP && m_pFront[TileAbove].m_Flags == ROTATION_180))
			return true;
	}
	if(m_pDoor)
	{
		if(m_pDoor[TileOnTheRight].m_Index == TILE_STOPA || m_pDoor[TileOnTheLeft].m_Index == TILE_STOPA || ((m_pDoor[TileOnTheRight].m_Index == TILE_STOPS || m_pDoor[TileOnTheLeft].m_Index == TILE_STOPS)))
			return true;
		if(m_pDoor[TileBelow].m_Index == TILE_STOPA || m_pDoor[TileAbove].m_Index == TILE_STOPA || ((m_pDoor[TileBelow].m_Index == TILE_STOPS || m_pDoor[TileAbove].m_Index == TILE_STOPS) && m_pDoor[TileBelow].m_Flags | ROTATION_180 | ROTATION_0))
			return true;
		if((m_pDoor[TileOnTheRight].m_Index == TILE_STOP && m_pDoor[TileOnTheRight].m_Flags == ROTATION_270) || (m_pDoor[TileOnTheLeft].m_Index == TILE_STOP && m_pDoor[TileOnTheLeft].m_Flags == ROTATION_90))
			return true;
		if((m_pDoor[TileBelow].m_Index == TILE_STOP && m_pDoor[TileBelow].m_Flags == ROTATION_0) || (m_pDoor[TileAbove].m_Index == TILE_STOP && m_pDoor[TileAbove].m_Flags == ROTATION_180))
			return true;
	}
	return false;
}

static int TileIndexFromCoord(float Coord, int Size)
{
	if(!(Coord > 0.0f))
		return 0;
	return (int)std::min((double)Coord / 32.0, (double)(Size - 1));
}

int CCollision::GetMapIndex(vec2 Pos) const
{
	int Nx = TileIndexFromCoord(Pos.x, m_Width);
	int Ny = TileIndexFromCoord(Pos.y, m_Height);
	int Index = Ny * m_Width + Nx;

	if(TileExists(Index))
		return Index;
	else
		return -1;
}

std::vector<int> CCollision::GetMapIndices(vec2 PrevPos, vec2 Pos, unsigned MaxIndices) const
{
	std::vector<int> vIndices;
	float d = distance(PrevPos, Pos);
	int End(d + 1);
	if(!d)
	{
		int Nx = std::clamp((int)Pos.x / 32, 0, m_Width - 1);
		int Ny = std::clamp((int)Pos.y / 32, 0, m_Height - 1);
		int Index = Ny * m_Width + Nx;

		if(TileExists(Index))
		{
			vIndices.push_back(Index);
			return vIndices;
		}
		else
			return vIndices;
	}
	else
	{
		int LastIndex = 0;
		for(int i = 0; i < End; i++)
		{
			float a = i / d;
			vec2 Tmp = mix(PrevPos, Pos, a);
			int Nx = std::clamp((int)Tmp.x / 32, 0, m_Width - 1);
			int Ny = std::clamp((int)Tmp.y / 32, 0, m_Height - 1);
			int Index = Ny * m_Width + Nx;
			if(TileExists(Index) && LastIndex != Index)
			{
				if(MaxIndices && vIndices.size() > MaxIndices)
					return vIndices;
				vIndices.push_back(Index);
				LastIndex = Index;
			}
		}

		return vIndices;
	}
}

vec2 CCollision::GetPos(int Index) const
{
	if(Index < 0)
		return vec2(0, 0);

	int x = Index % m_Width;
	int y = Index / m_Width;
	return vec2(x * 32 + 16, y * 32 + 16);
}

int CCollision::GetTileIndex(int Index) const
{
	if(Index < 0)
		return 0;
	return m_pTiles[Index].m_Index;
}

int CCollision::GetFrontTileIndex(int Index) const
{
	if(Index < 0 || !m_pFront)
		return 0;
	return m_pFront[Index].m_Index;
}

int CCollision::GetTileFlags(int Index) const
{
	if(Index < 0)
		return 0;
	return m_pTiles[Index].m_Flags;
}

int CCollision::GetFrontTileFlags(int Index) const
{
	if(Index < 0 || !m_pFront)
		return 0;
	return m_pFront[Index].m_Flags;
}

int CCollision::GetIndex(int Nx, int Ny) const
{
	return m_pTiles[Ny * m_Width + Nx].m_Index;
}

int CCollision::GetIndex(vec2 PrevPos, vec2 Pos) const
{
	float Distance = distance(PrevPos, Pos);

	if(!Distance)
	{
		int Nx = std::clamp((int)Pos.x / 32, 0, m_Width - 1);
		int Ny = std::clamp((int)Pos.y / 32, 0, m_Height - 1);

		if((m_pTele) ||
			(m_pSpeedup && m_pSpeedup[Ny * m_Width + Nx].m_Force > 0))
		{
			return Ny * m_Width + Nx;
		}
	}

	const int DistanceRounded = std::ceil(Distance);
	for(int i = 0; i < DistanceRounded; i++)
	{
		float a = (float)i / Distance;
		vec2 Tmp = mix(PrevPos, Pos, a);
		int Nx = std::clamp((int)Tmp.x / 32, 0, m_Width - 1);
		int Ny = std::clamp((int)Tmp.y / 32, 0, m_Height - 1);
		if((m_pTele) ||
			(m_pSpeedup && m_pSpeedup[Ny * m_Width + Nx].m_Force > 0))
		{
			return Ny * m_Width + Nx;
		}
	}

	return -1;
}

int CCollision::GetFrontIndex(int Nx, int Ny) const
{
	if(!m_pFront)
		return 0;
	return m_pFront[Ny * m_Width + Nx].m_Index;
}

int CCollision::GetFrontTile(int x, int y) const
{
	if(!m_pFront)
		return 0;
	int Nx = std::clamp(x / 32, 0, m_Width - 1);
	int Ny = std::clamp(y / 32, 0, m_Height - 1);
	if(m_pFront[Ny * m_Width + Nx].m_Index == TILE_DEATH || m_pFront[Ny * m_Width + Nx].m_Index == TILE_NOLASER)
		return m_pFront[Ny * m_Width + Nx].m_Index;
	else
		return 0;
}

int CCollision::Entity(int x, int y, int Layer) const
{
	if(x < 0 || x >= m_Width || y < 0 || y >= m_Height)
		return 0;

	const int Index = y * m_Width + x;
	switch(Layer)
	{
	case LAYER_GAME:
		return m_pTiles[Index].m_Index - ENTITY_OFFSET;
	case LAYER_FRONT:
		return m_pFront[Index].m_Index - ENTITY_OFFSET;
	case LAYER_SWITCH:
		return m_pSwitch[Index].m_Type - ENTITY_OFFSET;
	case LAYER_TELE:
		return m_pTele[Index].m_Type - ENTITY_OFFSET;
	case LAYER_SPEEDUP:
		return m_pSpeedup[Index].m_Type - ENTITY_OFFSET;
	case LAYER_TUNE:
		return m_pTune[Index].m_Type - ENTITY_OFFSET;
	default:
		dbg_assert_failed("Invalid Layer: %d", Layer);
	}
}

void CCollision::SetCollisionAt(float x, float y, int Index)
{
	int Nx = std::clamp(round_to_int(x) / 32, 0, m_Width - 1);
	int Ny = std::clamp(round_to_int(y) / 32, 0, m_Height - 1);

	m_pTiles[Ny * m_Width + Nx].m_Index = Index;
}

void CCollision::SetDoorCollisionAt(float x, float y, unsigned char Type, unsigned char Flags, unsigned char Number)
{
	if(!m_pDoor)
		return;
	int Nx = std::clamp(round_to_int(x) / 32, 0, m_Width - 1);
	int Ny = std::clamp(round_to_int(y) / 32, 0, m_Height - 1);

	m_pDoor[Ny * m_Width + Nx].m_Index = Type;
	m_pDoor[Ny * m_Width + Nx].m_Flags = Flags;
	m_pDoor[Ny * m_Width + Nx].m_Number = Number;
}

void CCollision::GetDoorTile(int Index, CDoorTile *pDoorTile) const
{
	if(!m_pDoor || Index < 0 || !m_pDoor[Index].m_Index)
	{
		pDoorTile->m_Index = 0;
		pDoorTile->m_Flags = 0;
		pDoorTile->m_Number = 0;
		return;
	}
	*pDoorTile = m_pDoor[Index];
}

void ThroughOffset(vec2 Pos0, vec2 Pos1, int *pOffsetX, int *pOffsetY)
{
	float x = Pos0.x - Pos1.x;
	float y = Pos0.y - Pos1.y;
	if(absolute(x) > absolute(y))
	{
		if(x < 0)
		{
			*pOffsetX = -32;
			*pOffsetY = 0;
		}
		else
		{
			*pOffsetX = 32;
			*pOffsetY = 0;
		}
	}
	else
	{
		if(y < 0)
		{
			*pOffsetX = 0;
			*pOffsetY = -32;
		}
		else
		{
			*pOffsetX = 0;
			*pOffsetY = 32;
		}
	}
}

int CCollision::IntersectNoLaser(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	float Distance = distance(Pos0, Pos1);
	vec2 Last = Pos0;

	const int DistanceRounded = std::ceil(Distance);
	for(int i = 0; i < DistanceRounded; i++)
	{
		float a = i / Distance;
		vec2 Pos = mix(Pos0, Pos1, a);
		int Nx = std::clamp(round_to_int(Pos.x) / 32, 0, m_Width - 1);
		int Ny = std::clamp(round_to_int(Pos.y) / 32, 0, m_Height - 1);
		if(GetIndex(Nx, Ny) == TILE_SOLID || GetIndex(Nx, Ny) == TILE_NOHOOK || GetIndex(Nx, Ny) == TILE_NOLASER || GetFrontIndex(Nx, Ny) == TILE_NOLASER)
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			if(GetFrontIndex(Nx, Ny) == TILE_NOLASER)
				return GetFrontCollisionAt(Pos.x, Pos.y);
			else
				return GetCollisionAt(Pos.x, Pos.y);
		}
		Last = Pos;
	}
	if(pOutCollision)
		*pOutCollision = Pos1;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos1;
	return 0;
}

int CCollision::IntersectNoLaserNoWalls(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	float Distance = distance(Pos0, Pos1);
	vec2 Last = Pos0;

	const int DistanceRounded = std::ceil(Distance);
	for(int i = 0; i < DistanceRounded; i++)
	{
		float a = (float)i / Distance;
		vec2 Pos = mix(Pos0, Pos1, a);
		if(IsNoLaser(round_to_int(Pos.x), round_to_int(Pos.y)) || IsFrontNoLaser(round_to_int(Pos.x), round_to_int(Pos.y)))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			if(IsNoLaser(round_to_int(Pos.x), round_to_int(Pos.y)))
				return GetCollisionAt(Pos.x, Pos.y);
			else
				return GetFrontCollisionAt(Pos.x, Pos.y);
		}
		Last = Pos;
	}
	if(pOutCollision)
		*pOutCollision = Pos1;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos1;
	return 0;
}

int CCollision::IntersectAir(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const
{
	float Distance = distance(Pos0, Pos1);
	vec2 Last = Pos0;

	const int DistanceRounded = std::ceil(Distance);
	for(int i = 0; i < DistanceRounded; i++)
	{
		float a = (float)i / Distance;
		vec2 Pos = mix(Pos0, Pos1, a);
		if(IsSolid(round_to_int(Pos.x), round_to_int(Pos.y)) || (!GetTile(round_to_int(Pos.x), round_to_int(Pos.y)) && !GetFrontTile(round_to_int(Pos.x), round_to_int(Pos.y))))
		{
			if(pOutCollision)
				*pOutCollision = Pos;
			if(pOutBeforeCollision)
				*pOutBeforeCollision = Last;
			if(!GetTile(round_to_int(Pos.x), round_to_int(Pos.y)) && !GetFrontTile(round_to_int(Pos.x), round_to_int(Pos.y)))
				return -1;
			else if(!GetTile(round_to_int(Pos.x), round_to_int(Pos.y)))
				return GetTile(round_to_int(Pos.x), round_to_int(Pos.y));
			else
				return GetFrontTile(round_to_int(Pos.x), round_to_int(Pos.y));
		}
		Last = Pos;
	}
	if(pOutCollision)
		*pOutCollision = Pos1;
	if(pOutBeforeCollision)
		*pOutBeforeCollision = Pos1;
	return 0;
}

int CCollision::IsTimeCheckpoint(int Index) const
{
	if(Index < 0)
		return -1;

	int z = m_pTiles[Index].m_Index;
	if(z >= TILE_TIME_CHECKPOINT_FIRST && z <= TILE_TIME_CHECKPOINT_LAST)
		return z - TILE_TIME_CHECKPOINT_FIRST;
	return -1;
}

int CCollision::IsFrontTimeCheckpoint(int Index) const
{
	if(Index < 0 || !m_pFront)
		return -1;

	int z = m_pFront[Index].m_Index;
	if(z >= TILE_TIME_CHECKPOINT_FIRST && z <= TILE_TIME_CHECKPOINT_LAST)
		return z - TILE_TIME_CHECKPOINT_FIRST;
	return -1;
}

vec2 CCollision::TeleAllGet(int Number, size_t Offset)
{
	if(m_TeleIns.contains(Number))
	{
		if(m_TeleIns[Number].size() > Offset)
			return m_TeleIns[Number][Offset];
		else
			Offset -= m_TeleIns[Number].size();
	}
	if(m_TeleOuts.contains(Number))
	{
		if(m_TeleOuts[Number].size() > Offset)
			return m_TeleOuts[Number][Offset];
		else
			Offset -= m_TeleOuts[Number].size();
	}
	if(m_TeleCheckOuts.contains(Number))
	{
		if(m_TeleCheckOuts[Number].size() > Offset)
			return m_TeleCheckOuts[Number][Offset];
		else
			Offset -= m_TeleCheckOuts[Number].size();
	}
	if(m_TeleOthers.contains(Number))
	{
		if(m_TeleOthers[Number].size() > Offset)
			return m_TeleOthers[Number][Offset];
	}
	return vec2(-1, -1);
}

size_t CCollision::TeleAllSize(int Number)
{
	size_t Total = 0;
	if(m_TeleIns.contains(Number))
		Total += m_TeleIns[Number].size();
	if(m_TeleOuts.contains(Number))
		Total += m_TeleOuts[Number].size();
	if(m_TeleCheckOuts.contains(Number))
		Total += m_TeleCheckOuts[Number].size();
	if(m_TeleOthers.contains(Number))
		Total += m_TeleOthers[Number].size();
	return Total;
}

// <FoxNet

void CCollision::UnloadQuads()
{
	m_vQuads.clear();
	m_vAnimatedQuadIndices.clear();
	m_HasSolidQuads = false;
	m_vQuadGridStart.clear();
	m_vQuadGridIndices.clear();
	m_vQuadGridFill.clear();
	m_QuadGridWidth = 0;
	m_QuadGridHeight = 0;
	m_QuadGridValid = false;
}

void CCollision::AddQuad(CQuadData &QuadData, int TileIndex)
{
	CColQuadData QuadDataCopy;
	static_cast<CQuadData &>(QuadDataCopy) = QuadData;
	QuadDataCopy.m_TileIndex = TileIndex;

	m_vQuads.push_back(QuadDataCopy);
	if(QuadDataCopy.m_Animated)
		m_vAnimatedQuadIndices.push_back((int)m_vQuads.size() - 1);

	m_HasSolidQuads = true;
	m_QuadGridValid = false;
}

void CCollision::UpdateQuads(bool UseMovingTiles, double Time)
{
	m_UseMovingTiles = UseMovingTiles;
	if(!m_UseMovingTiles)
		return;

	if(m_vQuads.empty())
		return;

	if(!m_vAnimatedQuadIndices.empty())
	{
		// Updated in place: UpdatePositionEnvelope takes the pivot and the angle it is about
		// to replace into m_PrevPivot and m_PrevAngle first, which is everything anything
		// needs of the previous tick
		for(int QuadIndex : m_vAnimatedQuadIndices)
		{
			CColQuadData &QuadData = m_vQuads[QuadIndex];

			QuadData.UpdatePositionEnvelope(Time, Layers()->Map());

			QuadData.UpdateAabb();
		}

		m_QuadGridValid = false;
	}

	if(!m_QuadGridValid)
		RebuildQuadGrid();
}

const CColQuadData *CCollision::Quad(int QuadId) const
{
	if(!m_UseMovingTiles || QuadId < 0 || (size_t)QuadId >= m_vQuads.size())
		return nullptr;
	return &m_vQuads[QuadId];
}

void CCollision::RebuildQuadGrid()
{
	m_QuadGridValid = false;
	m_vQuadGridStart.clear();
	m_vQuadGridIndices.clear();
	m_QuadGridWidth = 0;
	m_QuadGridHeight = 0;

	if(m_vQuads.empty())
		return;

	m_QuadsAabbMin = m_vQuads[0].m_AabbMin;
	m_QuadsAabbMax = m_vQuads[0].m_AabbMax;
	for(const CColQuadData &QuadData : m_vQuads)
	{
		m_QuadsAabbMin.x = std::min(m_QuadsAabbMin.x, QuadData.m_AabbMin.x);
		m_QuadsAabbMin.y = std::min(m_QuadsAabbMin.y, QuadData.m_AabbMin.y);
		m_QuadsAabbMax.x = std::max(m_QuadsAabbMax.x, QuadData.m_AabbMax.x);
		m_QuadsAabbMax.y = std::max(m_QuadsAabbMax.y, QuadData.m_AabbMax.y);
	}

	// A handful of quads spread over a whole map would ask for a huge grid, so the cells
	// grow until the grid fits a fixed budget instead
	const vec2 Extent = m_QuadsAabbMax - m_QuadsAabbMin;
	m_QuadGridCellSize = ms_QuadGridMinCellSize;
	while(true)
	{
		m_QuadGridWidth = std::max(1, (int)(Extent.x / m_QuadGridCellSize) + 1);
		m_QuadGridHeight = std::max(1, (int)(Extent.y / m_QuadGridCellSize) + 1);
		if((int64_t)m_QuadGridWidth * (int64_t)m_QuadGridHeight <= ms_QuadGridMaxCells)
			break;
		m_QuadGridCellSize *= 2.0f;
	}

	const auto CellRange = [&](const CColQuadData &QuadData, int *pX0, int *pY0, int *pX1, int *pY1) {
		*pX0 = std::clamp((int)((QuadData.m_AabbMin.x - m_QuadsAabbMin.x) / m_QuadGridCellSize), 0, m_QuadGridWidth - 1);
		*pX1 = std::clamp((int)((QuadData.m_AabbMax.x - m_QuadsAabbMin.x) / m_QuadGridCellSize), 0, m_QuadGridWidth - 1);
		*pY0 = std::clamp((int)((QuadData.m_AabbMin.y - m_QuadsAabbMin.y) / m_QuadGridCellSize), 0, m_QuadGridHeight - 1);
		*pY1 = std::clamp((int)((QuadData.m_AabbMax.y - m_QuadsAabbMin.y) / m_QuadGridCellSize), 0, m_QuadGridHeight - 1);
	};

	// Counting sort into one flat array, so no bucket needs an allocation of its own
	const int NumCells = m_QuadGridWidth * m_QuadGridHeight;
	m_vQuadGridStart.assign(NumCells + 1, 0);
	for(const CColQuadData &QuadData : m_vQuads)
	{
		int X0, Y0, X1, Y1;
		CellRange(QuadData, &X0, &Y0, &X1, &Y1);
		for(int y = Y0; y <= Y1; y++)
			for(int x = X0; x <= X1; x++)
				m_vQuadGridStart[y * m_QuadGridWidth + x + 1]++;
	}
	for(int Cell = 0; Cell < NumCells; Cell++)
		m_vQuadGridStart[Cell + 1] += m_vQuadGridStart[Cell];

	m_vQuadGridIndices.resize(m_vQuadGridStart[NumCells]);
	m_vQuadGridFill.assign(m_vQuadGridStart.begin(), m_vQuadGridStart.end() - 1);
	for(size_t QuadIndex = 0; QuadIndex < m_vQuads.size(); QuadIndex++)
	{
		int X0, Y0, X1, Y1;
		CellRange(m_vQuads[QuadIndex], &X0, &Y0, &X1, &Y1);
		for(int y = Y0; y <= Y1; y++)
			for(int x = X0; x <= X1; x++)
				m_vQuadGridIndices[m_vQuadGridFill[y * m_QuadGridWidth + x]++] = (int)QuadIndex;
	}

	m_QuadGridValid = true;
}

int CCollision::GetGroundQuadIdAt(vec2 Pos, float Size) const
{
	if(!m_UseMovingTiles || !m_HasSolidQuads || m_vQuads.empty())
		return -1;

	const vec2 FeetPos = vec2(Pos.x, Pos.y + Size / 2 + 5);
	// The better physics move characters before anything asks this, so they are where the quads are
	const bool Smooth = SmoothSolids();

	for(size_t QuadId = 0; QuadId < m_vQuads.size(); QuadId++)
	{
		const CColQuadData &QuadData = m_vQuads[QuadId];

		// At the character rather than at the probe, so this is the same velocity the callers
		// go on to hand over, see CCollidableZone::HandleSolidQuads
		const vec2 QuadMotion = Smooth ? vec2(0.0f, 0.0f) : QuadData.MotionAt(Pos);

		/*
		 * The whole line the feet stand on, not only the two ends of it: a quad narrower than
		 * the stance passes between them and the character is underfoot nothing. Holding either
		 * end still counts, since a line with an end inside the quad crosses it, so this never
		 * takes a grounding away. Behind the same setting as the box test, since both decide
		 * where a tee stands on a quad, see sv_quad_solid_box.
		 */
		const vec2 Left = FeetPos + vec2(-Size / 2, 0.0f) + QuadMotion;
		const vec2 Right = FeetPos + vec2(Size / 2, 0.0f) + QuadMotion;
		const vec2 aPoints[4] = {QuadData.m_aPoints[0], QuadData.m_aPoints[1], QuadData.m_aPoints[2], QuadData.m_aPoints[3]};

		if(!g_Config.m_SvQuadSolidBox && !Smooth)
		{
			// The two ends alone, as this always asked
			const vec2 aProbes[2] = {Right, Left};
			for(const vec2 &Probe : aProbes)
			{
				if(!QuadData.AabbContains(Probe))
					continue;
				if(InsideQuadrilateral(Probe, aPoints))
					return (int)QuadId;
			}
			continue;
		}

		if(std::max(Left.x, Right.x) < QuadData.m_AabbMin.x || std::min(Left.x, Right.x) > QuadData.m_AabbMax.x)
			continue;
		if(std::max(Left.y, Right.y) < QuadData.m_AabbMin.y || std::min(Left.y, Right.y) > QuadData.m_AabbMax.y)
			continue;

		if(SegmentHitsQuadrilateral(Left, Right, aPoints))
			return (int)QuadId;
	}

	return -1;
}

/*
 * Walked rather than taken through the grid on purpose: a box reaches several cells, so a grid
 * answer would need deduping, and every map that uses these layers has a dozen quads at most --
 * below which a bounds compare each is the cheaper answer anyway, see CQuadZone::ms_GridMinQuads.
 * Index order, so the first hit is the lowest, which is what every other lookup here answers with.
 */
int CCollision::GetQuadIdOverlapping(vec2 Pos, vec2 Size) const
{
	if(!m_UseMovingTiles || m_vQuads.empty())
		return -1;

	// Where the box will be once it is rounded, see quad_solids.cpp
	if(SmoothSolids())
		Pos = vec2(round_to_int(Pos.x), round_to_int(Pos.y));

	// Nearly every box is nowhere near a quad and stops on these four compares, which matters
	// because MoveBox asks this of every sub-step of every entity
	if(m_QuadGridValid &&
		(Pos.x + Size.x < m_QuadsAabbMin.x || Pos.x - Size.x > m_QuadsAabbMax.x ||
			Pos.y + Size.y < m_QuadsAabbMin.y || Pos.y - Size.y > m_QuadsAabbMax.y))
		return -1;

	for(int QuadId = 0; QuadId < (int)m_vQuads.size(); QuadId++)
	{
		const CColQuadData &QuadData = m_vQuads[QuadId];
		if(!QuadData.AabbIntersects(Pos, Size))
			continue;

		const vec2 aPoints[4] = {QuadData.m_aPoints[0], QuadData.m_aPoints[1], QuadData.m_aPoints[2], QuadData.m_aPoints[3]};
		if(InsideQuadrilateral(Pos, aPoints, Size))
			return QuadId;
	}

	return -1;
}

void CCollision::QueryQuads(vec2 Min, vec2 Max, std::vector<int> &vOut) const
{
	vOut.clear();
	if(!m_UseMovingTiles || m_vQuads.empty())
		return;

	const auto Overlaps = [&](int QuadId) {
		const CColQuadData &QuadData = m_vQuads[QuadId];
		return QuadData.m_AabbMax.x >= Min.x && QuadData.m_AabbMin.x <= Max.x && QuadData.m_AabbMax.y >= Min.y && QuadData.m_AabbMin.y <= Max.y;
	};

	if(!m_QuadGridValid)
	{
		for(int QuadId = 0; QuadId < (int)m_vQuads.size(); QuadId++)
			if(Overlaps(QuadId))
				vOut.push_back(QuadId);
		return;
	}

	if(Max.x < m_QuadsAabbMin.x || Min.x > m_QuadsAabbMax.x || Max.y < m_QuadsAabbMin.y || Min.y > m_QuadsAabbMax.y)
		return;

	const int X0 = std::clamp((int)((Min.x - m_QuadsAabbMin.x) / m_QuadGridCellSize), 0, m_QuadGridWidth - 1);
	const int X1 = std::clamp((int)((Max.x - m_QuadsAabbMin.x) / m_QuadGridCellSize), 0, m_QuadGridWidth - 1);
	const int Y0 = std::clamp((int)((Min.y - m_QuadsAabbMin.y) / m_QuadGridCellSize), 0, m_QuadGridHeight - 1);
	const int Y1 = std::clamp((int)((Max.y - m_QuadsAabbMin.y) / m_QuadGridCellSize), 0, m_QuadGridHeight - 1);
	for(int y = Y0; y <= Y1; y++)
	{
		for(int x = X0; x <= X1; x++)
		{
			const int Cell = y * m_QuadGridWidth + x;
			for(int i = m_vQuadGridStart[Cell]; i < m_vQuadGridStart[Cell + 1]; i++)
				if(Overlaps(m_vQuadGridIndices[i]))
					vOut.push_back(m_vQuadGridIndices[i]);
		}
	}

	std::sort(vOut.begin(), vOut.end());
	vOut.erase(std::unique(vOut.begin(), vOut.end()), vOut.end());
}

int CCollision::GetQuadIdAt(vec2 Pos) const
{
	if(!m_UseMovingTiles || m_vQuads.empty())
		return -1;

	const auto Contains = [&](int QuadId) {
		const CColQuadData &QuadData = m_vQuads[QuadId];
		if(!QuadData.AabbContains(Pos))
			return false;

		const vec2 aPoints[4] = {QuadData.m_aPoints[0], QuadData.m_aPoints[1], QuadData.m_aPoints[2], QuadData.m_aPoints[3]};
		return InsideQuadrilateral(Pos, aPoints);
	};

	if(!m_QuadGridValid)
	{
		for(int QuadId = 0; QuadId < (int)m_vQuads.size(); QuadId++)
			if(Contains(QuadId))
				return QuadId;
		return -1;
	}

	// Nearly every probe is nowhere near a quad and stops on these four compares
	if(Pos.x < m_QuadsAabbMin.x || Pos.x > m_QuadsAabbMax.x || Pos.y < m_QuadsAabbMin.y || Pos.y > m_QuadsAabbMax.y)
		return -1;

	const int CellX = std::clamp((int)((Pos.x - m_QuadsAabbMin.x) / m_QuadGridCellSize), 0, m_QuadGridWidth - 1);
	const int CellY = std::clamp((int)((Pos.y - m_QuadsAabbMin.y) / m_QuadGridCellSize), 0, m_QuadGridHeight - 1);
	const int Cell = CellY * m_QuadGridWidth + CellX;

	// A quad containing Pos always covers this cell, and the bucket is in index order, so the
	// first hit here is the same quad a walk of the whole list would have answered with
	for(int i = m_vQuadGridStart[Cell]; i < m_vQuadGridStart[Cell + 1]; i++)
	{
		if(Contains(m_vQuadGridIndices[i]))
			return m_vQuadGridIndices[i];
	}
	return -1;
}

bool CCollision::GetQuadBounceDir(int QuadId, vec2 From, vec2 CollisionPos, vec2 Dir, vec2 *pOutDir) const
{
	const CColQuadData *pQuad = Quad(QuadId);
	if(!pQuad || !pOutDir)
		return false;

	vec2 Incoming = CollisionPos - From;
	if(length_squared(Incoming) <= 1e-6f)
		Incoming = Dir;
	if(length_squared(Incoming) <= 1e-6f)
		return false;
	Incoming = normalize(Incoming);

	const vec2 aPoints[4] = {pQuad->m_aPoints[0], pQuad->m_aPoints[1], pQuad->m_aPoints[2], pQuad->m_aPoints[3]};

	bool Found = false;
	float BestDist2 = 0.0f;
	float BestImpact = 0.0f;
	vec2 BestNormal = vec2(0.0f, 0.0f);

	for(int i = 0; i < 4; i++)
	{
		const vec2 FromPoint = aPoints[i];
		const vec2 ToPoint = aPoints[(i + 1) % 4];
		const vec2 Edge = ToPoint - FromPoint;
		if(length_squared(Edge) <= 1e-6f)
			continue;

		vec2 ClosestPoint;
		if(!closest_point_on_line(FromPoint, ToPoint, CollisionPos, ClosestPoint))
			continue;

		vec2 Normal = normalize(vec2(-Edge.y, Edge.x));
		if(dot(Incoming, Normal) > 0.0f)
			Normal = -Normal;

		const float Impact = -dot(Incoming, Normal);
		const float Dist2 = length_squared(ClosestPoint - CollisionPos);
		if(!Found || Dist2 < BestDist2 - 0.01f || (absolute(Dist2 - BestDist2) <= 0.01f && Impact > BestImpact))
		{
			BestDist2 = Dist2;
			BestImpact = Impact;
			BestNormal = Normal;
			Found = true;
		}
	}

	if(!Found)
		return false;

	vec2 Reflected = Dir - BestNormal * (2.0f * dot(Dir, BestNormal));
	if(length_squared(Reflected) <= 1e-6f)
		return false;

	*pOutDir = normalize(Reflected);
	return true;
}

// FoxNet>
