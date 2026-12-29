// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_COMPONENTS_ZONES_HIDENSEEK_H
#define GAME_SERVER_FOXNET_COMPONENTS_ZONES_HIDENSEEK_H

#include "minigame.h"

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/mapitems.h>
#include <game/quad_data.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/player.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class IGameController;
class CFinishTime;

class CHideAndSeekZone : public IMinigame
{
	enum class ESubType : uint8_t
	{
		Area = 0,
		Spawn,
		Hidden,
	};

	enum class EState
	{
		BadMap,
		WaitingForPlayers,
		Warmup,
		DoWarmup,
		Playing,
		Finished,
	} m_State = EState::WaitingForPlayers;

	enum class EWinState
	{
		None,
		Hiders,
		Seeker,
	};

	int64_t m_FinishedDelay = 0;

	int64_t m_WarmUpTime = 0;

	int m_HideTimeTicks = 0;

	int m_SeekTimeTotal = 0;
	int m_SeekTimeRemaining = 0; // In Ticks

	int m_GameInfoTimeLimit = 0;
	int m_GameInfoRoundStartTick = 0;

	class CClientData
	{
	public:
		int64_t m_LastMovement = 0; // to prevent afks

		bool m_MarkedAfk = false;

		bool m_ActiveInRound = false;

		bool m_Alive = false;
		bool m_ForcedSolo = false; // set when we put the player into solo, so we never unset a solo we dont own
		bool m_Held = false; // frozen in place for the end of round screen

		vec2 m_LastKnownPos = vec2(0, 0); // only gets set if Ghost Mode is off
		int m_GhostCooldown = 0; // In Ticks
		int m_GhostDuration = 0; // In Ticks

		int m_NumHiddenTicks = 0; // In Ticks

		bool m_InHiddenZone = false;

		bool m_IsSeeker = false;
		int m_GunReloadTimer = 0;
		int m_GunReloadTotal = 0; // what m_GunReloadTimer started at, the hud bar fills against it
		int m_NumKills = 0;

		int m_DashesLeft = 0; // ninja dashes a hider has left, the ninja goes away at 0
		int m_DashesTotal = 0; // what they started the round with, only used for the hud

		int m_NumWins = 0;
		// Rounds played as a candidate without being picked as seeker, used to weight the next pick
		// towards them; not touched by Reset() so it survives across rounds like m_NumWins does
		int m_RoundsSinceSeeker = 0;

		void Reset()
		{
			m_ActiveInRound = false;
			m_LastMovement = 0;
			m_Alive = false;
			m_ForcedSolo = false;
			m_Held = false;
			m_LastKnownPos = vec2(0, 0);
			m_GhostCooldown = 0;
			m_GhostDuration = 0;
			m_NumHiddenTicks = 0;
			m_InHiddenZone = false;
			m_IsSeeker = false;
			m_GunReloadTimer = 0;
			m_GunReloadTotal = 0;
			m_NumKills = 0;
			m_DashesLeft = 0;
			m_DashesTotal = 0;
		}

	} m_aClientData[MAX_CLIENTS];

	void ClientTick(int ClientId);

	// keeps the clients seek countdown in sync with m_SeekTimeRemaining
	void UpdateGameInfoTimer();

	// when m_State gets set to Playing, this function is called to move players and set them up for the game
	void StartGame();
	void EndGame(EWinState WinState);

	std::vector<CQuadData> m_vSpawnQuads;

	// Built per send, parts of it depend on config
	mutable std::string m_Motd;

	int m_SeekerTuneZone = -1;
	int m_HiderTuneZone = -1;
	int m_GhostTuneZone = -1;
	int m_FrozenTuneZone = -1;
	bool InitTuning();

	// Freezes everyone where the round ended, without a single server side position correction:
	// the client gets the freeze and the tune zone in the snapshot and predicts the standstill itself
	void KillPickupDrops();
	void HoldPlayers();
	void ReleaseHold(int ClientId);
	void ReleasePlayers();

	void SetGhost(int ClientId, int Duration);

	// Hiders dash with the ninja, a fixed number of uses instead of a cooldown
	void GiveDashes(int ClientId, int Dashes);
	void TakeDashes(int ClientId);

	void CountAlive(int *pSeekers, int *pHiders) const;
	// Every seeker pings on their own, so the cooldown stretches with how badly hiders are outnumbered
	int SeekerGunCooldownTicks() const;

	// Client ids, not characters: characters get deleted mid tick, the list would be left with dangling pointers
	std::vector<int> m_vCandidateIds;
	int UpdateCandidates();
	bool IsCandidate(int ClientId) const;
	// In the area and not parked in a shared DDRace team; such a player inside the zone is
	// treated as if they were outside of it entirely, same as UpdateCandidates() excludes them
	bool IsEligible(int ClientId) const;
	// True when another client on this map shares the entering player's ip
	bool HasSameIpInArea(int ClientId) const;
	void SendChatCandidates(const char *pMessage);
	vec2 GetRandomSpawnPos();
	int GetClosestHiderId(int SeekerId);
	bool TryReplaceAfkSeeker(int ClientId);

	void SetForcedSolo(int ClientId, bool Solo);
	void SetDead(int ClientId, std::optional<int> Killer = std::nullopt);

public:
	CHideAndSeekZone(CGameContext *pGameContext, size_t MapIndex) :
		IMinigame(pGameContext, MapIndex) {}

	void Init(CMapItemLayerQuads *pQuadsLayer) override;
	void OnTick() override;

	[[nodiscard]] bool ContainsPlayer(const CPlayer *pPlayer) const override;
	void OnPlayerEnter(int ClientId) override;
	void OnPlayerLeave(int ClientId) override;
	[[nodiscard]] const char *Motd() const override;

	void OnClientDrop(int ClientId, const char *pReason) override;

	void OnGameInfoSnap(int ClientId, CNetObj_GameInfo *pGameInfoObj, CNetObj_GameInfoEx *pGameInfoEx) override;

	[[nodiscard]] bool HidesCosmetics(int ClientId) const override { return IsEligible(ClientId); }
	int ShowOthers(CPlayer *pPlayer) override;
	bool CanUseCommand(CPlayer *pPlayer, const char *pCommand) override;
	bool CanSpectateId(CPlayer *pPlayer, CPlayer *pTarget) override;
	bool CanSnapCharacter(CCharacter *pChr, int SnappingClient) override;
	bool CanDropWeapon(CCharacter *pChr, int Weapon) override;
	void OnCharacterDie(int ClientId, int Killer, int Weapon, bool SendKillMsg) override;
	bool OnCharacterFire(CCharacter *pChr, int Weapon) override;
	void OnCharacterHammerHit(int ClientId, int Target) override;
	bool SetMask(int ClientId, int MultiMapIdx, int Team, int ExceptId, int Asker, int VersionFlags, int Flags) override;

	void OnPlayerSnap(CPlayer *pPlayer, int SnappingClient, CNetObj_ClientInfo &ClientInfo, int &Team, int &Latency, int &Score, IGameController::CFinishTime &FinishTime) override;
	void OnCharacterSnap(CCharacter *pChr, int SnappingClient, int &Weapon, int &AmmoCount, int &Health, int &Armor, int &Emote, int &Tick) override;
	
	bool IsRoundRunning() const { return m_State == EState::Playing; }
	// The only players a seekers bullet may ever touch
	bool IsAliveHider(int ClientId) const;

	// A tune zone is only predicted by a client that knows its values, and the only zones a client
	// knows are the ones the map itself declares. These build the settings lines that get appended
	// to the map before it is sent, so every client can predict every player in one of our zones.
	// Static because they are needed before any map (and with it any zone) is loaded.
	static int TuneZoneBase();
	static void BuildTuneZoneSettings(std::vector<std::string> &vLines);
};

#endif // GAME_SERVER_FOXNET_COMPONENTS_ZONES_HIDENSEEK_H
