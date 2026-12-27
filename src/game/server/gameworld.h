/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_SERVER_GAMEWORLD_H
#define GAME_SERVER_GAMEWORLD_H

#include "save.h"

#include <game/gamecore.h>

#include <cmath>
#include <vector>

class CCollision;
class CEntity;
class CCharacter;

/*
	Class: Game World
		Tracks all entities in the game. Propagates tick and
		snap calls to all entities.
*/
class CGameWorld
{
public:
	enum
	{
		ENTTYPE_PROJECTILE = 0,
		ENTTYPE_LASER,
		ENTTYPE_PICKUP,
		ENTTYPE_FLAG,
		ENTTYPE_CHARACTER,

		// <FoxNet
		ENTTYPE_ABILITY_IND,
		ENTTYPE_CUSTOM_LASER,
		ENTTYPE_DOT_TRAIL,
		ENTTYPE_EPIC_CIRCLE,
		ENTTYPE_FIREWORK,
		ENTTYPE_FLYINGPOINT,
		ENTTYPE_HEAD_ITEM,
		ENTTYPE_SPAWN_SOLO_INDICATOR,
		ENTTYPE_HEART_HAT,
		ENTTYPE_HALO,
		ENTTYPE_LASERDEATH,
		ENTTYPE_LISSAJOUS,
		ENTTYPE_LOVELY,
		ENTTYPE_PICKUPPET,
		ENTTYPE_ROTATING_BALL,
		ENTTYPE_STAFF_IND,
		ENTTYPE_TESSERACT,
		ENTTYPE_PIXEL_PET,

		ENTTYPE_CUSTOM_PROJECTILE,
		ENTTYPE_GUN_PROJECTILE,
		ENTTYPE_HIDENSEEK_PROJECTILE,
		ENTTYPE_LIGHTSABER,
		ENTTYPE_PICKUPDROP,
		ENTTYPE_PORTALS,
		ENTTYPE_WORM,
		// FoxNet>
		NUM_ENTTYPES
	};

	class CEntityIterator
	{
		friend CGameWorld;

		CGameWorld *m_pWorld;
		CEntity *m_pNext = nullptr;
		bool m_AllowEntityRemoval = false;

	public:
		CEntityIterator(CGameWorld *pWorld, CEntity *pFirstEntity);
		CEntityIterator(CGameWorld *pWorld, int EntityType);
		~CEntityIterator();
		void AllowEntityRemoval();
		CEntity *Next();
	};

private:
	void Reset();
	void RemoveEntities();

	std::vector<CEntityIterator *> m_vpEntityIterators;
	CEntity *m_apFirstEntityTypes[NUM_ENTTYPES];

	/*
		Spatial hash over characters, used by FindCharacters.

		A hash keyed on cell coordinates avoids needing map bounds, which matters
		because Collision() is per multi-map and there is no single world extent.
		Storage is fixed-size: there can never be more than MAX_CLIENTS characters,
		so the index never allocates.

		It is rebuilt lazily on the first query of a tick, and invalidated whenever a
		character enters or leaves the world, so it cannot outlive its entries.
	*/
	enum
	{
		CHARACTER_GRID_CELL_SIZE = 128,
		CHARACTER_GRID_BUCKETS = 256, // power of two, masked
	};
	struct SCharacterGridEntry
	{
		CEntity *m_pEnt;
		int m_CellX;
		int m_CellY;
	};
	int m_CharacterGridTick = -1;
	float m_CharacterGridMaxRadius = 0.0f;
	int m_aCharacterGridStart[CHARACTER_GRID_BUCKETS + 1] = {};
	SCharacterGridEntry m_aCharacterGridEntries[MAX_CLIENTS] = {};

	static int CharacterGridCell(float Coord) { return (int)std::floor(Coord / (float)CHARACTER_GRID_CELL_SIZE); }
	static unsigned CharacterGridBucket(int CellX, int CellY)
	{
		return (unsigned)((CellX * 73856093) ^ (CellY * 19349663)) & (CHARACTER_GRID_BUCKETS - 1);
	}
	void RebuildCharacterGrid();

	class CGameContext *m_pGameServer;
	class CConfig *m_pConfig;
	class IServer *m_pServer;

public:
	class CGameContext *GameServer() { return m_pGameServer; }
	const class CGameContext *GameServer() const { return m_pGameServer; } // FoxNet
	class CConfig *Config() { return m_pConfig; }
	class IServer *Server() { return m_pServer; }

	bool m_ResetRequested;
	bool m_Paused;
	CWorldCore m_Core;

	CGameWorld();
	~CGameWorld();

	void SetGameServer(CGameContext *pGameServer);
	void InitSwitchers(int HighestSwitchNumber, int MultiMapIdx);

	/*
		Function: FindEntities
			Finds entities close to a position and returns them in a list.

		Arguments:
			Pos - Position.
			Radius - How close the entities have to be.
			ppEnts - Pointer to a list that should be filled with the pointers
				to the entities.
			Max - Number of entities that fits into the ents array.
			Type - Type of the entities to find.

		Returns:
			Number of entities found and added to the ents array.
	*/
	int FindEntities(vec2 Pos, float Radius, CEntity **ppEnts, int Max, int Type, int MultiMapIdx);

	/*
		Function: FindCharacters
			Same contract as FindEntities for ENTTYPE_CHARACTER, but answered from a
			spatial index instead of scanning every character.

			Intended for callers that run per-entity every tick and would otherwise be
			O(entities * characters). Characters tick before every entity type that uses
			this (ENTTYPE_CHARACTER sorts first), so the index is built from final
			positions and returns exactly what FindEntities would.
	*/
	int FindCharacters(vec2 Pos, float Radius, CEntity **ppEnts, int Max, int MultiMapIdx);

	/**
	 * Finds the CCharacter that intersects the line.
	 *
	 * @see IntersectEntity
	 *
	 * @param Pos0 Start position
	 * @param Pos1 End position
	 * @param Radius How far from the line the @link CCharacter @endlink is allowed to be
	 * @param NewPos Intersection position
	 * @param pNotThis Character to ignore intersecting with
	 * @param CollideWith Only find entities that can collide with that Client Id (pass -1 to ignore this check)
	 * @param pThisOnly Only search this specific character and ignore all others
	 *
	 * @return Pointer to the closest hit or `nullptr` if there is no intersection.
	 */
	CCharacter *IntersectCharacter(vec2 Pos0, vec2 Pos1, float Radius, vec2 &NewPos, const CCharacter *pNotThis = nullptr, int CollideWith = -1, const CCharacter *pThisOnly = nullptr);

	/**
	 * Finds the CEntity that intersects the line.
	 *
	 * @see IntersectCharacter
	 *
	 * @param Pos0 Start position
	 * @param Pos1 End position
	 * @param Radius How far from the line the @link CEntity @endlink is allowed to be
	 * @param Type Type of the entity to intersect
	 * @param NewPos Intersection position
	 * @param pNotThis Entity to ignore intersecting with
	 * @param CollideWith Only find entities that can collide with that Client Id (pass -1 to ignore this check)
	 * @param pThisOnly Only search this specific entity and ignore all others
	 *
	 * @return Pointer to the closest hit or `nullptr` if there is no intersection.
	 */
	CEntity *IntersectEntity(vec2 Pos0, vec2 Pos1, float Radius, int Type, vec2 &NewPos, const CEntity *pNotThis = nullptr, int CollideWith = -1, const CEntity *pThisOnly = nullptr);

	/*
		Function: ClosestCharacter
			Finds the closest CCharacter to a specific point.

		Arguments:
			Pos - The center position.
			Radius - How far off the CCharacter is allowed to be
			pNotThis - Entity to ignore

		Returns:
			Returns a pointer to the closest CCharacter or nullptr if no CCharacter is close enough.
	*/
	CCharacter *ClosestCharacter(vec2 Pos, float Radius, const CEntity *pNotThis);

	/*
		Function: InsertEntity
			Adds an entity to the world.

		Arguments:
			pEntity - Entity to add
	*/
	void InsertEntity(CEntity *pEntity);

	/*
		Function: RemoveEntity
			Removes an entity from the world.

		Arguments:
			pEntity - Entity to remove
	*/
	void RemoveEntity(CEntity *pEntity);

	void RemoveEntitiesFromPlayer(int PlayerId);
	void RemoveEntitiesFromPlayers(int PlayerIds[], int NumPlayers);

	/*
		Function: Snap
			Calls Snap on all the entities in the world to create
			the snapshot.

		Arguments:
			SnappingClient - ID of the client which snapshot
			is being created.
	*/
	void Snap(int SnappingClient);

	/*
		Function: Tick
			Calls Tick on all the entities in the world to progress
			the world to the next tick.
	*/
	void Tick();

	/*
		Function: SwapClients
			Calls SwapClients on all the entities in the world to ensure that /swap
			command is handled safely.
	*/
	void SwapClients(int Client1, int Client2);

	/*
		Function: BlocksSave
			Checks if any entity would block /save
	*/
	ESaveResult BlocksSave(int ClientId);

	// DDRace
	void ReleaseHooked(int ClientId);

	/*
		Function: IntersectedCharacters
			Finds all CCharacters that intersect the line.

		Arguments:
			Pos0 - Start position
			Pos1 - End position
			Radius - How for from the line the CCharacter is allowed to be.
			pNotThis - Entity to ignore intersecting with

		Returns:
			Returns list with all Characters on line.
	*/
	std::vector<CCharacter *> IntersectedCharacters(vec2 Pos0, vec2 Pos1, float Radius, const CEntity *pNotThis = nullptr);

	// <FoxNet
	CTuningParams *TuningList(size_t MultiMapIdx);
	CTuningParams *GetTuning(size_t MultiMapIdx, int i);
	const CTuningParams *TuningList(size_t MultiMapIdx) const;
	const CTuningParams *GetTuning(size_t MultiMapIdx, int i) const;

	void RemoveEntities(int Type);
	std::vector<CEntity *> FindEntitiesWithOwner(int Type, int Owner) const;
	std::vector<CEntity *> EntitiesOfType(int Type, const CEntity *pNotThis = nullptr) const;
	CEntity *FindEntityOnMap(int Type, int MapIdx, const CEntity *pNotThis = nullptr);
	void DestroyEntitiesOfMap(int MultiMapIdx);

	// FoxNet>
};

#endif
