// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_COSMETICS_TESSERACT_H
#define GAME_SERVER_FOXNET_COSMETICS_TESSERACT_H

#include <base/vmath.h>

#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gameworld.h>

#include <array>
#include <optional>

class CTesseract : public CEntityOwned
{
	static constexpr int NUM_CORNERS = 16;
	static constexpr int NUM_EDGES = 32;

	std::array<std::optional<int>, NUM_EDGES> m_aIds;
	std::array<vec2, NUM_CORNERS> m_aCorners;
	int m_StartTick;
	bool m_Paused = false;

	void AllocIds();
	void FreeIds();
	void UpdateCorners();

public:
	CTesseract(CGameWorld *pGameWorld, int Owner, vec2 Pos);
	~CTesseract() override;

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_FOXNET_COSMETICS_TESSERACT_H
