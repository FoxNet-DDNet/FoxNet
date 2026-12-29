// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef ENGINE_SERVER_RUN_DEMO_RECORDER_H
#define ENGINE_SERVER_RUN_DEMO_RECORDER_H

#include <base/hash.h>
#include <base/lock.h>
#include <base/sphore.h>

#include <engine/shared/protocol.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class CDemoRecorder;
class CSnapshotDelta;
class IHttp;
class IStorage;

// The game thread only copies events into a bounded queue. Demo encoding, disk
// access, part rollover, and Discord requests run on separate threads.
class CRunDemoRecorder
{
	static constexpr size_t MAX_QUEUED_BYTES = 64 * 1024 * 1024;
	static constexpr size_t MAX_QUEUED_EVENTS = 8192;
	static constexpr int64_t PART_LIMIT = 19'000'000;
	static constexpr int MAX_PARTS = 10;
	static constexpr int REPLAY_SEGMENT_SECONDS = 60;
	static constexpr size_t MAX_SEGMENT_MARKS = 64;
	// Discord only takes 10 MiB per file on servers without boosts
	static constexpr int64_t REPLAY_SIZE_LIMIT = 9'000'000;
	static constexpr int64_t DISCORD_FILE_LIMIT = 20'000'000;
	// Discord caps a message request at 25 MiB; reserve 1 MiB for multipart framing.
	static constexpr int64_t DISCORD_REQUEST_FILE_BUDGET = 24 * 1024 * 1024;

	enum class EEventType
	{
		START,
		SNAPSHOT,
		MESSAGE,
		FINISH,
		DUMP,
		ABORT,
		REPLAY_START,
		REPLAY_STOP,
		REPLAY_CLIP,
		REPLAY_MARK,
	};

	struct CEvent
	{
		EEventType m_Type;
		int m_ClientId;
		uint64_t m_Generation;
		int m_Tick = 0;
		float m_Time = 0.0f;
		unsigned m_MapCrc = 0;
		SHA256_DIGEST m_MapSha256{};
		std::string m_Map;
		std::string m_NetVersion;
		std::string m_Player;
		std::string m_AccountUsername;
		std::string m_RequestedBy;
		std::string m_ReportPayload;
		std::string m_ReportWebhookUrl;
		std::shared_ptr<std::atomic<int>> m_pRank;
		bool m_RankUnchanged = false;
		bool m_TeamSaved = false;
		bool m_Sixup = false;
		bool m_NoFinish = false;
		bool m_WithMarks = false;
		int m_Seconds = 0;
		std::vector<unsigned char> m_Data;
	};

	struct CUpload
	{
		std::string m_Base;
		std::shared_ptr<std::atomic<int>> m_pRank;
		std::string m_ReportPayload; // Only set for reports
		std::string m_ReportWebhookUrl; // Empty for the reports webhook
	};

	// A message kept beside a recording, only some of the demos get the chunk inserted at the offset.
	struct CMark
	{
		int m_Tick;
		int64_t m_Offset;
		std::vector<unsigned char> m_vChunk;
	};

	struct CRunPart
	{
		std::string m_File;
		std::vector<CMark> m_vHidden; // Not in the finish demo
	};

	struct CRun
	{
		uint64_t m_Generation = 0;
		std::string m_Base;
		std::string m_Map;
		std::string m_NetVersion;
		SHA256_DIGEST m_MapSha256{};
		unsigned m_MapCrc = 0;
		std::unique_ptr<CDemoRecorder> m_pRecorder;
		std::vector<CRunPart> m_vParts;
		bool m_Overflow = false;
	};

	struct CKeyFrame
	{
		int m_Tick;
		int64_t m_Offset;
	};

	struct CReplaySegment
	{
		std::string m_File;
		int64_t m_HeaderSize = 0;
		int64_t m_Size = 0;
		int m_LastTick = -1;
		std::vector<CKeyFrame> m_vKeyFrames;
		std::vector<CMark> m_vMarks; // For antibot demos only
	};

	// Rolling recording of the last minutes of a client, independent of runs.
	struct CReplay
	{
		std::string m_Base;
		std::string m_Map;
		std::string m_NetVersion;
		SHA256_DIGEST m_MapSha256{};
		unsigned m_MapCrc = 0;
		bool m_Sixup = false;
		std::unique_ptr<CDemoRecorder> m_pRecorder;
		std::deque<CReplaySegment> m_Segments;
		std::vector<CMark> m_vPendingMarks; // Wait for the first keyframe of the segment
	};

	IStorage *m_pStorage;
	IHttp *m_pHttp;
	CSnapshotDelta *m_pSnapshotDelta;
	CSnapshotDelta *m_pSnapshotDeltaSixup;
	std::string m_Folder;
	std::string m_WebhookUrl;
	std::string m_ReportsWebhookUrl;
	int m_Port;
	std::string m_ServerInstance;
	uint64_t m_NextId = 0;
	std::array<uint64_t, MAX_CLIENTS> m_aGeneration{};
	std::array<bool, MAX_CLIENTS> m_aActive{};
	std::array<std::atomic<uint64_t>, MAX_CLIENTS> m_aCancelled{};
	std::array<std::atomic<bool>, MAX_CLIENTS> m_aOverflow{};
	std::array<CRun, MAX_CLIENTS> m_aRuns;
	std::array<bool, MAX_CLIENTS> m_aReplayActive{};
	std::array<bool, MAX_CLIENTS> m_aReplaySixup{};
	std::array<CReplay, MAX_CLIENTS> m_aReplays;
	std::atomic<int> m_ReplaySeconds{0};

	// One game-thread producer and one writer-thread consumer. No lock or wait
	// is taken by the game thread, including on overflow.
	std::array<CEvent, MAX_QUEUED_EVENTS> m_aQueue;
	std::atomic<size_t> m_ReadIndex{0};
	std::atomic<size_t> m_WriteIndex{0};
	std::atomic<size_t> m_QueuedBytes{0};
	CSemaphore m_Events;
	std::atomic<bool> m_Stopping{false};
	std::atomic<bool> m_CancelWake{false};
	std::thread m_Writer;

	std::mutex m_UploadMutex;
	std::condition_variable m_UploadCondition;
	std::deque<CUpload> m_UploadQueue;
	bool m_UploadStopping = false;
	bool m_ReportQueued = false;
	std::thread m_Uploader;

	bool TryQueue(CEvent &&Event);
	void Cancel(int ClientId);
	void WriterLoop();
	void UploadLoop();
	void HandleEvent(const CEvent &Event);
	void HandleFinish(const CEvent &Event, CRun &Run);
	void HandleDump(const CEvent &Event, CRun &Run);
	// Name the run's files after the player, the map and a race time, avoiding
	// anything already on disk. Count is how many parts the name has to cover.
	std::string UniqueBase(const CRun &Run, const CEvent &Event, const char *pTimeSuffix, size_t Count) const;
	void CloseRun(CRun &Run, bool KeepFiles);
	void HandleReplay(const CEvent &Event);
	void HandleReplayClip(const CEvent &Event, CReplay &Replay);
	static void WriteTimelineMarkers(std::vector<char> &vHeader, const std::vector<int> &vTicks, int FirstTick, int LastTick);
	bool StartReplaySegment(CReplay &Replay);
	void StopReplaySegment(CReplay &Replay);
	void ResetReplay(CReplay &Replay);
	void RemoveReplayFile(const std::string &File) const;
	bool StartPart(CRun &Run);
	bool CopyPart(const CRunPart &Part, const std::string &Target) const;
	void CheckRollover(int ClientId, CRun &Run);
	void QueueUpload(CUpload Upload) NO_THREAD_SAFETY_ANALYSIS;
	bool Upload(const CUpload &Upload);
	bool UploadReport(const std::string &Base, const std::string &Payload, const std::string &WebhookUrl);
	// Returns the HTTP status, 0 if there was no response.
	int Post(const std::string &WebhookUrl, const std::string &Base, const std::string &Payload, const std::vector<std::string> &vFiles);

public:
	CRunDemoRecorder(IStorage *pStorage, IHttp *pHttp, CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, const char *pFolder, const char *pWebhookUrl, const char *pReportsWebhookUrl, int Port, const char *pServerInstance);
	~CRunDemoRecorder();
	CRunDemoRecorder(const CRunDemoRecorder &) = delete;
	CRunDemoRecorder &operator=(const CRunDemoRecorder &) = delete;

	void Start(int ClientId, const char *pNetVersion, const char *pMap, const SHA256_DIGEST &MapSha256, unsigned MapCrc);
	void Snapshot(int ClientId, int Tick, const void *pData, int Size);
	// NoFinish keeps the message out of the finish demo, every other demo has it.
	void Message(int ClientId, const void *pData, int Size, bool NoFinish = false);
	void Finish(int ClientId, float Time, const char *pPlayer, std::shared_ptr<std::atomic<int>> pRank, bool RankUnchanged, const char *pAccountUsername, bool TeamSaved = false);
	// Send a copy of the run so far to the records channel without disturbing it:
	// the run keeps recording and still produces its own demo when it finishes.
	void Dump(int ClientId, float Time, const char *pPlayer, const char *pAccountUsername, const char *pRequestedBy);
	void Abort(int ClientId);
	bool IsRecording(int ClientId);
	void AbortAll();

	bool HasRecordsWebhook() const { return !m_WebhookUrl.empty(); }
	const char *ReportsWebhookUrl() const { return m_ReportsWebhookUrl.c_str(); }
	void SetReplayLength(int Seconds) { m_ReplaySeconds.store(Seconds, std::memory_order_relaxed); }
	void StartReplay(int ClientId, const char *pNetVersion, const char *pMap, const SHA256_DIGEST &MapSha256, unsigned MapCrc, bool Sixup);
	void StopReplay(int ClientId);
	bool IsReplayActive(int ClientId) const { return m_aReplayActive[ClientId]; }
	// The protocol the replay is recorded in, still known while the client drops.
	bool IsReplaySixup(int ClientId) const { return m_aReplaySixup[ClientId]; }
	// A message that only shows up in demos sent to a webhook of the antibot.
	void MarkReplay(int ClientId, int Tick, const void *pData, int Size);
	// Send the last seconds of the rolling recording to the records channel, 0 for all of it.
	// A negative time means that the player is not racing.
	bool UploadReplay(int ClientId, int Seconds, float Time, const char *pPlayer, const char *pAccountUsername, const char *pRequestedBy);
	// Send a report with the replay attached, or without it if that fails.
	// Goes to the reports webhook if no other one is given. Only the antibot may ask for the marks.
	bool SendReport(int ClientId, int Seconds, const char *pPlayer, std::string Payload, const char *pWebhookUrl = "", bool WithMarks = false);
};

#endif
