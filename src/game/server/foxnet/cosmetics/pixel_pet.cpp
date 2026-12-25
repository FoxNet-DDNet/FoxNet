// Made by qxdFox
#include "pixel_pet.h"

#include <base/log.h>
#include <base/math.h>
#include <base/str.h>
#include <base/time.h>
#include <base/vmath.h>

#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/gamecore.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>

// Pixel grid the chain steps on. The client draws a door head as a 16x16 brick
const constexpr float PixelSize = 14.0f;
// How far the head may drift off to the side before it turns, so it runs straight lines like the
// snake instead of flipping axis every cell on a diagonal
const constexpr float TurnSlack = 22.0f;
// Least budget it gains a tick, so it still crawls the last cells in once the head has stopped
const constexpr float SettleCrawl = 2.0f;
// Cells the head may step in one tick, enough to keep up at SprintSpeed on a diagonal
const constexpr int MaxStepsPerTick = 8;

// Spot it hovers at, straight above the owner
const constexpr float HoverHeight = 48.0f;

// Owner counts as still while they stay this close to one spot, and how long before the pet idles
const constexpr float StillRadius = 48.0f;
const constexpr float IdleAfterSeconds = 0.75f;
// Ticks of real movement needed to drop out of idle, so a one tick blip can't flip the target
const constexpr int MoveTicksToWake = 5;
// Box above the owner it roams in, wider than tall. Bottom leaves room to arc without touching the tee
const constexpr float IdleBoxHalfWidth = 100.0f;
const constexpr float IdleBoxTop = 125.0f;
const constexpr float IdleBoxBottom = 60.0f;
// Constant cruise and a slow turn, so it glides in arcs instead of snapping between spots
const constexpr float IdleSpeed = 1.6f;
const constexpr float IdleTurn = 0.07f;
// Spots closer than this or needing a sharper turn than this get rerolled
const constexpr float WaypointMinDist = 50.0f;
const constexpr float WaypointMaxTurn = pi * 0.5f;
const constexpr int WaypointTries = 12;
// Next spot is taken this far out, so it never decelerates into one and stalls there
const constexpr float WaypointReached = 24.0f;
// Give up on a spot it hasn't reached in this long
const constexpr float WaypointSeconds = 4.0f;

// Pushed out of this radius around the owner so it never crosses the tee
const constexpr float AvoidRadius = 48.0f;

// Sides of the owner it can move to when walls are in the way, above first
enum
{
	SIDE_ABOVE,
	SIDE_LEFT,
	SIDE_RIGHT,
	SIDE_BELOW,
	NUM_SIDES
};
// Points sampled across a box to see how free it is
const constexpr int FreeCols = 5;
const constexpr int FreeRows = 3;
const constexpr int HomeCheckTicks = 5;
// Hover box only searches for a new spot when its own is blocked, at most this often and this far out
const constexpr int HomeSearchTicks = 25;
const constexpr int HomeNudgeCells = 6;
// Game boards also try each side nudged out up to this far, and take the one with the most clear cells
const constexpr int BoardNudgeCells = 8;
// Room for every spot the board can be tried at, in cells and in the tiles under them
const constexpr int BoardRegionCells = 64;
const constexpr int BoardRegionTiles = BoardRegionCells * (int)PixelSize / 32 + 2;
// Never laid over the owner, who is about this wide
const constexpr float BoardOwnerMargin = 32.0f;

// Other pets further off than this are ignored
const constexpr float NearPetRange = 1000.0f;
// How much worse a cell of another pet is than a solid one when looking for room
const constexpr int TakenWeight = 8;
// Cells it looks out from its spot for a free one to appear on
const constexpr int AppearSearchCells = 12;
// Longest it takes to get to its board and wait for other pets to leave before giving up on the game
const constexpr float BoardEnterSeconds = 8.0f;
// Stuck behind other pets for this long, it walks through them for a moment
const constexpr float StuckSeconds = 0.75f;
const constexpr float PassSeconds = 0.5f;

// Roaming time before it picks an idle animation
const constexpr float AnimAfterMinSeconds = 5.0f;
const constexpr float AnimAfterMaxSeconds = 13.0f;

// Out of a game it wanders between these lengths
const constexpr int RoamMinLength = 4;
const constexpr float ResizeMinSeconds = 7.5f;
const constexpr float ResizeMaxSeconds = 20.0f;
// Owner may walk around freely while a game runs, only getting this far from it ends it
const constexpr float AnimLeashRadius = 325.0f;

// Cells the path search looks out from the head
const constexpr int SearchRadius = 16;

// Snake area in cells, its bottom row this far above the owner
const constexpr int SnakeWidth = 13;
const constexpr int SnakeHeight = 7;
const constexpr float AreaBottom = 60.0f;
// The head can sit at one edge with the apple at the other, the search has to see that far
static_assert(SnakeWidth <= SearchRadius + 1 && SnakeHeight <= SearchRadius + 1);
const constexpr int SnakeStartLength = 3;
// Intro steps between dropping a tail pixel, down to SnakeStartLength
const constexpr int ShrinkEverySteps = 2;
const constexpr int ApplesToWin = 10;
const constexpr int SnakeStepTicks = 7;
// Apple spot is the farthest from the head out of this many random picks
const constexpr int AppleCandidates = 3;
// Small loop it circles around the area center before the first apple, about a second per lap
const constexpr int RingWidth = 3;
const constexpr int RingHeight = 3;
const constexpr int RingLength = 2 * (RingWidth - 1) + 2 * (RingHeight - 1);
static_assert(RingWidth <= SnakeWidth && RingHeight <= SnakeHeight);
// Blinks before it gathers back into one spot
const constexpr int BlinkCount = 4;
const constexpr int BlinkTicks = 8;
// Ticks per cell for the pixels sliding back into a snake after pong or brick blaster
const constexpr int GatherStepTicks = 2;

// Pong area in cells, a paddle sits in each outer column
const constexpr int PongWidth = 13;
const constexpr int PongHeight = 7;
const constexpr int PaddleLength = 3;
// Ticks per cell for the pixels walking out to the paddles, and for a paddle moving
const constexpr int SetupStepTicks = 3;
const constexpr int PaddleStepTicks = 3;
const constexpr float BallRadius = 5.0f;
const constexpr float BallStartSpeed = 4.0f;
const constexpr float BallSpeedUp = 1.08f;
const constexpr float BallMaxSpeed = 7.0f;
// Angle off flat the ball always leaves at, hits further out on the paddle send it steeper.
// Max has to leave enough sideways speed for a paddle to cross the whole area in time
const constexpr float MinAngle = pi * 0.2f;
const constexpr float MaxAngle = pi / 3.0f;
// Ticks between a paddle picking a new row to fidget to
const constexpr int WanderMinTicks = 6;
const constexpr int WanderMaxTicks = 18;
// Neither side ever misses, the game ends after this many returns
const constexpr int RallyMin = 10;
const constexpr int RallyMax = 16;
const constexpr int ServeDelayTicks = 25;

// Brick blaster area in cells, the wall fills the top edge to edge, paddle in the bottom row
const constexpr int BlasterWidth = CPixelPet::BrickCols;
const constexpr int BlasterHeight = 9;
const constexpr int BrickTop = 0;
const constexpr int BrickLeft = 0;
static_assert(CPixelPet::BrickCount <= 32 && BrickTop + CPixelPet::BrickRows < BlasterHeight - 2);
// Ticks per brick the intro lays down, and per cell the paddle moves
const constexpr int BrickLayTicks = 2;
const constexpr int BlasterPaddleTicks = 2;
const constexpr float BlastStartSpeed = 4.0f;
const constexpr float BlastSpeedUp = 1.03f;
const constexpr float BlastMaxSpeed = 6.5f;
// Ball's collision radius against walls, bricks and paddle
const constexpr float BlastRadius = 2.0f;
// Angle off straight up the ball leaves the paddle at, hits further out send it wider
const constexpr float BlastMinAngle = pi * 0.1f;
const constexpr float BlastMaxAngle = pi * 0.3f;
const constexpr int LaunchDelayTicks = 25;
// Gives up on the last few bricks after this long
const constexpr float BlasterMaxSeconds = 45.0f;

// Game of life board in cells, wraps round at the edges so gliders keep flying
const constexpr int LifeWidth = 11;
const constexpr int LifeHeight = 9;
const constexpr int LifeGenTicks = 8;
const constexpr int LifeGenerations = 30;

// Small classic patterns it seeds with, all of them stay small on this board
struct CLifeSeed
{
	int m_Count;
	ivec2 m_aCells[12];
};
static const CLifeSeed s_aLifeSeeds[] = {
	// Glider
	{5, {{1, 0}, {2, 1}, {0, 2}, {1, 2}, {2, 2}}},
	// Two gliders flying side by side
	{10, {{1, 0}, {2, 1}, {0, 2}, {1, 2}, {2, 2}, {6, 0}, {7, 1}, {5, 2}, {6, 2}, {7, 2}}},
	// Lightweight spaceship
	{9, {{1, 0}, {4, 0}, {0, 1}, {0, 2}, {4, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}}},
	// Toad
	{6, {{1, 0}, {2, 0}, {3, 0}, {0, 1}, {1, 1}, {2, 1}}},
	// Beacon
	{6, {{0, 0}, {1, 0}, {0, 1}, {3, 2}, {2, 3}, {3, 3}}},
};

// Pixel text board in cells, how long a design stays up and how quickly its cells get laid down
const constexpr int TextWidth = 9;
const constexpr int TextHeight = 7;
const constexpr int TextHoldTicks = 100;
const constexpr int TextLayTicks = 2;

// Screensaver board in cells, rolled per run along with everything else about how it looks
const constexpr int StarWidthMin = 11;
const constexpr int StarWidthMax = 15;
const constexpr int StarHeightMin = 7;
const constexpr int StarHeightMax = 11;
// Pixels on the board, never fewer than the body draws
const constexpr int StarCountMin = 8;
// Rays and the pinwheel crawl out of the middle and keep picking up speed, with a little of their own on top
const constexpr float StarBaseSpeedMin = 0.3f;
const constexpr float StarBaseSpeedMax = 0.8f;
const constexpr float StarAccelMin = 0.035f;
const constexpr float StarAccelMax = 0.07f;
const constexpr float StarJitterMin = 0.85f;
const constexpr float StarJitterMax = 1.15f;
// Degrees a pinwheel arm curves per tick, either way round
const constexpr float StarSpinMin = 1.5f;
const constexpr float StarSpinMax = 4.0f;
// Bounce runs at one steady speed, on a heading kept off the axes so it never slides along an edge
const constexpr float StarBounceSpeedMin = 2.0f;
const constexpr float StarBounceSpeedMax = 3.5f;
const constexpr float StarBounceMinAngle = 0.35f;
// Rain drops fall at their own speeds, all slanted the same way
const constexpr float StarRainSpeedMin = 1.5f;
const constexpr float StarRainSpeedMax = 4.0f;
const constexpr float StarDriftMax = 0.3f;
// Ticks between pixels coming in at the start
const constexpr int StarLaunchTicksMin = 2;
const constexpr int StarLaunchTicksMax = 6;
const constexpr float StarPlaySecondsMin = 5.0f;
const constexpr float StarPlaySecondsMax = 9.0f;

// Tetris board in cells. The stack draws with wall ids, so it ends once another piece could run out of them
const constexpr int TetrisWidth = 6;
const constexpr int TetrisHeight = 11;
const constexpr int TetrisCells = 4;
const constexpr int TetrisMoveTicks = 3;
const constexpr int TetrisFallTicks = 10;
// Falls this fast once it's turned and over its column
const constexpr int TetrisDropTicks = 4;
const constexpr int TetrisFlashTicks = 5;
const constexpr int TetrisFlashes = 3;
const constexpr int TetrisLinesToWin = 25;
const constexpr float TetrisMaxSeconds = 120.0f;
// Random slack on every placement score, so it fumbles a piece now and then
const constexpr float TetrisSloppiness = 1.0f;

// I, O, T, S, Z, J, L
static const ivec2 s_aaTetrominoes[][TetrisCells] = {
	{{0, 0}, {1, 0}, {2, 0}, {3, 0}},
	{{0, 0}, {1, 0}, {0, 1}, {1, 1}},
	{{0, 0}, {1, 0}, {2, 0}, {1, 1}},
	{{1, 0}, {2, 0}, {0, 1}, {1, 1}},
	{{0, 0}, {1, 0}, {1, 1}, {2, 1}},
	{{0, 0}, {0, 1}, {1, 1}, {2, 1}},
	{{2, 0}, {0, 1}, {1, 1}, {2, 1}},
};

// Clock board in cells, showing the hours, sliding over to the minutes and back
const constexpr int ClockWidth = 9;
const constexpr int ClockHeight = 5;
// Hours, gap, colon, gap, minutes, the digits three wide with a gap between
const constexpr int ClockTextWidth = 17;
const constexpr int ClockColonX = 8;
const constexpr int ClockHoldTicks = 75;
const constexpr int ClockSlideTicks = 4;
const constexpr int ClockSlide = ClockTextWidth - ClockWidth;
// Ticks a cell for the clock being laid down once the body is in place
const constexpr int ClockLayTicks = 2;
const constexpr int ClockCycleTicks = 2 * (ClockHoldTicks + ClockSlide * ClockSlideTicks);
const constexpr int ClockCycles = 2;
static const int s_aClockDigitX[] = {0, 4, 10, 14};
static const char *const s_aaClockFont[10][ClockHeight] = {
	{"###", "#.#", "#.#", "#.#", "###"},
	{".#.", "##.", ".#.", ".#.", "###"},
	{"###", "..#", "###", "#..", "###"},
	{"###", "..#", "###", "..#", "###"},
	{"#.#", "#.#", "###", "..#", "..#"},
	{"###", "#..", "###", "..#", "###"},
	{"###", "#..", "###", "#.#", "###"},
	{"###", "..#", "..#", "..#", "..#"},
	{"###", "#.#", "###", "#.#", "###"},
	{"###", "#.#", "###", "..#", "###"},
};

// Swarm: players this close to the owner can get circled, the owner included
const constexpr float SwarmPickRadius = 320.0f;
// Chance it circles the owner even with someone else close by
const constexpr int SwarmOwnerPercent = 25;
const constexpr float SwarmRadius = 70.0f;
// Radians a tick around the circle, either way round
const constexpr float SwarmSpinMin = 0.15f;
const constexpr float SwarmSpinMax = 0.2f;
// Least speed on the way over, it goes faster the further off the circle it is
const constexpr float SwarmSpeed = 16.0f;
const constexpr float SwarmCatchUp = 0.25f;
// Only spins on once the head is this close to its spot on the circle
const constexpr float SwarmOnCircle = 28.0f;
// Turns almost every cell, a wide slack would square the circle off
const constexpr float SwarmTurnSlack = 6.0f;
const constexpr float SwarmMinSeconds = 4.0f;
const constexpr float SwarmMaxSeconds = 7.0f;

// Designs it spells, # is a pixel. Each has to fit the board and stay within the body plus brick ids
static const char *const s_aaTextDesigns[][6] = {
	{"#.#.###",
		"#.#..#.",
		"###..#.",
		"#.#..#.",
		"#.#.###"},
	{"###.###",
		"#...#..",
		"#.#.#.#",
		"#.#.#.#",
		"###.###"},
	{".##.##.",
		"#..#..#",
		"#.....#",
		".#...#.",
		"..#.#..",
		"...#..."},
	{".#...#.",
		".#...#.",
		".......",
		"#.....#",
		".#####."},
};

// Flat crawl out to NearRadius, then a ramp that keeps climbing the further behind it is
const constexpr float NearSpeed = 1.0f;
const constexpr float MaxSpeed = 14.0f;
const constexpr float SprintSpeed = 48.0f;
const constexpr float NearRadius = 110.0f;
const constexpr float FarRadius = 170.0f;

// Eases off this much per pixel left to the target, so it slows into the spot and stays there
const constexpr float ApproachSpeed = 0.25f;
// How quickly the speed may change
const constexpr float VelSmooth = 0.15f;
// Radians the heading may swing per tick. Must stay above ApproachSpeed * sqrt(2) or the turn
// radius ends up wider than the distance left and it circles the target instead of reaching it
const constexpr float MaxTurn = 0.6f;

// Further than this and it stops chasing, it blows apart and rebuilds next to the owner
const constexpr float MaxDistance = 1700.0f;

// Teleport: pixels scatter from where they were, then fly back together above the owner
const constexpr float ExplodeSeconds = 0.32f;
const constexpr float ExplodeSpeedMin = 8.0f;
const constexpr float ExplodeSpeedMax = 13.0f;
const constexpr float ExplodeDrag = 0.86f;
const constexpr float AppearSeconds = 0.45f;
// Ring they come in from
const constexpr float AppearRangeMin = 80.0f;
const constexpr float AppearRangeMax = 160.0f;
const constexpr float AppearPull = 0.3f;
// Each pixel is pulled in a little slower than the one before, so the body builds up behind the head
const constexpr float AppearStagger = 0.1f;

static vec2 SnapToGrid(const vec2 &Pos)
{
	return vec2(std::round(Pos.x / PixelSize) * PixelSize, std::round(Pos.y / PixelSize) * PixelSize);
}

static ivec2 CellOf(const vec2 &Pos)
{
	return ivec2((int)std::round(Pos.x / PixelSize), (int)std::round(Pos.y / PixelSize));
}

static bool SameCell(const vec2 &a, const vec2 &b)
{
	return distance_squared(a, b) < 1.0f;
}

// One cell toward the target, finishing one axis before starting the other so it slides in an L
// instead of stepping diagonally across the grid
static vec2 SlideStep(vec2 Pos, const vec2 &Target, bool XFirst)
{
	const bool NeedX = std::abs(Target.x - Pos.x) > 1.0f;
	const bool NeedY = std::abs(Target.y - Pos.y) > 1.0f;
	if(NeedX && (XFirst || !NeedY))
		Pos.x += Target.x > Pos.x ? PixelSize : -PixelSize;
	else if(NeedY)
		Pos.y += Target.y > Pos.y ? PixelSize : -PixelSize;
	return Pos;
}

// Further out on the paddle sends it off steeper, dead center picks a side at random
static float BounceAngle(float Offset, float Reach, float MinBounceAngle, float MaxBounceAngle)
{
	const float Out = std::clamp(Offset / Reach, -1.0f, 1.0f);
	const float Sign = std::abs(Offset) > 1.0f ? (Offset > 0.0f ? 1.0f : -1.0f) : (rand() % 2 ? 1.0f : -1.0f);
	return Sign * mix(MinBounceAngle, MaxBounceAngle, std::abs(Out));
}

static float HeadSpeed(float Dist)
{
	if(Dist <= NearRadius)
		return NearSpeed;
	if(Dist < FarRadius)
		return mix(NearSpeed, MaxSpeed, (Dist - NearRadius) / (FarRadius - NearRadius));
	return std::min(SprintSpeed, mix(MaxSpeed, SprintSpeed, (Dist - FarRadius) / FarRadius));
}

// Moves a box laid out above the owner to the given side of them
static vec2 SideShift(int Side, const vec2 &Min, const vec2 &Max)
{
	if(Side == SIDE_LEFT)
		return vec2(-AvoidRadius - Max.x, -(Min.y + Max.y) * 0.5f);
	if(Side == SIDE_RIGHT)
		return vec2(AvoidRadius - Min.x, -(Min.y + Max.y) * 0.5f);
	if(Side == SIDE_BELOW)
		return vec2(0.0f, -(Min.y + Max.y));
	return vec2(0.0f, 0.0f);
}

// Cells of a piece turned a quarter clockwise Rot times, pushed back against the top left
static void PieceCells(int Piece, int Rot, ivec2 (&aOut)[TetrisCells])
{
	ivec2 Min(TetrisCells, TetrisCells);
	for(int i = 0; i < TetrisCells; i++)
	{
		ivec2 Cell = s_aaTetrominoes[Piece][i];
		for(int r = 0; r < Rot; r++)
			Cell = ivec2(-Cell.y, Cell.x);
		aOut[i] = Cell;
		Min = ivec2(std::min(Min.x, Cell.x), std::min(Min.y, Cell.y));
	}
	for(ivec2 &Cell : aOut)
		Cell -= Min;
}

// Drops full rows and pulls the ones above down, returns how many went
static int ClearFullRows(bool *pBoard)
{
	int Cleared = 0;
	for(int y = TetrisHeight - 1; y >= 0; y--)
	{
		bool Full = true;
		for(int x = 0; x < TetrisWidth; x++)
			Full = Full && pBoard[y * TetrisWidth + x];
		if(Full)
		{
			Cleared++;
			continue;
		}
		if(Cleared)
			for(int x = 0; x < TetrisWidth; x++)
				pBoard[(y + Cleared) * TetrisWidth + x] = pBoard[y * TetrisWidth + x];
	}
	for(int i = 0; i < Cleared * TetrisWidth; i++)
		pBoard[i] = false;
	return Cleared;
}

// Usual placement heuristic: low, flat and without holes is good
static float ScoreBoard(const bool *pBoard, int Lines)
{
	int Height = 0, Holes = 0, Bumps = 0, Last = -1;
	for(int x = 0; x < TetrisWidth; x++)
	{
		int Top = TetrisHeight;
		for(int y = 0; y < TetrisHeight; y++)
		{
			if(pBoard[y * TetrisWidth + x])
				Top = std::min(Top, y);
			else if(Top < y)
				Holes++;
		}
		const int Col = TetrisHeight - Top;
		Height += Col;
		if(Last >= 0)
			Bumps += std::abs(Col - Last);
		Last = Col;
	}
	return Lines * 7.6f - Height * 5.1f - Holes * 3.6f - Bumps * 1.8f;
}

// How far it lags behind, counting the idle box as close so it never sprints out of a roam
static float Lag(const vec2 &Rel)
{
	const float Up = -Rel.y;
	const float Dx = std::max(std::abs(Rel.x) - IdleBoxHalfWidth, 0.0f);
	const float Dy = std::max(std::max(IdleBoxBottom - Up, Up - IdleBoxTop), 0.0f);
	return std::min(length(Rel), NearRadius + length(vec2(Dx, Dy)));
}

// Full rows, the last one only every other column
static constexpr unsigned FullWall()
{
	unsigned Wall = 0;
	for(int i = 0; i < CPixelPet::BrickCount; i++)
		if(i / CPixelPet::BrickCols < CPixelPet::BrickRows - 1 || (i % CPixelPet::BrickCols) % 2 == 0)
			Wall |= 1u << i;
	return Wall;
}

CPixelPet::CPixelPet(CGameWorld *pGameWorld, int Owner, vec2 Pos) :
	CEntityOwned(pGameWorld, Owner, CGameWorld::ENTTYPE_PIXEL_PET, Pos)
{
	static_assert(NormalLength + std::popcount(FullWall()) <= MaxSnapIds);
	static_assert(PaddleLength + 1 + std::popcount(FullWall()) <= MaxSnapIds);
	static_assert(SnakeStartLength + ApplesToWin + 1 <= MaxSnapIds);
	static_assert(PaddleLength <= RoamMinLength && RoamMinLength <= NormalLength);
	static_assert(SnakeStartLength + ApplesToWin <= MaxLength && NormalLength <= MaxLength);

	for(auto &Id : m_aSnapIds)
		Id = Server()->SnapNewId();
	std::sort(std::begin(m_aSnapIds), std::end(m_aSnapIds));

	// Hidden until the owner has a character, then it flies in like after any respawn
	Teleport(Pos, Pos);
	m_Warp = EWarp::Gone;
	RollAnimTimer();

	GameWorld()->InsertEntity(this);
}

CPixelPet::~CPixelPet()
{
	for(const auto &Id : m_aSnapIds)
		if(Id.has_value())
			Server()->SnapFreeId(Id.value());
}

void CPixelPet::Reset()
{
	if(m_MarkedForDestroy)
		return;

	if(g_Config.m_SvLogExtra >= 2)
		log_info("pixelpet", "Reset");
	m_MarkedForDestroy = true;
}

void CPixelPet::Tick()
{
	if(m_MarkedForDestroy)
		return;

	if(!GetPlayer() || GetPlayer()->Cosmetics()->m_PetType != EPetType::Pixel)
	{
		Reset();
		return;
	}

	// Bursts where it was the moment the owner dies, and stays gone until they're back
	if(!GetCharacter())
	{
		if(m_HasCharacter)
		{
			m_HasCharacter = false;
			StartWarp();
		}
		if(m_Warp == EWarp::Explode)
			TickExplode();
		return;
	}

	const vec2 OwnerPos = GetCharacter()->GetPos();

	// A fresh character is somewhere else entirely, there is nothing to walk back from
	if(!m_HasCharacter)
	{
		m_HasCharacter = true;
		if(m_Warp == EWarp::None)
			m_Warp = EWarp::Gone;
	}

	CollectNearPets(OwnerPos);

	// Teleporting plays out over a few ticks, nothing else runs while it does
	if(m_Warp != EWarp::None)
	{
		TickWarp(OwnerPos);
		return;
	}

	// Too far to run back, so it doesn't trail halfway across the map
	const float OwnerDistance = distance(m_HeadPos, OwnerPos);
	if(m_SpawnCatchup && OwnerDistance <= NearRadius)
		m_SpawnCatchup = false;
	if(OwnerDistance > MaxDistance && !m_SpawnCatchup && m_Anim != EIdleAnim::Swarm)
	{
		StartWarp();
		return;
	}

	if((Server()->Tick() + m_Owner) % HomeCheckTicks == 0)
		UpdateHome(OwnerPos);
	UpdateIdle(OwnerPos);
	if(m_Anim == EIdleAnim::None && --m_ResizeTicks <= 0)
	{
		m_GrowTo = RoamMinLength + rand() % (NormalLength - RoamMinLength + 1);
		m_ResizeTicks = random_float(ResizeMinSeconds, ResizeMaxSeconds) * Server()->TickSpeed();
	}
	if(m_Anim != EIdleAnim::None && m_Phase == EAnimPhase::Enter)
	{
		if(distance(m_aSnap[0].m_GridPos, AreaCenter()) < PixelSize * 1.5f && AreaClear())
			BeginAnim();
		else if(++m_AnimTicks > BoardEnterSeconds * Server()->TickSpeed())
			StopAnim();
	}

	if(m_Anim != EIdleAnim::None && m_Phase != EAnimPhase::Enter)
	{
		TickAnim(OwnerPos);
	}
	else
	{
		MoveHead(OwnerPos);
		StepHead(TurnSlack);
	}

	m_Pos = m_HeadPos;
}

// Only pets the owner shares a team with, others may not even be visible
void CPixelPet::CollectNearPets(const vec2 &OwnerPos)
{
	m_vNearCells.clear();
	m_vNearAreas.clear();

	const ivec2 Head = CellOf(m_aSnap[0].m_GridPos);
	const int Team = GameServer()->GetDDRaceTeam(m_Owner);
	for(CEntity *pEnt : GameWorld()->EntitiesOfType(CGameWorld::ENTTYPE_PIXEL_PET))
	{
		CPixelPet *pPet = static_cast<CPixelPet *>(pEnt);
		if(pPet == this || pPet->m_MarkedForDestroy || pPet->m_Warp == EWarp::Explode || pPet->m_Warp == EWarp::Gone)
			continue;
		if(distance(pPet->m_Pos, m_HeadPos) > NearPetRange && distance(pPet->m_Pos, OwnerPos) > NearPetRange)
			continue;
		if(!pPet->GetCharacter() || pPet->GetPlayer()->m_Vanish || pPet->MultiMapIdx() != MultiMapIdx() || GameServer()->GetDDRaceTeam(pPet->m_Owner) != Team)
			continue;

		// Still flying in, keeps the cells it lands on free
		if(pPet->m_Warp == EWarp::Appear)
		{
			for(int i = 0; i < NormalLength; i++)
				m_vNearCells.push_back(CellOf(pPet->m_AppearSpot + pPet->m_AppearTail * (float)i));
			continue;
		}

		for(int i = 0; i < pPet->m_Length; i++)
			m_vNearCells.push_back(CellOf(pPet->m_aSnap[i].m_GridPos));

		if(pPet->m_Anim != EIdleAnim::None && pPet->m_Anim != EIdleAnim::Swarm)
		{
			const ivec2 Local = Head - pPet->m_AreaMin;
			const bool Inside = Local.x >= 0 && Local.x < pPet->m_AreaSize.x && Local.y >= 0 && Local.y < pPet->m_AreaSize.y;
			m_vNearAreas.push_back({pPet->m_AreaMin, pPet->m_AreaSize, Inside});
		}
	}
}

// Whether another pet is in the way there
bool CPixelPet::Taken(const vec2 &Pos)
{
	if(Server()->Tick() < m_PassUntil)
		return false;

	const ivec2 Cell = CellOf(Pos);
	for(const CNearArea &Area : m_vNearAreas)
	{
		const ivec2 Local = Cell - Area.m_Min;
		if(!Area.m_Inside && Local.x >= 0 && Local.x < Area.m_Size.x && Local.y >= 0 && Local.y < Area.m_Size.y)
			return true;
	}
	return std::find(m_vNearCells.begin(), m_vNearCells.end(), Cell) != m_vNearCells.end();
}

bool CPixelPet::InNearArea(const vec2 &Pos) const
{
	const ivec2 Cell = CellOf(Pos);
	return std::any_of(m_vNearAreas.begin(), m_vNearAreas.end(), [&](const CNearArea &Area) {
		const ivec2 Local = Cell - Area.m_Min;
		return Local.x >= 0 && Local.x < Area.m_Size.x && Local.y >= 0 && Local.y < Area.m_Size.y;
	});
}

bool CPixelPet::AreaOverlaps() const
{
	return std::any_of(m_vNearAreas.begin(), m_vNearAreas.end(), [&](const CNearArea &Area) {
		return m_AreaMin.x < Area.m_Min.x + Area.m_Size.x && Area.m_Min.x < m_AreaMin.x + m_AreaSize.x &&
		       m_AreaMin.y < Area.m_Min.y + Area.m_Size.y && Area.m_Min.y < m_AreaMin.y + m_AreaSize.y;
	});
}

bool CPixelPet::AreaClear() const
{
	return std::none_of(m_vNearCells.begin(), m_vNearCells.end(), [&](const ivec2 &Cell) { return InArea(vec2(Cell.x, Cell.y) * PixelSize); });
}

// Points of an even grid over the box that aren't in a solid or another pet's board
int CPixelPet::FreePoints(const vec2 &From, const vec2 &Size, int Cols, int Rows)
{
	int Free = 0;
	for(int y = 0; y < Rows; y++)
		for(int x = 0; x < Cols; x++)
		{
			const vec2 Point = From + vec2(Size.x * x / (Cols - 1), Size.y * y / (Rows - 1));
			if(!Collision()->CheckPoint(Point) && !InNearArea(Point))
				Free++;
		}
	return Free;
}

// Shift for a box laid out above the owner, to any side and nudged up to Nudge cells. Every tile around is read
// once, a running sum over the cells then counts the solid ones under any spot in four reads. The clearest spot
// wins, the nearest on a tie, and a fully clear one ends the search
vec2 CPixelPet::ClearShift(const vec2 &OwnerPos, const vec2 &Min, const vec2 &Max, int Nudge)
{
	const ivec2 Size = ivec2((int)std::round((Max.x - Min.x) / PixelSize), (int)std::round((Max.y - Min.y) / PixelSize));
	ivec2 aBase[NUM_SIDES];
	ivec2 Lo = CellOf(OwnerPos + Min);
	ivec2 Hi = Lo;
	for(int Side = 0; Side < NUM_SIDES; Side++)
	{
		aBase[Side] = CellOf(OwnerPos + Min + SideShift(Side, Min, Max));
		Lo = ivec2(std::min(Lo.x, aBase[Side].x - Nudge), std::min(Lo.y, aBase[Side].y - Nudge));
		Hi = ivec2(std::max(Hi.x, aBase[Side].x + Size.x + Nudge), std::max(Hi.y, aBase[Side].y + Size.y + Nudge));
	}
	const ivec2 Region = Hi - Lo;
	if(Region.x > BoardRegionCells || Region.y > BoardRegionCells)
		return vec2(0.0f, 0.0f);

	// One check per tile, at its center
	auto TileOf = [](int Cell) { return (int)std::floor(Cell * PixelSize / 32.0f); };
	const ivec2 TileLo = ivec2(TileOf(Lo.x), TileOf(Lo.y));
	const ivec2 Tiles = ivec2(TileOf(Hi.x - 1), TileOf(Hi.y - 1)) - TileLo + ivec2(1, 1);
	bool aSolid[BoardRegionTiles * BoardRegionTiles];
	for(int y = 0; y < Tiles.y; y++)
		for(int x = 0; x < Tiles.x; x++)
			aSolid[y * Tiles.x + x] = Collision()->CheckPoint(vec2(TileLo.x + x, TileLo.y + y) * 32.0f + vec2(16.0f, 16.0f));

	bool aTaken[BoardRegionCells * BoardRegionCells] = {};
	auto Take = [&](const ivec2 &From, const ivec2 &To) {
		for(int y = std::max(From.y, Lo.y); y < std::min(To.y, Hi.y); y++)
			for(int x = std::max(From.x, Lo.x); x < std::min(To.x, Hi.x); x++)
				aTaken[(y - Lo.y) * Region.x + x - Lo.x] = true;
	};
	for(const CNearArea &Area : m_vNearAreas)
		Take(Area.m_Min, Area.m_Min + Area.m_Size);
	for(const ivec2 &Cell : m_vNearCells)
		Take(Cell, Cell + ivec2(1, 1));

	// Solid cells above and left of each corner
	const int Stride = Region.x + 1;
	int aSum[(BoardRegionCells + 1) * (BoardRegionCells + 1)];
	for(int x = 0; x <= Region.x; x++)
		aSum[x] = 0;
	for(int y = 0; y < Region.y; y++)
	{
		aSum[(y + 1) * Stride] = 0;
		const int Ty = TileOf(Lo.y + y) - TileLo.y;
		for(int x = 0; x < Region.x; x++)
		{
			const int Solid = aTaken[y * Region.x + x] ? TakenWeight : (int)aSolid[Ty * Tiles.x + TileOf(Lo.x + x) - TileLo.x];
			aSum[(y + 1) * Stride + x + 1] = Solid + aSum[y * Stride + x + 1] + aSum[(y + 1) * Stride + x] - aSum[y * Stride + x];
		}
	}

	const int Cells = Size.x * Size.y;
	vec2 Best = vec2(0.0f, 0.0f);
	int BestFree = std::numeric_limits<int>::min();
	for(int Ring = 0; Ring <= Nudge; Ring++)
	{
		for(int Side = 0; Side < NUM_SIDES; Side++)
		{
			for(int dy = -Ring; dy <= Ring; dy++)
			{
				for(int dx = -Ring; dx <= Ring; dx++)
				{
					if(std::max(std::abs(dx), std::abs(dy)) != Ring)
						continue;

					// Never over the owner
					const ivec2 Corner = aBase[Side] + ivec2(dx, dy);
					const vec2 From = vec2(Corner.x - 0.5f, Corner.y - 0.5f) * PixelSize - OwnerPos;
					const vec2 To = From + vec2(Size.x, Size.y) * PixelSize;
					if(From.x < BoardOwnerMargin && To.x > -BoardOwnerMargin && From.y < BoardOwnerMargin && To.y > -BoardOwnerMargin)
						continue;

					const ivec2 A = Corner - Lo;
					const ivec2 B = A + Size;
					const int Solid = aSum[B.y * Stride + B.x] - aSum[A.y * Stride + B.x] - aSum[B.y * Stride + A.x] + aSum[A.y * Stride + A.x];
					const int Free = Cells - Solid;
					if(Free > BestFree)
					{
						BestFree = Free;
						Best = SideShift(Side, Min, Max) + vec2(dx, dy) * PixelSize;
					}
					if(Free == Cells)
						return Best;
				}
			}
		}
	}
	return Best;
}

// Back above as soon as that's clear, holds a shifted spot while it stays clear, and only searches now and then
void CPixelPet::UpdateHome(const vec2 &OwnerPos, bool Now)
{
	const vec2 Min = vec2(-IdleBoxHalfWidth, -IdleBoxTop);
	const vec2 Max = vec2(IdleBoxHalfWidth, -std::min(HoverHeight, IdleBoxBottom));
	const int Points = FreeCols * FreeRows;
	if(FreePoints(OwnerPos + Min, Max - Min, FreeCols, FreeRows) == Points)
	{
		m_HomeShift = vec2(0.0f, 0.0f);
		return;
	}
	if(m_HomeShift != vec2(0.0f, 0.0f) && FreePoints(OwnerPos + Min + m_HomeShift, Max - Min, FreeCols, FreeRows) == Points)
		return;
	if(!Now && (Server()->Tick() + m_Owner) % HomeSearchTicks)
		return;
	m_HomeShift = ClearShift(OwnerPos, Min, Max, HomeNudgeCells);
}

// Where it wants to sit. Idle forms take this over later, so keep it the single place that decides
vec2 CPixelPet::HoverTarget(const vec2 &OwnerPos)
{
	return OwnerPos - vec2(0.0f, HoverHeight) + m_HomeShift;
}

// Random spot in the box, relative to the owner. Prefers ones it can reach without a sharp turn
vec2 CPixelPet::PickWaypoint(const vec2 &OwnerPos)
{
	const vec2 Rel = m_HeadPos - OwnerPos - m_HomeShift;
	const bool Moving = length(m_Vel) > 0.01f;

	vec2 Best = vec2(0.0f, -(IdleBoxTop + IdleBoxBottom) * 0.5f);
	float BestScore = -1e9f;
	for(int i = 0; i < WaypointTries; i++)
	{
		const vec2 Offset = vec2(random_float(-IdleBoxHalfWidth, IdleBoxHalfWidth), -random_float(IdleBoxBottom, IdleBoxTop));
		const bool OnBoard = InNearArea(OwnerPos + m_HomeShift + Offset);
		const vec2 To = Offset - Rel;
		const float Dist = length(To);

		float Turn = 0.0f;
		if(Moving && Dist > 0.01f)
			Turn = std::acos(std::clamp(dot(To / Dist, normalize(m_Vel)), -1.0f, 1.0f));

		if(!OnBoard && Dist >= WaypointMinDist && Turn <= WaypointMaxTurn)
			return Offset;

		const float Score = std::min(Dist, WaypointMinDist) - Turn * 30.0f - (OnBoard ? 1000.0f : 0.0f);
		if(Score > BestScore)
		{
			BestScore = Score;
			Best = Offset;
		}
	}
	return Best;
}

void CPixelPet::UpdateIdle(const vec2 &OwnerPos)
{
	if(distance(OwnerPos, m_StillAnchor) <= StillRadius)
	{
		m_StillTicks++;
		m_MoveTicks = 0;
	}
	else if(++m_MoveTicks >= MoveTicksToWake)
	{
		m_StillTicks = 0;
		m_MoveTicks = 0;
		m_StillAnchor = OwnerPos;
	}

	if(m_Anim != EIdleAnim::None)
	{
		if(m_Phase == EAnimPhase::Gather)
		{
			m_Idle = false;
			return;
		}

		if(m_Anim == EIdleAnim::Swarm || distance(OwnerPos, AreaCenter()) <= AnimLeashRadius)
		{
			m_Idle = true;
			return;
		}

		StopAnim();
		m_StillTicks = 0;
		m_Idle = false;
		return;
	}

	if(m_StillTicks < IdleAfterSeconds * Server()->TickSpeed())
	{
		m_Idle = false;
		return;
	}

	// Only counts down while idle, moving pauses it instead of starting over
	if(m_Idle && ++m_RoamTicks >= m_AnimAfterTicks)
	{
		StartAnim(OwnerPos);
		return;
	}

	const bool Arrived = distance(m_HeadPos, OwnerPos + m_HomeShift + m_Waypoint) < WaypointReached;
	const bool Overdue = Server()->Tick() - m_WaypointTick > WaypointSeconds * Server()->TickSpeed();

	if(!m_Idle || Arrived || Overdue)
	{
		m_Waypoint = PickWaypoint(OwnerPos);
		m_WaypointTick = Server()->Tick();
	}

	m_Idle = true;
}

void CPixelPet::StartAnim(const vec2 &OwnerPos)
{
	const int Games = (int)EIdleAnim::NUM - 1;
	if(m_LastAnim == EIdleAnim::None || Games < 2)
	{
		m_Anim = (EIdleAnim)(1 + rand() % Games);
	}
	else
	{
		// Picks among the others, skipping over the last one
		int Pick = 1 + rand() % (Games - 1);
		if(Pick >= (int)m_LastAnim)
			Pick++;
		m_Anim = (EIdleAnim)Pick;
	}
	m_LastAnim = m_Anim;
	RollAnimTimer();
	// Games are laid out for the full body, it grows back on the way there
	m_GrowTo = NormalLength;
	m_Phase = EAnimPhase::Enter;
	m_AnimTicks = 0;
	m_ApplesEaten = 0;
	m_HasApple = false;
	m_BallLive = false;
	m_Bricks = 0;
	m_BricksShown = 0;
	if(m_Anim == EIdleAnim::Swarm)
	{
		m_SwarmTarget = PickSwarmTarget();
		const vec2 Target = GameServer()->GetPlayerChar(m_SwarmTarget)->GetPos();
		m_SwarmAngle = angle(m_HeadPos - Target);
		m_SwarmSpin = random_float(SwarmSpinMin, SwarmSpinMax) * (rand() % 2 ? 1.0f : -1.0f);
		m_SwarmTicks = random_float(SwarmMinSeconds, SwarmMaxSeconds) * Server()->TickSpeed();
		m_AreaSize = ivec2(1, 1);
		m_AreaMin = CellOf(Target);
		m_Phase = EAnimPhase::Play;
		return;
	}
	if(m_Anim == EIdleAnim::Pong)
		m_AreaSize = ivec2(PongWidth, PongHeight);
	else if(m_Anim == EIdleAnim::Blaster)
		m_AreaSize = ivec2(BlasterWidth, BlasterHeight);
	else if(m_Anim == EIdleAnim::Life)
		m_AreaSize = ivec2(LifeWidth, LifeHeight);
	else if(m_Anim == EIdleAnim::Text)
		m_AreaSize = ivec2(TextWidth, TextHeight);
	else if(m_Anim == EIdleAnim::Stars)
		RollStars();
	else if(m_Anim == EIdleAnim::Tetris)
		m_AreaSize = ivec2(TetrisWidth, TetrisHeight);
	else if(m_Anim == EIdleAnim::Clock)
		m_AreaSize = ivec2(ClockWidth, ClockHeight);
	else
		m_AreaSize = ivec2(SnakeWidth, SnakeHeight);

	const vec2 Min = vec2(-m_AreaSize.x * PixelSize * 0.5f, -(AreaBottom + m_AreaSize.y * PixelSize));
	const vec2 Max = vec2(-Min.x, -AreaBottom);
	m_AreaMin = CellOf(OwnerPos + Min + ClearShift(OwnerPos, Min, Max, BoardNudgeCells));

	// No room next to the other boards, tries again later
	if(AreaOverlaps())
		m_Anim = EIdleAnim::None;
}

// Arrived in the area, sets up the game
void CPixelPet::BeginAnim()
{
	m_Phase = EAnimPhase::Intro;
	m_AnimTicks = 0;

	if(m_Anim == EIdleAnim::Snake)
	{
		m_RingIndex = -1;
		m_RingSteps = 0;
		m_IntroSteps = 0;
	}
	else if(m_Anim == EIdleAnim::Blaster)
	{
		m_aPaddleRow[0] = m_aPaddleWant[0] = m_AreaSize.x / 2;
		m_aWanderTick[0] = 0;
		m_Bricks = 0;
		for(int i = 0; i < BrickCount; i++)
			m_aBrickPos[i] = BrickCell(i);
		m_BlasterIncoming = false;
		m_BallLive = false;
		m_ServeTick = -1;
	}
	else if(m_Anim == EIdleAnim::Life)
	{
		SeedLife();
		m_Bricks = 0;
	}
	else if(m_Anim == EIdleAnim::Text)
	{
		SeedText();
	}
	else if(m_Anim == EIdleAnim::Stars)
	{
		static_assert(NormalLength <= StarCountMin && StarCount - NormalLength <= MaxExtras);
		m_StarsLaunched = 0;
		m_Bricks = 0;
	}
	else if(m_Anim == EIdleAnim::Tetris)
	{
		static_assert(TetrisWidth * TetrisHeight <= BoardMaxCells && TetrisHeight <= 32);
		static_assert(TetrisCells <= NormalLength && TetrisCells * 2 <= MaxExtras);
		std::fill(std::begin(m_aBoard), std::end(m_aBoard), false);
		m_Bricks = 0;
		m_ClearRows = 0;
		m_LinesCleared = 0;
		RollPiece();
	}
	else if(m_Anim == EIdleAnim::Clock)
	{
		str_timestamp_format(m_aClockDigits, sizeof(m_aClockDigits), "%H%M");
		m_Bricks = 0;
	}
	else
	{
		static_assert(PaddleLength * 2 <= NormalLength);
		m_Length = PaddleLength * 2;
		m_aPaddleRow[0] = m_aPaddleRow[1] = m_AreaSize.y / 2;
		m_aPaddleWant[0] = m_aPaddleWant[1] = m_AreaSize.y / 2;
		m_aWanderTick[0] = m_aWanderTick[1] = 0;
		m_Hits = 0;
		m_HitsToEnd = RallyMin + rand() % (RallyMax - RallyMin + 1);
		m_BallLive = false;
		m_ServeSide = rand() % 2;
	}
}

void CPixelPet::TickAnim(const vec2 &OwnerPos)
{
	m_AnimTicks++;
	m_Vel = vec2(0.0f, 0.0f);

	if(m_Phase == EAnimPhase::Gather)
	{
		const vec2 Center = AreaCenter();
		bool Done = true;

		// Leftover bricks fly into the middle and are gone once they get there
		for(unsigned Left = m_Bricks; Left; Left &= Left - 1)
		{
			const int i = std::countr_zero(Left);
			Done = false;
			vec2 &Pos = m_aBrickPos[i];
			Pos = SlideStep(Pos, Center, false);
			if(SameCell(Pos, Center))
				m_Bricks &= ~(1u << i);
		}

		if(m_GatherCrawl)
		{
			// Head crawls up first, then across to the middle, the body follows its path
			const vec2 Cell = m_aSnap[0].m_GridPos;
			m_HeadPos = Cell;
			if(!SameCell(Cell, Center))
			{
				Done = false;
				if(m_AnimTicks % GatherStepTicks == 0)
				{
					const vec2 Delta = Center - Cell;
					const vec2 StepX = vec2(Delta.x > 0.0f ? PixelSize : -PixelSize, 0.0f);
					const vec2 StepY = vec2(0.0f, Delta.y > 0.0f ? PixelSize : -PixelSize);
					const vec2 aTry[2] = {StepY, StepX};
					for(const vec2 &Dir : aTry)
					{
						if(std::abs(dot(Delta, Dir)) < 1.0f || Occupied(Cell + Dir))
							continue;
						Advance(Cell + Dir);
						m_StepDir = Dir;
						break;
					}
				}
			}
		}
		else
		{
			// The pixels it still has line up into a short snake through the middle, head on the left so
			// the left paddle takes the left end and nothing crosses. Sideways first, so a paddle's pixels
			// spread over different columns before they drop into the row and never pile up
			auto Slot = [&](int Index) { return Center + vec2(Index - (m_Length - 1) / 2, 0) * PixelSize; };
			m_HeadPos = Slot(0);
			Done = SlideBody(m_Length, Slot, true, GatherStepTicks) && Done;
			if(Done)
				m_StepDir = vec2(-PixelSize, 0.0f);
		}

		// The missing pixels grow back as it moves off
		if(Done)
		{
			m_Anim = EIdleAnim::None;
			m_GrowTo = NormalLength;
			m_StepBudget = 0.0f;
		}
		return;
	}

	if(m_Phase == EAnimPhase::Blink)
	{
		m_HeadPos = m_Anim != EIdleAnim::Snake ? AreaCenter() : m_aSnap[0].m_GridPos;
		if(m_AnimTicks < BlinkCount * BlinkTicks * 2)
			return;

		// Paddles slide together like on a cancel, roaming picks up from there
		if(m_Anim != EIdleAnim::Snake)
		{
			BeginGather();
			return;
		}

		ResumeRoam(OwnerPos);
		return;
	}

	if(m_Anim == EIdleAnim::Snake)
		TickSnake();
	else if(m_Anim == EIdleAnim::Pong)
		TickPong();
	else if(m_Anim == EIdleAnim::Blaster)
		TickBlaster();
	else if(m_Anim == EIdleAnim::Life)
		TickLife();
	else if(m_Anim == EIdleAnim::Text)
		TickText();
	else if(m_Anim == EIdleAnim::Tetris)
		TickTetris();
	else if(m_Anim == EIdleAnim::Clock)
		TickClock();
	else if(m_Anim == EIdleAnim::Swarm)
		TickSwarm(OwnerPos);
	else
		TickStars();
}

// Ends pong or brick blaster, everything heads for the middle and turns back into a snake
void CPixelPet::BeginGather()
{
	if(m_Phase == EAnimPhase::Gather)
		return;

	m_Phase = EAnimPhase::Gather;
	m_AnimTicks = 0;
	m_BallLive = false;

	// Whatever wall pixels are up fly in from where they are drawn

	// A finished paddle is already a line of pixels, so it can crawl off as one. The end nearer the middle leads
	m_GatherCrawl = m_Anim == EIdleAnim::Blaster && m_Length == PaddleLength;
	if(m_GatherCrawl && m_aPaddleRow[0] < m_AreaSize.x / 2)
		std::swap(m_aSnap[0].m_GridPos, m_aSnap[PaddleLength - 1].m_GridPos);
}

// Cancels the game, snake keeps its body and resizes on the move, the others gather into one
void CPixelPet::StopAnim()
{
	if(m_Anim == EIdleAnim::None)
		return;

	// Paddles are no chain, the body would jump across the gap between them. They slide together first
	if(m_Anim != EIdleAnim::Snake && m_Anim != EIdleAnim::Swarm && m_Phase != EAnimPhase::Enter)
	{
		BeginGather();
		return;
	}

	// The hidden pixels kept trailing its path, so it grows or shrinks back to size as it moves
	m_Anim = EIdleAnim::None;
	m_HasApple = false;
	m_GrowTo = NormalLength;
}

bool CPixelPet::InArea(const vec2 &Cell) const
{
	const ivec2 Local = CellOf(Cell) - m_AreaMin;
	return Local.x >= 0 && Local.x < m_AreaSize.x && Local.y >= 0 && Local.y < m_AreaSize.y;
}

vec2 CPixelPet::AreaCenter() const
{
	return vec2(m_AreaMin.x + m_AreaSize.x / 2, m_AreaMin.y + m_AreaSize.y / 2) * PixelSize;
}

void CPixelPet::SpawnApple()
{
	float BestDist = -1.0f;
	int Found = 0;
	for(int Try = 0; Try < 32 && Found < AppleCandidates; Try++)
	{
		const vec2 Cell = vec2(m_AreaMin.x + rand() % m_AreaSize.x, m_AreaMin.y + rand() % m_AreaSize.y) * PixelSize;

		bool OnBody = false;
		for(int i = 0; i < m_Length && !OnBody; i++)
			OnBody = SameCell(m_aSnap[i].m_GridPos, Cell);
		if(OnBody)
			continue;

		Found++;
		const float Dist = distance(Cell, m_aSnap[0].m_GridPos);
		if(Dist > BestDist)
		{
			BestDist = Dist;
			m_ApplePos = Cell;
			m_HasApple = true;
		}
	}
}

void CPixelPet::TickSnake()
{
	const vec2 Cell = m_aSnap[0].m_GridPos;
	m_HeadPos = Cell;

	if(m_AnimTicks % SnakeStepTicks)
		return;

	if(m_Phase == EAnimPhase::Intro)
	{
		// The rest of the body drops off the tail one pixel at a time while it circles
		if(++m_IntroSteps % ShrinkEverySteps == 0 && m_Length > SnakeStartLength)
			m_Length--;

		// Heads for the closest ring cell first, then follows the ring round
		if(m_RingIndex < 0)
		{
			int Nearest = 0;
			for(int i = 1; i < RingLength; i++)
				if(distance(RingCell(i), Cell) < distance(RingCell(Nearest), Cell))
					Nearest = i;

			if(!SameCell(RingCell(Nearest), Cell))
			{
				m_Goal = RingCell(Nearest);
				if(!SnakeStep(Cell))
					EndAnim();
				return;
			}
			m_RingIndex = Nearest;
		}

		// Its own body is on the ring, step around it rather than wait, the body only moves with the head
		const vec2 Next = RingCell((m_RingIndex + 1) % RingLength);
		if(Occupied(Next))
		{
			m_RingIndex = -1;
			m_Goal = Next;
			if(!SnakeStep(Cell))
				EndAnim();
			return;
		}

		Advance(Next);
		m_HeadPos = Next;
		m_RingIndex = (m_RingIndex + 1) % RingLength;
		if(++m_RingSteps >= RingLength && m_Length <= SnakeStartLength)
		{
			m_Phase = EAnimPhase::Play;
			SpawnApple();
		}
		return;
	}

	if(!m_HasApple)
		SpawnApple();

	m_Goal = m_HasApple ? m_ApplePos : AreaCenter();
	if(!SnakeStep(Cell))
	{
		EndAnim();
		return;
	}

	if(m_HasApple && SameCell(m_aSnap[0].m_GridPos, m_ApplePos))
	{
		m_HasApple = false;
		m_Length = std::min(m_Length + 1, (int)std::size(m_aSnap));

		if(++m_ApplesEaten >= ApplesToWin)
			EndAnim();
		else
			SpawnApple();
	}
}

// One step toward m_Goal inside the area, false if it has cornered itself
bool CPixelPet::SnakeStep(const vec2 &Cell)
{
	const vec2 Delta = m_Goal - Cell;
	const vec2 AlongX = vec2(Delta.x >= 0.0f ? PixelSize : -PixelSize, 0.0f);
	const vec2 AlongY = vec2(0.0f, Delta.y >= 0.0f ? PixelSize : -PixelSize);
	// Holds its line as long as that's on the way, so it turns once instead of running a staircase
	const vec2 Heading = Cell - m_aSnap[1].m_GridPos;
	const bool Straight = dot(Delta, Heading) > 1.0f;
	const bool PreferX = Straight ? Heading.x != 0.0f : std::abs(Delta.x) >= std::abs(Delta.y);
	const vec2 aTry[4] = {
		PreferX ? AlongX : AlongY,
		PreferX ? AlongY : AlongX,
		PreferX ? -AlongY : -AlongX,
		PreferX ? -AlongX : -AlongY,
	};

	int Pick = PathStep(Cell, aTry, true);

	// No way to the goal, at least go where there's the most room
	if(Pick < 0)
	{
		int BestRoom = -1;
		for(int i = 0; i < 4; i++)
		{
			const vec2 Next = Cell + aTry[i];
			if(!InArea(Next) || Occupied(Next))
				continue;

			int Room = 0;
			for(const vec2 &Dir : aTry)
				Room += InArea(Next + Dir) && !Occupied(Next + Dir) ? 1 : 0;
			if(Room > BestRoom)
			{
				BestRoom = Room;
				Pick = i;
			}
		}
	}

	if(Pick < 0)
		return false;

	Advance(Cell + aTry[Pick]);
	m_HeadPos = m_aSnap[0].m_GridPos;
	return true;
}

void CPixelPet::EndAnim()
{
	m_Phase = EAnimPhase::Blink;
	m_AnimTicks = 0;
	m_HasApple = false;
	m_BallLive = false;
}

// Clockwise from the top left corner
vec2 CPixelPet::RingCell(int Index) const
{
	const vec2 TopLeft = AreaCenter() - vec2(RingWidth / 2, RingHeight / 2) * PixelSize;
	vec2 Offset;
	if(Index < RingWidth - 1)
		Offset = vec2(Index, 0);
	else if((Index -= RingWidth - 1) < RingHeight - 1)
		Offset = vec2(RingWidth - 1, Index);
	else if((Index -= RingHeight - 1) < RingWidth - 1)
		Offset = vec2(RingWidth - 1 - Index, RingHeight - 1);
	else
		Offset = vec2(0, RingHeight - 1 - (Index - (RingWidth - 1)));
	return TopLeft + Offset * PixelSize;
}

// Left paddle is side 0, its pixels top to bottom
vec2 CPixelPet::PaddleCell(int Side, int Index) const
{
	const int Column = Side == 0 ? 0 : m_AreaSize.x - 1;
	return vec2(m_AreaMin.x + Column, m_AreaMin.y + m_aPaddleRow[Side] - PaddleLength / 2 + Index) * PixelSize;
}

// X the ball bounces off on that side
float CPixelPet::PaddleFace(int Side) const
{
	const float Center = PaddleCell(Side, 0).x;
	return Side == 0 ? Center + PixelSize * 0.5f + BallRadius : Center - PixelSize * 0.5f - BallRadius;
}

// Plays the ball forward off the walls to where it reaches that paddle, then misjudges it a bit
void CPixelPet::AimPaddle(int Side)
{
	const float Top = (m_AreaMin.y - 0.5f) * PixelSize + BallRadius;
	const float Bottom = (m_AreaMin.y + m_AreaSize.y - 0.5f) * PixelSize - BallRadius;
	const float Face = PaddleFace(Side);

	vec2 Pos = m_BallPos;
	vec2 Vel = m_BallVel;
	for(int i = 0; i < 1000 && (Side == 0 ? Pos.x > Face : Pos.x < Face); i++)
	{
		Pos += Vel;
		if(Pos.y < Top || Pos.y > Bottom)
		{
			Pos.y = std::clamp(Pos.y, Top, Bottom);
			Vel.y = -Vel.y;
		}
	}

	m_aBallArrival[Side] = Pos.y;
	WanderPaddle(Side, true);
}

// Picks a row, or a column for the blaster paddle, to move to. With the ball coming it only picks ones that
// still return it, so it fidgets around the spot without ever missing, otherwise it drifts a couple either way
void CPixelPet::WanderPaddle(int Side, bool Incoming)
{
	const bool Across = m_Anim == EIdleAnim::Blaster;
	const int Origin = Across ? m_AreaMin.x : m_AreaMin.y;
	const int Min = PaddleLength / 2;
	const int Max = (Across ? m_AreaSize.x : m_AreaSize.y) - 1 - PaddleLength / 2;
	m_aWanderTick[Side] = m_AnimTicks + WanderMinTicks + rand() % (WanderMaxTicks - WanderMinTicks + 1);

	if(!Incoming)
	{
		m_aPaddleWant[Side] = std::clamp(m_aPaddleRow[Side] + rand() % 5 - 2, Min, Max);
		return;
	}

	// A little margin inside the paddle's reach
	const float Margin = PaddleLength * PixelSize * 0.5f + (Across ? BlastRadius : BallRadius) - 2.0f;
	int aSpots[32];
	int Count = 0;
	for(int Spot = Min; Spot <= Max && Count < (int)std::size(aSpots); Spot++)
		if(std::abs(m_aBallArrival[Side] - (Origin + Spot) * PixelSize) <= Margin)
			aSpots[Count++] = Spot;

	// None can't happen with the paddle longer than a cell, centering on it is the best bet anyway
	if(Count > 0)
		m_aPaddleWant[Side] = aSpots[rand() % Count];
	else
		m_aPaddleWant[Side] = std::clamp((int)std::round(m_aBallArrival[Side] / PixelSize) - Origin, Min, Max);
}

void CPixelPet::Serve()
{
	m_BallLive = true;
	m_BallPos = AreaCenter();
	const float Angle = random_float(MinAngle, MaxAngle) * (rand() % 2 ? 1.0f : -1.0f);
	m_BallVel = direction(Angle) * BallStartSpeed;
	if(m_ServeSide == 0)
		m_BallVel.x = -m_BallVel.x;
	AimPaddle(m_ServeSide);
}

void CPixelPet::TickPong()
{
	m_HeadPos = AreaCenter();

	// The body splits up and walks out to the two paddles
	if(m_Phase == EAnimPhase::Intro)
	{
		auto Target = [&](int Index) { return PaddleCell(Index / PaddleLength, Index % PaddleLength); };
		if(SlideBody(m_Length, Target, true, SetupStepTicks))
		{
			m_Phase = EAnimPhase::Play;
			m_ServeTick = m_AnimTicks + ServeDelayTicks;
		}
		return;
	}

	for(int Side = 0; Side < 2; Side++)
	{
		const bool Incoming = m_BallLive && (Side == 0 ? m_BallVel.x < 0.0f : m_BallVel.x > 0.0f);
		if(m_AnimTicks >= m_aWanderTick[Side])
			WanderPaddle(Side, Incoming);

		const int Want = m_aPaddleWant[Side];
		if(m_AnimTicks % PaddleStepTicks == 0 && Want != m_aPaddleRow[Side])
			m_aPaddleRow[Side] += Want > m_aPaddleRow[Side] ? 1 : -1;
	}

	for(int i = 0; i < m_Length; i++)
		m_aSnap[i].m_GridPos = PaddleCell(i / PaddleLength, i % PaddleLength);

	if(!m_BallLive)
	{
		if(m_AnimTicks >= m_ServeTick)
			Serve();
		return;
	}

	const vec2 Prev = m_BallPos;
	m_BallPos += m_BallVel;

	const float Top = (m_AreaMin.y - 0.5f) * PixelSize + BallRadius;
	const float Bottom = (m_AreaMin.y + m_AreaSize.y - 0.5f) * PixelSize - BallRadius;
	if(m_BallPos.y < Top || m_BallPos.y > Bottom)
	{
		m_BallPos.y = std::clamp(m_BallPos.y, Top, Bottom);
		m_BallVel.y = -m_BallVel.y;
	}

	const int Side = m_BallVel.x < 0.0f ? 0 : 1;
	const float Face = PaddleFace(Side);
	const bool Crossed = Side == 0 ? Prev.x > Face && m_BallPos.x <= Face : Prev.x < Face && m_BallPos.x >= Face;
	if(Crossed)
	{
		const float Center = PaddleCell(Side, PaddleLength / 2).y;
		const float Reach = PaddleLength * PixelSize * 0.5f;
		const float Offset = m_BallPos.y - Center;
		if(std::abs(Offset) <= Reach + BallRadius)
		{
			const float Angle = BounceAngle(Offset, Reach, MinAngle, MaxAngle);
				const float Speed = std::min(length(m_BallVel) * BallSpeedUp, BallMaxSpeed);
			m_BallVel = direction(Angle) * Speed;
			if(Side == 1)
				m_BallVel.x = -m_BallVel.x;
			m_BallPos.x = Face;

			if(++m_Hits >= m_HitsToEnd)
			{
				EndAnim();
				return;
			}
			AimPaddle(1 - Side);
		}
	}

	// Never meant to happen, serve again instead of leaving the ball gone
	const float Left = (m_AreaMin.x - 0.5f) * PixelSize;
	const float Right = (m_AreaMin.x + m_AreaSize.x - 0.5f) * PixelSize;
	if(m_BallPos.x < Left || m_BallPos.x > Right)
	{
		m_BallLive = false;
		m_ServeSide = rand() % 2;
		m_ServeTick = m_AnimTicks + ServeDelayTicks;
	}
}

vec2 CPixelPet::BrickCell(int Index) const
{
	return vec2(m_AreaMin.x + BrickLeft + Index % BrickCols, m_AreaMin.y + BrickTop + Index / BrickCols) * PixelSize;
}

// Brick slot the position falls in, -1 outside the wall
int CPixelPet::BrickAt(const vec2 &Pos) const
{
	const int Col = CellOf(Pos).x - m_AreaMin.x - BrickLeft;
	const int Row = CellOf(Pos).y - m_AreaMin.y - BrickTop;
	if(Col < 0 || Col >= BrickCols || Row < 0 || Row >= BrickRows)
		return -1;
	return Row * BrickCols + Col;
}

// Y the ball bounces off the paddle at
float CPixelPet::BlasterFace() const
{
	return (m_AreaMin.y + m_AreaSize.y - 1) * PixelSize - PixelSize * 0.5f - BlastRadius;
}

// Moves the ball a tick off the walls and bricks. Both the game and the paddle's look ahead run
// this, so the look ahead always matches. True once it comes down onto the paddle line
bool CPixelPet::BlasterStep(vec2 &Pos, vec2 &Vel, unsigned &Bricks) const
{
	const vec2 Start = Pos;
	const float Left = (m_AreaMin.x - 0.5f) * PixelSize + BlastRadius;
	const float Right = (m_AreaMin.x + m_AreaSize.x - 0.5f) * PixelSize - BlastRadius;
	const float Top = (m_AreaMin.y - 0.5f) * PixelSize + BlastRadius;

	auto Hit = [&](const vec2 &Probe) {
		const int Brick = BrickAt(Probe);
		if(Brick < 0 || !(Bricks & (1u << Brick)))
			return false;
		Bricks &= ~(1u << Brick);
		return true;
	};

	// Moves in slices no longer than the radius, so the leading edge always touches a brick before the
	// center can slip past its corner. Stops at the first hit
	const int Slices = std::max(1, (int)std::ceil(length(Vel) / BlastRadius));
	for(int Slice = 0; Slice < Slices; Slice++)
	{
		const vec2 Prev = Pos;
		Pos += Vel / (float)Slices;

		if(Pos.x < Left || Pos.x > Right)
		{
			Pos.x = std::clamp(Pos.x, Left, Right);
			Vel.x = -Vel.x;
		}
		if(Pos.y < Top)
		{
			Pos.y = Top;
			Vel.y = -Vel.y;
		}

		// A brick ahead sideways flips x, one ahead up or down flips y, only clipping a corner flips both
		const float LeadX = Vel.x >= 0.0f ? BlastRadius : -BlastRadius;
		const float LeadY = Vel.y >= 0.0f ? BlastRadius : -BlastRadius;
		const bool HitX = Hit(Pos + vec2(LeadX, 0.0f));
		const bool HitY = Hit(Pos + vec2(0.0f, LeadY));
		const bool HitCorner = !HitX && !HitY && Hit(Pos + vec2(LeadX, LeadY));
		bool FlipX = HitX || HitCorner;
		bool FlipY = HitY || HitCorner;

		// Last resort, the center itself ended up in a brick. Bounces off the side it came in through
		if(!FlipX && !FlipY && Hit(Pos))
		{
			FlipX = std::round(Prev.x / PixelSize) != std::round(Pos.x / PixelSize);
			FlipY = !FlipX || std::round(Prev.y / PixelSize) != std::round(Pos.y / PixelSize);
		}

		if(FlipX || FlipY)
		{
			if(FlipX)
				Vel.x = -Vel.x;
			if(FlipY)
				Vel.y = -Vel.y;
			Pos = Prev;
			break;
		}
	}

	const float Face = BlasterFace();
	return Vel.y > 0.0f && Start.y < Face && Pos.y >= Face;
}

// Plays the ball forward on a copy of the wall to where it comes back down
void CPixelPet::AimBlaster()
{
	vec2 Pos = m_BallPos;
	vec2 Vel = m_BallVel;
	unsigned Bricks = m_Bricks;
	for(int i = 0; i < 3000; i++)
		if(BlasterStep(Pos, Vel, Bricks))
			break;

	m_aBallArrival[0] = Pos.x;
	WanderPaddle(0, true);
}

void CPixelPet::Launch()
{
	const float Angle = random_float(BlastMinAngle, BlastMaxAngle) * (rand() % 2 ? 1.0f : -1.0f);
	m_BallPos = vec2((m_AreaMin.x + m_aPaddleRow[0]) * PixelSize, BlasterFace());
	m_BallVel = vec2(std::sin(Angle), -std::cos(Angle)) * BlastStartSpeed;
	AimBlaster();
}

void CPixelPet::TickBlaster()
{
	m_HeadPos = AreaCenter();

	auto PaddlePixel = [&](int Index) {
		return vec2(m_AreaMin.x + m_aPaddleRow[0] - PaddleLength / 2 + Index, m_AreaMin.y + m_AreaSize.y - 1) * PixelSize;
	};

	// The wall gets laid down brick by brick while the body walks down into a paddle
	if(m_Phase == EAnimPhase::Intro)
	{
		// Lowest brick not laid yet, so the gaps in the last row don't slow the pace
		const unsigned Missing = FullWall() & ~m_Bricks;
		if(m_AnimTicks % BrickLayTicks == 0 && Missing)
			m_Bricks |= 1u << std::countr_zero(Missing);

		auto Target = [&](int Index) { return PaddlePixel(Index % PaddleLength); };
		if(SlideBody(m_Length, Target, false, SetupStepTicks) && !Missing)
		{
			m_Length = PaddleLength;
			m_Phase = EAnimPhase::Play;
			m_BallLive = true;
			m_ServeTick = m_AnimTicks + LaunchDelayTicks;
		}
		return;
	}

	const bool Incoming = m_ServeTick < 0 && m_BallVel.y > 0.0f;
	if(Incoming != m_BlasterIncoming || m_AnimTicks >= m_aWanderTick[0])
	{
		m_BlasterIncoming = Incoming;
		WanderPaddle(0, Incoming);
	}
	if(m_AnimTicks % BlasterPaddleTicks == 0 && m_aPaddleWant[0] != m_aPaddleRow[0])
		m_aPaddleRow[0] += m_aPaddleWant[0] > m_aPaddleRow[0] ? 1 : -1;

	for(int i = 0; i < m_Length; i++)
		m_aSnap[i].m_GridPos = PaddlePixel(i);

	// Sits on the paddle until it's launched
	if(m_ServeTick >= 0)
	{
		m_BallPos = vec2((m_AreaMin.x + m_aPaddleRow[0]) * PixelSize, BlasterFace());
		if(m_AnimTicks < m_ServeTick)
			return;
		Launch();
		m_ServeTick = -1;
	}

	if(BlasterStep(m_BallPos, m_BallVel, m_Bricks))
	{
		const float Center = (m_AreaMin.x + m_aPaddleRow[0]) * PixelSize;
		const float Reach = PaddleLength * PixelSize * 0.5f;
		const float Offset = m_BallPos.x - Center;
		if(std::abs(Offset) <= Reach + BlastRadius)
		{
			const float Angle = BounceAngle(Offset, Reach, BlastMinAngle, BlastMaxAngle);
			const float Speed = std::min(length(m_BallVel) * BlastSpeedUp, BlastMaxSpeed);
			m_BallVel = vec2(std::sin(Angle), -std::cos(Angle)) * Speed;
			m_BallPos.y = BlasterFace();
			AimBlaster();
		}
	}

	if(m_Bricks == 0 || m_AnimTicks > BlasterMaxSeconds * Server()->TickSpeed())
	{
		EndAnim();
		return;
	}

	// Never meant to happen, puts the ball back on the paddle instead of losing it
	if(m_BallPos.y > (m_AreaMin.y + m_AreaSize.y - 0.5f) * PixelSize)
		m_ServeTick = m_AnimTicks + LaunchDelayTicks;
}

vec2 CPixelPet::BoardCell(int Index) const
{
	return vec2(m_AreaMin.x + Index % m_AreaSize.x, m_AreaMin.y + Index / m_AreaSize.x) * PixelSize;
}

// Random pattern, randomly flipped, centered on the board
void CPixelPet::SeedLife()
{
	static_assert(LifeWidth * LifeHeight <= BoardMaxCells);
	const CLifeSeed &Seed = s_aLifeSeeds[rand() % std::size(s_aLifeSeeds)];
	const bool FlipX = rand() % 2;
	const bool FlipY = rand() % 2;

	ivec2 Size(0, 0);
	for(int i = 0; i < Seed.m_Count; i++)
		Size = ivec2(std::max(Size.x, Seed.m_aCells[i].x + 1), std::max(Size.y, Seed.m_aCells[i].y + 1));
	const ivec2 Offset((m_AreaSize.x - Size.x) / 2, (m_AreaSize.y - Size.y) / 2);

	std::fill(std::begin(m_aBoard), std::end(m_aBoard), false);
	for(int i = 0; i < Seed.m_Count; i++)
	{
		const ivec2 Cell = Seed.m_aCells[i];
		const int x = Offset.x + (FlipX ? Size.x - 1 - Cell.x : Cell.x);
		const int y = Offset.y + (FlipY ? Size.y - 1 - Cell.y : Cell.y);
		m_aBoard[y * m_AreaSize.x + x] = true;
	}
	m_LifeGen = 0;
}

void CPixelPet::StepLife()
{
	const int Width = m_AreaSize.x;
	const int Height = m_AreaSize.y;
	bool aNext[BoardMaxCells] = {};
	for(int y = 0; y < Height; y++)
	{
		for(int x = 0; x < Width; x++)
		{
			int Neighbours = 0;
			for(int dy = -1; dy <= 1; dy++)
				for(int dx = -1; dx <= 1; dx++)
					if((dx || dy) && m_aBoard[(y + dy + Height) % Height * Width + (x + dx + Width) % Width])
						Neighbours++;

			const bool Alive = m_aBoard[y * Width + x];
			aNext[y * Width + x] = Neighbours == 3 || (Alive && Neighbours == 2);
		}
	}
	std::copy(std::begin(aNext), std::end(aNext), std::begin(m_aBoard));
	m_LifeGen++;
}

// Puts the body pixels on the first live cells and the brick ids on the rest. False once it died out
bool CPixelPet::SyncLife()
{
	int Alive = 0;
	m_Bricks = 0;
	for(int i = 0; i < m_AreaSize.x * m_AreaSize.y; i++)
	{
		if(!m_aBoard[i])
			continue;

		if(Alive < NormalLength)
			m_aSnap[Alive].m_GridPos = BoardCell(i);
		else if(Alive - NormalLength < MaxExtras)
		{
			m_aBrickPos[Alive - NormalLength] = BoardCell(i);
			m_Bricks |= 1u << (Alive - NormalLength);
		}
		Alive++;
	}

	if(Alive == 0)
		return false;
	m_Length = std::min(Alive, NormalLength);
	return true;
}

void CPixelPet::TickLife()
{
	m_HeadPos = AreaCenter();

	// The body walks out onto the seed, spare pixels pile onto its last cell
	if(m_Phase == EAnimPhase::Intro)
	{
		int aCells[BoardMaxCells];
		int Count = 0;
		for(int i = 0; i < m_AreaSize.x * m_AreaSize.y; i++)
			if(m_aBoard[i])
				aCells[Count++] = i;

		auto Target = [&](int Index) { return BoardCell(aCells[std::min(Index, Count - 1)]); };
		if(SlideBody(m_Length, Target, true, SetupStepTicks))
		{
			SyncLife();
			m_Phase = EAnimPhase::Play;
			m_AnimTicks = 0;
		}
		return;
	}

	if(m_AnimTicks % LifeGenTicks)
		return;

	StepLife();
	if(!SyncLife() || m_LifeGen >= LifeGenerations)
		EndAnim();
}

// Picks a design, centers it, and orders its cells from the middle out
void CPixelPet::SeedText()
{
	const auto &Design = s_aaTextDesigns[rand() % std::size(s_aaTextDesigns)];

	ivec2 Size(0, 0);
	for(const char *pRow : Design)
	{
		if(!pRow)
			break;
		Size = ivec2(std::max(Size.x, str_length(pRow)), Size.y + 1);
	}
	const ivec2 Offset((m_AreaSize.x - Size.x) / 2, (m_AreaSize.y - Size.y) / 2);
	
	m_TextCount = 0;
	for(int y = 0; y < Size.y; y++)
		for(int x = 0; Design[y][x] && m_TextCount < MaxTextCells; x++)
			if(Design[y][x] == '#')
				m_aTextCell[m_TextCount++] = vec2(m_AreaMin.x + Offset.x + x, m_AreaMin.y + Offset.y + y) * PixelSize;

	const vec2 Center = AreaCenter();
	std::sort(m_aTextCell, m_aTextCell + m_TextCount, [&](const vec2 &a, const vec2 &b) { return distance(a, Center) < distance(b, Center); });

	m_Bricks = 0;
	m_BricksShown = 0;
	for(int i = NormalLength; i < m_TextCount && i - NormalLength < MaxExtras; i++)
		m_aBrickPos[i - NormalLength] = m_aTextCell[i];
}

void CPixelPet::TickText()
{
	m_HeadPos = AreaCenter();

	if(m_Phase == EAnimPhase::Intro)
	{
		// The body walks out to the middle cells while the rest get laid down from the middle out
		const int Extra = std::clamp(m_TextCount - NormalLength, 0, MaxExtras);
		if(m_AnimTicks % TextLayTicks == 0 && m_BricksShown < Extra)
			m_Bricks |= 1u << m_BricksShown++;

		// Walks every pixel it will need, even ones still hidden from growing back after the last game
		auto Target = [&](int Index) { return m_aTextCell[Index]; };
		if(SlideBody(std::min(m_TextCount, NormalLength), Target, true, SetupStepTicks) && m_BricksShown >= Extra)
		{
			m_Length = std::min(m_TextCount, NormalLength);
			m_Phase = EAnimPhase::Play;
			m_AnimTicks = 0;
		}
		return;
	}

	if(m_AnimTicks >= TextHoldTicks)
		EndAnim();
}

// Picks the screensaver and rolls the board, the speeds and the timings it runs with
void CPixelPet::RollStars()
{
	const int Modes = (int)EStarMode::NUM;
	if(m_LastStarMode == EStarMode::NUM || Modes < 2)
	{
		m_StarMode = (EStarMode)(rand() % Modes);
	}
	else
	{
		// Picks among the others, skipping over the last one
		int Pick = rand() % (Modes - 1);
		if(Pick >= (int)m_LastStarMode)
			Pick++;
		m_StarMode = (EStarMode)Pick;
	}
	m_LastStarMode = m_StarMode;

	m_AreaSize = ivec2(StarWidthMin + rand() % (StarWidthMax - StarWidthMin + 1), StarHeightMin + rand() % (StarHeightMax - StarHeightMin + 1));
	m_StarsWanted = StarCountMin + rand() % (StarCount - StarCountMin + 1);
	m_StarLaunchTicks = StarLaunchTicksMin + rand() % (StarLaunchTicksMax - StarLaunchTicksMin + 1);
	m_StarPlayTicks = random_float(StarPlaySecondsMin, StarPlaySecondsMax) * Server()->TickSpeed();
	m_StarBaseSpeed = random_float(StarBaseSpeedMin, StarBaseSpeedMax);
	m_StarAccel = random_float(StarAccelMin, StarAccelMax);
	m_StarSpin = m_StarMode == EStarMode::Pinwheel ? random_float(StarSpinMin, StarSpinMax) * (rand() % 2 ? 1.0f : -1.0f) : 0.0f;
	m_StarDrift = m_StarMode == EStarMode::Rain ? random_float(-StarDriftMax, StarDriftMax) : 0.0f;
}

// Top row cell a drop falls from
vec2 CPixelPet::RainCell(int Column) const
{
	return vec2(m_AreaMin.x + std::clamp(Column, 0, m_AreaSize.x - 1), m_AreaMin.y) * PixelSize;
}

void CPixelPet::LaunchStar(int Index)
{
	if(m_StarMode == EStarMode::Bounce)
	{
		// Comes in anywhere on the board, on a heading that leans into both axes
		m_aStarPos[Index] = vec2(m_AreaMin.x + rand() % m_AreaSize.x, m_AreaMin.y + rand() % m_AreaSize.y) * PixelSize;
		const float Angle = random_float(StarBounceMinAngle, pi * 0.5f - StarBounceMinAngle);
		m_aStarDir[Index] = vec2(std::cos(Angle) * (rand() % 2 ? 1.0f : -1.0f), std::sin(Angle) * (rand() % 2 ? 1.0f : -1.0f));
		m_aStarSpeed[Index] = random_float(StarBounceSpeedMin, StarBounceSpeedMax);
	}
	else if(m_StarMode == EStarMode::Rain)
	{
		m_aStarPos[Index] = RainCell(rand() % m_AreaSize.x);
		m_aStarDir[Index] = normalize(vec2(m_StarDrift, 1.0f));
		m_aStarSpeed[Index] = random_float(StarRainSpeedMin, StarRainSpeedMax);
	}
	else
	{
		m_aStarPos[Index] = AreaCenter();
		m_aStarDir[Index] = direction(random_angle());
		m_aStarSpeed[Index] = random_float(StarJitterMin, StarJitterMax);
	}
}

void CPixelPet::MoveStar(int Index)
{
	vec2 &Pos = m_aStarPos[Index];
	vec2 &Dir = m_aStarDir[Index];

	// Reflects off the edges of the board instead of streaming off it
	if(m_StarMode == EStarMode::Bounce)
	{
		const vec2 Min = vec2(m_AreaMin.x, m_AreaMin.y) * PixelSize;
		const vec2 Max = vec2(m_AreaMin.x + m_AreaSize.x - 1, m_AreaMin.y + m_AreaSize.y - 1) * PixelSize;
		Pos += Dir * m_aStarSpeed[Index];
		if(Pos.x < Min.x || Pos.x > Max.x)
		{
			Pos.x = std::clamp(Pos.x, Min.x, Max.x);
			Dir.x = -Dir.x;
		}
		if(Pos.y < Min.y || Pos.y > Max.y)
		{
			Pos.y = std::clamp(Pos.y, Min.y, Max.y);
			Dir.y = -Dir.y;
		}
		return;
	}

	if(m_StarMode == EStarMode::Rain)
		Pos += Dir * m_aStarSpeed[Index];
	else
	{
		// Faster the farther out it is, and the pinwheel bends its heading as it goes
		Pos += Dir * ((m_StarBaseSpeed + distance(Pos, AreaCenter()) * m_StarAccel) * m_aStarSpeed[Index]);
		if(m_StarSpin != 0.0f)
			Dir = rotate(Dir, m_StarSpin);
	}

	// Off the board, so it comes in again
	if(!InArea(Pos))
		LaunchStar(Index);
}

// Pixels sit on the grid, the body takes the first ones and wall ids the launched rest
void CPixelPet::SyncStars()
{
	m_Bricks = 0;
	for(int i = 0; i < m_StarsWanted; i++)
	{
		const vec2 Cell = SnapToGrid(m_aStarPos[i]);
		if(i < NormalLength)
			m_aSnap[i].m_GridPos = Cell;
		else if(i < m_StarsLaunched)
		{
			m_aBrickPos[i - NormalLength] = Cell;
			m_Bricks |= 1u << (i - NormalLength);
		}
	}
}

void CPixelPet::TickStars()
{
	m_HeadPos = AreaCenter();

	// The body pulls together in the middle, every pixel it will need. Rain lines it up along the top instead
	if(m_Phase == EAnimPhase::Intro)
	{
		auto Target = [&](int Index) { return m_StarMode == EStarMode::Rain ? RainCell(Index * m_AreaSize.x / NormalLength) : m_HeadPos; };
		if(SlideBody(NormalLength, Target, true, SetupStepTicks))
		{
			m_Length = NormalLength;
			for(int i = 0; i < StarCount; i++)
				m_aStarPos[i] = i < NormalLength ? m_aSnap[i].m_GridPos : m_HeadPos;
			m_Phase = EAnimPhase::Play;
			m_AnimTicks = 0;
		}
		return;
	}

	if(m_StarsLaunched < m_StarsWanted && m_AnimTicks % m_StarLaunchTicks == 0)
		LaunchStar(m_StarsLaunched++);

	for(int i = 0; i < m_StarsLaunched; i++)
		MoveStar(i);
	SyncStars();

	if(m_AnimTicks >= m_StarPlayTicks)
		EndAnim();
}

bool CPixelPet::PieceFits(int Piece, int Rot, const ivec2 &Pos) const
{
	ivec2 aCells[TetrisCells];
	PieceCells(Piece, Rot, aCells);
	for(const ivec2 &Cell : aCells)
	{
		const ivec2 At = Pos + Cell;
		if(At.x < 0 || At.x >= TetrisWidth || At.y < 0 || At.y >= TetrisHeight || m_aBoard[At.y * TetrisWidth + At.x])
			return false;
	}
	return true;
}

// Next piece at the top in the middle, never the same one twice in a row
void CPixelPet::RollPiece()
{
	const int Pieces = std::size(s_aaTetrominoes);
	int Piece = rand() % (Pieces - 1);
	m_Piece = Piece >= m_Piece ? Piece + 1 : Piece;
	m_PieceRot = 0;

	ivec2 aCells[TetrisCells];
	PieceCells(m_Piece, 0, aCells);
	int Width = 0;
	for(const ivec2 &Cell : aCells)
		Width = std::max(Width, Cell.x + 1);
	m_PiecePos = ivec2((TetrisWidth - Width) / 2, 0);
}

// False once the piece doesn't fit, or locking it could run out of wall ids
bool CPixelPet::StartPiece()
{
	const int Stack = std::count(m_aBoard, m_aBoard + TetrisWidth * TetrisHeight, true);
	if(Stack + TetrisCells > MaxExtras || !PieceFits(m_Piece, m_PieceRot, m_PiecePos))
		return false;
	PlanPiece();
	m_FallTicks = 0;
	return true;
}

// Tries every turn and column dropped straight down and aims for the best
void CPixelPet::PlanPiece()
{
	float BestScore = -1e9f;
	m_TargetRot = m_PieceRot;
	m_TargetX = m_PiecePos.x;
	for(int Rot = 0; Rot < 4; Rot++)
	{
		for(int x = 0; x < TetrisWidth; x++)
		{
			ivec2 Pos(x, 0);
			if(!PieceFits(m_Piece, Rot, Pos))
				continue;
			while(PieceFits(m_Piece, Rot, Pos + ivec2(0, 1)))
				Pos.y++;

			bool aBoard[TetrisWidth * TetrisHeight];
			std::copy(m_aBoard, m_aBoard + TetrisWidth * TetrisHeight, aBoard);
			ivec2 aCells[TetrisCells];
			PieceCells(m_Piece, Rot, aCells);
			for(const ivec2 &Cell : aCells)
				aBoard[(Pos.y + Cell.y) * TetrisWidth + Pos.x + Cell.x] = true;
			const int Lines = ClearFullRows(aBoard);

			const float Score = ScoreBoard(aBoard, Lines) + random_float(0.0f, TetrisSloppiness);
			if(Score > BestScore)
			{
				BestScore = Score;
				m_TargetRot = Rot;
				m_TargetX = x;
			}
		}
	}
}

// Piece joins the stack and the next one appears at the top, waiting there while full rows flash
void CPixelPet::LockPiece()
{
	ivec2 aCells[TetrisCells];
	PieceCells(m_Piece, m_PieceRot, aCells);
	for(const ivec2 &Cell : aCells)
		m_aBoard[(m_PiecePos.y + Cell.y) * TetrisWidth + m_PiecePos.x + Cell.x] = true;

	m_ClearRows = 0;
	m_ClearTicks = 0;
	for(int y = 0; y < TetrisHeight; y++)
	{
		bool Full = true;
		for(int x = 0; x < TetrisWidth; x++)
			Full = Full && m_aBoard[y * TetrisWidth + x];
		if(Full)
			m_ClearRows |= 1u << y;
	}

	RollPiece();
	if(!m_ClearRows && !StartPiece())
		EndAnim();
}

// Piece on the body, the stack on wall ids. Flashing rows go dark every other beat
void CPixelPet::SyncTetris()
{
	ivec2 aCells[TetrisCells];
	PieceCells(m_Piece, m_PieceRot, aCells);
	for(int i = 0; i < TetrisCells; i++)
		m_aSnap[i].m_GridPos = BoardCell((m_PiecePos.y + aCells[i].y) * TetrisWidth + m_PiecePos.x + aCells[i].x);

	const bool Dark = m_ClearRows && (m_ClearTicks / TetrisFlashTicks) % 2 == 0;
	m_Bricks = 0;
	int Slot = 0;
	for(int i = 0; i < TetrisWidth * TetrisHeight && Slot < MaxExtras; i++)
	{
		if(!m_aBoard[i])
			continue;
		m_aBrickPos[Slot] = BoardCell(i);
		if(!Dark || !(m_ClearRows & (1u << (i / TetrisWidth))))
			m_Bricks |= 1u << Slot;
		Slot++;
	}
}

void CPixelPet::TickTetris()
{
	m_HeadPos = AreaCenter();

	// The body walks onto the first piece, spare pixels pile onto its last cell
	if(m_Phase == EAnimPhase::Intro)
	{
		ivec2 aCells[TetrisCells];
		PieceCells(m_Piece, m_PieceRot, aCells);
		auto Target = [&](int Index) {
			const ivec2 Cell = m_PiecePos + aCells[std::min(Index, TetrisCells - 1)];
			return BoardCell(Cell.y * TetrisWidth + Cell.x);
		};
		if(SlideBody(m_Length, Target, true, SetupStepTicks))
		{
			m_Length = TetrisCells;
			m_Phase = EAnimPhase::Play;
			m_AnimTicks = 0;
			if(!StartPiece())
				EndAnim();
		}
		return;
	}

	if(m_ClearRows)
	{
		if(++m_ClearTicks >= TetrisFlashes * TetrisFlashTicks * 2)
		{
			m_LinesCleared += ClearFullRows(m_aBoard);
			m_ClearRows = 0;
			if(m_LinesCleared >= TetrisLinesToWin || !StartPiece())
				EndAnim();
		}
		SyncTetris();
		return;
	}

	if(m_AnimTicks >= TetrisMaxSeconds * Server()->TickSpeed())
	{
		EndAnim();
		return;
	}

	// Turns the short way round first, shifts over when the turn is blocked or done
	const bool Aimed = m_PieceRot == m_TargetRot && m_PiecePos.x == m_TargetX;
	if(!Aimed && m_AnimTicks % TetrisMoveTicks == 0)
	{
		const int Rot = (m_PieceRot + ((m_TargetRot - m_PieceRot + 4) % 4 == 3 ? 3 : 1)) % 4;
		const ivec2 Pos = m_PiecePos + ivec2(m_TargetX > m_PiecePos.x ? 1 : -1, 0);
		if(m_PieceRot != m_TargetRot && PieceFits(m_Piece, Rot, m_PiecePos))
			m_PieceRot = Rot;
		else if(m_PiecePos.x != m_TargetX && PieceFits(m_Piece, m_PieceRot, Pos))
			m_PiecePos = Pos;
	}

	if(++m_FallTicks >= (Aimed ? TetrisDropTicks : TetrisFallTicks))
	{
		m_FallTicks = 0;
		if(PieceFits(m_Piece, m_PieceRot, m_PiecePos + ivec2(0, 1)))
			m_PiecePos.y++;
		else
			LockPiece();
	}
	SyncTetris();
}

bool CPixelPet::ClockPixel(int Col, int Row) const
{
	// Colon blinks every half second, held on while the clock is still being laid down
	if(Col == ClockColonX)
		return (Row == 1 || Row == 3) && (m_Phase == EAnimPhase::Intro || (m_AnimTicks / (SERVER_TICK_SPEED / 2)) % 2 == 0);
	for(int i = 0; i < 4; i++)
	{
		const int x = Col - s_aClockDigitX[i];
		if(x >= 0 && x < 3)
			return s_aaClockFont[(m_aClockDigits[i] - '0') % 10][Row][x] == '#';
	}
	return false;
}

// Pixels in view this tick, holding on the hours and the minutes with a slide between
int CPixelPet::ClockCells(vec2 *pOut, int Max) const
{
	int Offset = 0;
	if(m_Phase == EAnimPhase::Play)
	{
		const int Tick = m_AnimTicks % ClockCycleTicks;
		const int Slide = ClockSlide * ClockSlideTicks;
		if(Tick < ClockHoldTicks)
			Offset = 0;
		else if(Tick < ClockHoldTicks + Slide)
			Offset = (Tick - ClockHoldTicks) / ClockSlideTicks;
		else if(Tick < ClockHoldTicks * 2 + Slide)
			Offset = ClockSlide;
		else
			Offset = ClockSlide - (Tick - ClockHoldTicks * 2 - Slide) / ClockSlideTicks;
	}

	// Column by column, so the body ends up on the left edge and the rest is laid down across
	int Count = 0;
	for(int x = 0; x < ClockWidth; x++)
		for(int y = 0; y < ClockHeight && Count < Max; y++)
			if(ClockPixel(Offset + x, y))
				pOut[Count++] = vec2(m_AreaMin.x + x, m_AreaMin.y + y) * PixelSize;
	return Count;
}

void CPixelPet::TickClock()
{
	m_HeadPos = AreaCenter();
	vec2 aCells[MaxSnapIds];
	int Count = ClockCells(aCells, MaxSnapIds);
	const int Extra = std::clamp(Count - NormalLength, 0, MaxExtras);

	// The body walks onto the left edge, then the rest of the clock is laid down a cell at a time behind it
	if(m_Phase == EAnimPhase::Intro)
	{
		auto Target = [&](int Index) { return aCells[std::min(Index, Count - 1)]; };
		const bool Walked = SlideBody(NormalLength, Target, true, SetupStepTicks);
		if(Walked && m_AnimTicks % ClockLayTicks == 0)
			m_BricksShown = std::min(m_BricksShown + 1, Extra);

		m_Bricks = 0;
		for(int i = 0; i < m_BricksShown; i++)
		{
			m_aBrickPos[i] = aCells[NormalLength + i];
			m_Bricks |= 1u << i;
		}

		if(!Walked || m_BricksShown < Extra)
			return;

		m_Length = NormalLength;
		m_Phase = EAnimPhase::Play;
		m_AnimTicks = 0;
		Count = ClockCells(aCells, MaxSnapIds);
	}

	// Ends holding on the hours, so the last slide back lands before it blinks out
	if(m_AnimTicks >= ClockCycles * ClockCycleTicks + ClockHoldTicks)
	{
		EndAnim();
		return;
	}
	if(m_AnimTicks % ClockCycleTicks == 0)
		str_timestamp_format(m_aClockDigits, sizeof(m_aClockDigits), "%H%M");

	// Body takes the first pixels, wall ids the rest. Any window holds a whole digit, so the body always fits
	m_Bricks = 0;
	for(int i = 0; i < Count; i++)
	{
		if(i < NormalLength)
			m_aSnap[i].m_GridPos = aCells[i];
		else
		{
			m_aBrickPos[i - NormalLength] = aCells[i];
			m_Bricks |= 1u << (i - NormalLength);
		}
	}
	for(int i = Count; i < NormalLength; i++)
		m_aSnap[i].m_GridPos = aCells[std::max(Count - 1, 0)];
}

// Wait before the next game, rolled as one starts so however it ends the count starts over
void CPixelPet::RollAnimTimer()
{
	m_RoamTicks = 0;
	m_AnimAfterTicks = random_float(AnimAfterMinSeconds, AnimAfterMaxSeconds) * Server()->TickSpeed();
}

// Already a snake, it just roams off and grows or shrinks back to its usual length on the way
void CPixelPet::ResumeRoam(const vec2 &OwnerPos)
{
	m_Anim = EIdleAnim::None;
	m_GrowTo = NormalLength;
	m_HeadPos = m_aSnap[0].m_GridPos;
	m_StepBudget = 0.0f;
	m_StepDir = m_Length > 1 && !SameCell(m_aSnap[0].m_GridPos, m_aSnap[1].m_GridPos) ? m_aSnap[0].m_GridPos - m_aSnap[1].m_GridPos : vec2(0.0f, 0.0f);
	m_Waypoint = PickWaypoint(OwnerPos);
	m_WaypointTick = Server()->Tick();
}

// Someone close to the owner in the same team and map, the owner itself now and then or when nobody is
int CPixelPet::PickSwarmTarget()
{
	const vec2 OwnerPos = GetCharacter()->GetPos();
	const int Team = GameServer()->GetDDRaceTeam(m_Owner);
	int aCandidates[MAX_CLIENTS];
	int Count = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		CCharacter *pChr = GameServer()->GetPlayerChar(i);
		if(i == m_Owner || !pChr || pChr->IsPaused() || pChr->MultiMapIdx() != MultiMapIdx() || GameServer()->GetDDRaceTeam(i) != Team)
			continue;
		if(distance(pChr->GetPos(), OwnerPos) <= SwarmPickRadius)
			aCandidates[Count++] = i;
	}
	if(!Count || rand() % 100 < SwarmOwnerPercent)
		return m_Owner;
	return aCandidates[rand() % Count];
}

void CPixelPet::TickSwarm(const vec2 &OwnerPos)
{
	CCharacter *pTarget = GameServer()->GetPlayerChar(m_SwarmTarget);
	if(!pTarget || pTarget->IsPaused() || m_AnimTicks >= m_SwarmTicks)
	{
		ResumeRoam(OwnerPos);
		return;
	}

	// The leash measures from the area, so it follows the player around
	const vec2 Target = pTarget->GetPos();
	m_AreaMin = CellOf(Target);

	// Heads for its spot on the circle and only spins on once it's there, so it swoops in and then circles
	vec2 Spot = Target + direction(m_SwarmAngle) * SwarmRadius;
	if(distance(m_HeadPos, Spot) < SwarmOnCircle)
	{
		m_SwarmAngle += m_SwarmSpin;
		Spot = Target + direction(m_SwarmAngle) * SwarmRadius;
	}

	m_Goal = Spot;
	const vec2 ToSpot = Spot - m_HeadPos;
	const float Dist = length(ToSpot);
	m_Vel = Dist > 0.01f ? ToSpot / Dist * std::min(Dist, std::clamp(Dist * SwarmCatchUp, SwarmSpeed, SprintSpeed)) : vec2(0.0f, 0.0f);
	m_HeadPos += m_Vel;
	StepHead(SwarmTurnSlack);
}

// Slides the first pixels a cell toward their targets every few ticks, true once all of them are there
template<typename FTarget>
bool CPixelPet::SlideBody(int Count, FTarget &&Target, bool XFirst, int StepTicks)
{
	bool Done = true;
	for(int i = 0; i < Count; i++)
	{
		const vec2 To = Target(i);
		vec2 &Pos = m_aSnap[i].m_GridPos;
		if(SameCell(Pos, To))
			continue;

		Done = false;
		if(m_AnimTicks % StepTicks == 0)
			Pos = SlideStep(Pos, To, XFirst);
	}
	return Done;
}

bool CPixelPet::Hidden() const
{
	return m_Anim != EIdleAnim::None && m_Phase == EAnimPhase::Blink && (m_AnimTicks / BlinkTicks) % 2 == 0;
}

void CPixelPet::MoveHead(const vec2 &OwnerPos)
{
	if(m_Anim != EIdleAnim::None)
		m_Goal = AreaCenter();
	else
		m_Goal = m_Idle ? OwnerPos + m_HomeShift + m_Waypoint : HoverTarget(OwnerPos);
	const vec2 ToTarget = m_Goal - m_HeadPos;

	// Capped by how far behind the owner it is, eased by how much is left to the target
	// Idle cruise only once it's close, a game that ended far away still has to catch up
	const float Behind = Lag(m_HeadPos - OwnerPos - m_HomeShift);
	float Speed = std::min(HeadSpeed(Behind), length(ToTarget) * ApproachSpeed);
	if(m_Idle && Behind <= NearRadius)
		Speed = std::min(Speed, IdleSpeed);

	vec2 Steer = ToTarget;
	const vec2 Away = m_HeadPos - OwnerPos;
	const float AwayDist = length(Away);
	if(AwayDist < AvoidRadius)
		Steer += (AwayDist > 0.01f ? Away / AwayDist : vec2(0.0f, -1.0f)) * (AvoidRadius - AwayDist) * 2.0f;

	if(length(Steer) < 0.01f)
		Steer = ToTarget;
	const vec2 Dir = normalize(Steer);
	const float Cur = length(m_Vel);
	float Turn = MaxTurn;
	if(m_Idle && AwayDist >= AvoidRadius)
	{
		// Keep the easy cruising arcs, but let it turn back toward its waypoint when it has drifted off course.
		const float Alignment = Cur > 0.01f ? dot(normalize(m_Vel), Dir) : 1.0f;
		Turn = mix(IdleTurn, MaxTurn, std::clamp((0.5f - Alignment) / 1.5f, 0.0f, 1.0f));
	}

	// Heading and speed are eased apart. Lerping the velocity vector itself drags it through a
	// standstill on a sharp turn, and that dip and recovery is what reads as a jerk
	vec2 Heading = Dir;
	if(Cur > 0.01f)
	{
		float Diff = angle(Dir) - angle(m_Vel);
		while(Diff > pi)
			Diff -= 2.0f * pi;
		while(Diff < -pi)
			Diff += 2.0f * pi;
		Heading = direction(angle(m_Vel) + std::clamp(Diff, -Turn, Turn));
	}

	m_Vel = Heading * mix(Cur, Speed, VelSmooth);
	m_HeadPos += m_Vel;
}

// Its own tail is left out, it moves off this step anyway
bool CPixelPet::Occupied(const vec2 &Cell)
{
	for(int i = 0; i < m_Length - 1; i++)
		if(SameCell(m_aSnap[i].m_GridPos, Cell))
			return true;
	return Taken(Cell);
}

// Breadth first search around the head, aiming at the goal. A body cell counts as free once the
// tail will have left it by the time the head gets there, so it can hug its own body.
// Returns the index into aDir of the first step, -1 if nothing gets closer
int CPixelPet::PathStep(const vec2 &Cell, const vec2 (&aDir)[4], bool AreaOnly)
{
	constexpr int Radius = SearchRadius;
	constexpr int Width = Radius * 2 + 1;
	const int Count = m_Length;

	auto ToLocal = [&](const vec2 &Pos) {
		const ivec2 Local = CellOf(Pos - Cell);
		return ivec2(std::clamp(Local.x, -Radius, Radius), std::clamp(Local.y, -Radius, Radius));
	};
	auto Index = [](const ivec2 &Pos) { return (Pos.y + Radius) * Width + Pos.x + Radius; };

	// Step count from which a cell is free again, the segment nearest the head decides
	int aFreeAt[Width * Width] = {};
	for(int i = Count - 1; i >= 0; i--)
		aFreeAt[Index(ToLocal(m_aSnap[i].m_GridPos))] = Count - i;

	// Other pets never count as free
	const ivec2 HeadCell = CellOf(Cell);
	auto Block = [&](const ivec2 &From, const ivec2 &To) {
		for(int y = std::max(From.y - HeadCell.y, -Radius); y < std::min(To.y - HeadCell.y, Radius + 1); y++)
			for(int x = std::max(From.x - HeadCell.x, -Radius); x < std::min(To.x - HeadCell.x, Radius + 1); x++)
				aFreeAt[Index(ivec2(x, y))] = std::numeric_limits<int>::max();
	};
	if(Server()->Tick() >= m_PassUntil)
	{
		for(const CNearArea &Area : m_vNearAreas)
			if(!Area.m_Inside)
				Block(Area.m_Min, Area.m_Min + Area.m_Size);
		for(const ivec2 &Near : m_vNearCells)
			Block(Near, Near + ivec2(1, 1));
	}

	ivec2 aStep[4];
	for(int k = 0; k < 4; k++)
		aStep[k] = CellOf(aDir[k]);

	const ivec2 Start(0, 0);
	const ivec2 Goal = ToLocal(m_Goal);

	// Bounds in local cells, cut down to the area up front instead of testing every neighbour
	ivec2 Min(-Radius, -Radius);
	ivec2 Max(Radius, Radius);
	if(AreaOnly)
	{
		const ivec2 Origin = CellOf(Cell);
		Min = ivec2(std::max(Min.x, m_AreaMin.x - Origin.x), std::max(Min.y, m_AreaMin.y - Origin.y));
		Max = ivec2(std::min(Max.x, m_AreaMin.x + m_AreaSize.x - 1 - Origin.x), std::min(Max.y, m_AreaMin.y + m_AreaSize.y - 1 - Origin.y));
	}

	// -1 until reached
	int aDepth[Width * Width];
	std::fill(std::begin(aDepth), std::end(aDepth), -1);
	int aFirst[Width * Width];
	ivec2 aQueue[Width * Width];
	int QueueHead = 0;
	int QueueTail = 0;

	aDepth[Index(Start)] = 0;
	aFirst[Index(Start)] = -1;
	aQueue[QueueTail++] = Start;

	auto DistSq = [&](const ivec2 &Pos) { return (Pos.x - Goal.x) * (Pos.x - Goal.x) + (Pos.y - Goal.y) * (Pos.y - Goal.y); };
	ivec2 Best = Start;
	int BestDist = DistSq(Start);

	while(QueueHead < QueueTail && Best != Goal)
	{
		const ivec2 Cur = aQueue[QueueHead++];
		const int CurIndex = Index(Cur);
		for(int k = 0; k < 4; k++)
		{
			const ivec2 Next = Cur + aStep[k];
			if(Next.x < Min.x || Next.x > Max.x || Next.y < Min.y || Next.y > Max.y)
				continue;

			const int NextIndex = Index(Next);
			const int Depth = aDepth[CurIndex] + 1;
			if(aDepth[NextIndex] >= 0 || Depth < aFreeAt[NextIndex])
				continue;

			aDepth[NextIndex] = Depth;
			aFirst[NextIndex] = Cur == Start ? k : aFirst[CurIndex];
			aQueue[QueueTail++] = Next;

			if(DistSq(Next) < BestDist)
			{
				BestDist = DistSq(Next);
				Best = Next;
			}
		}
	}

	return Best == Start ? -1 : aFirst[Index(Best)];
}

// Walks the head cell toward the continuous head, one orthogonal cell at a time. Every cell it
// leaves is handed down the body, so neighbours are always one step apart and the chain cannot split
void CPixelPet::StepHead(float Slack)
{
	const float Half = PixelSize * 0.5f;

	// Grid moves are Manhattan, so that is the distance it pays for. Spending a cell per step keeps
	// an even rhythm instead of two axes crossing their edge in the same tick and doubling up
	m_StepBudget = std::min(m_StepBudget + std::max(std::abs(m_Vel.x) + std::abs(m_Vel.y), SettleCrawl), PixelSize * MaxStepsPerTick);

	for(int Step = 0; Step < MaxStepsPerTick; Step++)
	{
		const vec2 Cell = m_aSnap[0].m_GridPos;
		const vec2 Delta = m_HeadPos - Cell;

		// Caught up, nothing banked for the next stretch
		if(std::abs(Delta.x) < Half && std::abs(Delta.y) < Half)
		{
			m_StepBudget = std::min(m_StepBudget, PixelSize);
			break;
		}

		// Past the slack plus a cell it steps without waiting for the budget, so drifting sideways isn't lagging
		if(m_StepBudget < PixelSize && std::max(std::abs(Delta.x), std::abs(Delta.y)) < Slack + PixelSize)
			break;

		const vec2 AlongX = vec2(Delta.x >= 0.0f ? PixelSize : -PixelSize, 0.0f);
		const vec2 AlongY = vec2(0.0f, Delta.y >= 0.0f ? PixelSize : -PixelSize);
		bool PreferX = std::abs(Delta.x) >= std::abs(Delta.y);

		// Holds its line while that still gets it closer and it hasn't drifted too far sideways
		if(m_StepDir != vec2(0.0f, 0.0f))
		{
			const bool AlongXDir = m_StepDir.x != 0.0f;
			const float Ahead = dot(Delta, m_StepDir) / PixelSize;
			const float Side = std::abs(AlongXDir ? Delta.y : Delta.x);
			if(Ahead >= Half && Side < Slack)
				PreferX = AlongXDir;
		}

		// One axis per step: the preferred one, then either turn, then back off along it.
		// The body only moves when the head does, so waiting for it to clear would deadlock
		const vec2 aTry[4] = {
			PreferX ? AlongX : AlongY,
			PreferX ? AlongY : AlongX,
			PreferX ? -AlongY : -AlongX,
			PreferX ? -AlongX : -AlongY,
		};

		// Toward means it eats into the distance left on that axis, anything else is a detour
		auto Toward = [&](const vec2 &Dir) { return dot(Delta, Dir) / PixelSize >= Half; };

		int Pick = -1;
		bool Blocked = false;
		for(int i = 0; i < 4 && Pick < 0 && !Blocked; i++)
		{
			if(!Toward(aTry[i]))
				continue;
			Blocked = Taken(Cell + aTry[i]);
			if(!Blocked && !Occupied(Cell + aTry[i]))
				Pick = i;
		}

		// Around its own body or another pet, along the shortest way the search finds
		bool Detour = false;
		if(Pick < 0)
		{
			Pick = PathStep(Cell, aTry);

			for(int i = 0; i < 4 && Pick < 0 && !Blocked; i++)
				if(!Occupied(Cell + aTry[i]))
					Pick = i;
			Detour = true;
		}

		// Another pet is on the spot or it's boxed in, waits there and heads somewhere else if it can
		if(Pick < 0)
		{
			m_HeadPos = Cell;
			m_Vel = vec2(0.0f, 0.0f);
			m_StepBudget = 0.0f;
			m_WaypointTick = 0;
			m_SwarmAngle += m_SwarmSpin;
			// Curled up around its own head after a game, sheds the extra tail until it can get out
			if(m_Length > m_GrowTo)
				m_Length--;
			if(Server()->Tick() - m_LastStepTick > StuckSeconds * Server()->TickSpeed())
			{
				// Gives up on its board rather than pushing through to it
				if(m_Anim != EIdleAnim::None && m_Phase == EAnimPhase::Enter)
					StopAnim();
				m_PassUntil = Server()->Tick() + PassSeconds * Server()->TickSpeed();
			}
			return;
		}

		Advance(Cell + aTry[Pick]);
		// The cell the tail just left is where the next pixel shows up, or the tail drops a pixel
		if(m_Length < m_GrowTo)
			m_Length++;
		else if(m_Length > m_GrowTo)
			m_Length--;
		m_StepDir = aTry[Pick];
		m_StepBudget = std::max(m_StepBudget - PixelSize, 0.0f);

		// One detour per tick, chaining them zigzags several cells in a single frame
		if(Detour)
			break;
	}

	// Keep the continuous head leashed to its cell, otherwise it runs ahead while blocked
	// and the chain bursts several cells in one tick once it's free. Wider than the slack, or it never turns
	const vec2 Cell = m_aSnap[0].m_GridPos;
	const float Leash = Slack + PixelSize;
	m_HeadPos.x = std::clamp(m_HeadPos.x, Cell.x - Leash, Cell.x + Leash);
	m_HeadPos.y = std::clamp(m_HeadPos.y, Cell.y - Leash, Cell.y + Leash);
}

void CPixelPet::Advance(const vec2 &Cell)
{
	for(size_t i = std::size(m_aSnap) - 1; i > 0; i--)
		m_aSnap[i].m_GridPos = m_aSnap[i - 1].m_GridPos;

	m_aSnap[0].m_GridPos = Cell;
	m_LastStepTick = Server()->Tick();
}

// Body in a straight line back from the head, the hidden trail on its last pixel. No step stacks them all on one cell
void CPixelPet::Place(const vec2 &Head, const vec2 &TailStep)
{
	for(int i = 0; i < MaxLength; i++)
		m_aSnap[i].m_GridPos = Head + TailStep * (float)std::min(i, NormalLength - 1);
	m_Length = NormalLength;
	m_GrowTo = NormalLength;
	m_ResizeTicks = random_float(ResizeMinSeconds, ResizeMaxSeconds) * Server()->TickSpeed();
	m_HeadPos = Head;
	m_Vel = vec2(0.0f, 0.0f);
	m_StepBudget = 0.0f;
	m_StepDir = -TailStep;
}

// Scatters the pixels from wherever they are, StartAppear picks them up from there
void CPixelPet::StartWarp()
{
	m_Warp = EWarp::Explode;
	m_WarpTicks = 0;
	m_SpawnCatchup = false;

	// An idle game ends here, its wall pixels burst with the body and the apple or ball is just gone
	m_Anim = EIdleAnim::None;
	m_HasApple = false;
	m_BallLive = false;

	// Out from the middle of everything drawn, with some spread so a straight line doesn't just stretch
	vec2 Center = vec2(0.0f, 0.0f);
	int Count = 0;
	for(int i = 0; i < m_Length; i++, Count++)
		Center += m_aSnap[i].m_GridPos;
	for(unsigned Left = m_Bricks; Left; Left &= Left - 1, Count++)
		Center += m_aBrickPos[std::countr_zero(Left)];
	Center /= (float)Count;

	auto Burst = [&](const vec2 &Pos) {
		const vec2 Out = Pos - Center;
		const float Angle = length(Out) > 1.0f ? angle(Out) + random_float(-0.6f, 0.6f) : random_float(2.0f * pi);
		return direction(Angle) * random_float(ExplodeSpeedMin, ExplodeSpeedMax);
	};
	for(int i = 0; i < m_Length; i++)
	{
		m_aSnap[i].m_AnimPos = m_aSnap[i].m_GridPos;
		m_aSnap[i].m_AnimVel = Burst(m_aSnap[i].m_GridPos);
	}
	for(unsigned Left = m_Bricks; Left; Left &= Left - 1)
	{
		const int i = std::countr_zero(Left);
		m_aBrickAnimPos[i] = m_aBrickPos[i];
		m_aBrickAnimVel[i] = Burst(m_aBrickPos[i]);
	}
}

void CPixelPet::TickExplode()
{
	for(int i = 0; i < m_Length; i++)
	{
		m_aSnap[i].m_AnimVel *= ExplodeDrag;
		m_aSnap[i].m_AnimPos += m_aSnap[i].m_AnimVel;
		m_aSnap[i].m_GridPos = SnapToGrid(m_aSnap[i].m_AnimPos);
	}
	for(unsigned Left = m_Bricks; Left; Left &= Left - 1)
	{
		const int i = std::countr_zero(Left);
		m_aBrickAnimVel[i] *= ExplodeDrag;
		m_aBrickAnimPos[i] += m_aBrickAnimVel[i];
		m_aBrickPos[i] = SnapToGrid(m_aBrickAnimPos[i]);
	}
	m_Pos = m_aSnap[0].m_GridPos;

	if(++m_WarpTicks > ExplodeSeconds * Server()->TickSpeed())
	{
		m_Warp = EWarp::Gone;
		m_Bricks = 0;
	}
}

// Closest spot to where it hovers that has room for the whole body, trailing off to either side
void CPixelPet::PickAppearSpot(const vec2 &OwnerPos)
{
	const vec2 Home = SnapToGrid(HoverTarget(OwnerPos));
	m_AppearSpot = Home;
	m_AppearTail = vec2(rand() % 2 ? PixelSize : -PixelSize, 0.0f);

	auto Fits = [&](const vec2 &Spot, const vec2 &Tail, bool Shifted) {
		for(int i = 0; i < NormalLength; i++)
		{
			const vec2 Pos = Spot + Tail * (float)i;
			if(Taken(Pos) || InNearArea(Pos))
				return false;
			if(Shifted && (distance(Pos, OwnerPos) < AvoidRadius || Collision()->CheckPoint(Pos)))
				return false;
		}
		return true;
	};

	for(int Ring = 0; Ring <= AppearSearchCells; Ring++)
	{
		for(int y = -Ring; y <= Ring; y++)
		{
			for(int x = -Ring; x <= Ring; x++)
			{
				if(std::max(std::abs(x), std::abs(y)) != Ring)
					continue;
				const vec2 Spot = Home + vec2(x, y) * PixelSize;
				for(const vec2 &Tail : {m_AppearTail, -m_AppearTail})
				{
					if(!Fits(Spot, Tail, Ring > 0))
						continue;
					m_AppearSpot = Spot;
					m_AppearTail = Tail;
					return;
				}
			}
		}
	}
}

void CPixelPet::StartAppear(const vec2 &OwnerPos)
{
	m_Warp = EWarp::Appear;
	m_WarpTicks = 0;
	m_AppearOwnerPos = OwnerPos;

	// Pick the spot before placing them, the owner is somewhere else entirely by now
	m_HomeShift = vec2(0.0f, 0.0f);
	UpdateHome(OwnerPos, true);

	PickAppearSpot(OwnerPos);

	// The whole body comes back
	m_Length = NormalLength;
	for(int i = 0; i < m_Length; i++)
	{
		m_aSnap[i].m_AnimPos = m_AppearSpot + direction(random_float(2.0f * pi)) * random_float(AppearRangeMin, AppearRangeMax);
		m_aSnap[i].m_GridPos = SnapToGrid(m_aSnap[i].m_AnimPos);
	}
}

void CPixelPet::TickWarp(const vec2 &OwnerPos)
{
	if(m_Warp == EWarp::Explode)
		TickExplode();
	if(m_Warp == EWarp::Gone)
		StartAppear(OwnerPos);
	if(m_Warp != EWarp::Appear)
		return;

	// Each pixel flies to its place in the snake, keeping the spawn spot fixed while it rebuilds
	for(int i = 0; i < m_Length; i++)
	{
		m_aSnap[i].m_AnimPos = mix(m_aSnap[i].m_AnimPos, m_AppearSpot + m_AppearTail * (float)i, AppearPull / (1.0f + i * AppearStagger));
		m_aSnap[i].m_GridPos = SnapToGrid(m_aSnap[i].m_AnimPos);
	}

	m_Pos = m_aSnap[0].m_GridPos;

	// In its snake form now, Teleport hands it back to roaming from there
	if(++m_WarpTicks > AppearSeconds * Server()->TickSpeed())
	{
		Teleport(m_AppearOwnerPos, m_AppearSpot, m_AppearTail);
		m_SpawnCatchup = true;
	}
}

void CPixelPet::Teleport(const vec2 &OwnerPos, const vec2 &Spot, const vec2 &TailStep)
{
	m_Warp = EWarp::None;
	m_Anim = EIdleAnim::None;
	m_HasApple = false;
	m_BallLive = false;
	m_Bricks = 0;
	// Counts as already standing still, so it roams off and unpacks right away instead of sitting on its spot
	m_StillTicks = IdleAfterSeconds * Server()->TickSpeed();
	m_MoveTicks = 0;
	m_StillAnchor = OwnerPos;
	m_Idle = false;
	m_HomeShift = vec2(0.0f, 0.0f);
	UpdateHome(OwnerPos, true);

	// Head on the spot. Stacked there without a tail step, the body unpacks itself as the head crawls off
	Place(SnapToGrid(Spot), TailStep);
	m_HeadPos = Spot;
	m_Pos = m_HeadPos;
}

// Box around everything that gets drawn this tick, so most snaps can skip clipping pixel by pixel
void CPixelPet::UpdateBounds()
{
	m_BoundsTick = Server()->Tick();
	m_BoundsMin = m_BoundsMax = m_aSnap[0].m_GridPos;
	auto Grow = [&](const vec2 &Pos) {
		m_BoundsMin = vec2(std::min(m_BoundsMin.x, Pos.x), std::min(m_BoundsMin.y, Pos.y));
		m_BoundsMax = vec2(std::max(m_BoundsMax.x, Pos.x), std::max(m_BoundsMax.y, Pos.y));
	};
	for(int i = 1; i < m_Length; i++)
		Grow(m_aSnap[i].m_GridPos);
	for(unsigned Left = m_Bricks; Left; Left &= Left - 1)
		Grow(m_aBrickPos[std::countr_zero(Left)]);
	if(m_HasApple)
		Grow(m_ApplePos);
	if(m_BallLive)
		Grow(m_BallPos);
}

void CPixelPet::Snap(int SnappingClient)
{
	// Stays up while the owner is paused or in /spec. With them dead only the burst shows, to their own team
	CPlayer *pSnapPlayer;
	if(m_Warp == EWarp::Gone || !CanSnapEntityNoChar(SnappingClient, &pSnapPlayer))
		return;
	if(!GetCharacter() && (m_Warp != EWarp::Explode || (SnappingClient >= 0 && GameServer()->GetDDRaceTeam(SnappingClient) != GameServer()->GetDDRaceTeam(m_Owner))))
		return;

	if(m_Owner != SnappingClient && pSnapPlayer && !pSnapPlayer->Acc()->m_Configs.m_Cosmetics.m_ShowTrails)
		return;

	if(Hidden())
		return;

	if(m_BoundsTick != Server()->Tick())
		UpdateBounds();

	// Nearest point of the box to the view, if even that is clipped all of it is
	if(pSnapPlayer && NetworkClipped(SnappingClient, vec2(std::clamp(pSnapPlayer->m_ViewPos.x, m_BoundsMin.x, m_BoundsMax.x), std::clamp(pSnapPlayer->m_ViewPos.y, m_BoundsMin.y, m_BoundsMax.y))))
		return;
	// Both corners in view means every pixel is
	const bool Partial = NetworkClipped(SnappingClient, m_BoundsMin) || NetworkClipped(SnappingClient, m_BoundsMax);
	auto Clipped = [&](const vec2 &Pos) { return Partial && NetworkClipped(SnappingClient, Pos); };

	// Starts a tick back with no velocity, vanilla skips projectiles that haven't been fired yet
	const std::optional<int> ItemId = m_aSnapIds[m_Length];
	const bool Item = m_HasApple || m_BallLive;
	const vec2 ItemPos = m_HasApple ? m_ApplePos : m_BallPos;
	if(Item && ItemId.has_value() && !Clipped(ItemPos))
		SnapCosmeticProjectilePos(SnappingClient, ItemId.value(), WEAPON_SHOTGUN, ItemPos, vec2(0.0f, 0.0f), Server()->Tick() - 1);

	// Plain door lasers, the pixels jump cell to cell and shouldn't be interpolated
	const CSnapContext Context(Server()->GetClientVersion(SnappingClient), Server()->IsSixup(SnappingClient), SnappingClient);
	const int StartTick = Context.GetClientVersion() >= VERSION_DDNET_ENTITY_NETOBJS ? -1 : Server()->Tick();
	auto SnapPixel = [&](const std::optional<int> &Id, const vec2 &Pos) {
		if(Id.has_value() && !Clipped(Pos))
			GameServer()->SnapLaserObject(Context, Id.value(), Pos, Pos, StartTick, m_Owner, LASERTYPE_DOOR, -1, -1, LASERFLAG_NO_PREDICT);
	};

	// Wall ids come from the back. Bricks count only the wall's own bits, so the gaps in its last row don't waste ids
	const bool Bricks = m_Anim == EIdleAnim::Blaster;
	for(unsigned Left = m_Bricks; Left; Left &= Left - 1)
	{
		const int i = std::countr_zero(Left);
		const int Slot = Bricks ? std::popcount(FullWall() & ((1u << i) - 1)) : i;
		SnapPixel(m_aSnapIds[MaxSnapIds - 1 - Slot], m_aBrickPos[i]);
	}

	for(int i = 0; i < m_Length; i++)
		SnapPixel(m_aSnapIds[i], m_aSnap[i].m_GridPos);
}
