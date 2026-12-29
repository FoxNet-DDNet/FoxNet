// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_QUAD_DATA_H
#define GAME_QUAD_DATA_H

#include <base/vmath.h>

#include <engine/map.h>

#include <game/mapitems.h>

class CQuad;

// Passive quad zones only, minigames are not bucketed by type: see CZoneManager::FindMinigame
enum class EZoneType
{
	Freeze,
	Unfreeze,
	Death,
	StopA,
	CFRM,
	Hookable,
	Unhookable,
	Num,
};

class CQuadData
{
public:
	size_t m_MapIndex = 0;

	CQuad *m_pQuad = nullptr;

	vec2 m_aPoints[5] = {vec2(0, 0)}; // 4 corners + pivot
	vec2 m_aLocalPoints[5] = {vec2(0, 0)}; // the original points as defined in the map, used for animation

	bool m_Animated = false;
	float m_Angle = 0.0f;
	uint8_t m_SubType = 0;

	/*
	 * Where the pivot and the angle were on the previous tick. Any point of the quad can be
	 * followed from one tick to the next through these two, which is all anything needs to
	 * know how the quad moved under it, and it costs two values rather than a second copy
	 * of every quad on the map.
	 */
	vec2 m_PrevPivot = vec2(0, 0);
	float m_PrevAngle = 0.0f;

	/*
	 * Whether the quad was put somewhere else this tick rather than having travelled there. An
	 * envelope that loops back to its start, or steps from one point to the next, moves the quad
	 * without any speed behind it, and the tick's delta is then the whole jump: a platform that
	 * drifts left all cycle and snaps back hands out its entire travel as velocity to whatever
	 * stands on it. The three below are what it takes to tell the two apart, see
	 * UpdatePositionEnvelope.
	 */
	bool m_Teleported = true;
	double m_PrevMillis = -1.0;
	int m_PrevPointIndex = -1;
	bool m_PrevPointJumps = false;

	vec2 m_AabbMin = vec2(0, 0);
	vec2 m_AabbMax = vec2(0, 0);

	/*
	 * The narrowest way through this quad: the shortest of the two triangle halves' heights. It
	 * bounds how far apart the collision may sample a path before this quad could be stepped
	 * over, see CCollidableZone::SweepResolve. Rigid motion does not change it, so it is settled
	 * once at load even for a quad that moves.
	 */
	float m_Waist = 0.0f;

	void Init(CQuad *pQuad, IMap *pMap = nullptr);
	void UpdatePositionEnvelope(double GlobalTime, IMap *pMap);

	vec2 MotionAt(vec2 Pos) const
	{
		// A jump is not motion, so there is no speed to hand over
		if(m_Teleported)
			return vec2(0.0f, 0.0f);

		if(m_Angle == 0.0f && m_PrevAngle == 0.0f)
			return m_aPoints[4] - m_PrevPivot;

		const vec2 Local = RotateVec(Pos - m_PrevPivot, -m_PrevAngle);
		return (m_aPoints[4] + RotateVec(Local, m_Angle)) - Pos;
	}

	void UpdateAabb()
	{
		m_AabbMin = m_aPoints[0];
		m_AabbMax = m_aPoints[0];
		for(int i = 1; i < 4; i++)
		{
			if(m_aPoints[i].x < m_AabbMin.x)
				m_AabbMin.x = m_aPoints[i].x;
			if(m_aPoints[i].y < m_AabbMin.y)
				m_AabbMin.y = m_aPoints[i].y;
			if(m_aPoints[i].x > m_AabbMax.x)
				m_AabbMax.x = m_aPoints[i].x;
			if(m_aPoints[i].y > m_AabbMax.y)
				m_AabbMax.y = m_aPoints[i].y;
		}
	}
	bool AabbContains(const vec2 &Pos) const
	{
		return Pos.x >= m_AabbMin.x && Pos.x <= m_AabbMax.x && Pos.y >= m_AabbMin.y && Pos.y <= m_AabbMax.y;
	}
	bool AabbIntersects(const vec2 &Pos, const vec2 &Size) const
	{
		return Pos.x + Size.x >= m_AabbMin.x && Pos.x - Size.x <= m_AabbMax.x && Pos.y + Size.y >= m_AabbMin.y && Pos.y - Size.y <= m_AabbMax.y;
	}
};

#endif
