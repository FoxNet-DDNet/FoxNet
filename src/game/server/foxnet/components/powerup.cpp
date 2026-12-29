// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "powerup.h"

#include <base/lock.h>
#include <base/log.h>
#include <base/net.h>
#include <base/vmath.h>

#include <engine/shared/config.h>
#include <generated/protocol.h>

#include <game/collision.h>
#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/entity.h>
#include <game/server/foxnet/component.h>
#include <game/server/foxnet/mappath.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/teams.h>
#include <game/server/player.h>
#include <game/teamscore.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{
	// The route's shape, at the client's own defaults: how many tiles of detour it will take to
	// avoid one tile of freeze, and to avoid one teleporter.
	constexpr int FreezePenaltyTiles = 200;
	constexpr int TeleporterBiasTiles = 20;

	// Dead zone around the finish, in tiles. Measured to every finish tile rather than to the
	// line's middle, so a long finish line keeps its whole length clear.
	constexpr float NoSpawnFinishTiles = 20.0f;

	// How long a player has to stay in a team before its powerups spawn for them, against team hopping
	constexpr int TeamJoinDelaySeconds = 90;

	// How much of the route's opening to throw away, in blocks, or 0 to keep all of it. demon
	// drops players onto its course through a checkpoint teleporter and puts spawns right where
	// they land, so its first stretch is arrival room rather than course. Measured along the
	// route itself, so a teleporter jump does not count towards it.
	constexpr float RouteSkipBlocks = 120.0f;

	// How far off the route a candidate may sit, in tiles. Short on purpose: far enough for the
	// pockets and ledges beside the way through, not so far that an open map's sky is off-path.
	constexpr int BranchSteps = 15;

	// What the off-route flood will not walk on. Freeze and death because a pocket reachable
	// only by freezing is not one beside the course, a teleporter entrance because what lies
	// past it is not off the route at all, a door because a shut one is a wall, start and
	// finish because they settle the run, and a flag tile because stepping on it hands the tee
	// a weapon or throws a switch. A tele exit and an unfreeze tile do nothing underfoot, so
	// the flood crosses both.
	constexpr int BranchBlockers = CMapPath::TILEINFO_SOLID | CMapPath::TILEINFO_DEATH |
				       CMapPath::TILEINFO_FREEZE | CMapPath::TILEINFO_TELEIN |
				       CMapPath::TILEINFO_TELECHECKIN | CMapPath::TILEINFO_START |
				       CMapPath::TILEINFO_FINISH | CMapPath::TILEINFO_DOOR |
				       CMapPath::TILEINFO_FLAGS;

	// What must not be in the 3x3 block around a powerup: freeze of any kind, a death tile, or
	// either end of a teleporter. Taking a powerup should never cost the run, and a powerup on
	// an exit is taken by whoever lands there without ever having seen it.
	constexpr int SpawnHazards = CMapPath::TILEINFO_SOLID | CMapPath::TILEINFO_FREEZE | CMapPath::TILEINFO_DEATH |
				     CMapPath::TILEINFO_TELEIN | CMapPath::TILEINFO_TELECHECKIN |
				     CMapPath::TILEINFO_TELEOUT;

	struct SSpawnBuildData
	{
		CMapPath::CGrid m_Grid;
		bool m_Ok = false;
	};

	// Reads the map, so it has to run on the main thread: the next map load frees the collision
	// while the worker may still be going.
	SSpawnBuildData SnapshotBuildData(CMultiMaps *pMultiMap)
	{
		SSpawnBuildData Data;
		if(!pMultiMap)
			return Data;

		Data.m_Ok = CMapPath::BuildGrid(&pMultiMap->m_Collision,
			FreezePenaltyTiles, TeleporterBiasTiles, &Data.m_Grid);
		return Data;
	}

	CPowerUps::SSpawnCache BuildSpawnCandidates(const SSpawnBuildData &Data, size_t MapIdx)
	{
		if(!Data.m_Ok)
			return {};

		CMapPath::CRoute Route;
		const char *pFailureReason = "";
		const std::atomic<bool> Abort{false};
		if(!CMapPath::Search(Data.m_Grid, Abort, &Route, &pFailureReason) || Route.m_vPath.empty())
		{
			log_info("spawn-candidates", "no route from start to finish for map %" PRIzu "%s%s",
				MapIdx, pFailureReason[0] ? ": " : "", pFailureReason);
			return {};
		}

		const CMapPath::CGrid &Grid = Data.m_Grid;
		const int Width = Grid.m_Width;
		const int Height = Grid.m_Height;
		const int Cells = Grid.Cells();

		// Off the route and back again: a flood out from every cell the route uses, a few tiles
		// at most, so a powerup can sit in a pocket beside the way through and not only on it.
		//
		// Four directions and not eight: a diagonal step slips between two solid tiles that a
		// player cannot pass, and the far side of such a crack is not off-path, it is off-map.
		static constexpr int s_aaStep[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
		constexpr unsigned char Unvisited = 0xFF;
		// Route cells before the cut: walls to the flood rather than seeds, so it cannot run
		// back down the corridor it came from and reach the opening stretch the long way round.
		constexpr unsigned char Skipped = 0xFE;
		std::vector<unsigned char> vDepth(Cells, Unvisited);

		const auto RouteCell = [&](const vec2 &Pos) {
			const int x = (int)(Pos.x / 32.0f);
			const int y = (int)(Pos.y / 32.0f);
			return x >= 0 && x < Width && y >= 0 && y < Height ? y * Width + x : -1;
		};
		// m_vArc is the distance travelled to each node and only ever grows, so the cut is a
		// prefix of the route.
		const float SkipUntil = RouteSkipBlocks * 32.0f;
		const bool Arcs = Route.m_vArc.size() == Route.m_vPath.size();
		size_t SkippedNodes = 0;
		if(Arcs && SkipUntil > 0.0f)
		{
			for(size_t Node = 0; Node < Route.m_vPath.size() && Route.m_vArc[Node] < SkipUntil; Node++)
			{
				const int Cell = RouteCell(Route.m_vPath[Node]);
				if(Cell >= 0)
					vDepth[Cell] = Skipped;
				SkippedNodes++;
			}
		}

		std::vector<int> vReached;
		vReached.reserve(Route.m_vPath.size() * 8);
		for(size_t Node = SkippedNodes; Node < Route.m_vPath.size(); Node++)
		{
			const int Cell = RouteCell(Route.m_vPath[Node]);
			// A cell the route uses on both sides of the cut is still a seed: it is genuinely
			// part of the stretch being kept.
			if(Cell >= 0 && (vDepth[Cell] == Unvisited || vDepth[Cell] == Skipped))
			{
				vDepth[Cell] = 0;
				vReached.push_back(Cell);
			}
		}
		const size_t RouteCells = vReached.size();
		if(vReached.empty())
		{
			log_info("spawn-candidates", "map %" PRIzu ": the whole route is inside the first %.0f blocks, nothing left to spawn on",
				MapIdx, RouteSkipBlocks);
			return {};
		}
		for(size_t Head = 0; Head < vReached.size(); Head++)
		{
			const int Cell = vReached[Head];
			const int Depth = vDepth[Cell];
			if(Depth >= BranchSteps)
				continue;
			const int x = Cell % Width;
			const int y = Cell / Width;
			for(const auto &Step : s_aaStep)
			{
				const int Nx = x + Step[0];
				const int Ny = y + Step[1];
				if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Height)
					continue;
				const int Next = Ny * Width + Nx;
				if(vDepth[Next] != Unvisited)
					continue;
				// Inert ground only: a tile that acts on whoever stands on it is a wall here,
				// so a pocket reachable only through freeze is not a pocket beside the course.
				if(Grid.Has(Next, BranchBlockers))
					continue;
				vDepth[Next] = (unsigned char)(Depth + 1);
				vReached.push_back(Next);
			}
		}

		const auto Hazardous = [&](int Cell) {
			const int x = Cell % Width;
			const int y = Cell / Width;
			for(int Dy = -1; Dy <= 1; Dy++)
			{
				for(int Dx = -1; Dx <= 1; Dx++)
				{
					const int Nx = x + Dx;
					const int Ny = y + Dy;
					if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Height)
						continue;
					if(Grid.Has(Ny * Width + Nx, SpawnHazards))
						return true;
				}
			}
			return false;
		};

		// Nothing guards the start here: RouteSkipBlocks already drops the opening stretch of
		// the route, which is where a run begins, and does it along the route rather than as a
		// radius that also carves holes around every spawn further down the map.
		std::vector<vec2> vFinishes;
		vFinishes.reserve(Grid.m_vFinishes.size());
		for(int Cell : Grid.m_vFinishes)
			vFinishes.push_back(Grid.Center(Cell));

		const auto Within = [](const std::vector<vec2> &vPositions, const vec2 &Pos, float Tiles) {
			const float Limit2 = (Tiles * 32.0f) * (Tiles * 32.0f);
			for(const vec2 &Other : vPositions)
			{
				const float Dx = Pos.x - Other.x;
				const float Dy = Pos.y - Other.y;
				if(Dx * Dx + Dy * Dy < Limit2)
					return true;
			}
			return false;
		};

		// Whether a tile has any way to the finish left, which is a whole-map field the search
		// already worked out. The route is traced backwards from the finish, so it happily walks
		// out through a teleporter exit whose entrance is somewhere the run never returns to --
		// demon's TELEINEVIL 1 sits in the start chamber and scatters its exits over the course.
		// Reached-from-the-finish is not the same as can-reach-the-finish, and this is the one
		// that matters: a spot a player cannot run on from is not part of the course.
		const std::vector<int> &vTravelLeft = Route.m_vTravelLeft;
		const auto CanFinish = [&](int Cell) {
			return vTravelLeft.empty() || ((size_t)Cell < vTravelLeft.size() && vTravelLeft[Cell] >= 0);
		};

		int HazardCut = 0;
		int StrandedCut = 0;
		int UnsupportedCut = 0;
		int FinishCut = 0;
		std::vector<std::pair<int, vec2>> vCandidates;
		vCandidates.reserve(vReached.size());
		for(int Cell : vReached)
		{
			if(Hazardous(Cell))
			{
				HazardCut++;
				continue;
			}
			if(!CanFinish(Cell))
			{
				StrandedCut++;
				continue;
			}
			// Somewhere a player can actually get to and hold: ground to jump from below, or
			// something to hook above or beside. Without this an open map's off-path flood is
			// mostly sky, which is the whole failure the route was brought in to fix.
			if((size_t)Cell < Grid.m_vRiseSupport.size() && !Grid.m_vRiseSupport[Cell])
			{
				UnsupportedCut++;
				continue;
			}
			const vec2 Pos = Grid.Center(Cell);
			if(Within(vFinishes, Pos, NoSpawnFinishTiles))
			{
				FinishCut++;
				continue;
			}
			const int Travel = (size_t)Cell < vTravelLeft.size() ? vTravelLeft[Cell] : 0;
			vCandidates.emplace_back(Travel, Pos);
		}

		log_info("spawn-candidates", "map %" PRIzu ": route of %" PRIzu " node%s over %d tiles%s, %" PRIzu " cell%s on it after skipping the first %.0f block%s (%" PRIzu " node%s)",
			MapIdx, Route.m_vPath.size(), Route.m_vPath.size() == 1 ? "" : "s",
			(int)(Route.m_Length / 32.0f),
			Route.m_CoarseFallback ? " (coarse fallback, freeze ignored)" : "",
			RouteCells, RouteCells == 1 ? "" : "s",
			RouteSkipBlocks, RouteSkipBlocks == 1.0f ? "" : "s",
			SkippedNodes, SkippedNodes == 1 ? "" : "s");
		log_info("spawn-candidates", "map %" PRIzu ": %" PRIzu " cells within %d of it, %" PRIzu " candidate%s (cut %d hazardous, %d with no way to the finish, %d unsupported, %d near the finish)",
			MapIdx, vReached.size(), BranchSteps,
			vCandidates.size(), vCandidates.size() == 1 ? "" : "s",
			HazardCut, StrandedCut, UnsupportedCut, FinishCut);

		std::sort(vCandidates.begin(), vCandidates.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
		CPowerUps::SSpawnCache Cache;
		Cache.m_vPos.reserve(vCandidates.size());
		Cache.m_vTravel.reserve(vCandidates.size());
		for(const auto &[Travel, Pos] : vCandidates)
		{
			Cache.m_vTravel.push_back(Travel);
			Cache.m_vPos.push_back(Pos);
		}
		if(vTravelLeft.size() == (size_t)Cells)
		{
			Cache.m_vTravelField = vTravelLeft;
			Cache.m_Width = Width;
			Cache.m_Height = Height;
		}
		return Cache;
	}
}

CPowerUps::~CPowerUps()
{
	OnShutdown(nullptr);
}

void CPowerUps::QueueRebuildSnapshot(size_t MapIdx)
{
	// The last worker cleared m_RebuildBusy before we got here, so this does not wait on real work.
	// It still has to happen: assigning over a joinable thread terminates. Before any lock, the
	// worker takes m_CacheLock on its way out.
	if(m_RebuildThread.joinable())
		m_RebuildThread.join();

	auto pShared = m_pShared;
	CMultiMaps *pMultiMap = MultiMaps(MapIdx);
	if(!pMultiMap)
	{
		CLockScope Lock(pShared->m_CacheLock);
		pShared->m_RebuildBusy = false;
		return;
	}

	const CMultiMaps *pMultiMapKey = pMultiMap;
	uint64_t Generation = 0;
	{
		CLockScope Lock(pShared->m_CacheLock);
		auto It = pShared->m_RebuildGenerations.find(pMultiMapKey);
		if(It == pShared->m_RebuildGenerations.end())
		{
			pShared->m_RebuildBusy = false;
			return;
		}
		Generation = It->second;
	}

	auto pData = std::make_shared<SSpawnBuildData>(SnapshotBuildData(pMultiMap));

	{
		CLockScope Lock(pShared->m_CacheLock);
		auto It = pShared->m_RebuildGenerations.find(pMultiMapKey);
		if(It == pShared->m_RebuildGenerations.end() || It->second != Generation)
		{
			pShared->m_RebuildBusy = false;
			return;
		}
	}

	m_RebuildThread = std::thread([pShared, pMultiMapKey, MapIdx, Generation, pData]() {
		CPowerUps::SSpawnCache SpawnCache = BuildSpawnCandidates(*pData, MapIdx);

		CLockScope Lock(pShared->m_CacheLock);
		auto It = pShared->m_RebuildGenerations.find(pMultiMapKey);
		if(It != pShared->m_RebuildGenerations.end() && It->second == Generation)
			pShared->m_CachedCandidates[pMultiMapKey] = std::move(SpawnCache);
		pShared->m_RebuildBusy = false;
	});
}

void CPowerUps::RebuildAsync(size_t MapIdx)
{
	auto pShared = m_pShared;
	CMultiMaps *pMultiMap = MultiMaps(MapIdx);
	if(!pMultiMap)
		return;

	{
		CLockScope Lock(pShared->m_CacheLock);
		++pShared->m_RebuildGenerations[pMultiMap];
		pShared->m_CachedCandidates.erase(pMultiMap);

		if(pShared->m_RebuildBusy)
		{
			pShared->m_RebuildDeferred = true;
			return;
		}

		pShared->m_RebuildBusy = true;
	}

	QueueRebuildSnapshot(MapIdx);
}

void CPowerUps::OnMapLoad(size_t MapIdx)
{
	if(MapIdx != DefaultMapIndex)
		return; // ignore other map indexes for now

	RebuildAsync(MapIdx);
}

void CPowerUps::OnMapUnload(size_t MapIdx)
{
	if(MapIdx != DefaultMapIndex)
		return; // ignore other map indexes for now

	auto pShared = m_pShared;
	const CMultiMaps *pMultiMap = MultiMaps(MapIdx);
	if(!pMultiMap)
		return;

	CLockScope Lock(pShared->m_CacheLock);
	pShared->m_CachedCandidates.erase(pMultiMap);
	++pShared->m_RebuildGenerations[pMultiMap];
	pShared->m_RebuildDeferred = false;
}

void CPowerUps::OnShutdown(void *pPersistentData)
{
	// Has to come before the lock below, the worker needs m_CacheLock to finish
	if(m_RebuildThread.joinable())
		m_RebuildThread.join();

	auto pOldShared = std::move(m_pShared);
	m_pShared = std::make_shared<SSharedState>();

	CLockScope Lock(pOldShared->m_CacheLock);
	pOldShared->m_CachedCandidates.clear();
	pOldShared->m_RebuildGenerations.clear();
	pOldShared->m_RebuildDeferred = false;
}

void CPowerUps::Rebuild(size_t MapIdx)
{
	RebuildAsync(MapIdx);
}

bool CPowerUps::TryPickCachedCandidate(size_t MapIdx, vec2 &Out) const
{
	auto pShared = m_pShared;
	const CMultiMaps *pMultiMap = MultiMaps(MapIdx);
	if(!pMultiMap)
		return false;

	CLockScope Lock(pShared->m_CacheLock);
	auto It = pShared->m_CachedCandidates.find(pMultiMap);
	if(It == pShared->m_CachedCandidates.end() || It->second.m_vPos.empty())
		return false;

	static thread_local std::mt19937 s_Rng{std::random_device{}()};
	std::uniform_int_distribution<size_t> Pick(0, It->second.m_vPos.size() - 1);
	Out = It->second.m_vPos[Pick(s_Rng)];
	return true;
}

size_t CPowerUps::SpawnCandidateCount(size_t MapIdx) const
{
	auto pShared = m_pShared;
	const CMultiMaps *pMultiMap = MultiMaps(MapIdx);
	if(!pMultiMap)
		return 0;

	CLockScope Lock(pShared->m_CacheLock);
	auto It = pShared->m_CachedCandidates.find(pMultiMap);
	return It != pShared->m_CachedCandidates.end() ? It->second.m_vPos.size() : 0;
}

void CPowerUps::OnTick()
{
	auto pShared = m_pShared;
	bool StartDeferredRebuild = false;
	{
		CLockScope Lock(pShared->m_CacheLock);
		if(pShared->m_RebuildDeferred && !pShared->m_RebuildBusy)
		{
			pShared->m_RebuildDeferred = false;
			pShared->m_RebuildBusy = true;
			StartDeferredRebuild = true;
		}
	}

	if(StartDeferredRebuild)
		QueueRebuildSnapshot(DefaultMapIndex);

	UpdateTeams();

	for(size_t i = 0; i < m_vPowerups.size();)
	{
		if(TickPowerup(m_vPowerups[i]))
		{
			i++;
			continue;
		}

		FreeIds(m_vPowerups[i]);
		m_vPowerups.erase(m_vPowerups.begin() + i);
	}

	TrySpawn();
}

std::optional<vec2> CPowerUps::GetRandomAccessiblePos(std::optional<int> Team)
{
	const auto Dist2 = [](const vec2 &a, const vec2 &b) {
		const float DistX = a.x - b.x;
		const float DistY = a.y - b.y;
		return DistX * DistX + DistY * DistY;
	};

	constexpr float TileSize = 32.0f;
	constexpr float MinPlayerDist = TileSize * 25.0f;
	// Keep a fresh powerup from stacking on / hugging an existing one, so on tight
	// maps with few candidates they spread out instead of repeating the same spot.
	constexpr float MinPowerupDist = TileSize * 12.0f;

	// Snapshot the positions of powerups already placed on this map.
	std::vector<vec2> vPowerupPositions;
	vPowerupPositions.reserve(m_vPowerups.size());
	for(const CPowerUp &Powerup : m_vPowerups)
	{
		if(Powerup.m_MultiMapIdx == DefaultMapIndex && (!Team || Powerup.m_Team == *Team))
			vPowerupPositions.push_back(Powerup.m_Pos);
	}

	const auto Counts = [&](const CCharacter *pChr) {
		return pChr && pChr->IsAlive() && (!Team || m_aClientTeam[pChr->GetPlayer()->GetCid()] == *Team);
	};

	const auto NearestPowerupDist2 = [&](const vec2 &Pos) {
		float Min2 = std::numeric_limits<float>::infinity();
		for(const vec2 &Other : vPowerupPositions)
			Min2 = std::min(Min2, Dist2(Other, Pos));
		return Min2;
	};

	// Phase 1: try random candidates, accepting the first that is clear of both
	// live players and existing powerups.
	for(int Tries = 0; Tries < 16; ++Tries)
	{
		vec2 Pos;
		if(!TryPickCachedCandidate(DefaultMapIndex, Pos))
			return std::nullopt;

		if(NearestPowerupDist2(Pos) < MinPowerupDist * MinPowerupDist)
			continue;

		CEntity *apEnts[64] = {0};
		const int Num = GameServer()->m_World.FindEntities(Pos, MinPlayerDist, apEnts, std::size(apEnts), CGameWorld::ENTTYPE_CHARACTER, DefaultMapIndex);
		bool NearPlayer = false;
		for(int i = 0; i < Num; ++i)
		{
			auto *pChr = static_cast<CCharacter *>(apEnts[i]);
			if(Counts(pChr))
			{
				NearPlayer = true;
				break;
			}
		}
		if(NearPlayer)
			continue;

		return Pos;
	}

	// Fallback: on tight/crowded maps nothing clears the spacing above, so pick the
	// candidate sitting furthest from the nearest crowding thing -- any live player
	// or existing powerup. This spreads powerups apart and avoids overlaps even when
	// candidates are scarce.
	float BestScore = -1.0f;
	vec2 BestPos = vec2(0.0f, 0.0f);
	for(int k = 0; k < 48; ++k)
	{
		vec2 Pos;
		if(!TryPickCachedCandidate(DefaultMapIndex, Pos))
			break;

		float MinDist2 = NearestPowerupDist2(Pos);
		CEntity *apEnts[128] = {0};
		const int Num = GameServer()->m_World.FindEntities(Pos, 1024.0f, apEnts, std::size(apEnts), CGameWorld::ENTTYPE_CHARACTER, DefaultMapIndex);
		for(int i = 0; i < Num; ++i)
		{
			auto *pChr = static_cast<CCharacter *>(apEnts[i]);
			if(!Counts(pChr))
				continue;
			MinDist2 = std::min(MinDist2, Dist2(pChr->m_Pos, Pos));
			if(MinDist2 == 0.0f)
				break;
		}
		if(MinDist2 > BestScore)
		{
			BestScore = MinDist2;
			BestPos = Pos;
		}
	}
	if(BestScore >= 0.0f)
		return BestPos;

	return std::nullopt;
}

std::optional<vec2> CPowerUps::GetAheadPos(int Team)
{
	// In hundredths of a tile, like the travel field
	constexpr int GroupGap = 30 * 100;
	constexpr int AheadMin = 15 * 100;
	constexpr float MinPlayerDist = 32.0f * 8.0f;

	std::vector<vec2> vPlayers;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_aClientTeam[i] != Team)
			continue;
		CPlayer *pPlayer = GameServer()->m_apPlayers[i];
		if(!pPlayer || pPlayer->IsAfk() || !pPlayer->Acc()->m_LoggedIn || pPlayer->MultiMapIdx() != DefaultMapIndex)
			continue;
		CCharacter *pChr = pPlayer->GetCharacter();
		if(pChr && pChr->IsAlive())
			vPlayers.push_back(pChr->m_Pos);
	}
	if(vPlayers.empty())
		return std::nullopt;

	auto pShared = m_pShared;
	const CMultiMaps *pMultiMap = MultiMaps(DefaultMapIndex);
	if(!pMultiMap)
		return std::nullopt;

	std::vector<vec2> vSample;
	{
		CLockScope Lock(pShared->m_CacheLock);
		auto It = pShared->m_CachedCandidates.find(pMultiMap);
		if(It == pShared->m_CachedCandidates.end() || It->second.m_vPos.empty() || It->second.m_vTravelField.empty())
			return std::nullopt;
		const SSpawnCache &Cache = It->second;

		const auto TravelAt = [&](const vec2 &Pos) {
			const int x = (int)(Pos.x / 32.0f);
			const int y = (int)(Pos.y / 32.0f);
			int Best = -1;
			for(int Dy = -1; Dy <= 1; Dy++)
			{
				for(int Dx = -1; Dx <= 1; Dx++)
				{
					const int Nx = x + Dx;
					const int Ny = y + Dy;
					if(Nx < 0 || Nx >= Cache.m_Width || Ny < 0 || Ny >= Cache.m_Height)
						continue;
					const int Travel = Cache.m_vTravelField[Ny * Cache.m_Width + Nx];
					if(Travel >= 0 && (Best < 0 || Travel < Best))
						Best = Travel;
				}
			}
			return Best;
		};

		std::vector<int> vTravel;
		vTravel.reserve(vPlayers.size());
		for(const vec2 &Pos : vPlayers)
		{
			const int Travel = TravelAt(Pos);
			if(Travel >= 0)
				vTravel.push_back(Travel);
		}
		if(vTravel.empty())
			return std::nullopt;
		std::sort(vTravel.begin(), vTravel.end());

		// A random player's group, so bigger groups get more spawns, placed ahead of its front
		size_t Lead = std::uniform_int_distribution<size_t>(0, vTravel.size() - 1)(Rng());
		while(Lead > 0 && vTravel[Lead] - vTravel[Lead - 1] <= GroupGap)
			Lead--;
		const int Front = vTravel[Lead];

		const auto Begin = Cache.m_vTravel.begin();
		// Anywhere between the group's front and the finish
		const size_t Ahead = std::lower_bound(Begin, Cache.m_vTravel.end(), Front - AheadMin) - Begin;
		if(Ahead == 0)
			return std::nullopt;

		std::uniform_int_distribution<size_t> Pick(0, Ahead - 1);
		for(int i = 0; i < 24; i++)
			vSample.push_back(Cache.m_vPos[Pick(Rng())]);
	}

	const auto NearestPowerupDist2 = [&](const vec2 &Pos) {
		float Min2 = std::numeric_limits<float>::infinity();
		for(const CPowerUp &Powerup : m_vPowerups)
		{
			if(Powerup.m_MultiMapIdx == DefaultMapIndex && Powerup.m_Team == Team)
				Min2 = std::min(Min2, distance_squared(Powerup.m_Pos, Pos));
		}
		return Min2;
	};
	const auto NearPlayer = [&](const vec2 &Pos) {
		for(const vec2 &Player : vPlayers)
		{
			if(distance(Player, Pos) < MinPlayerDist)
				return true;
		}
		return false;
	};

	// Best of the samples: furthest from the team's other powerups, clear of players if possible
	std::optional<vec2> Best;
	float BestScore = -1.0f;
	bool BestClear = false;
	for(const vec2 &Pos : vSample)
	{
		const bool Clear = !NearPlayer(Pos);
		const float Score = NearestPowerupDist2(Pos);
		if((Clear && !BestClear) || (Clear == BestClear && Score > BestScore))
		{
			Best = Pos;
			BestScore = Score;
			BestClear = Clear;
		}
	}
	return Best;
}

std::optional<int> CPowerUps::PowerupTeam(int ClientId)
{
	CGameTeams &Teams = GameServer()->m_pController->Teams();
	const int Team = Teams.m_Core.Team(ClientId);
	if(!Teams.IsValidTeamNumber(Team) || Teams.IsPractice(Team))
		return std::nullopt;
	if(g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO)
		return TEAM_FLOCK;
	return Team;
}

void CPowerUps::UpdateTeams()
{
	m_aActivePlayers.fill(0);
	m_aSettledPlayers.fill(0);
	m_aClientTeam.fill(-1);

	CGameTeams &Teams = GameServer()->m_pController->Teams();
	const int Tick = Server()->Tick();
	const int JoinDelay = Server()->TickSpeed() * TeamJoinDelaySeconds;
	for(int i = 0; i < Server()->MaxClients(); i++)
	{
		if(!Server()->ClientIngame(i))
			continue;
		CPlayer *pPlayer = GameServer()->m_apPlayers[i];
		if(!pPlayer)
			continue;

		const int RawTeam = Teams.m_Core.Team(i);
		if(RawTeam != m_aLastTeam[i])
		{
			m_aLastTeam[i] = RawTeam;
			m_aTeamJoinTick[i] = Tick;
		}

		const std::optional<int> Team = PowerupTeam(i);
		if(!Team)
			continue;
		if(*Team != TEAM_FLOCK && Tick - m_aTeamJoinTick[i] < JoinDelay)
			continue;

		m_aClientTeam[i] = *Team;
		m_aSettledPlayers[*Team]++;

		if(pPlayer->IsAfk() || !pPlayer->Acc()->m_LoggedIn || pPlayer->MultiMapIdx() != DefaultMapIndex)
			continue;
		CCharacter *pChr = pPlayer->GetCharacter();
		if(pChr && pChr->IsAlive())
			m_aActivePlayers[*Team]++;
	}
}

void CPowerUps::TrySpawn()
{
	if(!g_Config.m_SvPowerUps)
		return;
	if(!g_Config.m_SvAccounts)
		return; // Powerups require accounts to store the data

	std::array<int, NUM_DDRACE_TEAMS> aExisting{};
	for(const CPowerUp &Powerup : m_vPowerups)
		aExisting[Powerup.m_Team]++;

	// Bigger maps have more candidates and get more powerups
	const size_t Candidates = SpawnCandidateCount(DefaultMapIndex);
	const int Scaled = (int)std::min<size_t>(Candidates / g_Config.m_SvPowerUpsCandidatesPer, g_Config.m_SvPowerUpsMax);
	const int MaxPowerups = std::max(Scaled, std::min(g_Config.m_SvPowerUpsMin, g_Config.m_SvPowerUpsMax));

	for(int Team = TEAM_FLOCK; Team < NUM_DDRACE_TEAMS; Team++)
		TrySpawn(Team, aExisting[Team], MaxPowerups);
}

void CPowerUps::TrySpawn(int Team, int Existing, int MaxPowerups)
{
	if(m_aActivePlayers[Team] == 0)
		return;
	if(Existing >= MaxPowerups)
		return;
	if(m_aSpawnDelay[Team] > Server()->Tick())
		return;

	// Mostly ahead of a group, the rest anywhere so some still land behind
	std::optional<vec2> RandomPos;
	if(std::uniform_real_distribution<float>(0.0f, 1.0f)(Rng()) < 0.7f)
		RandomPos = GetAheadPos(Team);
	if(!RandomPos.has_value())
		RandomPos = GetRandomAccessiblePos(Team);
	if(!RandomPos.has_value())
	{
		m_aSpawnDelay[Team] = Server()->Tick() + Server()->TickSpeed();
		return;
	}

	CPowerUp Powerup;
	Powerup.m_Pos = RandomPos.value();
	Powerup.m_MultiMapIdx = DefaultMapIndex;
	Powerup.m_Team = Team;
	Powerup.m_StartTick = Server()->Tick();

	Powerup.m_PickupId = Server()->SnapNewId();
	for(CPowerUp::CSnapData &Snap : Powerup.m_aSnap)
		Snap.m_Id = Server()->SnapNewId();
	std::sort(Powerup.m_aSnap.begin(), Powerup.m_aSnap.end(),
		[](const auto &a, const auto &b) { return a.m_Id.value() < b.m_Id.value(); });

	SetData(Powerup);
	SetVisual(Powerup);

	m_vPowerups.push_back(Powerup);
	m_aSpawnDelay[Team] = Server()->Tick() + Server()->TickSpeed() * (g_Config.m_SvPowerUpsSpawnDelay * 0.1f);
}

void CPowerUps::SetData(CPowerUp &Powerup)
{
	std::uniform_real_distribution<float> dis(0.0f, 100.0f);

	float RandomFloat = dis(Rng());

	if(RandomFloat < 1.5f)
		Powerup.m_Data.m_Type = EPowerUp::BOOST;
	else if(RandomFloat < 50.0f)
		Powerup.m_Data.m_Type = EPowerUp::XP;
	else
		Powerup.m_Data.m_Type = EPowerUp::MONEY;

	Powerup.m_MaxCollections = std::max(1, m_aActivePlayers[Powerup.m_Team]);

	constexpr int MinLifetime = 120;

	switch(Powerup.m_Data.m_Type)
	{
	case EPowerUp::XP:
		Powerup.m_Data.m_Value = GameServer()->RandGeometric(Rng(), 5, 50, 0.15);
		Powerup.m_Lifetime = MinLifetime + Powerup.m_Data.m_Value * 15;
		break;
	case EPowerUp::MONEY:
		Powerup.m_Data.m_Value = GameServer()->RandGeometric(Rng(), 3, 50, 0.19) * 25;
		Powerup.m_Lifetime = MinLifetime + Powerup.m_Data.m_Value * 0.45f;
		break;
	case EPowerUp::BOOST:
		Powerup.m_Data.m_Value = GameServer()->RandGeometric(Rng(), 10, 30, 0.22);
		Powerup.m_Lifetime = MinLifetime;
		Powerup.m_MaxCollections = 1;
		break;
	default:
		Powerup.m_Data.m_Value = 0;
		Powerup.m_Lifetime = 0;
	}
	Powerup.m_Lifetime *= Server()->TickSpeed();
	// Old high-value powerups could occupy a spawn slot for many minutes.
	Powerup.m_Lifetime = std::min(Powerup.m_Lifetime, 180 * Server()->TickSpeed());
}

void CPowerUps::SetVisual(CPowerUp &Powerup)
{
	const float Len = 28.0f;

	Powerup.m_aSnap.at(0).m_To = vec2(-Len, -Len);
	Powerup.m_aSnap.at(0).m_From = vec2(Len, -Len);

	Powerup.m_aSnap.at(1).m_To = vec2(Len, -Len);
	Powerup.m_aSnap.at(1).m_From = vec2(Len, Len);

	Powerup.m_aSnap.at(2).m_To = vec2(Len, Len);
	Powerup.m_aSnap.at(2).m_From = vec2(-Len, Len);

	Powerup.m_aSnap.at(3).m_To = vec2(-Len, Len);
	Powerup.m_aSnap.at(3).m_From = vec2(-Len, -Len);

	Powerup.m_aSnap.at(4).m_To = vec2(-Len, -Len);
	Powerup.m_aSnap.at(4).m_From = vec2(-Len, -Len);

	int LaserType;
	if(Powerup.m_Data.m_Type == EPowerUp::XP)
		LaserType = LASERTYPE_GUN;
	else if(Powerup.m_Data.m_Type == EPowerUp::MONEY)
		LaserType = LASERTYPE_SHOTGUN;
	else if(Powerup.m_Data.m_Type == EPowerUp::BOOST)
		LaserType = LASERTYPE_FREEZE;
	else
		LaserType = LASERTYPE_DOOR;

	for(CPowerUp::CSnapData &Snap : Powerup.m_aSnap)
		Snap.m_LaserType = LaserType;
}

void CPowerUps::FreeIds(CPowerUp &Powerup)
{
	if(g_Config.m_SvLogExtra >= 2)
		log_info("powerup", "Reset");

	if(Powerup.m_PickupId.has_value())
		Server()->SnapFreeId(Powerup.m_PickupId.value());
	Powerup.m_PickupId.reset();

	for(CPowerUp::CSnapData &Snap : Powerup.m_aSnap)
	{
		if(Snap.m_Id.has_value())
			Server()->SnapFreeId(Snap.m_Id.value());
		Snap.m_Id.reset();
	}
}

void CPowerUps::ClearPowerups()
{
	for(CPowerUp &Powerup : m_vPowerups)
		FreeIds(Powerup);
	m_vPowerups.clear();
	m_aSpawnDelay.fill(Server()->Tick() + Server()->TickSpeed() * 5);
}

static bool PointInSquare(vec2 Point, vec2 Center, float Size)
{
	return (Point.x > Center.x - Size && Point.x < Center.x + Size && Point.y > Center.y - Size && Point.y < Center.y + Size);
}

bool CPowerUps::TickPowerup(CPowerUp &Powerup)
{
	Powerup.m_Lifetime--;
	if(Powerup.m_Lifetime <= 0)
		return false;
	if(!g_Config.m_SvAccounts) // Powerups require accounts to store the data
		return false;
	// A team that emptied out drops its powerups, so whoever takes the number next starts clean
	if(Powerup.m_Team != TEAM_FLOCK && m_aSettledPlayers[Powerup.m_Team] == 0)
		return false;

	IServer *pServer = Server();

	int NumCollected = 0;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(!pServer->ClientIngame(ClientId))
			continue;

		// Always run HandleClient for active clients so collection/address checks are evaluated
		// This ensures rejoined players with the same address are detected and prevented
		// from collecting repeatedly.
		HandleClient(Powerup, ClientId);

		if(Powerup.m_aClients[ClientId].m_Collected && Powerup.m_aClients[ClientId].m_WasLoggedIn)
			NumCollected++;

		if(NumCollected >= Powerup.m_MaxCollections)
			return false;
	}

	return true;
}

void CPowerUps::OnClientEnter(int ClientId)
{
	// A joining client may be a rejoin into a different slot, so settle their collected
	// flags once here instead of rediscovering them on every tick of every powerup.
	m_aLastTeam[ClientId] = TEAM_FLOCK;
	m_aTeamJoinTick[ClientId] = Server()->Tick();

	const int MaxClients = Server()->MaxClients();
	const NETADDR *pAddr = Server()->ClientAddr(ClientId);

	for(CPowerUp &Powerup : m_vPowerups)
	{
		if(Powerup.m_aClients[ClientId].m_Collected)
			continue;

		for(int i = 0; i < MaxClients; i++)
		{
			// Only slots that actually collected carry a meaningful stored address.
			if(i == ClientId || !Powerup.m_aClients[i].m_Collected)
				continue;
			if(net_addr_comp_noport(pAddr, &Powerup.m_aClients[i].m_Addr) != 0)
				continue;

			Powerup.m_aClients[ClientId].m_Collected = true;
			Powerup.m_aClients[ClientId].m_Addr = *pAddr;
			break;
		}
	}
}

void CPowerUps::HandleClient(CPowerUp &Powerup, int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer)
		return;
	CCharacter *pChr = pPlayer->GetCharacter();
	if(!pChr || !pChr->IsAlive())
		return;

	if((size_t)pChr->GetPlayer()->MultiMapIdx() != Powerup.m_MultiMapIdx)
		return; // Prevent collection across maps

	if(m_aClientTeam[ClientId] != Powerup.m_Team)
		return;

	if(pPlayer->Acc()->m_Configs.m_HidePowerUps)
		return;

	if(Powerup.m_aClients[ClientId].m_Collected)
		return;
	if(!PointInSquare(Powerup.m_Pos, pChr->GetPos(), 54.0f))
		return;

	const int MaxClients = Server()->MaxClients();
	const NETADDR *pAddr = Server()->ClientAddr(ClientId);

	CClientMask TeamMask = pChr->TeamMask();
	for(int i = 0; i < MaxClients; i++)
	{
		CPlayer *pOtherPlayer = nullptr;
		if(Server()->ClientIngame(i))
			pOtherPlayer = GameServer()->m_apPlayers[i];

		if(pOtherPlayer && pOtherPlayer->Acc()->m_Configs.m_HidePowerUps)
			TeamMask.set(i, false);
	}

	CollectPowerup(Powerup, pPlayer);
	GameServer()->CreateSound(Powerup.m_Pos, SOUND_PICKUP_ARMOR, TeamMask);

	Powerup.m_aClients[ClientId].m_Collected = true;
	Powerup.m_aClients[ClientId].m_WasLoggedIn = pPlayer->Acc()->m_LoggedIn;
	Powerup.m_aClients[ClientId].m_Addr = *pAddr;

	for(int i = 0; i < MaxClients; i++)
	{
		if(i == ClientId || Powerup.m_aClients[i].m_Collected || !Server()->ClientIngame(i))
			continue;
		if(net_addr_comp_noport(pAddr, Server()->ClientAddr(i)) != 0)
			continue;

		Powerup.m_aClients[i].m_Collected = true;
		Powerup.m_aClients[i].m_Addr = *pAddr;
	}

	// Leave a short window for other players, then free the spawn slot.
	Powerup.m_Lifetime = std::min(Powerup.m_Lifetime, 30 * Server()->TickSpeed());
}

void CPowerUps::CollectPowerup(const CPowerUp &Powerup, CPlayer *pPlayer)
{
	const bool HidePowerUps = pPlayer->Acc()->m_Configs.m_HidePowerUps;

	if(!pPlayer->Acc()->m_LoggedIn)
	{
		if(!HidePowerUps)
		{
			pPlayer->SendChat("You need to be logged in to collect Powerups");
			pPlayer->SendChat("/register <name> <pw>");
			pPlayer->SetHidePowerUps(true); // Only show powerups once
		}
		return;
	}

	const int ClientId = pPlayer->GetCid();
	const long Value = Powerup.m_Data.m_Value;
	GameServer()->m_Quests.AddProgress(ClientId, EQuestType::POWERUPS);
	const long MsgAmount = (long)(Value * pPlayer->StatMultiplier());

	switch(Powerup.m_Data.m_Type)
	{
	case EPowerUp::XP:
	{
		pPlayer->GiveXP(Value);
		if(!HidePowerUps)
			pPlayer->SendChatFmt("+%ldXP for collecting a PowerUp!", MsgAmount);
	}
	break;
	case EPowerUp::MONEY:
	{
		pPlayer->GiveMoney(Value);
		if(!HidePowerUps)
			pPlayer->SendChatFmt("+%s for collecting a PowerUp!", FormatMoney(MsgAmount).c_str());
	}
	break;
	case EPowerUp::BOOST:
	{
		constexpr int Minutes = 60;
		const int AddTicks = Server()->TickSpeed() * Minutes * 60;
		const float BoostAmount = Value * 0.1f;

		char aBuf[128];
		if(GameServer()->m_BoostData.m_Ticks > 0)
		{
			GameServer()->m_BoostData.m_Ticks += AddTicks;
			if(BoostAmount > GameServer()->m_BoostData.m_Boost)
			{
				GameServer()->m_BoostData.m_Boost = BoostAmount;
				str_format(aBuf, sizeof(aBuf), "Boost upgraded to %.1fx and extended by %d minutes by '%s'!", GameServer()->m_BoostData.m_Boost, Minutes, Server()->ClientName(ClientId));
			}
			else
			{
				str_format(aBuf, sizeof(aBuf), "+%d minutes of %.1fx Boost added by '%s'!", Minutes, GameServer()->m_BoostData.m_Boost, Server()->ClientName(ClientId));
			}
		}
		else
		{
			GameServer()->m_BoostData.m_Boost = BoostAmount;
			GameServer()->m_BoostData.m_Ticks = AddTicks;
			str_format(aBuf, sizeof(aBuf), "+%.1fx Boost for %d minutes collected by '%s'!", BoostAmount, Minutes, Server()->ClientName(ClientId));
		}
		GameServer()->SendChat(-1, 0, aBuf);
	}
	break;
	default:
		break;
	}
}


void CPowerUps::OnSnap(int ClientId, bool GlobalSnap, bool RecordingDemo)
{
	for(CPowerUp &Powerup : m_vPowerups)
	{
		// The blink state belongs to the powerup rather than to a viewer, but it only ever flips on
		// an exact tick boundary so doing it here stays in step for everyone
		if((Server()->Tick() - Powerup.m_StartTick) % Server()->TickSpeed() == 0)
			Powerup.m_Switch = !Powerup.m_Switch;

		SnapPowerup(Powerup, ClientId);
	}
}

void CPowerUps::SnapPowerup(const CPowerUp &Powerup, int SnappingClient)
{
	if(!Powerup.m_PickupId.has_value())
		return;

	if(NetworkClipped(GameServer(), SnappingClient, Powerup.m_Pos))
		return;

	if(SnappingClient != SERVER_DEMO_CLIENT)
	{
		CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];
		if(!pSnapPlayer)
			return;

		if(pSnapPlayer->Acc()->m_Configs.m_HidePowerUps)
			return;

		const bool AuthedSpec = Server()->IsRconAuthed(SnappingClient) && pSnapPlayer->IsPaused();

		if(!AuthedSpec)
		{
			if(Powerup.m_aClients[SnappingClient].m_Collected)
			{
				return; // Hide already collected PowerUps
			}
			else
			{
				CCharacter *pChr = pSnapPlayer->GetCharacter();
				if(pChr && pChr->IsAlive() && m_aClientTeam[SnappingClient] != Powerup.m_Team)
					return;
			}
		}
	}

	// Make the powerup blink when about to disappear
	if(Powerup.m_Lifetime < Server()->TickSpeed() * 10 && (Server()->Tick() / (Server()->TickSpeed() / 4)) % 2 == 0)
		return;

	CGameTeams &Teams = GameServer()->m_pController->Teams();
	if(!Teams.SetMaskWithFlags(SnappingClient, Powerup.m_MultiMapIdx, Powerup.m_Team, CGameTeams::IGNORE_SOLO))
		return;

	const int SnappingClientVersion = Server()->GetClientVersion(SnappingClient);
	const bool SixUp = Server()->IsSixup(SnappingClient);
	const CSnapContext Context(SnappingClientVersion, SixUp, SnappingClient);

	GameServer()->SnapPickup(Context, Powerup.m_PickupId.value(), Powerup.m_Pos, Powerup.m_Switch, 0, -1, PICKUPFLAG_NO_PREDICT);

	for(const CPowerUp::CSnapData &Snap : Powerup.m_aSnap)
	{
		if(!Snap.m_Id.has_value())
			continue;

		const vec2 To = Powerup.m_Pos + Snap.m_To;
		const vec2 From = Powerup.m_Pos + Snap.m_From;
		GameServer()->SnapLaserObject(Context, Snap.m_Id.value(), To, From, Server()->Tick(), -1, Snap.m_LaserType, -1, -1, LASERFLAG_NO_PREDICT);
	}
}
