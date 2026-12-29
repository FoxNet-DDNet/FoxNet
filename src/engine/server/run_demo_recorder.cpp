// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "run_demo_recorder.h"

#include "webhook_format.h"

#include <base/bytes.h>
#include <base/log.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/http.h>
#include <engine/shared/demo.h>
#include <engine/storage.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace fs = std::filesystem;

namespace
{
	std::string JsonEscape(const std::string &Value)
	{
		std::string Result;
		for(unsigned char Ch : Value)
		{
			switch(Ch)
			{
			case '\\': Result += "\\\\"; break;
			case '"': Result += "\\\""; break;
			case '\n': Result += "\\n"; break;
			case '\r': Result += "\\r"; break;
			case '\t': Result += "\\t"; break;
			default:
				if(Ch >= 0x20)
					Result += static_cast<char>(Ch);
			}
		}
		return Result;
	}

	std::string SafeDiscordName(const char *pName)
	{
		std::string Clean;
		for(const unsigned char Ch : std::string(pName ? pName : ""))
			Clean += Ch < 0x20 || Ch == 0x7f ? ' ' : static_cast<char>(Ch);
		return WebhookFormat::Name(Clean.c_str());
	}

	std::string FilenameComponent(const char *pText, const char *pFallback)
	{
		std::string Result;
		for(const unsigned char Ch : std::string(pText ? pText : ""))
		{
			if(Result.size() >= 48)
				break;
			if((Ch >= 'A' && Ch <= 'Z') || (Ch >= 'a' && Ch <= 'z') || (Ch >= '0' && Ch <= '9'))
				Result += static_cast<char>(Ch);
			else if(!Result.empty() && Result.back() != '-')
				Result += '-';
		}
		while(!Result.empty() && Result.back() == '-')
			Result.pop_back();
		return Result.empty() ? pFallback : Result;
	}

	void FormatRaceTime(float Time, char (&aDisplay)[32], char (&aFilename)[32])
	{
		const int64_t Centiseconds = std::max<int64_t>(0, std::llround(Time * 100.0));
		const int64_t Hours = Centiseconds / 360000;
		const int64_t Minutes = Centiseconds / 6000 % 60;
		const int64_t Seconds = Centiseconds / 100 % 60;
		const int64_t Hundredths = Centiseconds % 100;
		if(Hours)
		{
			str_format(aDisplay, sizeof(aDisplay), "%" PRId64 ":%02" PRId64 ":%02" PRId64 ".%02" PRId64, Hours, Minutes, Seconds, Hundredths);
			str_format(aFilename, sizeof(aFilename), "%" PRId64 "h%02" PRId64 "m%02" PRId64 ".%02" PRId64 "s", Hours, Minutes, Seconds, Hundredths);
		}
		else
		{
			str_format(aDisplay, sizeof(aDisplay), "%" PRId64 ":%02" PRId64 ".%02" PRId64, Minutes, Seconds, Hundredths);
			str_format(aFilename, sizeof(aFilename), "%02" PRId64 "m%02" PRId64 ".%02" PRId64 "s", Minutes, Seconds, Hundredths);
		}
	}

	std::string ShortRunId(const std::string &Base)
	{
		uint64_t Hash = 14695981039346656037ULL;
		for(const unsigned char Ch : Base)
		{
			Hash ^= Ch;
			Hash *= 1099511628211ULL;
		}
		std::ostringstream Result;
		Result << std::hex << std::setfill('0') << std::setw(12) << (Hash & 0xffffffffffffULL);
		return Result.str();
	}
} // namespace

CRunDemoRecorder::CRunDemoRecorder(IStorage *pStorage, IHttp *pHttp, CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, const char *pFolder, const char *pWebhookUrl, const char *pReportsWebhookUrl, int Port, const char *pServerInstance) :
	m_pStorage(pStorage),
	m_pHttp(pHttp),
	m_pSnapshotDelta(pSnapshotDelta),
	m_pSnapshotDeltaSixup(pSnapshotDeltaSixup),
	m_Folder(pFolder),
	m_WebhookUrl(pWebhookUrl),
	m_ReportsWebhookUrl(pReportsWebhookUrl),
	m_Port(Port),
	m_ServerInstance(pServerInstance ? pServerInstance : "")
{
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		m_aCancelled[i].store(0);
		m_aOverflow[i].store(false);
	}
	m_Writer = std::thread(&CRunDemoRecorder::WriterLoop, this);
	m_Uploader = std::thread(&CRunDemoRecorder::UploadLoop, this);
}

CRunDemoRecorder::~CRunDemoRecorder()
{
	AbortAll();
	m_Stopping.store(true, std::memory_order_release);
	m_Events.Signal();
	if(m_Writer.joinable())
		m_Writer.join();
	{
		std::lock_guard Lock(m_UploadMutex);
		m_UploadStopping = true;
	}
	m_UploadCondition.notify_one();
	if(m_Uploader.joinable())
		m_Uploader.join();
}

bool CRunDemoRecorder::TryQueue(CEvent &&Event)
{
	const size_t Bytes = Event.m_Data.size() + sizeof(CEvent);
	const size_t Write = m_WriteIndex.load(std::memory_order_relaxed);
	const size_t Read = m_ReadIndex.load(std::memory_order_acquire);
	if(m_Stopping.load(std::memory_order_acquire) || Write - Read >= MAX_QUEUED_EVENTS || m_QueuedBytes.load(std::memory_order_acquire) + Bytes > MAX_QUEUED_BYTES)
		return false;
	m_aQueue[Write % MAX_QUEUED_EVENTS] = std::move(Event);
	m_QueuedBytes.fetch_add(Bytes, std::memory_order_release);
	m_WriteIndex.store(Write + 1, std::memory_order_release);
	m_Events.Signal();
	return true;
}

void CRunDemoRecorder::Cancel(int ClientId)
{
	m_aActive[ClientId] = false;
	m_aCancelled[ClientId].store(m_aGeneration[ClientId], std::memory_order_release);
	if(!m_CancelWake.exchange(true, std::memory_order_acq_rel))
		m_Events.Signal();
}

void CRunDemoRecorder::Start(int ClientId, const char *pNetVersion, const char *pMap, const SHA256_DIGEST &MapSha256, unsigned MapCrc)
{
	if(m_aActive[ClientId])
		Abort(ClientId);
	const uint64_t Generation = ++m_aGeneration[ClientId];
	m_aOverflow[ClientId].store(false);
	CEvent Event{EEventType::START, ClientId, Generation};
	Event.m_Map = pMap;
	Event.m_NetVersion = pNetVersion;
	Event.m_MapSha256 = MapSha256;
	Event.m_MapCrc = MapCrc;
	m_aActive[ClientId] = TryQueue(std::move(Event));
	if(!m_aActive[ClientId])
		Cancel(ClientId);
}

bool CRunDemoRecorder::IsRecording(int ClientId)
{
	if(m_aOverflow[ClientId].load(std::memory_order_acquire))
	{
		m_aActive[ClientId] = false;
		return false;
	}
	return m_aActive[ClientId];
}

void CRunDemoRecorder::Snapshot(int ClientId, int Tick, const void *pData, int Size)
{
	const bool Recording = IsRecording(ClientId);
	if(!Recording && !m_aReplayActive[ClientId])
		return;
	CEvent Event{EEventType::SNAPSHOT, ClientId, Recording ? m_aGeneration[ClientId] : 0};
	Event.m_Tick = Tick;
	Event.m_Data.assign(static_cast<const unsigned char *>(pData), static_cast<const unsigned char *>(pData) + Size);
	if(!TryQueue(std::move(Event)) && Recording)
		Cancel(ClientId);
}

void CRunDemoRecorder::Message(int ClientId, const void *pData, int Size, bool NoFinish)
{
	const bool Recording = IsRecording(ClientId);
	if(!Recording && !m_aReplayActive[ClientId])
		return;
	CEvent Event{EEventType::MESSAGE, ClientId, Recording ? m_aGeneration[ClientId] : 0};
	Event.m_NoFinish = NoFinish;
	Event.m_Data.assign(static_cast<const unsigned char *>(pData), static_cast<const unsigned char *>(pData) + Size);
	if(!TryQueue(std::move(Event)) && Recording)
		Cancel(ClientId);
}

void CRunDemoRecorder::Finish(int ClientId, float Time, const char *pPlayer, std::shared_ptr<std::atomic<int>> pRank, bool RankUnchanged, const char *pAccountUsername, bool TeamSaved)
{
	if(!IsRecording(ClientId))
		return;
	CEvent Event{EEventType::FINISH, ClientId, m_aGeneration[ClientId]};
	Event.m_Time = Time;
	Event.m_Player = pPlayer;
	Event.m_AccountUsername = pAccountUsername ? pAccountUsername : "";
	Event.m_pRank = std::move(pRank);
	Event.m_RankUnchanged = RankUnchanged;
	Event.m_TeamSaved = TeamSaved;
	if(!TryQueue(std::move(Event)))
		Cancel(ClientId);
	else
		m_aActive[ClientId] = false;
}

void CRunDemoRecorder::Dump(int ClientId, float Time, const char *pPlayer, const char *pAccountUsername, const char *pRequestedBy)
{
	if(!IsRecording(ClientId))
		return;
	CEvent Event{EEventType::DUMP, ClientId, m_aGeneration[ClientId]};
	Event.m_Time = Time;
	Event.m_Player = pPlayer ? pPlayer : "";
	Event.m_AccountUsername = pAccountUsername ? pAccountUsername : "";
	Event.m_RequestedBy = pRequestedBy ? pRequestedBy : "";
	// Unlike FINISH this leaves the run active: it keeps recording afterwards.
	if(!TryQueue(std::move(Event)))
		Cancel(ClientId);
}

void CRunDemoRecorder::Abort(int ClientId)
{
	if(!m_aActive[ClientId])
		return;
	CEvent Event{EEventType::ABORT, ClientId, m_aGeneration[ClientId]};
	if(!TryQueue(std::move(Event)))
		Cancel(ClientId);
	else
		m_aActive[ClientId] = false;
}

void CRunDemoRecorder::AbortAll()
{
	for(int i = 0; i < MAX_CLIENTS; ++i)
		Abort(i);
}

void CRunDemoRecorder::StartReplay(int ClientId, const char *pNetVersion, const char *pMap, const SHA256_DIGEST &MapSha256, unsigned MapCrc, bool Sixup)
{
	CEvent Event{EEventType::REPLAY_START, ClientId, 0};
	Event.m_NetVersion = pNetVersion;
	Event.m_Map = pMap;
	Event.m_MapSha256 = MapSha256;
	Event.m_MapCrc = MapCrc;
	Event.m_Sixup = Sixup;
	m_aReplayActive[ClientId] = TryQueue(std::move(Event));
	m_aReplaySixup[ClientId] = Sixup;
}

void CRunDemoRecorder::MarkReplay(int ClientId, int Tick, const void *pData, int Size)
{
	if(!m_aReplayActive[ClientId])
		return;
	CEvent Event{EEventType::REPLAY_MARK, ClientId, 0};
	Event.m_Tick = Tick;
	Event.m_Data.assign(static_cast<const unsigned char *>(pData), static_cast<const unsigned char *>(pData) + Size);
	TryQueue(std::move(Event));
}

void CRunDemoRecorder::StopReplay(int ClientId)
{
	if(!m_aReplayActive[ClientId])
		return;
	m_aReplayActive[ClientId] = false;
	// Starting the next replay clears the old files as well if this does not fit in the queue.
	TryQueue(CEvent{EEventType::REPLAY_STOP, ClientId, 0});
}

bool CRunDemoRecorder::UploadReplay(int ClientId, int Seconds, float Time, const char *pPlayer, const char *pAccountUsername, const char *pRequestedBy)
{
	if(!m_aReplayActive[ClientId])
		return false;
	CEvent Event{EEventType::REPLAY_CLIP, ClientId, 0};
	Event.m_Seconds = Seconds;
	Event.m_Time = Time;
	Event.m_Player = pPlayer ? pPlayer : "";
	Event.m_AccountUsername = pAccountUsername ? pAccountUsername : "";
	Event.m_RequestedBy = pRequestedBy ? pRequestedBy : "";
	return TryQueue(std::move(Event));
}

bool CRunDemoRecorder::SendReport(int ClientId, int Seconds, const char *pPlayer, std::string Payload, const char *pWebhookUrl, bool WithMarks)
{
	if(!m_aReplayActive[ClientId])
		return false;
	CEvent Event{EEventType::REPLAY_CLIP, ClientId, 0};
	Event.m_Seconds = Seconds;
	Event.m_Time = -1.0f;
	Event.m_Player = pPlayer;
	Event.m_ReportPayload = std::move(Payload);
	Event.m_ReportWebhookUrl = pWebhookUrl;
	Event.m_WithMarks = WithMarks;
	return TryQueue(std::move(Event));
}

void CRunDemoRecorder::RemoveReplayFile(const std::string &File) const
{
	std::error_code Error;
	fs::remove(fs::path(m_Folder) / File, Error);
}

bool CRunDemoRecorder::StartReplaySegment(CReplay &Replay)
{
	CReplaySegment Segment;
	Segment.m_File = "replay_" + Replay.m_Base + "_" + std::to_string(++m_NextId) + ".tmp.demo";
	Replay.m_pRecorder = std::make_unique<CDemoRecorder>(Replay.m_Sixup ? m_pSnapshotDeltaSixup : m_pSnapshotDelta, true, false);
	if(Replay.m_pRecorder->Start(m_pStorage, ("demos/runs/" + Segment.m_File).c_str(), Replay.m_NetVersion.c_str(), Replay.m_Map.c_str(), Replay.m_MapSha256, Replay.m_MapCrc, "server", 0, nullptr, nullptr, nullptr, nullptr) != 0)
	{
		Replay.m_pRecorder.reset();
		return false;
	}
	Segment.m_HeaderSize = Replay.m_pRecorder->FileSize();
	Replay.m_Segments.push_back(std::move(Segment));
	return true;
}

void CRunDemoRecorder::StopReplaySegment(CReplay &Replay)
{
	if(!Replay.m_pRecorder)
		return;
	Replay.m_Segments.back().m_Size = Replay.m_pRecorder->FileSize();
	Replay.m_pRecorder->Stop(IDemoRecorder::EStopMode::KEEP_FILE);
	Replay.m_pRecorder.reset();
}

void CRunDemoRecorder::ResetReplay(CReplay &Replay)
{
	StopReplaySegment(Replay);
	for(const CReplaySegment &Segment : Replay.m_Segments)
		RemoveReplayFile(Segment.m_File);
	Replay.m_Segments.clear();
	Replay.m_vPendingMarks.clear();
}

void CRunDemoRecorder::HandleReplay(const CEvent &Event)
{
	CReplay &Replay = m_aReplays[Event.m_ClientId];
	if(Event.m_Type == EEventType::REPLAY_START)
	{
		ResetReplay(Replay);
		Replay.m_Base = std::to_string(m_Port) + "_" + std::to_string(Event.m_ClientId);
		Replay.m_Map = Event.m_Map;
		Replay.m_NetVersion = Event.m_NetVersion;
		Replay.m_MapSha256 = Event.m_MapSha256;
		Replay.m_MapCrc = Event.m_MapCrc;
		Replay.m_Sixup = Event.m_Sixup;
		if(!StartReplaySegment(Replay))
			log_error("run_demo", "could not start replay recording for client %d", Event.m_ClientId);
		return;
	}
	if(Event.m_Type == EEventType::REPLAY_STOP)
	{
		ResetReplay(Replay);
		return;
	}
	if(!Replay.m_pRecorder && Event.m_ReportPayload.empty())
		return;
	if(Event.m_Type == EEventType::REPLAY_CLIP)
	{
		HandleReplayClip(Event, Replay);
	}
	else if(Event.m_Type == EEventType::REPLAY_MARK)
	{
		CReplaySegment &Segment = Replay.m_Segments.back();
		std::vector<CMark> &vMarks = Segment.m_vKeyFrames.empty() ? Replay.m_vPendingMarks : Segment.m_vMarks;
		std::vector<unsigned char> vChunk = CDemoRecorder::EncodeMessage(Event.m_Data.data(), static_cast<int>(Event.m_Data.size()));
		if(!vChunk.empty() && vMarks.size() < MAX_SEGMENT_MARKS)
			vMarks.push_back({Event.m_Tick, Replay.m_pRecorder->FileSize(), std::move(vChunk)});
	}
	else if(Event.m_Type == EEventType::MESSAGE)
	{
		// Every segment has to begin with a keyframe
		if(!Replay.m_Segments.back().m_vKeyFrames.empty())
			Replay.m_pRecorder->RecordMessage(Event.m_Data.data(), static_cast<int>(Event.m_Data.size()));
	}
	else if(Event.m_Type == EEventType::SNAPSHOT)
	{
		const std::vector<CKeyFrame> &vKeyFrames = Replay.m_Segments.back().m_vKeyFrames;
		if(!vKeyFrames.empty() && Event.m_Tick - vKeyFrames.front().m_Tick >= REPLAY_SEGMENT_SECONDS * SERVER_TICK_SPEED)
		{
			StopReplaySegment(Replay);
			if(!StartReplaySegment(Replay))
			{
				log_error("run_demo", "could not continue replay recording for client %d", Event.m_ClientId);
				return;
			}
		}
		CReplaySegment &Segment = Replay.m_Segments.back();
		const int64_t Offset = Replay.m_pRecorder->FileSize();
		Replay.m_pRecorder->RecordSnapshot(Event.m_Tick, Event.m_Data.data(), static_cast<int>(Event.m_Data.size()));
		if(Replay.m_pRecorder->LastKeyFrame() == Event.m_Tick)
			Segment.m_vKeyFrames.push_back({Event.m_Tick, Offset});
		Segment.m_LastTick = Event.m_Tick;
		if(!Segment.m_vKeyFrames.empty())
		{
			for(CMark &Mark : Replay.m_vPendingMarks)
			{
				Mark.m_Offset = Replay.m_pRecorder->FileSize();
				Segment.m_vMarks.push_back(std::move(Mark));
			}
			Replay.m_vPendingMarks.clear();
		}

		const int OldestTick = Event.m_Tick - m_ReplaySeconds.load(std::memory_order_relaxed) * SERVER_TICK_SPEED;
		while(Replay.m_Segments.size() > 1 && Replay.m_Segments.front().m_LastTick < OldestTick)
		{
			RemoveReplayFile(Replay.m_Segments.front().m_File);
			Replay.m_Segments.pop_front();
		}
	}
}

void CRunDemoRecorder::WriteTimelineMarkers(std::vector<char> &vHeader, const std::vector<int> &vTicks, int FirstTick, int LastTick)
{
	// Newest first, the end is what the demo is about. The player rejects ticks outside of the demo.
	std::vector<int> vMarkers;
	for(auto It = vTicks.rbegin(); It != vTicks.rend() && vMarkers.size() < MAX_TIMELINE_MARKERS; ++It)
	{
		const int Tick = std::clamp(*It, FirstTick, LastTick);
		if(vMarkers.empty() || vMarkers.back() - Tick >= SERVER_TICK_SPEED)
			vMarkers.push_back(Tick);
	}
	std::reverse(vMarkers.begin(), vMarkers.end());

	CTimelineMarkers Markers = {};
	uint_to_bytes_be(Markers.m_aNumTimelineMarkers, vMarkers.size());
	for(size_t i = 0; i < vMarkers.size(); ++i)
		uint_to_bytes_be(Markers.m_aTimelineMarkers[i], vMarkers[i]);
	const char *pMarkers = reinterpret_cast<const char *>(&Markers);
	std::copy(pMarkers, pMarkers + sizeof(Markers), vHeader.begin() + sizeof(CDemoHeader));
}

void CRunDemoRecorder::HandleReplayClip(const CEvent &Event, CReplay &Replay)
{
	// Every other clip goes to people who must not see what the antibot found
	const bool WithMarks = Event.m_WithMarks;
	const auto &MarkBytes = [WithMarks](const std::vector<CMark> &vMarks, int64_t After) {
		int64_t Bytes = 0;
		if(WithMarks)
			for(const CMark &Mark : vMarks)
				if(Mark.m_Offset > After)
					Bytes += Mark.m_vChunk.size();
		return Bytes;
	};

	// Continue in a new segment so that everything recorded so far can be read
	StopReplaySegment(Replay);

	struct CPiece
	{
		const CReplaySegment *m_pSegment;
		CKeyFrame m_Start;
	};
	std::deque<CPiece> Pieces;
	int LastTick = -1;
	int StartTick = 0;
	// Marks still waiting for a snapshot go to the very end
	int64_t TotalSize = MarkBytes(Replay.m_vPendingMarks, -1);
	// Newest first, so that the size limit cuts off the oldest data
	for(auto It = Replay.m_Segments.rbegin(); It != Replay.m_Segments.rend(); ++It)
	{
		const std::vector<CKeyFrame> &vKeyFrames = It->m_vKeyFrames;
		if(vKeyFrames.empty())
			continue;
		if(LastTick < 0)
		{
			LastTick = It->m_LastTick;
			if(Event.m_Seconds > 0)
				StartTick = LastTick - Event.m_Seconds * SERVER_TICK_SPEED;
		}
		if(It->m_LastTick < StartTick)
			break;
		size_t First = 0;
		while(First + 1 < vKeyFrames.size() && vKeyFrames[First + 1].m_Tick <= StartTick)
			++First;
		const auto &SizeFrom = [&](size_t KeyFrame) {
			const int64_t Offset = vKeyFrames[KeyFrame].m_Offset;
			return It->m_Size - Offset + MarkBytes(It->m_vMarks, Offset);
		};
		while(First < vKeyFrames.size() && It->m_HeaderSize + TotalSize + SizeFrom(First) > REPLAY_SIZE_LIMIT)
			++First;
		if(First == vKeyFrames.size())
			break;
		Pieces.push_front({&*It, vKeyFrames[First]});
		TotalSize += SizeFrom(First);
		if(First > 0)
			break;
	}

	const bool Report = !Event.m_ReportPayload.empty();
	bool Written = !Pieces.empty();
	const int Length = Written ? (LastTick - Pieces.front().m_Start.m_Tick) / SERVER_TICK_SPEED : 0;
	CRun Run;
	Run.m_Base = Replay.m_Segments.empty() ? Replay.m_Base : Replay.m_Segments.back().m_File;
	Run.m_Map = Replay.m_Map;
	const std::string FinalBase = UniqueBase(Run, Event, ("last" + std::to_string(Length) + "s").c_str(), 1);
	if(Written)
	{
		const CPiece &FirstPiece = Pieces.front();
		std::ofstream Out(fs::path(m_Folder) / (FinalBase + "_part01-of01.demo"), std::ios::binary);
		std::vector<char> vBuffer;
		std::vector<int> vMarkTicks;
		const auto &WriteMark = [&](const CMark &Mark) {
			Out.write(reinterpret_cast<const char *>(Mark.m_vChunk.data()), Mark.m_vChunk.size());
			vMarkTicks.push_back(Mark.m_Tick);
		};
		std::vector<char> vHeader;
		for(const CPiece &Piece : Pieces)
		{
			std::ifstream In(fs::path(m_Folder) / Piece.m_pSegment->m_File, std::ios::binary);
			if(&Piece == &FirstPiece)
			{
				vHeader.resize(Piece.m_pSegment->m_HeaderSize);
				In.read(vHeader.data(), vHeader.size());
				unsigned char aLength[sizeof(int32_t)];
				uint_to_bytes_be(aLength, Length);
				std::copy(std::begin(aLength), std::end(aLength), vHeader.begin() + offsetof(CDemoHeader, m_aLength));
				Out.write(vHeader.data(), vHeader.size());
			}
			const int64_t Start = Piece.m_Start.m_Offset;
			vBuffer.resize(Piece.m_pSegment->m_Size - Start);
			In.seekg(Start);
			In.read(vBuffer.data(), vBuffer.size());
			Written &= In.good();
			int64_t Done = 0;
			if(WithMarks)
			{
				for(const CMark &Mark : Piece.m_pSegment->m_vMarks)
				{
					if(Mark.m_Offset <= Start)
						continue;
					Out.write(vBuffer.data() + Done, Mark.m_Offset - Start - Done);
					Done = Mark.m_Offset - Start;
					WriteMark(Mark);
				}
			}
			Out.write(vBuffer.data() + Done, vBuffer.size() - Done);
		}
		if(WithMarks)
		{
			for(const CMark &Mark : Replay.m_vPendingMarks)
				WriteMark(Mark);
			WriteTimelineMarkers(vHeader, vMarkTicks, FirstPiece.m_Start.m_Tick, LastTick);
			Out.seekp(0);
			Out.write(vHeader.data(), vHeader.size());
		}
		Out.close();
		Written &= Out.good();
		if(!Written)
		{
			log_error("run_demo", "could not write replay %s", FinalBase.c_str());
			RemoveReplayFile(FinalBase + "_part01-of01.demo");
		}
	}
	else
		log_error("run_demo", "could not save a replay of client %d: nothing recorded yet", Event.m_ClientId);

	if(Written || Report)
	{
		char aDisplayTime[32];
		char aFilenameTime[32];
		FormatRaceTime(Event.m_Time, aDisplayTime, aFilenameTime);
		const fs::path MetaPath = fs::path(m_Folder) / (FinalBase + ".txt");
		const fs::path TempMetaPath = fs::path(m_Folder) / (FinalBase + ".txt.tmp");
		bool MetaWritten = false;
		{
			std::ofstream Meta(TempMetaPath, std::ios::binary);
			if(Report && !Event.m_ReportWebhookUrl.empty())
			{
				Meta << "FOXNET_RUN_DEMO_WEBHOOK_REPORT_V1\n"
				     << Event.m_ReportWebhookUrl << '\n'
				     << Event.m_ReportPayload;
			}
			else if(Report)
			{
				Meta << "FOXNET_RUN_DEMO_REPORT_V1\n" << Event.m_ReportPayload;
			}
			else
			{
				Meta << "FOXNET_RUN_DEMO_REPLAY_V1\n1\n0\n";
				Meta << "Player: " << SafeDiscordName(Event.m_Player.c_str()) << " (" << Event.m_ClientId;
				if(!Event.m_AccountUsername.empty())
					Meta << ", acc: " << SafeDiscordName(Event.m_AccountUsername.c_str());
				Meta << ")\nMap: " << SafeDiscordName(Replay.m_Map.c_str())
				     << "\nLength: last " << Length << " seconds"
				     << "\nRace time: " << (Event.m_Time < 0.0f ? "not racing" : aDisplayTime)
				     << "\nRequested by: " << SafeDiscordName(Event.m_RequestedBy.c_str());
			}
			Meta.flush();
			MetaWritten = Meta.good();
		}
		std::error_code Error;
		if(MetaWritten)
			fs::rename(TempMetaPath, MetaPath, Error);
		const bool MetaSaved = MetaWritten && !Error;
		if(!MetaSaved)
			log_error("run_demo", "could not save metadata for %s: %s", FinalBase.c_str(), MetaWritten ? Error.message().c_str() : "write failed");
		if(MetaSaved || Report)
			QueueUpload({FinalBase, nullptr, Event.m_ReportPayload, Event.m_ReportWebhookUrl});
	}

	if(!StartReplaySegment(Replay))
		log_error("run_demo", "could not continue replay recording for client %d", Event.m_ClientId);
}

void CRunDemoRecorder::CloseRun(CRun &Run, bool KeepFiles)
{
	if(Run.m_pRecorder && Run.m_pRecorder->IsRecording())
	{
		Run.m_pRecorder->Stop(KeepFiles ? IDemoRecorder::EStopMode::KEEP_FILE : IDemoRecorder::EStopMode::REMOVE_FILE);
	}
	if(!KeepFiles)
	{
		for(const CRunPart &Part : Run.m_vParts)
		{
			std::error_code Error;
			fs::remove(fs::path(m_Folder) / Part.m_File, Error);
		}
	}
	Run.m_pRecorder.reset();
	Run.m_vParts.clear();
	Run.m_Generation = 0;
}

bool CRunDemoRecorder::StartPart(CRun &Run)
{
	const int Part = static_cast<int>(Run.m_vParts.size()) + 1;
	if(Part > MAX_PARTS)
		return false;
	char aPart[8];
	str_format(aPart, sizeof(aPart), "_p%02d.tmp.demo", Part);
	const std::string Filename = Run.m_Base + aPart;
	Run.m_pRecorder = std::make_unique<CDemoRecorder>(m_pSnapshotDelta, true, false);
	if(Run.m_pRecorder->Start(m_pStorage, (std::string("demos/runs/") + Filename).c_str(), Run.m_NetVersion.c_str(), Run.m_Map.c_str(), Run.m_MapSha256, Run.m_MapCrc, "server", 0, nullptr, nullptr, nullptr, nullptr) != 0)
	{
		Run.m_pRecorder.reset();
		return false;
	}
	Run.m_vParts.push_back({Filename, {}});
	return true;
}

bool CRunDemoRecorder::CopyPart(const CRunPart &Part, const std::string &Target) const
{
	std::ifstream In(fs::path(m_Folder) / Part.m_File, std::ios::binary);
	std::ofstream Out(fs::path(m_Folder) / Target, std::ios::binary);
	std::error_code Error;
	const uintmax_t Size = fs::file_size(fs::path(m_Folder) / Part.m_File, Error);
	if(Error)
		return false;
	std::vector<char> vBuffer(Size);
	In.read(vBuffer.data(), vBuffer.size());
	if(!In)
		return false;
	int64_t Done = 0;
	for(const CMark &Mark : Part.m_vHidden)
	{
		Out.write(vBuffer.data() + Done, Mark.m_Offset - Done);
		Out.write(reinterpret_cast<const char *>(Mark.m_vChunk.data()), Mark.m_vChunk.size());
		Done = Mark.m_Offset;
	}
	Out.write(vBuffer.data() + Done, vBuffer.size() - Done);
	Out.close();
	return Out.good();
}

void CRunDemoRecorder::CheckRollover(int ClientId, CRun &Run)
{
	if(!Run.m_pRecorder || Run.m_pRecorder->FileSize() < PART_LIMIT)
		return;
	Run.m_pRecorder->Stop(IDemoRecorder::EStopMode::KEEP_FILE);
	if(!StartPart(Run))
	{
		Run.m_Overflow = true;
		m_aOverflow[ClientId].store(true, std::memory_order_release);
		log_error("run_demo", "run exceeded ten demo parts; kept partial files under %s", Run.m_Base.c_str());
	}
}

void CRunDemoRecorder::HandleEvent(const CEvent &Event)
{
	HandleReplay(Event);
	if(Event.m_Generation == 0) // not part of a run
		return;
	CRun &Run = m_aRuns[Event.m_ClientId];
	if(Event.m_Generation <= m_aCancelled[Event.m_ClientId].load(std::memory_order_acquire))
	{
		if(Run.m_Generation == Event.m_Generation)
		{
			log_error("run_demo", "recording queue overflow; incomplete run retained under %s", Run.m_Base.c_str());
			CloseRun(Run, true);
		}
		return;
	}
	if(Event.m_Type == EEventType::START)
	{
		if(Run.m_Generation)
			CloseRun(Run, false);
		Run.m_Generation = Event.m_Generation;
		Run.m_Map = Event.m_Map;
		Run.m_NetVersion = Event.m_NetVersion;
		Run.m_MapSha256 = Event.m_MapSha256;
		Run.m_MapCrc = Event.m_MapCrc;
		Run.m_Overflow = false;
		Run.m_Base = std::to_string(time_timestamp()) + "_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "_" + std::to_string(m_Port) + "_" + std::to_string(Event.m_ClientId) + "_" + std::to_string(++m_NextId);
		if(!StartPart(Run))
		{
			m_aOverflow[Event.m_ClientId].store(true, std::memory_order_release);
			log_error("run_demo", "could not start recording run %s", Run.m_Base.c_str());
		}
		return;
	}
	if(Run.m_Generation != Event.m_Generation)
		return;
	if(Event.m_Type == EEventType::ABORT)
	{
		CloseRun(Run, false);
		return;
	}
	if(Run.m_Overflow || !Run.m_pRecorder)
		return;
	if(Event.m_Type == EEventType::SNAPSHOT)
		Run.m_pRecorder->RecordSnapshot(Event.m_Tick, Event.m_Data.data(), static_cast<int>(Event.m_Data.size()));
	else if(Event.m_Type == EEventType::MESSAGE && Event.m_NoFinish)
	{
		std::vector<unsigned char> vChunk = CDemoRecorder::EncodeMessage(Event.m_Data.data(), static_cast<int>(Event.m_Data.size()));
		if(!vChunk.empty())
			Run.m_vParts.back().m_vHidden.push_back({0, Run.m_pRecorder->FileSize(), std::move(vChunk)});
	}
	else if(Event.m_Type == EEventType::MESSAGE)
		Run.m_pRecorder->RecordMessage(Event.m_Data.data(), static_cast<int>(Event.m_Data.size()));
	else if(Event.m_Type == EEventType::FINISH)
		HandleFinish(Event, Run);
	else if(Event.m_Type == EEventType::DUMP)
		HandleDump(Event, Run);
	CheckRollover(Event.m_ClientId, Run);
}

std::string CRunDemoRecorder::UniqueBase(const CRun &Run, const CEvent &Event, const char *pTimeSuffix, size_t Count) const
{
	char aWhen[64];
	str_timestamp_format(aWhen, sizeof(aWhen), TimestampFormat::SPACE);
	std::string When = aWhen;
	for(char &Ch : When)
		if(Ch == ' ')
			Ch = '_';
		else if(Ch == ':')
			Ch = '-';
	const std::string NameBase = When + "_" + FilenameComponent(Run.m_Map.c_str(), "map") + "_" + FilenameComponent(Event.m_Player.c_str(), "player") + "_" + pTimeSuffix + "_" + ShortRunId(Run.m_Base) + (Event.m_TeamSaved ? "_saved" : "");
	std::string FinalBase = NameBase;
	for(unsigned Collision = 1;; ++Collision)
	{
		std::error_code ManifestError;
		bool Exists = fs::exists(fs::path(m_Folder) / (FinalBase + ".txt"), ManifestError);
		for(size_t i = 0; i < Count; ++i)
		{
			char aPart[24];
			str_format(aPart, sizeof(aPart), "_part%02" PRIzu "-of%02" PRIzu, i + 1, Count);
			const fs::path PartBase = fs::path(m_Folder) / (FinalBase + aPart);
			std::error_code Error;
			if(fs::exists(PartBase.string() + ".demo", Error) || fs::exists(PartBase.string() + ".txt", Error))
				Exists = true;
		}
		if(!Exists)
			return FinalBase;
		FinalBase = NameBase + "_" + std::to_string(Collision);
	}
}

void CRunDemoRecorder::HandleFinish(const CEvent &Event, CRun &Run)
{
	Run.m_pRecorder->Stop(IDemoRecorder::EStopMode::KEEP_FILE);
	char aDisplayTime[32];
	char aFilenameTime[32];
	FormatRaceTime(Event.m_Time, aDisplayTime, aFilenameTime);
	const size_t Count = Run.m_vParts.size();
	const std::string FinalBase = UniqueBase(Run, Event, aFilenameTime, Count);
	bool Finalized = true;
	for(size_t i = 0; i < Count; ++i)
	{
		const fs::path TempPath = fs::path(m_Folder) / Run.m_vParts[i].m_File;
		char aPart[24];
		str_format(aPart, sizeof(aPart), "_part%02" PRIzu "-of%02" PRIzu, i + 1, Count);
		const std::string ReadyName = FinalBase + aPart;
		const fs::path DemoPath = fs::path(m_Folder) / (ReadyName + ".demo");
		std::error_code Error;
		fs::rename(TempPath, DemoPath, Error);
		if(Error)
		{
			log_error("run_demo", "could not finalize %s: %s", TempPath.string().c_str(), Error.message().c_str());
			Finalized = false;
		}
	}
	if(Finalized)
	{
		const fs::path MetaPath = fs::path(m_Folder) / (FinalBase + ".txt");
		const fs::path TempMetaPath = fs::path(m_Folder) / (FinalBase + ".txt.tmp");
		bool MetaWritten = false;
		{
			std::ofstream Meta(TempMetaPath, std::ios::binary);
			Meta << (Event.m_TeamSaved ? "FOXNET_RUN_DEMO_SAVE_V1\n" : "FOXNET_RUN_DEMO_V2\n")
			     << Count << '\n'
			     << Event.m_RankUnchanged << '\n';
			Meta << "Player: " << SafeDiscordName(Event.m_Player.c_str()) << " (" << Event.m_ClientId;
			if(!Event.m_AccountUsername.empty())
				Meta << ", acc: " << SafeDiscordName(Event.m_AccountUsername.c_str());
			Meta << ")\nMap: " << SafeDiscordName(Run.m_Map.c_str()) << (Event.m_TeamSaved ? "\nSaved at: " : "\nTime: ") << aDisplayTime;
			if(!Event.m_TeamSaved)
				Meta << "\nRank: ";
			Meta.flush();
			MetaWritten = Meta.good();
		}
		std::error_code Error;
		if(MetaWritten)
			fs::rename(TempMetaPath, MetaPath, Error);
		if(MetaWritten && !Error)
			QueueUpload({FinalBase, Event.m_pRank});
		else
			log_error("run_demo", "could not save metadata for %s: %s", FinalBase.c_str(), MetaWritten ? Error.message().c_str() : "write failed");
	}
	Run.m_pRecorder.reset();
	Run.m_vParts.clear();
	Run.m_Generation = 0;
}

void CRunDemoRecorder::HandleDump(const CEvent &Event, CRun &Run)
{
	// A dump has to close the open part to finalize its header, so it always costs
	// the run one part. Refuse rather than spend the last one: losing the rest of
	// someone's run demo is worse than an admin not getting a mid-run copy.
	if(Run.m_vParts.size() >= MAX_PARTS)
	{
		log_error("run_demo", "not dumping %s: the run already uses all %d parts", Run.m_Base.c_str(), MAX_PARTS);
		return;
	}

	// Close the part that is open so its header carries a length, copy every part
	// recorded so far under a name of its own, and open a fresh part. The run's own
	// temporary parts are left in place, so the finish demo is still complete.
	Run.m_pRecorder->Stop(IDemoRecorder::EStopMode::KEEP_FILE);
	Run.m_pRecorder.reset();

	char aDisplayTime[32];
	char aFilenameTime[32];
	FormatRaceTime(Event.m_Time, aDisplayTime, aFilenameTime);
	const size_t Count = Run.m_vParts.size();
	const std::string FinalBase = UniqueBase(Run, Event, (std::string("at") + aFilenameTime).c_str(), Count);

	bool Copied = Count != 0;
	for(size_t i = 0; i < Count; ++i)
	{
		char aPart[24];
		str_format(aPart, sizeof(aPart), "_part%02" PRIzu "-of%02" PRIzu, i + 1, Count);
		if(!CopyPart(Run.m_vParts[i], FinalBase + aPart + ".demo"))
		{
			log_error("run_demo", "could not copy %s", Run.m_vParts[i].m_File.c_str());
			Copied = false;
		}
	}

	if(Copied)
	{
		const fs::path MetaPath = fs::path(m_Folder) / (FinalBase + ".txt");
		const fs::path TempMetaPath = fs::path(m_Folder) / (FinalBase + ".txt.tmp");
		bool MetaWritten = false;
		{
			std::ofstream Meta(TempMetaPath, std::ios::binary);
			Meta << "FOXNET_RUN_DEMO_PROGRESS_V1\n"
			     << Count << "\n0\n";
			Meta << "Player: " << SafeDiscordName(Event.m_Player.c_str()) << " (" << Event.m_ClientId;
			if(!Event.m_AccountUsername.empty())
				Meta << ", acc: " << SafeDiscordName(Event.m_AccountUsername.c_str());
			Meta << ")\nMap: " << SafeDiscordName(Run.m_Map.c_str())
			     << "\nRun in progress, recorded up to: " << aDisplayTime
			     << "\nRequested by: " << SafeDiscordName(Event.m_RequestedBy.c_str());
			Meta.flush();
			MetaWritten = Meta.good();
		}
		std::error_code Error;
		if(MetaWritten)
			fs::rename(TempMetaPath, MetaPath, Error);
		if(MetaWritten && !Error)
			QueueUpload({FinalBase, nullptr});
		else
			log_error("run_demo", "could not save metadata for %s: %s", FinalBase.c_str(), MetaWritten ? Error.message().c_str() : "write failed");
	}

	// Keep recording the run itself. Failing to reopen only costs the rest of this
	// run, which is the same outcome as running out of parts.
	if(!StartPart(Run))
	{
		Run.m_Overflow = true;
		m_aOverflow[Event.m_ClientId].store(true, std::memory_order_release);
		log_error("run_demo", "could not continue recording after a demo dump; kept partial files under %s", Run.m_Base.c_str());
	}
}

void CRunDemoRecorder::WriterLoop()
{
	std::error_code Error;
	fs::create_directories(m_Folder, Error);
	if(Error)
		log_error("run_demo", "could not create demo directory: %s", Error.message().c_str());
	// Remove replay segments left behind by a crash, other servers can share the folder
	const std::string ReplayPrefix = "replay_" + std::to_string(m_Port) + "_";
	std::vector<std::string> vStaleFiles;
	for(fs::directory_iterator It(m_Folder, Error), End; !Error && It != End; It.increment(Error))
	{
		const std::string File = It->path().filename().string();
		if(str_startswith(File.c_str(), ReplayPrefix.c_str()))
			vStaleFiles.push_back(File);
	}
	for(const std::string &File : vStaleFiles)
		RemoveReplayFile(File);
	while(true)
	{
		m_Events.Wait();
		if(m_CancelWake.exchange(false, std::memory_order_acq_rel))
		{
			for(int i = 0; i < MAX_CLIENTS; ++i)
				if(m_aRuns[i].m_Generation && m_aRuns[i].m_Generation <= m_aCancelled[i].load(std::memory_order_acquire))
				{
					log_error("run_demo", "recording queue overflow; incomplete run retained under %s", m_aRuns[i].m_Base.c_str());
					CloseRun(m_aRuns[i], true);
				}
		}
		const size_t Read = m_ReadIndex.load(std::memory_order_relaxed);
		if(Read == m_WriteIndex.load(std::memory_order_acquire))
		{
			if(m_Stopping.load(std::memory_order_acquire))
				break;
			continue;
		}
		CEvent Event = std::move(m_aQueue[Read % MAX_QUEUED_EVENTS]);
		m_QueuedBytes.fetch_sub(Event.m_Data.size() + sizeof(CEvent), std::memory_order_release);
		m_ReadIndex.store(Read + 1, std::memory_order_release);
		HandleEvent(Event);
	}
	for(CRun &Run : m_aRuns)
		if(Run.m_Generation)
			CloseRun(Run, true);
	for(CReplay &Replay : m_aReplays)
		ResetReplay(Replay);
}

void CRunDemoRecorder::QueueUpload(CUpload Upload)
{
	{
		std::lock_guard Lock(m_UploadMutex);
		if(Upload.m_ReportPayload.empty())
		{
			m_UploadQueue.push_back(std::move(Upload));
		}
		else
		{
			// Reports don't wait for run demos
			const auto Pos = std::find_if(m_UploadQueue.begin(), m_UploadQueue.end(), [](const CUpload &Queued) { return Queued.m_ReportPayload.empty(); });
			m_UploadQueue.insert(Pos, std::move(Upload));
			m_ReportQueued = true;
		}
	}
	m_UploadCondition.notify_one();
}

int CRunDemoRecorder::Post(const std::string &WebhookUrl, const std::string &Base, const std::string &Payload, const std::vector<std::string> &vFiles)
{
	const std::string Boundary = "FoxNetRunDemo" + ShortRunId(Base);
	std::string Body;
	Body += "--" + Boundary + "\r\nContent-Disposition: form-data; name=\"payload_json\"\r\nContent-Type: application/json\r\n\r\n";
	Body += Payload + "\r\n";
	for(size_t i = 0; i < vFiles.size(); ++i)
	{
		Body += "--" + Boundary + "\r\nContent-Disposition: form-data; name=\"files[" + std::to_string(i) + "]\"; filename=\"" + vFiles[i] + "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
		const fs::path Path = fs::path(m_Folder) / vFiles[i];
		std::error_code Error;
		const uintmax_t Size = fs::file_size(Path, Error);
		std::ifstream File(Path, std::ios::binary);
		if(Error || !File)
			return 0;
		const size_t Start = Body.size();
		Body.resize(Start + static_cast<size_t>(Size));
		File.read(Body.data() + Start, static_cast<std::streamsize>(Size));
		if(!File)
			return 0;
		Body += "\r\n";
	}
	Body += "--" + Boundary + "--\r\n";
	const std::string Url = WebhookUrl + (WebhookUrl.find('?') == std::string::npos ? "?wait=true" : "&wait=true");
	std::shared_ptr<IHttpRequest> pRequest = CreateHttpRequest(Url.c_str());
	pRequest->Post(reinterpret_cast<const unsigned char *>(Body.data()), Body.size());
	pRequest->HeaderString("Content-Type", ("multipart/form-data; boundary=" + Boundary).c_str());
	pRequest->Timeout(CTimeout{10000, 90000, 0, 0});
	pRequest->MaxResponseSize(65536);
	pRequest->FailOnErrorStatus(false);
	m_pHttp->Run(pRequest);
	pRequest->Wait();
	const EHttpState State = pRequest->State();
	const int Status = State == EHttpState::DONE ? pRequest->StatusCode() : 0;
	if(Status != 200)
		log_error("run_demo", "upload failed for %s: state=%d http=%d", Base.c_str(), static_cast<int>(State), Status);
	return Status;
}

bool CRunDemoRecorder::UploadReport(const std::string &Base, const std::string &Payload, const std::string &WebhookUrl)
{
	if(WebhookUrl.empty())
		return true; // Keep the files until the webhook is configured again.
	const std::string Demo = Base + "_part01-of01.demo";
	std::error_code Error;
	int Status = 0;
	if(fs::exists(fs::path(m_Folder) / Demo, Error))
	{
		Status = Post(WebhookUrl, Base, Payload, {Demo});
		if(Status == 429)
			return false;
	}
	if(Status != 200)
	{
		// The report matters more than its demo
		Status = Post(WebhookUrl, Base, Payload, {});
		if(Status == 0 || Status == 429 || Status >= 500)
			return false;
	}
	if(Status == 200)
		log_info("run_demo", "sent report %s", Base.c_str());
	RemoveReplayFile(Demo);
	RemoveReplayFile(Base + ".txt");
	return true;
}

bool CRunDemoRecorder::Upload(const CUpload &Upload)
{
	if(!Upload.m_ReportPayload.empty())
		return UploadReport(Upload.m_Base, Upload.m_ReportPayload, Upload.m_ReportWebhookUrl.empty() ? m_ReportsWebhookUrl : Upload.m_ReportWebhookUrl);
	const fs::path MetaPath = fs::path(m_Folder) / (Upload.m_Base + ".txt");
	std::error_code Error;
	if(!fs::exists(MetaPath, Error))
		return true;
	std::ifstream Meta(MetaPath, std::ios::binary);
	if(!Meta)
		return false;
	std::string Content((std::istreambuf_iterator<char>(Meta)), std::istreambuf_iterator<char>());
	Meta.close(); // Windows cannot remove open files
	int PartCount = 1;
	bool RankUnchanged = false;
	bool Grouped = false;
	std::istringstream Parsed(Content);
	std::string Magic;
	std::getline(Parsed, Magic);
	const bool TeamSaved = Magic == "FOXNET_RUN_DEMO_SAVE_V1";
	// A mid-run copy requested by an admin: there is no finish, so no rank to wait for.
	const bool InProgress = Magic == "FOXNET_RUN_DEMO_PROGRESS_V1";
	const bool Replay = Magic == "FOXNET_RUN_DEMO_REPLAY_V1";
	if(Magic == "FOXNET_RUN_DEMO_REPORT_V1")
		return UploadReport(Upload.m_Base, Content.substr(Magic.size() + 1), m_ReportsWebhookUrl);
	if(Magic == "FOXNET_RUN_DEMO_WEBHOOK_REPORT_V1")
	{
		std::string WebhookUrl;
		std::getline(Parsed, WebhookUrl);
		return UploadReport(Upload.m_Base, std::string(std::istreambuf_iterator<char>(Parsed), std::istreambuf_iterator<char>()), WebhookUrl);
	}
	const bool NoRank = TeamSaved || InProgress || Replay;
	if(m_WebhookUrl.empty())
		return true; // Keep the files until the webhook is configured again.
	if(Magic == "FOXNET_RUN_DEMO_V2" || NoRank)
	{
		Grouped = true;
		if(!(Parsed >> PartCount >> RankUnchanged) || PartCount < 1 || PartCount > MAX_PARTS)
		{
			log_error("run_demo", "invalid run metadata: %s", MetaPath.string().c_str());
			return true;
		}
		Parsed.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
		Content.assign(std::istreambuf_iterator<char>(Parsed), std::istreambuf_iterator<char>());
		if(!NoRank && Upload.m_pRank)
		{
			const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			while(Upload.m_pRank->load(std::memory_order_acquire) < 0 && std::chrono::steady_clock::now() < Deadline)
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
		if(!NoRank)
		{
			const int Rank = Upload.m_pRank ? Upload.m_pRank->load(std::memory_order_acquire) : 0;
			Content += Rank > 0 ? "#" + std::to_string(Rank) + (RankUnchanged ? " (unchanged)" : "") : "unavailable";
		}
	}
	while(true)
	{
		std::vector<fs::path> vFiles;
		std::vector<int> vPartNumbers;
		uintmax_t TotalSize = 0;
		bool MoreParts = false;
		for(int i = 1; i <= PartCount; ++i)
		{
			char aPart[24];
			str_format(aPart, sizeof(aPart), "_part%02d-of%02d", i, PartCount);
			const fs::path DemoPath = fs::path(m_Folder) / (Upload.m_Base + (Grouped ? aPart : "") + ".demo");
			const bool Exists = fs::exists(DemoPath, Error);
			if(Error)
				return false;
			if(!Exists)
				continue;
			const uintmax_t Size = fs::file_size(DemoPath, Error);
			if(Error || Size > DISCORD_FILE_LIMIT)
			{
				log_error("run_demo", "demo exceeds Discord upload limit or cannot be read: %s", DemoPath.string().c_str());
				return true; // Retain the run for manual recovery.
			}
			if(TotalSize + Size > DISCORD_REQUEST_FILE_BUDGET)
			{
				MoreParts = true;
				break;
			}
			TotalSize += Size;
			vFiles.push_back(DemoPath);
			vPartNumbers.push_back(i);
		}
		if(vFiles.empty())
		{
			fs::remove(MetaPath, Error);
			return true;
		}
		std::string Message = Content;
		for(const char *pOldHeading : {"**Run finished**\n", "🏁 **Run finished**\n"})
		{
			const size_t HeadingLength = str_length(pOldHeading);
			if(Message.compare(0, HeadingLength, pOldHeading) == 0)
			{
				Message.erase(0, HeadingLength);
				break;
			}
		}
		for(const char *pLabel : {"Map", "Player", "Account", "Time", "Rank"})
		{
			const std::string OldLabel = std::string("**") + pLabel + ":**";
			for(size_t Pos = 0; (Pos = Message.find(OldLabel, Pos)) != std::string::npos; Pos += str_length(pLabel) + 1)
				Message.replace(Pos, OldLabel.size(), std::string(pLabel) + ":");
		}
		const char *pStatus = TeamSaved ? "**Saved with /save (not finished)**\n" : InProgress ? "**Run in progress (not finished)**\n" : Replay ? "**Replay**\n" : "**Map finished**\n";
		const int Color = TeamSaved ? 0xFEE75C : InProgress || Replay ? 0x5865F2 : 0x57F287;
		Message.insert(0, pStatus);
		if(Grouped)
		{
			Message += "\nDemos: ";
			if(vFiles.size() == static_cast<size_t>(PartCount))
				Message += std::to_string(PartCount) + (PartCount == 1 ? " part" : " parts");
			else if(vFiles.size() == 1)
				Message += "Part " + std::to_string(vPartNumbers.front()) + " of " + std::to_string(PartCount);
			else
				Message += "Parts " + std::to_string(vPartNumbers.front()) + "-" + std::to_string(vPartNumbers.back()) + " of " + std::to_string(PartCount);
		}
		const std::string ServerTitle = "server: " + std::to_string(m_Port) + (m_ServerInstance.empty() ? "" : " | " + WebhookFormat::EscapeText(m_ServerInstance.c_str()));
		const std::string Payload = "{\"username\":\"Records\",\"embeds\":[{\"title\":\"" + JsonEscape(ServerTitle) +
					    "\",\"description\":\"" + JsonEscape(Message) + "\",\"color\":" + std::to_string(Color) + "}],\"allowed_mentions\":{\"parse\":[]}}";
		std::vector<std::string> vNames;
		for(const fs::path &Path : vFiles)
			vNames.push_back(Path.filename().string());
		if(Post(m_WebhookUrl, Upload.m_Base, Payload, vNames) != 200)
			return false;
		for(const fs::path &Path : vFiles)
		{
			fs::remove(Path, Error);
			if(Error)
			{
				log_error("run_demo", "uploaded but could not remove %s: %s", Path.string().c_str(), Error.message().c_str());
				return true; // Retain the manifest for manual recovery.
			}
		}
		log_info("run_demo", "uploaded %s (%" PRIzu " part%s)", Upload.m_Base.c_str(), vFiles.size(), vFiles.size() == 1 ? "" : "s");
		if(!MoreParts)
		{
			fs::remove(MetaPath, Error);
			return true;
		}
	}
}

void CRunDemoRecorder::UploadLoop()
{
	std::error_code Error;
	fs::create_directories(m_Folder, Error);
	if(!Error)
	{
		for(fs::directory_iterator It(m_Folder, Error), End; !Error && It != End; It.increment(Error))
		{
			std::error_code EntryError;
			if(It->is_regular_file(EntryError) && It->path().extension() == ".txt")
				QueueUpload({It->path().stem().string(), nullptr});
		}
	}
	while(true)
	{
		CUpload Upload;
		{
			std::unique_lock Lock(m_UploadMutex);
			m_UploadCondition.wait(Lock, [this] { return m_UploadStopping || !m_UploadQueue.empty(); });
			if(m_UploadStopping)
				break;
			Upload = std::move(m_UploadQueue.front());
			m_UploadQueue.pop_front();
			m_ReportQueued = false;
		}
		if(!this->Upload(Upload))
		{
			std::unique_lock Lock(m_UploadMutex);
			m_UploadQueue.push_back(std::move(Upload));
			m_UploadCondition.wait_for(Lock, std::chrono::seconds(30), [this] { return m_UploadStopping || m_ReportQueued; });
		}
	}
}
