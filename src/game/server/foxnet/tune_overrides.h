// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_TUNE_OVERRIDES_H
#define GAME_SERVER_FOXNET_TUNE_OVERRIDES_H

#include <game/gamecore.h>

#include <vector>

// Applied in this order, later sources win
enum class ETuneSource
{
	Cosmetic = 0,
	Snake,
	Ufo,
	Spider,
	Console,
};

enum class ETuneOp
{
	Set = 0,
	Scale,
};

class CTuneOverrides
{
	class CEntry
	{
	public:
		ETuneSource m_Source;
		int m_Index;
		ETuneOp m_Op;
		float m_Value;
	};
	std::vector<CEntry> m_vEntries; // sorted by source

public:
	static int IndexOf(CTuneParam CTuningParams::*pParam);
	static int IndexOf(const char *pName);
	// Some tunings are read from the tune zone by projectiles, lasers and quads instead of the character
	static bool IsSupported(int Index);

	// These return whether anything changed
	bool Set(ETuneSource Source, int Index, ETuneOp Op, float Value);
	bool Reset(ETuneSource Source, int Index);
	bool Reset(ETuneSource Source);

	void Apply(CTuningParams *pTuning) const;
	bool Empty() const { return m_vEntries.empty(); }
};

#endif // GAME_SERVER_FOXNET_TUNE_OVERRIDES_H
