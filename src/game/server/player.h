/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_SERVER_PLAYER_H
#define GAME_SERVER_PLAYER_H

#include "teeinfo.h"

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/alloc.h>
#include <game/server/save.h>

// <FoxNet
#include "foxnet/entities/pickupdrop.h"

#include <game/server/foxnet/components/shop.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class CAccountSession;

class CHeadItem;
// FoxNet>

class CCharacter;
class CGameContext;
class IServer;
struct CVoteOptionServer;
struct CNetObj_PlayerInput;
struct CScorePlayerResult;

// <FoxNet
constexpr int LootBoxOpeningTicks = SERVER_TICK_SPEED * 6;
constexpr int DefaultMapIndex = 0;

enum class EAbility
{
	None = 0,
	Telekinesis,
	Firework,
	Meteor,
	NUM
};

enum class EVoteAction
{
	No = -1,
	None = 0,
	Yes = 1,
};

enum HookTypes
{
	HOOKTYPE_NORMAL = 0,
	HOOKTYPE_BLOODY,
	HOOKTYPE_RAINBOW,
	NUM_HOOKTYPES
};

enum Indicators
{
	INDTYPE_NONE = 0,
	INDTYPE_CLOCKWISE,
	INDTYPE_COUNTERWISE,
	INDTYPE_INWARD,
	INDTYPE_OUTWARD,
	INDTYPE_LINE,
	INDTYPE_CRISSCROSS,
	NUM_INDTYPES
};

enum class EDeathEffect
{
	None = 0,
	HammerHit,
	Explosion,
	DamageInd,
	Laser,
	Meteor,
	COUNT
};

enum ETrailTypes
{
	TRAILTYPE_NONE = 0,
	TRAILTYPE_STAR,
	TRAILTYPE_DOT,
	NUM_TRAILTYPES
};

enum class EGunType
{
	None = 0,
	Heart,
	Mixed,
	Laser,
	Snowflake,
	Intertwine,
	Sway,
	Control,
	Spooky,
	Cube,
	Randomizer, // This should always be the last gun type
	COUNT
};

enum class EHatType
{
	None = 0,
	Hammer,
	Gun,
	Shotgun,
	Grenade,
	Laser,
	Ninja,
	Party,
	Tophat,
	Antennae,
	COUNT
};

enum class EPetType
{
	None = 0,
	Pixel,
	Pickup,
	COUNT
};

enum class ENameEffect
{
	None = 0,
	SpaceShift,
	CaseShift,
	SpaceCaseShift, // combination of both
};

class CCosmetics
{
public:
	bool m_EpicCircle = false;
	bool m_Lovely = false;
	bool m_RotatingBall = false;
	bool m_Sparkle = false;
	int m_HookPower = 0;
	bool m_Bloody = false;
	bool m_InverseAim = false;

	EDeathEffect m_DeathEffect = EDeathEffect::None;
	int m_DamageIndType = 0;

	// Guns
	bool m_GunAutoFire = false;

	int m_EmoticonGun = 0;
	bool m_ConfettiGun = false;
	bool m_PhaseGun = false;

	EGunType m_GunType = EGunType::None;

	// Trails
	int m_Trail = 0;

	// Hats
	bool m_HeartHat = false;
	EHatType m_HatType = EHatType::None;

	// Rainbow
	bool m_RainbowFeet = false;
	bool m_RainbowBody = false;
	int m_RainbowSpeed = 2; // Default speed

	bool m_StrongBloody = false;
	bool m_StaffInd = false;
	bool m_Lissajous = false;
	bool m_Halo = false;
	bool m_Tesseract = false;

	EPetType m_PetType = EPetType::None;

	ENameEffect m_NameEffect = ENameEffect::None;

	void Reset() { *this = CCosmetics(); }
};

class CInventoryEntry
{
public:
	int m_Quantity = 0;
	int m_Value = 0;
	int64_t m_AcquiredAt = 0;
	int64_t m_ExpiresAt = ForeverDays;

	bool operator==(const CInventoryEntry &Other) const
	{
		return m_Quantity == Other.m_Quantity &&
		       m_Value == Other.m_Value &&
		       m_AcquiredAt == Other.m_AcquiredAt &&
		       m_ExpiresAt == Other.m_ExpiresAt;
	}
	bool operator!=(const CInventoryEntry &Other) const
	{
		return !(*this == Other);
	}
};

class CInventory
{
public:
	std::unordered_map<std::string, CInventoryEntry> m_Map;
	CCosmetics m_Cosmetics;

	bool Has(const std::string &Name) const
	{
		return m_Map.contains(Name);
	}

	bool Owns(const char *pName) const
	{
		auto It = m_Map.find(std::string(pName));
		return It != m_Map.end() && It->second.m_Quantity > 0;
	}

	CInventoryEntry &Entry(const std::string &Name) { return m_Map[Name]; }
	void SetQuantity(const char *pName, int Quantity) { Entry(pName).m_Quantity = Quantity; }
	void SetValue(const char *pName, int Equipped) { Entry(pName).m_Value = Equipped; }
	void SetAcquiredAt(const char *pName, int64_t AcquiredAt) { Entry(pName).m_AcquiredAt = AcquiredAt; }
	void SetExpiresAt(const char *pName, int64_t ExpiredAt) { Entry(pName).m_ExpiresAt = ExpiredAt; }
	void AddToExpiry(const char *pName, int64_t Delta) { Entry(pName).m_ExpiresAt += Delta; }

	void Reset()
	{
		m_Map.clear();
		m_Cosmetics.Reset();
	}
};
// FoxNet>

// player object
class CPlayer
{
	MACRO_ALLOC_POOL_ID()

public:
	CPlayer(CGameContext *pGameServer, uint32_t UniqueClientId, int ClientId, int Team);
	~CPlayer();

	void Reset();

	void TryRespawn();

	// mark respawning, with weak hook if WeakHook is true and strong otherwise
	void Respawn(bool WeakHook = false);
	CCharacter *ForceSpawn(vec2 Pos); // required for loading savegames
	void SetTeam(int Team, bool DoChatMsg = true);
	int GetTeam() const { return m_Team; }
	int GetCid() const { return m_ClientId; }
	uint32_t GetUniqueCid() const { return m_UniqueClientId; }
	int GetClientVersion() const;
	bool SetTimerType(int TimerType);

	void Tick();
	void PostTick();

	// will be called after all Tick and PostTick calls from other players
	void PostPostTick();
	void Snap(int SnappingClient);
	void FakeSnap();
	void SendConnect(int FakeId, int ClientId);
	void SendDisconnect(int FakeId);
	int m_aStrongWeakId[LEGACY_MAX_CLIENTS];

	void OnDirectInput(const CNetObj_PlayerInput *pNewInput);
	void OnPredictedInput(const CNetObj_PlayerInput *pNewInput);
	void OnPredictedEarlyInput(const CNetObj_PlayerInput *pNewInput);
	void OnDisconnect();

	void KillCharacter(int Weapon = WEAPON_GAME, bool SendKillMsg = true);
	CCharacter *GetCharacter();
	const CCharacter *GetCharacter() const;

	void SpectatePlayerName(const char *pName);

	//---------------------------------------------------------
	// this is used for snapping so we know how we can clip the view for the player
	vec2 m_ViewPos;
	int m_TuneZone;
	int m_TuneZoneOld;

	// states if the client is chatting, accessing a menu etc.
	int m_PlayerFlags;
	// <FoxNet
	int m_PrevPlayerFlags;
	int m_ScoreboardOpenTick = -1;
	bool m_ScoreboardFlagReliable = false; // some custom clients always send the scoreboard flag
	// FoxNet>

	// used for snapping to just update latency if the scoreboard is active
	int m_aCurLatency[MAX_CLIENTS];

	int m_SentSnaps = 0;

	int SpectatorId() const { return m_SpectatorId; }
	void SetSpectatorId(int Id);

	bool m_IsReady;

	//
	int m_Vote;
	int m_VotePos;
	//
	int m_LastVoteCall;
	int m_LastVoteTry;
	int m_LastChat;
	int m_LastSetTeam;
	int m_LastSetSpectatorMode;
	int m_LastChangeInfo;
	int m_LastEmote;
	int m_LastEmoteGlobal;
	int m_LastKill;
	int m_aLastCommands[4];
	int m_LastCommandPos;
	int m_LastWhisperTo;
	int m_LastInvited;

	const CTeeInfo &TeeInfos() const { return m_TeeInfos; }
	void SetTeeInfos(const CTeeInfo &TeeInfos);
	// Sets the 0.6 tee infos, deriving the 0.7 skin parts from them unless the client is 0.7
	void SetTeeInfos(const char *pSkinName, bool UseCustomColor, int ColorBody, int ColorFeet);
	// The viewer-independent part of the snapped client info is cached and only rebuilt
	// once the name, clan, country or tee infos have changed. Snap() copies it before
	// applying FoxNet's per-viewer overrides.
	void InvalidateClientInfo() { m_ClientInfoValid = false; }

	int m_DieTick;
	int m_PreviousDieTick;
	int m_JoinTick;
	int64_t m_ActiveTicks = 0; // FoxNet
	int m_LastActionTick;
	int m_TeamChangeTick;

	// network latency calculations
	struct
	{
		int m_Accum;
		int m_AccumMin;
		int m_AccumMax;
		int m_Avg;
		int m_Min;
		int m_Max;
	} m_Latency;

private:
	CTeeInfo m_TeeInfos;
	CNetObj_ClientInfo m_ClientInfo = {};
	bool m_ClientInfoValid = false;

	const uint32_t m_UniqueClientId;
	CCharacter *m_pCharacter;
	int m_NumInputs;
	CGameContext *m_pGameServer;

	CGameContext *GameServer() const { return m_pGameServer; }
	IServer *Server() const;

	//
	bool m_Spawning;
	bool m_WeakHookSpawn;
	int m_ClientId;
	int m_Team;

	// used for spectator mode
	int m_SpectatorId;

	int m_Paused;
	int64_t m_ForcePauseTime;
	int64_t m_LastPause;
	bool m_Afk;

	int m_DefEmote;
	int m_OverrideEmote;
	int m_OverrideEmoteReset;
	bool m_Halloween;

public:
	enum
	{
		PAUSE_NONE = 0,
		PAUSE_PAUSED,
		PAUSE_SPEC
	};

	enum
	{
		TIMERTYPE_DEFAULT = -1,
		TIMERTYPE_GAMETIMER,
		TIMERTYPE_BROADCAST,
		TIMERTYPE_GAMETIMER_AND_BROADCAST,
		TIMERTYPE_SIXUP,
		TIMERTYPE_NONE,
	};

	bool m_DND;
	bool m_Whispers;
	int64_t m_FirstVoteTick;
	int64_t m_FirstKickVoteTick; // FoxNet
	char m_aTimeoutCode[64];

	void ProcessPause();
	int Pause(int State, bool Force);
	int ForcePause(int Time);
	int IsPaused() const;
	bool CanSpec() const;

	bool IsPlaying() const;
	int64_t m_LastKickVote;
	std::optional<int64_t> m_LastDDRaceTeamChange;
	int m_ShowOthers;
	bool m_ShowAll;
	bool m_EnableSpectatorCount;
	vec2 m_ShowDistance;
	bool m_SpecTeam;
	bool m_NinjaJetpack;

	// camera info is used sparingly for converting aim target to absolute world coordinates
	class CCameraInfo
	{
		friend class CPlayer;
		bool m_HasCameraInfo;
		float m_Zoom;
		int m_Deadzone;
		int m_FollowFactor;

	public:
		vec2 ConvertTargetToWorld(vec2 Position, vec2 Target) const;
		void Write(const CNetMsg_Cl_CameraInfo *pMsg);
		void Reset();
		// <FoxNet
		float GetZoom() const { return m_Zoom; }
		// FoxNet>

	} m_CameraInfo;

	// effective radius for network clipping, updated every tick since it depends on the dynamic camera offset
	vec2 m_NetworkClipRadius;
	void UpdateNetworkClipRadius();

	int m_ChatScore;

	bool m_Moderating;

	void UpdatePlaytime();
	void AfkTimer();
	void SetAfk(bool Afk);
	void SetInitialAfk(bool Afk);
	bool IsAfk() const { return m_Afk; }
	bool IsRecentlyActive() const; // FoxNet

	int64_t m_LastPlaytime;
	int64_t m_LastEyeEmote;
	int64_t m_LastBroadcast;
	bool m_LastBroadcastImportance;

	CNetObj_PlayerInput *m_pLastTarget;
	bool m_LastTargetInit;

	bool m_EyeEmoteEnabled;
	int m_TimerType;

	// Tick at which to kick the client if it still hasn't identified as a DDNet-based client
	int m_DDNetVersionKickTick;

	int GetDefaultEmote() const;
	void OverrideDefaultEmote(int Emote, int Tick);
	bool CanOverrideDefaultEmote() const;

	bool m_FirstPacket;
	int64_t m_LastSqlQuery;
	void ProcessScoreResult(CScorePlayerResult &Result);
	std::shared_ptr<CScorePlayerResult> m_ScoreQueryResult;
	std::shared_ptr<CScorePlayerResult> m_ScoreFinishResult;
	bool m_NotEligibleForFinish;
	int64_t m_EligibleForFinishCheck;
	bool m_VotedForPractice;
	int m_SwapTargetsClientId; // Client Id of the swap target for the given player
	bool m_BirthdayAnnounced;

	int m_RescueMode;

	CSaveTee m_LastTeleTee;
	std::optional<CSaveTee> m_LastDeath;

	// <FoxNet
	void FoxNetPreTick();

private:
	void FoxNetReset();
	void OverrideName(int SnappingClient, CNetObj_ClientInfo &ClientInfo);
	void UpdateScoreboardState();
	bool ScoreboardOpen() const { return m_ScoreboardFlagReliable && m_ScoreboardOpenTick >= 0; }

	// The client takes the name from its current snap, so the real one has to arrive before the message
	struct CDelayedChat
	{
		int m_Mode;
		int m_ClientId;
		int m_TargetId;
		int m_NamedId;
		int m_Flags;
		int m_Tick;
		bool m_Sent;
		std::string m_Text;
	};
	std::vector<CDelayedChat> m_vDelayedChats;
	bool HasDelayedChat(int NamedId) const;
	void SendDelayedChat(CDelayedChat &Chat);
	void DelayedChatTick();

	int m_RainbowColor = 0;
	void OverrideSnap(int SnappingClient, CNetObj_ClientInfo &ClientInfo);
	void RainbowSnap(int SnappingClient, CNetObj_ClientInfo &ClientInfo);
	void RainbowTick();

	void FoxNetTick();

	void LootBoxTick();

	class CLootBoxData
	{
	public:
		CLootBoxData() = default;

		const CItemConfig *m_pGotItem = nullptr;
		const CItemConfig *m_pLootBox = nullptr;
		int m_Days = 0;

		int m_Ticks = -1;

	} m_LootBoxData;

	bool OpenLootCase(const CItemConfig &CaseCfg);

	bool HasImportantBroadcast() const;

public:
	// Returns false if the message can be sent right away
	bool DelayCaptainChat(int Mode, int ClientId, int TargetId, const char *pText, int Flags);
	void FlushDelayedChats(int ClientId);

	void ExpireItems();
	void ForceStopLootBoxOpening() { m_LootBoxData.m_Ticks = -1; }
	bool OpeningLootBox() const { return m_LootBoxData.m_Ticks > 0; }

	// Rate limits motds so walking through several areas cannot spam one player
	int64_t m_LastMotd = 0;

	int64_t m_LastReport = 0;
	int64_t m_LastGetWeapons = 0;

	bool CanReport();

	int64_t m_Wager = -1;

	bool m_WeaponIndicator = true;

	int m_AccLoginAttempts;
	int m_AccRegisters;
	bool m_LoginPending;

	CAccountSession *Acc();
	CInventory *Inv();
	CCosmetics *Cosmetics();

	// Whether the zone this player is in hides every cosmetic from them
	bool CosmeticsHidden() const;
	bool ShowsCosmetic(EItemType Type, int Owner);

	bool m_Invisible = false;
	bool m_Vanish = false;
	int m_ExtraPing = 0;
	bool m_IgnoreGamelayer = false;
	bool m_TelekinesisImmunity = false;
	bool m_IncludeServerInfo;

	bool m_Obfuscated = false;
	bool m_SpiderHook = false;
	bool m_Spazzing = false;

	bool CanUseMoney();

	void GivePlaytime(int64_t Amount);
	void GiveXP(int64_t Amount, const char *pMessage = "", bool Multiplier = true);
	bool CheckLevelUp(bool Silent = false);

	// Distracting money text is hidden for players who opted out
	void GiveMoney(int64_t Amount, bool Multiplier = true, bool Silent = false, bool Distracting = true);
	// Clamps at zero and always succeeds, so it is for penalties and
	// corrections only. A purchase or a bet must use TrySpendMoney, which lets
	// the database refuse it instead of handing something over unpaid.
	void TakeMoney(int64_t Amount, bool Silent = false) { GiveMoney(-Amount, false, Silent); }

	void PayMoney(CPlayer *pReceiver, int64_t Amount);
	// Spends only if the database still holds the funds. Cb(true) means the
	// money is gone and whatever it paid for may be handed over; Cb runs only
	// while this client is still logged into the same account.
	void TrySpendMoney(int64_t Amount, std::function<void(bool Ok)> &&Cb);

	int64_t GetDiscountedPrice(int64_t Price);

	bool OwnsItem(const char *pItemName);
	bool OwnsItem(EItemId ItemId);

	void UnequipExclusiveGroup(EExclusiveGroup Group, const CItemConfig *pExcept);
	bool UseItem(const char *pName, int OverrideValue, bool Force = false);
	bool UseItem(const CItemConfig *pCfg, int OverrideValue, bool Force = false);

	bool ReachedItemLimit(const CItemConfig *pCfg);

	bool ItemEnabled(const char *pItemName);

	void HookPower(int Extra);
	void SetEmoticonGun(int EmoteType);
	void SetIgnoreGameLayer(bool Active);
	void SetObfuscated(bool Active);
	void SetInvisible(bool Active);
	void SetTelekinesisImmunity(bool Active);

	EAbility m_Ability = EAbility::None;
	void SetAbility(EAbility Type);

	// Player Settings
	// void SetHideCosmetics(bool Active);
	void SetHidePowerUps(bool Active);
	void SetHideDistractingEffects(bool Active);
	void SetUseSpawnSolo(bool Active);

	// Death Effect
	void SetDeathEffect(EDeathEffect Type);

	void SetHeartHat(bool Active);
	void SetHatType(EHatType Type);
	void SetPetType(EPetType Type);

	void SetStaffInd(bool Active);
	void SetLissajous(bool Active);
	void SetHalo(bool Active);
	void SetTesseract(bool Active);

	void SetRainbowBody(bool Active);
	void SetRainbowFeet(bool Active);
	void SetSparkle(bool Active);
	void SetInverseAim(bool Active);
	void SetLovely(bool Active);
	void SetRotatingBall(bool Active);
	void SetEpicCircle(bool Active);
	void SetBloody(bool Active);
	void SetStrongBloody(bool Active);

	// Trails
	void SetTrail(int Type);

	// Gun effects
	void SetConfettiGun(bool Active);
	void SetPhaseGun(bool Active);
	void SetDamageIndType(int Type);
	void SetGunType(EGunType Type);

	void DisableAllCosmetics();
	// old entity lingers until its next tick when a cosmetic is toggled off and on in one tick
	bool HasCosmeticEntity(int Type);

	std::vector<CPickupDrop *> m_vPickupDrops;

	class CBroadcastData
	{
	public:
		char m_aMessage[1024];
		int64_t m_Time;
	} m_BroadcastData;

	int NumDDraceHudRows();
	void SendBroadcast(const char *pText);

	void SendBroadcastHud(const std::vector<std::string> &Messages, int Offset = -1);
	void ClearBroadcast() { SendBroadcast(""); }

	void SendChat(const char *pMsg);
	[[gnu::format(printf, 2, 3)]] void SendChatFmt(const char *pFmt, ...);

	float m_PredMargin;
	void Repredict(int PredMargin) { m_PredMargin = PredMargin / 10.0; }
	float GetClientPred() const;

	int GetSubPage();
	int GetPage();
	void SetPage(int Page);
	void SetSubPage(int SubPage);

	float StatMultiplier();

	// Default loaded map Idx = -1

	bool SendToMap(int Idx);
	int m_MultiMapIndex = DefaultMapIndex;
	int MultiMapIdx() const { return m_MultiMapIndex; }

	std::vector<std::string> m_vReceivedConditionals; // conditional chat commands

	bool m_SupportsCosmeticSnaps;

	int GetShowOthers();

	std::optional<int64_t> m_LastAutoLoginAttempt;
	bool m_RetryAutoLogin = false;

	// Telekinesis
	void HandleTelekinesis();
	void DoTelekinesis();
	bool m_GrabbedWhileSpec = false;
	int m_TelekinesisId = -1; // Should be a CEntity so PickupDrops can be telekinesised

	int m_VoteActionDelay;
	void VoteAction(EVoteAction Action);

	vec2 GetCursorPos(bool UseSpecPosIfPaused = false);

	int64_t m_LastSoloTeamWarning = -1;

private:
	mutable int m_CachedShowOthers = -1;
	mutable int m_ShowOthersCacheTick = -1;
	// FoxNet>
};
#endif
