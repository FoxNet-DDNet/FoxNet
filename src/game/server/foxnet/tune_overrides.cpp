// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#include "tune_overrides.h"

#include <base/str.h>

#include <algorithm>

int CTuneOverrides::IndexOf(CTuneParam CTuningParams::*pParam)
{
	const CTuningParams &Tuning = CTuningParams::DEFAULT;
	return &(Tuning.*pParam) - reinterpret_cast<const CTuneParam *>(&Tuning);
}

int CTuneOverrides::IndexOf(const char *pName)
{
	for(int i = 0; i < CTuningParams::Num(); i++)
		if(str_comp_nocase(pName, CTuningParams::Name(i)) == 0)
			return i;
	return -1;
}

bool CTuneOverrides::IsSupported(int Index)
{
	if(Index < 0 || Index >= CTuningParams::Num())
		return false;

	static const int s_aZoneOnly[] = {
		IndexOf(&CTuningParams::m_GunCurvature),
		IndexOf(&CTuningParams::m_GunSpeed),
		IndexOf(&CTuningParams::m_ShotgunCurvature),
		IndexOf(&CTuningParams::m_ShotgunSpeed),
		IndexOf(&CTuningParams::m_ShotgunStrength),
		IndexOf(&CTuningParams::m_GrenadeCurvature),
		IndexOf(&CTuningParams::m_GrenadeSpeed),
		IndexOf(&CTuningParams::m_LaserBounceDelay),
		IndexOf(&CTuningParams::m_LaserBounceNum),
		IndexOf(&CTuningParams::m_LaserBounceCost),
		IndexOf(&CTuningParams::m_ExplosionStrength),
		IndexOf(&CTuningParams::m_MovingTiles),
	};
	return std::find(std::begin(s_aZoneOnly), std::end(s_aZoneOnly), Index) == std::end(s_aZoneOnly);
}

bool CTuneOverrides::Set(ETuneSource Source, int Index, ETuneOp Op, float Value)
{
	for(CEntry &Entry : m_vEntries)
	{
		if(Entry.m_Source != Source || Entry.m_Index != Index)
			continue;
		if(Entry.m_Op == Op && Entry.m_Value == Value)
			return false;
		Entry.m_Op = Op;
		Entry.m_Value = Value;
		return true;
	}

	const auto Pos = std::upper_bound(m_vEntries.begin(), m_vEntries.end(), Source, [](ETuneSource Lhs, const CEntry &Rhs) { return Lhs < Rhs.m_Source; });
	m_vEntries.insert(Pos, {Source, Index, Op, Value});
	return true;
}

bool CTuneOverrides::Reset(ETuneSource Source, int Index)
{
	return std::erase_if(m_vEntries, [&](const CEntry &Entry) { return Entry.m_Source == Source && Entry.m_Index == Index; }) > 0;
}

bool CTuneOverrides::Reset(ETuneSource Source)
{
	return std::erase_if(m_vEntries, [&](const CEntry &Entry) { return Entry.m_Source == Source; }) > 0;
}

void CTuneOverrides::Apply(CTuningParams *pTuning) const
{
	for(const CEntry &Entry : m_vEntries)
	{
		float Value = Entry.m_Value;
		if(Entry.m_Op == ETuneOp::Scale)
		{
			float Base;
			if(!pTuning->Get(Entry.m_Index, &Base))
				continue;
			Value *= Base;
		}
		pTuning->Set(Entry.m_Index, Value);
	}
}
