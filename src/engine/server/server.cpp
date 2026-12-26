/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "server.h"

#include "databases/connection.h"
#include "databases/connection_pool.h"
#include "register.h"
#include "run_demo_recorder.h"
#include "webhook_format.h"

#include <game/server/foxnet/integration/antibob.h>

#include <base/bytes.h>
#include <base/fs.h>
#include <base/io.h>
#include <base/logger.h>
#include <base/secure.h>
#include <base/system.h>

#include <engine/config.h>
#include <engine/console.h>
#include <engine/engine.h>
#include <engine/http.h>
#include <engine/map.h>
#include <engine/server.h>
#include <engine/server/authmanager.h>
#include <engine/shared/compression.h>
#include <engine/shared/config.h>
#include <engine/shared/console.h>
#include <engine/shared/demo.h>
#include <engine/shared/econ.h>
#include <engine/shared/fifo.h>
#include <engine/shared/filecollection.h>
#include <engine/shared/host_lookup.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/linereader.h>
#include <engine/shared/masterserver.h>
#include <engine/shared/netban.h>
#include <engine/shared/network.h>
#include <engine/shared/packer.h>
#include <engine/shared/protocol.h>
#include <engine/shared/protocol7.h>
#include <engine/shared/protocol_ex.h>
#include <engine/shared/rust_version.h>
#include <engine/shared/snapshot.h>
#include <engine/shared/websockets.h>
#include <engine/storage.h>

#include <generated/protocol.h>

#include <game/version.h>

#include <sqlite3.h>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

using namespace std::chrono_literals;

#if defined(CONF_PLATFORM_ANDROID)
extern std::vector<std::string> FetchAndroidServerCommandQueue();
#endif

void CServerBan::InitServerBan(IConsole *pConsole, IStorage *pStorage, CServer *pServer)
{
	CNetBan::Init(pConsole, pStorage);

	m_pServer = pServer;

	Console()->Register("ban_timestamp", "s[ip|id] l[timestamp] ?r[reason]", CFGFLAG_SERVER | CFGFLAG_STORE, ConBanTimestampExt, this, "Ban ip/client id until an absolute UNIX timestamp");
	Console()->Register("banid", "v[id] i[minutes] ?r[reason]", CFGFLAG_SERVER | CFGFLAG_STORE, ConBanClientId, this, "Ban player with ip/client id for x minutes for any reason");

	Console()->Register("ban", "s[ip|id] ?i[minutes] ?r[reason]", CFGFLAG_SERVER | CFGFLAG_STORE, ConBanExt, this, "Ban player with ip/client id for x minutes for any reason");
	Console()->Register("ban_region", "s[region] s[ip|id] ?i[minutes] r[reason]", CFGFLAG_SERVER | CFGFLAG_STORE, ConBanRegion, this, "Ban player in a region");
	Console()->Register("ban_region_range", "s[region] s[first ip] s[last ip] ?i[minutes] r[reason]", CFGFLAG_SERVER | CFGFLAG_STORE, ConBanRegionRange, this, "Ban range in a region");
}

void CServerBan::ConBanTimestampExt(IConsole::IResult *pResult, void *pUser)
{
	CServerBan *pThis = static_cast<CServerBan *>(pUser);

	const char *pStr = pResult->GetString(0);
	int64_t Timestamp = pResult->GetInteger64(1);
	const char *pReason = pResult->NumArguments() > 2 ? pResult->GetString(2) : "Follow the server rules. Type /rules into the chat.";

	if(str_isallnum(pStr))
	{
		int ClientId = str_toint(pStr);
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || pThis->Server()->m_aClients[ClientId].m_State == CServer::CClient::STATE_EMPTY)
			log_info("net_ban", "ban error (invalid client id)");
		else
		{
			pResult->SetVictimAddrStr(pThis->Server()->ClientAddrString(ClientId, false));
			pThis->BanAddrTimestamp(pThis->Server()->ClientAddr(ClientId), Timestamp, pReason, false);
		}
	}
	else
		ConBanTimestamp(pResult, pUser);
}

void CServerBan::ConBanClientId(IConsole::IResult *pResult, void *pUser)
{
	CServerBan *pThis = static_cast<CServerBan *>(pUser);

	const int UserId = pResult->m_ClientId;
	const int Victim = pResult->GetVictim();
	const int Minutes = std::clamp(pResult->GetInteger(1), 0, 525600);
	const char *pReason = pResult->NumArguments() > 2 ? pResult->GetString(2) : "Follow the server rules. Type /rules into the chat.";

	if(Victim == UserId)
	{
		log_info("net_ban", "ban error (you can't ban yourself)");
		return;
	}

	if(Victim < 0 || Victim >= MAX_CLIENTS || pThis->Server()->m_aClients[Victim].m_State == CServer::CClient::STATE_EMPTY)
	{
		log_info("net_ban", "ban error (invalid client id)");
		return;
	}

	const char *pVictimAddr = pThis->Server()->ClientAddrString(Victim, false);
	if(!pVictimAddr[0])
	{
		log_info("net_ban", "ban error (client has no ip)");
		return;
	}

	pResult->SetVictimAddrStr(pVictimAddr);
	pThis->BanAddr(pThis->Server()->ClientAddr(Victim), Minutes * 60, pReason, false);
}

template<class T>
int CServerBan::BanExt(T *pBanPool, const typename T::CDataType *pData, int Seconds, const char *pReason, bool VerbatimReason)
{
	// validate address
	if(Server()->m_RconClientId >= 0 && Server()->m_RconClientId < MAX_CLIENTS &&
		Server()->m_aClients[Server()->m_RconClientId].m_State != CServer::CClient::STATE_EMPTY)
	{
		if(NetMatch(pData, Server()->ClientAddr(Server()->m_RconClientId)))
		{
			Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "net_ban", "ban error (you can't ban yourself)");
			return -1;
		}

		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
			if(i == Server()->m_RconClientId || Server()->m_aClients[i].m_State == CServer::CClient::STATE_EMPTY)
				continue;

			if(Server()->GetAuthedState(i) >= Server()->m_RconAuthLevel && NetMatch(pData, Server()->ClientAddr(i)))
			{
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "net_ban", "ban error (command denied)");
				return -1;
			}
		}
	}
	else if(Server()->m_RconClientId == IServer::RCON_CID_VOTE)
	{
		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
			if(Server()->m_aClients[i].m_State == CServer::CClient::STATE_EMPTY)
				continue;

			if(Server()->IsRconAuthed(i) && NetMatch(pData, Server()->ClientAddr(i)))
			{
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "net_ban", "ban error (command denied)");
				return -1;
			}
		}
	}

	int Result = Ban(pBanPool, pData, Seconds, pReason, VerbatimReason);
	if(Result != 0)
		return Result;

	// drop banned clients
	typename T::CDataType Data = *pData;
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(Server()->m_aClients[i].m_State == CServer::CClient::STATE_EMPTY)
			continue;

		if(NetMatch(&Data, Server()->ClientAddr(i)))
		{
			CNetHash NetHash(&Data);
			char aBuf[256];
			MakeBanInfo(pBanPool->Find(&Data, &NetHash), aBuf, sizeof(aBuf), MSGTYPE_PLAYER);
			Server()->m_NetServer.Drop(i, aBuf);
		}
	}

	return Result;
}

int CServerBan::BanAddr(const NETADDR *pAddr, int Seconds, const char *pReason, bool VerbatimReason)
{
	return BanExt(&m_BanAddrPool, pAddr, Seconds, pReason, VerbatimReason);
}

int CServerBan::BanRange(const CNetRange *pRange, int Seconds, const char *pReason)
{
	if(pRange->IsValid())
		return BanExt(&m_BanRangePool, pRange, Seconds, pReason, true);

	Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "net_ban", "ban failed (invalid range)");
	return -1;
}

int CServerBan::BanAddrTimestamp(const NETADDR *pAddr, int64_t Timestamp, const char *pReason, bool VerbatimReason)
{
	int Result = CNetBan::BanAddrTimestamp(pAddr, Timestamp, pReason, VerbatimReason);
	if(Result >= 0)
	{
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(Server()->m_aClients[i].m_State == CServer::CClient::STATE_EMPTY || !NetMatch(pAddr, Server()->ClientAddr(i)))
				continue;
			char aBuf[256];
			if(IsBanned(Server()->ClientAddr(i), aBuf, sizeof(aBuf)))
				Server()->m_NetServer.Drop(i, aBuf);
		}
	}
	return Result;
}

int CServerBan::BanRangeTimestamp(const CNetRange *pRange, int64_t Timestamp, const char *pReason)
{
	int Result = CNetBan::BanRangeTimestamp(pRange, Timestamp, pReason);
	if(Result >= 0)
	{
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(Server()->m_aClients[i].m_State == CServer::CClient::STATE_EMPTY || !NetMatch(pRange, Server()->ClientAddr(i)))
				continue;
			char aBuf[256];
			if(IsBanned(Server()->ClientAddr(i), aBuf, sizeof(aBuf)))
				Server()->m_NetServer.Drop(i, aBuf);
		}
	}
	return Result;
}

static std::string RelaySafeReason(const char *pReason)
{
	std::string Result = pReason;
	for(char &Char : Result)
	{
		if(Char == '\r' || Char == '\n' || Char == '\t')
			Char = ' ';
	}
	while(!Result.empty() && Result.back() == ' ')
		Result.pop_back();
	const size_t First = Result.find_first_not_of(' ');
	if(First == std::string::npos)
		return "";
	Result.erase(0, First);
	return Result;
}

void CServerBan::OnBanChanged(const NETADDR *pAddr, const CBanInfo &Info)
{
	char aTarget[NETADDR_MAXSTRSIZE];
	net_addr_str(pAddr, aTarget, sizeof(aTarget), false);
	// Vote bans stay on this server
	if(!m_pServer->RelayApplying() && m_pServer->m_RconClientId != IServer::RCON_CID_VOTE)
	{
		// The ban goes onto the relay before the antibot is told about it. The
		// antibot publishes its ban evasion fingerprint from the notification
		// below, and the outbox is drained in order, so a server that learned
		// the fingerprint first would read anyone still connected from this
		// address as a ban evader until the ban itself arrived.
		char aCommand[512];
		const std::string Reason = RelaySafeReason(Info.m_aReason);
		str_format(aCommand, sizeof(aCommand), "ban_timestamp %s %" PRId64 "%s%s", aTarget, Info.m_Expires, Reason.empty() ? "" : " ", Reason.c_str());
		m_pServer->PublishConsoleCommand(aCommand);
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
		{
			if(m_pServer->m_aClients[ClientId].m_State != CServer::CClient::STATE_EMPTY &&
				NetMatch(pAddr, m_pServer->ClientAddr(ClientId)))
				AntibobNotifyBan(ClientId, Info.m_Expires, Info.m_aReason, aTarget, false,
					m_pServer->m_RconClientId, Info.m_VerbatimReason);
		}
	}
	if(m_pServer->m_RconClientId != IServer::RCON_CID_VOTE)
	{
		char aAddr[NETADDR_MAXSTRSIZE];
		net_addr_str(pAddr, aAddr, sizeof(aAddr), false);
		IServer::CModerationEvent Event;
		Event.m_pAction = "Ban";
		Event.m_pAddress = aAddr;
		Event.m_DurationSeconds = Info.m_Expires == CBanInfo::EXPIRES_NEVER ? -1 :
										      static_cast<int>(std::clamp<int64_t>(Info.m_Expires - time_timestamp(), 1, std::numeric_limits<int>::max()));
		Event.m_pReason = Info.m_aReason;
		Event.m_ActorClientId = m_pServer->m_RconClientId;
		m_pServer->SendModerationEvent(Event);
	}
}

void CServerBan::OnBanChanged(const CNetRange *pRange, const CBanInfo &Info)
{
	char aTargetLower[NETADDR_MAXSTRSIZE], aTargetUpper[NETADDR_MAXSTRSIZE];
	net_addr_str(&pRange->m_LB, aTargetLower, sizeof(aTargetLower), false);
	net_addr_str(&pRange->m_UB, aTargetUpper, sizeof(aTargetUpper), false);
	char aTarget[2 * NETADDR_MAXSTRSIZE + 2];
	str_format(aTarget, sizeof(aTarget), "%s %s", aTargetLower, aTargetUpper);
	if(!m_pServer->RelayApplying())
	{
		// Published before the antibot is told, for the reason given in the
		// address overload above: the fingerprint must not reach another server
		// ahead of the ban it belongs to.
		char aBanCommand[512];
		const std::string BanReason = RelaySafeReason(Info.m_aReason);
		str_format(aBanCommand, sizeof(aBanCommand), "ban_range_timestamp %s %s %" PRId64 "%s%s", aTargetLower, aTargetUpper, Info.m_Expires, BanReason.empty() ? "" : " ", BanReason.c_str());
		m_pServer->PublishConsoleCommand(aBanCommand);
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
		{
			if(m_pServer->m_aClients[ClientId].m_State != CServer::CClient::STATE_EMPTY &&
				NetMatch(pRange, m_pServer->ClientAddr(ClientId)))
				AntibobNotifyBan(ClientId, Info.m_Expires, Info.m_aReason, aTarget, true,
					m_pServer->m_RconClientId, Info.m_VerbatimReason);
		}
	}
	char aLower[NETADDR_MAXSTRSIZE], aUpper[NETADDR_MAXSTRSIZE];
	net_addr_str(&pRange->m_LB, aLower, sizeof(aLower), false);
	net_addr_str(&pRange->m_UB, aUpper, sizeof(aUpper), false);
	char aRange[2 * NETADDR_MAXSTRSIZE + 4];
	str_format(aRange, sizeof(aRange), "%s - %s", aLower, aUpper);
	IServer::CModerationEvent Event;
	Event.m_pAction = "Ban range";
	Event.m_pAddress = aRange;
	Event.m_DurationSeconds = Info.m_Expires == CBanInfo::EXPIRES_NEVER ? -1 :
									      static_cast<int>(std::clamp<int64_t>(Info.m_Expires - time_timestamp(), 1, std::numeric_limits<int>::max()));
	Event.m_pReason = Info.m_aReason;
	Event.m_ActorClientId = m_pServer->m_RconClientId;
	m_pServer->SendModerationEvent(Event);
}

void CServerBan::OnBanRemoved(const NETADDR *pAddr)
{
	char aAddr[NETADDR_MAXSTRSIZE];
	net_addr_str(pAddr, aAddr, sizeof(aAddr), false);
	if(!m_pServer->RelayApplying())
		AntibobNotifyUnban(aAddr, false);
	IServer::CModerationEvent Event;
	Event.m_pAction = "Unban";
	Event.m_pAddress = aAddr;
	Event.m_ActorClientId = m_pServer->m_RconClientId;
	m_pServer->SendModerationEvent(Event);
	if(m_pServer->RelayApplying())
		return;
	char aCommand[128];
	str_format(aCommand, sizeof(aCommand), "unban %s", aAddr);
	m_pServer->PublishConsoleCommand(aCommand);
}

void CServerBan::OnBanRemoved(const CNetRange *pRange)
{
	char aLower[NETADDR_MAXSTRSIZE], aUpper[NETADDR_MAXSTRSIZE], aCommand[160];
	net_addr_str(&pRange->m_LB, aLower, sizeof(aLower), false);
	net_addr_str(&pRange->m_UB, aUpper, sizeof(aUpper), false);
	char aRange[2 * NETADDR_MAXSTRSIZE + 4];
	str_format(aRange, sizeof(aRange), "%s - %s", aLower, aUpper);
	if(!m_pServer->RelayApplying())
	{
		char aTarget[2 * NETADDR_MAXSTRSIZE + 2];
		str_format(aTarget, sizeof(aTarget), "%s %s", aLower, aUpper);
		AntibobNotifyUnban(aTarget, true);
	}
	IServer::CModerationEvent Event;
	Event.m_pAction = "Unban range";
	Event.m_pAddress = aRange;
	Event.m_ActorClientId = m_pServer->m_RconClientId;
	m_pServer->SendModerationEvent(Event);
	if(m_pServer->RelayApplying())
		return;
	str_format(aCommand, sizeof(aCommand), "unban_range %s %s", aLower, aUpper);
	m_pServer->PublishConsoleCommand(aCommand);
}

void CServerBan::OnBansCleared()
{
	AntibobNotifyClearBans();
	IServer::CModerationEvent Event;
	Event.m_pAction = "Clear all bans";
	Event.m_ActorClientId = m_pServer->m_RconClientId;
	m_pServer->SendModerationEvent(Event);
	if(!m_pServer->RelayApplying())
		m_pServer->PublishConsoleCommand("unban_all");
}

void CServerBan::ConBanExt(IConsole::IResult *pResult, void *pUser)
{
	CServerBan *pThis = static_cast<CServerBan *>(pUser);

	const char *pStr = pResult->GetString(0);
	const int Minutes = std::clamp(pResult->GetInteger(1), 0, 525600);
	const char *pReason = pResult->NumArguments() > 2 ? pResult->GetString(2) : "Follow the server rules. Type /rules into the chat.";

	if(str_isallnum(pStr))
	{
		int ClientId = str_toint(pStr);
		if(pResult->m_ClientId >= 0 && !pThis->Server()->ClientSupportsServerMaxClients(pResult->m_ClientId))
			log_info("net_ban", "ban error (use a more recent DDNet client)");
		else if(ClientId < 0 || ClientId >= MAX_CLIENTS || pThis->Server()->m_aClients[ClientId].m_State == CServer::CClient::STATE_EMPTY)
			log_info("net_ban", "ban error (invalid client id)");
		else
		{
			pResult->SetVictimAddrStr(pThis->Server()->ClientAddrString(ClientId, false));
			pThis->BanAddr(pThis->Server()->ClientAddr(ClientId), Minutes * 60, pReason, false);
		}
	}
	else
	{
		NETADDR Addr;
		if(net_addr_from_str(&Addr, pStr) == 0)
			pThis->BanAddr(&Addr, Minutes * 60, pReason, false);
		else
			pThis->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "net_ban", "ban error (invalid network address)");
	}
}

void CServerBan::ConBanRegion(IConsole::IResult *pResult, void *pUser)
{
	const char *pRegion = pResult->GetString(0);
	if(str_comp_nocase(pRegion, g_Config.m_SvRegionName))
		return;

	pResult->RemoveArgument(0);
	ConBanExt(pResult, pUser);
}

void CServerBan::ConBanRegionRange(IConsole::IResult *pResult, void *pUser)
{
	CServerBan *pServerBan = static_cast<CServerBan *>(pUser);

	const char *pRegion = pResult->GetString(0);
	if(str_comp_nocase(pRegion, g_Config.m_SvRegionName))
		return;

	pResult->RemoveArgument(0);
	ConBanRange(pResult, static_cast<CNetBan *>(pServerBan));
}

// Not thread-safe!
class CRconClientLogger : public ILogger
{
	CServer *m_pServer;
	int m_ClientId;

public:
	CRconClientLogger(CServer *pServer, int ClientId) :
		m_pServer(pServer),
		m_ClientId(ClientId)
	{
	}
	void Log(const CLogMessage *pMessage) override;
};

void CRconClientLogger::Log(const CLogMessage *pMessage)
{
	if(m_Filter.Filters(pMessage))
	{
		return;
	}
	m_pServer->SendRconLogLine(m_ClientId, pMessage);
}

static inline void FreeClientOverrideMap(CServer::CClient &Client)
{
	// A real map switch only names a map, those bytes belong to the map itself and outlive this.
	// A visual only map is not loaded anywhere, so this slot owns it.
	free(Client.m_pVisualMapData);
	Client.m_pVisualMapData = nullptr;
	Client.m_VisualMapSize = 0;
	Client.m_VisualMapCrc = 0;

	Client.m_OverrideMapActive = false;
	Client.m_aOverrideMapName[0] = '\0';
}

void CServer::CClient::Reset()
{
	// reset input
	for(auto &Input : m_aInputs)
		Input.m_GameTick = -1;
	m_CurrentInput = 0;
	mem_zero(&m_LastPreInput, sizeof(m_LastPreInput));
	mem_zero(&m_LatestInput, sizeof(m_LatestInput));

	m_Snapshots.PurgeAll();
	m_LastAckedSnapshot = -1;
	m_LastInputTick = -1;
	m_SnapRate = CClient::SNAPRATE_INIT;
	m_Score = -1;
	m_NextMapChunk = 0;
	m_NumMapChunks = 0;
	m_PreInputsTick = -1;
	m_NumPreInputs = 0;
	m_Flags = 0;
	m_RedirectDropTime = 0;
	m_IngameBeforeRejoin = false;
	m_OverrideMapReloading = false;

	std::fill(std::begin(m_aIdMap), std::end(m_aIdMap), -1);
	std::fill(std::begin(m_aReverseIdMap), std::end(m_aReverseIdMap), -1);
	FreeClientOverrideMap(*this);
}

CServer::CServer()
{
	m_RelayStartedAt = time_timestamp();
	m_pConfig = &g_Config;
	for(int i = 0; i < MAX_CLIENTS; i++)
		m_aDemoRecorder[i] = CDemoRecorder(&m_SnapshotDelta, true);
	m_aDemoRecorder[RECORDER_MANUAL] = CDemoRecorder(&m_SnapshotDelta, false);
	m_aDemoRecorder[RECORDER_AUTO] = CDemoRecorder(&m_SnapshotDelta, false);

	m_pGameServer = nullptr;

	m_CurrentGameTick = MIN_TICK;
	m_RunServer = UNINITIALIZED;

	m_aShutdownReason[0] = 0;

	for(int i = 0; i < NUM_MAP_TYPES; i++)
	{
		m_apCurrentMapData[i] = nullptr;
		m_aCurrentMapSize[i] = 0;
	}

	m_MapReload = false;
	m_SameMapReload = false;
	m_ReloadedWhenEmpty = false;
	m_aMapDownloadUrl[0] = '\0';

	m_RconClientId = IServer::RCON_CID_SERV;
	m_RconAuthLevel = AUTHED_ADMIN;

	m_ServerInfoFirstRequest = 0;
	m_ServerInfoNumRequests = 0;

#ifdef CONF_FAMILY_UNIX
	m_ConnLoggingSocketCreated = false;
#endif

	m_pConnectionPool = new CDbConnectionPool();
	m_pRegister = nullptr;

	m_aErrorShutdownReason[0] = 0;

	Init();
}

CServer::~CServer()
{
	if(m_pRelayOutbox)
		sqlite3_close(m_pRelayOutbox);
	for(auto &pCurrentMapData : m_apCurrentMapData)
	{
		free(pCurrentMapData);
	}

	if(m_RunServer != UNINITIALIZED)
	{
		for(auto &Client : m_aClients)
		{
			free(Client.m_pPersistentData);
		}
	}
	free(m_pPersistentData);

	delete m_pRegister;
	delete m_pConnectionPool;
}

const char *CServer::DnsblStateStr(EDnsblState State)
{
	switch(State)
	{
	case EDnsblState::NONE:
		return "n/a";
	case EDnsblState::PENDING:
		return "pending";
	case EDnsblState::BLACKLISTED:
		return "black";
	case EDnsblState::WHITELISTED:
		return "white";
	}

	dbg_assert_failed("Invalid dnsbl State: %d", static_cast<int>(State));
}

IConsole::EAccessLevel CServer::ConsoleAccessLevel(int ClientId) const
{
	int AuthLevel = GetAuthedState(ClientId);
	switch(AuthLevel)
	{
	case AUTHED_ADMIN:
		return IConsole::EAccessLevel::ADMIN;
	case AUTHED_MOD:
		return IConsole::EAccessLevel::MODERATOR;
	case AUTHED_HELPER:
		return IConsole::EAccessLevel::HELPER;
	};

	dbg_assert_failed("Invalid AuthLevel: %d", AuthLevel);
}

bool CServer::IsClientNameAvailable(int ClientId, const char *pNameRequest)
{
	// check for empty names
	if(!pNameRequest[0])
		return false;

	// check for names starting with /, as they can be abused to make people
	// write chat commands
	if(pNameRequest[0] == '/')
		return false;

	// make sure that two clients don't have the same name
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(i != ClientId && m_aClients[i].m_State >= CClient::STATE_READY)
		{
			if(str_utf8_comp_confusable(pNameRequest, m_aClients[i].m_aName) == 0)
				return false;
		}
	}

	return true;
}

bool CServer::SetClientNameImpl(int ClientId, const char *pNameRequest, bool Set)
{
	dbg_assert(0 <= ClientId && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	if(m_aClients[ClientId].m_State < CClient::STATE_READY)
		return false;

	const CNameBan *pBanned = m_NameBans.IsBanned(pNameRequest);
	if(pBanned)
	{
		if(m_aClients[ClientId].m_State == CClient::STATE_READY && Set)
		{
			char aBuf[256];
			if(pBanned->m_aReason[0])
			{
				str_format(aBuf, sizeof(aBuf), "Kicked (your name is banned: %s)", pBanned->m_aReason);
			}
			else
			{
				str_copy(aBuf, "Kicked (your name is banned)");
			}
			Kick(ClientId, aBuf);
		}
		return false;
	}

	// trim the name
	char aTrimmedName[MAX_NAME_LENGTH];
	str_copy(aTrimmedName, str_utf8_skip_whitespaces(pNameRequest));
	str_utf8_trim_right(aTrimmedName);

	char aNameTry[MAX_NAME_LENGTH];
	str_copy(aNameTry, aTrimmedName);

	if(!IsClientNameAvailable(ClientId, aNameTry))
	{
		// auto rename
		for(int i = 1;; i++)
		{
			str_format(aNameTry, sizeof(aNameTry), "(%d)%s", i, aTrimmedName);
			if(IsClientNameAvailable(ClientId, aNameTry))
				break;
		}
	}

	bool Changed = str_comp(m_aClients[ClientId].m_aName, aNameTry) != 0;

	if(Set && Changed)
	{
		// set the client name
		str_copy(m_aClients[ClientId].m_aName, aNameTry);
		GameServer()->TeehistorianRecordPlayerName(ClientId, m_aClients[ClientId].m_aName);
		GameServer()->OnClientInfoChange(ClientId);
	}

	return Changed;
}

bool CServer::SetClientClanImpl(int ClientId, const char *pClanRequest, bool Set)
{
	dbg_assert(0 <= ClientId && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	if(m_aClients[ClientId].m_State < CClient::STATE_READY)
		return false;

	const CNameBan *pBanned = m_NameBans.IsBanned(pClanRequest);
	if(pBanned)
	{
		if(m_aClients[ClientId].m_State == CClient::STATE_READY && Set)
		{
			char aBuf[256];
			if(pBanned->m_aReason[0])
			{
				str_format(aBuf, sizeof(aBuf), "Kicked (your clan is banned: %s)", pBanned->m_aReason);
			}
			else
			{
				str_copy(aBuf, "Kicked (your clan is banned)");
			}
			Kick(ClientId, aBuf);
		}
		return false;
	}

	// trim the clan
	char aTrimmedClan[MAX_CLAN_LENGTH];
	str_copy(aTrimmedClan, str_utf8_skip_whitespaces(pClanRequest));
	str_utf8_trim_right(aTrimmedClan);

	bool Changed = str_comp(m_aClients[ClientId].m_aClan, aTrimmedClan) != 0;

	if(Set && Changed)
	{
		// set the client clan
		str_copy(m_aClients[ClientId].m_aClan, aTrimmedClan);
		GameServer()->OnClientInfoChange(ClientId);
	}

	return Changed;
}

bool CServer::WouldClientNameChange(int ClientId, const char *pNameRequest)
{
	return SetClientNameImpl(ClientId, pNameRequest, false);
}

bool CServer::WouldClientClanChange(int ClientId, const char *pClanRequest)
{
	return SetClientClanImpl(ClientId, pClanRequest, false);
}

void CServer::SetClientName(int ClientId, const char *pName)
{
	SetClientNameImpl(ClientId, pName, true);
}

void CServer::SetClientClan(int ClientId, const char *pClan)
{
	SetClientClanImpl(ClientId, pClan, true);
}

void CServer::SetClientCountry(int ClientId, int Country)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aClients[ClientId].m_State < CClient::STATE_READY)
		return;

	if(m_aClients[ClientId].m_Country == Country)
		return;

	m_aClients[ClientId].m_Country = Country;
	GameServer()->OnClientInfoChange(ClientId);
}

void CServer::SetClientScore(int ClientId, std::optional<int> Score)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aClients[ClientId].m_State < CClient::STATE_READY)
		return;

	if(m_aClients[ClientId].m_Score != Score)
		ExpireServerInfo();

	m_aClients[ClientId].m_Score = Score;
}

void CServer::SetClientFlags(int ClientId, int Flags)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aClients[ClientId].m_State < CClient::STATE_READY)
		return;

	m_aClients[ClientId].m_Flags = Flags;
}

void CServer::Kick(int ClientId, const char *pReason)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aClients[ClientId].m_State == CClient::STATE_EMPTY)
	{
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", "invalid client id to kick");
		return;
	}
	else if(m_RconClientId == ClientId)
	{
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", "you can't kick yourself");
		return;
	}
	else if(GetAuthedState(ClientId) > m_RconAuthLevel)
	{
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", "kick command denied");
		return;
	}

	CModerationEvent Event;
	Event.m_pAction = "Kick";
	Event.m_pAddress = ClientAddrString(ClientId, false);
	Event.m_TargetClientId = ClientId;
	Event.m_pReason = pReason;
	Event.m_ActorClientId = m_RconClientId;
	SendModerationEvent(Event);
	m_NetServer.Drop(ClientId, pReason);
	// <FoxNet
	if(g_Config.m_SvScriptPlayerKicks[0])
	{
		char aScriptArgs[128];
		str_format(aScriptArgs, sizeof(aScriptArgs), "%d \"%s\"", ClientId, pReason);

		char aScriptingBuf[256];
		str_format(aScriptingBuf, sizeof(aScriptingBuf), "chai %s %s", g_Config.m_SvScriptPlayerKicks, aScriptArgs);
		Console()->ExecuteLine(aScriptingBuf, IConsole::CLIENT_ID_UNSPECIFIED, false);
	}
	// FoxNet>
}

void CServer::Ban(int ClientId, int Seconds, const char *pReason, bool VerbatimReason)
{
	m_NetServer.NetBan()->BanAddr(ClientAddr(ClientId), Seconds, pReason, VerbatimReason);
}

int CServer::BanAddr(const NETADDR *pAddr, int Seconds, const char *pReason, bool VerbatimReason)
{
	return m_ServerBan.BanAddr(pAddr, Seconds, pReason, VerbatimReason);
}

void CServer::ReconnectClient(int ClientId)
{
	dbg_assert(0 <= ClientId && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	dbg_assert(m_aClients[ClientId].m_State != CClient::STATE_EMPTY, "Client slot empty: %d", ClientId);

	if(GetClientVersion(ClientId) < VERSION_DDNET_RECONNECT)
	{
		RedirectClient(ClientId, m_NetServer.Address().port);
		return;
	}
	log_info("server", "telling client to reconnect, cid=%d", ClientId);

	CMsgPacker Msg(NETMSG_RECONNECT, true);
	SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);

	if(GameServer()->PlayerExists(ClientId))
	{
		GameServer()->OnClientDrop(ClientId, "reconnect");
	}

	m_aClients[ClientId].m_RedirectDropTime = time_get() + time_freq() * 10;
	m_aClients[ClientId].m_State = CClient::STATE_REDIRECTED;
}

void CServer::RedirectClient(int ClientId, int Port)
{
	dbg_assert(0 <= ClientId && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	dbg_assert(m_aClients[ClientId].m_State != CClient::STATE_EMPTY, "Client slot empty: %d", ClientId);

	bool SupportsRedirect = GetClientVersion(ClientId) >= VERSION_DDNET_REDIRECT;

	log_info("server", "redirecting client, cid=%d port=%d supported=%d", ClientId, Port, SupportsRedirect);

	if(!SupportsRedirect)
	{
		char aBuf[128];
		bool SamePort = Port == this->Port();
		str_format(aBuf, sizeof(aBuf), "Redirect unsupported: please connect to port %d", Port);
		Kick(ClientId, SamePort ? "Redirect unsupported: please reconnect" : aBuf);
		return;
	}

	CMsgPacker Msg(NETMSG_REDIRECT, true);
	Msg.AddInt(Port);
	SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);

	if(GameServer()->PlayerExists(ClientId))
	{
		GameServer()->OnClientDrop(ClientId, "redirect");
	}

	m_aClients[ClientId].m_RedirectDropTime = time_get() + time_freq() * 10;
	m_aClients[ClientId].m_State = CClient::STATE_REDIRECTED;
}

int64_t CServer::TickStartTime(int Tick)
{
	return m_GameStartTime + (time_freq() * Tick) / TickSpeed();
}

int CServer::Init()
{
	for(auto &Client : m_aClients)
	{
		Client.m_State = CClient::STATE_EMPTY;
		Client.m_aName[0] = 0;
		Client.m_aClan[0] = 0;
		Client.m_Country = CountryCode::DEFAULT;
		Client.m_Snapshots.Init();
		Client.m_Traffic = 0;
		Client.m_TrafficSince = 0;
		Client.m_ShowIps = false;
		Client.m_DebugDummy = false;
		Client.m_AuthKey = -1;
		Client.m_Latency = 0;
		Client.m_Sixup = false;
		Client.m_PreauthStartTime = 0;
		Client.m_RedirectDropTime = 0;
		Client.m_IngameBeforeRejoin = false;
	}

	m_CurrentGameTick = MIN_TICK;

	m_StartTime = time_get();

	m_AnnouncementLastLine = -1;
	std::fill(std::begin(m_aPrevStates), std::end(m_aPrevStates), 0);

	return 0;
}

bool CServer::StrHideIps(const char *pInput, char *pOutputWithIps, size_t OutputWithIpsSize, char *pOutputWithoutIps, size_t OutputWithoutIpsSize)
{
	const char *pStart = str_find(pInput, "<{");
	const char *pEnd = pStart == nullptr ? nullptr : str_find(pStart + 2, "}>");
	pOutputWithIps[0] = '\0';
	pOutputWithoutIps[0] = '\0';

	if(pStart == nullptr || pEnd == nullptr)
	{
		str_copy(pOutputWithIps, pInput, OutputWithIpsSize);
		str_copy(pOutputWithoutIps, pInput, OutputWithoutIpsSize);
		return false;
	}

	str_append(pOutputWithIps, pInput, std::min((size_t)(pStart - pInput + 1), OutputWithIpsSize));
	str_append(pOutputWithIps, pStart + 2, std::min((size_t)(pEnd - pInput - 1), OutputWithIpsSize));
	str_append(pOutputWithIps, pEnd + 2, OutputWithIpsSize);

	str_append(pOutputWithoutIps, pInput, std::min((size_t)(pStart - pInput + 1), OutputWithoutIpsSize));
	str_append(pOutputWithoutIps, "XXX", OutputWithoutIpsSize);
	str_append(pOutputWithoutIps, pEnd + 2, OutputWithoutIpsSize);
	return true;
}

void CServer::SendLogLine(const CLogMessage *pMessage)
{
	if(pMessage->m_Level <= IConsole::ToLogLevelFilter(g_Config.m_ConsoleOutputLevel))
	{
		SendRconLogLine(-1, pMessage);
	}
	if(pMessage->m_Level <= IConsole::ToLogLevelFilter(g_Config.m_EcOutputLevel))
	{
		m_Econ.Send(-1, pMessage->m_aLine);
	}
}

void CServer::SetRconCid(int ClientId)
{
	m_RconClientId = ClientId;
}

int CServer::GetAuthedState(int ClientId) const
{
	if(ClientId == IConsole::CLIENT_ID_UNSPECIFIED)
		return AUTHED_ADMIN;
	if(ClientId == IConsole::CLIENT_ID_GAME)
		return AUTHED_ADMIN;
	if(ClientId == IConsole::CLIENT_ID_NO_GAME)
		return AUTHED_ADMIN;
	// <FoxNet
	if(ClientId == IConsole::CLIENT_ID_FOXNET ||
		ClientId == IConsole::CLIENT_ID_FIFO ||
		ClientId == IConsole::CLIENT_ID_ECON ||
		ClientId == IConsole::CLIENT_ID_SCRIPTING)
		return AUTHED_ADMIN;
	// FoxNet>
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	dbg_assert(m_aClients[ClientId].m_State != CServer::CClient::STATE_EMPTY, "Client slot %d is empty", ClientId);
	return m_AuthManager.KeyLevel(m_aClients[ClientId].m_AuthKey);
}

bool CServer::IsRconAuthed(int ClientId) const
{
	return GetAuthedState(ClientId) != AUTHED_NO;
}

bool CServer::IsRconAuthedAdmin(int ClientId) const
{
	return GetAuthedState(ClientId) == AUTHED_ADMIN;
}

const char *CServer::GetAuthName(int ClientId) const
{
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	dbg_assert(m_aClients[ClientId].m_State != CServer::CClient::STATE_EMPTY, "Client slot %d is empty", ClientId);
	int Key = m_aClients[ClientId].m_AuthKey;
	dbg_assert(Key != -1, "Client not authed");
	return m_AuthManager.KeyIdent(Key);
}

bool CServer::HasAuthHidden(int ClientId) const
{
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	return m_aClients[ClientId].m_AuthHidden;
}

bool CServer::GetClientInfo(int ClientId, CClientInfo *pInfo) const
{
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	dbg_assert(pInfo != nullptr, "pInfo cannot be null");

	if(m_aClients[ClientId].IsKnownToGame())
	{
		pInfo->m_pName = m_aClients[ClientId].m_aName;
		pInfo->m_Latency = m_aClients[ClientId].m_Latency;
		pInfo->m_GotDDNetVersion = m_aClients[ClientId].m_DDNetVersionSettled;
		pInfo->m_DDNetVersion = m_aClients[ClientId].m_DDNetVersion >= 0 ? m_aClients[ClientId].m_DDNetVersion : VERSION_VANILLA;
		if(m_aClients[ClientId].m_GotDDNetVersionPacket)
		{
			pInfo->m_pConnectionId = &m_aClients[ClientId].m_ConnectionId;
			pInfo->m_pDDNetVersionStr = m_aClients[ClientId].m_aDDNetVersionStr;
		}
		else
		{
			pInfo->m_pConnectionId = nullptr;
			pInfo->m_pDDNetVersionStr = nullptr;
		}
		return true;
	}
	return false;
}

void CServer::SetClientDDNetVersion(int ClientId, int DDNetVersion)
{
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);

	if(m_aClients[ClientId].IsKnownToGame())
	{
		m_aClients[ClientId].m_DDNetVersion = DDNetVersion;
		m_aClients[ClientId].m_DDNetVersionSettled = true;
	}
}

const NETADDR *CServer::ClientAddr(int ClientId) const
{
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	dbg_assert(m_aClients[ClientId].m_State != CServer::CClient::STATE_EMPTY, "Client slot %d is empty", ClientId);
	if(m_aClients[ClientId].m_DebugDummy)
	{
		return &m_aClients[ClientId].m_DebugDummyAddr;
	}
	return m_NetServer.ClientAddr(ClientId);
}

const std::array<char, NETADDR_MAXSTRSIZE> &CServer::ClientAddrStringImpl(int ClientId, bool IncludePort) const
{
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid ClientId: %d", ClientId);
	dbg_assert(m_aClients[ClientId].m_State != CServer::CClient::STATE_EMPTY, "Client slot %d is empty", ClientId);
	if(m_aClients[ClientId].m_DebugDummy)
	{
		return IncludePort ? m_aClients[ClientId].m_aDebugDummyAddrString : m_aClients[ClientId].m_aDebugDummyAddrStringNoPort;
	}
	return m_NetServer.ClientAddrString(ClientId, IncludePort);
}

const char *CServer::ClientName(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aClients[ClientId].m_State == CServer::CClient::STATE_EMPTY)
		return "(invalid)";
	if(m_aClients[ClientId].IsKnownToGame() || m_aClients[ClientId].m_State == CServer::CClient::STATE_REDIRECTED)
		return m_aClients[ClientId].m_aName;
	else
		return "(connecting)";
}

const char *CServer::ClientClan(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aClients[ClientId].m_State == CServer::CClient::STATE_EMPTY)
		return "";
	if(m_aClients[ClientId].IsKnownToGame())
		return m_aClients[ClientId].m_aClan;
	else
		return "";
}

int CServer::ClientCountry(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aClients[ClientId].m_State == CServer::CClient::STATE_EMPTY)
		return -1;
	if(m_aClients[ClientId].IsKnownToGame())
		return m_aClients[ClientId].m_Country;
	else
		return -1;
}

bool CServer::ClientSlotEmpty(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aClients[ClientId].m_State == CServer::CClient::STATE_EMPTY;
}

bool CServer::ClientIngame(int ClientId) const
{
	return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aClients[ClientId].IsKnownToGame();
}

int CServer::Port() const
{
	return m_NetServer.Address().port;
}

int CServer::MaxClients() const
{
	return m_RunServer == UNINITIALIZED ? 0 : m_NetServer.MaxClients();
}

int CServer::ClientCount() const
{
	int ClientCount = 0;
	for(const auto &Client : m_aClients)
	{
		if(Client.m_State != CClient::STATE_EMPTY)
		{
			ClientCount++;
		}
	}

	return ClientCount;
}

int CServer::DistinctClientCount() const
{
	const NETADDR *apAddresses[MAX_CLIENTS];
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		// connecting clients with spoofed ips can clog slots without being ingame
		apAddresses[i] = ClientIngame(i) ? ClientAddr(i) : nullptr;
	}

	int ClientCount = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(apAddresses[i] == nullptr)
		{
			continue;
		}
		ClientCount++;
		for(int j = 0; j < i; j++)
		{
			if(apAddresses[j] != nullptr && !net_addr_comp_noport(apAddresses[i], apAddresses[j]))
			{
				ClientCount--;
				break;
			}
		}
	}
	return ClientCount;
}

int CServer::GetClientVersion(int ClientId) const
{
	// Assume latest client version for server demos
	if(ClientId == SERVER_DEMO_CLIENT)
		return DDNET_VERSION_NUMBER;

	CClientInfo Info;
	if(GetClientInfo(ClientId, &Info))
		return Info.m_DDNetVersion;
	return VERSION_NONE;
}

static inline bool RepackMsg(const CMsgPacker *pMsg, CPacker &Packer, bool Sixup)
{
	int MsgId = pMsg->m_MsgId;
	Packer.Reset();

	if(Sixup && !pMsg->m_NoTranslate)
	{
		if(pMsg->m_System)
		{
			if(MsgId >= OFFSET_UUID)
				;
			else if(MsgId >= NETMSG_MAP_CHANGE && MsgId <= NETMSG_MAP_DATA)
				;
			else if(MsgId >= NETMSG_CON_READY && MsgId <= NETMSG_INPUTTIMING)
				MsgId += 1;
			else if(MsgId == NETMSG_RCON_LINE)
				MsgId = protocol7::NETMSG_RCON_LINE;
			else if(MsgId >= NETMSG_PING && MsgId <= NETMSG_PING_REPLY)
				MsgId += 4;
			else if(MsgId >= NETMSG_RCON_CMD_ADD && MsgId <= NETMSG_RCON_CMD_REM)
				MsgId -= 11;
			else
			{
				log_error("net", "DROP send sys %d", MsgId);
				return false;
			}
		}
		else
		{
			if(MsgId >= 0 && MsgId < OFFSET_UUID)
				MsgId = Msg_SixToSeven(MsgId);

			if(MsgId < 0)
				return false;
		}
	}

	if(MsgId < OFFSET_UUID)
	{
		Packer.AddInt((MsgId << 1) | (pMsg->m_System ? 1 : 0));
	}
	else
	{
		Packer.AddInt(pMsg->m_System ? 1 : 0); // NETMSG_EX, NETMSGTYPE_EX
		g_UuidManager.PackUuid(MsgId, &Packer);
	}
	Packer.AddRaw(pMsg->Data(), pMsg->Size());

	return true;
}

int CServer::SendMsg(CMsgPacker *pMsg, int Flags, int ClientId)
{
	CNetChunk Packet;
	mem_zero(&Packet, sizeof(CNetChunk));
	if(Flags & MSGFLAG_VITAL)
		Packet.m_Flags |= NETSENDFLAG_VITAL;
	if(Flags & MSGFLAG_FLUSH)
		Packet.m_Flags |= NETSENDFLAG_FLUSH;

	if(ClientId < 0)
	{
		CPacker Pack6, Pack7;
		if(!RepackMsg(pMsg, Pack6, false))
			return -1;
		if(!RepackMsg(pMsg, Pack7, true))
			return -1;

		// write message to demo recorders
		if(!(Flags & MSGFLAG_NORECORD))
		{
			const bool ServerOnly = (Flags & MSGFLAG_RECORD_SERVER_ONLY) != 0;
			for(int i = ServerOnly ? (int)RECORDER_MANUAL : 0; i < NUM_RECORDERS; i++)
				if(m_aDemoRecorder[i].IsRecording())
					m_aDemoRecorder[i].RecordMessage(Pack6.Data(), Pack6.Size());
			if(m_pRunDemoRecorder && !ServerOnly)
				for(int i = 0; i < MAX_CLIENTS; ++i)
				{
					const CPacker &Pack = m_aClients[i].m_Sixup ? Pack7 : Pack6;
					m_pRunDemoRecorder->Message(i, Pack.Data(), Pack.Size());
				}
		}

		if(!(Flags & MSGFLAG_NOSEND))
		{
			for(int i = 0; i < MAX_CLIENTS; i++)
			{
				if(m_aClients[i].m_State == CClient::STATE_INGAME)
				{
					CPacker *pPack = m_aClients[i].m_Sixup ? &Pack7 : &Pack6;
					Packet.m_pData = pPack->Data();
					Packet.m_DataSize = pPack->Size();
					Packet.m_ClientId = i;
					if(Antibot()->OnEngineServerMessage(i, Packet.m_pData, Packet.m_DataSize, Flags))
					{
						continue;
					}
					m_NetServer.Send(&Packet);
				}
			}
		}
	}
	else
	{
		CPacker Pack;
		if(!RepackMsg(pMsg, Pack, m_aClients[ClientId].m_Sixup))
			return -1;

		Packet.m_ClientId = ClientId;
		Packet.m_pData = Pack.Data();
		Packet.m_DataSize = Pack.Size();

		if(Antibot()->OnEngineServerMessage(ClientId, Packet.m_pData, Packet.m_DataSize, Flags))
		{
			return 0;
		}

		// write message to demo recorders
		if(!(Flags & MSGFLAG_NORECORD))
		{
			const bool NoFinish = (Flags & MSGFLAG_RECORD_NO_FINISH) != 0;
			if(!NoFinish && m_aDemoRecorder[ClientId].IsRecording())
				m_aDemoRecorder[ClientId].RecordMessage(Pack.Data(), Pack.Size());
			if(m_pRunDemoRecorder)
				m_pRunDemoRecorder->Message(ClientId, Pack.Data(), Pack.Size(), NoFinish);
			const bool ClientOnly = (Flags & MSGFLAG_RECORD_CLIENT_ONLY) != 0;
			if(!ClientOnly && m_aDemoRecorder[RECORDER_MANUAL].IsRecording())
				m_aDemoRecorder[RECORDER_MANUAL].RecordMessage(Pack.Data(), Pack.Size());
			if(!ClientOnly && m_aDemoRecorder[RECORDER_AUTO].IsRecording())
				m_aDemoRecorder[RECORDER_AUTO].RecordMessage(Pack.Data(), Pack.Size());
		}

		if(!(Flags & MSGFLAG_NOSEND))
			m_NetServer.Send(&Packet);
	}

	return 0;
}

void CServer::SendMsgRaw(int ClientId, const void *pData, int Size, int Flags)
{
	CNetChunk Packet;
	mem_zero(&Packet, sizeof(CNetChunk));
	Packet.m_ClientId = ClientId;
	Packet.m_pData = pData;
	Packet.m_DataSize = Size;
	Packet.m_Flags = 0;
	if(Flags & MSGFLAG_VITAL)
	{
		Packet.m_Flags |= NETSENDFLAG_VITAL;
	}
	if(Flags & MSGFLAG_FLUSH)
	{
		Packet.m_Flags |= NETSENDFLAG_FLUSH;
	}
	m_NetServer.Send(&Packet);
}

void CServer::DoSnapshot()
{
	bool IsGlobalSnap = Config()->m_SvHighBandwidth || (m_CurrentGameTick % 2) == 0;

	if(m_aDemoRecorder[RECORDER_MANUAL].IsRecording() || m_aDemoRecorder[RECORDER_AUTO].IsRecording())
	{
		// create snapshot for demo recording
		CSnapshotBuffer Data;

		// build snap and possibly add some messages
		m_SnapshotBuilder.Init();
		GameServer()->OnSnap(-1, IsGlobalSnap, true);
		int SnapshotSize = m_SnapshotBuilder.Finish(&Data);

		// write snapshot
		if(m_aDemoRecorder[RECORDER_MANUAL].IsRecording())
			m_aDemoRecorder[RECORDER_MANUAL].RecordSnapshot(Tick(), Data.AsSnapshot(), SnapshotSize);
		if(m_aDemoRecorder[RECORDER_AUTO].IsRecording())
			m_aDemoRecorder[RECORDER_AUTO].RecordSnapshot(Tick(), Data.AsSnapshot(), SnapshotSize);
	}

	if(m_pRunDemoRecorder)
		m_pRunDemoRecorder->SetReplayLength(Config()->m_SvDemoReplayLength); // FoxNet

	// create snapshots for all clients
	for(int i = 0; i < MaxClients(); i++)
	{
		// Wait for ENTERGAME after a per-client map change. Early snapshots can make
		// the client render before it has rebuilt the map layers.
		if(m_aClients[i].m_State != CClient::STATE_INGAME || m_aClients[i].m_OverrideMapReloading)
			continue;

		// <FoxNet
		// A demo kept for later review must not inherit the send throttling below:
		// it needs a snapshot on every tick no matter what this client's connection
		// is doing. So the two decisions are kept apart - `SendSnap` still answers
		// "does this client get a snapshot now", `RecordDemo` answers "does the demo
		// get one", and the snapshot is built whenever either says yes. The send path
		// (delta base, packing, m_Snapshots) is untouched and only runs for `SendSnap`.
		//
		// 0.7 clients are the one exception: their snapshots may only be built on
		// global ticks, see the dbg_assert in CGameContext::OnSnap.
		// Set sv_demo_full_tick_rate 0 to go back to recording only what is sent.
		const bool RecordDemo = IsRecording(i) && (IsGlobalSnap || !IsSixup(i));

		// The rolling replay takes whatever is built anyway and only asks for global ticks
		const bool KeepReplay = m_pRunDemoRecorder && Config()->m_SvDemoReplayLength > 0;
		if(KeepReplay && !m_pRunDemoRecorder->IsReplayActive(i))
			StartReplay(i);
		else if(!KeepReplay)
			StopReplay(i);

		bool SendSnap = true;

		// this client is trying to recover, don't spam snapshots
		if(m_aClients[i].m_SnapRate == CClient::SNAPRATE_RECOVER && (Tick() % TickSpeed()) != 0)
			SendSnap = false;

		// this client is trying to recover, don't spam snapshots
		if(m_aClients[i].m_SnapRate == CClient::SNAPRATE_INIT && (Tick() % 10) != 0)
			SendSnap = false;

		// only allow clients with forced high bandwidth on spectate to receive snapshots on non-global ticks
		if(!IsGlobalSnap && !(m_aClients[i].m_ForceHighBandwidthOnSpectate && GameServer()->IsClientHighBandwidth(i)))
		{
			if(IsSixup(i) || !m_aClients[i].m_HighBandwidth)
				SendSnap = false;
		}

		if(!SendSnap && !(RecordDemo && Config()->m_SvDemoFullTickRate) && !(KeepReplay && IsGlobalSnap))
			continue;
		// FoxNet>

		{
			m_SnapshotBuilder.Init(m_aClients[i].m_Sixup);

			// only snap events on global ticks
			GameServer()->OnSnap(i, IsGlobalSnap, RecordDemo || KeepReplay);

			// finish snapshot
			CSnapshotBuffer Data;
			int SnapshotSize = m_SnapshotBuilder.Finish(&Data);

			if(m_aDemoRecorder[i].IsRecording())
			{
				// write snapshot
				m_aDemoRecorder[i].RecordSnapshot(Tick(), Data.AsSnapshot(), SnapshotSize);
			}
			if(m_pRunDemoRecorder)
				m_pRunDemoRecorder->Snapshot(i, Tick(), Data.AsSnapshot(), SnapshotSize);

			// <FoxNet
			// recording-only tick: nothing below may run, it is all send path
			if(!SendSnap)
				continue;
			// FoxNet>

			int Crc = Data.AsSnapshot()->Crc();

			// Remove old snapshots. Only the last acked snapshot
			// is still needed as delta base, keep at most 3
			// seconds worth for clients that aren't acking.
			//
			// This also works for the sentinel value -1 of
			// `m_LastAckedSnapshot` (before the first ack):
			// the max then falls back to the 3 second cap.
			m_aClients[i].m_Snapshots.PurgeUntil(std::max(m_CurrentGameTick - TickSpeed() * 3, m_aClients[i].m_LastAckedSnapshot));

			// save the snapshot
			m_aClients[i].m_Snapshots.Add(m_CurrentGameTick, time_get(), SnapshotSize, Data.AsSnapshot(), 0, nullptr);

			// find snapshot that we can perform delta against
			int DeltaTick = -1;
			const CSnapshot *pDeltashot = CSnapshot::EmptySnapshot();
			{
				int DeltashotSize;
				if(m_aClients[i].m_LastAckedSnapshot >= MIN_TICK)
				{
					DeltashotSize = m_aClients[i].m_Snapshots.Get(m_aClients[i].m_LastAckedSnapshot, nullptr, &pDeltashot, nullptr);
				}
				else
				{
					DeltashotSize = -1;
				}
				if(DeltashotSize >= 0)
				{
					DeltaTick = m_aClients[i].m_LastAckedSnapshot;
				}
				else
				{
					// no acked package found, force client to recover rate
					if(m_aClients[i].m_SnapRate == CClient::SNAPRATE_FULL)
						m_aClients[i].m_SnapRate = CClient::SNAPRATE_RECOVER;
				}
			}

			// create delta
			CSnapshotDelta *const pSnapshotDelta = IsSixup(i) ? &m_SnapshotDeltaSixup : &m_SnapshotDelta;
			CSnapshotDeltaBuffer DeltaData;
			int DeltaSize = pSnapshotDelta->CreateDelta(pDeltashot, Data.AsSnapshot(), &DeltaData);

			if(DeltaSize)
			{
				// compress it
				const int MaxSize = MAX_SNAPSHOT_PACKSIZE;

				char aCompData[CSnapshot::MAX_SIZE];
				SnapshotSize = CVariableInt::Compress(DeltaData.m_aData, DeltaSize, aCompData, sizeof(aCompData));
				const int NumPackets = (SnapshotSize + MaxSize - 1) / MaxSize;
				if(SnapshotSize < 0 || NumPackets > CSnapshot::MAX_PARTS)
				{
					// the client cannot receive this snapshot, it will keep acking the old one
					log_error("server", "snapshot for client %d is too large to send, delta_size=%d packed_size=%d", i, DeltaSize, SnapshotSize);
					continue;
				}

				for(int n = 0, Left = SnapshotSize; Left > 0; n++)
				{
					int Chunk = Left < MaxSize ? Left : MaxSize;
					Left -= Chunk;

					if(NumPackets == 1)
					{
						CMsgPacker Msg(NETMSG_SNAPSINGLE, true);
						Msg.AddInt(m_CurrentGameTick);
						Msg.AddInt(m_CurrentGameTick - DeltaTick);
						Msg.AddInt(Crc);
						Msg.AddInt(Chunk);
						Msg.AddRaw(&aCompData[n * MaxSize], Chunk);
						SendMsg(&Msg, MSGFLAG_FLUSH, i);
					}
					else
					{
						CMsgPacker Msg(NETMSG_SNAP, true);
						Msg.AddInt(m_CurrentGameTick);
						Msg.AddInt(m_CurrentGameTick - DeltaTick);
						Msg.AddInt(NumPackets);
						Msg.AddInt(n);
						Msg.AddInt(Crc);
						Msg.AddInt(Chunk);
						Msg.AddRaw(&aCompData[n * MaxSize], Chunk);
						SendMsg(&Msg, MSGFLAG_FLUSH, i);
					}
				}
			}
			else
			{
				CMsgPacker Msg(NETMSG_SNAPEMPTY, true);
				Msg.AddInt(m_CurrentGameTick);
				Msg.AddInt(m_CurrentGameTick - DeltaTick);
				SendMsg(&Msg, MSGFLAG_FLUSH, i);
			}
		}
	}

	if(IsGlobalSnap)
	{
		GameServer()->OnPostGlobalSnap();
	}
}

int CServer::ClientRejoinCallback(int ClientId, void *pUser, bool Sixup, bool VanillaAuth)
{
	CServer *pThis = (CServer *)pUser;

	if(!pThis->m_aClients[ClientId].IsKnownToGame())
	{
		DelClientCallback(ClientId, "reconnect", pUser);
		if(VanillaAuth)
			return NewClientNoAuthCallback(ClientId, pUser);
		return NewClientCallback(ClientId, pUser, Sixup);
	}

	pThis->m_aClients[ClientId].m_AuthKey = -1;
	pThis->m_aClients[ClientId].m_pRconCmdToSend = nullptr;
	pThis->m_aClients[ClientId].m_MaplistEntryToSend = CClient::MAPLIST_UNINITIALIZED;
	pThis->m_aClients[ClientId].m_DDNetVersion = VERSION_NONE;
	pThis->m_aClients[ClientId].m_GotDDNetVersionPacket = false;
	pThis->m_aClients[ClientId].m_DDNetVersionSettled = false;

	pThis->m_aClients[ClientId].Reset();
	// Keep game slot
	pThis->m_aClients[ClientId].m_IngameBeforeRejoin = true;
	pThis->m_aClients[ClientId].m_State = CClient::STATE_CONNECTING;
	pThis->m_aClients[ClientId].m_Sixup = Sixup;

	pThis->GameServer()->TeehistorianRecordPlayerRejoin(ClientId);
	pThis->Antibot()->OnEngineClientDrop(ClientId, "rejoin");
	pThis->Antibot()->OnEngineClientJoin(ClientId);

	pThis->SendRconType(ClientId, pThis->m_AuthManager.NumNonDefaultKeys() > 0);
	pThis->SendCapabilities(ClientId);
	pThis->SendMap(ClientId);

	// <FoxNet
	pThis->SendFoxnetInfo(ClientId);
	// FoxNet>
	return 0;
}

int CServer::NewClientNoAuthCallback(int ClientId, void *pUser)
{
	CServer *pThis = (CServer *)pUser;

	pThis->m_aClients[ClientId].m_State = CClient::STATE_CONNECTING;
	pThis->m_aClients[ClientId].m_DnsblState = EDnsblState::NONE;
	pThis->m_aClients[ClientId].m_pDnsblLookup = nullptr;
	pThis->m_aClients[ClientId].m_aName[0] = 0;
	pThis->m_aClients[ClientId].m_aClan[0] = 0;
	pThis->m_aClients[ClientId].m_Country = CountryCode::DEFAULT;
	pThis->m_aClients[ClientId].m_AuthKey = -1;
	pThis->m_aClients[ClientId].m_AuthTries = 0;
	pThis->m_aClients[ClientId].m_AuthHidden = false;
	pThis->m_aClients[ClientId].m_pRconCmdToSend = nullptr;
	pThis->m_aClients[ClientId].m_MaplistEntryToSend = CClient::MAPLIST_UNINITIALIZED;
	pThis->m_aClients[ClientId].m_ShowIps = false;
	pThis->m_aClients[ClientId].m_DebugDummy = false;
	pThis->m_aClients[ClientId].m_ForceHighBandwidthOnSpectate = false;
	pThis->m_aClients[ClientId].m_DDNetVersion = VERSION_NONE;
	pThis->m_aClients[ClientId].m_GotDDNetVersionPacket = false;
	pThis->m_aClients[ClientId].m_DDNetVersionSettled = false;
	pThis->m_aClients[ClientId].Reset();
	pThis->m_aClients[ClientId].m_PreauthStartTime = 0;

	pThis->GameServer()->TeehistorianRecordPlayerJoin(ClientId, false);
	pThis->Antibot()->OnEngineClientJoin(ClientId);

	// <FoxNet
	pThis->m_aClients[ClientId].ResetContent();
	pThis->SendFoxnetInfo(ClientId);
	// FoxNet>

	pThis->SendCapabilities(ClientId);
	pThis->SendMap(ClientId);
#if defined(CONF_FAMILY_UNIX)
	pThis->SendConnLoggingCommand(OPEN_SESSION, pThis->ClientAddr(ClientId));
#endif
	return 0;
}

int CServer::NewClientCallback(int ClientId, void *pUser, bool Sixup)
{
	CServer *pThis = (CServer *)pUser;
	pThis->m_aClients[ClientId].m_State = CClient::STATE_PREAUTH;
	pThis->m_aClients[ClientId].m_DnsblState = EDnsblState::NONE;
	pThis->m_aClients[ClientId].m_pDnsblLookup = nullptr;
	pThis->m_aClients[ClientId].m_aName[0] = 0;
	pThis->m_aClients[ClientId].m_aClan[0] = 0;
	pThis->m_aClients[ClientId].m_Country = CountryCode::DEFAULT;
	pThis->m_aClients[ClientId].m_AuthKey = -1;
	pThis->m_aClients[ClientId].m_AuthTries = 0;
	pThis->m_aClients[ClientId].m_AuthHidden = false;
	pThis->m_aClients[ClientId].m_pRconCmdToSend = nullptr;
	pThis->m_aClients[ClientId].m_MaplistEntryToSend = CClient::MAPLIST_UNINITIALIZED;
	pThis->m_aClients[ClientId].m_Traffic = 0;
	pThis->m_aClients[ClientId].m_TrafficSince = 0;
	pThis->m_aClients[ClientId].m_ShowIps = false;
	pThis->m_aClients[ClientId].m_DebugDummy = false;
	pThis->m_aClients[ClientId].m_ForceHighBandwidthOnSpectate = false;
	pThis->m_aClients[ClientId].m_DDNetVersion = VERSION_NONE;
	pThis->m_aClients[ClientId].m_GotDDNetVersionPacket = false;
	pThis->m_aClients[ClientId].m_DDNetVersionSettled = false;
	pThis->m_aClients[ClientId].Reset();
	pThis->m_aClients[ClientId].m_PreauthStartTime = time_get();
	pThis->m_aClients[ClientId].m_Sixup = Sixup;

	pThis->GameServer()->TeehistorianRecordPlayerJoin(ClientId, Sixup);
	pThis->Antibot()->OnEngineClientJoin(ClientId);

#if defined(CONF_FAMILY_UNIX)
	pThis->SendConnLoggingCommand(OPEN_SESSION, pThis->ClientAddr(ClientId));
#endif
	// <FoxNet
	pThis->m_aClients[ClientId].ResetContent();
	pThis->SendFoxnetInfo(ClientId);
	// FoxNet>
	return 0;
}

void CServer::InitDnsbl(int ClientId)
{
	NETADDR Addr = *ClientAddr(ClientId);

	//TODO: support ipv6
	if(Addr.type != NETTYPE_IPV4)
		return;

	// build dnsbl host lookup
	char aBuf[256];
	if(Config()->m_SvDnsblKey[0] == '\0')
	{
		// without key
		str_format(aBuf, sizeof(aBuf), "%d.%d.%d.%d.%s", Addr.ip[3], Addr.ip[2], Addr.ip[1], Addr.ip[0], Config()->m_SvDnsblHost);
	}
	else
	{
		// with key
		str_format(aBuf, sizeof(aBuf), "%s.%d.%d.%d.%d.%s", Config()->m_SvDnsblKey, Addr.ip[3], Addr.ip[2], Addr.ip[1], Addr.ip[0], Config()->m_SvDnsblHost);
	}

	m_aClients[ClientId].m_pDnsblLookup = std::make_shared<CHostLookup>(aBuf, NETTYPE_IPV4);
	Engine()->AddJob(m_aClients[ClientId].m_pDnsblLookup);
	m_aClients[ClientId].m_DnsblState = EDnsblState::PENDING;
}

#ifdef CONF_FAMILY_UNIX
void CServer::SendConnLoggingCommand(CONN_LOGGING_CMD Cmd, const NETADDR *pAddr)
{
	if(!Config()->m_SvConnLoggingServer[0] || !m_ConnLoggingSocketCreated)
		return;

	// pack the data and send it
	unsigned char aData[23] = {0};
	aData[0] = Cmd;
	mem_copy(&aData[1], &pAddr->type, 4);
	mem_copy(&aData[5], pAddr->ip, 16);
	mem_copy(&aData[21], &pAddr->port, 2);

	net_unix_send(m_ConnLoggingSocket, &m_ConnLoggingDestAddr, aData, sizeof(aData));
}
#endif

int CServer::DelClientCallback(int ClientId, const char *pReason, void *pUser)
{
	CServer *pThis = (CServer *)pUser;

	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "client dropped. cid=%d addr=<{%s}> reason='%s'", ClientId, pThis->ClientAddrString(ClientId, true), pReason);
	pThis->Console()->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "server", aBuf);

#if defined(CONF_FAMILY_UNIX)
	// Make copy of address because the client slot will be empty at the end of the function
	const NETADDR Addr = *pThis->ClientAddr(ClientId);
#endif

	// Notify the game about the drop. During a map change there is no player
	// object yet, but the game must still be allowed to release persistent data.
	if(pThis->GameServer()->PlayerExists(ClientId))
		pThis->GameServer()->OnClientDrop(ClientId, pReason);
	else if(pThis->m_aClients[ClientId].m_HasPersistentData)
		pThis->GameServer()->OnClientDataDrop(ClientId, pThis->m_aClients[ClientId].m_pPersistentData);
	if(pThis->m_pRunDemoRecorder)
		pThis->m_pRunDemoRecorder->Abort(ClientId);
	pThis->m_aLastRunDemoUploadTick[ClientId] = 0;
	pThis->m_aLastReportDemoTick[ClientId] = 0;
	pThis->m_aLastModerationDemoTick[ClientId] = 0;

	str_copy(pThis->m_aDroppingName, pThis->m_aClients[ClientId].m_aName);
	pThis->m_aClients[ClientId].m_State = CClient::STATE_EMPTY;
	pThis->m_aClients[ClientId].m_DnsblState = EDnsblState::NONE;
	pThis->m_aClients[ClientId].m_pDnsblLookup = nullptr;
	pThis->m_aClients[ClientId].m_aName[0] = 0;
	pThis->m_aClients[ClientId].m_aClan[0] = 0;
	pThis->m_aClients[ClientId].m_Country = CountryCode::DEFAULT;
	pThis->m_aClients[ClientId].m_AuthKey = -1;
	pThis->m_aClients[ClientId].m_AuthTries = 0;
	pThis->m_aClients[ClientId].m_AuthHidden = false;
	pThis->m_aClients[ClientId].m_pRconCmdToSend = nullptr;
	pThis->m_aClients[ClientId].m_MaplistEntryToSend = CClient::MAPLIST_UNINITIALIZED;
	pThis->m_aClients[ClientId].m_Traffic = 0;
	pThis->m_aClients[ClientId].m_TrafficSince = 0;
	pThis->m_aClients[ClientId].m_PreauthStartTime = 0;
	pThis->m_aClients[ClientId].m_ShowIps = false;
	pThis->m_aClients[ClientId].m_DebugDummy = false;
	pThis->m_aClients[ClientId].m_ForceHighBandwidthOnSpectate = false;
	pThis->m_aPrevStates[ClientId] = CClient::STATE_EMPTY;
	pThis->m_aClients[ClientId].m_Snapshots.PurgeAll();
	pThis->m_aClients[ClientId].m_Sixup = false;
	pThis->m_aClients[ClientId].m_RedirectDropTime = 0;
	pThis->m_aClients[ClientId].m_IngameBeforeRejoin = false;
	pThis->m_aClients[ClientId].m_HasPersistentData = false;

	pThis->GameServer()->TeehistorianRecordPlayerDrop(ClientId, pReason);
	pThis->Antibot()->OnEngineClientDrop(ClientId, pReason);
	// The antibot can still send a demo while the client drops
	pThis->StopReplay(ClientId);
	pThis->m_aLastAntibotDemoTick[ClientId] = 0;
#if defined(CONF_FAMILY_UNIX)
	pThis->SendConnLoggingCommand(CLOSE_SESSION, &Addr);
#endif
	// <FoxNet
	pThis->m_aClients[ClientId].ResetContent();
	// FoxNet>
	return 0;
}

void CServer::SendRconType(int ClientId, bool UsernameReq)
{
	CMsgPacker Msg(NETMSG_RCONTYPE, true);
	Msg.AddInt(UsernameReq);
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::SendCapabilities(int ClientId)
{
	CMsgPacker Msg(NETMSG_CAPABILITIES, true);
	Msg.AddInt(SERVERCAP_CURVERSION); // version
	// <FoxNet
	int Flags = SERVERCAPFLAG_DDNET | SERVERCAPFLAG_CHATTIMEOUTCODE | SERVERCAPFLAG_ANYPLAYERFLAG | SERVERCAPFLAG_PINGEX | SERVERCAPFLAG_SYNCWEAPONINPUT;
	if(g_Config.m_SvAllowDummy)
		Flags |= SERVERCAPFLAG_ALLOWDUMMY;
	// FoxNet>
	Msg.AddInt(Flags); // flags
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::SendMap(int ClientId)
{
	int MapType = IsSixup(ClientId) ? MAP_TYPE_SIXUP : MAP_TYPE_SIX;
	{
		CMsgPacker Msg(NETMSG_MAP_DETAILS, true);
		Msg.AddString(GameServer()->Map()->BaseName(), 0);
		Msg.AddRaw(&m_aCurrentMapSha256[MapType].data, sizeof(m_aCurrentMapSha256[MapType].data));
		Msg.AddInt(m_aCurrentMapCrc[MapType]);
		Msg.AddInt(m_aCurrentMapSize[MapType]);
		if(m_aMapDownloadUrl[0])
		{
			Msg.AddString(m_aMapDownloadUrl, 0);
		}
		else
		{
			Msg.AddString("", 0);
		}
		SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
	}
	{
		CMsgPacker Msg(NETMSG_MAP_CHANGE, true);
		Msg.AddString(GameServer()->Map()->BaseName(), 0);
		Msg.AddInt(m_aCurrentMapCrc[MapType]);
		Msg.AddInt(m_aCurrentMapSize[MapType]);
		if(MapType == MAP_TYPE_SIXUP)
		{
			Msg.AddInt(Config()->m_SvMapWindow);
			Msg.AddInt(NET_MAX_CHUNK_SIZE - 128);
			Msg.AddRaw(m_aCurrentMapSha256[MapType].data, sizeof(m_aCurrentMapSha256[MapType].data));
		}
		SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
	}

	m_aClients[ClientId].m_NextMapChunk = 0;
	m_aClients[ClientId].m_NumMapChunks = 0;
}

void CServer::SendMapData(int ClientId, int Chunk)
{
	int MapType = IsSixup(ClientId) ? MAP_TYPE_SIXUP : MAP_TYPE_SIX;

	// Use per-client override if present, else fall back to current map
	const bool HasOverride = ClientId >= 0 && m_aClients[ClientId].m_OverrideMapActive && m_aClients[ClientId].m_aOverrideMapName[0];
	const unsigned char *pMapData = m_apCurrentMapData[MapType];
	unsigned int MapSize = m_aCurrentMapSize[MapType];
	unsigned int MapCrc = m_aCurrentMapCrc[MapType];

	if(HasOverride)
	{
		if(m_aClients[ClientId].m_pVisualMapData)
		{
			pMapData = m_aClients[ClientId].m_pVisualMapData;
			MapSize = m_aClients[ClientId].m_VisualMapSize;
			MapCrc = m_aClients[ClientId].m_VisualMapCrc;
		}
		else
		{
			// Resolved per chunk instead of held as a pointer: if the map unloads mid download the
			// lookup just fails and the request is dropped, rather than reading a freed buffer
			SHA256_DIGEST Sha;
			if(!GameServer()->MapData(m_aClients[ClientId].m_aOverrideMapName, MapType == MAP_TYPE_SIXUP, &pMapData, &MapSize, &Sha, &MapCrc))
				return;
		}
	}

	unsigned int ChunkSize = NET_MAX_CHUNK_SIZE - 128;
	unsigned int Offset = Chunk * ChunkSize;
	int Last = 0;

	// drop faulty map data requests
	if(Chunk < 0 || Offset > MapSize)
		return;

	// a client can ask for the same chunk any number of times
	CClient &Client = m_aClients[ClientId];
	const unsigned int NumChunks = (MapSize + ChunkSize - 1) / ChunkSize;
	if(Client.m_NumMapChunks >= (int)(2 * NumChunks))
		return;
	Client.m_NumMapChunks++;

	if(Offset + ChunkSize >= MapSize)
	{
		ChunkSize = MapSize - Offset;
		Last = 1;
	}

	CMsgPacker Msg(NETMSG_MAP_DATA, true);
	if(MapType == MAP_TYPE_SIX)
	{
		Msg.AddInt(Last);
		Msg.AddInt(MapCrc);
		Msg.AddInt(Chunk);
		Msg.AddInt(ChunkSize);
	}
	Msg.AddRaw(&pMapData[Offset], ChunkSize);
	SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);

	if(Config()->m_Debug)
	{
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "sending chunk %d with size %d (%s)", Chunk, ChunkSize, HasOverride ? "override" : "current");
		Console()->Print(IConsole::OUTPUT_LEVEL_DEBUG, "server", aBuf);
	}
}

void CServer::SendMapReload(int ClientId)
{
	CMsgPacker Msg(NETMSG_MAP_RELOAD, true);
	SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
}

void CServer::SendConnectionReady(int ClientId)
{
	CMsgPacker Msg(NETMSG_CON_READY, true);
	SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
}

void CServer::SendRconLine(int ClientId, const char *pLine)
{
	CMsgPacker Msg(NETMSG_RCON_LINE, true);
	Msg.AddString(pLine, 512);
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::SendRconLogLine(int ClientId, const CLogMessage *pMessage)
{
	char aLine[sizeof(CLogMessage().m_aLine)];
	char aLineWithoutIps[sizeof(CLogMessage().m_aLine)];
	StrHideIps(pMessage->m_aLine, aLine, sizeof(aLine), aLineWithoutIps, sizeof(aLineWithoutIps));

	if(ClientId == -1)
	{
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(m_aClients[i].m_State != CClient::STATE_EMPTY && IsRconAuthedAdmin(i))
				SendRconLine(i, m_aClients[i].m_ShowIps ? aLine : aLineWithoutIps);
		}
	}
	else
	{
		if(m_aClients[ClientId].m_State != CClient::STATE_EMPTY)
			SendRconLine(ClientId, m_aClients[ClientId].m_ShowIps ? aLine : aLineWithoutIps);
	}
}

void CServer::SendRconCmdAdd(const IConsole::ICommandInfo *pCommandInfo, int ClientId)
{
	CMsgPacker Msg(NETMSG_RCON_CMD_ADD, true);
	Msg.AddString(pCommandInfo->Name(), IConsole::TEMPCMD_NAME_LENGTH);
	Msg.AddString(pCommandInfo->Help(), IConsole::TEMPCMD_HELP_LENGTH);
	Msg.AddString(pCommandInfo->Params(), IConsole::TEMPCMD_PARAMS_LENGTH);
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::SendRconCmdRem(const IConsole::ICommandInfo *pCommandInfo, int ClientId)
{
	CMsgPacker Msg(NETMSG_RCON_CMD_REM, true);
	Msg.AddString(pCommandInfo->Name(), IConsole::TEMPCMD_NAME_LENGTH);
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::SendRconCmdGroupStart(int ClientId)
{
	CMsgPacker Msg(NETMSG_RCON_CMD_GROUP_START, true);
	Msg.AddInt(NumRconCommands(ClientId));
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::SendRconCmdGroupEnd(int ClientId)
{
	CMsgPacker Msg(NETMSG_RCON_CMD_GROUP_END, true);
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

int CServer::NumRconCommands(int ClientId)
{
	int Num = 0;
	for(const IConsole::ICommandInfo *pCmd = Console()->FirstCommandInfo(ClientId, CFGFLAG_SERVER);
		pCmd; pCmd = Console()->NextCommandInfo(pCmd, ClientId, CFGFLAG_SERVER))
	{
		Num++;
	}
	return Num;
}

void CServer::UpdateClientRconCommands()
{
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		CClient &Client = m_aClients[ClientId];
		if(Client.m_State != CClient::STATE_EMPTY && IsRconAuthed(ClientId))
		{
			for(int i = 0; i < MAX_RCONCMD_SEND && Client.m_pRconCmdToSend; ++i)
			{
				SendRconCmdAdd(Client.m_pRconCmdToSend, ClientId);
				Client.m_pRconCmdToSend = Console()->NextCommandInfo(Client.m_pRconCmdToSend, ClientId, CFGFLAG_SERVER);
				if(Client.m_pRconCmdToSend == nullptr)
				{
					SendRconCmdGroupEnd(ClientId);
					break;
				}
			}
		}
	}
}

CServer::CMaplistEntry::CMaplistEntry(const char *pName)
{
	str_copy(m_aName, pName);
}

bool CServer::CMaplistEntry::operator<(const CMaplistEntry &Other) const
{
	return str_comp_filenames(m_aName, Other.m_aName) < 0;
}

void CServer::SendMaplistGroupStart(int ClientId)
{
	CMsgPacker Msg(NETMSG_MAPLIST_GROUP_START, true);
	Msg.AddInt(m_vMaplistEntries.size());
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::SendMaplistGroupEnd(int ClientId)
{
	CMsgPacker Msg(NETMSG_MAPLIST_GROUP_END, true);
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

void CServer::UpdateClientMaplistEntries(int ClientId)
{
	CClient &Client = m_aClients[ClientId];
	if(Client.m_State != CClient::STATE_INGAME ||
		!IsRconAuthed(ClientId) ||
		Client.m_Sixup ||
		Client.m_pRconCmdToSend != nullptr || // wait for command sending
		Client.m_MaplistEntryToSend == CClient::MAPLIST_DISABLED ||
		Client.m_MaplistEntryToSend == CClient::MAPLIST_DONE)
	{
		return;
	}

	if(Client.m_MaplistEntryToSend == CClient::MAPLIST_UNINITIALIZED)
	{
		static const char *const MAP_COMMANDS[] = {"sv_map", "change_map"};
		const IConsole::EAccessLevel AccessLevel = ConsoleAccessLevel(ClientId);
		const bool MapCommandAllowed = std::any_of(std::begin(MAP_COMMANDS), std::end(MAP_COMMANDS), [&](const char *pMapCommand) {
			const IConsole::ICommandInfo *pInfo = Console()->GetCommandInfo(pMapCommand, CFGFLAG_SERVER, false);
			dbg_assert(pInfo != nullptr, "Map command not found");
			return AccessLevel <= pInfo->GetAccessLevel();
		});
		if(MapCommandAllowed)
		{
			Client.m_MaplistEntryToSend = 0;
			SendMaplistGroupStart(ClientId);
		}
		else
		{
			Client.m_MaplistEntryToSend = CClient::MAPLIST_DISABLED;
			return;
		}
	}

	if((size_t)Client.m_MaplistEntryToSend < m_vMaplistEntries.size())
	{
		CMsgPacker Msg(NETMSG_MAPLIST_ADD, true);
		int Limit = NET_MAX_CHUNK_SIZE - 128;
		while((size_t)Client.m_MaplistEntryToSend < m_vMaplistEntries.size())
		{
			// Space for null termination not included in Limit
			const int SizeBefore = Msg.Size();
			Msg.AddString(m_vMaplistEntries[Client.m_MaplistEntryToSend].m_aName, Limit - 1, false);
			if(Msg.Error())
			{
				break;
			}
			Limit -= Msg.Size() - SizeBefore;
			if(Limit <= 1)
			{
				break;
			}
			++Client.m_MaplistEntryToSend;
		}
		SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
	}

	if((size_t)Client.m_MaplistEntryToSend >= m_vMaplistEntries.size())
	{
		SendMaplistGroupEnd(ClientId);
		Client.m_MaplistEntryToSend = CClient::MAPLIST_DONE;
	}
}

static inline int MsgFromSixup(int Msg, bool System)
{
	if(System)
	{
		if(Msg == NETMSG_INFO)
			;
		else if(Msg >= 14 && Msg <= 15)
			Msg += 11;
		else if(Msg >= 18 && Msg <= 28)
			Msg = NETMSG_READY + Msg - 18;
		else if(Msg < OFFSET_UUID)
			return -1;
	}

	return Msg;
}

bool CServer::CheckReservedSlotAuth(int ClientId, const char *pPassword)
{
	if(Config()->m_SvReservedSlotsPass[0] && !str_comp(Config()->m_SvReservedSlotsPass, pPassword))
	{
		log_info("server", "ClientId=%d joining reserved slot with reserved slots password", ClientId);
		return true;
	}

	if(!str_comp(Config()->m_SvReservedSlotsAuthLevel, "4"))
	{
		return false;
	}
	if(Config()->m_SvReservedSlotsAuthLevel[0] == '\0')
	{
		return false;
	}

	// "^([^:]*):(.*)$"
	const char *pInnerPassword = str_find(pPassword, ":");
	if(pInnerPassword == nullptr)
	{
		return false;
	}
	char aName[sizeof(Config()->m_Password)];
	str_truncate(aName, sizeof(aName), pPassword, pInnerPassword - pPassword);
	int Slot = m_AuthManager.FindKey(aName);
	const char *pMinAuthLevel = Config()->m_SvReservedSlotsAuthLevel;
	std::optional<int> MinAuthLevel = CAuthManager::RoleNameToAuthLevel(pMinAuthLevel);
	if(!MinAuthLevel.has_value())
	{
		if(str_comp(pMinAuthLevel, "1") == 0)
		{
			MinAuthLevel = AUTHED_HELPER;
		}
		else if(str_comp(pMinAuthLevel, "2") == 0)
		{
			MinAuthLevel = AUTHED_MOD;
		}
		else if(str_comp(pMinAuthLevel, "3") == 0)
		{
			MinAuthLevel = AUTHED_ADMIN;
		}
	}
	if(!MinAuthLevel.has_value())
	{
		return false;
	}

	if(m_AuthManager.CheckKey(Slot, pInnerPassword + 1) && m_AuthManager.KeyLevel(Slot) >= MinAuthLevel.value())
	{
		log_info("server", "ClientId=%d joining reserved slot with key='%s'", ClientId, m_AuthManager.KeyIdent(Slot));
		return true;
	}
	return false;
}

bool CServer::TakePreInputBudget(int ClientId)
{
	// nothing stops a client from sending more than one input per tick
	CClient &Client = m_aClients[ClientId];
	if(Client.m_PreInputsTick != Tick())
	{
		Client.m_PreInputsTick = Tick();
		Client.m_NumPreInputs = 0;
	}
	if(Config()->m_SvMaxPreInputsPerTick != 0 &&
		Client.m_NumPreInputs >= Config()->m_SvMaxPreInputsPerTick)
	{
		return false;
	}
	Client.m_NumPreInputs++;
	return true;
}

void CServer::ProcessClientPacket(CNetChunk *pPacket)
{
	int ClientId = pPacket->m_ClientId;
	CUnpacker Unpacker;
	Unpacker.Reset(pPacket->m_pData, pPacket->m_DataSize);
	CMsgPacker Packer(NETMSG_EX, true);

	// unpack msgid and system flag
	int Msg;
	bool Sys;

	int Result = UnpackMessageId(&Msg, &Sys, &Unpacker, &Packer);
	if(Result == UNPACKMESSAGE_ERROR)
	{
		return;
	}

	if(m_aClients[ClientId].m_Sixup && (Msg = MsgFromSixup(Msg, Sys)) < 0)
	{
		return;
	}

	if(Config()->m_SvNetlimit && Msg != NETMSG_REQUEST_MAP_DATA)
	{
		// <FoxNet
		if(!ClientSlotEmpty(ClientId) && !IsRconAuthed(ClientId))
		{
			// FoxNet>
			int64_t Now = time_get();
			int64_t Diff = Now - m_aClients[ClientId].m_TrafficSince;
			double Alpha = Config()->m_SvNetlimitAlpha / 100.0;
			double Limit = (double)(Config()->m_SvNetlimit * 1024) / time_freq();

			if(m_aClients[ClientId].m_Traffic > Limit)
			{
				m_NetServer.NetBan()->BanAddr(&pPacket->m_Address, 600, "Stressing network", false);
				return;
			}
			if(Diff > 100)
			{
				m_aClients[ClientId].m_Traffic = (Alpha * ((double)pPacket->m_DataSize / Diff)) + (1.0 - Alpha) * m_aClients[ClientId].m_Traffic;
				m_aClients[ClientId].m_TrafficSince = Now;
			}
		}
	}

	if(Result == UNPACKMESSAGE_ANSWER)
	{
		SendMsg(&Packer, MSGFLAG_VITAL, ClientId);
	}

	{
		bool VitalFlag = (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0;
		bool NonVitalMsg = Sys && (Msg == NETMSG_INPUT || Msg == NETMSG_PING || Msg == NETMSG_PINGEX);
		if(!VitalFlag && !NonVitalMsg)
		{
			if(g_Config.m_Debug)
			{
				log_debug(
					"server",
					"strange message ClientId=%d msg=%d data_size=%d (missing vital flag)",
					ClientId,
					Msg,
					pPacket->m_DataSize);
			}
			return;
		}
	}

	if(Sys)
	{
		// system message
		if(Msg == NETMSG_CLIENTVER)
		{
			CUuid *pConnectionId = (CUuid *)Unpacker.GetRaw(sizeof(*pConnectionId));
			int DDNetVersion = Unpacker.GetInt();
			const char *pDDNetVersionStr = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			if(Unpacker.Error())
				return;

			OnNetMsgClientVer(ClientId, pConnectionId, DDNetVersion, pDDNetVersionStr);
		}
		else if(Msg == NETMSG_INFO)
		{
			const char *pVersion = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			if(Unpacker.Error())
				return;
			const char *pPassword = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			if(Unpacker.Error())
				pPassword = nullptr;

			OnNetMsgInfo(ClientId, pVersion, pPassword);
		}
		else if(Msg == NETMSG_REQUEST_MAP_DATA)
		{
			if(m_aClients[ClientId].m_State < CClient::STATE_CONNECTING)
				return;

			if(m_aClients[ClientId].m_Sixup)
			{
				for(int i = 0; i < Config()->m_SvMapWindow; i++)
				{
					SendMapData(ClientId, m_aClients[ClientId].m_NextMapChunk++);
				}
				return;
			}

			int Chunk = Unpacker.GetInt();
			if(Unpacker.Error())
			{
				return;
			}
			if(Chunk == 0)
			{
				m_aClients[ClientId].m_NextMapChunk = 0;
			}
			if(Chunk != m_aClients[ClientId].m_NextMapChunk || !Config()->m_SvFastDownload)
			{
				SendMapData(ClientId, Chunk);
				return;
			}

			if(Chunk == 0)
			{
				for(int i = 0; i < Config()->m_SvMapWindow; i++)
				{
					SendMapData(ClientId, i);
				}
			}
			SendMapData(ClientId, Config()->m_SvMapWindow + m_aClients[ClientId].m_NextMapChunk);
			m_aClients[ClientId].m_NextMapChunk++;
		}
		else if(Msg == NETMSG_READY)
		{
			OnNetMsgReady(ClientId);
		}
		else if(Msg == NETMSG_ENTERGAME)
		{
			OnNetMsgEnterGame(ClientId);
		}
		else if(Msg == NETMSG_INPUT)
		{
			if((pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0)
			{
				return;
			}
			if(m_aClients[ClientId].m_State != CClient::STATE_INGAME)
			{
				return;
			}

			const int LastAckedSnapshot = Unpacker.GetInt();
			if(Unpacker.Error() ||
				LastAckedSnapshot < -1 ||
				LastAckedSnapshot > Tick())
			{
				return;
			}

			int IntendedTick = Unpacker.GetInt();
			if(Unpacker.Error() ||
				IntendedTick < MIN_TICK ||
				IntendedTick > MAX_TICK)
			{
				return;
			}

			const int Size = Unpacker.GetInt();
			if(Unpacker.Error() ||
				Size % (int)sizeof(int32_t) != 0 ||
				Size / (int)sizeof(int32_t) < MIN_INPUT_SIZE ||
				Size / (int)sizeof(int32_t) > MAX_INPUT_SIZE)
			{
				return;
			}

			m_aClients[ClientId].m_LastAckedSnapshot = LastAckedSnapshot;
			if(m_aClients[ClientId].m_LastAckedSnapshot >= MIN_TICK)
			{
				m_aClients[ClientId].m_SnapRate = CClient::SNAPRATE_FULL;

				int64_t TagTime;
				if(m_aClients[ClientId].m_Snapshots.Get(m_aClients[ClientId].m_LastAckedSnapshot, &TagTime, nullptr, nullptr) >= 0)
				{
					m_aClients[ClientId].m_Latency = (int)(((time_get() - TagTime) * 1000) / time_freq());
				}
			}

			// add message to report the input timing
			// skip packets that are old
			if(IntendedTick > m_aClients[ClientId].m_LastInputTick)
			{
				const int TimeLeft = (TickStartTime(IntendedTick) - time_get()) / (time_freq() / 1000);

				CMsgPacker Msgp(NETMSG_INPUTTIMING, true);
				Msgp.AddInt(IntendedTick);
				Msgp.AddInt(TimeLeft);
				SendMsg(&Msgp, 0, ClientId);
			}
			m_aClients[ClientId].m_LastInputTick = IntendedTick;

			IntendedTick = std::max(IntendedTick, Tick() + 1);

			int aInputData[MAX_INPUT_SIZE];
			for(int i = 0; i < Size / (int)sizeof(int32_t); i++)
			{
				aInputData[i] = Unpacker.GetInt();
			}
			if(Unpacker.Error())
			{
				return;
			}

			CClient::CInput *pInput = &m_aClients[ClientId].m_aInputs[m_aClients[ClientId].m_CurrentInput];
			pInput->m_GameTick = IntendedTick;
			mem_copy(pInput->m_aData, aInputData, Size);

			// Bound before the pre-input relay below, so that the other clients predict
			// with the same input as this server uses
			GameServer()->OnClientPrepareInput(ClientId, pInput->m_aData);

			if(g_Config.m_SvPreInput &&
				IntendedTick <= Tick() + 4 * TickSpeed() + 1 &&
				TakePreInputBudget(ClientId))
			{
				// send preinputs of ClientId to valid clients
				bool aPreInputClients[MAX_CLIENTS] = {};
				GameServer()->PreInputClients(ClientId, aPreInputClients);

				CNetMsg_Sv_PreInput PreInput = {};
				mem_zero(&PreInput, sizeof(PreInput));
				CNetObj_PlayerInput *pInputData = (CNetObj_PlayerInput *)&pInput->m_aData;

				PreInput.m_Direction = pInputData->m_Direction;
				PreInput.m_Jump = pInputData->m_Jump;
				PreInput.m_Fire = pInputData->m_Fire;
				PreInput.m_Hook = pInputData->m_Hook;
				PreInput.m_WantedWeapon = pInputData->m_WantedWeapon;
				PreInput.m_NextWeapon = pInputData->m_NextWeapon;
				PreInput.m_PrevWeapon = pInputData->m_PrevWeapon;

				if(mem_comp(&m_aClients[ClientId].m_LastPreInput, &PreInput, sizeof(CNetMsg_Sv_PreInput)) != 0)
				{
					m_aClients[ClientId].m_LastPreInput = PreInput;

					PreInput.m_Owner = ClientId;
					PreInput.m_IntendedTick = IntendedTick;

					// target angle isn't updated all the time to save bandwidth
					PreInput.m_TargetX = pInputData->m_TargetX;
					PreInput.m_TargetY = pInputData->m_TargetY;

					for(int Id = 0; Id < MAX_CLIENTS; Id++)
					{
						if(!aPreInputClients[Id])
							continue;
						if(m_aClients[Id].m_SnapRate != CClient::SNAPRATE_FULL)
							continue;

						if(!Translate(PreInput.m_Owner, Id))
							continue;

						SendPackMsg(&PreInput, MSGFLAG_FLUSH | MSGFLAG_NORECORD, Id);
						// Reset for others after translating and sending
						PreInput.m_Owner = ClientId;
					}
				}
			}

			mem_copy(m_aClients[ClientId].m_LatestInput.m_aData, pInput->m_aData, sizeof(m_aClients[ClientId].m_LatestInput.m_aData));

			m_aClients[ClientId].m_CurrentInput++;
			m_aClients[ClientId].m_CurrentInput %= 200;

			// call the mod with the fresh input data
			GameServer()->OnClientDirectInput(ClientId, m_aClients[ClientId].m_LatestInput.m_aData);
		}
		else if(Msg == NETMSG_RCON_CMD)
		{
			const char *pCmd = Unpacker.GetString();
			if(Unpacker.Error())
				return;

			OnNetMsgRconCmd(ClientId, pCmd);
		}
		else if(Msg == NETMSG_RCON_AUTH)
		{
			const char *pName = "";
			if(!IsSixup(ClientId))
				pName = Unpacker.GetString(CUnpacker::SANITIZE_CC); // login name, now used
			const char *pPw = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			bool SendRconCmds = true;
			if(!IsSixup(ClientId))
				SendRconCmds = Unpacker.GetInt() != 0;
			if(Unpacker.Error())
				return;

			OnNetMsgRconAuth(ClientId, pName, pPw, SendRconCmds);
		}
		else if(Msg == NETMSG_PING)
		{
			CMsgPacker Msgp(NETMSG_PING_REPLY, true);
			int Vital = (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 ? MSGFLAG_VITAL : 0;
			SendMsg(&Msgp, MSGFLAG_FLUSH | Vital, ClientId);
		}
		else if(Msg == NETMSG_PINGEX)
		{
			CUuid *pId = (CUuid *)Unpacker.GetRaw(sizeof(*pId));
			if(Unpacker.Error())
			{
				return;
			}
			CMsgPacker Msgp(NETMSG_PONGEX, true);
			Msgp.AddRaw(pId, sizeof(*pId));
			int Vital = (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 ? MSGFLAG_VITAL : 0;
			SendMsg(&Msgp, MSGFLAG_FLUSH | Vital, ClientId);
		}
		// <FoxNet
		else if(FoxNetNetMsg(ClientId, Msg, Unpacker))
		{
			GameServer()->OnFoxNetMessage(Msg, &Unpacker, ClientId);
		}
		// FoxNet>
		else if(g_Config.m_SvLogExtra)
		{
			log_info("server", "strange message ClientId=%d msg=%d data_size=%d", ClientId, Msg, pPacket->m_DataSize);
			constexpr int MaxDumpedDataSize = 32;
			char aBuf[MaxDumpedDataSize * 3 + 1];
			str_hex(aBuf, sizeof(aBuf), pPacket->m_pData, std::min(pPacket->m_DataSize, MaxDumpedDataSize));
			log_info("server", "%s", aBuf);
		}
	}
	else if(m_aClients[ClientId].m_State >= CClient::STATE_READY)
	{
		// game message
		GameServer()->OnMessage(Msg, &Unpacker, ClientId);
	}
}

void CServer::OnNetMsgClientVer(int ClientId, CUuid *pConnectionId, int DDNetVersion, const char *pDDNetVersionStr)
{
	if(m_aClients[ClientId].m_State != CClient::STATE_PREAUTH)
		return;
	if(DDNetVersion < 0)
		return;

	m_aClients[ClientId].m_ConnectionId = *pConnectionId;
	m_aClients[ClientId].m_DDNetVersion = DDNetVersion;
	str_copy(m_aClients[ClientId].m_aDDNetVersionStr, pDDNetVersionStr);
	m_aClients[ClientId].m_DDNetVersionSettled = true;
	m_aClients[ClientId].m_GotDDNetVersionPacket = true;
	m_aClients[ClientId].m_State = CClient::STATE_AUTH;
}

void CServer::OnNetMsgInfo(int ClientId, const char *pVersion, const char *pPasswordOrNullptr)
{
	if(m_aClients[ClientId].m_State != CClient::STATE_PREAUTH && m_aClients[ClientId].m_State != CClient::STATE_AUTH)
		return;

	if(str_comp(pVersion, GameServer()->NetVersion()) != 0 && str_comp(pVersion, "0.7 802f1be60a05665f") != 0)
	{
		// wrong version
		char aReason[256];
		str_format(aReason, sizeof(aReason), "Wrong version. Server is running '%s' and client '%s'", GameServer()->NetVersion(), pVersion);
		m_NetServer.Drop(ClientId, aReason);
		return;
	}

	const char *pPassword = pPasswordOrNullptr;
	if(!pPassword)
		return;

	if(Config()->m_Password[0] != 0 && str_comp(Config()->m_Password, pPassword) != 0)
	{
		// wrong password
		m_NetServer.Drop(ClientId, "Wrong password");
		return;
	}

	// <FoxNet
	if(Config()->m_SvQuietJoin && Config()->m_SvQuietJoinPassword[0] != 0 && !str_comp(Config()->m_SvQuietJoinPassword, pPassword))
	{
		m_aClients[ClientId].m_QuietJoin = true;
	}
	// FoxNet>

	int NumConnectedClients = 0;
	for(int i = 0; i < MaxClients(); ++i)
	{
		if(m_aClients[i].m_State != CClient::STATE_EMPTY)
		{
			NumConnectedClients++;
		}
	}

	// reserved slot
	if(NumConnectedClients > MaxClients() - Config()->m_SvReservedSlots && !CheckReservedSlotAuth(ClientId, pPassword))
	{
		m_NetServer.Drop(ClientId, "This server is full");
		return;
	}

	// <FoxNet
	SendFoxnetInfo(ClientId);
	// FoxNet>

	SendRconType(ClientId, m_AuthManager.NumNonDefaultKeys() > 0);
	SendCapabilities(ClientId);
	m_aClients[ClientId].m_State = CClient::STATE_CONNECTING;

	if(!m_aClients[ClientId].m_IngameBeforeRejoin)
	{
		SendMap(ClientId);
	}
}

void CServer::OnNetMsgReady(int ClientId)
{
	// A per-client map change keeps the server-side player in-game. The client still
	// sends READY after loading the new map and needs the normal handshake reply.
	if(m_aClients[ClientId].m_OverrideMapReloading && m_aClients[ClientId].m_State == CClient::STATE_INGAME)
	{
		SendConnectionReady(ClientId);
		CNetMsg_Sv_ReadyToEnter Msg;
		SendPackMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
		return;
	}

	if(m_aClients[ClientId].m_State != CClient::STATE_CONNECTING)
		return;

	log_debug(
		"server",
		"player is ready. ClientId=%d addr=<{%s}> secure=%s",
		ClientId,
		ClientAddrString(ClientId, true),
		m_NetServer.HasSecurityToken(ClientId) ? "yes" : "no");

	void *pPersistentData = nullptr;
	if(m_aClients[ClientId].m_HasPersistentData)
	{
		pPersistentData = m_aClients[ClientId].m_pPersistentData;
		m_aClients[ClientId].m_HasPersistentData = false;
	}
	m_aClients[ClientId].m_State = CClient::STATE_READY;
	SendConnectionReady(ClientId);

	// A reconnect or per-client map reload keeps the existing game player.
	if(m_aClients[ClientId].m_IngameBeforeRejoin || m_aClients[ClientId].m_OverrideMapActive)
	{
		CNetMsg_Sv_ReadyToEnter Msg;
		SendPackMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
	}
	else
	{
		GameServer()->OnClientConnected(ClientId, pPersistentData);
	}
}

void CServer::OnNetMsgEnterGame(int ClientId)
{
	const bool OverrideMapReload = m_aClients[ClientId].m_OverrideMapReloading && m_aClients[ClientId].m_State == CClient::STATE_INGAME;
	if(!OverrideMapReload && m_aClients[ClientId].m_State != CClient::STATE_READY)
		return;
	if(!GameServer()->IsClientReady(ClientId))
		return;
	if(OverrideMapReload)
		m_aClients[ClientId].m_OverrideMapReloading = false;

	if(!OverrideMapReload)
	{
		log_info(
			"server",
			"player has entered the game. ClientId=%d addr=<{%s}> sixup=%d",
			ClientId,
			ClientAddrString(ClientId, true),
			IsSixup(ClientId));
		m_aClients[ClientId].m_State = CClient::STATE_INGAME;
	}
	if(!IsSixup(ClientId))
	{
		SendServerInfo(ClientAddr(ClientId), -1, SERVERINFO_EXTENDED, false);
	}
	else
	{
		CMsgPacker ServerInfoMessage(protocol7::NETMSG_SERVERINFO, true, true);
		GetServerInfoSixup(&ServerInfoMessage, false);
		SendMsg(&ServerInfoMessage, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
	}
	if(m_aClients[ClientId].m_IngameBeforeRejoin)
	{
		m_aClients[ClientId].m_IngameBeforeRejoin = false;
		GameServer()->OnClientRejoin(ClientId);
	}
	else if(!OverrideMapReload)
		GameServer()->OnClientEnter(ClientId);
	else
		GameServer()->OnClientMapReloaded(ClientId); // FoxNet
}

void CServer::OnNetMsgRconCmd(int ClientId, const char *pCmd)
{
	if(!str_comp(pCmd, "crashmeplx"))
	{
		int Version = m_aClients[ClientId].m_DDNetVersion;
		if(GameServer()->PlayerExists(ClientId) && Version < VERSION_DDNET_OLD)
		{
			m_aClients[ClientId].m_DDNetVersion = VERSION_DDNET_OLD;
			GameServer()->ReinitPlayerMap(ClientId, false);
		}
	}
	else if(IsRconAuthed(ClientId))
	{
		if(GameServer()->PlayerExists(ClientId))
		{
			log_info("server", "ClientId=%d key='%s' rcon='%s'", ClientId, GetAuthName(ClientId), pCmd);
			m_RconClientId = ClientId;
			m_RconAuthLevel = GetAuthedState(ClientId);
			{
				CRconClientLogger Logger(this, ClientId);
				CLogScope Scope(&Logger);
				Console()->ExecuteLineFlag(pCmd, CFGFLAG_SERVER, ClientId);
			}
			m_RconClientId = IServer::RCON_CID_SERV;
			m_RconAuthLevel = AUTHED_ADMIN;
		}
	}
}

void CServer::OnNetMsgRconAuth(int ClientId, const char *pName, const char *pPw, bool SendRconCmds)
{
	int AuthLevel = -1;
	int KeySlot = -1;

	if(!pName[0])
	{
		if(m_AuthManager.CheckKey((KeySlot = m_AuthManager.DefaultKey(RoleName::ADMIN)), pPw))
			AuthLevel = AUTHED_ADMIN;
		else if(m_AuthManager.CheckKey((KeySlot = m_AuthManager.DefaultKey(RoleName::MODERATOR)), pPw))
			AuthLevel = AUTHED_MOD;
		else if(m_AuthManager.CheckKey((KeySlot = m_AuthManager.DefaultKey(RoleName::HELPER)), pPw))
			AuthLevel = AUTHED_HELPER;
	}
	else
	{
		KeySlot = m_AuthManager.FindKey(pName);
		if(m_AuthManager.CheckKey(KeySlot, pPw))
			AuthLevel = m_AuthManager.KeyLevel(KeySlot);
	}

	if(AuthLevel != -1)
	{
		if(GetAuthedState(ClientId) != AuthLevel)
		{
			if(!IsSixup(ClientId))
			{
				CMsgPacker Msgp(NETMSG_RCON_AUTH_STATUS, true);
				Msgp.AddInt(1); //authed
				Msgp.AddInt(1); //cmdlist
				SendMsg(&Msgp, MSGFLAG_VITAL, ClientId);
			}
			else
			{
				CMsgPacker Msgp(protocol7::NETMSG_RCON_AUTH_ON, true, true);
				SendMsg(&Msgp, MSGFLAG_VITAL, ClientId);
			}

			m_aClients[ClientId].m_AuthKey = KeySlot;
			if(SendRconCmds)
			{
				m_aClients[ClientId].m_pRconCmdToSend = Console()->FirstCommandInfo(ClientId, CFGFLAG_SERVER);
				SendRconCmdGroupStart(ClientId);
				if(m_aClients[ClientId].m_pRconCmdToSend == nullptr)
				{
					SendRconCmdGroupEnd(ClientId);
				}
			}

			const char *pIdent = m_AuthManager.KeyIdent(KeySlot);
			CRconRole *pRole = m_AuthManager.FindRole(CAuthManager::AuthLevelToRoleName(AuthLevel));
			dbg_assert(pRole != nullptr, "pRole is nullptr");

			char aBuf[512];
			str_format(
				aBuf,
				sizeof(aBuf),
				"Successfully authenticated as %s. %s remote console access granted.",
				pRole->Name(),
				pRole->IsAdmin() ? "Full" : "Limited");
			SendRconLine(ClientId, aBuf);
			log_info("server", "ClientId=%d authed with key='%s' (%s)", ClientId, pIdent, pRole->Name());

			if(!ClientSupportsServerMaxClients(ClientId))
			{
				SendRconLine(ClientId, "Your client does not see the real client IDs of this server. Use a more recent DDNet client.");
			}

			// DDRace
			GameServer()->OnSetAuthed(ClientId, pRole);
		}
	}
	else if(Config()->m_SvRconMaxTries)
	{
		m_aClients[ClientId].m_AuthTries++;
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "Wrong password %d/%d.", m_aClients[ClientId].m_AuthTries, Config()->m_SvRconMaxTries);
		SendRconLine(ClientId, aBuf);
		if(m_aClients[ClientId].m_AuthTries >= Config()->m_SvRconMaxTries)
		{
			if(!Config()->m_SvRconBantime)
				m_NetServer.Drop(ClientId, "Too many remote console authentication tries");
			else
				m_ServerBan.BanAddr(ClientAddr(ClientId), Config()->m_SvRconBantime * 60, "Too many remote console authentication tries", false);
		}
	}
	else
	{
		SendRconLine(ClientId, "Wrong password.");
	}
}

std::optional<bool> CServer::RateLimitServerInfoConnless()
{
	const int64_t Now = time_get();
	if(Now > m_ServerInfoFirstRequest + time_freq())
	{
		m_ServerInfoFirstRequest = Now;
		m_ServerInfoNumRequests = 0;
	}
	m_ServerInfoNumRequests++;

	// In 0.6 the requesting address is not verified, so responses go to whoever the
	// request claims to be from, and they are larger than the request.
	if(Config()->m_SvServerInfoRepliesPerSecond != 0 &&
		m_ServerInfoNumRequests > Config()->m_SvServerInfoRepliesPerSecond)
	{
		return std::nullopt;
	}
	return Config()->m_SvServerInfoPerSecond == 0 ||
	       m_ServerInfoNumRequests <= Config()->m_SvServerInfoPerSecond;
}

static inline int GetCacheIndex(int Type, bool SendClient)
{
	if(Type == SERVERINFO_INGAME)
		Type = SERVERINFO_VANILLA;
	else if(Type == SERVERINFO_EXTENDED_MORE)
		Type = SERVERINFO_EXTENDED;

	return Type * 2 + SendClient;
}

CServer::CCache::CCache()
{
	m_vCache.clear();
}

CServer::CCache::~CCache()
{
	Clear();
}

CServer::CCache::CCacheChunk::CCacheChunk(const void *pData, int Size)
{
	m_vData.assign((const uint8_t *)pData, (const uint8_t *)pData + Size);
}

void CServer::CCache::AddChunk(const void *pData, int Size)
{
	m_vCache.emplace_back(pData, Size);
}

void CServer::CCache::Clear()
{
	m_vCache.clear();
}

void CServer::CacheServerInfo(CCache *pCache, int Type, bool SendClients)
{
	pCache->Clear();

	// One chance to improve the protocol!
	CPacker p;
	char aBuf[128];

	// count the players
	int PlayerCount = 0, ClientCount = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		// <FoxNet
		if(IncludedInServerInfo(i))
		{ // FoxNet>
			if(GameServer()->IsClientPlayer(i))
				PlayerCount++;

			ClientCount++;
		}
	}

	p.Reset();

#define ADD_RAW(p, x) (p).AddRaw(x, sizeof(x))
#define ADD_INT(p, x) \
	do \
	{ \
		str_format(aBuf, sizeof(aBuf), "%d", x); \
		(p).AddString(aBuf, 0); \
	} while(0)

	p.AddString(GameServer()->Version(), 32);
	if(Type != SERVERINFO_VANILLA && Type != SERVERINFO_64_LEGACY)
	{
		p.AddString(Config()->m_SvName, 256);
	}
	else
	{
		if(m_NetServer.MaxClients() <= (Type == SERVERINFO_VANILLA ? VANILLA_MAX_CLIENTS : LEGACY_MAX_CLIENTS))
		{
			p.AddString(Config()->m_SvName, 64);
		}
		else
		{
			const int MaxClients = std::max(ClientCount, m_NetServer.MaxClients() - Config()->m_SvReservedSlots);
			str_format(aBuf, sizeof(aBuf), "%s [%d/%d]", Config()->m_SvName, ClientCount, MaxClients);
			p.AddString(aBuf, 64);
		}
	}
	p.AddString(GameServer()->Map()->BaseName(), 32);

	if(Type == SERVERINFO_EXTENDED)
	{
		ADD_INT(p, m_aCurrentMapCrc[MAP_TYPE_SIX]);
		ADD_INT(p, m_aCurrentMapSize[MAP_TYPE_SIX]);
	}

	// gametype
	p.AddString(GameServer()->GameType(), 16);

	// flags
	ADD_INT(p, Config()->m_Password[0] ? SERVER_FLAG_PASSWORD : 0);

	int MaxClients = m_NetServer.MaxClients();
	// How many clients the used serverinfo protocol supports, has to be tracked
	// separately to make sure we don't subtract the reserved slots from it
	int MaxClientsProtocol = MAX_CLIENTS;
	if(Type == SERVERINFO_VANILLA || Type == SERVERINFO_INGAME)
	{
		if(ClientCount >= VANILLA_MAX_CLIENTS)
		{
			if(ClientCount < MaxClients)
				ClientCount = VANILLA_MAX_CLIENTS - 1;
			else
				ClientCount = VANILLA_MAX_CLIENTS;
		}
		MaxClientsProtocol = VANILLA_MAX_CLIENTS;
		if(PlayerCount > ClientCount)
			PlayerCount = ClientCount;
	}
	else if(Type == SERVERINFO_64_LEGACY)
	{
		if(ClientCount >= LEGACY_MAX_CLIENTS)
		{
			const int MaxIncludedClients = ClientCount < MaxClients ? LEGACY_MAX_CLIENTS - 1 : LEGACY_MAX_CLIENTS;
			PlayerCount = 0;
			ClientCount = 0;
			for(int i = 0; i < MAX_CLIENTS && ClientCount < MaxIncludedClients; i++)
			{
				if(IncludedInServerInfo(i))
				{
					if(GameServer()->IsClientPlayer(i))
						PlayerCount++;
					ClientCount++;
				}
			}
		}
		MaxClientsProtocol = LEGACY_MAX_CLIENTS;
	}

	ADD_INT(p, PlayerCount); // num players
	ADD_INT(p, std::min(MaxClientsProtocol, std::max(MaxClients - std::max(Config()->m_SvSpectatorSlots, Config()->m_SvReservedSlots), PlayerCount))); // max players
	ADD_INT(p, ClientCount); // num clients
	ADD_INT(p, std::min(MaxClientsProtocol, std::max(MaxClients - Config()->m_SvReservedSlots, ClientCount))); // max clients

	if(Type == SERVERINFO_EXTENDED)
		p.AddString("", 0); // extra info, reserved

	const void *pPrefix = p.Data();
	int PrefixSize = p.Size();

	CPacker q;
	int ChunksStored = 0;
	int PlayersStored = 0;

#define SAVE(size) \
	do \
	{ \
		pCache->AddChunk(q.Data(), size); \
		ChunksStored++; \
	} while(0)

#define RESET() \
	do \
	{ \
		q.Reset(); \
		q.AddRaw(pPrefix, PrefixSize); \
	} while(0)

	RESET();

	if(Type == SERVERINFO_64_LEGACY)
		q.AddInt(PlayersStored); // offset

	if(!SendClients)
	{
		SAVE(q.Size());
		return;
	}

	if(Type == SERVERINFO_EXTENDED)
	{
		pPrefix = "";
		PrefixSize = 0;
	}

	int Remaining;
	switch(Type)
	{
	case SERVERINFO_EXTENDED: Remaining = -1; break;
	case SERVERINFO_64_LEGACY: Remaining = 24; break;
	case SERVERINFO_VANILLA: Remaining = VANILLA_MAX_CLIENTS; break;
	case SERVERINFO_INGAME: Remaining = VANILLA_MAX_CLIENTS; break;
	default: dbg_assert_failed("Invalid Type: %d", Type);
	}

	// Use the following strategy for sending:
	// For vanilla, send the first 16 players.
	// For legacy 64p, send 24 players per packet.
	// For extended, send as much players as possible.

	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		// <FoxNet
		if(IncludedInServerInfo(i))
		{ // FoxNet>
			if(Type == SERVERINFO_64_LEGACY && PlayersStored == ClientCount)
				break;
			if(Remaining == 0)
			{
				if(Type == SERVERINFO_VANILLA || Type == SERVERINFO_INGAME)
					break;

				// Otherwise we're SERVERINFO_64_LEGACY.
				SAVE(q.Size());
				RESET();
				q.AddInt(PlayersStored); // offset
				Remaining = 24;
			}
			if(Remaining > 0)
			{
				Remaining--;
			}

			int PreviousSize = q.Size();

			q.AddString(ClientName(i), MAX_NAME_LENGTH); // client name
			q.AddString(ClientClan(i), MAX_CLAN_LENGTH); // client clan

			ADD_INT(q, m_aClients[i].m_Country); // client country (ISO 3166-1 numeric)

			int Score;
			if(m_aClients[i].m_Score.has_value())
			{
				Score = m_aClients[i].m_Score.value();
				if(Score == -FinishTime::NOT_FINISHED_TIMESCORE)
					Score = FinishTime::NOT_FINISHED_TIMESCORE - 1;
				else if(Score == 0) // 0 time isn't displayed otherwise.
					Score = -1;
				else
					Score = -Score;
			}
			else
			{
				Score = FinishTime::NOT_FINISHED_TIMESCORE;
			}

			ADD_INT(q, Score); // client score
			ADD_INT(q, GameServer()->IsClientPlayer(i) ? 1 : 0); // is player?
			if(Type == SERVERINFO_EXTENDED)
				q.AddString("", 0); // extra info, reserved

			if(Type == SERVERINFO_EXTENDED)
			{
				if(q.Size() >= NET_MAX_CONNLESS_PAYLOAD - 18) // 8 bytes for type, 10 bytes for the largest token
				{
					// Retry current player.
					i--;
					SAVE(PreviousSize);
					RESET();
					ADD_INT(q, ChunksStored);
					q.AddString("", 0); // extra info, reserved
					continue;
				}
			}
			PlayersStored++;
		}
	}

	SAVE(q.Size());
#undef SAVE
#undef RESET
#undef ADD_RAW
#undef ADD_INT
}

void CServer::CacheServerInfoSixup(CCache *pCache, bool SendClients, int MaxConsideredClients)
{
	pCache->Clear();

	CPacker Packer;
	Packer.Reset();

	// Could be moved to a separate function and cached
	// count the players
	int PlayerCount = 0, ClientCount = 0, ClientCountAll = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		// <FoxNet
		if(IncludedInServerInfo(i))
		{ // FoxNet>
			ClientCountAll++;
			if(i < MaxConsideredClients)
			{
				if(GameServer()->IsClientPlayer(i))
					PlayerCount++;

				ClientCount++;
			}
		}
	}

	// 0.7 protocol only supports up to LEGACY_MAX_CLIENTS clients.
	if(ClientCount >= LEGACY_MAX_CLIENTS)
	{
		const int MaxIncludedClients = ClientCountAll < m_NetServer.MaxClients() ? LEGACY_MAX_CLIENTS - 1 : LEGACY_MAX_CLIENTS;
		PlayerCount = 0;
		ClientCount = 0;
		for(int i = 0; i < MaxConsideredClients && ClientCount < MaxIncludedClients; i++)
		{
			if(IncludedInServerInfo(i))
			{
				if(GameServer()->IsClientPlayer(i))
					PlayerCount++;
				ClientCount++;
			}
		}
	}

	char aVersion[32];
	str_format(aVersion, sizeof(aVersion), "0.7↔%s", GameServer()->Version());
	Packer.AddString(aVersion, 32);
	if(!SendClients || (m_NetServer.MaxClients() <= LEGACY_MAX_CLIENTS && ClientCountAll == ClientCount))
	{
		Packer.AddString(Config()->m_SvName, 64);
	}
	else
	{
		char aName[64];
		str_format(aName, sizeof(aName), "%s [%d/%d]", Config()->m_SvName, ClientCountAll, m_NetServer.MaxClients() - Config()->m_SvReservedSlots);
		Packer.AddString(aName, 64);
	}
	Packer.AddString(Config()->m_SvHostname, 128);
	Packer.AddString(GameServer()->Map()->BaseName(), 32);

	// gametype
	Packer.AddString(GameServer()->GameType(), 16);

	// flags
	int Flags = SERVER_FLAG_TIMESCORE;
	if(Config()->m_Password[0]) // password set
		Flags |= SERVER_FLAG_PASSWORD;
	Packer.AddInt(Flags);

	int MaxClients = m_NetServer.MaxClients();
	Packer.AddInt(Config()->m_SvSkillLevel); // server skill level
	Packer.AddInt(PlayerCount); // num players
	Packer.AddInt(std::min<int>(LEGACY_MAX_CLIENTS, std::max(MaxClients - std::max(Config()->m_SvSpectatorSlots, Config()->m_SvReservedSlots), PlayerCount))); // max players
	Packer.AddInt(ClientCount); // num clients
	Packer.AddInt(std::min<int>(LEGACY_MAX_CLIENTS, std::max(MaxClients - Config()->m_SvReservedSlots, ClientCount))); // max clients

	if(SendClients)
	{
		int ClientsIncluded = 0;
		for(int i = 0; i < MaxConsideredClients && ClientsIncluded < ClientCount; i++)
		{
			// <FoxNet
			if(IncludedInServerInfo(i))
			{ // FoxNet>
				ClientsIncluded++;
				Packer.AddString(ClientName(i), MAX_NAME_LENGTH); // client name
				Packer.AddString(ClientClan(i), MAX_CLAN_LENGTH); // client clan
				Packer.AddInt(m_aClients[i].m_Country); // client country (ISO 3166-1 numeric)
				Packer.AddInt(m_aClients[i].m_Score.value_or(-1)); // client score
				Packer.AddInt(GameServer()->IsClientPlayer(i) ? 0 : 1); // flag spectator=1, bot=2 (player=0)

				const int MaxPacketSize = NET_MAX_CONNLESS_PAYLOAD - 128;
				if(MaxConsideredClients == MAX_CLIENTS)
				{
					if(Packer.Size() > MaxPacketSize - 32) // -32 because repacking will increase the length of the name
					{
						// Server info is too large for a packet. Only include as many clients as fit.
						// We need to ensure that the client counts match, otherwise the 0.7 client
						// will ignore the info, so we repack but only consider the first i clients.
						CacheServerInfoSixup(pCache, true, i);
						return;
					}
				}
				else
				{
					dbg_assert(Packer.Size() <= MaxPacketSize, "Max packet size exceeded while repacking. Packer.Size()=%d MaxPacketSize=%d", Packer.Size(), MaxPacketSize);
				}
			}
		}
	}

	pCache->AddChunk(Packer.Data(), Packer.Size());
}

void CServer::SendServerInfo(const NETADDR *pAddr, int Token, int Type, bool SendClients)
{
	CPacker p;
	char aBuf[128];
	p.Reset();

	CCache *pCache = &m_aServerInfoCache[GetCacheIndex(Type, SendClients)];

#define ADD_RAW(p, x) (p).AddRaw(x, sizeof(x))
#define ADD_INT(p, x) \
	do \
	{ \
		str_format(aBuf, sizeof(aBuf), "%d", x); \
		(p).AddString(aBuf, 0); \
	} while(0)

	CNetChunk Packet;
	Packet.m_ClientId = -1;
	Packet.m_Address = *pAddr;
	Packet.m_Flags = NETSENDFLAG_CONNLESS;

	for(const auto &Chunk : pCache->m_vCache)
	{
		p.Reset();
		if(Type == SERVERINFO_EXTENDED)
		{
			if(&Chunk == &pCache->m_vCache.front())
				p.AddRaw(SERVERBROWSE_INFO_EXTENDED, sizeof(SERVERBROWSE_INFO_EXTENDED));
			else
				p.AddRaw(SERVERBROWSE_INFO_EXTENDED_MORE, sizeof(SERVERBROWSE_INFO_EXTENDED_MORE));
			ADD_INT(p, Token);
		}
		else if(Type == SERVERINFO_64_LEGACY)
		{
			ADD_RAW(p, SERVERBROWSE_INFO_64_LEGACY);
			ADD_INT(p, Token);
		}
		else if(Type == SERVERINFO_VANILLA || Type == SERVERINFO_INGAME)
		{
			ADD_RAW(p, SERVERBROWSE_INFO);
			ADD_INT(p, Token);
		}
		else
		{
			dbg_assert_failed("Invalid serverinfo Type: %d", Type);
		}

		p.AddRaw(Chunk.m_vData.data(), Chunk.m_vData.size());
		Packet.m_pData = p.Data();
		Packet.m_DataSize = p.Size();
		m_NetServer.Send(&Packet);
	}
}

void CServer::GetServerInfoSixup(CPacker *pPacker, bool SendClients)
{
	CCache::CCacheChunk &FirstChunk = m_aSixupServerInfoCache[SendClients].m_vCache.front();
	pPacker->AddRaw(FirstChunk.m_vData.data(), FirstChunk.m_vData.size());
}

void CServer::FillAntibot(CAntibotRoundData *pData, int ClientId)
{
	CAntibotPlayerData *pPlayer = &pData->m_aPlayers[ClientId];
	if(m_aClients[ClientId].m_State == CServer::CClient::STATE_EMPTY)
	{
		pPlayer->m_aAddress[0] = '\0';
	}
	else
	{
		// No need for expensive str_copy since we don't truncate and the string is
		// ASCII anyway
		static_assert(std::size((CAntibotPlayerData{}).m_aAddress) >= NETADDR_MAXSTRSIZE);
		static_assert(std::is_same_v<decltype(CServer{}.ClientAddrStringImpl(ClientId, true)), const std::array<char, NETADDR_MAXSTRSIZE> &>);
		mem_copy(pPlayer->m_aAddress, ClientAddrStringImpl(ClientId, true).data(), NETADDR_MAXSTRSIZE);
		pPlayer->m_Sixup = m_aClients[ClientId].m_Sixup;
		pPlayer->m_DnsblNone = m_aClients[ClientId].m_DnsblState == EDnsblState::NONE;
		pPlayer->m_DnsblPending = m_aClients[ClientId].m_DnsblState == EDnsblState::PENDING;
		pPlayer->m_DnsblBlacklisted = m_aClients[ClientId].m_DnsblState == EDnsblState::BLACKLISTED;
		pPlayer->m_Authed = IsRconAuthed(ClientId);
	}
}

void CServer::ExpireServerInfo()
{
	m_ServerInfoNeedsUpdate = true;
}

void CServer::ExpireServerInfoAndQueueResend()
{
	m_ServerInfoNeedsUpdate = true;
	m_ServerInfoNeedsResend = true;
}

void CServer::UpdateRegisterServerInfo()
{
	// count the players
	int PlayerCount = 0, ClientCount = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		// <FoxNet
		if(IncludedInServerInfo(i))
		{ // FoxNet>
			if(GameServer()->IsClientPlayer(i))
				PlayerCount++;

			ClientCount++;
		}
	}

	int MaxPlayers = std::max(m_NetServer.MaxClients() - std::max(g_Config.m_SvSpectatorSlots, g_Config.m_SvReservedSlots), PlayerCount);
	int MaxClients = std::max(m_NetServer.MaxClients() - g_Config.m_SvReservedSlots, ClientCount);
	char aMapSha256[SHA256_MAXSTRSIZE];

	sha256_str(m_aCurrentMapSha256[MAP_TYPE_SIX], aMapSha256, sizeof(aMapSha256));

	CJsonStringWriter JsonWriter;

	JsonWriter.BeginObject();
	JsonWriter.WriteAttribute("max_clients");
	JsonWriter.WriteIntValue(MaxClients);

	JsonWriter.WriteAttribute("max_players");
	JsonWriter.WriteIntValue(MaxPlayers);

	JsonWriter.WriteAttribute("passworded");
	JsonWriter.WriteBoolValue(g_Config.m_Password[0]);

	JsonWriter.WriteAttribute("game_type");
	JsonWriter.WriteStrValue(GameServer()->GameType());

	if(g_Config.m_SvRegisterCommunityToken[0])
	{
		if(g_Config.m_SvFlag != -1)
		{
			JsonWriter.WriteAttribute("country");
			JsonWriter.WriteIntValue(g_Config.m_SvFlag); // ISO 3166-1 numeric
		}
	}

	JsonWriter.WriteAttribute("name");
	JsonWriter.WriteStrValue(g_Config.m_SvName);

	JsonWriter.WriteAttribute("map");
	JsonWriter.BeginObject();
	JsonWriter.WriteAttribute("name");
	JsonWriter.WriteStrValue(GameServer()->Map()->BaseName());
	JsonWriter.WriteAttribute("sha256");
	JsonWriter.WriteStrValue(aMapSha256);
	JsonWriter.WriteAttribute("size");
	JsonWriter.WriteIntValue(m_aCurrentMapSize[MAP_TYPE_SIX]);
	if(m_aMapDownloadUrl[0])
	{
		JsonWriter.WriteAttribute("url");
		JsonWriter.WriteStrValue(m_aMapDownloadUrl);
	}
	JsonWriter.EndObject();

	JsonWriter.WriteAttribute("version");

	JsonWriter.WriteStrValue(GameServer()->Version());

	JsonWriter.WriteAttribute("client_score_kind");
	JsonWriter.WriteStrValue("time"); // "points" or "time"

	// <FoxNet
	JsonWriter.WriteAttribute("requires_login");
	JsonWriter.WriteBoolValue((g_Config.m_SvAccountsForced));
	// FoxNet>

	{
		bool FoundFlags = false;
		auto Flag = [&](const char *pFlag) {
			if(!FoundFlags)
			{
				JsonWriter.WriteAttribute("flags");
				JsonWriter.BeginArray();
				FoundFlags = true;
			}
			JsonWriter.WriteStrValue(pFlag);
		};

		if(g_Config.m_SvRegisterCommunityToken[0] && g_Config.m_SvOfficialTutorial[0])
		{
			SHA256_DIGEST Sha256 = sha256(g_Config.m_SvOfficialTutorial, str_length(g_Config.m_SvOfficialTutorial));
			char aSha256[SHA256_MAXSTRSIZE];
			sha256_str(Sha256, aSha256, sizeof(aSha256));
			if(str_comp(aSha256, "8a11dc71274313e78a09ff58b8e696fb5009ce8606d12077ceb78ebf99a57464") == 0)
			{
				Flag("tutorial");
			}
		}

		if(FoundFlags)
		{
			JsonWriter.EndArray();
		}
	}

	JsonWriter.WriteAttribute("clients");
	JsonWriter.BeginArray();

	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		// <FoxNet
		if(IncludedInServerInfo(i))
		{ // FoxNet>
			JsonWriter.BeginObject();

			JsonWriter.WriteAttribute("name");
			JsonWriter.WriteStrValue(ClientName(i));

			JsonWriter.WriteAttribute("clan");
			JsonWriter.WriteStrValue(ClientClan(i));

			JsonWriter.WriteAttribute("country");
			JsonWriter.WriteIntValue(m_aClients[i].m_Country); // ISO 3166-1 numeric

			JsonWriter.WriteAttribute("score");
			JsonWriter.WriteIntValue(m_aClients[i].m_Score.value_or(FinishTime::NOT_FINISHED_TIMESCORE));

			JsonWriter.WriteAttribute("is_player");
			JsonWriter.WriteBoolValue(GameServer()->IsClientPlayer(i));

			GameServer()->OnUpdatePlayerServerInfo(&JsonWriter, i);

			JsonWriter.EndObject();
		}
	}

	JsonWriter.EndArray();
	JsonWriter.EndObject();

	m_pRegister->OnNewInfo(JsonWriter.GetOutputString().c_str());
}

void CServer::UpdateServerInfo(bool Resend)
{
	if(m_RunServer == UNINITIALIZED)
		return;

	UpdateRegisterServerInfo();

	for(int i = 0; i < 3; i++)
		for(int j = 0; j < 2; j++)
			CacheServerInfo(&m_aServerInfoCache[i * 2 + j], i, j);

	for(int i = 0; i < 2; i++)
		CacheServerInfoSixup(&m_aSixupServerInfoCache[i], i, MAX_CLIENTS);

	if(Resend)
	{
		for(int i = 0; i < MaxClients(); ++i)
		{
			if(m_aClients[i].m_State != CClient::STATE_EMPTY)
			{
				if(!IsSixup(i))
				{
					SendServerInfo(ClientAddr(i), -1, SERVERINFO_INGAME, false);
				}
				else
				{
					CMsgPacker ServerInfoMessage(protocol7::NETMSG_SERVERINFO, true, true);
					GetServerInfoSixup(&ServerInfoMessage, false);
					SendMsg(&ServerInfoMessage, MSGFLAG_VITAL | MSGFLAG_FLUSH, i);
				}
			}
		}
		m_ServerInfoNeedsResend = false;
	}

	m_ServerInfoNeedsUpdate = false;
}

static bool IsConsolePseudoClient(int ClientId)
{
	return ClientId == IConsole::CLIENT_ID_UNSPECIFIED ||
	       ClientId == IConsole::CLIENT_ID_GAME ||
	       ClientId == IConsole::CLIENT_ID_NO_GAME ||
	       ClientId == IConsole::CLIENT_ID_FOXNET ||
	       ClientId == IConsole::CLIENT_ID_FIFO ||
	       ClientId == IConsole::CLIENT_ID_ECON ||
	       ClientId == IConsole::CLIENT_ID_SCRIPTING;
}

int CServer::GetMaxClients(int ClientId) const
{
	// Console commands and server demos use untranslated client IDs.
	if(IsConsolePseudoClient(ClientId))
		return MAX_CLIENTS;

	if(m_aClients[ClientId].m_Sixup)
		return LEGACY_MAX_CLIENTS;
	if(m_aClients[ClientId].m_DDNetVersion >= VERSION_DDNET_128_PLAYERS)
		return MAX_CLIENTS;
	if(m_aClients[ClientId].m_DDNetVersion >= VERSION_DDNET_OLD)
		return LEGACY_MAX_CLIENTS;
	return VANILLA_MAX_CLIENTS;
}

bool CServer::ClientSupportsServerMaxClients(int ClientId) const
{
	// Console commands and server demos use untranslated client IDs.
	if(IsConsolePseudoClient(ClientId))
		return true;

	// We can use `m_NetServer.MaxClients()` instead of `MAX_CLIENTS` here because it can't be changed ingame.
	// The playermapping code currently relies on sixup (0.7) clients taking the route through playermapping.
	return GetMaxClients(ClientId) >= m_NetServer.MaxClients() && !m_aClients[ClientId].m_Sixup;
}

void CServer::PumpNetwork()
{
	// Keep enough headroom for normal traffic while ensuring that a sustained UDP
	// flood cannot monopolize the main thread and stall simulation ticks. Both
	// limits are needed: Recv filters some datagrams internally, while one valid
	// datagram may contain many chunks.
	static constexpr int MAX_NETWORK_PACKETS_PER_PUMP = 512;
	static constexpr int MAX_NETWORK_CHUNKS_PER_PUMP = 1024;

	CNetChunk Packet;
	SECURITY_TOKEN ResponseToken;

	m_NetServer.Update();
	// If a client never rejoins after a map change, its player is gone but its
	// account is still in persistent data. A timeout-protected connection stays
	// in the error state, so release that data without waiting for a player tick.
	for(int ClientId = 0; ClientId < MaxClients(); ClientId++)
	{
		CClient &Client = m_aClients[ClientId];
		if(Client.m_HasPersistentData && !GameServer()->PlayerExists(ClientId) && m_NetServer.HasErrored(ClientId))
		{
			GameServer()->OnClientDataDrop(ClientId, Client.m_pPersistentData);
			Client.m_HasPersistentData = false;
		}
	}
	if(Config()->m_SvPreauthTimeout > 0)
	{
		const int64_t PreauthDeadline = time_get() - time_freq() * Config()->m_SvPreauthTimeout;
		for(int ClientId = 0; ClientId < MaxClients(); ClientId++)
		{
			const CClient &Client = m_aClients[ClientId];
			if((Client.m_State == CClient::STATE_PREAUTH || Client.m_State == CClient::STATE_AUTH) &&
				Client.m_PreauthStartTime < PreauthDeadline)
			{
				m_NetServer.Drop(ClientId, "Pre-authentication timeout");
			}
		}
	}

	// Coalesce the flushes triggered while handling this burst of incoming
	// packets (preinput broadcasts, timing/ping replies, ...) into one packet
	// per recipient, flushed once all packets have been handled below.
	m_NetServer.BeginFlushBatch();

	// Receive unconditionally, `net_udp_recv()` can hold packets that
	// `net_socket_read_wait()` does not see.
	{
		// process packets
		ResponseToken = NET_SECURITY_TOKEN_UNKNOWN;
		int NumPacketsProcessed = 0;
		int NumChunksProcessed = 0;
		while(NumChunksProcessed < MAX_NETWORK_CHUNKS_PER_PUMP &&
			m_NetServer.Recv(&Packet, &ResponseToken, &NumPacketsProcessed, MAX_NETWORK_PACKETS_PER_PUMP))
		{
			NumChunksProcessed++;
			if(Packet.m_ClientId == -1)
			{
				if(ResponseToken == NET_SECURITY_TOKEN_UNKNOWN && m_pRegister->OnPacket(&Packet))
					continue;

				{
					int ExtraToken = 0;
					int Type = -1;
					if(Packet.m_DataSize >= (int)sizeof(SERVERBROWSE_GETINFO) + 1 &&
						mem_comp(Packet.m_pData, SERVERBROWSE_GETINFO, sizeof(SERVERBROWSE_GETINFO)) == 0)
					{
						if(Packet.m_Flags & NETSENDFLAG_EXTENDED)
						{
							Type = SERVERINFO_EXTENDED;
							ExtraToken = (Packet.m_aExtraData[0] << 8) | Packet.m_aExtraData[1];
						}
						else
						{
							Type = SERVERINFO_VANILLA;
						}
					}
					else if(Packet.m_DataSize >= (int)sizeof(SERVERBROWSE_GETINFO_64_LEGACY) + 1 &&
						mem_comp(Packet.m_pData, SERVERBROWSE_GETINFO_64_LEGACY, sizeof(SERVERBROWSE_GETINFO_64_LEGACY)) == 0)
					{
						Type = SERVERINFO_64_LEGACY;
					}
					if(Type == SERVERINFO_VANILLA && ResponseToken != NET_SECURITY_TOKEN_UNKNOWN && Config()->m_SvSixup)
					{
						CUnpacker Unpacker;
						Unpacker.Reset((unsigned char *)Packet.m_pData + sizeof(SERVERBROWSE_GETINFO), Packet.m_DataSize - sizeof(SERVERBROWSE_GETINFO));
						int SrvBrwsToken = Unpacker.GetInt();
						if(Unpacker.Error())
						{
							continue;
						}

						const std::optional<bool> SendClients = RateLimitServerInfoConnless();
						if(!SendClients.has_value())
						{
							continue;
						}

						CPacker Packer;
						Packer.Reset();
						Packer.AddRaw(SERVERBROWSE_INFO, sizeof(SERVERBROWSE_INFO));
						Packer.AddInt(SrvBrwsToken);
						GetServerInfoSixup(&Packer, SendClients.value());
						CNetBase::SendPacketConnlessWithToken7(m_NetServer.Socket(), &Packet.m_Address, Packer.Data(), Packer.Size(), ResponseToken, m_NetServer.GetToken(Packet.m_Address));
					}
					else if(Type != -1)
					{
						const std::optional<bool> SendClients = RateLimitServerInfoConnless();
						if(!SendClients.has_value())
						{
							continue;
						}

						int Token = ((unsigned char *)Packet.m_pData)[sizeof(SERVERBROWSE_GETINFO)];
						Token |= ExtraToken << 8;
						SendServerInfo(&Packet.m_Address, Token, Type, SendClients.value());
					}
				}
			}
			else
			{
				if(m_aClients[Packet.m_ClientId].m_State == CClient::STATE_REDIRECTED)
					continue;

				int GameFlags = 0;
				if(Packet.m_Flags & NET_CHUNKFLAG_VITAL)
				{
					GameFlags |= MSGFLAG_VITAL;
				}
				if(Antibot()->OnEngineClientMessage(Packet.m_ClientId, Packet.m_pData, Packet.m_DataSize, GameFlags))
				{
					continue;
				}

				ProcessClientPacket(&Packet);
			}
		}
	}
	{
		unsigned char aBuffer[NET_MAX_CHUNK_SIZE];
		int Flags;
		mem_zero(&Packet, sizeof(Packet));
		Packet.m_pData = aBuffer;
		while(Antibot()->OnEngineSimulateClientMessage(&Packet.m_ClientId, aBuffer, sizeof(aBuffer), &Packet.m_DataSize, &Flags))
		{
			Packet.m_Flags = 0;
			if(Flags & MSGFLAG_VITAL)
			{
				Packet.m_Flags |= NET_CHUNKFLAG_VITAL;
			}
			ProcessClientPacket(&Packet);
		}
	}

	m_NetServer.EndFlushBatch();

	m_ServerBan.Update();
	m_Econ.Update();
}

void CServer::ChangeMap(const char *pMap)
{
	str_copy(Config()->m_SvMap, pMap);
	m_MapReload = str_comp(Config()->m_SvMap, GameServer()->Map()->FullName()) != 0;
}

void CServer::ReloadMap()
{
	m_SameMapReload = true;
}

int CServer::LoadMap(const char *pMapName)
{
	m_MapReload = false;
	m_SameMapReload = false;

	char aBuf[IO_MAX_PATH_LENGTH];
	str_format(aBuf, sizeof(aBuf), "maps/%s.map", pMapName);
	if(!str_valid_filename(fs_filename(aBuf)))
	{
		log_error("server", "The name '%s' cannot be used for maps because not all platforms support it", aBuf);
		return 0;
	}
	if(!GameServer()->OnMapChange(aBuf, sizeof(aBuf)))
	{
		return 0;
	}
	if(!GameServer()->Map()->Load(pMapName, Storage(), aBuf, IStorage::TYPE_ALL))
	{
		return 0;
	}

	// reinit snapshot ids
	m_IdPool.TimeoutIds();

	// get the crc of the map
	m_aCurrentMapSha256[MAP_TYPE_SIX] = GameServer()->Map()->Sha256();
	m_aCurrentMapCrc[MAP_TYPE_SIX] = GameServer()->Map()->Crc();
	char aBufMsg[256];
	char aSha256[SHA256_MAXSTRSIZE];
	sha256_str(m_aCurrentMapSha256[MAP_TYPE_SIX], aSha256, sizeof(aSha256));
	str_format(aBufMsg, sizeof(aBufMsg), "%s sha256 is %s", aBuf, aSha256);
	Console()->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "server", aBufMsg);

	// load complete map into memory for download
	{
		free(m_apCurrentMapData[MAP_TYPE_SIX]);
		void *pData;
		Storage()->ReadFile(aBuf, IStorage::TYPE_ALL, &pData, &m_aCurrentMapSize[MAP_TYPE_SIX]);
		m_apCurrentMapData[MAP_TYPE_SIX] = (unsigned char *)pData;
	}

	if(Config()->m_SvMapsBaseUrl[0])
	{
		char aEscaped[256];
		str_format(aBuf, sizeof(aBuf), "%s_%s.map", pMapName, aSha256);
		EscapeUrl(aEscaped, aBuf);
		str_format(m_aMapDownloadUrl, sizeof(m_aMapDownloadUrl), "%s%s", Config()->m_SvMapsBaseUrl, aEscaped);
	}
	else
	{
		m_aMapDownloadUrl[0] = '\0';
	}

	// load sixup version of the map
	if(Config()->m_SvSixup)
	{
		str_format(aBuf, sizeof(aBuf), "maps7/%s.map", pMapName);
		void *pData;
		if(!Storage()->ReadFile(aBuf, IStorage::TYPE_ALL, &pData, &m_aCurrentMapSize[MAP_TYPE_SIXUP]))
		{
			Config()->m_SvSixup = 0;
			if(m_pRegister)
			{
				m_pRegister->OnConfigChange();
			}
			log_error("sixup", "couldn't load map %s", aBuf);
			log_info("sixup", "disabling 0.7 compatibility");
		}
		else
		{
			free(m_apCurrentMapData[MAP_TYPE_SIXUP]);
			m_apCurrentMapData[MAP_TYPE_SIXUP] = (unsigned char *)pData;

			m_aCurrentMapSha256[MAP_TYPE_SIXUP] = sha256(m_apCurrentMapData[MAP_TYPE_SIXUP], m_aCurrentMapSize[MAP_TYPE_SIXUP]);
			m_aCurrentMapCrc[MAP_TYPE_SIXUP] = crc32(0, m_apCurrentMapData[MAP_TYPE_SIXUP], m_aCurrentMapSize[MAP_TYPE_SIXUP]);
			sha256_str(m_aCurrentMapSha256[MAP_TYPE_SIXUP], aSha256, sizeof(aSha256));
			str_format(aBufMsg, sizeof(aBufMsg), "%s sha256 is %s", aBuf, aSha256);
			Console()->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "sixup", aBufMsg);
		}
	}
	if(!Config()->m_SvSixup)
	{
		free(m_apCurrentMapData[MAP_TYPE_SIXUP]);
		m_apCurrentMapData[MAP_TYPE_SIXUP] = nullptr;
	}

	for(int i = 0; i < MAX_CLIENTS; i++)
		m_aPrevStates[i] = m_aClients[i].m_State;

	return 1;
}

void CServer::UpdateDebugDummies(bool ForceDisconnect)
{
	if(m_PreviousDebugDummies == g_Config.m_SvAddDummies && !ForceDisconnect)
		return;

	g_Config.m_SvAddDummies = std::clamp(g_Config.m_SvAddDummies, 0, MaxClients());
	for(int DummyIndex = 0; DummyIndex < std::max(m_PreviousDebugDummies, g_Config.m_SvAddDummies); ++DummyIndex)
	{
		const bool AddDummy = !ForceDisconnect && DummyIndex < g_Config.m_SvAddDummies;
		const int ClientId = MaxClients() - DummyIndex - 1;
		CClient &Client = m_aClients[ClientId];
		if(AddDummy && m_aClients[ClientId].m_State == CClient::STATE_EMPTY)
		{
			NewClientCallback(ClientId, this, false);
			Client.m_DebugDummy = true;

			// See https://en.wikipedia.org/wiki/Unique_local_address
			Client.m_DebugDummyAddr.type = NETTYPE_IPV6;
			Client.m_DebugDummyAddr.ip[0] = 0xfd;
			// Global ID (40 bits): random
			secure_random_fill(&Client.m_DebugDummyAddr.ip[1], 5);
			// Subnet ID (16 bits): constant
			Client.m_DebugDummyAddr.ip[6] = 0xc0;
			Client.m_DebugDummyAddr.ip[7] = 0xde;
			// Interface ID (64 bits): set to client ID
			Client.m_DebugDummyAddr.ip[8] = 0x00;
			Client.m_DebugDummyAddr.ip[9] = 0x00;
			Client.m_DebugDummyAddr.ip[10] = 0x00;
			Client.m_DebugDummyAddr.ip[11] = 0x00;
			uint_to_bytes_be(&Client.m_DebugDummyAddr.ip[12], ClientId);
			// Port: random like normal clients
			Client.m_DebugDummyAddr.port = secure_rand_below(65535 - 1024) + 1024;
			net_addr_str(&Client.m_DebugDummyAddr, Client.m_aDebugDummyAddrString.data(), Client.m_aDebugDummyAddrString.size(), true);
			net_addr_str(&Client.m_DebugDummyAddr, Client.m_aDebugDummyAddrStringNoPort.data(), Client.m_aDebugDummyAddrStringNoPort.size(), false);

			GameServer()->OnClientConnected(ClientId, nullptr);
			Client.m_State = CClient::STATE_INGAME;
			Client.m_DDNetVersion = DDNET_VERSION_NUMBER;
			Client.m_GotDDNetVersionPacket = true;
			Client.m_DDNetVersionSettled = true;
			OverrideClientName(ClientId, "Dummy");
			GameServer()->OnClientEnter(ClientId);
		}
		else if(!AddDummy && Client.m_DebugDummy)
		{
			DelClientCallback(ClientId, "", this);
		}
	}

	m_PreviousDebugDummies = ForceDisconnect ? 0 : g_Config.m_SvAddDummies;
}

void CServer::WritePortFile()
{
	const char *pPortFile = Config()->m_SvPortFile;
	if(pPortFile[0] == '\0')
	{
		return;
	}

	char aPortFileTmp[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aPortFileTmp, sizeof(aPortFileTmp), pPortFile);
	IOHANDLE PortFile = Storage()->OpenFile(aPortFileTmp, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(PortFile != nullptr)
	{
		char aPort[8];
		const int Length = str_format(aPort, sizeof(aPort), "%d", m_NetServer.Address().port);
		const bool Written = io_write(PortFile, aPort, Length) == (unsigned)Length;
		if(io_close(PortFile) == 0 && Written &&
			Storage()->RenameFile(aPortFileTmp, pPortFile, IStorage::TYPE_SAVE))
		{
			return;
		}
		Storage()->RemoveFile(aPortFileTmp, IStorage::TYPE_SAVE);
	}
	log_error("server", "Failed to write port file '%s'", pPortFile);
}

int CServer::Run()
{
	if(m_RunServer == UNINITIALIZED)
		m_RunServer = RUNNING;

	m_AuthManager.Init();

	if(Config()->m_Debug)
	{
		g_UuidManager.DebugDump();
	}

	{
		int Size = GameServer()->PersistentClientDataSize();
		for(auto &Client : m_aClients)
		{
			Client.m_HasPersistentData = false;
			Client.m_pPersistentData = malloc(Size);
		}
	}
	m_pPersistentData = malloc(GameServer()->PersistentDataSize());

	// load map
	if(!LoadMap(Config()->m_SvMap))
	{
		log_error("server", "failed to load map. mapname='%s'", Config()->m_SvMap);
		return -1;
	}

	if(Config()->m_SvSqliteFile[0] != '\0')
	{
		if(!fs_is_relative_path(Config()->m_SvSqliteFile))
		{
			log_error("server", "sv_sqlite_file must be a relative path. path='%s'", Config()->m_SvSqliteFile);
			return -1;
		}
		char aFullPath[IO_MAX_PATH_LENGTH];
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, Config()->m_SvSqliteFile, aFullPath, sizeof(aFullPath));

		if(Config()->m_SvUseSql)
		{
			DbPool()->RegisterSqliteDatabase(CDbConnectionPool::WRITE_BACKUP, aFullPath);
		}
		else
		{
			DbPool()->RegisterSqliteDatabase(CDbConnectionPool::READ, aFullPath);
			DbPool()->RegisterSqliteDatabase(CDbConnectionPool::WRITE, aFullPath);
		}
	}

	// start server
	NETADDR BindAddr;
	if(g_Config.m_Bindaddr[0] == '\0')
	{
		mem_zero(&BindAddr, sizeof(BindAddr));
	}
	else if(net_host_lookup(g_Config.m_Bindaddr, &BindAddr, NETTYPE_ALL) != 0)
	{
		log_error("server", "The configured bindaddr '%s' cannot be resolved", g_Config.m_Bindaddr);
		return -1;
	}
	BindAddr.type = Config()->m_SvIpv4Only ? (NETTYPE_IPV4 | NETTYPE_WEBSOCKET_IPV4) : NETTYPE_ALL;

	int Port = Config()->m_SvPort;
	for(BindAddr.port = Port != 0 ? Port : 8303; !m_NetServer.Open(BindAddr, &m_ServerBan, Config()->m_SvMaxClients, Config()->m_SvMaxClientsPerIp); BindAddr.port++)
	{
		if(Port != 0 || BindAddr.port >= 8360)
		{
			log_error("server", "couldn't open socket. port %d might already be in use", BindAddr.port);
			return -1;
		}
	}

	if(Port == 0)
		log_info("server", "using port %d", BindAddr.port);

#if defined(CONF_UPNP)
	m_UPnP.Open(BindAddr);
#endif

	if(!m_pHttp->Init(std::chrono::seconds{2}))
	{
		log_error("server", "Failed to initialize the HTTP client.");
		return -1;
	}
	m_WebhookHttpReady = true;

	WritePortFile();

	m_pEngine = Kernel()->RequestInterface<IEngine>();
	m_pRegister = CreateRegister(&g_Config, m_pConsole, m_pEngine, m_pHttp, g_Config.m_SvRegisterPort > 0 ? g_Config.m_SvRegisterPort : this->Port(), m_NetServer.GetGlobalToken());

	m_NetServer.SetCallbacks(NewClientCallback, NewClientNoAuthCallback, ClientRejoinCallback, DelClientCallback, this);

	m_Econ.Init(Config(), Console(), &m_ServerBan);

	m_Fifo.Init(Console(), Config()->m_SvInputFifo, CFGFLAG_SERVER);

	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "server name is '%s'", Config()->m_SvName);
	Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", aBuf);

	Antibot()->Init();
	GameServer()->OnInit(nullptr);
	if(ErrorShutdown())
	{
		m_RunServer = STOPPING;
	}
	Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", "version " GAME_RELEASE_VERSION " on " CONF_PLATFORM_STRING " " CONF_ARCH_STRING);
	if(GIT_SHORTREV_HASH)
	{
		str_format(aBuf, sizeof(aBuf), "git revision hash: %s", GIT_SHORTREV_HASH);
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", aBuf);
	}

	ReadAnnouncementsFile();
	InitMaplist();

	// process pending commands
	m_pConsole->StoreCommands(false);
	m_ModerationEventsReady = true;
	m_pRegister->OnConfigChange();
	if(g_Config.m_DcRecordsWebhookUrl[0] || g_Config.m_DcReportsWebhookUrl[0])
		CreateRunDemoRecorder(g_Config.m_DcRecordsWebhookUrl, g_Config.m_DcReportsWebhookUrl);
	else if(g_Config.m_DcModerationWebhookUrl[0])
		KeepReplays();

	if(m_AuthManager.IsGenerated())
	{
		log_info("server", "+-------------------------+");
		log_info("server", "| rcon password: '%s' |", Config()->m_SvRconPassword);
		log_info("server", "+-------------------------+");
	}

	// <FoxNet
	if(Config()->m_SvScriptStartup[0])
	{
		char aScriptingBuf[256];
		str_format(aScriptingBuf, sizeof(aScriptingBuf), "chai %s %d", g_Config.m_SvScriptStartup, this->Port());
		Console()->ExecuteLine(aScriptingBuf, IConsole::CLIENT_ID_UNSPECIFIED, false);
	}
	// FoxNet>

	// start game
	{
		bool NonActive = false;

		m_GameStartTime = time_get();

		UpdateServerInfo(false);
		while(m_RunServer < STOPPING)
		{
			if(NonActive)
				PumpNetwork();

			set_new_tick();

			int64_t LastTime = time_get();
			int NewTicks = 0;

			// load new map
			if(m_MapReload || m_SameMapReload || m_CurrentGameTick >= MAX_TICK) // force reload to make sure the ticks stay within a valid range
			{
				const bool SameMapReload = m_SameMapReload;
				// load map
				if(LoadMap(Config()->m_SvMap))
				{
					// <FoxNet
					GameServer()->OnPreReload();
					// FoxNet>

					// new map loaded

					// ask the game for the data it wants to persist past a map change
					for(int i = 0; i < MAX_CLIENTS; i++)
					{
						// STATE_READY clients already have a player and may have an
						// authenticated account even though they have not entered yet.
						if(GameServer()->PlayerExists(i))
						{
							m_aClients[i].m_HasPersistentData = GameServer()->OnClientDataPersist(i, m_aClients[i].m_pPersistentData);
						}
					}

					UpdateDebugDummies(true);
					GameServer()->OnShutdown(m_pPersistentData);
					m_IdPool.Reset();

					for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
					{
						if(m_aClients[ClientId].m_State <= CClient::STATE_AUTH)
							continue;

						if(SameMapReload)
							SendMapReload(ClientId);

						SendMap(ClientId);
						bool HasPersistentData = m_aClients[ClientId].m_HasPersistentData;
						m_aClients[ClientId].Reset();
						m_aClients[ClientId].m_HasPersistentData = HasPersistentData;
						m_aClients[ClientId].m_State = CClient::STATE_CONNECTING;
					}

					m_GameStartTime = time_get();
					m_CurrentGameTick = MIN_TICK;
					// These would lie in the future now and block demos for as long
					std::fill(std::begin(m_aLastRunDemoUploadTick), std::end(m_aLastRunDemoUploadTick), 0);
					std::fill(std::begin(m_aLastReportDemoTick), std::end(m_aLastReportDemoTick), 0);
					std::fill(std::begin(m_aLastModerationDemoTick), std::end(m_aLastModerationDemoTick), 0);
					std::fill(std::begin(m_aLastAntibotDemoTick), std::end(m_aLastAntibotDemoTick), 0);
					Kernel()->ReregisterInterface(GameServer());
					m_ModerationEventsReady = false;
					Console()->StoreCommands(true);
					GameServer()->OnInit(m_pPersistentData);
					Console()->StoreCommands(false);
					m_ModerationEventsReady = true;

					for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
					{
						CClient &Client = m_aClients[ClientId];
						if(Client.m_State < CClient::STATE_PREAUTH)
							continue;

						// When doing a map change, a new Teehistorian file is created. For players that are already
						// on the server, no PlayerJoin event is produced in Teehistorian from the network engine.
						// Record PlayerJoin events here to record the Sixup version and player join event.
						GameServer()->TeehistorianRecordPlayerJoin(ClientId, Client.m_Sixup);

						// Record the players auth state aswell if needed.
						// This was recorded in AuthInit in the past.
						if(IsRconAuthed(ClientId))
						{
							GameServer()->TeehistorianRecordAuthLogin(
								ClientId,
								CAuthManager::AuthLevelToRoleName(GetAuthedState(ClientId)),
								GetAuthName(ClientId));
						}
					}

					if(ErrorShutdown())
					{
						break;
					}
					ExpireServerInfo();
				}
				else
				{
					str_format(aBuf, sizeof(aBuf), "failed to load map. mapname='%s'", Config()->m_SvMap);
					Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", aBuf);
					str_copy(Config()->m_SvMap, GameServer()->Map()->FullName());
				}
			}

			while(LastTime > TickStartTime(m_CurrentGameTick + 1))
			{
				GameServer()->OnPreTickTeehistorian();
				UpdateDebugDummies(false);

				const CClient::CInput *apInput[MAX_CLIENTS] = {};
				for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
				{
					if(m_aClients[ClientId].m_State != CClient::STATE_INGAME)
						continue;
					for(const auto &Input : m_aClients[ClientId].m_aInputs)
					{
						if(Input.m_GameTick == Tick() + 1)
						{
							apInput[ClientId] = &Input;
							break;
						}
					}
					GameServer()->OnClientPredictedEarlyInput(ClientId, apInput[ClientId] == nullptr ? nullptr : apInput[ClientId]->m_aData);
				}

				m_CurrentGameTick++;
				NewTicks++;

				// apply new input
				for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
				{
					if(m_aClients[ClientId].m_State != CClient::STATE_INGAME)
						continue;
					GameServer()->OnClientPredictedInput(ClientId, apInput[ClientId] == nullptr ? nullptr : apInput[ClientId]->m_aData);
				}

				GameServer()->OnTick();
				if(ErrorShutdown())
				{
					break;
				}
			}

			// snap game
			if(NewTicks)
			{
				DoSnapshot();

				// <FoxNet
				UpdateClientRconCommands();
				// FoxNet>
				const int CommandSendingClientId = Tick() % MAX_CLIENTS;
				UpdateClientMaplistEntries(CommandSendingClientId);

				m_Fifo.Update();
				UpdateCommandRelay();
				UpdateCommandRelayPoll();
				UpdateWebhooks();

#if defined(CONF_PLATFORM_ANDROID)
				std::vector<std::string> vAndroidCommandQueue = FetchAndroidServerCommandQueue();
				for(const std::string &Command : vAndroidCommandQueue)
				{
					Console()->ExecuteLineFlag(Command.c_str(), CFGFLAG_SERVER, IConsole::CLIENT_ID_UNSPECIFIED);
				}
#endif

				// master server stuff
				m_pRegister->Update();

				if(m_ServerInfoNeedsUpdate)
				{
					UpdateServerInfo(m_ServerInfoNeedsResend);
				}

				Antibot()->OnEngineTick();

				// handle dnsbl
				if(Config()->m_SvDnsbl)
				{
					for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
					{
						if(m_aClients[ClientId].m_State == CClient::STATE_EMPTY)
							continue;

						if(m_aClients[ClientId].m_DnsblState == EDnsblState::NONE)
						{
							// initiate dnsbl lookup
							InitDnsbl(ClientId);
						}
						else if(m_aClients[ClientId].m_DnsblState == EDnsblState::PENDING &&
							m_aClients[ClientId].m_pDnsblLookup->State() == IJob::STATE_DONE)
						{
							if(m_aClients[ClientId].m_pDnsblLookup->Result() != 0)
							{
								// entry not found -> whitelisted
								m_aClients[ClientId].m_DnsblState = EDnsblState::WHITELISTED;

								str_format(aBuf, sizeof(aBuf), "ClientId=%d addr=<{%s}> secure=%s whitelisted", ClientId, ClientAddrString(ClientId, true), m_NetServer.HasSecurityToken(ClientId) ? "yes" : "no");
								Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "dnsbl", aBuf);
							}
							else
							{
								// entry found -> blacklisted
								m_aClients[ClientId].m_DnsblState = EDnsblState::BLACKLISTED;

								str_format(aBuf, sizeof(aBuf), "ClientId=%d addr=<{%s}> secure=%s blacklisted", ClientId, ClientAddrString(ClientId, true), m_NetServer.HasSecurityToken(ClientId) ? "yes" : "no");
								Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "dnsbl", aBuf);

								if(Config()->m_SvDnsblBan)
								{
									m_NetServer.NetBan()->BanAddr(ClientAddr(ClientId), 60, Config()->m_SvDnsblBanReason, true);
								}
							}
						}
					}
				}
				for(int i = 0; i < MAX_CLIENTS; ++i)
				{
					if(m_aClients[i].m_State == CClient::STATE_REDIRECTED)
					{
						if(time_get() > m_aClients[i].m_RedirectDropTime)
						{
							m_NetServer.Drop(i, "redirected");
						}
					}
				}
			}

			if(!NonActive)
				PumpNetwork();

			NonActive = true;
			for(const auto &Client : m_aClients)
			{
				if(Client.m_State != CClient::STATE_EMPTY)
				{
					NonActive = false;
					break;
				}
			}

			if(NonActive)
			{
				if(Config()->m_SvReloadWhenEmpty == 1)
				{
					m_MapReload = true;
					Config()->m_SvReloadWhenEmpty = 0;
				}
				else if(Config()->m_SvReloadWhenEmpty == 2 && !m_ReloadedWhenEmpty)
				{
					m_MapReload = true;
					m_ReloadedWhenEmpty = true;
				}
			}
			else
			{
				m_ReloadedWhenEmpty = false;
			}

			// wait for incoming data
			if(NonActive && Config()->m_SvShutdownWhenEmpty)
			{
				m_RunServer = STOPPING;
			}
			else if(NonActive &&
				!m_aDemoRecorder[RECORDER_MANUAL].IsRecording() &&
				!m_aDemoRecorder[RECORDER_AUTO].IsRecording())
			{
				net_socket_read_wait(m_NetServer.Socket(), 1s);
			}
			else
			{
				set_new_tick();
				LastTime = time_get();
				const auto MicrosecondsToWait = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::nanoseconds(TickStartTime(m_CurrentGameTick + 1) - LastTime)) + 1us;
				if(MicrosecondsToWait > 0us)
					net_socket_read_wait(m_NetServer.Socket(), MicrosecondsToWait);
			}
			if(IsInterrupted())
			{
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", "interrupted");
				break;
			}
		}
	}
	const char *pDisconnectReason = "Server shutdown";
	if(m_aShutdownReason[0])
		pDisconnectReason = m_aShutdownReason;

	// <FoxNet
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(!m_aClients[i].m_HasPersistentData)
			continue;
		GameServer()->OnClientDataDrop(i, m_aClients[i].m_pPersistentData);
		m_aClients[i].m_HasPersistentData = false;
	}
	GameServer()->OnPreShutdown();
	// FoxNet>

	if(ErrorShutdown())
	{
		log_info("server", "shutdown from game server (%s)", m_aErrorShutdownReason);
		pDisconnectReason = m_aErrorShutdownReason;
	}
	// disconnect all clients on shutdown
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(m_aClients[i].m_State != CClient::STATE_EMPTY)
			m_NetServer.Drop(i, pDisconnectReason);
	}

	m_pRegister->OnShutdown();
	m_Econ.Shutdown();
	m_Fifo.Shutdown();
	m_pRunDemoRecorder.reset();
	m_pWebhookRequest.reset();
	m_pWebhookInFlightQueue = nullptr;
	m_WebhookQueue.clear();
	m_ModerationWebhookQueue.clear();
	m_ReportWebhookQueue.clear();
	m_pHttp->Shutdown();
	Engine()->ShutdownJobs();

	GameServer()->OnShutdown(nullptr);
	GameServer()->Map()->Unload();
	DbPool()->OnShutdown();

#if defined(CONF_UPNP)
	m_UPnP.Shutdown();
#endif
	m_NetServer.Close();

	return ErrorShutdown();
}

void CServer::ConKick(IConsole::IResult *pResult, void *pUser)
{
	if(pResult->NumArguments() > 1)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "Kicked (%s)", pResult->GetString(1));
		((CServer *)pUser)->Kick(pResult->GetVictim(0), aBuf);
	}
	else
	{
		((CServer *)pUser)->Kick(pResult->GetVictim(0), "Kicked by console");
	}
}

void CServer::ConStatus(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = static_cast<CServer *>(pUser);
	const char *pName = pResult->NumArguments() == 1 ? pResult->GetString(0) : "";

	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(pThis->m_aClients[i].m_State == CClient::STATE_EMPTY)
			continue;

		if(!str_utf8_find_nocase(pThis->m_aClients[i].m_aName, pName))
			continue;

		if(pThis->m_aClients[i].IsKnownToGame())
		{
			char aDnsblStr[64] = "";
			if(pThis->Config()->m_SvDnsbl)
			{
				str_format(aDnsblStr, sizeof(aDnsblStr), " dnsbl=%s", DnsblStateStr(pThis->m_aClients[i].m_DnsblState));
			}

			char aAuthStr[128] = "";
			if(pThis->m_aClients[i].m_AuthKey >= 0)
			{
				const char *pAuthStr = "";
				const int AuthState = pThis->GetAuthedState(i);

				if(AuthState == AUTHED_ADMIN)
				{
					pAuthStr = "(Admin)";
				}
				else if(AuthState == AUTHED_MOD)
				{
					pAuthStr = "(Mod)";
				}
				else if(AuthState == AUTHED_HELPER)
				{
					pAuthStr = "(Helper)";
				}

				str_format(aAuthStr, sizeof(aAuthStr), " key='%s' %s", pThis->m_AuthManager.KeyIdent(pThis->m_aClients[i].m_AuthKey), pAuthStr);
			}

			const char *pClientPrefix = "";
			if(pThis->m_aClients[i].m_Sixup)
			{
				pClientPrefix = "0.7:";
			}
			log_info("server", "id=%d addr=<{%s}> name='%s' client=%s%d secure=%s flags=%d%s%s",
				i, pThis->ClientAddrString(i, true), pThis->m_aClients[i].m_aName, pClientPrefix, pThis->m_aClients[i].m_DDNetVersion,
				pThis->m_NetServer.HasSecurityToken(i) ? "yes" : "no", pThis->m_aClients[i].m_Flags, aDnsblStr, aAuthStr);
		}
		else
		{
			log_info("server", "id=%d addr=<{%s}> connecting", i, pThis->ClientAddrString(i, true));
		}
	}
}

static int GetAuthLevel(const char *pLevel)
{
	int Level = -1;
	if(!str_comp_nocase(pLevel, "admin"))
		Level = AUTHED_ADMIN;
	else if(str_startswith(pLevel, "mod"))
		Level = AUTHED_MOD;
	else if(!str_comp_nocase(pLevel, "helper"))
		Level = AUTHED_HELPER;

	return Level;
}

bool CServer::CanClientUseCommandCallback(int ClientId, const IConsole::ICommandInfo *pCommand, void *pUser)
{
	return ((CServer *)pUser)->CanClientUseCommand(ClientId, pCommand);
}

bool CServer::CanClientUseCommand(int ClientId, const IConsole::ICommandInfo *pCommand) const
{
	// make sure we don't affect the wrong client, disallow id targeting commands when a moderator is using id translation
	if(pCommand->TakesClientId() && !ClientSupportsServerMaxClients(ClientId))
		return false;
	if(pCommand->Flags() & CFGFLAG_CHAT)
		return true;
	if(pCommand->Flags() & CMDFLAG_PRACTICE)
		return true;
	if(!IsRconAuthed(ClientId))
		return false;
	return pCommand->GetAccessLevel() >= ConsoleAccessLevel(ClientId);
}

void CServer::AuthRemoveKey(int KeySlot)
{
	m_AuthManager.RemoveKey(KeySlot);
	LogoutKey(KeySlot, "key removal");

	// Update indices.
	for(auto &Client : m_aClients)
	{
		if(Client.m_AuthKey == KeySlot)
		{
			Client.m_AuthKey = -1;
		}
		else if(Client.m_AuthKey > KeySlot)
		{
			--Client.m_AuthKey;
		}
	}
}

void CServer::ConAuthAdd(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = (CServer *)pUser;
	CAuthManager *pManager = &pThis->m_AuthManager;

	const char *pIdent = pResult->GetString(0);
	const char *pLevel = pResult->GetString(1);
	const char *pPw = pResult->GetString(2);

	if(!pManager->IsValidIdent(pIdent))
	{
		log_info("auth", "ident is invalid");
		return;
	}

	int Level = GetAuthLevel(pLevel);
	if(Level == -1)
	{
		log_info("auth", "level can be one of {\"admin\", \"mod(erator)\", \"helper\"}");
		return;
	}
	// back compat to change "mod", "modder" and so on as parameters to "moderator"
	pLevel = CAuthManager::AuthLevelToRoleName(Level);

	bool NeedUpdate = !pManager->NumNonDefaultKeys();
	if(pManager->AddKey(pIdent, pPw, pLevel) < 0)
	{
		pThis->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "auth", "ident already exists");
	}
	else
	{
		if(NeedUpdate)
			pThis->SendRconType(-1, true);
		log_info("auth", "added key ident='%s' level='%s'", pIdent, pLevel);
	}
}

void CServer::ConAuthAddHashed(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = (CServer *)pUser;
	CAuthManager *pManager = &pThis->m_AuthManager;

	const char *pIdent = pResult->GetString(0);
	const char *pLevel = pResult->GetString(1);
	const char *pPw = pResult->GetString(2);
	const char *pSalt = pResult->GetString(3);

	if(!pManager->IsValidIdent(pIdent))
	{
		log_info("auth", "ident is invalid");
		return;
	}

	int Level = GetAuthLevel(pLevel);
	if(Level == -1)
	{
		log_info("auth", "level can be one of {\"admin\", \"mod(erator)\", \"helper\"}");
		return;
	}
	// back compat to change "mod", "modder" and so on as parameters to "moderator"
	pLevel = CAuthManager::AuthLevelToRoleName(Level);

	MD5_DIGEST Hash;
	unsigned char aSalt[SALT_BYTES];

	if(md5_from_str(&Hash, pPw))
	{
		log_info("auth", "Malformed password hash");
		return;
	}
	if(str_hex_decode(aSalt, sizeof(aSalt), pSalt))
	{
		log_info("auth", "Malformed salt hash");
		return;
	}

	bool NeedUpdate = !pManager->NumNonDefaultKeys();

	if(pManager->AddKeyHash(pIdent, Hash, aSalt, pLevel) < 0)
	{
		pThis->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "auth", "ident already exists");
	}
	else
	{
		if(NeedUpdate)
			pThis->SendRconType(-1, true);
		log_info("auth", "added key ident='%s' level='%s'", pIdent, pLevel);
	}
}

void CServer::ConAuthUpdate(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = (CServer *)pUser;
	CAuthManager *pManager = &pThis->m_AuthManager;

	const char *pIdent = pResult->GetString(0);
	const char *pLevel = pResult->GetString(1);
	const char *pPw = pResult->GetString(2);

	int KeySlot = pManager->FindKey(pIdent);
	if(KeySlot == -1)
	{
		log_info("auth", "ident couldn't be found");
		return;
	}

	int Level = GetAuthLevel(pLevel);
	if(Level == -1)
	{
		log_info("auth", "level can be one of {\"admin\", \"mod(erator)\", \"helper\"}");
		return;
	}
	// back compat to change "mod", "modder" and so on as parameters to "moderator"
	pLevel = CAuthManager::AuthLevelToRoleName(Level);

	pManager->UpdateKey(KeySlot, pPw, pLevel);
	pThis->LogoutKey(KeySlot, "key update");

	log_info("auth", "key updated ident='%s' level='%s'", pIdent, pLevel);
}

void CServer::ConAuthUpdateHashed(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = (CServer *)pUser;
	CAuthManager *pManager = &pThis->m_AuthManager;

	const char *pIdent = pResult->GetString(0);
	const char *pLevel = pResult->GetString(1);
	const char *pPw = pResult->GetString(2);
	const char *pSalt = pResult->GetString(3);

	int KeySlot = pManager->FindKey(pIdent);
	if(KeySlot == -1)
	{
		log_info("auth", "ident couldn't be found");
		return;
	}

	int Level = GetAuthLevel(pLevel);
	if(Level == -1)
	{
		log_info("auth", "level can be one of {\"admin\", \"mod(erator)\", \"helper\"}");
		return;
	}
	// back compat to change "mod", "modder" and so on as parameters to "moderator"
	pLevel = CAuthManager::AuthLevelToRoleName(Level);

	MD5_DIGEST Hash;
	unsigned char aSalt[SALT_BYTES];

	if(md5_from_str(&Hash, pPw))
	{
		log_info("auth", "Malformed password hash");
		return;
	}
	if(str_hex_decode(aSalt, sizeof(aSalt), pSalt))
	{
		log_info("auth", "Malformed salt hash");
		return;
	}

	pManager->UpdateKeyHash(KeySlot, Hash, aSalt, pLevel);
	pThis->LogoutKey(KeySlot, "key update");

	log_info("auth", "key updated ident='%s' level='%s'", pIdent, pLevel);
}

void CServer::ConAuthRemove(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = (CServer *)pUser;
	CAuthManager *pManager = &pThis->m_AuthManager;

	const char *pIdent = pResult->GetString(0);

	int KeySlot = pManager->FindKey(pIdent);
	if(KeySlot == -1)
	{
		log_info("auth", "ident couldn't be found");
		return;
	}

	pThis->AuthRemoveKey(KeySlot);

	if(!pManager->NumNonDefaultKeys())
		pThis->SendRconType(-1, false);

	log_info("auth", "key removed, all users logged out");
}

static void ListKeysCallback(const char *pIdent, const char *pRoleName, void *pUser)
{
	log_info("auth", "%s %s", pIdent, pRoleName);
}

void CServer::ConAuthList(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = (CServer *)pUser;
	CAuthManager *pManager = &pThis->m_AuthManager;

	pManager->ListKeys(ListKeysCallback, pThis);
}

void CServer::ConShutdown(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = static_cast<CServer *>(pUser);
	pThis->m_RunServer = STOPPING;
	const char *pReason = pResult->GetString(0);
	if(pReason[0])
	{
		str_copy(pThis->m_aShutdownReason, pReason);
	}
}

void CServer::ConUptime(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = static_cast<CServer *>(pUser);
	// str_time expects centiseconds, convert directly to avoid overflow
	const int64_t UptimeCentisecs = (time_get() - pThis->m_StartTime) / (time_freq() / 100);
	char aTime[64];
	str_time(UptimeCentisecs, ETimeFormat::DAYS, aTime, sizeof(aTime));
	log_info("server", "Uptime %s", aTime);
}

void CServer::DemoRecorder_HandleAutoStart()
{
	if(Config()->m_SvAutoDemoRecord)
	{
		m_aDemoRecorder[RECORDER_AUTO].Stop(IDemoRecorder::EStopMode::KEEP_FILE);

		char aTimestamp[20];
		str_timestamp(aTimestamp, sizeof(aTimestamp));
		char aFilename[IO_MAX_PATH_LENGTH];
		str_format(aFilename, sizeof(aFilename), "demos/auto/server/%s_%s.demo", GameServer()->Map()->BaseName(), aTimestamp);
		m_aDemoRecorder[RECORDER_AUTO].Start(
			Storage(),
			aFilename,
			GameServer()->NetVersion(),
			GameServer()->Map()->BaseName(),
			m_aCurrentMapSha256[MAP_TYPE_SIX],
			m_aCurrentMapCrc[MAP_TYPE_SIX],
			"server",
			m_aCurrentMapSize[MAP_TYPE_SIX],
			m_apCurrentMapData[MAP_TYPE_SIX],
			nullptr,
			nullptr,
			nullptr);

		if(Config()->m_SvAutoDemoMax)
		{
			// clean up auto recorded demos
			CFileCollection AutoDemos;
			AutoDemos.Init(Storage(), "demos/auto/server", "", ".demo", Config()->m_SvAutoDemoMax);
		}
	}
}

bool CServer::RecordsRuns() const
{
	return m_pRunDemoRecorder && m_pRunDemoRecorder->HasRecordsWebhook();
}

void CServer::SaveDemo(int ClientId, float Time, std::shared_ptr<std::atomic<int>> pRank, bool RankUnchanged, const char *pAccountUsername, bool TeamSaved)
{
	if(RecordsRuns())
	{
		m_pRunDemoRecorder->Finish(ClientId, Time, ClientName(ClientId), std::move(pRank), RankUnchanged, pAccountUsername, TeamSaved);
		return;
	}
	if(IsRecording(ClientId))
	{
		char aPlayerName[MAX_NAME_LENGTH];
		str_copy(aPlayerName, m_aClients[ClientId].m_aName);
		str_sanitize_filename(aPlayerName);
		char aNewFilename[IO_MAX_PATH_LENGTH];
		str_format(aNewFilename, sizeof(aNewFilename), "demos/%s_%s_%05.2f.demo", GameServer()->Map()->BaseName(), aPlayerName, Time);
		m_aDemoRecorder[ClientId].Stop(IDemoRecorder::EStopMode::KEEP_FILE, aNewFilename);
	}
}

void CServer::StartRecord(int ClientId)
{
	if(RecordsRuns())
	{
		m_aLastRunDemoUploadTick[ClientId] = 0;
		m_pRunDemoRecorder->Start(ClientId, GameServer()->NetVersion(), GameServer()->Map()->BaseName(), m_aCurrentMapSha256[MAP_TYPE_SIX], m_aCurrentMapCrc[MAP_TYPE_SIX]);
		return;
	}
	if(Config()->m_SvPlayerDemoRecord)
	{
		char aFilename[IO_MAX_PATH_LENGTH];
		str_format(aFilename, sizeof(aFilename), "demos/%s_%d_%d_tmp.demo", GameServer()->Map()->BaseName(), m_NetServer.Address().port, ClientId);
		m_aDemoRecorder[ClientId].Start(
			Storage(),
			aFilename,
			GameServer()->NetVersion(),
			GameServer()->Map()->BaseName(),
			m_aCurrentMapSha256[MAP_TYPE_SIX],
			m_aCurrentMapCrc[MAP_TYPE_SIX],
			"server",
			m_aCurrentMapSize[MAP_TYPE_SIX],
			m_apCurrentMapData[MAP_TYPE_SIX],
			nullptr,
			nullptr,
			nullptr);
	}
}

void CServer::StopRecord(int ClientId)
{
	if(RecordsRuns())
	{
		m_pRunDemoRecorder->Abort(ClientId);
		return;
	}
	if(IsRecording(ClientId))
	{
		m_aDemoRecorder[ClientId].Stop(IDemoRecorder::EStopMode::REMOVE_FILE);
	}
}

bool CServer::IsRecording(int ClientId)
{
	if(RecordsRuns() && ClientId >= 0 && ClientId < MAX_CLIENTS)
		return m_pRunDemoRecorder->IsRecording(ClientId);
	return m_aDemoRecorder[ClientId].IsRecording();
}

const char *CServer::UploadDemo(int ClientId, int Seconds, float Time, const char *pAccountUsername, const char *pRequestedBy)
{
	if(!RecordsRuns())
		return "dc_records_webhook_url was not set when the server started";
	const bool SendRun = Seconds <= 0 && m_pRunDemoRecorder->IsRecording(ClientId);
	if(!SendRun && !m_pRunDemoRecorder->IsReplayActive(ClientId))
		return "nothing is being recorded for this player";
	if(m_aLastRunDemoUploadTick[ClientId] && Tick() - m_aLastRunDemoUploadTick[ClientId] < TickSpeed() * RUN_DEMO_UPLOAD_COOLDOWN_SECONDS)
		return "a demo of this player was already sent a moment ago";
	if(SendRun)
		m_pRunDemoRecorder->Dump(ClientId, std::max(Time, 0.0f), ClientName(ClientId), pAccountUsername, pRequestedBy);
	else if(!m_pRunDemoRecorder->UploadReplay(ClientId, Seconds, Time, ClientName(ClientId), pAccountUsername, pRequestedBy))
		return "the demo recorder is overloaded";
	m_aLastRunDemoUploadTick[ClientId] = Tick();
	return nullptr;
}

void CServer::StartReplay(int ClientId)
{
	const CClient &Client = m_aClients[ClientId];
	const int MapType = Client.m_Sixup ? MAP_TYPE_SIXUP : MAP_TYPE_SIX;
	const char *pMap = GameServer()->Map()->BaseName();
	SHA256_DIGEST Sha256 = m_aCurrentMapSha256[MapType];
	unsigned Crc = m_aCurrentMapCrc[MapType];
	if(Client.m_OverrideMapActive)
	{
		pMap = Client.m_aOverrideMapName;
		const unsigned char *pData;
		unsigned Size;
		if(Client.m_pVisualMapData)
		{
			Sha256 = sha256(Client.m_pVisualMapData, Client.m_VisualMapSize);
			Crc = Client.m_VisualMapCrc;
		}
		else if(!GameServer()->MapData(pMap, Client.m_Sixup, &pData, &Size, &Sha256, &Crc))
			return;
	}
	m_pRunDemoRecorder->StartReplay(ClientId, Client.m_Sixup ? GAME_NETVERSION7 : GameServer()->NetVersion(), pMap, Sha256, Crc, Client.m_Sixup);
}

void CServer::StopReplay(int ClientId)
{
	if(m_pRunDemoRecorder)
		m_pRunDemoRecorder->StopReplay(ClientId);
}

void CServer::StopDemos()
{
	if(m_pRunDemoRecorder)
	{
		m_pRunDemoRecorder->AbortAll();
		for(int i = 0; i < MAX_CLIENTS; i++)
			StopReplay(i);
	}
	for(int i = 0; i < NUM_RECORDERS; i++)
	{
		if(!m_aDemoRecorder[i].IsRecording())
			continue;

		m_aDemoRecorder[i].Stop(i < MAX_CLIENTS ? IDemoRecorder::EStopMode::REMOVE_FILE : IDemoRecorder::EStopMode::KEEP_FILE);
	}
}

void CServer::ConRecord(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = (CServer *)pUser;

	if(pServer->IsRecording(RECORDER_MANUAL))
	{
		pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "demo_recorder", "Demo recorder already recording");
		return;
	}

	char aFilename[IO_MAX_PATH_LENGTH];
	if(pResult->NumArguments())
	{
		str_format(aFilename, sizeof(aFilename), "demos/%s.demo", pResult->GetString(0));
	}
	else
	{
		char aTimestamp[20];
		str_timestamp(aTimestamp, sizeof(aTimestamp));
		str_format(aFilename, sizeof(aFilename), "demos/demo_%s.demo", aTimestamp);
	}
	pServer->m_aDemoRecorder[RECORDER_MANUAL].Start(
		pServer->Storage(),
		aFilename,
		pServer->GameServer()->NetVersion(),
		pServer->GameServer()->Map()->BaseName(),
		pServer->m_aCurrentMapSha256[MAP_TYPE_SIX],
		pServer->m_aCurrentMapCrc[MAP_TYPE_SIX],
		"server",
		pServer->m_aCurrentMapSize[MAP_TYPE_SIX],
		pServer->m_apCurrentMapData[MAP_TYPE_SIX],
		nullptr,
		nullptr,
		nullptr);
}

void CServer::ConStopRecord(IConsole::IResult *pResult, void *pUser)
{
	((CServer *)pUser)->m_aDemoRecorder[RECORDER_MANUAL].Stop(IDemoRecorder::EStopMode::KEEP_FILE);
}

void CServer::ConMapReload(IConsole::IResult *pResult, void *pUser)
{
	((CServer *)pUser)->ReloadMap();
}

void CServer::ConLogout(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = (CServer *)pUser;

	if(pServer->m_RconClientId >= 0 && pServer->m_RconClientId < MAX_CLIENTS &&
		pServer->m_aClients[pServer->m_RconClientId].m_State != CServer::CClient::STATE_EMPTY)
	{
		pServer->LogoutClient(pServer->m_RconClientId, "");
	}
}

void CServer::ConShowIps(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = (CServer *)pUser;

	if(pServer->m_RconClientId >= 0 && pServer->m_RconClientId < MAX_CLIENTS &&
		pServer->m_aClients[pServer->m_RconClientId].m_State != CServer::CClient::STATE_EMPTY)
	{
		if(pResult->NumArguments())
		{
			pServer->m_aClients[pServer->m_RconClientId].m_ShowIps = pResult->GetInteger(0);
		}
		else
		{
			char aStr[9];
			str_format(aStr, sizeof(aStr), "Value: %d", pServer->m_aClients[pServer->m_RconClientId].m_ShowIps);
			pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", aStr);
		}
	}
}

void CServer::ConHideAuthStatus(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = (CServer *)pUser;

	if(pServer->m_RconClientId >= 0 && pServer->m_RconClientId < MAX_CLIENTS &&
		pServer->m_aClients[pServer->m_RconClientId].m_State != CServer::CClient::STATE_EMPTY)
	{
		if(pResult->NumArguments())
		{
			pServer->m_aClients[pServer->m_RconClientId].m_AuthHidden = pResult->GetInteger(0);
		}
		else
		{
			char aStr[9];
			str_format(aStr, sizeof(aStr), "Value: %d", pServer->m_aClients[pServer->m_RconClientId].m_AuthHidden);
			pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", aStr);
		}
	}
}

void CServer::ConForceHighBandwidthOnSpectate(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = (CServer *)pUser;

	if(pServer->m_RconClientId >= 0 && pServer->m_RconClientId < MAX_CLIENTS &&
		pServer->m_aClients[pServer->m_RconClientId].m_State != CServer::CClient::STATE_EMPTY)
	{
		if(pResult->NumArguments())
		{
			pServer->m_aClients[pServer->m_RconClientId].m_ForceHighBandwidthOnSpectate = pResult->GetInteger(0);
		}
		else
		{
			char aStr[9];
			str_format(aStr, sizeof(aStr), "Value: %d", pServer->m_aClients[pServer->m_RconClientId].m_ForceHighBandwidthOnSpectate);
			pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", aStr);
		}
	}
}

void CServer::ConAddSqlServer(IConsole::IResult *pResult, void *pUserData)
{
	CServer *pSelf = (CServer *)pUserData;

	if(!MysqlAvailable())
	{
		log_error("server", "can't add MySQL server: compiled without MySQL support");
		return;
	}

	if(!pSelf->Config()->m_SvUseSql)
		return;

	if(pResult->NumArguments() < 7 || pResult->NumArguments() > 9)
	{
		log_error("server", "7 to 9 arguments are required");
		return;
	}

	CMysqlConfig Config;
	bool Write;
	if(str_comp_nocase(pResult->GetString(0), "r") == 0)
	{
		Write = false;
	}
	else if(str_comp_nocase(pResult->GetString(0), "w") == 0)
	{
		Write = true;
	}
	else
	{
		log_error("server", "choose either 'r' for SqlReadServer or 'w' for SqlWriteServer");
		return;
	}

	str_copy(Config.m_aDatabase, pResult->GetString(1));
	str_copy(Config.m_aPrefix, pResult->GetString(2));
	str_copy(Config.m_aUser, pResult->GetString(3));
	str_copy(Config.m_aPass, pResult->GetString(4));
	str_copy(Config.m_aIp, pResult->GetString(5));
	Config.m_aBindaddr[0] = '\0';
	Config.m_Port = pResult->GetInteger(6);
	Config.m_Setup = pResult->NumArguments() >= 8 ? pResult->GetInteger(7) : true;
	Config.m_UseSsl = pResult->NumArguments() >= 9 ? pResult->GetInteger(8) != 0 : false;
	str_copy(Config.m_aSslCa, g_Config.m_SvSqlSslCa);
	str_copy(Config.m_aSslCert, g_Config.m_SvSqlSslCert);
	str_copy(Config.m_aSslKey, g_Config.m_SvSqlSslKey);

	log_info("server",
		"Adding new Sql%sServer: DB: '%s' Prefix: '%s' User: '%s' IP: <{%s}> Port: %d",
		Write ? "Write" : "Read",
		Config.m_aDatabase, Config.m_aPrefix, Config.m_aUser, Config.m_aIp, Config.m_Port);
	pSelf->DbPool()->RegisterMysqlDatabase(Write ? CDbConnectionPool::WRITE : CDbConnectionPool::READ, &Config);
}

void CServer::ConDumpSqlServers(IConsole::IResult *pResult, void *pUserData)
{
	CServer *pSelf = (CServer *)pUserData;

	if(str_comp_nocase(pResult->GetString(0), "w") == 0)
	{
		pSelf->DbPool()->Print(CDbConnectionPool::WRITE);
		pSelf->DbPool()->Print(CDbConnectionPool::WRITE_BACKUP);
	}
	else if(str_comp_nocase(pResult->GetString(0), "r") == 0)
	{
		pSelf->DbPool()->Print(CDbConnectionPool::READ);
	}
	else
	{
		log_error("server", "choose either 'r' for SqlReadServer or 'w' for SqlWriteServer");
		return;
	}
}

void CServer::ConReloadAnnouncement(IConsole::IResult *pResult, void *pUserData)
{
	CServer *pThis = static_cast<CServer *>(pUserData);
	pThis->ReadAnnouncementsFile();
}

#if defined(CONF_WEBSOCKETS)
void CServer::ConReloadWebsocketCert(IConsole::IResult *pResult, void *pUserData)
{
	websocket_reload_certs();
}
#endif

void CServer::ConReloadMaplist(IConsole::IResult *pResult, void *pUserData)
{
	CServer *pThis = static_cast<CServer *>(pUserData);
	pThis->InitMaplist();
}

void CServer::ConchainSpecialInfoupdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
	{
		CServer *pThis = static_cast<CServer *>(pUserData);
		str_clean_whitespaces(pThis->Config()->m_SvName);
		pThis->ExpireServerInfoAndQueueResend();
	}
}

void CServer::ConchainMaxclientsperipUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
		((CServer *)pUserData)->m_NetServer.SetMaxClientsPerIp(pResult->GetInteger(0));
}

void CServer::ConchainCommandAccessUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	if(pResult->NumArguments() == 2)
	{
		CServer *pThis = static_cast<CServer *>(pUserData);
		const IConsole::ICommandInfo *pInfo = pThis->Console()->GetCommandInfo(pResult->GetString(0), CFGFLAG_SERVER, false);
		IConsole::EAccessLevel OldAccessLevel = IConsole::EAccessLevel::ADMIN;
		if(pInfo)
			OldAccessLevel = pInfo->GetAccessLevel();
		pfnCallback(pResult, pCallbackUserData);
		if(pInfo && OldAccessLevel != pInfo->GetAccessLevel())
		{
			for(int i = 0; i < MAX_CLIENTS; ++i)
			{
				if(pThis->m_aClients[i].m_State == CServer::CClient::STATE_EMPTY)
					continue;
				if(!pThis->IsRconAuthed(i))
					continue;

				const IConsole::EAccessLevel ClientAccessLevel = pThis->ConsoleAccessLevel(i);
				bool HadAccess = OldAccessLevel >= ClientAccessLevel;
				bool HasAccess = pInfo->GetAccessLevel() >= ClientAccessLevel;

				// Nothing changed
				if(HadAccess == HasAccess)
					continue;
				// Command not sent yet. The sending will happen in alphabetical order with correctly updated permissions.
				if(pThis->m_aClients[i].m_pRconCmdToSend && str_comp(pResult->GetString(0), pThis->m_aClients[i].m_pRconCmdToSend->Name()) >= 0)
					continue;

				if(HasAccess)
					pThis->SendRconCmdAdd(pInfo, i);
				else
					pThis->SendRconCmdRem(pInfo, i);
			}
		}
	}
	else
	{
		pfnCallback(pResult, pCallbackUserData);
	}
}

void CServer::LogoutClient(int ClientId, const char *pReason)
{
	if(!IsSixup(ClientId))
	{
		CMsgPacker Msg(NETMSG_RCON_AUTH_STATUS, true);
		Msg.AddInt(0); //authed
		Msg.AddInt(0); //cmdlist
		SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
	}
	else
	{
		CMsgPacker Msg(protocol7::NETMSG_RCON_AUTH_OFF, true, true);
		SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
	}

	m_aClients[ClientId].m_AuthTries = 0;
	m_aClients[ClientId].m_pRconCmdToSend = nullptr;
	m_aClients[ClientId].m_MaplistEntryToSend = CClient::MAPLIST_UNINITIALIZED;

	if(*pReason)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Logged out by %s.", pReason);
		SendRconLine(ClientId, aBuf);
		log_info("server", "ClientId=%d with key='%s' logged out by %s", ClientId, m_AuthManager.KeyIdent(m_aClients[ClientId].m_AuthKey), pReason);
	}
	else
	{
		SendRconLine(ClientId, "Logout successful.");
		log_info("server", "ClientId=%d with key='%s' logged out", ClientId, m_AuthManager.KeyIdent(m_aClients[ClientId].m_AuthKey));
	}

	m_aClients[ClientId].m_AuthKey = -1;

	GameServer()->OnSetAuthed(ClientId, nullptr);
}

void CServer::LogoutKey(int Key, const char *pReason)
{
	for(int i = 0; i < MAX_CLIENTS; i++)
		if(m_aClients[i].m_AuthKey == Key)
			LogoutClient(i, pReason);
}

void CServer::ConchainRconPasswordChangeGeneric(const char *pRoleName, const char *pCurrent, IConsole::IResult *pResult)
{
	if(pResult->NumArguments() == 1)
	{
		int KeySlot = m_AuthManager.DefaultKey(pRoleName);
		const char *pNew = pResult->GetString(0);
		if(str_comp(pCurrent, pNew) == 0)
		{
			return;
		}
		if(KeySlot == -1 && pNew[0])
		{
			m_AuthManager.AddDefaultKey(pRoleName, pNew);
		}
		else if(KeySlot >= 0)
		{
			if(!pNew[0])
			{
				AuthRemoveKey(KeySlot);
				// Already logs users out.
			}
			else
			{
				m_AuthManager.UpdateKey(KeySlot, pNew, pRoleName);
				LogoutKey(KeySlot, "key update");
			}
		}
	}
}

void CServer::ConchainRconPasswordChange(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pThis = static_cast<CServer *>(pUserData);
	pThis->ConchainRconPasswordChangeGeneric(RoleName::ADMIN, pThis->Config()->m_SvRconPassword, pResult);
	pfnCallback(pResult, pCallbackUserData);
}

void CServer::ConchainRconModPasswordChange(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pThis = static_cast<CServer *>(pUserData);
	pThis->ConchainRconPasswordChangeGeneric(RoleName::MODERATOR, pThis->Config()->m_SvRconModPassword, pResult);
	pfnCallback(pResult, pCallbackUserData);
}

void CServer::ConchainRconHelperPasswordChange(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pThis = static_cast<CServer *>(pUserData);
	pThis->ConchainRconPasswordChangeGeneric(RoleName::HELPER, pThis->Config()->m_SvRconHelperPassword, pResult);
	pfnCallback(pResult, pCallbackUserData);
}

void CServer::ConchainReservedSlotsAuthLevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	const char *pValue = pResult->GetString(0);
	if(pResult->NumArguments() && pResult->GetString(0)[0] != '\0' && !CAuthManager::RoleNameToAuthLevel(pValue).has_value())
	{
		if(str_comp(pValue, "1") == 0)
		{
			log_warn("server", "got deprecated value %s for sv_reserved_slots_auth_level, please use \"helper\" instead", pValue);
		}
		else if(str_comp(pValue, "2") == 0)
		{
			log_warn("server", "got deprecated value %s for sv_reserved_slots_auth_level, please use \"moderator\" instead", pValue);
		}
		else if(str_comp(pValue, "3") == 0)
		{
			log_warn("server", "got deprecated value %s for sv_reserved_slots_auth_level, please use \"admin\" instead", pValue);
		}
		else if(str_comp(pValue, "4") == 0)
		{
			log_warn("server", "got deprecated value %s for sv_reserved_slots_auth_level, please use \"\" instead", pValue);
		}
		else
		{
			log_error("server", "Value can only be one of those: helper, moderator, admin or empty");
			return;
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CServer::ConchainMapUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pThis = static_cast<CServer *>(pUserData);
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() >= 1 && pThis->GameServer()->Map()->IsLoaded())
	{
		pThis->m_MapReload = str_comp(pThis->Config()->m_SvMap, pThis->GameServer()->Map()->FullName()) != 0;
	}
}

void CServer::ConchainSixupUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	CServer *pThis = static_cast<CServer *>(pUserData);
	if(pResult->NumArguments() >= 1 && pThis->GameServer()->Map()->IsLoaded())
	{
		pThis->m_MapReload |= (pThis->m_apCurrentMapData[MAP_TYPE_SIXUP] != nullptr) != (pResult->GetInteger(0) != 0);
	}
}

void CServer::ConchainRegisterCommunityTokenRedact(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	// community tokens look like this:
	// ddtc_6DnZq5Ix0J2kvDHbkPNtb6bsZxOVQg4ly2jw. The first 11 bytes are
	// shared between the token and the verification token, so they're
	// semi-public. Redact everything beyond that point.
	static constexpr int REDACT_FROM = 11;
	if(pResult->NumArguments() == 0 && str_length(g_Config.m_SvRegisterCommunityToken) > REDACT_FROM)
	{
		char aTruncated[16];
		str_truncate(aTruncated, sizeof(aTruncated), g_Config.m_SvRegisterCommunityToken, REDACT_FROM);
		log_info("config", "Value: %s[REDACTED] (total length %d)", aTruncated, str_length(g_Config.m_SvRegisterCommunityToken));
		return;
	}
	pfnCallback(pResult, pCallbackUserData);
}

void CServer::ConchainLoglevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pSelf = (CServer *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
	{
		pSelf->m_pFileLogger->SetFilter(CLogFilter{IConsole::ToLogLevelFilter(g_Config.m_Loglevel)});
	}
}

void CServer::ConchainStdoutOutputLevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pSelf = (CServer *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pSelf->m_pStdoutLogger)
	{
		pSelf->m_pStdoutLogger->SetFilter(CLogFilter{IConsole::ToLogLevelFilter(g_Config.m_StdoutOutputLevel)});
	}
}

void CServer::ConchainAnnouncementFilename(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pSelf = (CServer *)pUserData;
	bool Changed = pResult->NumArguments() && str_comp(pResult->GetString(0), g_Config.m_SvAnnouncementFilename);
	pfnCallback(pResult, pCallbackUserData);
	if(Changed)
	{
		pSelf->ReadAnnouncementsFile();
	}
}

void CServer::ConchainInputFifo(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CServer *pSelf = (CServer *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pSelf->m_Fifo.IsInit())
	{
		pSelf->m_Fifo.Shutdown();
		pSelf->m_Fifo.Init(pSelf->Console(), pSelf->Config()->m_SvInputFifo, CFGFLAG_SERVER);
	}
}

#if defined(CONF_FAMILY_UNIX)
void CServer::ConchainConnLoggingServerChange(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() == 1)
	{
		CServer *pServer = (CServer *)pUserData;

		// open socket to send new connections
		if(!pServer->m_ConnLoggingSocketCreated)
		{
			pServer->m_ConnLoggingSocket = net_unix_create_unnamed();
			if(pServer->m_ConnLoggingSocket == -1)
			{
				pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", "Failed to created socket for communication with the connection logging server.");
			}
			else
			{
				pServer->m_ConnLoggingSocketCreated = true;
			}
		}

		// set the destination address for the connection logging
		net_unix_set_addr(&pServer->m_ConnLoggingDestAddr, pResult->GetString(0));
	}
}
#endif

void CServer::RegisterCommands()
{
	m_pConsole = Kernel()->RequestInterface<IConsole>();
	m_pGameServer = Kernel()->RequestInterface<IGameServer>();
	m_pHttp = Kernel()->RequestInterface<IEngineHttp>();
	m_pStorage = Kernel()->RequestInterface<IStorage>();
	m_pAntibot = Kernel()->RequestInterface<IEngineAntibot>();

	// register console commands
	Console()->Register("kick", "v[id] ?r[reason]", CFGFLAG_SERVER, ConKick, this, "Kick player with specified id for any reason");
	Console()->Register("status", "?r[name]", CFGFLAG_SERVER, ConStatus, this, "List players containing name or all players");
	Console()->Register("shutdown", "?r[reason]", CFGFLAG_SERVER, ConShutdown, this, "Shut down");
	Console()->Register("relay_local", "r[command]", CFGFLAG_SERVER, ConRelayLocal, this, "Run a command on every instance on this VPS");
	Console()->Register("relay_all", "r[command]", CFGFLAG_SERVER, ConRelayAll, this, "Run a command on every instance across all VPSs");
	Console()->Register("relay_status", "", CFGFLAG_SERVER, ConRelayStatus, this, "Show local command relay queue and connection state");
	Console()->Register("uptime", "", CFGFLAG_SERVER, ConUptime, this, "Show server uptime");
	Console()->Register("logout", "", CFGFLAG_SERVER, ConLogout, this, "Logout of rcon");
	Console()->Register("show_ips", "?i[show]", CFGFLAG_SERVER, ConShowIps, this, "Show IP addresses in rcon commands (1 = on, 0 = off)");
	Console()->Register("hide_auth_status", "?i[hide]", CFGFLAG_SERVER, ConHideAuthStatus, this, "Opt out of spectator count and hide auth status to non-authed players (1 = hidden, 0 = shown)");
	Console()->Register("force_high_bandwidth_on_spectate", "?i[enable]", CFGFLAG_SERVER, ConForceHighBandwidthOnSpectate, this, "Force high bandwidth mode when spectating (1 = on, 0 = off)");

	Console()->Register("record", "?s[file]", CFGFLAG_SERVER | CFGFLAG_STORE, ConRecord, this, "Record to a file");
	Console()->Register("stoprecord", "", CFGFLAG_SERVER, ConStopRecord, this, "Stop recording");

	Console()->Register("reload", "", CFGFLAG_SERVER, ConMapReload, this, "Reload the map");

	Console()->Register("add_sqlserver", "s['r'|'w'] s[Database] s[Prefix] s[User] s[Password] s[IP] i[Port] ?i[SetUpDatabase ?] ?i[SSL ?]", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, ConAddSqlServer, this, "add a sqlserver");
	Console()->Register("dump_sqlservers", "s['r'|'w']", CFGFLAG_SERVER, ConDumpSqlServers, this, "dumps all sqlservers readservers = r, writeservers = w");

	Console()->Register("auth_add", "s[ident] s[level] r[pw]", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, ConAuthAdd, this, "Add a rcon key");
	Console()->Register("auth_add_p", "s[ident] s[level] s[hash] s[salt]", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, ConAuthAddHashed, this, "Add a prehashed rcon key");
	Console()->Register("auth_change", "s[ident] s[level] r[pw]", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, ConAuthUpdate, this, "Update a rcon key");
	Console()->Register("auth_change_p", "s[ident] s[level] s[hash] s[salt]", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, ConAuthUpdateHashed, this, "Update a rcon key with prehashed data");
	Console()->Register("auth_remove", "s[ident]", CFGFLAG_SERVER | CFGFLAG_NONTEEHISTORIC, ConAuthRemove, this, "Remove a rcon key");
	Console()->Register("auth_list", "", CFGFLAG_SERVER, ConAuthList, this, "List all rcon keys");

	Console()->Register("reload_announcement", "", CFGFLAG_SERVER, ConReloadAnnouncement, this, "Reload the announcements");
	Console()->Register("reload_maplist", "", CFGFLAG_SERVER, ConReloadMaplist, this, "Reload the maplist");
#if defined(CONF_WEBSOCKETS)
	Console()->Register("reload_websocket_cert", "", CFGFLAG_SERVER, ConReloadWebsocketCert, this, "Reload the TLS certificate used for websocket connections");
#endif

	RustVersionRegister(*Console());

	Console()->Chain("sv_name", ConchainSpecialInfoupdate, this);
	Console()->Chain("password", ConchainSpecialInfoupdate, this);
	Console()->Chain("sv_reserved_slots", ConchainSpecialInfoupdate, this);
	Console()->Chain("sv_spectator_slots", ConchainSpecialInfoupdate, this);
	// <FoxNet
	Console()->Chain("sv_foxnet_type", ConchainSpecialInfoupdate, this);
	Console()->Chain("sv_accounts_forced", ConchainSpecialInfoupdate, this);
	// FoxNet>

	Console()->Chain("sv_max_clients_per_ip", ConchainMaxclientsperipUpdate, this);
	Console()->Chain("access_level", ConchainCommandAccessUpdate, this);

	Console()->Chain("sv_rcon_password", ConchainRconPasswordChange, this);
	Console()->Chain("sv_rcon_mod_password", ConchainRconModPasswordChange, this);
	Console()->Chain("sv_rcon_helper_password", ConchainRconHelperPasswordChange, this);
	Console()->Chain("sv_reserved_slots_auth_level", ConchainReservedSlotsAuthLevel, this);
	Console()->Chain("sv_map", ConchainMapUpdate, this);
	Console()->Chain("sv_sixup", ConchainSixupUpdate, this);
	Console()->Chain("sv_register_community_token", ConchainRegisterCommunityTokenRedact, nullptr);

	Console()->Chain("loglevel", ConchainLoglevel, this);
	Console()->Chain("stdout_output_level", ConchainStdoutOutputLevel, this);

	Console()->Chain("sv_announcement_filename", ConchainAnnouncementFilename, this);

	Console()->Chain("sv_input_fifo", ConchainInputFifo, this);

#if defined(CONF_FAMILY_UNIX)
	Console()->Chain("sv_conn_logging_server", ConchainConnLoggingServerChange, this);
#endif
	// <FoxNet
	Console()->Register("client_infos", "?i[type]", CFGFLAG_SERVER, ConClientInfo, this, "Prints information about what clients players are using");
	Console()->Register("high_bandwidth", "?i[enable]", CFGFLAG_SERVER, ConHighBandwidth, this, "set high bandwidth");
	Console()->Register("get_traffic", "?v[id]", CFGFLAG_SERVER, ConGetClientTraffic, this, "get traffic in kb/s");
	Console()->Register("send_map_visually", "s[name] ?v[id]", CFGFLAG_SERVER, ConSendMap, this, "Sends player (id) a map, only visually");
	// FoxNet>
	// register console commands in sub parts
	m_ServerBan.InitServerBan(Console(), Storage(), this);
	m_NameBans.InitConsole(Console());
	m_pGameServer->OnConsoleInit();
	Console()->SetCanUseCommandCallback(CanClientUseCommandCallback, this);
	Console()->SetCommandAuditCallback(CommandAuditCallback, this);
}

std::optional<int> CServer::SnapNewId()
{
	return m_IdPool.NewId();
}

void CServer::SnapFreeId(int Id)
{
	m_IdPool.FreeId(Id);
}

bool CServer::SnapNewItem(int Type, int Id, const void *pData, int Size)
{
	return m_SnapshotBuilder.NewItem(Type, Id, pData, Size);
}

void CServer::SnapSetStaticsize(int ItemType, int Size)
{
	m_SnapshotDelta.SetStaticsize(ItemType, Size);
}

void CServer::SnapSetStaticsize7(int ItemType, int Size)
{
	m_SnapshotDeltaSixup.SetStaticsize(ItemType, Size);
}

CServer *CreateServer() { return new CServer(); }

// DDRace

void CServer::ReadAnnouncementsFile()
{
	m_vAnnouncements.clear();

	if(g_Config.m_SvAnnouncementFilename[0] == '\0')
		return;

	CLineReader LineReader;
	if(!LineReader.OpenFile(m_pStorage->OpenFile(g_Config.m_SvAnnouncementFilename, IOFLAG_READ, IStorage::TYPE_ALL)))
	{
		log_error("server", "Failed load announcements from '%s'", g_Config.m_SvAnnouncementFilename);
		return;
	}
	while(const char *pLine = LineReader.Get())
	{
		if(str_length(pLine) && pLine[0] != '#')
		{
			m_vAnnouncements.emplace_back(pLine);
		}
	}
	log_info("server", "Loaded %" PRIzu " announcements", m_vAnnouncements.size());
}

const char *CServer::GetAnnouncementLine()
{
	if(m_vAnnouncements.empty())
	{
		return nullptr;
	}
	else if(m_vAnnouncements.size() == 1)
	{
		m_AnnouncementLastLine = 0;
	}
	else if(!g_Config.m_SvAnnouncementRandom)
	{
		if(++m_AnnouncementLastLine >= m_vAnnouncements.size())
			m_AnnouncementLastLine %= m_vAnnouncements.size();
	}
	else
	{
		unsigned Rand;
		do
		{
			Rand = rand() % m_vAnnouncements.size();
		} while(Rand == m_AnnouncementLastLine);

		m_AnnouncementLastLine = Rand;
	}

	return m_vAnnouncements[m_AnnouncementLastLine].c_str();
}

struct CSubdirCallbackUserdata
{
	CServer *m_pServer;
	char m_aCurrentFolder[IO_MAX_PATH_LENGTH];
};

int CServer::MaplistEntryCallback(const char *pFilename, int IsDir, int DirType, void *pUser)
{
	CSubdirCallbackUserdata *pUserdata = static_cast<CSubdirCallbackUserdata *>(pUser);
	CServer *pThis = pUserdata->m_pServer;

	if(str_comp(pFilename, ".") == 0 || str_comp(pFilename, "..") == 0)
		return 0;

	char aFilename[IO_MAX_PATH_LENGTH];
	if(pUserdata->m_aCurrentFolder[0] != '\0')
		str_format(aFilename, sizeof(aFilename), "%s/%s", pUserdata->m_aCurrentFolder, pFilename);
	else
		str_copy(aFilename, pFilename);

	if(IsDir)
	{
		CSubdirCallbackUserdata Userdata;
		Userdata.m_pServer = pThis;
		str_copy(Userdata.m_aCurrentFolder, aFilename);
		char aFindPath[IO_MAX_PATH_LENGTH];
		str_format(aFindPath, sizeof(aFindPath), "maps/%s/", aFilename);
		pThis->Storage()->ListDirectory(IStorage::TYPE_ALL, aFindPath, MaplistEntryCallback, &Userdata);
		return 0;
	}

	const char *pSuffix = str_endswith(aFilename, ".map");
	if(!pSuffix) // not ending with .map
		return 0;
	const size_t FilenameLength = pSuffix - aFilename;
	aFilename[FilenameLength] = '\0'; // remove suffix
	if(FilenameLength >= sizeof(CMaplistEntry().m_aName)) // name too long
		return 0;

	pThis->m_vMaplistEntries.emplace_back(aFilename);
	return 0;
}

void CServer::InitMaplist()
{
	m_vMaplistEntries.clear();

	CSubdirCallbackUserdata Userdata;
	Userdata.m_pServer = this;
	Userdata.m_aCurrentFolder[0] = '\0';
	Storage()->ListDirectory(IStorage::TYPE_ALL, "maps/", MaplistEntryCallback, &Userdata);

	std::sort(m_vMaplistEntries.begin(), m_vMaplistEntries.end());
	log_info("server", "Found %d maps for maplist", (int)m_vMaplistEntries.size());

	for(CClient &Client : m_aClients)
	{
		if(Client.m_State != CClient::STATE_INGAME)
			continue;

		// Resend maplist to clients that already got it or are currently getting it
		if(Client.m_MaplistEntryToSend == CClient::MAPLIST_DONE || Client.m_MaplistEntryToSend >= 0)
		{
			Client.m_MaplistEntryToSend = CClient::MAPLIST_UNINITIALIZED;
		}
	}
}

int *CServer::GetIdMap(int ClientId)
{
	return m_aClients[ClientId].m_aIdMap;
}

int *CServer::GetReverseIdMap(int ClientId)
{
	return m_aClients[ClientId].m_aReverseIdMap;
}

bool CServer::SetTimedOut(int ClientId, int OrigId)
{
	if(!m_NetServer.HasErrored(ClientId))
	{
		return false;
	}

	const int Flags = m_aClients[OrigId].m_Flags;
	const int DDNetVersion = m_aClients[OrigId].m_DDNetVersion;
	const bool GotDDNetVersionPacket = m_aClients[OrigId].m_GotDDNetVersionPacket;
	const bool DDNetVersionSettled = m_aClients[OrigId].m_DDNetVersionSettled;
	const CUuid ConnectionId = m_aClients[OrigId].m_ConnectionId;
	char aDDNetVersionStr[sizeof(m_aClients[OrigId].m_aDDNetVersionStr)];
	str_copy(aDDNetVersionStr, m_aClients[OrigId].m_aDDNetVersionStr);
	const int MultiMapIdx = GameServer()->GetMultiMapIdx(ClientId);
	const int OrigMultiMapIdx = GameServer()->GetMultiMapIdx(OrigId);
	const char *pMapName = GameServer()->Map(MultiMapIdx)->BaseName();

	// The login was on the current conn, logout should also be on the current conn
	if(IsRconAuthed(OrigId))
	{
		LogoutClient(OrigId, "Timeout Protection");
	}

	m_NetServer.ResumeOldConnection(ClientId, OrigId);

	m_aClients[ClientId].m_Sixup = m_aClients[OrigId].m_Sixup;
	// This slot keeps playing with the resumed connection, which can use the other
	// protocol version, so its snapshots must not be used as delta base anymore.
	m_aClients[ClientId].m_Snapshots.PurgeAll();
	m_aClients[ClientId].m_LastAckedSnapshot = -1;
	m_aClients[ClientId].m_AuthKey = -1;
	m_aClients[ClientId].m_Flags = Flags;
	m_aClients[ClientId].m_DDNetVersion = DDNetVersion;
	m_aClients[ClientId].m_GotDDNetVersionPacket = GotDDNetVersionPacket;
	m_aClients[ClientId].m_DDNetVersionSettled = DDNetVersionSettled;
	m_aClients[ClientId].m_ConnectionId = ConnectionId;
	str_copy(m_aClients[ClientId].m_aDDNetVersionStr, aDDNetVersionStr);
	m_aClients[ClientId].m_DnsblState = m_aClients[OrigId].m_DnsblState;
	m_aClients[ClientId].m_pDnsblLookup = m_aClients[OrigId].m_pDnsblLookup;

	DelClientCallback(OrigId, "Timeout Protection used", this);

	// ReinitPlayerMap must be called after DelClientCallback to preserve the client id.
	// The order is important for the player initialization algorithm in CPlayerMapping::CPlayerMap::InitPlayer
	// because it loops over all players to find others with the same ip address.
	// IP matching is important for hammerfly/dummy copy to work by guaran-tee-ing dummy and player map have the same ids
	// Never forget: 0.7 really implemented netmsgs for join/leave, means client ids have to be stable across using timeout protection.
	// When InitPlayer runs it has to assign the same client id as before since local id cant be changed in 0.7
	GameServer()->ReinitPlayerMap(ClientId, true);

	// <FoxNet
	if(OrigMultiMapIdx != MultiMapIdx && pMapName[0] != '\0')
		SendMapByName(ClientId, pMapName);
	// FoxNet>

	return true;
}

void CServer::SetErrorShutdown(const char *pReason)
{
	str_copy(m_aErrorShutdownReason, pReason);
}

void CServer::SetLoggers(std::shared_ptr<ILogger> &&pFileLogger, std::shared_ptr<ILogger> &&pStdoutLogger)
{
	m_pFileLogger = pFileLogger;
	m_pStdoutLogger = pStdoutLogger;
}

// <FoxNet
bool CServer::IncludedInServerInfo(int ClientId)
{
	bool Include = true;
	if(m_aClients[ClientId].m_State == CClient::STATE_EMPTY)
		return Include = false;

	if(!GameServer()->IncludedInServerInfo(ClientId))
		Include = false;

	return Include;
}

void CServer::OverrideClientName(int ClientId, const char *pName)
{
	dbg_assert(0 <= ClientId && ClientId < MAX_CLIENTS, "invalid client id");
	if(m_aClients[ClientId].m_State < CClient::STATE_READY)
		return;

	str_copy(m_aClients[ClientId].m_aName, pName);
	// The snapped client info is cached per player, so it has to be told the name changed
	GameServer()->OnClientInfoChange(ClientId);
}

void CServer::CClient::ResetContent()
{
	FreeClientOverrideMap(*this);
	str_copy(m_aCustomClient, "DDNet");
	m_aClientMessage[0] = '\0';
	m_QuietJoin = false;
	m_HighBandwidth = true;
}

void CServer::SetCustomClient(int ClientId, const char *pCustomClient, CUnpacker Unpacker)
{
	if(str_comp(m_aClients[ClientId].m_aCustomClient, "DDNet") != 0)
		return; // Don't process if the client is already identified as a custom client
	str_copy(m_aClients[ClientId].m_aCustomClient, pCustomClient);

	const char *pMessage = Unpacker.GetString();
	if(pMessage && pMessage[0])
		str_copy(m_aClients[ClientId].m_aClientMessage, pMessage);
}

bool CServer::FoxNetNetMsg(int ClientId, int Msg, CUnpacker Unpacker)
{
	if(Unpacker.Error())
		return true;

	switch(Msg)
	{
	case NETMSG_FOXNET_FASTINPUTS: return true;
	case NETMSG_FOXNET_COSMETIC_SNAPS: return true;

	case NETMSG_IAM_QXD:
	{
		SetCustomClient(ClientId, "E-Client", Unpacker);
		return true;
	}

	case NETMSG_IAM_TATER:
	{
		SetCustomClient(ClientId, "T-Client", Unpacker);
		return true;
	}

	case NETMSG_IAM_CACTUS:
	{
		SetCustomClient(ClientId, "Cactus", Unpacker);
		return true;
	}

	case NETMSG_IAM_AIODOB:
	{
		SetCustomClient(ClientId, "Aiodob", Unpacker);
		return true;
	}

	case NETMSG_IAM_FEX:
	{
		SetCustomClient(ClientId, "FeX", Unpacker);
		return true;
	}

	case NETMSG_IAM_STA:
	{
		SetCustomClient(ClientId, "Sta", Unpacker);
		return true;
	}

	case NETMSG_IAM_PULSE:
	{
		SetCustomClient(ClientId, "Pulse", Unpacker);
		return true;
	}

	case NETMSG_IAM_SCLIENT:
	{
		SetCustomClient(ClientId, "S-Client", Unpacker);
		return true;
	}

	case NETMSG_IAM_CHILLERBOT:
	{
		SetCustomClient(ClientId, "ChillerBot", Unpacker);
		return true;
		break;
	}

	case NETMSG_IAM_KOSHKA:
	{
		SetCustomClient(ClientId, "Koshka", Unpacker);
		return true;
	}

	case NETMSG_IAM_RUSHIE:
	{
		SetCustomClient(ClientId, "R-Client", Unpacker);
		return true;
	}

	case NETMSG_IAM_DUCKCLIENT:
	{
		SetCustomClient(ClientId, "Duck/Infclass", Unpacker);
		return true;
	}

	case NETMSG_IAM_AXIS:
	{
		SetCustomClient(ClientId, "Axis", Unpacker);
		return true;
	}

	case NETMSG_IAM_KAIZO:
	{
		SetCustomClient(ClientId, "Kaizo", Unpacker);
		return true;
	}

	case NETMSG_IAM_HOSHIRO:
	{
		SetCustomClient(ClientId, "M-Client", Unpacker);
		return true;
	}

	case NETMSG_IAM_BEST:
	{
		SetCustomClient(ClientId, "B-Client", Unpacker);
		return true;
	}

	case NETMSG_IAM_VILA:
	{
		SetCustomClient(ClientId, "Vila", Unpacker);
		return true;
	}

	case NETMSG_IAM_LION:
	{
		SetCustomClient(ClientId, "Lion", Unpacker);
		return true;
	}

	case NETMSG_IAM_NOFIS:
	{
		SetCustomClient(ClientId, "Nofis", Unpacker);
		return true;
	}

	case NETMSG_IAM_JSCLIENT:
	{
		if(g_Config.m_SvAutoBanJSClient)
		{
			const int BanTime = 60 * 60 * 24; // 24 hours
			m_ServerBan.BanAddr(m_NetServer.ClientAddr(ClientId), BanTime, "Using JS-Client", false);
			return true;
		}
		SetCustomClient(ClientId, "JS-Client", Unpacker);
		return true;
	}
	}
	return false;
}

void CServer::ConHighBandwidth(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = (CServer *)pUser;

	if(pServer->m_RconClientId >= 0 && pServer->m_RconClientId < MAX_CLIENTS &&
		pServer->m_aClients[pServer->m_RconClientId].m_State != CServer::CClient::STATE_EMPTY)
	{
		if(pResult->NumArguments())
		{
			pServer->m_aClients[pServer->m_RconClientId].m_HighBandwidth = pResult->GetInteger(0);
		}
		else
		{
			char aStr[9];
			str_format(aStr, sizeof(aStr), "Value: %d", pServer->m_aClients[pServer->m_RconClientId].m_HighBandwidth);
			pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "server", aStr);
		}
	}
}

void CServer::ConClientInfo(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = static_cast<CServer *>(pUser);

	const int Type = pResult->NumArguments() ? pResult->GetInteger(0) : 0;

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(pThis->m_aClients[ClientId].m_State == CClient::STATE_EMPTY)
			continue;

		if(pThis->m_aClients[ClientId].m_State == CClient::STATE_INGAME)
		{
			const char *pCustomClient = pThis->GetCustomClient(ClientId);
			const char *pName = pThis->m_aClients[ClientId].m_aName;
			const int DDNetVersion = pThis->GetClientVersion(ClientId);

			if(Type == 0)
			{
				if(pThis->m_aClients[ClientId].m_GotDDNetVersionPacket)
					log_info("foxnet", "Name: '%s' (%d) | Client: %s (%d) [%s]", pName, ClientId, pCustomClient, DDNetVersion, pThis->m_aClients[ClientId].m_aDDNetVersionStr);
				else
					log_info("foxnet", "Name: '%s' (%d) | Client: %s (%d) [Client too old]", pName, ClientId, pCustomClient, DDNetVersion);
			}
			else
			{
				if(str_comp(pCustomClient, "DDNet") != 0)
					log_info("foxnet", "Name: '%s' (%d) | Client: %s (%d) [%s]", pName, ClientId, pCustomClient, DDNetVersion, pThis->m_aClients[ClientId].m_aClientMessage);
			}
		}
	}
}

void CServer::ConGetClientTraffic(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = static_cast<CServer *>(pUser);
	const int ClientId = pResult->NumArguments() ? pResult->GetVictim() : pResult->m_ClientId;

	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
	{
		log_info("foxnet", "Invalid ClientId=%d", ClientId);
		return;
	}

	if(pThis->ClientSlotEmpty(ClientId))
		return;

	const double BytesPerTick = pThis->m_aClients[ClientId].m_Traffic; // EMA, bytes/tick
	const double KBps = BytesPerTick * (double)time_freq() / 1024.0; // convert to KB/s
	const double LimitKBps = g_Config.m_SvNetlimit; // KB/s
	const int Alpha = g_Config.m_SvNetlimitAlpha;

	const int64_t Now = time_get();
	const int64_t Since = pThis->m_aClients[ClientId].m_TrafficSince;
	const int MsSinceUpdate = (int)((Now - Since) * 1000 / time_freq());

	if(g_Config.m_SvNetlimit)
	{
		log_info("foxnet", "Name: %s (%d) | In: %.2f KB/s (limit %.0f KB/s, alpha %d) | last %d ms",
			pThis->m_aClients[ClientId].m_aName, ClientId, KBps, LimitKBps, Alpha, MsSinceUpdate);
	}
	else
	{
		// Meter isn’t updated when sv_netlimit is 0 (current code path)
		log_info("foxnet", "Name: %s (%d) | In: %.2f KB/s (alpha %d, sv_netlimit=0) | last %d ms",
			pThis->m_aClients[ClientId].m_aName, ClientId, KBps, Alpha, MsSinceUpdate);
	}
}

void CServer::SetQuietBan(bool Quiet)
{
	m_NetServer.NetBan()->m_QuietBan = Quiet;
}

bool CServer::SendMapByName(int ClientId, const char *pMapName, bool VisualOnly)
{
	dbg_assert(0 <= ClientId && ClientId < MAX_CLIENTS, "invalid client id");

	if(m_aClients[ClientId].m_State != CClient::STATE_INGAME)
	{
		log_info("server", "SendMapByName: client needs to be ingame");
		return false;
	}
	if(!pMapName || !pMapName[0])
	{
		log_info("server", "SendMapByName: empty map name");
		return false;
	}

	const bool Sixup = IsSixup(ClientId);
	char aPath[IO_MAX_PATH_LENGTH];
	if(Sixup)
		str_format(aPath, sizeof(aPath), "maps7/%s.map", pMapName);
	else
		str_format(aPath, sizeof(aPath), "maps/%s.map", pMapName);

	if(!str_valid_filename(fs_filename(aPath)))
	{
		log_info("server", "SendMapByName: invalid map filename '%s'", aPath);
		return false;
	}

	SHA256_DIGEST Sha;
	unsigned Crc;
	unsigned int Size = 0;

	// The map the server itself runs on is already in memory, including the settings that were
	// written into it while loading. Its file might not even exist anymore, so never read it again.
	const bool IsCurrentMap = !Sixup && m_apCurrentMapData[MAP_TYPE_SIX] != nullptr &&
				  str_comp(pMapName, GameServer()->Map()->BaseName()) == 0;
	if(IsCurrentMap)
	{
		Size = m_aCurrentMapSize[MAP_TYPE_SIX];
		Sha = m_aCurrentMapSha256[MAP_TYPE_SIX];
		Crc = m_aCurrentMapCrc[MAP_TYPE_SIX];

		// No override, SendMapData falls back to the current map
		FreeClientOverrideMap(m_aClients[ClientId]);
	}
	else
	{
		// Every other loaded map keeps its bytes too, and SendMapData resolves them by name on each
		// chunk. Reading the file here instead would risk sending a map the server is not running.
		const unsigned char *pData = nullptr;
		const bool Loaded = GameServer()->MapData(pMapName, Sixup, &pData, &Size, &Sha, &Crc);
		if(!Loaded && !VisualOnly)
		{
			log_info("server", "SendMapByName: '%s' is not a loaded map", pMapName);
			return false;
		}

		unsigned char *pVisualData = nullptr;
		if(!Loaded)
		{
			// Nothing simulates this one, it is only for looks, so the file on disk is the only
			// source there is and there is nothing for it to disagree with
			void *pDataVoid = nullptr;
			if(!Storage()->ReadFile(aPath, IStorage::TYPE_ALL, &pDataVoid, &Size))
			{
				log_info("server", "SendMapByName: couldn't load '%s'", aPath);
				return false;
			}
			pVisualData = (unsigned char *)pDataVoid;
			Sha = sha256(pVisualData, Size);
			Crc = crc32(0, pVisualData, Size);
		}

		FreeClientOverrideMap(m_aClients[ClientId]);

		m_aClients[ClientId].m_pVisualMapData = pVisualData;
		m_aClients[ClientId].m_VisualMapSize = pVisualData ? Size : 0;
		m_aClients[ClientId].m_VisualMapCrc = pVisualData ? Crc : 0;
		m_aClients[ClientId].m_OverrideMapActive = true;
		str_copy(m_aClients[ClientId].m_aOverrideMapName, pMapName, sizeof(m_aClients[ClientId].m_aOverrideMapName));
	}

	// Send MAP_DETAILS
	{
		CMsgPacker Msg(NETMSG_MAP_DETAILS, true);
		Msg.AddString(pMapName, 0);
		Msg.AddRaw(&Sha.data, sizeof(Sha.data));
		Msg.AddInt((int)Crc);
		Msg.AddInt(Size);
		Msg.AddString("", 0); // force in-band transfer
		SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
	}

	// Send MAP_CHANGE
	{
		CMsgPacker Msg(NETMSG_MAP_CHANGE, true);
		Msg.AddString(pMapName, 0);
		Msg.AddInt((int)Crc);
		Msg.AddInt(Size);
		if(Sixup)
		{
			Msg.AddInt(Config()->m_SvMapWindow);
			Msg.AddInt(1024 - 128);
			Msg.AddRaw(Sha.data, sizeof(Sha.data));
		}
		SendMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
	}

	StopReplay(ClientId);

	// Prepare client for chunk requests
	m_aClients[ClientId].m_OverrideMapReloading = true;
	m_aClients[ClientId].m_NextMapChunk = 0;
	m_aClients[ClientId].m_NumMapChunks = 0;

	// Keep the player's game state (position, account, entities, etc.)
	// but reset only networking/transient client-side structures so the client
	// will perform the normal loading handshake (READY -> ENTERGAME) against
	// the override map without a full drop.
	if(m_aClients[ClientId].m_State >= CClient::STATE_READY)
	{
		// Reset input buffers and networking-related state only.
		for(auto &Input : m_aClients[ClientId].m_aInputs)
			Input.m_GameTick = -1;
		m_aClients[ClientId].m_CurrentInput = 0;
		mem_zero(&m_aClients[ClientId].m_LastPreInput, sizeof(m_aClients[ClientId].m_LastPreInput));
		mem_zero(&m_aClients[ClientId].m_LatestInput, sizeof(m_aClients[ClientId].m_LatestInput));

		// Purge snapshots so the client will re-request/delta against the new map.
		m_aClients[ClientId].m_Snapshots.PurgeAll();
		m_aClients[ClientId].m_LastAckedSnapshot = -1;
		m_aClients[ClientId].m_LastInputTick = -1;
		m_aClients[ClientId].m_SnapRate = CClient::SNAPRATE_INIT;

		// Reset map download state and misc network flags.
		m_aClients[ClientId].m_NextMapChunk = 0;
		m_aClients[ClientId].m_NumMapChunks = 0;
		m_aClients[ClientId].m_Flags = 0;
		m_aClients[ClientId].m_RedirectDropTime = 0;

		// Ensure the client receives capabilities / map again if needed by client implementation.
		SendRconType(ClientId, m_AuthManager.NumNonDefaultKeys() > 0);
		SendCapabilities(ClientId);
		// We already sent MAP_DETAILS / MAP_CHANGE above.
	}

	// log_info("server", "SendMapByName: sent override map '%s' to cid=%d", pMapName, ClientId);
	return true;
}

void CServer::ConSendMap(IConsole::IResult *pResult, void *pUser)
{
	CServer *pThis = static_cast<CServer *>(pUser);

	const char *pMapName = pResult->GetString(0);
	int ClientId = pResult->NumArguments() > 1 ? pResult->GetInteger(1) : pResult->m_ClientId;
	// Visual only: the map does not have to be one the server has loaded
	pThis->SendMapByName(ClientId, pMapName, true);
}

static std::string EscapeJsonString(const char *pStr)
{
	if(pStr == nullptr)
		return "";

	std::string Out;
	for(const unsigned char *p = (const unsigned char *)pStr; *p; ++p)
	{
		switch(*p)
		{
		case '\"': Out += "\\\""; break;
		case '\\': Out += "\\\\"; break;
		case '\b': Out += "\\b"; break;
		case '\f': Out += "\\f"; break;
		case '\n': Out += "\\n"; break;
		case '\r': Out += "\\r"; break;
		case '\t': Out += "\\t"; break;
		default:
			if(*p < 0x20)
			{
				char aBuf[7];
				str_format(aBuf, sizeof(aBuf), "\\u%04x", (unsigned)*p);
				Out += aBuf;
			}
			else
			{
				Out.push_back((char)*p);
			}
			break;
		}
	}
	return Out;
}

static void TruncateUtf8(std::string &Text, size_t MaxBytes)
{
	if(Text.size() <= MaxBytes)
		return;
	size_t Length = MaxBytes;
	while(Length > 0 && (static_cast<unsigned char>(Text[Length]) & 0xc0) == 0x80)
		--Length;
	Text.resize(Length);
}

static std::string WebhookTitle(const std::string &Title)
{
	std::string Result;
	for(char Ch : Title)
	{
		if(Ch == '\\' || Ch == '`' || Ch == '*' || Ch == '_' || Ch == '~' || Ch == '|' || Ch == '>' || Ch == '[' || Ch == ']')
			Result += '\\';
		Result += Ch;
	}
	TruncateUtf8(Result, 240);
	if(!Result.empty() && Result.back() == '\\')
		Result.pop_back();
	return Result.empty() ? "FoxNet" : Result;
}

static std::string FormatWebhookDuration(int Seconds)
{
	if(Seconds < 0)
		return "permanently";
	if(Seconds % 86400 == 0)
		return "for " + std::to_string(Seconds / 86400) + (Seconds == 86400 ? " day" : " days");
	if(Seconds % 3600 == 0)
		return "for " + std::to_string(Seconds / 3600) + (Seconds == 3600 ? " hour" : " hours");
	if(Seconds % 60 == 0)
		return "for " + std::to_string(Seconds / 60) + (Seconds == 60 ? " minute" : " minutes");
	return "for " + std::to_string(Seconds) + (Seconds == 1 ? " second" : " seconds");
}

void CServer::ConRelayLocal(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = static_cast<CServer *>(pUser);
	if(!g_Config.m_SvCommandRelayUrl[0] || !g_Config.m_SvCommandRelayToken[0])
	{
		pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "command-relay", "relay is not configured");
		return;
	}
	if(!pServer->RelayApplying())
	{
		pServer->OpenRelayOutbox();
		const size_t Before = pServer->m_RelayCommands.size();
		pServer->PublishConsoleCommand(pResult->GetString(0), false, false, false);
		if(pServer->m_RelayCommands.size() > Before)
		{
			char aBuf[96];
			str_format(aBuf, sizeof(aBuf), "queued local event %s", pServer->m_RelayCommands.back().m_Id.c_str());
			pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "command-relay", aBuf);
		}
	}
}

void CServer::ConRelayAll(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = static_cast<CServer *>(pUser);
	if(!g_Config.m_SvCommandRelayUrl[0] || !g_Config.m_SvCommandRelayToken[0])
	{
		pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "command-relay", "relay is not configured");
		return;
	}
	if(!pServer->RelayApplying())
	{
		pServer->OpenRelayOutbox();
		const size_t Before = pServer->m_RelayCommands.size();
		pServer->PublishConsoleCommand(pResult->GetString(0), true, false, false);
		if(pServer->m_RelayCommands.size() > Before)
		{
			char aBuf[96];
			str_format(aBuf, sizeof(aBuf), "queued global event %s", pServer->m_RelayCommands.back().m_Id.c_str());
			pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "command-relay", aBuf);
		}
	}
}

void CServer::ConRelayStatus(IConsole::IResult *pResult, void *pUser)
{
	CServer *pServer = static_cast<CServer *>(pUser);
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "enabled=%d outbox_open=%d pending=%" PRIzu " startup_sync=%d",
		g_Config.m_SvCommandRelayUrl[0] && g_Config.m_SvCommandRelayToken[0],
		pServer->m_pRelayOutbox != nullptr, pServer->m_RelayCommands.size(), pServer->m_RelayPollStartup);
	pServer->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "command-relay", aBuf);
}

bool CServer::PersistRelayCommand(const CRelayCommand &Command)
{
	if(!m_pRelayOutbox)
		return false;
	sqlite3_stmt *pStmt = nullptr;
	const char *pSql = "INSERT OR IGNORE INTO outbox(id,command,scope,retry,replay) VALUES(?,?,?,?,?)";
	if(sqlite3_prepare_v2(m_pRelayOutbox, pSql, -1, &pStmt, nullptr) != SQLITE_OK)
		return false;
	sqlite3_bind_text(pStmt, 1, Command.m_Id.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(pStmt, 2, Command.m_Command.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(pStmt, 3, Command.m_Global ? "global" : "local", -1, SQLITE_STATIC);
	sqlite3_bind_int(pStmt, 4, Command.m_Retry);
	sqlite3_bind_int(pStmt, 5, Command.m_Replay);
	const bool Success = sqlite3_step(pStmt) == SQLITE_DONE;
	sqlite3_finalize(pStmt);
	return Success;
}

void CServer::RemoveRelayCommand(const std::string &Id)
{
	if(!m_pRelayOutbox)
		return;
	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pRelayOutbox, "DELETE FROM outbox WHERE id=?", -1, &pStmt, nullptr) != SQLITE_OK)
	{
		log_error("command-relay", "could not prepare outbox deletion: %s", sqlite3_errmsg(m_pRelayOutbox));
		return;
	}
	sqlite3_bind_text(pStmt, 1, Id.c_str(), -1, SQLITE_TRANSIENT);
	if(sqlite3_step(pStmt) != SQLITE_DONE)
		log_error("command-relay", "could not clear published outbox event: %s", sqlite3_errmsg(m_pRelayOutbox));
	sqlite3_finalize(pStmt);
}

bool CServer::OpenRelayOutbox()
{
	if(m_pRelayOutbox)
		return true;
	if(!Storage() || Port() <= 0)
		return false;
	constexpr const char *pFolder = "command-relay";
	if(!Storage()->FolderExists(pFolder, IStorage::TYPE_SAVE) && !Storage()->CreateFolder(pFolder, IStorage::TYPE_SAVE))
	{
		log_error("command-relay", "could not create outbox folder");
		return false;
	}
	char aLegacyName[64], aName[96], aPath[IO_MAX_PATH_LENGTH];
	str_format(aLegacyName, sizeof(aLegacyName), "command-relay-%d.sqlite3", Port());
	str_format(aName, sizeof(aName), "%s/%s", pFolder, aLegacyName);
	if(Storage()->FileExists(aLegacyName, IStorage::TYPE_SAVE) && !Storage()->FileExists(aName, IStorage::TYPE_SAVE))
	{
		char aLegacyPath[IO_MAX_PATH_LENGTH], aTempName[112], aTempPath[IO_MAX_PATH_LENGTH];
		str_format(aTempName, sizeof(aTempName), "%s.migrating", aName);
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, aLegacyName, aLegacyPath, sizeof(aLegacyPath));
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, aTempName, aTempPath, sizeof(aTempPath));
		Storage()->RemoveFile(aTempName, IStorage::TYPE_SAVE);
		sqlite3 *pLegacy = nullptr, *pNew = nullptr;
		bool Migrated = sqlite3_open_v2(aLegacyPath, &pLegacy, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK &&
				sqlite3_open(aTempPath, &pNew) == SQLITE_OK;
		if(Migrated)
		{
			sqlite3_backup *pBackup = sqlite3_backup_init(pNew, "main", pLegacy, "main");
			Migrated = pBackup && sqlite3_backup_step(pBackup, -1) == SQLITE_DONE;
			if(pBackup)
				Migrated = sqlite3_backup_finish(pBackup) == SQLITE_OK && Migrated;
		}
		if(pNew)
			Migrated = sqlite3_close(pNew) == SQLITE_OK && Migrated;
		if(pLegacy)
			Migrated = sqlite3_close(pLegacy) == SQLITE_OK && Migrated;
		if(Migrated)
			Migrated = Storage()->RenameFile(aTempName, aName, IStorage::TYPE_SAVE);
		if(!Migrated)
		{
			Storage()->RemoveFile(aTempName, IStorage::TYPE_SAVE);
			log_error("command-relay", "could not migrate legacy outbox %s", aLegacyName);
			return false;
		}
		if(Storage()->RemoveFile(aLegacyName, IStorage::TYPE_SAVE))
		{
			char aSidecar[96];
			str_format(aSidecar, sizeof(aSidecar), "%s-wal", aLegacyName);
			Storage()->RemoveFile(aSidecar, IStorage::TYPE_SAVE);
			str_format(aSidecar, sizeof(aSidecar), "%s-shm", aLegacyName);
			Storage()->RemoveFile(aSidecar, IStorage::TYPE_SAVE);
		}
		else
			log_warn("command-relay", "migrated outbox but could not remove %s", aLegacyName);
	}
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, aName, aPath, sizeof(aPath));
	if(sqlite3_open(aPath, &m_pRelayOutbox) != SQLITE_OK)
	{
		log_error("command-relay", "could not open outbox: %s", sqlite3_errmsg(m_pRelayOutbox));
		sqlite3_close(m_pRelayOutbox);
		m_pRelayOutbox = nullptr;
		return false;
	}
	sqlite3_busy_timeout(m_pRelayOutbox, 5000);
	if(sqlite3_exec(m_pRelayOutbox, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;"
					"CREATE TABLE IF NOT EXISTS outbox(seq INTEGER PRIMARY KEY AUTOINCREMENT,"
					"id TEXT NOT NULL UNIQUE, command TEXT NOT NULL, scope TEXT NOT NULL,"
					"retry INTEGER NOT NULL, replay INTEGER NOT NULL);",
		   nullptr, nullptr, nullptr) != SQLITE_OK)
	{
		log_error("command-relay", "could not initialize outbox: %s", sqlite3_errmsg(m_pRelayOutbox));
		sqlite3_close(m_pRelayOutbox);
		m_pRelayOutbox = nullptr;
		return false;
	}
	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pRelayOutbox,
		   "SELECT id,command,scope,retry,replay FROM outbox ORDER BY seq", -1, &pStmt, nullptr) != SQLITE_OK)
	{
		sqlite3_close(m_pRelayOutbox);
		m_pRelayOutbox = nullptr;
		return false;
	}
	std::vector<CRelayCommand> vSaved;
	int Step;
	while((Step = sqlite3_step(pStmt)) == SQLITE_ROW)
	{
		vSaved.push_back({(const char *)sqlite3_column_text(pStmt, 0),
			(const char *)sqlite3_column_text(pStmt, 1),
			str_comp((const char *)sqlite3_column_text(pStmt, 2), "global") == 0,
			sqlite3_column_int(pStmt, 3) != 0,
			sqlite3_column_int(pStmt, 4) != 0, true});
	}
	sqlite3_finalize(pStmt);
	if(Step != SQLITE_DONE)
	{
		log_error("command-relay", "could not read outbox: %s", sqlite3_errmsg(m_pRelayOutbox));
		sqlite3_close(m_pRelayOutbox);
		m_pRelayOutbox = nullptr;
		return false;
	}
	for(auto It = vSaved.rbegin(); It != vSaved.rend(); ++It)
		m_RelayCommands.push_front(*It);
	for(size_t i = vSaved.size(); i < m_RelayCommands.size(); ++i)
	{
		if(!PersistRelayCommand(m_RelayCommands[i]))
			log_error("command-relay", "could not persist pending command: %s", sqlite3_errmsg(m_pRelayOutbox));
		else
			m_RelayCommands[i].m_Persisted = true;
	}
	return true;
}

// The relay rejects any command that differs from its own trimmed form.
static std::string TrimRelayCommand(const char *pCommand)
{
	const char *pStart = pCommand;
	while(*pStart != '\0' && (unsigned char)*pStart <= ' ')
		++pStart;
	const char *pEnd = pStart + str_length(pStart);
	while(pEnd > pStart && (unsigned char)pEnd[-1] <= ' ')
		--pEnd;
	return std::string(pStart, pEnd - pStart);
}

// Mirrors the relay's own redaction, so a dropped command can be identified
// without copying a secret into the log.
static std::string RelayCommandForLog(const std::string &Command)
{
	if(str_startswith(Command.c_str(), "antibot fingerprint_"))
		return "antibot fingerprint_ <redacted>";
	const std::string Name = Command.substr(0, Command.find(' '));
	if(str_startswith_nocase(Name.c_str(), "auth_") || str_find_nocase(Name.c_str(), "password") ||
		str_find_nocase(Name.c_str(), "token") || str_find_nocase(Name.c_str(), "secret"))
		return Name + " <redacted>";
	return Command;
}

// A rejection carries {"error": "..."}, the only place that says which rule
// the command broke. An empty result means the answer did not come from the
// relay, so it must not be read as a rejection of the command.
static std::string RelayErrorMessage(const IHttpRequest &Request)
{
	unsigned char *pBody = nullptr;
	size_t BodyLength = 0;
	Request.Result(&pBody, &BodyLength);
	if(pBody == nullptr || BodyLength == 0)
		return "";
	std::string Error;
	if(json_value *pJson = JsonParse((const char *)pBody, BodyLength))
	{
		const json_value *pError = json_object_get(pJson, "error");
		if(pError->type == json_string)
			Error = json_string_get(pError);
		json_value_free(pJson);
	}
	return Error;
}

void CServer::PublishConsoleCommand(const char *pCommand, bool Global, bool Retry, bool Replay)
{
	if(!g_Config.m_SvCommandRelayUrl[0] || !g_Config.m_SvCommandRelayToken[0] || !pCommand)
		return;
	const std::string Trimmed = TrimRelayCommand(pCommand);
	if(Trimmed.empty())
	{
		log_error("command-relay", "command is empty");
		return;
	}
	const size_t MaxLength = str_startswith(Trimmed.c_str(), "antibot fingerprint_") ? 1400 : 900;
	if(Trimmed.size() > MaxLength || Trimmed.find('\n') != std::string::npos || Trimmed.find('\r') != std::string::npos)
	{
		log_error("command-relay", "command is too long or contains a newline");
		return;
	}
	OpenRelayOutbox();
	char aId[UUID_MAXSTRSIZE];
	FormatUuid(RandomUuid(), aId, sizeof(aId));
	CRelayCommand Command{aId, Trimmed, Global, Retry, Replay, false};
	if(m_pRelayOutbox)
	{
		Command.m_Persisted = PersistRelayCommand(Command);
		if(!Command.m_Persisted)
			log_error("command-relay", "could not persist command: %s", sqlite3_errmsg(m_pRelayOutbox));
	}
	m_RelayCommands.push_back(std::move(Command));
}

void CServer::UpdateCommandRelay()
{
	if(!g_Config.m_SvCommandRelayUrl[0] || !g_Config.m_SvCommandRelayToken[0])
		return;
	if(!OpenRelayOutbox())
		return;
	if(m_pRelayRequest)
	{
		if(!m_pRelayRequest->Done())
			return;
		const bool Answered = m_pRelayRequest->State() == EHttpState::DONE;
		const int Status = Answered ? m_pRelayRequest->StatusCode() : 0;
		const std::string Error = Answered ? RelayErrorMessage(*m_pRelayRequest) : "";
		if(Answered && Status == 202)
		{
			for(size_t i = 0; i < m_RelayBatchSize; i++)
			{
				RemoveRelayCommand(m_RelayCommands.front().m_Id);
				m_RelayCommands.pop_front();
			}
			m_RelayNextAttempt = 0;
		}
		else if(Answered && (Status == 400 || Status == 409) && !Error.empty())
		{
			// The relay will never accept this command, and retrying the batch
			// would hold back everything queued behind it. Narrow the batch down
			// to the one command it refuses, then drop that command.
			if(m_RelayBatchSize > 1)
			{
				log_warn("command-relay", "relay rejected a batch of %" PRIzu ", HTTP status %d: %s; retrying one by one",
					m_RelayBatchSize, Status, Error.c_str());
				m_RelayIsolate = true;
			}
			else
			{
				log_error("command-relay", "dropping command rejected by the relay, HTTP status %d: %s: %s",
					Status, Error.c_str(), RelayCommandForLog(m_RelayCommands.front().m_Command).c_str());
				RemoveRelayCommand(m_RelayCommands.front().m_Id);
				m_RelayCommands.pop_front();
			}
			m_RelayNextAttempt = 0;
		}
		else
		{
			if(Answered)
				log_warn("command-relay", "publish failed, HTTP status %d%s%s; retrying", Status,
					Error.empty() ? "" : ": ", Error.c_str());
			else
				log_warn("command-relay", "publish request failed; retrying");
			m_RelayNextAttempt = time_get() + time_freq() * 5;
		}
		if(m_RelayCommands.empty())
			m_RelayIsolate = false;
		m_pRelayRequest.reset();
	}
	if(m_RelayCommands.empty() || time_get() < m_RelayNextAttempt)
		return;
	for(CRelayCommand &Command : m_RelayCommands)
	{
		if(Command.m_Persisted)
			continue;
		Command.m_Persisted = PersistRelayCommand(Command);
		if(!Command.m_Persisted)
		{
			m_RelayNextAttempt = time_get() + time_freq() * 5;
			return;
		}
	}

	std::string Json = "{\"commands\":[";
	size_t BatchSize = 0;
	const size_t MaxBatchSize = m_RelayIsolate ? 1 : 100;
	for(const CRelayCommand &Command : m_RelayCommands)
	{
		if(BatchSize >= MaxBatchSize)
			break;
		if(BatchSize)
			Json += ",";
		Json += "{\"id\":\"" + Command.m_Id + "\",\"command\":\"" + EscapeJsonString(Command.m_Command.c_str()) +
			"\",\"ttl_seconds\":" + (Command.m_Replay ? "2000000000" : "3600") +
			",\"retry_uncertain\":" + (Command.m_Retry ? "true" : "false") +
			",\"replay_on_start\":" + (Command.m_Replay ? "true" : "false") +
			",\"source_instance\":\"" + (Command.m_Replay ? std::to_string(Port()) : "") +
			"\"" +
			",\"scope\":\"" + (Command.m_Global ? "global" : "local") + "\"}";
		BatchSize++;
	}
	Json += "]}";
	m_RelayBatchSize = BatchSize;
	const std::string Url = std::string(g_Config.m_SvCommandRelayUrl) + "/api/commands/batch";
	m_pRelayRequest = HttpPostJson(Url.c_str(), Json.c_str());
	std::string Authorization = "Bearer ";
	Authorization += g_Config.m_SvCommandRelayToken;
	m_pRelayRequest->HeaderString("Authorization", Authorization.c_str());
	m_pRelayRequest->AllowInsecureLoopback(true);
	// Keep the rejection body; curl discards it as an error otherwise.
	m_pRelayRequest->FailOnErrorStatus(false);
	m_pRelayRequest->MaxResponseSize(64 * 1024);
	m_pRelayRequest->Timeout(CTimeout{2000, 5000, 0, 0});
	m_pRelayRequest->LogProgress(HTTPLOG::FAILURE);
	m_pHttp->Run(m_pRelayRequest);
}

void CServer::UpdateCommandRelayPoll()
{
	if(!g_Config.m_SvCommandRelayUrl[0] || !g_Config.m_SvCommandRelayToken[0])
		return;
	if(m_pRelayPollRequest)
	{
		if(!m_pRelayPollRequest->Done())
			return;
		bool Success = m_pRelayPollRequest->State() == EHttpState::DONE && m_pRelayPollRequest->StatusCode() == 200;
		json_value *pResponse = Success ? m_pRelayPollRequest->ResultJson() : nullptr;
		if(pResponse && pResponse->type == json_object)
		{
			const json_value *pCommands = json_object_get(pResponse, "commands");
			const json_value *pResetBans = json_object_get(pResponse, "reset_bans");
			const json_value *pResetId = json_object_get(pResponse, "reset_id");
			Success = pCommands->type == json_array && json_array_length(pCommands) <= 100 &&
				  pResetBans->type == json_boolean && pResetId->type == json_string &&
				  str_length(json_string_get(pResetId)) < UUID_MAXSTRSIZE;
			if(Success)
			{
				for(size_t i = 0; i < m_RelayPollSentAcks; i++)
					m_RelayAcks.pop_front();
				if(m_RelayResetAck == m_RelayPollSentResetAck)
					m_RelayResetAck.clear();
				m_RelayPollStartup = false;
				if(json_boolean_get(pResetBans))
				{
					m_RelayResetAck = json_string_get(pResetId);
					m_RelayApplying = true;
					Console()->ExecuteLineFlag("unban_all", CFGFLAG_SERVER, IConsole::CLIENT_ID_ECON, false);
					m_RelayApplying = false;
				}
				for(int i = 0; i < json_array_length(pCommands); i++)
				{
					const json_value *pItem = json_array_get(pCommands, i);
					if(pItem->type != json_object)
						continue;
					const json_value *pId = json_object_get(pItem, "id");
					const json_value *pCommand = json_object_get(pItem, "command");
					if(pId->type != json_string || pCommand->type != json_string)
						continue;
					const char *pCommandText = json_string_get(pCommand);
					const int MaxLength = str_startswith(pCommandText, "antibot fingerprint_") ? 1400 : 900;
					if(str_length(pCommandText) > MaxLength || str_find(pCommandText, "\n") || str_find(pCommandText, "\r"))
						continue;
					m_RelayApplying = true;
					Console()->ExecuteLineFlag(pCommandText, CFGFLAG_SERVER, IConsole::CLIENT_ID_ECON, false);
					m_RelayApplying = false;
					m_RelayAcks.emplace_back(json_string_get(pId));
				}
				m_RelayNextPoll = m_RelayAcks.empty() && m_RelayResetAck.empty() ? time_get() + time_freq() : 0;
			}
		}
		else
			Success = false;
		if(pResponse)
			json_value_free(pResponse);
		if(!Success)
			m_RelayNextPoll = time_get() + time_freq() * 5;
		m_pRelayPollRequest.reset();
	}
	if(m_pRelayPollRequest || time_get() < m_RelayNextPoll ||
		(m_RelayPollStartup && (!m_RelayCommands.empty() || m_pRelayRequest)))
		return;
	std::string Json = "{\"started\":";
	Json += m_RelayPollStartup ? "true" : "false";
	Json += ",\"started_at\":" + std::to_string(m_RelayStartedAt);
	m_RelayPollSentResetAck = m_RelayResetAck;
	Json += ",\"reset_ack\":\"" + m_RelayPollSentResetAck + "\",\"acks\":[";
	m_RelayPollSentAcks = 0;
	for(const std::string &Id : m_RelayAcks)
	{
		if(m_RelayPollSentAcks >= 100)
			break;
		if(m_RelayPollSentAcks)
			Json += ",";
		Json += "\"" + Id + "\"";
		m_RelayPollSentAcks++;
	}
	Json += "]}";
	const std::string Url = std::string(g_Config.m_SvCommandRelayUrl) + "/api/instances/" + std::to_string(Port()) + "/poll";
	m_pRelayPollRequest = HttpPostJson(Url.c_str(), Json.c_str());
	std::string Authorization = "Bearer ";
	Authorization += g_Config.m_SvCommandRelayToken;
	m_pRelayPollRequest->HeaderString("Authorization", Authorization.c_str());
	m_pRelayPollRequest->AllowInsecureLoopback(true);
	m_pRelayPollRequest->Timeout(CTimeout{2000, 5000, 0, 0});
	m_pRelayPollRequest->LogProgress(HTTPLOG::FAILURE);
	m_pHttp->Run(m_pRelayPollRequest);
}

void CServer::SendWebhookMessage(EWebhookCategory Category, const char *pUrl, const char *pMessage, const char *pUsername, const char *pAvatarURL)
{
	if(pUrl == nullptr || pUrl[0] == '\0' || pMessage == nullptr || pMessage[0] == '\0')
		return;
	constexpr size_t MAX_MESSAGE_BYTES = 3800;
	std::string Title = pUsername ? pUsername : "Event";
	TruncateUtf8(Title, 160);
	const std::string Message = pMessage;
	auto &Queue = Category == EWebhookCategory::REPORTS    ? m_ReportWebhookQueue :
		      Category == EWebhookCategory::MODERATION ? m_ModerationWebhookQueue :
								 m_WebhookQueue;
	const bool WasDelayedQueueEmpty = m_WebhookQueue.empty() && m_ModerationWebhookQueue.empty();
	for(size_t Offset = 0; Offset < Message.size();)
	{
		size_t Take = std::min(MAX_MESSAGE_BYTES, Message.size() - Offset);
		if(Offset + Take < Message.size())
			while(Take > 0 && (static_cast<unsigned char>(Message[Offset + Take]) & 0xc0) == 0x80)
				--Take;
		if(Take == 0)
			break;
		Queue.push_back({pUrl, pAvatarURL ? pAvatarURL : "", Title, Message.substr(Offset, Take)});
		Offset += Take;
	}
	if(Category != EWebhookCategory::REPORTS && WasDelayedQueueEmpty && !Queue.empty())
		m_WebhookNextSendAt = std::chrono::steady_clock::now() + std::chrono::seconds(10);
}

std::string CServer::DemoReportPayload(const char *pUsername, const char *pTitle, const char *pMessage)
{
	char aServerTitle[256];
	str_format(aServerTitle, sizeof(aServerTitle), "server: %d%s", Port(), FormatServerInsntance(" | "));
	const std::string Title = WebhookTitle(pTitle);
	// Discord limits field values to 1024 characters
	const std::string Content = str_length(pMessage) <= 1000 ?
					    "\"fields\":[{\"name\":\"" + EscapeJsonString(Title.c_str()) + "\",\"value\":\"" + EscapeJsonString(pMessage) + "\",\"inline\":false}]" :
					    "\"description\":\"" + EscapeJsonString(("**" + Title + "**\n" + pMessage).c_str()) + "\"";
	return "{\"username\":\"" + std::string(pUsername) + "\",\"embeds\":[{\"title\":\"" + EscapeJsonString(WebhookTitle(aServerTitle).c_str()) + "\",\"color\":" + std::to_string(0x3498db) + "," + Content + "}],\"allowed_mentions\":{\"parse\":[]}}";
}

void CServer::SendReport(int AgainstId, const char *pMessage)
{
	const char *pTitle = "[REPORT] - Player";
	// Several reports at once would all send the same demo
	const bool Cooldown = m_aLastReportDemoTick[AgainstId] && Tick() - m_aLastReportDemoTick[AgainstId] < TickSpeed() * RUN_DEMO_UPLOAD_COOLDOWN_SECONDS;
	if(m_pRunDemoRecorder && !Cooldown && str_comp(m_pRunDemoRecorder->ReportsWebhookUrl(), g_Config.m_DcReportsWebhookUrl) == 0)
	{
		if(m_pRunDemoRecorder->SendReport(AgainstId, Config()->m_SvDemoReplayLength, ClientName(AgainstId), DemoReportPayload("Reports", pTitle, pMessage)))
		{
			m_aLastReportDemoTick[AgainstId] = Tick();
			return;
		}
	}
	SendWebhookMessage(EWebhookCategory::REPORTS, g_Config.m_DcReportsWebhookUrl, pMessage, pTitle);
}

void CServer::CreateRunDemoRecorder(const char *pRecordsWebhookUrl, const char *pReportsWebhookUrl)
{
	char aRunDemoFolder[IO_MAX_PATH_LENGTH];
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, "demos/runs", aRunDemoFolder, sizeof(aRunDemoFolder));
	m_pRunDemoRecorder = std::make_unique<CRunDemoRecorder>(Storage(), m_pHttp, &m_SnapshotDelta, &m_SnapshotDeltaSixup, aRunDemoFolder, pRecordsWebhookUrl, pReportsWebhookUrl, Port(), g_Config.m_SvAccountsInstance);
}

void CServer::KeepReplays()
{
	// No webhooks, runs that are already recorded the normal way have to stay that way
	if(!m_pRunDemoRecorder && Config()->m_SvDemoReplayLength > 0)
		CreateRunDemoRecorder("", "");
}

bool CServer::SendAntibotDemo(int ClientId, int Seconds, const char *pWebhookUrl, const char *pPayload, bool IgnoreCooldown)
{
	if(!m_pRunDemoRecorder || ClientId < 0 || ClientId >= MAX_CLIENTS || !pWebhookUrl || !pWebhookUrl[0] || !pPayload || !pPayload[0])
		return false;
	if(!IgnoreCooldown && m_aLastAntibotDemoTick[ClientId] && Tick() - m_aLastAntibotDemoTick[ClientId] < TickSpeed() * RUN_DEMO_UPLOAD_COOLDOWN_SECONDS)
		return false;
	const char *pName = m_aClients[ClientId].m_State == CClient::STATE_EMPTY ? m_aDroppingName : ClientName(ClientId);
	if(!m_pRunDemoRecorder->SendReport(ClientId, Seconds, pName, pPayload, pWebhookUrl, true))
		return false;
	m_aLastAntibotDemoTick[ClientId] = Tick();
	return true;
}

void CServer::MarkAntibotDemo(int ClientId, const char *pText)
{
	if(!m_pRunDemoRecorder || ClientId < 0 || ClientId >= MAX_CLIENTS || !pText || !pText[0] || !m_pRunDemoRecorder->IsReplayActive(ClientId))
		return;
	const bool Sixup = m_pRunDemoRecorder->IsReplaySixup(ClientId);
	const auto &Mark = [&](const auto &Msg) {
		using CMsg = std::decay_t<decltype(Msg)>;
		CMsgPacker Packer(CMsg::ms_MsgId, false, protocol7::is_sixup<CMsg>::value);
		CPacker Pack;
		if(!Msg.Pack(&Packer) && RepackMsg(&Packer, Pack, Sixup))
			m_pRunDemoRecorder->MarkReplay(ClientId, Tick(), Pack.Data(), Pack.Size());
	};
	if(Sixup)
	{
		protocol7::CNetMsg_Sv_Chat Msg;
		Msg.m_Mode = protocol7::CHAT_ALL;
		Msg.m_ClientId = -1;
		Msg.m_TargetId = -1;
		Msg.m_pMessage = pText;
		Mark(Msg);
	}
	else
	{
		CNetMsg_Sv_Chat Msg;
		Msg.m_Team = 0;
		Msg.m_ClientId = -1;
		Msg.m_pMessage = pText;
		Mark(Msg);
	}
}

void CServer::SendModerationEvent(const CModerationEvent &Event)
{
	if(!m_ModerationEventsReady || m_RelayApplying || m_ServerBan.m_QuietBan || !g_Config.m_DcModerationWebhookUrl[0])
		return;
	const bool NamedActor = Event.m_pActorName && Event.m_pActorName[0];
	const bool ConnectedActor = Event.m_ActorClientId >= 0 && Event.m_ActorClientId < MAX_CLIENTS && !ClientSlotEmpty(Event.m_ActorClientId);
	if(!NamedActor && !ConnectedActor && m_RconClientId != RCON_CID_VOTE)
		return;
	NETADDR Addr;
	const bool HasAddress = Event.m_pAddress && net_addr_from_str(&Addr, Event.m_pAddress) == 0;
	int TargetClientId = Event.m_TargetClientId;
	if(TargetClientId >= 0 && TargetClientId < MAX_CLIENTS && !ClientSlotEmpty(TargetClientId) && HasAddress &&
		net_addr_comp_noport(&Addr, ClientAddr(TargetClientId)) != 0)
		TargetClientId = -1;
	if(TargetClientId < 0 || TargetClientId >= MAX_CLIENTS || ClientSlotEmpty(TargetClientId))
	{
		TargetClientId = -1;
		if(HasAddress)
		{
			for(int i = 0; i < MAX_CLIENTS; ++i)
			{
				if(!ClientSlotEmpty(i) && net_addr_comp_noport(&Addr, ClientAddr(i)) == 0)
				{
					TargetClientId = i;
					break;
				}
			}
		}
	}
	const char *pName = Event.m_pTargetName && Event.m_pTargetName[0] ? Event.m_pTargetName :
			    TargetClientId >= 0                           ? ClientName(TargetClientId) :
									    "(unknown)";
	const bool HasTarget = (Event.m_pAddress && Event.m_pAddress[0]) || TargetClientId >= 0 || (Event.m_pTargetName && Event.m_pTargetName[0]);
	std::string Target = HasTarget ? WebhookFormat::Name(pName) : "All bans";
	if(TargetClientId >= 0)
		Target += " (" + std::to_string(TargetClientId) + ")";
	if(Event.m_pAddress && Event.m_pAddress[0])
		Target += " [||" + WebhookFormat::EscapeText(Event.m_pAddress) + "||]";
	std::string Actor = NamedActor ? WebhookFormat::Name(Event.m_pActorName) :
			    m_RconClientId == IServer::RCON_CID_VOTE    ? "vote" :
									  "server";
	if(ConnectedActor)
	{
		if(!NamedActor)
			Actor = WebhookFormat::Name(ClientName(Event.m_ActorClientId));
		Actor += " (" + std::to_string(Event.m_ActorClientId) + ")";
		if(IsRconAuthed(Event.m_ActorClientId))
			Actor += " [rcon: " + WebhookFormat::Name(GetAuthName(Event.m_ActorClientId)) + "]";
	}
	const char *pVerb = "was moderated";
	const char *pTitle = "[MODERATION]";
	if(str_comp(Event.m_pAction, "Ban") == 0 || str_comp(Event.m_pAction, "Ban range") == 0)
	{
		pVerb = "was banned";
		pTitle = str_comp(Event.m_pAction, "Ban range") == 0 ? "[BAN] - Range" : "[BAN]";
	}
	else if(str_comp(Event.m_pAction, "Vote kick") == 0)
	{
		pVerb = "was vote-kicked";
		pTitle = "[BAN] - Vote kick";
	}
	else if(str_comp(Event.m_pAction, "Kick") == 0)
	{
		pVerb = "was kicked";
		pTitle = "[KICK]";
	}
	else if(str_comp(Event.m_pAction, "Chat mute") == 0 || str_comp(Event.m_pAction, "Vote mute") == 0)
	{
		pVerb = "was muted";
		pTitle = str_comp(Event.m_pAction, "Chat mute") == 0 ? "[MUTE] - Chat" : "[MUTE] - Vote";
	}
	else if(str_comp(Event.m_pAction, "Chat unmute") == 0 || str_comp(Event.m_pAction, "Vote unmute") == 0)
	{
		pVerb = "was unmuted";
		pTitle = str_comp(Event.m_pAction, "Chat unmute") == 0 ? "[UNMUTE] - Chat" : "[UNMUTE] - Vote";
	}
	else if(str_comp(Event.m_pAction, "Unban") == 0 || str_comp(Event.m_pAction, "Unban range") == 0)
	{
		pVerb = "was unbanned";
		pTitle = str_comp(Event.m_pAction, "Unban range") == 0 ? "[UNBAN] - Range" : "[UNBAN]";
	}
	else if(str_comp(Event.m_pAction, "Clear all bans") == 0)
	{
		pVerb = "were cleared";
		pTitle = "[UNBAN] - All bans";
	}
	std::string Message = Target + " " + pVerb;
	if(Event.m_DurationSeconds != 0)
		Message += " " + FormatWebhookDuration(Event.m_DurationSeconds);
	Message += " by " + Actor + ".";
	if(TargetClientId >= 0)
	{
		Message += "\nver: " + WebhookFormat::EscapeText(GetCustomClient(TargetClientId)) + " (" + std::to_string(GetClientVersion(TargetClientId)) + ")";
		const char *pVersionStr = GetClientVersionStr(TargetClientId);
		if(pVersionStr && pVersionStr[0])
			Message += " [" + WebhookFormat::EscapeText(pVersionStr) + "]";
		else
			Message += " [] <- empty";
	}
	if(Event.m_pReason && Event.m_pReason[0])
		Message += "\n" + WebhookFormat::EscapeText(Event.m_pReasonLabel) + ": " + WebhookFormat::EscapeText(Event.m_pReason);

	// Votes send the voted player, rcon actions the player who executed them
	const bool Vote = m_RconClientId == RCON_CID_VOTE || str_comp(Event.m_pAction, "Vote kick") == 0;
	const int RconClientId = ConnectedActor && IsRconAuthed(Event.m_ActorClientId) ? Event.m_ActorClientId : -1;
	const int DemoClientId = Vote ? TargetClientId : RconClientId;
	if(m_pRunDemoRecorder && DemoClientId >= 0 &&
		(!m_aLastModerationDemoTick[DemoClientId] || Tick() - m_aLastModerationDemoTick[DemoClientId] >= TickSpeed() * RUN_DEMO_UPLOAD_COOLDOWN_SECONDS))
	{
		const std::string DemoMessage = Message + "\nDemo of: " + WebhookFormat::Name(ClientName(DemoClientId)) + " (" + std::to_string(DemoClientId) + ")";
		if(m_pRunDemoRecorder->SendReport(DemoClientId, Config()->m_SvDemoReplayLength, ClientName(DemoClientId), DemoReportPayload("Moderation", pTitle, DemoMessage.c_str()), g_Config.m_DcModerationWebhookUrl))
		{
			m_aLastModerationDemoTick[DemoClientId] = Tick();
			return;
		}
	}
	SendWebhookMessage(EWebhookCategory::MODERATION, g_Config.m_DcModerationWebhookUrl, Message.c_str(), pTitle);
}

void CServer::UpdateWebhooks()
{
	if(!m_WebhookHttpReady)
		return;
	constexpr size_t MAX_FIELD_BYTES = 1000;
	constexpr size_t MAX_EMBED_BYTES = 5500;
	constexpr size_t MAX_FIELDS = 25;
	constexpr auto SEND_INTERVAL = std::chrono::seconds(10);
	const auto Now = std::chrono::steady_clock::now();
	if(m_pWebhookRequest)
	{
		if(!m_pWebhookRequest->Done())
			return;
		const EHttpState State = m_pWebhookRequest->State();
		const int Status = State == EHttpState::DONE ? m_pWebhookRequest->StatusCode() : 0;
		auto &Queue = *m_pWebhookInFlightQueue;
		const bool IsReport = m_pWebhookInFlightQueue == &m_ReportWebhookQueue;
		auto &RetryCount = IsReport ? m_ReportWebhookRetryCount : m_WebhookRetryCount;
		auto &NextSendAt = IsReport ? m_ReportWebhookNextSendAt : m_WebhookNextSendAt;
		if(Status >= 200 && Status < 300)
		{
			for(size_t i = 0; i < m_WebhookInFlightCount; ++i)
				Queue.pop_front();
			RetryCount = 0;
			NextSendAt = IsReport ? Now : Now + SEND_INTERVAL;
		}
		else if(Status == 429)
		{
			double RetrySeconds = 5.0;
			if(json_value *pResponse = m_pWebhookRequest->ResultJson())
			{
				const json_value &RetryAfter = (*pResponse)["retry_after"];
				if(RetryAfter.type == json_integer || RetryAfter.type == json_double)
					RetrySeconds = static_cast<double>(RetryAfter);
				json_value_free(pResponse);
			}
			if(!std::isfinite(RetrySeconds))
				RetrySeconds = 5.0;
			NextSendAt = Now + std::chrono::milliseconds(static_cast<int>(std::clamp(RetrySeconds, 2.0, 86400.0) * 1000));
		}
		else if(State != EHttpState::DONE || Status >= 500)
		{
			const int RetrySeconds = std::min(60, 2 << std::min(RetryCount, 5));
			if(RetryCount == 0)
				log_error("webhook", "delivery failed; retrying queued messages");
			++RetryCount;
			NextSendAt = Now + std::chrono::seconds(RetrySeconds);
		}
		else
		{
			log_error("webhook", "rejected with HTTP %d; dropping one batch", Status);
			for(size_t i = 0; i < m_WebhookInFlightCount; ++i)
				Queue.pop_front();
			RetryCount = 0;
			NextSendAt = IsReport ? Now : Now + SEND_INTERVAL;
		}
		m_pWebhookRequest.reset();
		m_pWebhookInFlightQueue = nullptr;
		m_WebhookInFlightCount = 0;
		return;
	}
	const bool ReportReady = !m_ReportWebhookQueue.empty() && Now >= m_ReportWebhookNextSendAt;
	const bool DelayedReady = (!m_WebhookQueue.empty() || !m_ModerationWebhookQueue.empty()) && Now >= m_WebhookNextSendAt;
	if(!ReportReady && !DelayedReady)
		return;
	auto &Queue = ReportReady ? m_ReportWebhookQueue : !m_ModerationWebhookQueue.empty() ? m_ModerationWebhookQueue :
											       m_WebhookQueue;
	m_pWebhookInFlightQueue = &Queue;
	const CWebhookEntry &First = Queue.front();
	const bool IsModeration = m_pWebhookInFlightQueue == &m_ModerationWebhookQueue;
	const bool IsCommands = m_pWebhookInFlightQueue == &m_WebhookQueue;
	const char *pWebhookName = IsModeration ? "Moderation" : ReportReady ? "Reports" :
									       "Commands";
	const int EmbedColor = IsModeration || ReportReady ? 0x3498db : 0x95a5a6;
	char aServerTitle[256];
	str_format(aServerTitle, sizeof(aServerTitle), "server: %d%s", Port(), FormatServerInsntance(" | "));
	const std::string TitleJson = "\"title\":\"" + EscapeJsonString(WebhookTitle(aServerTitle).c_str()) + "\",";
	struct CWebhookField
	{
		std::string m_Title;
		std::string m_Value;
	};
	std::vector<CWebhookField> vFields;
	size_t EmbedBytes = str_length(aServerTitle);
	for(const CWebhookEntry &Entry : Queue)
	{
		if(Entry.m_Url != First.m_Url || Entry.m_AvatarUrl != First.m_AvatarUrl || Entry.m_Message.size() > MAX_FIELD_BYTES)
			break;
		const std::string FieldTitle = IsCommands ? Entry.m_Title : WebhookTitle(Entry.m_Title);
		const bool AppendCommand = IsCommands && !vFields.empty() && vFields.back().m_Title == FieldTitle &&
					   vFields.back().m_Value.size() + 1 + Entry.m_Message.size() <= MAX_FIELD_BYTES;
		if(!AppendCommand && vFields.size() >= MAX_FIELDS)
			break;
		const size_t AddedBytes = Entry.m_Message.size() + (AppendCommand ? 1 : FieldTitle.size() + (IsCommands ? 8 : 0));
		if(EmbedBytes + AddedBytes > MAX_EMBED_BYTES)
			break;
		if(AppendCommand)
			vFields.back().m_Value.insert(vFields.back().m_Value.size() - 4, "\n" + Entry.m_Message);
		else
			vFields.push_back({FieldTitle, IsCommands ? "```\n" + Entry.m_Message + "\n```" : Entry.m_Message});
		EmbedBytes += AddedBytes;
		++m_WebhookInFlightCount;
	}
	std::string Fields;
	for(const CWebhookField &Field : vFields)
	{
		if(!Fields.empty())
			Fields += ',';
		Fields += "{\"name\":\"" + EscapeJsonString(Field.m_Title.c_str()) + "\",\"value\":\"" + EscapeJsonString(Field.m_Value.c_str()) + "\",\"inline\":false}";
	}
	std::string Embed;
	if(m_WebhookInFlightCount == 0)
	{
		m_WebhookInFlightCount = 1;
		const std::string Description = "**" + WebhookTitle(First.m_Title) + "**\n" +
			(IsCommands ? "```\n" + First.m_Message + "\n```" : First.m_Message);
		Embed = "{" + TitleJson + "\"description\":\"" + EscapeJsonString(Description.c_str()) + "\",\"color\":" + std::to_string(EmbedColor) + "}";
	}
	else
		Embed = "{" + TitleJson + "\"color\":" + std::to_string(EmbedColor) + ",\"fields\":[" + Fields + "]}";
	const std::string Json = "{\"username\":\"" + EscapeJsonString(pWebhookName) + "\",\"embeds\":[" + Embed + "],\"avatar_url\":\"" + EscapeJsonString(First.m_AvatarUrl.c_str()) + "\",\"allowed_mentions\":{\"parse\":[]}}";
	m_pWebhookRequest = HttpPostJson(First.m_Url.c_str(), Json.c_str());
	m_pWebhookRequest->FailOnErrorStatus(false);
	m_pWebhookRequest->WriteToMemory();
	m_pWebhookRequest->LogProgress(HTTPLOG::NONE);
	m_pHttp->Run(m_pWebhookRequest);
}

void CServer::CommandAuditCallback(int ClientId, int FlagMask, const char *pCommand, const char *pRawCommand, int CommandFlags, void *pUser)
{
	static_cast<CServer *>(pUser)->AuditCommand(ClientId, FlagMask, pCommand, pRawCommand, CommandFlags);
}

void CServer::AuditCommand(int ClientId, int FlagMask, const char *pCommand, const char *pRawCommand, int CommandFlags)
{
	if(!g_Config.m_DcCommandsWebhookUrl[0])
		return;
	if((FlagMask & CFGFLAG_CHAT) || ClientId < 0 || ClientId != m_RconClientId)
		return;
	const bool Secret = (CommandFlags & CFGFLAG_NONTEEHISTORIC) ||
			    str_find_nocase(pCommand, "password") || str_find_nocase(pCommand, "passwd") ||
			    str_find_nocase(pCommand, "token") || str_find_nocase(pCommand, "secret") ||
			    str_find_nocase(pCommand, "webhook") || (str_find_nocase(pCommand, "auth_") && str_comp_nocase(pCommand, "hide_auth_status") != 0) ||
			    str_find_nocase(pCommand, "login") || str_find_nocase(pCommand, "register") ||
			    str_find_nocase(pCommand, "relay_") || str_find_nocase(pCommand, "sqlserver") ||
			    !str_comp_nocase(pCommand, "password") || !str_comp_nocase(pCommand, "key");
	const char *pArguments = pRawCommand;
	while(*pArguments && std::isspace(static_cast<unsigned char>(*pArguments)))
		++pArguments;
	while(*pArguments && !std::isspace(static_cast<unsigned char>(*pArguments)))
		++pArguments;
	while(*pArguments && std::isspace(static_cast<unsigned char>(*pArguments)))
		++pArguments;
	std::string Command = Secret ? std::string(pCommand) + (*pArguments ? " [arguments redacted]" : "") : pRawCommand;
	// A fence inside a command must not close the Discord code block.
	for(size_t Pos = 0; (Pos = Command.find("```", Pos)) != std::string::npos; Pos += 5)
		Command.replace(Pos, 3, "`\xe2\x80\x8b``");
	const bool ValidPlayer = ClientId >= 0 && ClientId < MAX_CLIENTS && !ClientSlotEmpty(ClientId);
	std::string Actor = ValidPlayer ? WebhookFormat::Name(ClientName(ClientId)) : "server";
	Actor += " (" + std::to_string(ClientId) + ")";
	if(ValidPlayer && IsRconAuthed(ClientId))
		Actor += " [rcon: " + WebhookFormat::Name(GetAuthName(ClientId)) + "]";
	constexpr size_t MAX_COMMAND_PART_BYTES = 900;
	for(size_t Offset = 0, Part = 1; Offset < Command.size(); ++Part)
	{
		size_t Take = std::min(MAX_COMMAND_PART_BYTES, Command.size() - Offset);
		if(Offset + Take < Command.size())
			while(Take > 0 && (static_cast<unsigned char>(Command[Offset + Take]) & 0xc0) == 0x80)
				--Take;
		if(Take == 0)
			break;
		std::string Title = Actor;
		if(Offset > 0 || Offset + Take < Command.size())
			Title += " | part " + std::to_string(Part);
		const std::string PartCommand = Command.substr(Offset, Take);
		SendWebhookMessage(EWebhookCategory::COMMANDS, g_Config.m_DcCommandsWebhookUrl, PartCommand.c_str(), Title.c_str());
		Offset += Take;
	}
}

void CServer::SystemCall(const char *pCommand)
{
	std::string Command = pCommand;

// Makes the console shut up
#if defined(_WIN32) || defined(_WIN64)
	Command += " > NUL 2>&1";
#else
	Command += " > /dev/null 2>&1";
#endif

	IEngine *pEngine = Kernel()->RequestInterface<IEngine>();
	pEngine->AddJob(std::make_shared<CSystemCall>(Command.c_str()));
}

void CServer::CSystemCall::Run()
{
	int ret = system(m_aCommand);
	if(ret)
		log_info("system-call", "failed, returned %d", ret);
}

void CServer::SendFoxnetInfo(int ClientId)
{
	CMsgPacker Msg(NETMSG_FOXNET_INFO, true);
	Msg.AddInt(FOXNET_VERSION_NUMBER);
	Msg.AddInt(FOXNET_MOVING_TILES_VERSION);
	SendMsg(&Msg, MSGFLAG_VITAL, ClientId);
}

const char *CServer::GetClientVersionStr(int ClientId) const
{
	// Assume latest client version for server demos
	if(ClientId == SERVER_DEMO_CLIENT)
		return "demo-client";

	CClientInfo Info;
	if(GetClientInfo(ClientId, &Info))
		return Info.m_pDDNetVersionStr;
	return "unknown";
}

NETADDR *CServer::GetAddrFromBanIndex(int Index) const
{
	return m_NetServer.NetBan()->GetAddrFromBanIndex(Index);
}
// FoxNet>
