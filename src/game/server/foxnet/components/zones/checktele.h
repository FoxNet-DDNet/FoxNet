// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_COMPONENTS_ZONES_CHECKTELE_H
#define GAME_SERVER_FOXNET_COMPONENTS_ZONES_CHECKTELE_H

#include "zone.h"

#include <game/gamecore.h>
#include <game/server/gamecontext.h>

class CCheckpointFromZone : public CQuadZone
{
public:
	CCheckpointFromZone(CGameContext *pGameContext, size_t MapIndex) :
		CQuadZone(pGameContext, MapIndex) {}

	void OnTick() override;

	void HandleTeleport(CEntity *pEnt);
};

#endif // GAME_SERVER_FOXNET_COMPONENTS_ZONES_CHECKTELE_H
