// Made by qxdFox
#ifndef GAME_SERVER_FOXNET_COSMETICS_PIXEL_PET_H
#define GAME_SERVER_FOXNET_COSMETICS_PIXEL_PET_H

#include <base/vmath.h>

#include <game/server/foxnet/entities/foxnet_entity.h>
#include <game/server/gameworld.h>

#include <iterator>
#include <optional>
#include <vector>

class CPixelPet : public CEntityOwned
{
public:
	// Brick blaster wall, every brick its own door laser
	static constexpr int BrickCols = 7;
	static constexpr int BrickRows = 3;
	static constexpr int BrickCount = BrickCols * BrickRows;

private:
	// Its usual size
	static constexpr int NormalLength = 6;

	// Shared by everything it draws: body from the front, then the apple or ball, walls from the back.
	// Most at once is the clock partway through a slide, up to about 35 pixels
	static constexpr int MaxSnapIds = 37;
	std::optional<int> m_aSnapIds[MaxSnapIds];
	// Most the snake game can grow it to, every id but the apple's
	static constexpr int MaxLength = MaxSnapIds - 1;
	// Live cells or text pixels past the body, each takes a wall id
	static constexpr int MaxExtras = MaxSnapIds - NormalLength;

	class CSnapData
	{
	public:
		// Cell this pixel sits in. Index 0 is the head, the rest is where the head has been
		vec2 m_GridPos;
		// Drives m_GridPos while teleporting, when every pixel moves on its own
		vec2 m_AnimPos;
		vec2 m_AnimVel;
	} m_aSnap[MaxLength];

	// Pixels that are drawn and collide, the rest keep trailing the path so growing reveals them
	int m_Length = NormalLength;
	// Length it grows back to a pixel per step, after a game left it short
	int m_GrowTo = NormalLength;
	// Picks a new length now and then while it isn't playing
	int m_ResizeTicks = 0;

	// Continuous head the steering runs on, the head cell chases it across the grid
	vec2 m_HeadPos = vec2(0.0f, 0.0f);
	vec2 m_Vel = vec2(0.0f, 0.0f);
	// Distance the continuous head has covered that the cells haven't stepped off yet
	float m_StepBudget = 0.0f;
	vec2 m_StepDir = vec2(0.0f, 0.0f);
	// Where the steering is headed, the path search aims for it when the body is in the way
	vec2 m_Goal = vec2(0.0f, 0.0f);

	bool m_HasCharacter = false;

	// Teleporting: the pixels blow apart where it was, then fly in and rebuild above the owner
	enum class EWarp
	{
		None,
		Explode,
		// Burst is over and the owner is dead, nothing is drawn until they're back
		Gone,
		Appear,
	};
	EWarp m_Warp = EWarp::None;
	int m_WarpTicks = 0;
	// Side the body trails off to as it comes in
	vec2 m_AppearTail = vec2(0.0f, 0.0f);
	// Owner position captured when appearing starts, so the spawn animation itself stays in place
	vec2 m_AppearOwnerPos = vec2(0.0f, 0.0f);
	// Cell the head comes in on
	vec2 m_AppearSpot = vec2(0.0f, 0.0f);
	// Let it run back to the owner after spawning instead of triggering the distance recovery warp
	bool m_SpawnCatchup = false;

	// Wanders between random spots once the owner has stood still for a while
	bool m_Idle = false;
	int m_StillTicks = 0;
	int m_MoveTicks = 0;
	// Spot the owner counts as still around, follows them once they leave it
	vec2 m_StillAnchor = vec2(0.0f, 0.0f);
	// Side of the owner it hovers and roams on, moved off of walls
	vec2 m_HomeShift = vec2(0.0f, 0.0f);
	// Relative to the owner, so it roams with them if they shift a little
	vec2 m_Waypoint = vec2(0.0f, 0.0f);
	int m_WaypointTick = 0;

	// Animations it picks after roaming idle for a while
	enum class EIdleAnim
	{
		None,
		Snake,
		Pong,
		Blaster,
		Life,
		Text,
		Stars,
		Tetris,
		Clock,
		Swarm,
		NUM,
	};
	EIdleAnim m_Anim = EIdleAnim::None;
	int m_RoamTicks = 0;
	int m_AnimAfterTicks = 0;
	// Never picks the same game twice in a row
	EIdleAnim m_LastAnim = EIdleAnim::None;

	// Every animation walks into a hidden area above the owner, plays, then blinks out
	enum class EAnimPhase
	{
		Enter,
		Intro,
		Play,
		Blink,
		// Cancelled, the pixels slide back together before it runs after the owner
		Gather,
	};
	EAnimPhase m_Phase = EAnimPhase::Enter;
	ivec2 m_AreaMin = ivec2(0, 0);
	ivec2 m_AreaSize = ivec2(0, 0);
	int m_AnimTicks = 0;

	// Snake
	int m_ApplesEaten = 0;
	bool m_HasApple = false;
	vec2 m_ApplePos = vec2(0.0f, 0.0f);
	// Lap it runs before the first apple, -1 until it is on the ring
	int m_RingIndex = -1;
	int m_RingSteps = 0;
	// Every step of the intro, the tail drops a pixel every few of them
	int m_IntroSteps = 0;

	// Pong: two paddles out of the body, left one is pixels 0-2, right one 3-5
	int m_aPaddleRow[2] = {0, 0};
	// Height the ball will cross each paddle at, and the row each one is heading for
	float m_aBallArrival[2] = {0.0f, 0.0f};
	int m_aPaddleWant[2] = {0, 0};
	int m_aWanderTick[2] = {0, 0};
	bool m_BallLive = false;
	vec2 m_BallPos = vec2(0.0f, 0.0f);
	vec2 m_BallVel = vec2(0.0f, 0.0f);
	int m_ServeTick = 0;
	int m_ServeSide = 0;
	int m_Hits = 0;
	int m_HitsToEnd = 0;

	// Wall pixels drawn past the body, one bit per slot: blaster bricks, spare life cells, text, stars
	unsigned m_Bricks = 0;
	// Text pixels laid down so far by the intro
	int m_BricksShown = 0;
	// Whether the ball was coming down last tick, the paddle re-aims the moment it turns
	bool m_BlasterIncoming = false;
	// Where each wall slot is drawn, leftovers slide into the middle from here once the game is over
	vec2 m_aBrickPos[MaxExtras];
	// Wall pixels burst along with the body when it teleports out of a game
	vec2 m_aBrickAnimPos[MaxExtras];
	vec2 m_aBrickAnimVel[MaxExtras];
	// Brick blaster's paddle crawls to the middle as a snake instead of sliding in a line
	bool m_GatherCrawl = false;

	// Game of life and tetris board. Live cells are drawn with the body first and wall ids past that
	static constexpr int BoardMaxCells = 128;
	bool m_aBoard[BoardMaxCells] = {};
	int m_LifeGen = 0;

	// Tetris: the falling piece is the first pixels of the body, the stack on the board takes wall ids
	int m_Piece = 0;
	int m_PieceRot = 0;
	ivec2 m_PiecePos = ivec2(0, 0);
	int m_TargetRot = 0;
	int m_TargetX = 0;
	int m_FallTicks = 0;
	// Full rows flashing before they clear, one bit per row
	unsigned m_ClearRows = 0;
	int m_ClearTicks = 0;
	int m_LinesCleared = 0;

	// Clock: server time as hours and minutes, the board slides between the two
	char m_aClockDigits[5] = {};

	// Swarm: circles a player close by as a snake, maybe its own owner
	int m_SwarmTarget = -1;
	float m_SwarmAngle = 0.0f;
	float m_SwarmSpin = 0.0f;
	int m_SwarmTicks = 0;

	// Pixel text: a little word or picture, the body takes the cells nearest the middle and wall ids
	// the rest, laid down one by one with m_BricksShown counting them
	static constexpr int MaxTextCells = NormalLength + MaxExtras;
	vec2 m_aTextCell[MaxTextCells];
	int m_TextCount = 0;

	// Screensaver: pixels stream around a board, the body draws the first ones and wall ids the rest
	enum class EStarMode
	{
		// Straight rays out of the middle that speed up toward the edges, like flying past the camera
		Rays,
		// The same, curving as they go, so the rays wind out into arms
		Pinwheel,
		// Steady pixels reflecting off the board edges
		Bounce,
		// Drops falling down the board, each at its own speed
		Rain,
		NUM,
	};
	static constexpr int StarCount = 16;
	vec2 m_aStarPos[StarCount];
	vec2 m_aStarDir[StarCount];
	// Pixels a tick for bounce and rain, a multiplier on the ramp for the rest
	float m_aStarSpeed[StarCount];
	int m_StarsLaunched = 0;
	EStarMode m_StarMode = EStarMode::Rays;
	// Never runs the same screensaver twice in a row
	EStarMode m_LastStarMode = EStarMode::NUM;
	// Rolled per run, so two goes at the same screensaver still differ
	int m_StarsWanted = StarCount;
	int m_StarLaunchTicks = 1;
	int m_StarPlayTicks = 0;
	float m_StarBaseSpeed = 0.0f;
	float m_StarAccel = 0.0f;
	// Degrees a pinwheel arm curves per tick, and how far rain slants off straight down
	float m_StarSpin = 0.0f;
	float m_StarDrift = 0.0f;

	// Cells and game boards of the other pets close by, collected every tick
	class CNearArea
	{
	public:
		ivec2 m_Min;
		ivec2 m_Size;
		// Head is in there already, so it may walk out
		bool m_Inside;
	};
	std::vector<ivec2> m_vNearCells;
	std::vector<CNearArea> m_vNearAreas;
	// Last tick the head moved, and until when it walks through other pets after getting stuck
	int m_LastStepTick = 0;
	int m_PassUntil = 0;
	void CollectNearPets(const vec2 &OwnerPos);
	bool Taken(const vec2 &Pos);
	bool InNearArea(const vec2 &Pos) const;
	bool AreaOverlaps() const;
	bool AreaClear() const;
	void PickAppearSpot(const vec2 &OwnerPos);

	int FreePoints(const vec2 &From, const vec2 &Size, int Cols, int Rows);
	vec2 ClearShift(const vec2 &OwnerPos, const vec2 &Min, const vec2 &Max, int Nudge);
	void UpdateHome(const vec2 &OwnerPos, bool Now = false);
	vec2 HoverTarget(const vec2 &OwnerPos);
	vec2 PickWaypoint(const vec2 &OwnerPos);
	void UpdateIdle(const vec2 &OwnerPos);
	void MoveHead(const vec2 &OwnerPos);

	void StartAnim(const vec2 &OwnerPos);
	void BeginAnim();
	void TickAnim(const vec2 &OwnerPos);
	void BeginGather();
	void StopAnim();
	bool InArea(const vec2 &Cell) const;
	vec2 AreaCenter() const;
	vec2 RingCell(int Index) const;
	void SpawnApple();
	bool SnakeStep(const vec2 &Cell);
	void EndAnim();
	void TickSnake();
	vec2 PaddleCell(int Side, int Index) const;
	float PaddleFace(int Side) const;
	void AimPaddle(int Side);
	void WanderPaddle(int Side, bool Incoming);
	void Serve();
	void TickPong();
	vec2 BrickCell(int Index) const;
	int BrickAt(const vec2 &Pos) const;
	float BlasterFace() const;
	bool BlasterStep(vec2 &Pos, vec2 &Vel, unsigned &Bricks) const;
	void AimBlaster();
	void Launch();
	void TickBlaster();
	vec2 BoardCell(int Index) const;
	void SeedLife();
	void StepLife();
	bool SyncLife();
	void TickLife();
	void SeedText();
	void TickText();
	void RollStars();
	vec2 RainCell(int Column) const;
	void LaunchStar(int Index);
	void MoveStar(int Index);
	void SyncStars();
	void TickStars();
	bool PieceFits(int Piece, int Rot, const ivec2 &Pos) const;
	void RollPiece();
	bool StartPiece();
	void PlanPiece();
	void LockPiece();
	void SyncTetris();
	void TickTetris();
	bool ClockPixel(int Col, int Row) const;
	int ClockCells(vec2 *pOut, int Max) const;
	void TickClock();
	int PickSwarmTarget();
	void TickSwarm(const vec2 &OwnerPos);
	void ResumeRoam(const vec2 &OwnerPos);
	void RollAnimTimer();
	bool Hidden() const;
	template<typename FTarget>
	bool SlideBody(int Count, FTarget &&Target, bool XFirst, int StepTicks);

	// Box around everything it draws, worked out once per tick on the first snap
	vec2 m_BoundsMin = vec2(0.0f, 0.0f);
	vec2 m_BoundsMax = vec2(0.0f, 0.0f);
	int m_BoundsTick = -1;
	void UpdateBounds();

	bool Occupied(const vec2 &Cell);
	int PathStep(const vec2 &Cell, const vec2 (&aDir)[4], bool AreaOnly = false);
	void StepHead(float Slack);
	void Advance(const vec2 &Cell);
	void Place(const vec2 &Head, const vec2 &TailStep);

	void StartWarp();
	void TickExplode();
	void StartAppear(const vec2 &OwnerPos);
	void TickWarp(const vec2 &OwnerPos);

	void Teleport(const vec2 &OwnerPos, const vec2 &Spot, const vec2 &TailStep = vec2(0.0f, 0.0f));

public:
	CPixelPet(CGameWorld *pGameWorld, int Owner, vec2 Pos);
	~CPixelPet() override;

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_FOXNET_COSMETICS_PIXEL_PET_H
