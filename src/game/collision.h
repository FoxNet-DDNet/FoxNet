/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_COLLISION_H
#define GAME_COLLISION_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <game/quad_data.h>

#include <map>
#include <vector>

class CTile;
class CLayers;
class CTeleTile;
class CSpeedupTile;
class CSwitchTile;
class CTuneTile;
class CDoorTile;

// <FoxNet
class CColQuadData : public CQuadData
{
public:
	int m_TileIndex;
};
// FoxNet>

enum
{
	CANTMOVE_LEFT = 1 << 0,
	CANTMOVE_RIGHT = 1 << 1,
	CANTMOVE_UP = 1 << 2,
	CANTMOVE_DOWN = 1 << 3,
};

vec2 ClampVel(int MoveRestriction, vec2 Vel);

typedef bool (*CALLBACK_SWITCHACTIVE)(unsigned char Number, void *pUser);
struct CAntibotMapData;

class CCollision
{
public:
	CCollision();
	~CCollision();

	void Init(CLayers *pLayers);
	void Unload();
	void FillAntibot(CAntibotMapData *pMapData) const;

	bool CheckPoint(float x, float y, int *pOutQuadId = nullptr) const { return IsSolid(round_to_int(x), round_to_int(y), pOutQuadId); }
	bool CheckPoint(vec2 Pos, int *pOutQuadId = nullptr) const { return CheckPoint(Pos.x, Pos.y, pOutQuadId); }
	int GetCollisionAt(float x, float y) const { return GetTile(round_to_int(x), round_to_int(y)); }
	int GetWidth() const { return m_Width; }
	int GetHeight() const { return m_Height; }
	int IntersectLine(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const;
	int IntersectLineTeleWeapon(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr = nullptr, int *pOutQuadId = nullptr) const;
	int IntersectLineTeleHook(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision, int *pTeleNr = nullptr, int *pOutQuadId = nullptr) const;
	void MovePoint(vec2 *pInoutPos, vec2 *pInoutVel, float Elasticity, int *pBounces) const;
	bool MoveBox(vec2 *pInoutPos, vec2 *pInoutVel, vec2 Size, vec2 Elasticity, bool *pGrounded = nullptr) const;
	bool TestBox(vec2 Pos, vec2 Size, int *pOutQuadId = nullptr) const;
	bool IsOnGround(vec2 Pos, float Size, int *pOutQuadId = nullptr) const;

	// DDRace
	void SetCollisionAt(float x, float y, int Index);
	void SetDoorCollisionAt(float x, float y, unsigned char Type, unsigned char Flags, unsigned char Number);
	void GetDoorTile(int Index, CDoorTile *pDoorTile) const;
	int GetFrontCollisionAt(float x, float y) const { return GetFrontTile(round_to_int(x), round_to_int(y)); }
	int IntersectNoLaser(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const;
	int IntersectNoLaserNoWalls(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const;
	int IntersectAir(vec2 Pos0, vec2 Pos1, vec2 *pOutCollision, vec2 *pOutBeforeCollision) const;
	int GetIndex(int x, int y) const;
	int GetIndex(vec2 PrevPos, vec2 Pos) const;
	int GetFrontIndex(int x, int y) const;

	int GetMoveRestrictions(CALLBACK_SWITCHACTIVE pfnSwitchActive, void *pUser, vec2 Pos, float Distance = 18.0f, int OverrideCenterTileIndex = -1) const;
	int GetMoveRestrictions(vec2 Pos, float Distance = 18.0f) const { return GetMoveRestrictions(nullptr, nullptr, Pos, Distance); }

	int GetTile(int x, int y) const;
	int GetFrontTile(int x, int y) const;
	int Entity(int x, int y, int Layer) const;
	int GetPureMapIndex(float x, float y) const;
	int GetPureMapIndex(vec2 Pos) const { return GetPureMapIndex(Pos.x, Pos.y); }
	std::vector<int> GetMapIndices(vec2 PrevPos, vec2 Pos, unsigned MaxIndices = 0) const;
	int GetMapIndex(vec2 Pos) const;
	bool TileExists(int Index) const;
	bool TileExistsNext(int Index) const;
	vec2 GetPos(int Index) const;
	int GetTileIndex(int Index) const;
	int GetFrontTileIndex(int Index) const;
	int GetTileFlags(int Index) const;
	int GetFrontTileFlags(int Index) const;
	int IsTeleport(int Index) const;
	int IsEvilTeleport(int Index) const;
	bool IsCheckTeleport(int Index) const;
	bool IsCheckEvilTeleport(int Index) const;
	int IsTeleportWeapon(int Index) const;
	int IsTeleportHook(int Index) const;
	int IsTeleCheckpoint(int Index) const;
	bool IsSpeedup(int Index) const;
	int IsTune(int Index) const;
	void GetSpeedup(int Index, vec2 *pDir, int *pForce, int *pMaxSpeed, int *pType) const;
	int GetSwitchType(int Index) const;
	int GetSwitchNumber(int Index) const;
	int GetSwitchDelay(int Index) const;

	int IsSolid(int x, int y, int *pOutQuadId = nullptr) const;
	bool IsThrough(int x, int y, int OffsetX, int OffsetY, vec2 Pos0, vec2 Pos1) const;
	bool IsHookBlocker(int x, int y, vec2 Pos0, vec2 Pos1) const;
	int IsWallJump(int Index) const;
	int IsNoLaser(int x, int y) const;
	int IsFrontNoLaser(int x, int y) const;

	int IsTimeCheckpoint(int Index) const;
	int IsFrontTimeCheckpoint(int Index) const;

	int MoverSpeed(int x, int y, vec2 *pSpeed) const;
	bool HasHookTeleIns() const;

	const CLayers *Layers() const { return m_pLayers; }
	const CTile *GameLayer() const { return m_pTiles; }
	const CTeleTile *TeleLayer() const { return m_pTele; }
	const CSpeedupTile *SpeedupLayer() const { return m_pSpeedup; }
	const CTile *FrontLayer() const { return m_pFront; }
	const CSwitchTile *SwitchLayer() const { return m_pSwitch; }
	const CTuneTile *TuneLayer() const { return m_pTune; }

	int m_HighestSwitchNumber;

	/**
	 * Index all teleporter types (in, out and checkpoints)
	 * as one consecutive list.
	 *
	 * @param Number is the teleporter number (one less than what is shown in game)
	 * @param Offset picks the n'th occurrence of that teleporter in the map
	 *
	 * @return The coordinates of the teleporter in the map
	 *         or (-1, -1) if not found
	 */
	vec2 TeleAllGet(int Number, size_t Offset);

	/**
	 * @param Number is the teleporter number (one less than what is shown in game)
	 * @return The amount of occurrences of that teleporter across all types (in, out, checkpoint)
	 */
	size_t TeleAllSize(int Number);

	const std::vector<vec2> &TeleIns(int Number) { return m_TeleIns[Number]; }
	const std::vector<vec2> &TeleOuts(int Number) { return m_TeleOuts[Number]; }
	const std::vector<vec2> &TeleCheckOuts(int Number) { return m_TeleCheckOuts[Number]; }
	const std::vector<vec2> &TeleOthers(int Number) { return m_TeleOthers[Number]; }

private:
	CLayers *m_pLayers;

	int m_Width;
	int m_Height;

	CTile *m_pTiles;
	CTeleTile *m_pTele;
	CSpeedupTile *m_pSpeedup;
	CTile *m_pFront;
	CSwitchTile *m_pSwitch;
	CTuneTile *m_pTune;
	CDoorTile *m_pDoor;

	// TILE_TELEIN
	std::map<int, std::vector<vec2>> m_TeleIns;
	// TILE_TELEOUT
	std::map<int, std::vector<vec2>> m_TeleOuts;
	// TILE_TELECHECKOUT
	std::map<int, std::vector<vec2>> m_TeleCheckOuts;
	// TILE_TELEINEVIL, TILE_TELECHECK, TILE_TELECHECKIN, TILE_TELECHECKINEVIL, TILE_TELEINHOOK
	std::map<int, std::vector<vec2>> m_TeleOthers;
	bool m_HasHookTeleIns;

	// <FoxNet
	bool m_HasSolidQuads = false;
	bool m_UseMovingTiles = false;
	// What the map itself has set sv_quad_solid_smooth to, or -1 to do what the server says
	int m_MapSmoothSolids = -1;
	std::vector<int> m_vAnimatedQuadIndices;
	std::vector<CColQuadData> m_vQuads;
	void UnloadQuads();

	bool HitsTiles(vec2 Pos, vec2 Size) const;
	int GetGroundQuadIdBefore(vec2 Pos, float Size) const;
	bool QuadWayOut(int QuadId, vec2 Pos, vec2 Size, vec2 *pOutPos, vec2 *pOutDirection) const;
	bool SlideOffQuad(int QuadId, vec2 From, float ToY, vec2 Size, vec2 *pOutPos) const;
	bool MoveBoxSmooth(vec2 *pInoutPos, vec2 *pInoutVel, vec2 Size, vec2 Elasticity, bool *pGrounded) const;

	static constexpr int ms_QuadGridMaxCells = 1 << 16;
	static constexpr float ms_QuadGridMinCellSize = 128.0f;
	vec2 m_QuadsAabbMin = vec2(0.0f, 0.0f);
	vec2 m_QuadsAabbMax = vec2(0.0f, 0.0f);
	float m_QuadGridCellSize = ms_QuadGridMinCellSize;
	int m_QuadGridWidth = 0;
	int m_QuadGridHeight = 0;
	std::vector<int> m_vQuadGridStart; // start offset into m_vQuadGridIndices per cell, plus a final end
	std::vector<int> m_vQuadGridIndices;
	std::vector<int> m_vQuadGridFill; // scratch for the rebuild, kept to kill a per tick allocation
	bool m_QuadGridValid = false;
	void RebuildQuadGrid();

public:
	bool SmoothSolids() const;
	void SetMapSmoothSolids(int Smooth) { m_MapSmoothSolids = Smooth; }
	const std::vector<CColQuadData> &Quads() const { return m_vQuads; }
	bool HasAnimatedQuads() const { return !m_vAnimatedQuadIndices.empty(); }

	const CColQuadData *Quad(int QuadId) const;
	int GetQuadIdAt(vec2 Pos) const;
	// The lowest-indexed quad the whole of this box reaches, not only its four corners
	int GetQuadIdOverlapping(vec2 Pos, vec2 Size) const;

	int GetGroundQuadIdAt(vec2 Pos, float Size) const;
	/*
	 * For sv_quad_solid_smooth, see quad_solids.cpp: where a box is after the quads have moved it
	 * along and out of their way. The rest is the part of the movement that is not a whole unit yet,
	 * the carry is the speed to keep once no quad moves the box anymore.
	 */
	vec2 RideQuads(vec2 Pos, vec2 Size, vec2 *pRest, vec2 *pCarry, bool *pCarried) const;
	// Indices of the quads whose bounds reach this box, replacing whatever vOut held
	void QueryQuads(vec2 Min, vec2 Max, std::vector<int> &vOut) const;

	void AddQuad(CQuadData &QuadData, int TileIndex);
	void UpdateQuads(bool UseMovingTiles, double Time);
	bool GetQuadBounceDir(int QuadId, vec2 From, vec2 CollisionPos, vec2 Dir, vec2 *pOutDir) const;
	// FoxNet>
};

void ThroughOffset(vec2 Pos0, vec2 Pos1, int *pOffsetX, int *pOffsetY);
#endif
