// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "mappath.h"

#include <base/math.h>
#include <base/vmath.h>

#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <queue>
#include <unordered_map>
#include <vector>

// is that step scaled by sqrt(2), so a staircase costs what the diagonal does and the route does
// not prefer one of them for being counted cheaper than it is.
static constexpr int gs_StepCost = 100;
static constexpr int gs_DiagonalCost = 141;
// A teleporter is nearly free to take, but not free, so that a chain of them cannot tie with a
// shorter walk and leave the trace wandering between exits.
static constexpr int gs_TeleCost = 10;
// Deep freeze costs this much more than ordinary freeze, because time alone never clears it. A
// multiple of ec_finish_prediction_freeze_penalty, which is the real knob: the number of tiles of
// detour the route will take rather than enter one tile of freeze.
static constexpr int gs_DeepMultiplier = 2;
// Travelling one tile while frozen, on top of the step. This is the cost of being out of control
// rather than of the freeze itself, so it is a flat figure and not a multiple of the penalty.
//
// Ten tiles of it, where it was two, because a frozen tee does not travel under its own power at
// all: it carries whatever momentum put it there, and it stays frozen until something unfreezes
// it. Read against gs_ThawCost this is how far the route will glide frozen before it would rather
// stop and wait -- four tiles at this figure and thirteen at the old one, and thirteen tiles is a
// long way to sail through open air in a state the tee cannot steer out of. The glide was the
// visible symptom: on Afternight the route crossed one tile of freeze and then carried on frozen
// for thirteen more, with unfreeze tiles on the map it could have been heading for.
//
// Measured over seven maps, raising it changes which freeze the route crosses on none of them and
// the route's length by under ten nodes either way, and takes the gliding out: the longest glide
// goes from thirteen tiles to four on Afternight and from twenty-nine to three on Red-Solo, and
// the air crossed frozen over the two from a hundred and fifty-nine tiles to thirty-two.
//
// What a flat figure cannot do is cost the tenth tile of a glide more than the second. A cost
// that grows with how long the tee has been frozen is not a property of the tile it is standing
// on, so the frozen state would have to carry an age and the search would hold a copy of itself
// per age. Flat and high picks the same routes on every map tried, which is a great deal cheaper
// than being exactly right about the shape of the curve.
//
// It has to be separate from the cost of entering freeze, and the two were one and the same
// until this comment was written. A single surcharge on "the tee ends up frozen" is paid by the
// freeze tile and by the dry tile next to it alike, so once the bit was set, freeze cost exactly
// what air cost and the route had no reason left to leave it. It would avoid freeze beautifully
// right up to the first crossing and then plough through every patch after it, which is precisely
// what that looks like from inside the game.
static constexpr int gs_FrozenDriftCost = 1000;
// Waiting a freeze out where no unfreeze tile is in reach. Flat, and not large: a tee thaws by
// itself in a few seconds, so this is the time that costs, which is worth some tens of tiles
// however hard the route is trying to stay dry.
//
// And only on the ground. A frozen tee in mid-air falls until it lands or reaches an unfreeze
// tile; letting it wait there instead was the cheapest way past every one-tile freeze wall. On
// Afternight nine of thirteen crossings thawed on the very next tile, in open air, and the route
// never needed the unfreeze tile the map puts beside each wall.
static constexpr int gs_ThawCost = 4000;
// What one tile of climbing costs a frozen tee, in freeze crossings. A frozen tee cannot steer,
// so it only rises on momentum it had before freezing, and a route that needs it to climb is
// almost always one that should have crossed higher and dropped. Charged rather than forbidden,
// so a map whose only way on is a frozen climb (a teammate's hook) still has a route.
static constexpr int gs_FrozenRiseFreezes = 1;
// And what one tile of level travel costs it, on top of gs_FrozenDriftCost. A frozen tee does
// carry sideways on momentum, but only for a few tiles before it has fallen as far; a glide of
// fifty tiles across open air is not a thing it does. Falling diagonally is not charged.
static constexpr int gs_FrozenSlideCost = 2000;
// And what the sideways half of a diagonal costs it while falling, since a frozen tee has no air
// control to drift with and only carries the momentum it froze with. Without it the frozen fall
// down Afternight's x=934 shaft and a sideways glide out of it at row 41 were so nearly tied that
// the route flipped between them with the freeze penalty: right at 200, wrong at 211. With it the
// drawn route is matched to 98% at every penalty from 150 to 250.
static constexpr int gs_FrozenDriftSideCost = 2000;
// A tee that is already frozen and falls into more freeze does not notice it, so that step is not
// charged as a freeze crossing. Without this a freeze-filled shaft, which on Afternight is the
// way down, cost as much as walking through freeze and the route glided round it instead.
//
// Measured against a hand-drawn route of Afternight, as the share of the drawn tiles the route
// keeps within three tiles of: 76% before any of the frozen-movement rules, 92% with the thaw and
// climbing rules, 98% with this and the level charge -- and 91% with the level charge but not
// this, so it is this one that does the work.
static constexpr bool gs_FrozenFallIsFree = true;
// How far above the bottom edge an open column counts as already lost to a frozen tee. Only the
// last few rows: higher up, a frozen tee over an open column is usually passing over it (on a
// two-player map, being carried), and Hush's intended route does exactly that. Marking whole
// open columns cost Hush its refined route altogether. What this is for is the strip some maps
// leave under their lowest floor -- Hush has two rows of air below a freeze floor -- which a
// frozen tee falls into and then out of the map.
static constexpr int gs_BottomlessReach = 8;
// How high a grenade launch carries a tee, in tiles. Chaining four grenades gets a tee about
// fifty tiles up, which is what Hush's intended route does at x=716, through fifty tiles of
// freeze. A launch is a move of its own rather than a cheaper frozen climb: when a tee holding a
// grenade was simply allowed to climb frozen, it climbed anywhere, hundreds of tiles at a time.
static constexpr int gs_GrenadeLaunchReach = 50;
// And what firing one costs on top of the height and the freeze it passes, so a launch is not
// taken where walking would do
static constexpr int gs_GrenadeLaunchCost = 20 * gs_StepCost;

// How far from a checkpoint tile a checkpoint teleporter counts as its pair, and for how many of
// those steps freeze may be crossed. Same as the client's.
static constexpr int gs_TrapReach = 8;
static constexpr int gs_TrapCarry = 2;
// What taking a checkpoint teleporter costs, in freeze crossings
static constexpr int gs_TrapDeathFreezes = 20;
// The client's state budget for its checkpoint dimension
static constexpr int64_t gs_TrapMaxStates = 16 * 1024 * 1024;

// How many of the tee's flags the search tracks at most, a grenade and door switches together.
// Each one doubles the search, so this is a cap on how much a map with a lot of switches can ask
// for; the doors past it are left open. See CGrid::m_FlagStates.
// static constexpr int gs_MaxFlagBits = 3;

// How high a thawed tee gets off the ground by jumping, in tiles: about five and a half for the
// ground jump and four and a half more for the air jump at default tuning
static constexpr int gs_JumpReach = 10;
// And how far its hook reaches, in tiles. The default hook_length of 380 units is about twelve,
// and this is deliberately past it: on a gores map a tee hooks a teammate who is hooked to the
// wall, which reaches about twice as far, so support stops a tile short of nothing in the open
// while still counting ground a pair can plainly climb to.
static constexpr int gs_HookReach = 18;
// What climbing a tile costs a thawed tee with neither of those in reach, in freeze crossings,
// a frozen tee pays it too. See RiseSupport. Three, measured
// against a hand-drawn route of HyperEdge: one left a twenty-tile climb through open air cheaper
// than the way round (51% of the drawn route), three and up give 72%.
static constexpr int gs_UnsupportedRiseFreezes = 3;
// An edge skip costs this many freeze crossings per hazardous side. Two, because threading the
// exact point where two tiles meet is harder than walking into freeze that at least has an
// unfreeze tile somewhere after it, and a squeeze with freeze on both sides pays it twice.
static constexpr int gs_EdgeSkipMultiplier = 2;
// What one tile of freeze is worth to the progress field, as a multiple of a step. Nothing like
// the routing penalty, and that is the point: the route is being drawn, so it should go a long
// way round rather than touch freeze, but a tee that is already standing on a path with freeze
// ahead of it is going to push through, not walk two thirds of the map backwards. Weighting its
// way out the way the route is weighted makes the readout claim it has further to go than the
// start line did.
static constexpr int gs_TravelFreezeMultiplier = 8;
// And what an edge skip is worth to it, per hazardous side. The travel field is naive on purpose,
// but not about this: it is the field the branch back to the route is drawn from, and a branch
// that threads the corner between two freeze tiles is no more walkable than a route that does.
// Charged on the cost, which picks the way through, and not on the travel that comes out.
static constexpr int gs_TravelEdgeSkipMultiplier = 32;
// Beyond this the search would cost more memory than the rest of the client. Nothing in DDNet
// comes near it; the limit is only here so a corrupt or hostile map cannot ask for an unbounded
// allocation.
static constexpr int gs_MaxCells = 4 * 1024 * 1024;

// The refined search holds two ints per state, and the checkpoint dimension multiplies the state
// count by the number of groups, so this ceiling is a hundred and twenty-eight megabytes held by
// the worker while it runs and freed as soon as it is done. High, deliberately, because the maps
// that need the dimension are the big ones: BG13 at four hundred by three hundred and fifty with
// its seventeen checkpoints comes to five million states, and a four-hundred-by-five-hundred map
// with thirty of them to fourteen million. Past the ceiling the dimension is dropped and
// checkpoint teleporters go back to being tiles to stay off, which loses the route on a map built
// around them but is better than an allocation nobody asked for.
// static constexpr int gs_MaxStates = 16 * 1024 * 1024;

// Guards the packing of a distance into the top half of the queue key, and any map pathological
// enough to reach it is not one this is going to say anything useful about anyway.
static constexpr int gs_MaxDistance = 1 << 30;

// The refined pass's extra state bit, as an offset into the same arrays rather than a second set
static constexpr int gs_StateMobile = 0;
static constexpr int gs_StateFrozen = 1;

// The four orthogonal steps, as (dx, dy, the CANTMOVE_* that forbids them)
static constexpr int gs_aaSteps[4][3] = {
	{1, 0, CANTMOVE_RIGHT},
	{0, 1, CANTMOVE_DOWN},
	{-1, 0, CANTMOVE_LEFT},
	{0, -1, CANTMOVE_UP},
};

/**
 * The stoppers, as CCollision::GetMoveRestrictions reads them.
 *
 * Reimplemented rather than called, because the search runs off its own snapshot of the tile
 * layers and so has no CCollision to ask. Doors are left out: they need a switch state, which is
 * not a property of the map.
 */
static int MapPathRawRestrictions(int Tile, int Flags)
{
	Flags = Flags & (TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE);
	switch(Tile)
	{
	case TILE_STOP:
		switch(Flags)
		{
		case ROTATION_0: return CANTMOVE_DOWN;
		case ROTATION_90: return CANTMOVE_LEFT;
		case ROTATION_180: return CANTMOVE_UP;
		case ROTATION_270: return CANTMOVE_RIGHT;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_0): return CANTMOVE_UP;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_90): return CANTMOVE_RIGHT;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_180): return CANTMOVE_DOWN;
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_270): return CANTMOVE_LEFT;
		}
		break;
	case TILE_STOPS:
		switch(Flags)
		{
		case ROTATION_0:
		case ROTATION_180:
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_0):
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_180):
			return CANTMOVE_DOWN | CANTMOVE_UP;
		case ROTATION_90:
		case ROTATION_270:
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_90):
		case static_cast<int>(TILEFLAG_YFLIP) ^ static_cast<int>(ROTATION_270):
			return CANTMOVE_LEFT | CANTMOVE_RIGHT;
		}
		break;
	case TILE_STOPA:
		return CANTMOVE_LEFT | CANTMOVE_RIGHT | CANTMOVE_UP | CANTMOVE_DOWN;
	}
	return 0;
}

bool CMapPath::BuildGrid(const CCollision *pCollision, int FreezePenalty, int TeleporterBias, CGrid *pGrid)
{
	if(!pCollision || !pCollision->GameLayer())
		return false;

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	if(Width < 3 || Height < 3 || (int64_t)Width * (int64_t)Height > (int64_t)gs_MaxCells)
		return false;

	const int Cells = Width * Height;
	*pGrid = CGrid();
	pGrid->m_Width = Width;
	pGrid->m_Height = Height;
	pGrid->m_FreezePenalty = std::max(1, FreezePenalty);
	pGrid->m_TeleporterBias = std::max(0, TeleporterBias);
	pGrid->m_vInfo.assign(Cells, 0);
	pGrid->m_vBlocked.assign(Cells, 0);
	// Doors, switches and the grenade are not read here, so the flag dimension is one state and
	// FlagsFit always holds
	pGrid->m_FlagStates = 1;

	const CTile *pGame = pCollision->GameLayer();
	const CTile *pFront = pCollision->FrontLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();

	// Exits by number, so the entrances can be linked to them below. The layer is read directly
	// rather than through CCollision::TeleOuts, which fills its own lookup tables as a side
	// effect of being asked about a number that is not in them.
	std::unordered_map<int, std::vector<int>> Exits;
	// And the checkpoint teleporters' exits, by their checkpoint number
	std::map<int, std::vector<int>> CheckOuts;
	std::vector<std::pair<int, int>> Checks;
	std::map<int, std::vector<int>> TimeCheckpoints;

	std::vector<unsigned char> vRaw(Cells, 0);
	for(int Cell = 0; Cell < Cells; Cell++)
	{
		const int Game = pGame[Cell].m_Index;
		const int Front = pFront ? pFront[Cell].m_Index : 0;
		int Info = 0;

		if(Game == TILE_SOLID || Game == TILE_NOHOOK)
			Info |= TILEINFO_SOLID;
		if(Game == TILE_SOLID)
			Info |= TILEINFO_HOOKABLE;
		if(Game == TILE_DEATH || Front == TILE_DEATH)
			Info |= TILEINFO_DEATH;
		if(Game == TILE_FREEZE || Front == TILE_FREEZE || Game == TILE_LFREEZE || Front == TILE_LFREEZE)
			Info |= TILEINFO_FREEZE;
		if(Game == TILE_DFREEZE || Front == TILE_DFREEZE)
			Info |= TILEINFO_FREEZE | TILEINFO_DEEP;
		if(Game == TILE_UNFREEZE || Front == TILE_UNFREEZE ||
			Game == TILE_DUNFREEZE || Front == TILE_DUNFREEZE ||
			Game == TILE_LUNFREEZE || Front == TILE_LUNFREEZE)
			Info |= TILEINFO_UNFREEZE;
		if(Game == TILE_START || Front == TILE_START)
			Info |= TILEINFO_START;
		if(Game == TILE_FINISH || Front == TILE_FINISH)
			Info |= TILEINFO_FINISH;

		// A tile that both freezes and unfreezes is contradictory, and reading it as an unfreeze
		// is what would make the route walk into it, so freeze wins.
		if(Info & TILEINFO_FREEZE)
			Info &= ~TILEINFO_UNFREEZE;

		if(pTele)
		{
			const int Type = pTele[Cell].m_Type;
			if(Type == TILE_TELEIN || Type == TILE_TELEINEVIL)
				Info |= TILEINFO_TELEIN;
			else if(Type == TILE_TELECHECKIN || Type == TILE_TELECHECKINEVIL)
				Info |= TILEINFO_TELECHECKIN;
			else if(Type == TILE_TELECHECK)
				Checks.emplace_back(Cell, pTele[Cell].m_Number);
			else if(Type == TILE_TELECHECKOUT)
			{
				Info |= TILEINFO_TELEOUT;
				CheckOuts[pTele[Cell].m_Number].push_back(Cell);
			}
			else if(Type == TILE_TELEOUT)
			{
				Info |= TILEINFO_TELEOUT;
				Exits[pTele[Cell].m_Number].push_back(Cell);
			}
		}

		pGrid->m_vInfo[Cell] = (unsigned short)Info;
		vRaw[Cell] = (unsigned char)(MapPathRawRestrictions(Game, pGame[Cell].m_Flags) |
					     (pFront ? MapPathRawRestrictions(Front, pFront[Cell].m_Flags) : 0));

		if(Info & TILEINFO_START)
			pGrid->m_vStarts.push_back(Cell);
		if(Info & TILEINFO_FINISH)
			pGrid->m_vFinishes.push_back(Cell);

		for(const int Index : {Game, Front})
		{
			if(Index >= TILE_TIME_CHECKPOINT_FIRST && Index <= TILE_TIME_CHECKPOINT_LAST)
				TimeCheckpoints[Index - TILE_TIME_CHECKPOINT_FIRST].push_back(Cell);
		}
	}

	for(int Cell = 0; Cell < Cells; Cell++)
	{
		// A one-way blocker also holds a player standing on it, which is the one case where a
		// tile's own restriction applies rather than its neighbour's.
		int Blocked = 0;
		if(pGame[Cell].m_Index == TILE_STOP)
			Blocked |= MapPathRawRestrictions(TILE_STOP, pGame[Cell].m_Flags);
		if(pFront && pFront[Cell].m_Index == TILE_STOP)
			Blocked |= MapPathRawRestrictions(TILE_STOP, pFront[Cell].m_Flags);

		const int x = Cell % Width;
		const int y = Cell / Width;
		for(const auto &Step : gs_aaSteps)
		{
			const int Nx = x + Step[0];
			const int Ny = y + Step[1];
			if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Height)
			{
				Blocked |= Step[2];
				continue;
			}
			Blocked |= vRaw[Ny * Width + Nx] & Step[2];
		}
		pGrid->m_vBlocked[Cell] = (unsigned char)Blocked;
	}

	// Link every entrance to its exits, both ways round: the search runs backwards from the
	// finish and so needs the entrances of a given exit, and the trace that follows it needs
	// them the usual way.
	if(pTele)
	{
		for(int Cell = 0; Cell < Cells; Cell++)
		{
			if(!pGrid->Has(Cell, TILEINFO_TELEIN))
				continue;

			if(const auto Found = Exits.find(pTele[Cell].m_Number); Found != Exits.end())
			{
				for(int Exit : Found->second)
				{
					if(!pGrid->Passable(Exit))
						continue;
					pGrid->m_TeleTargets[Cell].push_back(Exit);
					pGrid->m_TeleSources[Exit].push_back(Cell);
				}
			}
			// An entrance whose number has no exit is ordinary ground: the server looks the
			// number up, finds the list empty and carries on, so a player walks over the tile.
			if(pGrid->m_TeleTargets.find(Cell) == pGrid->m_TeleTargets.end())
				pGrid->m_vInfo[Cell] &= (unsigned short)~TILEINFO_TELEIN;
		}
	}

	// Checkpoint teleporters, which a map can build its start line out of: demon's sixteen
	// start tiles are sixteen of them, and the course is reachable through nothing else, so
	// without this its finish has no route at all.
	//
	// The real rule needs the checkpoint the player is carrying, which is not ported. So an
	// entrance within gs_TrapReach of a checkpoint tile goes to that checkpoint's checkout, as
	// the client's TrapsByGroup does, and any other to the lowest one. Fly_to_the_Legends seals
	// its start in and leaves only by these.
	if(pTele && !CheckOuts.empty())
	{
		std::unordered_map<int, std::vector<int>> NearOuts;
		std::vector<int> vSeenAt(Cells, -1);
		int Mark = 0;
		for(const auto &[Start, Number] : Checks)
		{
			// The highest checkout at or below the checkpoint, as the server walks it down
			auto Found = CheckOuts.upper_bound(Number);
			if(Found == CheckOuts.begin() || !pGrid->Passable(Start) || pGrid->Has(Start, TILEINFO_FREEZE))
				continue;
			const int Out = (--Found)->first;
			Mark++;
			vSeenAt[Start] = Mark;
			std::vector<int> vQueue(1, Start);
			for(int Step = 0; Step < gs_TrapReach && !vQueue.empty(); Step++)
			{
				std::vector<int> vNext;
				for(int Cell : vQueue)
				{
					const int x = Cell % Width;
					const int y = Cell / Width;
					const auto Visit = [&](int Nx, int Ny) {
						const int To = Ny * Width + Nx;
						if(vSeenAt[To] == Mark || !pGrid->Passable(To))
							return;
						vSeenAt[To] = Mark;
						if(pGrid->Has(To, TILEINFO_TELECHECKIN))
							NearOuts[To].push_back(Out);
						else if(!pGrid->Has(To, TILEINFO_TELEIN) && (!pGrid->Has(To, TILEINFO_FREEZE) || Step < gs_TrapCarry))
							vNext.push_back(To);
					};
					for(int Dx = -1; Dx <= 1; Dx++)
					{
						for(int Dy = -1; Dy <= 1; Dy++)
						{
							const int Nx = x + Dx;
							const int Ny = y + Dy;
							if((!Dx && !Dy) || Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Height)
								continue;
							const int Block = (Dx > 0 ? CANTMOVE_RIGHT : Dx < 0 ? CANTMOVE_LEFT : 0) |
									  (Dy > 0 ? CANTMOVE_DOWN : Dy < 0 ? CANTMOVE_UP : 0);
							if(pGrid->m_vBlocked[Cell] & Block)
								continue;
							if(Dx && Dy && (!pGrid->Passable(y * Width + Nx) || !pGrid->Passable(Ny * Width + x)))
								continue;
							Visit(Nx, Ny);
						}
					}
				}
				vQueue = std::move(vNext);
			}
		}

		// The client only pairs these when its checkpoint dimension fits its state budget, so do
		// the same: Square_of_Gods is past it and its trap left the map through a frozen climb
		{
			std::vector<int> vGroups;
			for(const auto &[Cell, vOuts] : NearOuts)
				vGroups.insert(vGroups.end(), vOuts.begin(), vOuts.end());
			std::sort(vGroups.begin(), vGroups.end());
			vGroups.erase(std::unique(vGroups.begin(), vGroups.end()), vGroups.end());
			const int64_t Layers = 1 + (int64_t)vGroups.size();
			if((int64_t)Cells * 2 * Layers > gs_TrapMaxStates)
				NearOuts.clear();
		}

		const std::vector<int> vLowest(1, CheckOuts.begin()->first);
		for(int Cell = 0; Cell < Cells; Cell++)
		{
			if(!pGrid->Has(Cell, TILEINFO_TELECHECKIN))
				continue;

			const auto Near = NearOuts.find(Cell);
			std::vector<int> vOuts = Near != NearOuts.end() ? Near->second : vLowest;
			std::sort(vOuts.begin(), vOuts.end());
			vOuts.erase(std::unique(vOuts.begin(), vOuts.end()), vOuts.end());
			for(int Out : vOuts)
			{
				for(int Exit : CheckOuts[Out])
				{
					if(!pGrid->Passable(Exit))
						continue;
					pGrid->m_TeleTargets[Cell].push_back(Exit);
					pGrid->m_TeleSources[Exit].push_back(Cell);
				}
			}
			// Stepping on one is a teleport and not a step, so the search has to treat it as an
			// entrance. Where the lowest checkout is unreachable there is nothing to link and it
			// stays ordinary ground, as an entrance with no exit does above.
			if(pGrid->m_TeleTargets.find(Cell) != pGrid->m_TeleTargets.end())
				pGrid->m_vInfo[Cell] |= TILEINFO_TELEIN;
		}
	}

	for(const auto &[Number, vCells] : TimeCheckpoints)
	{
		std::vector<int> vUsable;
		for(int Cell : vCells)
			if(pGrid->Passable(Cell))
				vUsable.push_back(Cell);
		if(!vUsable.empty())
			pGrid->m_vvTimeCheckpoints.push_back(std::move(vUsable));
	}

	// Columns open all the way down. Walked bottom-up: a tile is bottomless while nothing
	// beneath it, down to the edge, would catch a falling player -- ground, a stopper, an
	// unfreeze tile that would give control back, or a teleporter that would take it away. The
	// bottom row's own m_vBlocked says it cannot move down, but that is the map edge talking.
	for(int x = 0; x < Width; x++)
	{
		bool Open = true;
		for(int y = Height - 1; y >= 0; y--)
		{
			const int Cell = y * Width + x;
			if(pGrid->Has(Cell, TILEINFO_SOLID | TILEINFO_UNFREEZE | TILEINFO_TELEIN) ||
				(y < Height - 1 && (pGrid->m_vBlocked[Cell] & CANTMOVE_DOWN)))
				Open = false;
			if(Open && Height - 1 - y < gs_BottomlessReach)
				pGrid->m_vInfo[Cell] |= TILEINFO_BOTTOMLESS;
		}
	}

	RiseSupport(pGrid);
	return true;
}

int CMapPath::HazardSides(const CGrid &Grid, int SideA, int SideB)
{
	const auto Threaded = [&](int Side) {
		return Grid.Has(Side, TILEINFO_FREEZE | TILEINFO_TELEIN);
	};
	return (Threaded(SideA) ? 1 : 0) + (Threaded(SideB) ? 1 : 0);
}

/**
 * The coarse pass: a reverse Dijkstra from every finish tile that ignores freeze.
 *
 * Reverse, because what is wanted is the cost from every tile to the finish rather than from one
 * tile to everywhere, so popping a cell relaxes the cells that can step *into* it.
 */
bool CMapPath::Coarse(const CGrid &Grid, const std::atomic<bool> &Abort, std::vector<int> *pvDistance, std::vector<int> *pvNext)
{
	const int Cells = Grid.Cells();
	const int Width = Grid.m_Width;
	const int NoWalkIn = TILEINFO_TELEIN;
	pvDistance->assign(Cells, -1);
	pvNext->assign(Cells, -1);

	// Packed as the distance in the high word and the cell in the low one, so the default
	// comparison orders by distance and the queue needs no comparator of its own.
	std::priority_queue<uint64_t, std::vector<uint64_t>, std::greater<uint64_t>> Queue;
	for(int Finish : Grid.m_vFinishes)
	{
		if(!Grid.Passable(Finish) || (*pvDistance)[Finish] == 0)
			continue;
		(*pvDistance)[Finish] = 0;
		Queue.push((uint64_t)Finish);
	}
	if(Queue.empty())
		return false;

	int Guard = 0;
	while(!Queue.empty())
	{
		if((++Guard & 0xffff) == 0 && Abort.load())
			return false;

		const uint64_t Top = Queue.top();
		Queue.pop();
		const int Distance = (int)(Top >> 32);
		const int Cell = (int)(Top & 0xffffffffu);
		if((*pvDistance)[Cell] != Distance)
			continue;

		const auto Relax = [&](int From, int Cost) {
			if(!Grid.Passable(From))
				return;
			const int Value = Distance + Cost;
			if(Value > gs_MaxDistance)
				return;
			if((*pvDistance)[From] >= 0 && (*pvDistance)[From] <= Value)
				return;
			(*pvDistance)[From] = Value;
			(*pvNext)[From] = Cell;
			Queue.push(((uint64_t)Value << 32) | (uint64_t)From);
		};

		// Whoever arrives here by teleporter. The lookup is skipped outright on the majority of
		// maps that have none, since it would otherwise be one hash probe per popped cell.
		if(!Grid.m_TeleSources.empty())
		{
			if(const auto Found = Grid.m_TeleSources.find(Cell); Found != Grid.m_TeleSources.end())
			{
				for(int Source : Found->second)
					Relax(Source, gs_TeleCost);
			}
		}

		const int x = Cell % Width;
		const int y = Cell / Width;
		for(const auto &Step : gs_aaSteps)
		{
			const int Nx = x - Step[0];
			const int Ny = y - Step[1];
			if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Grid.m_Height)
				continue;
			const int From = Ny * Width + Nx;
			// A tee standing on an entrance is taken away before it can walk off, so an entrance
			// only ever leads to its own exits.
			if(Grid.Has(From, NoWalkIn) || (Grid.m_vBlocked[From] & Step[2]))
				continue;
			Relax(From, gs_StepCost);
		}

		// Diagonals, only where both of their straight halves are open, so the route cannot slip
		// through the seam between two solid tiles meeting at a corner.
		for(int Dx = -1; Dx <= 1; Dx += 2)
		{
			for(int Dy = -1; Dy <= 1; Dy += 2)
			{
				const int Nx = x - Dx;
				const int Ny = y - Dy;
				if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Grid.m_Height)
					continue;
				const int From = Ny * Width + Nx;
				if(Grid.Has(From, NoWalkIn))
					continue;
				if(!Grid.Passable(Ny * Width + x) || !Grid.Passable(y * Width + Nx))
					continue;
				const int Block = (Dx > 0 ? CANTMOVE_RIGHT : CANTMOVE_LEFT) | (Dy > 0 ? CANTMOVE_DOWN : CANTMOVE_UP);
				if(Grid.m_vBlocked[From] & Block)
					continue;
				Relax(From, gs_DiagonalCost);
			}
		}
	}

	return true;
}

/**
 * The refined pass: the same reverse Dijkstra over twice the states, the extra bit being whether
 * the tee is frozen.
 *
 * Read forwards, a state is (cell, frozen) and the edges are
 *
 *     (X, f) -> (Y, 0)   Y unfreezes, one step
 *     (X, f) -> (Y, 1)   Y freezes, one step plus the cost of entering freeze, plus drift
 *     (X, f) -> (Y, f)   anything else, plus drift while f is set
 *     (X, 1) -> (X, 0)   X does not freeze, gs_ThawCost
 *
 * and what follows relaxes their predecessors instead. Because the surcharge is charged on the
 * tile being entered and an unfreeze tile is the one cheap way out of the frozen state, the
 * shortest path through this graph goes round freeze wherever there is a way round, crosses it at
 * its narrowest and onto an unfreeze tile where there is not, and still finds something on a map
 * where neither is on offer.
 */
bool CMapPath::Refine(const CGrid &Grid, const std::atomic<bool> &Abort, const std::vector<int> &vSeeds,
	const std::vector<unsigned char> *pStopAt, int *pStopState,
	std::vector<int> *pvDistance, std::vector<int> *pvNext, int StopFlags, int StopFrozen)
{
	if(pStopState)
		*pStopState = -1;
	const int Cells = Grid.Cells();
	const int Width = Grid.m_Width;
	// One tile of freeze is worth this many tiles of walking, so the route will go that far out of
	// its way rather than touch it. Finite, so a map with no dry way round still gets a route.
	// What it costs to set foot on freeze, which is the figure the penalty names
	const int FreezeEnterCost = Grid.m_FreezePenalty * gs_StepCost;
	const int DeepEnterCost = FreezeEnterCost * gs_DeepMultiplier;
	const int TeleEnterCost = gs_TeleCost + Grid.m_TeleporterBias * gs_StepCost;
	// A checkpoint teleporter is a death, priced as the client does
	const int TrapEnterCost = TeleEnterCost + gs_TrapDeathFreezes * FreezeEnterCost;
	// A layer is one flag state. See CGrid::m_FlagStates.
	const int FlagStates = std::max(1, Grid.m_FlagStates);
	const int Layers = FlagStates;
	// Walking onto a teleporter entrance is taking it, so nothing may leave one on foot
	const int NoWalkIn = TILEINFO_TELEIN;
	const auto EdgeSkipCost = [&](int SideA, int SideB) {
		return HazardSides(Grid, SideA, SideB) * gs_EdgeSkipMultiplier * FreezeEnterCost;
	};
	const int FrozenRiseCost = gs_FrozenRiseFreezes * FreezeEnterCost;
	// Read forwards: what a frozen tee pays on top of the step for its direction. Climbing is
	// charged heavily, travelling level is charged a little, and falling, which is what a frozen
	// tee does by itself, is not charged at all -- not even into more freeze, so the freeze
	// surcharge that cell carries is handed back. Deep freeze keeps the difference.
	//
	// Only straight down, though. A frozen tee has no air control to drift with, and with the
	// refund on diagonals too the route slid sideways through whole blocks of freeze: on Motus it
	// cut ten tiles diagonally through one rather than go round it, as the map's way does.
	const auto FrozenExtra = [&](int Cell, int Dy, bool Diagonal) {
		if(Dy < 0)
			return FrozenRiseCost;
		if(Dy == 0)
			return gs_FrozenSlideCost;
		if(Diagonal)
			return gs_FrozenDriftSideCost;
		return gs_FrozenFallIsFree && Grid.Has(Cell, TILEINFO_FREEZE) && !Grid.Has(Cell, TILEINFO_DEEP) ? -FreezeEnterCost : 0;
	};
	// Whether a tee on this cell is standing on something rather than falling past it. The bottom
	// edge of the map is not ground: the game reads the edge row again below it, so a tee over
	// air there keeps falling out of the map. Counting it as a floor gave Hush a thaw on the
	// bottom row a dozen times over, each one a frozen tee resetting itself on the border.
	const auto Grounded = [&](int Cell) {
		const int Below = Cell + Width;
		// Checked before m_vBlocked, which marks the bottom row as unable to move down
		if(Below >= Cells)
			return false;
		return Grid.Has(Below, TILEINFO_SOLID) || (Grid.m_vBlocked[Cell] & CANTMOVE_DOWN);
	};
	// What a thawed tee pays to climb, or travel level, into a tile: nothing where it could have
	// jumped or hooked to get there, a few freeze crossings where it could do neither. See
	// RiseSupport. Judged on the tile arrived at, not the one left: judged on the one left, a
	// step up from a supported tile was free and a step down always is, so the route crossed open
	// air by bobbing up and down a tile at a time -- the zig-zags Motus and HyperEdge grew.
	const int UnsupportedRiseCost = gs_UnsupportedRiseFreezes * FreezeEnterCost;
	// A tee holding a grenade climbs off its own explosions wherever it is
	const auto UnsupportedRise = [&](int To, int Flags) {
		if(Flags & Grid.m_GrenadeFlag)
			return 0;
		return (size_t)To < Grid.m_vRiseSupport.size() && !Grid.m_vRiseSupport[To] ? UnsupportedRiseCost : 0;
	};
	// Level travel into such a tile pays less, and has to: at most half of what a climb pays,
	// since a step down is free and a step up followed by a step down must never come out
	// cheaper than two level steps. With the two equal, the route did exactly that, all the way
	// across a room on HyperEdge whose floor is freeze.
	const auto UnsupportedLevel = [&](int To, int Flags) {
		return UnsupportedRise(To, Flags) / 3;
	};
	// And a frozen tee pays it too. It can neither jump nor hook, so a climb, or level travel
	// off the ground, is no more possible for it than for a thawed tee with nothing to climb by. Without this, freezing itself became the cheap way up: Motus's route took a
	// frozen stretch of nearly two hundred tiles once thawed climbing was charged.
	const auto FrozenUnsupported = [&](int From, int Dy) {
		if(Grid.m_vRiseSupport.empty())
			return 0;
		if(Dy < 0 || (Dy == 0 && !Grounded(From)))
			return UnsupportedRiseCost;
		return 0;
	};
	const size_t States = (size_t)Cells * 2 * Layers;
	pvDistance->assign(States, -1);
	pvNext->assign(States, -1);

	std::priority_queue<uint64_t, std::vector<uint64_t>, std::greater<uint64_t>> Queue;
	for(int Finish : vSeeds)
	{
		if(!Grid.Passable(Finish))
			continue;
		// Seeded in whichever state the tile actually allows, and that is the whole point of the
		// loop. A finish line laid on freeze is a standard way to build one, since the freeze is
		// what stops the tee, and such a tile has no mobile state at all.
		//
		// Seeding only the mobile state left this pass with nowhere to go from its own goal. On a
		// map whose every finish tile is freeze it reached twenty-seven cells out of six hundred
		// thousand, the route fell back to the coarse one, and the coarse one walks through
		// freeze wherever it likes. From inside the game that looks like a refinement that gives
		// up after the first crossing, which is nothing like the truth.
		//
		// Both states for an ordinary tile: arriving frozen still finishes.
		const bool Freezes = Grid.Has(Finish, TILEINFO_FREEZE);
		const bool Unfreezes = Grid.Has(Finish, TILEINFO_UNFREEZE);
		for(int Layer = 0; Layer < Layers; Layer++)
		{
			if(!Grid.FlagsFit(Finish, Layer % FlagStates))
				continue;
			for(int Frozen = 0; Frozen < 2; Frozen++)
			{
				if(Frozen == gs_StateMobile ? Freezes : Unfreezes)
					continue;
				const int State = ((Layer * 2) + Frozen) * Cells + Finish;
				if((*pvDistance)[State] == 0)
					continue;
				(*pvDistance)[State] = 0;
				Queue.push((uint64_t)State);
			}
		}
	}
	if(Queue.empty())
		return false;

	int Guard = 0;
	while(!Queue.empty())
	{
		if((++Guard & 0xffff) == 0 && Abort.load())
			return false;

		const uint64_t Top = Queue.top();
		Queue.pop();
		const int Distance = (int)(Top >> 32);
		const int State = (int)(Top & 0xffffffffu);
		if((*pvDistance)[State] != Distance)
			continue;

		const int Cell = State % Cells;
		const int Frozen = (State / Cells) % 2;
		const int Layer = State / (Cells * 2);
		const int Flags = Layer % FlagStates;

		// Arrived where this leg was headed, by the cheapest way there is -- with the flags the
		// tee really has there, where the caller knows them, so a leg cannot begin with a
		// grenade the tee never picked up or a door it never opened
		//
		// And frozen or not as the tee really is there, for the same reason: a leg that may begin
		// in either state will begin frozen wherever that is cheaper, and a tee does not set off
		// from the start line frozen. A freeze or unfreeze tile decides it whatever was asked.
		const int WantFrozen = Grid.Has(Cell, TILEINFO_FREEZE) ? gs_StateFrozen : (Grid.Has(Cell, TILEINFO_UNFREEZE) ? gs_StateMobile : StopFrozen);
		if(pStopAt && (*pStopAt)[Cell] && (StopFlags < 0 || Flags == Grid.ApplyFlags(Cell, StopFlags)) &&
			(WantFrozen < 0 || Frozen == WantFrozen))
		{
			if(pStopState)
				*pStopState = State;
			return true;
		}

		const auto Relax = [&](int From, int FromFrozen, int FromLayer, int Cost) {
			if(!Grid.Passable(From))
				return;
			// Likewise a tee on a pickup, a shield or a switch has what that tile gives it, and a
			// tee can only be in a door's tile while the door is open
			if(!Grid.FlagsFit(From, FromLayer % FlagStates))
				return;
			// A tee on a freeze tile is frozen and a tee on an unfreeze tile is not, so the other
			// half of those cells' states describes nothing and is left out. Reaching one is a
			// dead end rather than a wrong answer, since nothing relaxes back out of it, but it
			// is still half the queue on a map with a lot of freeze.
			if(Grid.Has(From, FromFrozen == gs_StateMobile ? TILEINFO_FREEZE : TILEINFO_UNFREEZE))
				return;
			// A frozen tee over a bottomless column falls out of the map. Hush's bottom corridor
			// is open to the edge, and without this the route froze once and slid along it for
			// four hundred tiles rather than taking the map's own freeze-and-unfreeze way.
			if(FromFrozen == gs_StateFrozen && Grid.Has(From, TILEINFO_BOTTOMLESS))
				return;
			const int Value = Distance + Cost;
			if(Value > gs_MaxDistance)
				return;
			const int FromState = ((FromLayer * 2) + FromFrozen) * Cells + From;
			if((*pvDistance)[FromState] >= 0 && (*pvDistance)[FromState] <= Value)
				return;
			(*pvDistance)[FromState] = Value;
			(*pvNext)[FromState] = State;
			Queue.push(((uint64_t)Value << 32) | (uint64_t)FromState);
		};

		const bool Freezes = Grid.Has(Cell, TILEINFO_FREEZE);
		const bool Unfreezes = Grid.Has(Cell, TILEINFO_UNFREEZE);

		// Thawing in place, for the crossing that has no unfreeze tile to land on. Only where the
		// tee has something to stand on: a frozen tee in the air falls, so it does not get to wait
		// the freeze out where it is. See gs_ThawCost.
		if(Frozen == gs_StateMobile && !Freezes && !Unfreezes && Grounded(Cell))
			Relax(Cell, gs_StateFrozen, Layer, gs_ThawCost);

		// Which states this cell can be stepped into from, and what the step costs. Freeze is
		// charged on arrival, so a crossing pays for its own width.
		// Two separate charges, and keeping them separate is the whole point. Setting foot on
		// freeze costs what the penalty says, every tile of it. Travelling while frozen costs a
		// little whatever is underfoot. A freeze tile pays both, so even a tee that is already
		// frozen is strongly pushed out of the freeze rather than along it.
		int Surcharge = 0;
		bool FromMobile = false;
		bool FromFrozen = false;
		if(Freezes)
		{
			// Reachable only as frozen, out of either state
			FromMobile = FromFrozen = Frozen == gs_StateFrozen;
			Surcharge = (Grid.Has(Cell, TILEINFO_DEEP) ? DeepEnterCost : FreezeEnterCost) + gs_FrozenDriftCost;
		}
		else if(Unfreezes)
		{
			// Reachable only as thawed, out of either state. A deep unfreeze clears ordinary
			// freeze too, and telling the two apart is not worth a third state.
			FromMobile = FromFrozen = Frozen == gs_StateMobile;
		}
		else
		{
			// Carries the state through
			FromMobile = Frozen == gs_StateMobile;
			FromFrozen = Frozen == gs_StateFrozen;
			Surcharge = Frozen == gs_StateFrozen ? gs_FrozenDriftCost : 0;
		}
		if(!FromMobile && !FromFrozen)
			continue;

		// A tile that changes some of the tee's flags could have been reached with those bits
		// either way, so the bits it touches are free in the step before it.
		int Touched = 0;
		if(Grid.Has(Cell, TILEINFO_FLAGS))
		{
			const auto &[Set, Clear] = Grid.m_FlagChanges.at(Cell);
			Touched = (Set | Clear) & (FlagStates - 1);
		}
		// FrozenCost is paid only by a tee that makes the step frozen, which is the one that
		// cannot choose its direction, and MobileCost only by one that makes it thawed
		const auto RelaxBoth = [&](int From, int Cost, int FrozenCost = 0, int MobileCost = 0) {
			// Every subset of the touched bits, the usual walk down from the full mask
			for(int Sub = Touched;; Sub = (Sub - 1) & Touched)
			{
				const int FromLayer = (Flags & ~Touched) | Sub;
				if(FromMobile)
					Relax(From, gs_StateMobile, FromLayer, Cost + MobileCost);
				if(FromFrozen)
					Relax(From, gs_StateFrozen, FromLayer, Cost + FrozenCost);
				if(Sub == 0)
					break;
			}
		};

		if(!Grid.m_TeleSources.empty())
		{
			if(const auto Found = Grid.m_TeleSources.find(Cell); Found != Grid.m_TeleSources.end())
			{
				for(int Source : Found->second)
					RelaxBoth(Source, (Grid.Has(Source, TILEINFO_TELECHECKIN) ? TrapEnterCost : TeleEnterCost) + Surcharge);
			}
		}

		// A grenade launch: a thawed tee holding a grenade jumps off its own explosions and goes
		// straight up, through freeze if there is any, and arrives here frozen if the last of
		// freeze or unfreeze it passed was freeze. Read backwards, that is a scan down the column
		// for the cells it could have been launched from. Only launches that pass through freeze
		// are added: through open air the ordinary steps already climb. See gs_GrenadeLaunchReach.
		if(Flags & Grid.m_GrenadeFlag)
		{
			// Whether the tee arrives frozen is settled by the first freeze or unfreeze tile
			// below the arrival point, the arrival tile included
			int Settled = Freezes ? gs_StateFrozen : (Unfreezes ? gs_StateMobile : -1);
			bool ThroughFreeze = Freezes;
			int Above = Cell;
			for(int Rise = 1; Rise <= gs_GrenadeLaunchReach; Rise++)
			{
				const int From = Above + Width;
				if(From >= Cells || !Grid.Passable(From) || (Grid.m_vBlocked[From] & CANTMOVE_UP))
					break;
				// Launched from here: the tee stands on it thawed, so not on freeze, and not on
				// an entrance, which would have taken it away first
				const int Arrives = Settled < 0 ? gs_StateMobile : Settled;
				if(ThroughFreeze && Arrives == Frozen && !Grid.Has(From, TILEINFO_FREEZE | NoWalkIn))
				{
					const int Cost = Rise * gs_StepCost + gs_GrenadeLaunchCost + FreezeEnterCost;
					Relax(From, gs_StateMobile, Flags, Cost);
				}
				// Passing through From on the way up
				if(Grid.Has(From, TILEINFO_TELEIN))
					break;
				if(Settled < 0 && Grid.Has(From, TILEINFO_FREEZE))
					Settled = gs_StateFrozen;
				else if(Settled < 0 && Grid.Has(From, TILEINFO_UNFREEZE))
					Settled = gs_StateMobile;
				ThroughFreeze = ThroughFreeze || Grid.Has(From, TILEINFO_FREEZE);
				Above = From;
			}
		}

		const int x = Cell % Width;
		const int y = Cell / Width;
		for(const auto &Step : gs_aaSteps)
		{
			const int Nx = x - Step[0];
			const int Ny = y - Step[1];
			if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Grid.m_Height)
				continue;
			const int From = Ny * Width + Nx;
			if(Grid.Has(From, NoWalkIn) || (Grid.m_vBlocked[From] & Step[2]))
				continue;
			// Step[1] is the step's direction read forwards, so negative is upward
			RelaxBoth(From, gs_StepCost + Surcharge, FrozenExtra(Cell, Step[1], false) + FrozenUnsupported(From, Step[1]), Step[1] < 0 ? UnsupportedRise(Cell, Flags) : (Step[1] == 0 ? UnsupportedLevel(Cell, Flags) : 0));
		}

		for(int Dx = -1; Dx <= 1; Dx += 2)
		{
			for(int Dy = -1; Dy <= 1; Dy += 2)
			{
				const int Nx = x - Dx;
				const int Ny = y - Dy;
				if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Grid.m_Height)
					continue;
				const int From = Ny * Width + Nx;
				if(Grid.Has(From, NoWalkIn))
					continue;
				// The two tiles the diagonal passes between
				const int SideX = Ny * Width + x;
				const int SideY = y * Width + Nx;
				if(!Grid.Passable(SideX) || !Grid.Passable(SideY))
					continue;
				const int Block = (Dx > 0 ? CANTMOVE_RIGHT : CANTMOVE_LEFT) | (Dy > 0 ? CANTMOVE_DOWN : CANTMOVE_UP);
				if(Grid.m_vBlocked[From] & Block)
					continue;
				// An edge skip. A diagonal passes through the single point where its two side
				// tiles meet, and where a side tile is freeze or a teleporter entrance the tee
				// has to thread that point exactly or be caught by it. That is a trick, not a
				// route, so each such side is charged a freeze crossing over again.
				//
				// Note what this costs if it is left out: neither side tile is solid, so the
				// step is legal and cheap, and because the route never enters either tile it is
				// recorded as crossing no freeze at all. A free shortcut that also reports
				// itself as clean.
				//
				// Charged rather than forbidden, so the rare map that genuinely demands the skip
				// still gets a route, after paying a long detour's worth for it.
				RelaxBoth(From, gs_DiagonalCost + Surcharge + EdgeSkipCost(SideX, SideY), FrozenExtra(Cell, Dy, true) + FrozenUnsupported(From, Dy), Dy < 0 ? UnsupportedRise(Cell, Flags) : 0);
			}
		}
	}

	return true;
}

/**
 * How far there is left to travel to the finish from every tile.
 *
 * A third pass, and a deliberately naive one. It has no frozen state and no edge-skip rule, and
 * it prices freeze at a few steps rather than a few hundred, so its idea of the way out of
 * anywhere is roughly what a player's would be: push through a little freeze, walk round a lot of
 * it. The route is not drawn from this; it only answers how far from done a tee is.
 *
 * Two values are carried. Cost picks the tree, mildly avoiding freeze. Travel accumulates the
 * actual length of each step taken, which is what comes out, because a surcharge is distance the
 * tee never moves and a teleporter moves it without travelling. Reading the cost out instead
 * would put a route over a few hundred freeze tiles thousands of tiles from the finish.
 */
bool CMapPath::TravelField(const CGrid &Grid, const std::atomic<bool> &Abort, std::vector<int> *pvTravel,
	std::vector<int> *pvNext)
{
	const int Cells = Grid.Cells();
	const int Width = Grid.m_Width;
	const int NoWalkIn = TILEINFO_TELEIN;
	std::vector<int> vCost(Cells, -1);
	pvTravel->assign(Cells, -1);
	pvNext->assign(Cells, -1);

	std::priority_queue<uint64_t, std::vector<uint64_t>, std::greater<uint64_t>> Queue;
	for(int Finish : Grid.m_vFinishes)
	{
		if(!Grid.Passable(Finish) || vCost[Finish] == 0)
			continue;
		vCost[Finish] = 0;
		(*pvTravel)[Finish] = 0;
		Queue.push((uint64_t)Finish);
	}
	if(Queue.empty())
		return false;

	int Guard = 0;
	while(!Queue.empty())
	{
		if((++Guard & 0xffff) == 0 && Abort.load())
			return false;

		const uint64_t Top = Queue.top();
		Queue.pop();
		const int Cost = (int)(Top >> 32);
		const int Cell = (int)(Top & 0xffffffffu);
		if(vCost[Cell] != Cost)
			continue;
		const int TravelHere = (*pvTravel)[Cell];
		int Surcharge = Grid.Has(Cell, TILEINFO_FREEZE) ? gs_StepCost * gs_TravelFreezeMultiplier : 0;

		// Step is the distance moved and comes out as travel. Extra is paid for choosing this way
		// rather than another and does not, since the tee does not move further for it.
		const auto Relax = [&](int From, int Step, int Extra) {
			if(!Grid.Passable(From))
				return;
			const int Value = Cost + Step + Surcharge + Extra;
			if(Value > gs_MaxDistance)
				return;
			if(vCost[From] >= 0 && vCost[From] <= Value)
				return;
			vCost[From] = Value;
			(*pvTravel)[From] = TravelHere + Step;
			(*pvNext)[From] = Cell;
			Queue.push(((uint64_t)Value << 32) | (uint64_t)From);
		};

		if(!Grid.m_TeleSources.empty())
		{
			if(const auto Found = Grid.m_TeleSources.find(Cell); Found != Grid.m_TeleSources.end())
			{
				for(int Source : Found->second)
				{
					// A teleporter is no distance travelled, which is also how the route's own
					// arc counts it
					if(Grid.Passable(Source))
						Relax(Source, 0, Grid.m_TeleporterBias * gs_StepCost);
				}
			}
		}

		const int x = Cell % Width;
		const int y = Cell / Width;
		for(const auto &Step : gs_aaSteps)
		{
			const int Nx = x - Step[0];
			const int Ny = y - Step[1];
			if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Grid.m_Height)
				continue;
			const int From = Ny * Width + Nx;
			if(Grid.Has(From, NoWalkIn) || (Grid.m_vBlocked[From] & Step[2]))
				continue;
			Relax(From, gs_StepCost, 0);
		}

		for(int Dx = -1; Dx <= 1; Dx += 2)
		{
			for(int Dy = -1; Dy <= 1; Dy += 2)
			{
				const int Nx = x - Dx;
				const int Ny = y - Dy;
				if(Nx < 0 || Nx >= Width || Ny < 0 || Ny >= Grid.m_Height)
					continue;
				const int From = Ny * Width + Nx;
				if(Grid.Has(From, TILEINFO_TELEIN))
					continue;
				const int SideX = Ny * Width + x;
				const int SideY = y * Width + Nx;
				if(!Grid.Passable(SideX) || !Grid.Passable(SideY))
					continue;
				const int Block = (Dx > 0 ? CANTMOVE_RIGHT : CANTMOVE_LEFT) | (Dy > 0 ? CANTMOVE_DOWN : CANTMOVE_UP);
				if(Grid.m_vBlocked[From] & Block)
					continue;
				Relax(From, gs_DiagonalCost,
					HazardSides(Grid, SideX, SideY) * gs_TravelEdgeSkipMultiplier * gs_StepCost);
			}
		}
	}

	return true;
}

/**
 * Walks a successor field from one state to the finish.
 *
 * Stride is the number of cells per state, so the same code reads the coarse field, which has one
 * state per cell, and the refined one, which has two. Repeated cells are dropped, because the
 * thaw edge's successor is on the cell it started from.
 */
std::vector<int> CMapPath::Trace(const CGrid &Grid, const std::vector<int> &vNext, int Start, int Stride,
	const std::vector<unsigned char> *pStopAt, int *pEndState, std::vector<int> *pvStates)
{
	std::vector<int> vPath;
	if(pvStates)
		pvStates->clear();
	// The distance strictly decreases along the trace, so no state repeats and this bound cannot
	// be reached. Bailing out rather than asserting keeps a broken map from taking the client
	// down with it.
	const size_t Limit = vNext.size() + 2;
	int State = Start;
	while(State >= 0 && (size_t)State < vNext.size())
	{
		const int Cell = State % Stride;
		if(vPath.empty() || vPath.back() != Cell)
		{
			vPath.push_back(Cell);
			if(pvStates)
				pvStates->push_back(State);
		}
		else if(pvStates)
			pvStates->back() = State;
		if(pStopAt ? (*pStopAt)[Cell] != 0 : Grid.Has(Cell, TILEINFO_FINISH))
		{
			// The state the tee arrives in, so the next leg can begin in it
			if(pEndState)
				*pEndState = State;
			break;
		}
		if(vPath.size() > Limit)
		{
			vPath.clear();
			if(pvStates)
				pvStates->clear();
			break;
		}
		State = vNext[State];
	}
	return vPath;
}

/**
 * Picks the start tile the route is measured from.
 *
 * The one with the most map ahead of it, so that a map whose start tiles are spread out does not
 * get a quietly shortened route, and with it every percentage read off that route. "Most" is
 * judged on vRank, which is the coarse field: ranking by the refined cost instead would pick
 * whichever start tile has the *worst* route rather than the one furthest from the finish, since
 * the refined cost is mostly freeze penalty wherever there is freeze.
 *
 * The candidate also has to be somewhere the search that will be traced can actually begin,
 * which is what vReachable is for. Both fields put the mobile state first, so a cell indexes
 * either of them directly.
 *
 * Checking that is not a formality. A start line capped with a freeze tile at each end is a
 * normal mapping idiom, and such a tile has a perfectly good coarse distance and no mobile state
 * at all. Choosing it on the coarse field alone threw away the entire refined route and fell
 * back to the one that ignores freeze, which is exactly what it looked like: a refinement that
 * had stopped working.
 */
int CMapPath::StartState(const CGrid &Grid, int Cell)
{
	// Mobile unless the tile freezes on contact
	const int Frozen = Grid.Has(Cell, TILEINFO_FREEZE) ? gs_StateFrozen : gs_StateMobile;
	// With what the map starts the tee with, and whatever the start tile itself changes
	const int Layer = Grid.ApplyFlags(Cell, Grid.m_InitialFlags);
	return ((Layer * 2) + Frozen) * Grid.Cells() + Cell;
}

/**
 * Which of a start tile's states the route is actually traced from.
 *
 * The nominal one, or none: with one layer per flag state there is no other to try.
 */
int CMapPath::StartStateIn(const CGrid &Grid, int Cell, const std::vector<int> &vDistance)
{
	const int Nominal = StartState(Grid, Cell);
	if((size_t)Nominal < vDistance.size() && vDistance[Nominal] >= 0)
		return Nominal;
	return -1;
}

int CMapPath::PickStart(const CGrid &Grid, const std::vector<int> &vRank, const std::vector<int> &vReachable,
	bool Layered)
{
	// A start tile in freeze only where there is no other. Capping a start line with freeze at
	// each end is common, and a tee does not begin a run standing in the cap: on Afternight the
	// route set off from the frozen top end of the line and drifted eighteen tiles back behind
	// the start to find somewhere to thaw.
	for(const bool AllowFreeze : {false, true})
	{
		int Start = -1;
		int Best = -1;
		for(int Candidate : Grid.m_vStarts)
		{
			if(!Grid.Passable(Candidate) || vRank[Candidate] < 0)
				continue;
			if(!AllowFreeze && Grid.Has(Candidate, TILEINFO_FREEZE))
				continue;
			const int State = Layered ? StartStateIn(Grid, Candidate, vReachable) : Candidate;
			if(State < 0 || (size_t)State >= vReachable.size() || vReachable[State] < 0)
				continue;
			if(vRank[Candidate] > Best)
			{
				Best = vRank[Candidate];
				Start = State;
			}
		}
		if(Start >= 0)
			return Start;
	}
	return -1;
}

/**
 * Where a thawed tee can climb from.
 *
 * The search has no gravity: a tee that is not frozen can step upward anywhere for the price of a
 * step. So a route could rise twenty tiles through open air, which is what HyperEdge's did to
 * reach its door switch, while the real way there drops onto it from above. A tee climbs by
 * jumping off the ground or by hooking something above or beside it, so a cell is support where
 * it has one of those within reach. A climb from anywhere else is charged in Refine, not forbidden, because
 * a map can lift a tee by means the search does not know about.
 *
 * Done on the worker rather than in BuildGrid, since the hook half visits every cell within
 * reach of every exposed hookable tile.
 */
void CMapPath::RiseSupport(CGrid *pGrid)
{
	const int Width = pGrid->m_Width;
	const int Height = pGrid->m_Height;
	const int Cells = pGrid->Cells();
	pGrid->m_vRiseSupport.clear();
	pGrid->m_vRiseSupport.assign(Cells, 0);

	// Ground: somewhere a tee can sit, and jump from, close enough below. A tee is held up by
	// whatever is under the edges of its body, while freeze only counts at its centre, so it can
	// sit at the very edge of a solid tile with its centre over the gap or the freeze beside it.
	// That edge seat is how HyperEdge's x=44 shaft is climbed, and counting only the tile straight
	// below made the route take a climb through open air instead.
	const auto Solid = [&](int x, int y) {
		return x >= 0 && x < Width && y < Height && pGrid->Has(y * Width + x, TILEINFO_SOLID);
	};
	for(int x = 0; x < Width; x++)
	{
		int SinceSeat = gs_JumpReach + 1;
		for(int y = Height - 1; y >= 0; y--)
		{
			const int Cell = y * Width + x;
			if(pGrid->Has(Cell, TILEINFO_SOLID))
			{
				SinceSeat = gs_JumpReach + 1;
				continue;
			}
			// The bottom row's m_vBlocked is the map edge, not ground
			const bool Stopper = y < Height - 1 && (pGrid->m_vBlocked[Cell] & CANTMOVE_DOWN);
			// An edge seat needs a ledge: the solid tile diagonally below has to have open space
			// on top of it, or every tile beside a wall would be one and walls would be ladders
			const auto Ledge = [&](int Side) { return Solid(x + Side, y + 1) && !Solid(x + Side, y); };
			const bool Seat = !pGrid->Has(Cell, TILEINFO_FREEZE) &&
					  (Solid(x, y + 1) || Ledge(-1) || Ledge(1) || Stopper);
			SinceSeat = Seat ? 0 : SinceSeat + 1;
			if(SinceSeat <= gs_JumpReach)
				pGrid->m_vRiseSupport[Cell] = 1;
		}
	}

	// Hooks: every cell below or beside an exposed hookable tile and within hook reach of it. A
	// tee hooks sideways as readily as upward, so level ground within reach of a wall is as good
	// a place to climb from as the air under a ceiling.
	const int Reach = gs_HookReach;
	for(int Tile = 0; Tile < Cells; Tile++)
	{
		if(!pGrid->Has(Tile, TILEINFO_HOOKABLE))
			continue;
		const int Tx = Tile % Width;
		const int Ty = Tile / Width;
		bool Exposed = false;
		for(const auto &Step : gs_aaSteps)
		{
			const int Nx = Tx + Step[0];
			const int Ny = Ty + Step[1];
			if(Nx >= 0 && Nx < Width && Ny >= 0 && Ny < Height && pGrid->Passable(Ny * Width + Nx))
				Exposed = true;
		}
		if(!Exposed)
			continue;
		for(int Dy = 0; Dy <= Reach && Ty + Dy < Height; Dy++)
		{
			for(int Dx = -Reach; Dx <= Reach; Dx++)
			{
				if((Dx == 0 && Dy == 0) || Dx * Dx + Dy * Dy > Reach * Reach ||
					Tx + Dx < 0 || Tx + Dx >= Width)
					continue;
				pGrid->m_vRiseSupport[(Ty + Dy) * Width + Tx + Dx] = 1;
			}
		}
	}
}

bool CMapPath::Search(const CGrid &Grid, const std::atomic<bool> &Abort, CRoute *pOut, const char **ppFailureReason)
{
	const int Cells = Grid.Cells();

	std::vector<int> vCoarseDistance;
	std::vector<int> vCoarseNext;
	if(!Coarse(Grid, Abort, &vCoarseDistance, &vCoarseNext) || Abort.load())
	{
		*ppFailureReason = Grid.m_vFinishes.empty() ? "the map has no finish tile" :
							      "no finish tile is one the search can stand on";
		return false;
	}

	std::vector<int> vPath;
	// The search state at each node of vPath, for the flags the tee has there
	std::vector<int> vPathStates;
	std::vector<int> vTravelLeft;
	std::vector<int> vTravelNext;
	bool Fallback = false;
	int UsableStarts = 0;
	int Legs = 0;
	{
		std::vector<int> vDistance;
		std::vector<int> vNext;
		int Start = -1;

		// Leg by leg through the time checkpoints, as the client does, so the route obeys the
		// map's order: one sweep on Square_of_Gods took a checkpoint trap out of the map
		if(!Grid.m_vvTimeCheckpoints.empty())
		{
			std::vector<unsigned char> vFromFlags(Cells, 0);
			std::vector<unsigned char> vToFlags(Cells, 0);
			std::vector<int> vLegPath;
			std::vector<int> vLegStates;
			const size_t Groups = Grid.m_vvTimeCheckpoints.size() + 2;
			bool Ok = true;
			int LegFlags = Grid.m_InitialFlags;
			int LegFrozen = gs_StateMobile;
			for(size_t Index = 0; Index + 1 < Groups && Ok; Index++)
			{
				const std::vector<int> &vFrom = Index == 0 ? Grid.m_vStarts : Grid.m_vvTimeCheckpoints[Index - 1];
				const std::vector<int> &vTo = Index + 2 == Groups ? Grid.m_vFinishes : Grid.m_vvTimeCheckpoints[Index];
				std::fill(vToFlags.begin(), vToFlags.end(), (unsigned char)0);
				for(int Cell : vTo)
					vToFlags[Cell] = 1;

				// Set off from where the last leg arrived, the whole group only if that has no way on
				const bool Joined = !vLegPath.empty();
				int StopState = -1;
				bool Found = false;
				for(int Attempt = Joined ? 0 : 1; Attempt < 2 && !Found && !Abort.load(); Attempt++)
				{
					std::fill(vFromFlags.begin(), vFromFlags.end(), (unsigned char)0);
					if(Attempt == 0)
						vFromFlags[vLegPath.back()] = 1;
					else
					{
						bool Dry = false;
						if(Index == 0)
							for(int Cell : vFrom)
								Dry = Dry || (Grid.Passable(Cell) && !Grid.Has(Cell, TILEINFO_FREEZE));
						for(int Cell : vFrom)
							if(!Dry || !Grid.Has(Cell, TILEINFO_FREEZE))
								vFromFlags[Cell] = 1;
					}
					Found = Refine(Grid, Abort, vTo, &vFromFlags, &StopState, &vDistance, &vNext,
							Grid.m_FlagStates > 1 ? LegFlags : -1, LegFrozen) &&
						StopState >= 0;
				}
				if(!Found)
				{
					Ok = false;
					break;
				}
				if(Index == 0)
				{
					for(int Candidate : Grid.m_vStarts)
					{
						if(Grid.Passable(Candidate) && StartStateIn(Grid, Candidate, vDistance) >= 0)
							UsableStarts++;
					}
				}
				int EndState = -1;
				std::vector<int> vStepStates;
				const std::vector<int> vStep = Trace(Grid, vNext, StopState, Cells, &vToFlags, &EndState, &vStepStates);
				if(EndState >= 0)
				{
					LegFlags = (EndState / (Cells * 2)) % std::max(1, Grid.m_FlagStates);
					LegFrozen = (EndState / Cells) % 2;
				}
				if(vStep.size() < 2)
				{
					Ok = false;
					break;
				}
				const int Skip = vLegPath.empty() || vLegPath.back() != vStep.front() ? 0 : 1;
				vLegPath.insert(vLegPath.end(), vStep.begin() + Skip, vStep.end());
				vLegStates.insert(vLegStates.end(), vStepStates.begin() + Skip, vStepStates.end());
			}
			if(Ok && vLegPath.size() >= 2)
			{
				vPath = std::move(vLegPath);
				vPathStates = std::move(vLegStates);
				Legs = (int)Grid.m_vvTimeCheckpoints.size();
			}
			else
				UsableStarts = 0;
		}

		if(vPath.size() < 2 && Refine(Grid, Abort, Grid.m_vFinishes, nullptr, nullptr, &vDistance, &vNext))
		{
			Start = PickStart(Grid, vCoarseDistance, vDistance, true);
			for(int Candidate : Grid.m_vStarts)
			{
				if(Grid.Passable(Candidate) && vCoarseDistance[Candidate] >= 0 &&
					StartStateIn(Grid, Candidate, vDistance) >= 0)
					UsableStarts++;
			}
			if(Start >= 0)
				vPath = Trace(Grid, vNext, Start, Cells, nullptr, nullptr, &vPathStates);
		}
		if(vPath.size() < 2)
		{
			// Nothing usable came back, so the coarse route stands in. Worse, since it walks
			// through freeze and takes every checkpoint teleporter to be joined to every exit,
			// but a route is more use than none.
			Fallback = true;
			Start = PickStart(Grid, vCoarseDistance, vCoarseDistance, false);
			if(Start >= 0)
				vPath = Trace(Grid, vCoarseNext, Start % Cells, Cells, nullptr, nullptr, &vPathStates);
		}
		if(!TravelField(Grid, Abort, &vTravelLeft, &vTravelNext))
		{
			vTravelLeft.clear();
			vTravelNext.clear();
		}
	}
	vCoarseDistance = std::vector<int>();
	vCoarseNext = std::vector<int>();

	if(vPath.size() < 2 || Abort.load())
	{
		if(Grid.m_vStarts.empty())
			*ppFailureReason = "the map has no start tile";
		else if(UsableStarts == 0)
			*ppFailureReason = "no start tile has a way through to the finish";
		else
			*ppFailureReason = "the route traced from the start went nowhere";
		return false;
	}

	auto pRoute = std::make_unique<CRoute>();
	pRoute->m_Width = Grid.m_Width;
	pRoute->m_Height = Grid.m_Height;
	pRoute->m_CoarseFallback = Fallback;
	pRoute->m_UsableStarts = UsableStarts;
	pRoute->m_TotalStarts = (int)Grid.m_vStarts.size();
	pRoute->m_TotalFinishes = (int)Grid.m_vFinishes.size();
	pRoute->m_TimeCheckpoints = Legs;
	// The door flags at each node. The coarse fallback carries no flags and leaves them clear,
	// which is right for it: it ignores doors altogether.
	pRoute->m_vDoorSwitches = Grid.m_vDoorSwitches;
	for(const auto &[Flag, Number] : Grid.m_vDoorSwitches)
		pRoute->m_DoorMask |= Flag;
	pRoute->m_InitialFlags = Grid.m_InitialFlags;
	if(vPathStates.size() == vPath.size())
	{
		pRoute->m_vNodeFlags.reserve(vPath.size());
		for(int State : vPathStates)
			pRoute->m_vNodeFlags.push_back((unsigned char)(((State / (Cells * 2)) % std::max(1, Grid.m_FlagStates)) & pRoute->m_DoorMask));
	}
	pRoute->m_vPath.reserve(vPath.size());
	pRoute->m_vArc.reserve(vPath.size());
	pRoute->m_vNodeTravelLeft.reserve(vPath.size());
	// The travel field is its own pass and does not follow checkpoint teleporters, so on a map
	// built on those it reaches only the last section and has nothing to say about the rest of
	// the route. Carrying the previous node's figure over the gap would not be a worse estimate,
	// it would be a wrong one: every node before the first covered one would read as standing at
	// the finish. All of the route or none of it.
	bool TravelFieldCovers = true;
	for(size_t Node = 0; Node < vPath.size(); Node++)
	{
		const vec2 Pos = Grid.Center(vPath[Node]);
		if(Node)
		{
			// A teleporter is a jump between two tiles nowhere near each other, and counting the
			// gap as distance travelled would put most of the map's length inside it. Only
			// neighbouring tiles add to the arc.
			const int Previous = vPath[Node - 1];
			const int Dx = std::abs(vPath[Node] % Grid.m_Width - Previous % Grid.m_Width);
			const int Dy = std::abs(vPath[Node] / Grid.m_Width - Previous / Grid.m_Width);
			if(Dx <= 1 && Dy <= 1)
				pRoute->m_Length += distance(pRoute->m_vPath.back(), Pos);
		}
		if(Grid.Has(vPath[Node], TILEINFO_FREEZE))
			pRoute->m_FreezeTiles++;
		if(Node)
		{
			const int Previous = vPath[Node - 1];
			const int Px = Previous % Grid.m_Width, Py = Previous / Grid.m_Width;
			const int Cx = vPath[Node] % Grid.m_Width, Cy = vPath[Node] / Grid.m_Width;
			if(std::abs(Cx - Px) == 1 && std::abs(Cy - Py) == 1)
				pRoute->m_EdgeSkips += HazardSides(Grid, Cy * Grid.m_Width + Px, Py * Grid.m_Width + Cx);
		}
		pRoute->m_vPath.push_back(Pos);
		pRoute->m_vArc.push_back(pRoute->m_Length);

		// Clamped to descend. It does anyway along the route it was traced from, each step
		// subtracting its own length, but a binary search is only correct on a sequence that is
		// actually ordered and a coarse fallback route is not traced from this field.
		int TravelLeft = vTravelLeft.empty() ? -1 : vTravelLeft[vPath[Node]];
		if(TravelLeft < 0)
		{
			TravelFieldCovers = false;
			TravelLeft = pRoute->m_vNodeTravelLeft.empty() ? 0 : pRoute->m_vNodeTravelLeft.back();
		}
		if(!pRoute->m_vNodeTravelLeft.empty())
			TravelLeft = std::min(TravelLeft, pRoute->m_vNodeTravelLeft.back());
		pRoute->m_vNodeTravelLeft.push_back(TravelLeft);
	}
	// The client threw the route away where the travel field has a gap over it, because its
	// readout is unusable away from the drawn line. Nothing here reads that field, so a gap is
	// no reason to have no route.
	(void)TravelFieldCovers;
	pRoute->m_vTravelLeft = std::move(vTravelLeft);
	pRoute->m_vTravelNext = std::move(vTravelNext);
	// Latest node wins. Where the route uses a cell twice, a branch arriving there is rejoining
	// at the furthest point along the route that the cell stands for, which is the one worth
	// coming back to: the earlier visit is ground the tee has already covered.
	for(size_t Node = 0; Node < vPath.size(); Node++)
		pRoute->m_RouteNodeByCell[vPath[Node]] = (int)Node;

	if(pRoute->m_Length <= 0.0f || Abort.load())
	{
		*ppFailureReason = "the route has no length";
		return false;
	}

	*pOut = std::move(*pRoute);
	return true;
}
