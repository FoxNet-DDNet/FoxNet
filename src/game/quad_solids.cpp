// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later

/*
 * The better physics for solid quads, for maps with sv_quad_solid_smooth 1. Without it they stay as
 * they always were, since maps can depend on that.
 *
 * A character takes part in the whole movement of what it stands on, walks up and down slopes, and
 * is pushed to the side where it was, but never through tiles. The map editor has the same code in
 * crates/physics/src/solids.rs, so both should stay the same. Everything is tested at whole
 * numbers, where characters are after each tick, so rounding never puts them into a quad.
 */

#include "collision.h"

#include <base/math.h>
#include <base/vmath.h>

#include <engine/shared/config.h>

#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

// How far up or down a step to the side can lead, and how much of that in one tick, for each unit
static constexpr int STEP_HEIGHT = 2;
static constexpr float CLIMB = 1.2f;
// Surfaces that are steeper than those a character can climb. This is how much they look up.
static constexpr float STEEP = 0.62f;
// Pushing to one side can lead into the next quad
static constexpr int MAX_PUSHES = 4;

static vec2 Rounded(vec2 Pos)
{
	return vec2(round_to_int(Pos.x), round_to_int(Pos.y));
}

static bool TouchesBox(const CColQuadData &Quad, vec2 Pos, vec2 HalfSize)
{
	const vec2 aPoints[4] = {Quad.m_aPoints[0], Quad.m_aPoints[1], Quad.m_aPoints[2], Quad.m_aPoints[3]};
	return Quad.AabbIntersects(Pos, HalfSize) && InsideQuadrilateral(Pos, aPoints, HalfSize);
}

namespace
{
	struct SWayOut
	{
		vec2 m_Direction;
		// How far it is to leave the quad there
		float m_Depth;
		// How far away it was in that direction before the quad moved
		float m_Before;
	};
	using CWaysOut = std::array<SWayOut, 8>;
}

// How far a box is away from a quad in a direction, negative if they overlap
static float Gap(const vec2 (&aPoints)[4], vec2 Pos, vec2 HalfSize, vec2 Direction)
{
	float End = std::numeric_limits<float>::lowest();
	for(const vec2 &Point : aPoints)
		End = std::max(End, dot(Point, Direction));
	return dot(Pos, Direction) - absolute(Direction.x) * HalfSize.x - absolute(Direction.y) * HalfSize.y - End;
}

static int WaysOut(const CColQuadData &Quad, vec2 Pos, vec2 HalfSize, CWaysOut &aWays)
{
	vec2 aNow[4];
	vec2 aBefore[4];
	for(int i = 0; i < 4; i++)
	{
		aNow[i] = Quad.m_aPoints[i];
		aBefore[i] = aNow[i];
		if(!Quad.m_Teleported)
			aBefore[i] = Quad.m_PrevPivot + RotateVec(RotateVec(aNow[i] - Quad.m_aPoints[4], -Quad.m_Angle), Quad.m_PrevAngle);
	}

	int Num = 0;
	const auto Add = [&](vec2 Direction, vec2 DirectionBefore) {
		aWays[Num++] = {Direction, -Gap(aNow, Pos, HalfSize, Direction), Gap(aBefore, Pos, HalfSize, DirectionBefore)};
	};

	const vec2 aFlat[] = {vec2(0, -1), vec2(1, 0), vec2(-1, 0), vec2(0, 1)};
	for(const vec2 &Direction : aFlat)
		Add(Direction, Direction);
	for(int i = 0; i < 4; i++)
	{
		const int Next = (i + 1) % 4;
		const vec2 Side = aNow[Next] - aNow[i];
		if(dot(Side, Side) <= 1e-6f)
			continue;
		const vec2 SideBefore = aBefore[Next] - aBefore[i];
		Add(normalize(vec2(Side.y, -Side.x)), normalize(vec2(SideBefore.y, -SideBefore.x)));
	}
	return Num;
}

// Several maps can run at once, and one of them must not change how the others play
bool CCollision::SmoothSolids() const
{
	return m_MapSmoothSolids < 0 ? g_Config.m_SvQuadSolidSmooth != 0 : m_MapSmoothSolids != 0;
}

bool CCollision::HitsTiles(vec2 Pos, vec2 Size) const
{
	const vec2 HalfSize = Size * 0.5f;
	for(const vec2 &Corner : {vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(1, 1)})
	{
		const int Index = GetTile(round_to_int(Pos.x + HalfSize.x * Corner.x), round_to_int(Pos.y + HalfSize.y * Corner.y));
		if(Index == TILE_SOLID || Index == TILE_NOHOOK)
			return true;
	}
	return false;
}

int CCollision::GetGroundQuadIdBefore(vec2 Pos, float Size) const
{
	// Not something beside it
	const vec2 End = vec2(Size / 2 - 0.1f, 0.0f);
	const vec2 Feet = Pos + vec2(0.0f, Size / 2 + 5);
	for(int QuadId : m_vAnimatedQuadIndices)
	{
		const CColQuadData &Quad = m_vQuads[QuadId];
		const vec2 Left = Feet - End + Quad.MotionAt(Feet - End);
		const vec2 Right = Feet + End + Quad.MotionAt(Feet + End);
		if(std::max(Left.x, Right.x) < Quad.m_AabbMin.x || std::min(Left.x, Right.x) > Quad.m_AabbMax.x ||
			std::max(Left.y, Right.y) < Quad.m_AabbMin.y || std::min(Left.y, Right.y) > Quad.m_AabbMax.y)
			continue;
		const vec2 aPoints[4] = {Quad.m_aPoints[0], Quad.m_aPoints[1], Quad.m_aPoints[2], Quad.m_aPoints[3]};
		if(SegmentHitsQuadrilateral(Left, Right, aPoints))
			return QuadId;
	}
	return -1;
}

// Where something has to go that a quad has moved into: to the side where it was, or if there are
// tiles, the shortest other way
bool CCollision::QuadWayOut(int QuadId, vec2 Pos, vec2 Size, vec2 *pOutPos, vec2 *pOutDirection) const
{
	const CColQuadData &Quad = m_vQuads[QuadId];
	const vec2 HalfSize = Size * 0.5f;
	CWaysOut aWays;
	const int Num = WaysOut(Quad, Pos, HalfSize, aWays);

	std::stable_sort(aWays.begin(), aWays.begin() + Num, [](const SWayOut &a, const SWayOut &b) { return a.m_Depth < b.m_Depth; });
	const auto First = std::max_element(aWays.begin(), aWays.begin() + Num, [](const SWayOut &a, const SWayOut &b) { return a.m_Before < b.m_Before; });
	if(First->m_Before >= -1.0f)
		std::rotate(aWays.begin(), First, First + 1);

	for(int i = 0; i < Num; i++)
	{
		const vec2 Direction = aWays[i].m_Direction;
		for(int Extra = 0; Extra <= 6; Extra++)
		{
			const vec2 To = Rounded(Pos + Direction * (std::max(aWays[i].m_Depth, 0.0f) + Extra * 0.5f));
			if(TouchesBox(Quad, To, HalfSize))
				continue;

			const int Steps = std::max((int)std::ceil(distance(Pos, To) / 8.0f), 1);
			bool Blocked = false;
			for(int Step = 1; Step <= Steps && !Blocked; Step++)
				Blocked = HitsTiles(mix(Pos, To, Step / (float)Steps), Size);
			if(Blocked)
				break;

			*pOutPos = To;
			*pOutDirection = Direction;
			return true;
		}
	}
	return false;
}

vec2 CCollision::RideQuads(vec2 Pos, vec2 Size, vec2 *pRest, vec2 *pCarry, bool *pCarried) const
{
	*pCarried = false;
	const vec2 Start = Pos;
	const int RiddenId = GetGroundQuadIdBefore(Pos, Size.x);
	if(RiddenId >= 0)
	{
		const vec2 Motion = m_vQuads[RiddenId].MotionAt(Pos + vec2(0.0f, Size.y * 0.5f));
		const vec2 Wanted = Motion + *pRest;
		const vec2 Step = Rounded(Wanted);
		*pRest = Wanted - Step;
		for(const vec2 &Part : {vec2(0.0f, Step.y), vec2(Step.x, 0.0f)})
		{
			const int Count = (int)length(Part);
			const vec2 One = Part * (1.0f / std::max(Count, 1));
			for(int i = 0; i < Count; i++)
			{
				if(HitsTiles(Pos + One, Size))
				{
					*pRest = vec2(0, 0);
					break;
				}
				Pos += One;
			}
		}
		// Who falls with it does not get faster by leaving it
		*pCarry = vec2(Motion.x, std::min(Motion.y, 0.0f));
		*pCarried = true;
	}
	else
	{
		*pRest = vec2(0, 0);
	}

	const vec2 HalfSize = Size * 0.5f;
	for(int Push = 0; Push < MAX_PUSHES; Push++)
	{
		int HitId = -1;
		for(int QuadId = 0; QuadId < (int)m_vQuads.size() && HitId < 0; QuadId++)
		{
			const CColQuadData &Quad = m_vQuads[QuadId];
			if((Pos != Start || Quad.MotionAt(Pos) != vec2(0, 0)) && TouchesBox(Quad, Pos, HalfSize))
				HitId = QuadId;
		}

		vec2 Direction;
		if(HitId < 0 || !QuadWayOut(HitId, Pos, Size, &Pos, &Direction))
			break;
		if(HitId != RiddenId)
		{
			*pCarry = Direction * std::max(dot(m_vQuads[HitId].MotionAt(Pos), Direction), 0.0f);
			*pCarried = true;
		}
	}
	return Pos;
}

// Where a box goes that falls on something that is too steep to stand on
bool CCollision::SlideOffQuad(int QuadId, vec2 From, float ToY, vec2 Size, vec2 *pOutPos) const
{
	const CColQuadData *pQuad = Quad(QuadId);
	if(!pQuad)
		return false;

	CWaysOut aWays;
	const int Num = WaysOut(*pQuad, vec2(From.x, ToY), Size * 0.5f, aWays);
	const vec2 Normal = std::min_element(aWays.begin(), aWays.begin() + Num, [](const SWayOut &a, const SWayOut &b) { return a.m_Depth < b.m_Depth; })->m_Direction;
	if(Normal.y >= 0.0f || Normal.y <= -STEEP)
		return false;

	const float Side = Normal.x < 0.0f ? -1.0f : 1.0f;
	for(const float Distance : {(ToY - From.y) * absolute(Normal.y / Normal.x), 1.0f})
	{
		const vec2 To = vec2(From.x + Side * Distance, ToY);
		if(!TestBox(To, Size))
		{
			*pOutPos = To;
			return true;
		}
	}
	return false;
}

// MoveBox for these physics. What carries a character has already done that, see RideQuads
bool CCollision::MoveBoxSmooth(vec2 *pInoutPos, vec2 *pInoutVel, vec2 Size, vec2 Elasticity, bool *pGrounded) const
{
	vec2 Pos = *pInoutPos;
	vec2 Vel = *pInoutVel;
	const float Distance = length(Vel);
	bool HitQuad = GetGroundQuadIdAt(Pos, Size.x) >= 0;
	if(!(Distance > 0.00001f))
		return HitQuad;

	bool Stands = Vel.y >= 0.0f && TestBox(Pos + vec2(0, STEP_HEIGHT), Size);
	float Climb = absolute(Vel.x) * CLIMB + STEP_HEIGHT;
	const int Max = (int)Distance;
	const float Fraction = 1.0f / (float)(Max + 1);
	const float ElasticityX = std::clamp(Elasticity.x, -1.0f, 1.0f);
	const float ElasticityY = std::clamp(Elasticity.y, -1.0f, 1.0f);

	for(int i = 0; i <= Max; i++)
	{
		if(Vel == vec2(0, 0))
			break;
		vec2 NewPos = Pos + Vel * Fraction;
		if(NewPos == Pos)
			break;

		int HitId = -1;
		if(TestBox(NewPos, Size, &HitId))
		{
			int BelowId = -1;
			int BesideId = -1;
			bool Below = TestBox(vec2(Pos.x, NewPos.y), Size, &BelowId);
			bool Beside = TestBox(vec2(NewPos.x, Pos.y), Size, &BesideId);
			// A real corner case
			if(!Below && !Beside)
			{
				Below = Beside = true;
				BelowId = BesideId = HitId;
			}
			HitQuad |= HitId >= 0 || BelowId >= 0 || BesideId >= 0;

			bool Sliding = false;
			if(Below)
			{
				vec2 SlidePos;
				if(BelowId >= 0 && Vel.y > 0.0f && SlideOffQuad(BelowId, Pos, NewPos.y, Size, &SlidePos))
				{
					NewPos = SlidePos;
					Sliding = true;
				}
				else
				{
					if(Vel.y > 0.0f)
					{
						if(pGrounded && (ElasticityY > 0.0f || BelowId >= 0))
							*pGrounded = true;
						Stands = true;
					}
					NewPos.y = Pos.y;
					Vel.y *= -ElasticityY;
				}
			}
			if(Beside && !Sliding)
			{
				const vec2 Foot = vec2(NewPos.x, round_to_int(Pos.y));
				int Step = 0;
				if(BesideId >= 0 && Stands)
				{
					for(int Try = 1; Try <= STEP_HEIGHT && Step == 0; Try++)
					{
						if(Try <= Climb && !TestBox(Foot - vec2(0, Try), Size))
							Step = Try;
					}
				}
				if(Step > 0)
				{
					Climb -= Step;
					NewPos = Foot - vec2(0, Step);
				}
				else
				{
					NewPos.x = Pos.x;
					Vel.x *= -ElasticityX;
				}
			}
		}
		else if(Stands && Vel.x != 0.0f && Vel.y >= 0.0f)
		{
			// Follows a slope down
			const vec2 Foot = vec2(NewPos.x, round_to_int(NewPos.y));
			Stands = false;
			for(int Try = 1; Try <= STEP_HEIGHT + 1 && !Stands; Try++)
			{
				if(TestBox(Foot + vec2(0, Try), Size))
				{
					NewPos = Foot + vec2(0, Try - 1);
					Vel.y = 0.0f;
					Stands = true;
				}
			}
		}
		Pos = NewPos;
	}

	*pInoutPos = Pos;
	*pInoutVel = Vel;
	return HitQuad;
}
