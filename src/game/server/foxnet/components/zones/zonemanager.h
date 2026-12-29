// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_COMPONENTS_ZONES_ZONEMANAGER_H
#define GAME_SERVER_FOXNET_COMPONENTS_ZONES_ZONEMANAGER_H

#include "minigame.h"
#include "zone.h"

#include <base/vmath.h>

#include <engine/console.h>

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/quad_data.h>
#include <game/server/foxnet/component.h>

#include <utility>
#include <vector>

class CGameContext;
class CQuad;
class CMapItemLayerQuads;
class CFinishTime;

class CZoneManager : public CServerComponent
{
	std::vector<CQuadZone *> m_avpZones[(int)EZoneType::Num];
	/*
	 * Minigames are the only zones with hooks, so they get their own list. Every dispatcher below walks
	 * this one instead of all zones on all maps, which keeps freeze, death and the other passive zones
	 * out of paths like SetMask that already run per client pair.
	 */
	std::vector<IMinigame *> m_vpMinigames;

	std::vector<int> m_vIds;

	void SnapQuadIds();
	void FreeQuadIds();

	/*
	 * Runs the shared per-map collision quad update and collision pass once per map,
	 * instead of once per zone that shares that list. See CCollidableZone::OnTick.
	 */
	void TickSharedQuadZones();
	/*
	 * Decides which minigame owns each player this tick and runs the enter/leave handover
	 */
	void UpdateMembership();
	/*
	 * Takes a player out of a minigame and undoes what holding them did
	 */
	void DropPlayer(IMinigame *pMinigame, int ClientId);

	bool m_DebugSnappingQuads = false;
	static void ConDebugSnapQuads(IConsole::IResult *pResult, void *pUserData);
	static void ConNumQuads(IConsole::IResult *pResult, void *pUserData);

public:
	CQuadZone *FindZoneByMapIndex(EZoneType Type, size_t MultiMapIdx);

	std::vector<CQuadZone *> Zones(EZoneType Type) const { return m_avpZones[(int)Type]; }
	const std::vector<IMinigame *> &Minigames() const { return m_vpMinigames; }

	/*
	 * Looks up a minigame of a concrete type on a map, e.g. FindMinigame<CHideAndSeekZone>(MapIdx).
	 * A map holds at most a handful of minigames, so this walks the whole list.
	 */
	template<typename T>
	T *FindMinigame(size_t MultiMapIdx) const
	{
		for(IMinigame *pMinigame : m_vpMinigames)
		{
			if(pMinigame->MultiMapIndex() != MultiMapIdx)
				continue;
			if(T *pTyped = dynamic_cast<T *>(pMinigame))
				return pTyped;
		}
		return nullptr;
	}

	void OnMapLoad(size_t MapIdx) override;
	void OnMapUnload(size_t MapIdx) override;
	void OnTick() override;
	void OnPostTick() override;

	void OnSnap(int SnappingClient, bool GlobalSnap, bool RecordingDemo) override;
	void OnConsoleInit() override;

	void OnClientDrop(int ClientId, const char *pReason) override;
	void OnGameInfoSnap(int ClientId, CNetObj_GameInfo *pGameInfoObj, CNetObj_GameInfoEx *pGameInfoEx) override;

	/*
	 * Settles whatever the client has staked in the minigames of one map, for logout and map changes
	 */
	void OnClientReset(int ClientId, size_t MultiMapIdx);
	bool CanUseMoney(CPlayer *pPlayer);

	/*
	 * The minigame that owns the client right now, nullptr while in the normal game
	 */
	[[nodiscard]] IMinigame *MinigameOf(int ClientId) const;
	[[nodiscard]] bool InMinigame(int ClientId) const { return MinigameOf(ClientId) != nullptr; }

	int ShowOthers(CPlayer *pPlayer) override;
	bool CanUseCommand(CPlayer *pPlayer, const char *pCommand) override;
	bool CanSpectateId(CPlayer *pPlayer, CPlayer *pTarget) override;
	bool CanSnapCharacter(CCharacter *pChr, int SnappingClient) override;
	bool CanDropWeapon(CCharacter *pChr, int Weapon) override;
	void OnCharacterSpawn(int ClientId, vec2 Pos) override;
	void OnCharacterDie(int ClientId, int Killer, int Weapon, bool SendKillMsg) override;
	bool OnCharacterFire(CCharacter *pChr, int Weapon) override;
	void OnCharacterHammerHit(int ClientId, int Target) override;
	bool SetMask(int ClientId, int MultiMapIdx, int Team, int ExceptId, int Asker, int VersionFlags, int Flags) override;

	void OnPlayerSnap(CPlayer *pPlayer, int SnappingClient, CNetObj_ClientInfo &ClientInfo, int &Team, int &Latency, int &Score, CFinishTime &FinishTime) override;
	void OnCharacterSnap(CCharacter *pChr, int SnappingClient, int &Weapon, int &AmmoCount, int &Health, int &Armor, int &Emote, int &Tick) override;
};

#endif // GAME_SERVER_FOXNET_COMPONENTS_ZONES_ZONEMANAGER_H
