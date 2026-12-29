// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef GAME_SERVER_FOXNET_MAPPATH_H
#define GAME_SERVER_FOXNET_MAPPATH_H

#include <base/vmath.h>

#include <atomic>
#include <memory>
#include <unordered_map>
#include <vector>

class CCollision;

/**
 * The route a map is run along, from its start tiles to its finish tiles.
 *
 * Ported from the client's finish prediction (Entity-Client-DDNet,
 * src/game/client/components/entity/finish_prediction.cpp), which works the same route out to
 * guess how long a run will take. The checkpoint-teleporter dimension is left out here: these
 * maps are linear and rarely place it.
 *
 * The route is found in two passes, because one pass that treats freeze as impassable fails on
 * every map needing a freeze crossing, and one that ignores freeze walks straight through walls
 * of it:
 *
 *   1. The coarse pass ignores freeze and respects only what a player genuinely cannot pass. It
 *      answers "is the finish reachable at all", and ranks the start tiles.
 *   2. The refined pass searches the same grid with a second state bit for whether the player is
 *      frozen, surcharging every tile travelled while it is set, so the route avoids freeze
 *      where there is a way round and crosses it at its narrowest where there is not.
 *
 * None of this simulates a player. It cannot tell a reachable ledge from an unreachable one, so
 * it is an estimate of the way through and not a solution to the map.
 *
 * BuildGrid reads the map and must run on the main thread; Search takes only the grid and is
 * safe to run on a worker.
 */
class CMapPath
{
public:
	// Tile properties the search cares about, one bitfield per tile.
	enum
	{
		TILEINFO_SOLID = 1 << 0,
		TILEINFO_DEATH = 1 << 1,
		TILEINFO_FREEZE = 1 << 2,
		TILEINFO_DEEP = 1 << 3, // Deep freeze, which only a deep unfreeze tile clears
		TILEINFO_UNFREEZE = 1 << 4,
		TILEINFO_TELEIN = 1 << 5,
		TILEINFO_FINISH = 1 << 6,
		TILEINFO_START = 1 << 7,
		// A checkpoint teleporter entrance. The search does not follow these, since the
		// checkpoint dimension is not ported, but it records them: standing on one takes the
		// player away, so anything placing things on the map has to know where they are.
		TILEINFO_TELECHECKIN = 1 << 8,
		// Where a teleporter puts the player down, of either sort. The search does not read this
		// either -- an exit is ordinary ground to walk off -- but nothing should be placed on
		// one, since whoever arrives is standing on it before they can see it.
		TILEINFO_TELEOUT = 1 << 9,
		// Nothing below this tile in its column, down to the map's bottom edge, would stop or
		// thaw a falling tee: a frozen tee here falls out of the map
		TILEINFO_BOTTOMLESS = 1 << 11,
		// Standing here changes the tee's flags: a grenade pickup, a shield, a door switch. What
		// it changes is in CGrid::m_FlagChanges.
		TILEINFO_FLAGS = 1 << 12,
		// Part of a door, passable only while the door's flag is set. See CGrid::m_DoorFlagByCell.
		TILEINFO_DOOR = 1 << 13,
		// A solid tile a hook holds on, which a tee can pull itself up by
		TILEINFO_HOOKABLE = 1 << 14,
	};

	class CGrid
	{
	public:
		int m_Width = 0;
		int m_Height = 0;
		std::vector<unsigned short> m_vInfo;
		// The CANTMOVE_* directions a tee standing on this tile cannot leave in
		std::vector<unsigned char> m_vBlocked;
		// Teleporter links, as cell indices. Both directions are kept because the search runs
		// backwards from the finish and so needs the entrances of a given exit.
		std::unordered_map<int, std::vector<int>> m_TeleTargets;
		std::unordered_map<int, std::vector<int>> m_TeleSources;
		std::vector<int> m_vStarts;
		std::vector<int> m_vFinishes;
		// Time checkpoint groups in number order, standable tiles only. The route is threaded
		// through them so it follows the mapper's order instead of the cheapest shortcut.
		std::vector<std::vector<int>> m_vvTimeCheckpoints;
		// A few things the tee carries with it, as bits, and as a dimension of the search: one bit
		// for whether it has a grenade, on maps with a grenade pickup, and one per door switch
		// that can be opened, saying that switch's doors are open. 1 << bits states, so a map
		// with none of these has one and the dimension collapses away. A search layer is a
		// checkpoint group and a flag state together, numbered Group * m_FlagStates + Flags, so
		// the checkpoint group of a layer is Layer / m_FlagStates.
		//
		// The grenade matters because a tee with one climbs by jumping off its own explosions,
		// and carries on upward through freeze on the momentum: Hush's intended route climbs
		// fifty tiles that way. The doors matter because a map can guard its finish with one:
		// HyperEdge's finish is right beside the start, behind a door that opens only from a
		// switch on the far side of the map, and without the door the route walked straight in.
		int m_FlagStates = 1;
		// The grenade's bit, or 0 where there is none
		int m_GrenadeFlag = 0;
		// What the tee starts with: the doors the map's settings open by default (switch_open)
		int m_InitialFlags = 0;
		// Per cell, the bits standing there sets and the bits it clears
		std::unordered_map<int, std::pair<int, int>> m_FlagChanges;
		// Per door cell, the bit that has to be set for the door to be open
		std::unordered_map<int, int> m_DoorFlagByCell;
		// Each door bit and the switch number it stands for, so tracking can read the real state
		std::vector<std::pair<int, int>> m_vDoorSwitches;
		// Per cell, whether a thawed tee there has something to climb by: ground close enough
		// below to jump from, or a hookable tile close enough above or beside it to hook. Filled
		// in by the worker, see RiseSupport.
		std::vector<unsigned char> m_vRiseSupport;
		int Layers() const { return m_FlagStates; }
		// The flags a tee has once it is standing here, having arrived with Flags
		int ApplyFlags(int Cell, int Flags) const
		{
			if(!Has(Cell, TILEINFO_FLAGS))
				return Flags;
			const auto &[Set, Clear] = m_FlagChanges.at(Cell);
			return (Flags | Set) & ~Clear;
		}
		// Whether a tee with these flags can be standing here at all: a door has to be open, and
		// a tile that changes the flags leaves them changed
		bool FlagsFit(int Cell, int Flags) const
		{
			if(Has(Cell, TILEINFO_DOOR) && !(Flags & m_DoorFlagByCell.at(Cell)))
				return false;
			return ApplyFlags(Cell, Flags) == Flags;
		}
		// Read off the config when the snapshot is taken, because the worker must not touch it
		int m_FreezePenalty = 0;
		int m_TeleporterBias = 0;

		int Cells() const { return m_Width * m_Height; }
		bool Has(int Cell, int Info) const { return (m_vInfo[Cell] & Info) != 0; }
		bool Passable(int Cell) const { return (m_vInfo[Cell] & (TILEINFO_SOLID | TILEINFO_DEATH)) == 0; }
		vec2 Center(int Cell) const { return vec2((Cell % m_Width) * 32.0f + 16.0f, (Cell / m_Width) * 32.0f + 16.0f); }
	};

	class CRoute
	{
	public:
		int m_Width = 0;
		int m_Height = 0;
		std::vector<vec2> m_vPath; // Tile centres, start first
		std::vector<float> m_vArc; // Cumulative length along m_vPath, same size
		// How far there is left to travel from every tile to the finish, in hundredths of a tile.
		// Its own pass, not the refined search's: see TravelField. This is what places a tee
		// that is nowhere near the traced route but is still running the map: a team map's drag
		// part sends the two tees down different paths, and the one off the traced route is not
		// lost, it is running a path this does not know about.
		//
		// Travel, emphatically not cost. The search's cost is mostly freeze penalty wherever
		// there is freeze, so reading progress off it put a tee with three freeze tiles ahead of
		// it further from the finish than the start line was, and the readout collapsed to 0%
		// for the whole first half of the path. Cost picks the route; travel measures it.
		std::vector<int> m_vTravelLeft;
		// The same figure at each route node. It descends by construction, each step subtracting
		// its own length, which is what lets a tee's figure be looked up as an arc position.
		std::vector<int> m_vNodeTravelLeft;
		// Per tile, the next tile towards the finish on the travel field's own path. Following it
		// from anywhere gives the way out of there, which is how the branch a tee is actually on
		// gets found: walk it until it meets the route.
		std::vector<int> m_vTravelNext;
		// The tee's door flags at each node, same size as m_vPath, and which switch each door bit
		// is. A route can pass the same place twice, once with a door shut and once with it open:
		// HyperEdge's starts beside its finish and comes back to it after the switch, and tracking
		// that took the nearest node read nearly finished from the start line. See CTrack.
		std::vector<unsigned char> m_vNodeFlags;
		std::vector<std::pair<int, int>> m_vDoorSwitches;
		int m_DoorMask = 0;
		int m_InitialFlags = 0;
		// The route's own cells, mapped to the earliest node that uses them, so the walk above can
		// tell when it has arrived. A map rather than an array per tile: a route is a few thousand
		// cells against a map's hundreds of thousands.
		std::unordered_map<int, int> m_RouteNodeByCell;
		float m_Length = 0.0f;
		int m_FreezeTiles = 0; // Freeze the refined route still crosses
		// Hazard corners the route still threads between, which should be zero on all but a
		// handful of maps. Counted so that it cannot go wrong invisibly the way it used to.
		int m_EdgeSkips = 0;
		// Set when the refined pass produced nothing usable and this is the coarse route, which
		// ignores freeze. Reported rather than hidden: a route that silently stops being the
		// refined one looks exactly like a refinement that is not working.
		bool m_CoarseFallback = false;
		// What the search had to work with, for ec_finish_prediction_status. Usable starts being
		// zero while the total is not is the shape of the bug above.
		int m_UsableStarts = 0;
		int m_TotalStarts = 0;
		int m_TotalFinishes = 0;
		int m_TimeCheckpoints = 0; // Legs threaded through time checkpoints, 0 for one sweep
	};

	/** Takes a snapshot of everything the search reads. Main thread only. */
	static bool BuildGrid(const CCollision *pCollision, int FreezePenalty, int TeleporterBias, CGrid *pGrid);
	/**
	 * Works the route out of a grid. Safe on a worker: it touches nothing but the grid.
	 *
	 * Returns false where no route is worth offering, and leaves why in ppFailureReason as a
	 * literal that is never owned.
	 */
	static bool Search(const CGrid &Grid, const std::atomic<bool> &Abort, CRoute *pRoute, const char **ppFailureReason);

private:
	static void RiseSupport(CGrid *pGrid);
	static int HazardSides(const CGrid &Grid, int SideA, int SideB);
	static bool Coarse(const CGrid &Grid, const std::atomic<bool> &Abort, std::vector<int> *pvDistance, std::vector<int> *pvNext);
	static bool Refine(const CGrid &Grid, const std::atomic<bool> &Abort, const std::vector<int> &vSeeds,
		const std::vector<unsigned char> *pStopAt, int *pStopState,
		std::vector<int> *pvDistance, std::vector<int> *pvNext, int StopFlags = -1, int StopFrozen = -1);
	static bool TravelField(const CGrid &Grid, const std::atomic<bool> &Abort, std::vector<int> *pvTravel,
		std::vector<int> *pvNext);
	static std::vector<int> Trace(const CGrid &Grid, const std::vector<int> &vNext, int Start, int Stride,
		const std::vector<unsigned char> *pStopAt = nullptr, int *pEndState = nullptr, std::vector<int> *pvStates = nullptr);
	static int StartState(const CGrid &Grid, int Cell);
	static int StartStateIn(const CGrid &Grid, int Cell, const std::vector<int> &vDistance);
	static int PickStart(const CGrid &Grid, const std::vector<int> &vRank, const std::vector<int> &vReachable,
		bool Layered);
};

#endif // GAME_SERVER_FOXNET_MAPPATH_H
