#include "connection.h"

#include <base/str.h>

IDbConnection::IDbConnection(const char *pPrefix)
{
	str_copy(m_aPrefix, pPrefix);
}

std::optional<float> IDbConnection::GetOptionalFloat(int Col)
{
	if(IsNull(Col))
		return std::nullopt;
	return GetFloat(Col);
}

std::optional<int> IDbConnection::GetOptionalInt(int Col)
{
	if(IsNull(Col))
		return std::nullopt;
	return GetInt(Col);
}

std::optional<int64_t> IDbConnection::GetOptionalInt64(int Col)
{
	if(IsNull(Col))
		return std::nullopt;
	return GetInt64(Col);
}

void IDbConnection::FormatCreateRace(char *aBuf, unsigned int BufferSize, bool Backup, bool Deleted) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS %s_race%s ("
		"  Map VARCHAR(128) COLLATE %s NOT NULL, "
		"  Name VARCHAR(%d) COLLATE %s NOT NULL, "
		"  Timestamp TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP, "
		"  Time FLOAT DEFAULT 0, "
		"  Server CHAR(4), "
		"  cp1 FLOAT DEFAULT 0, cp2 FLOAT DEFAULT 0, cp3 FLOAT DEFAULT 0, "
		"  cp4 FLOAT DEFAULT 0, cp5 FLOAT DEFAULT 0, cp6 FLOAT DEFAULT 0, "
		"  cp7 FLOAT DEFAULT 0, cp8 FLOAT DEFAULT 0, cp9 FLOAT DEFAULT 0, "
		"  cp10 FLOAT DEFAULT 0, cp11 FLOAT DEFAULT 0, cp12 FLOAT DEFAULT 0, "
		"  cp13 FLOAT DEFAULT 0, cp14 FLOAT DEFAULT 0, cp15 FLOAT DEFAULT 0, "
		"  cp16 FLOAT DEFAULT 0, cp17 FLOAT DEFAULT 0, cp18 FLOAT DEFAULT 0, "
		"  cp19 FLOAT DEFAULT 0, cp20 FLOAT DEFAULT 0, cp21 FLOAT DEFAULT 0, "
		"  cp22 FLOAT DEFAULT 0, cp23 FLOAT DEFAULT 0, cp24 FLOAT DEFAULT 0, "
		"  cp25 FLOAT DEFAULT 0, "
		"  GameId VARCHAR(64), "
		"  DDNet7 BOOL DEFAULT FALSE, "
		"  AccountUsername VARCHAR(32) COLLATE %s DEFAULT NULL, "
		"  PRIMARY KEY (Map, Name, Time, Timestamp, Server)"
		")",
		GetPrefix(), Deleted ? "_deleted" : Backup ? "_backup" : "",
		BinaryCollate(), MAX_NAME_LENGTH_SQL, BinaryCollate(), BinaryCollate());
}

void IDbConnection::FormatCreateTeamrace(char *aBuf, unsigned int BufferSize, const char *pIdType, bool Backup) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS %s_teamrace%s ("
		"  Map VARCHAR(128) COLLATE %s NOT NULL, "
		"  Name VARCHAR(%d) COLLATE %s NOT NULL, "
		"  Timestamp TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP, "
		"  Time FLOAT DEFAULT 0, "
		"  ID %s NOT NULL, " // VARBINARY(16) for MySQL and BLOB for SQLite
		"  GameId VARCHAR(64), "
		"  DDNet7 BOOL DEFAULT FALSE, "
		"  AccountUsername VARCHAR(32) COLLATE %s DEFAULT NULL, "
		"  PRIMARY KEY (Id, Name)"
		")",
		GetPrefix(), Backup ? "_backup" : "",
		BinaryCollate(), MAX_NAME_LENGTH_SQL, BinaryCollate(), pIdType, BinaryCollate());
}

bool IDbConnection::EnsureRaceAccountColumn(const char *pTable, char *pError, int ErrorSize)
{
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "SELECT AccountUsername FROM %s LIMIT 0", pTable);
	if(PrepareStatement(aBuf, pError, ErrorSize))
		return true;
	str_format(aBuf, sizeof(aBuf), "ALTER TABLE %s ADD COLUMN AccountUsername VARCHAR(32) COLLATE %s DEFAULT NULL", pTable, BinaryCollate());
	if(!PrepareStatement(aBuf, pError, ErrorSize))
		return false;
	int NumUpdated;
	return ExecuteUpdate(&NumUpdated, pError, ErrorSize);
}

void IDbConnection::FormatCreateVisibleRace(char *aBuf, unsigned int BufferSize, bool Mysql) const
{
	str_format(aBuf, BufferSize,
		"%s %s_race_visible AS SELECT r.* FROM %s_race r "
		"LEFT JOIN foxnet_accounts a ON a.Username = r.AccountUsername "
		"WHERE r.AccountUsername IS NULL OR (a.Username IS NOT NULL AND a.Disabled = 0)",
		Mysql ? "CREATE OR REPLACE VIEW" : "CREATE VIEW IF NOT EXISTS", GetPrefix(), GetPrefix());
}

void IDbConnection::FormatCreateVisibleTeamrace(char *aBuf, unsigned int BufferSize, bool Mysql) const
{
	// A team is hidden when any member's account is disabled, or when a member's
	// race record for this finish was removed (it moves to _race_deleted while the
	// teamrace rows stay, so without this the removed team would keep its rank).
	str_format(aBuf, BufferSize,
		"%s %s_teamrace_visible AS SELECT r.* FROM %s_teamrace r WHERE NOT EXISTS ("
		"SELECT 1 FROM %s_teamrace member LEFT JOIN foxnet_accounts a "
		"ON a.Username = member.AccountUsername WHERE member.Id = r.Id AND ("
		"(member.AccountUsername IS NOT NULL AND (a.Username IS NULL OR a.Disabled <> 0)) "
		"OR NOT EXISTS (SELECT 1 FROM %s_race rr "
		"WHERE rr.Map = member.Map AND rr.Name = member.Name AND rr.Time = member.Time)))",
		Mysql ? "CREATE OR REPLACE VIEW" : "CREATE VIEW", GetPrefix(), GetPrefix(), GetPrefix(), GetPrefix());
}

void IDbConnection::FormatCreateMaps(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS %s_maps ("
		"  Map VARCHAR(128) COLLATE %s NOT NULL, "
		"  Server VARCHAR(32) COLLATE %s NOT NULL, "
		"  Mapper VARCHAR(128) COLLATE %s NOT NULL, "
		"  Points INT DEFAULT 0, "
		"  Stars INT DEFAULT 0, "
		"  Size VARCHAR(8) DEFAULT NULL, "
		"  Timestamp TIMESTAMP DEFAULT CURRENT_TIMESTAMP, "
		"  PRIMARY KEY (Map)"
		")",
		GetPrefix(), BinaryCollate(), BinaryCollate(), BinaryCollate());
}

void IDbConnection::FormatCreateSaves(char *aBuf, unsigned int BufferSize, bool Backup) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS %s_saves%s ("
		"  Savegame TEXT COLLATE %s NOT NULL, "
		"  Map VARCHAR(128) COLLATE %s NOT NULL, "
		"  Code VARCHAR(128) COLLATE %s NOT NULL, "
		"  Timestamp TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP, "
		"  Server CHAR(4), "
		"  DDNet7 BOOL DEFAULT FALSE, "
		"  SaveId VARCHAR(36) DEFAULT NULL, "
		"  PRIMARY KEY (Map, Code)"
		")",
		GetPrefix(), Backup ? "_backup" : "",
		BinaryCollate(), BinaryCollate(), BinaryCollate());
}

void IDbConnection::FormatCreatePoints(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS %s_points ("
		"  Name VARCHAR(%d) COLLATE %s NOT NULL, "
		"  Points INT DEFAULT 0, "
		"  PRIMARY KEY (Name)"
		")",
		GetPrefix(), MAX_NAME_LENGTH_SQL, BinaryCollate());
}
// <FoxNet
void IDbConnection::FormatCreateAccounts(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_accounts ("
		"  Version INTEGER NOT NULL DEFAULT 6, "
		"  Username VARCHAR(32) COLLATE %s NOT NULL, "
		"  Password VARCHAR(128) COLLATE %s NOT NULL, "
		"  RegisterDate %s NOT NULL, "
		"  PlayerName VARCHAR(%d) COLLATE %s DEFAULT '', "
		"  LastPlayerName VARCHAR(%d) COLLATE %s DEFAULT '', "
		"  CurrentIP VARCHAR(45) COLLATE %s DEFAULT '', "
		"  LastIP VARCHAR(45) COLLATE %s DEFAULT '', "
		"  LoggedIn INTEGER DEFAULT 0, "
		"  LastLogin %s DEFAULT 0, "
		"  Port INTEGER DEFAULT 0, "
		"  ClientId INTEGER DEFAULT -1, "
		"  ServerInstance VARCHAR(16) COLLATE %s DEFAULT '', "
		"  Playtime %s DEFAULT 0, "
		"  Deaths %s DEFAULT 0, "
		"  Kills %s DEFAULT 0, "
		"  Level %s DEFAULT 0, "
		"  XP INTEGER DEFAULT 0, "
		"  Money %s DEFAULT 0, "
		"  Disabled INTEGER DEFAULT 0, "
		"  PRIMARY KEY (Username)"
		")",
		BinaryCollate(),
		BinaryCollate(),
		Int64Type(),
		MAX_NAME_LENGTH_SQL, BinaryCollate(),
		MAX_NAME_LENGTH_SQL, BinaryCollate(),
		BinaryCollate(),
		BinaryCollate(),
		Int64Type(),
		BinaryCollate(),
		Int64Type(),
		Int64Type(),
		Int64Type(),
		Int64Type(),
		Int64Type());
}

void IDbConnection::FormatCreateAccountRegistrations(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_account_registrations ("
		"  IP VARCHAR(45) COLLATE %s NOT NULL, "
		"  Slot INTEGER NOT NULL, "
		"  Username VARCHAR(32) COLLATE %s NOT NULL, "
		"  PRIMARY KEY (Username), "
		"  UNIQUE (IP, Slot)"
		")",
		BinaryCollate(),
		BinaryCollate());
}

void IDbConnection::FormatCreateAccountInventory(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_account_inventory ("
		"  Username VARCHAR(32) COLLATE %s NOT NULL,"
		"  ItemName VARCHAR(64) COLLATE %s NOT NULL,"
		"  Quantity INTEGER NOT NULL DEFAULT 1,"
		"  AcquiredAt %s NOT NULL,"
		"  ExpiresAt %s NOT NULL,"
		// No DEFAULT: MySQL rejects one on a TEXT column, which made the whole
		// CREATE fail there. Every insert sets Meta explicitly anyway.
		"  Meta TEXT COLLATE %s,"
		"  Value INTEGER NOT NULL DEFAULT 0,"
		"  PRIMARY KEY (Username, ItemName)"
		")",
		BinaryCollate(),
		BinaryCollate(),
		Int64Type(),
		Int64Type(),
		BinaryCollate());
}

void IDbConnection::FormatCreateAccountMailbox(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_account_mailbox ("
		"  Username VARCHAR(32) COLLATE %s NOT NULL,"
		"  MailId %s NOT NULL,"
		"  Subject VARCHAR(64) COLLATE %s NOT NULL,"
		"  Message TEXT COLLATE %s NOT NULL,"
		"  Command VARCHAR(512) COLLATE %s DEFAULT ''," // Console command, will use %d for ClientId inside the command
		"  CommandName VARCHAR(512) COLLATE %s DEFAULT '',"
		"  UsedCommand INTEGER NOT NULL DEFAULT 0,"
		"  Unread INTEGER NOT NULL DEFAULT 1,"
		"  PRIMARY KEY (Username, MailId)"
		")",
		BinaryCollate(),
		Int64Type(),
		BinaryCollate(),
		BinaryCollate(),
		BinaryCollate(),
		BinaryCollate());
}

void IDbConnection::FormatCreateAccountConfig(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_account_config ("
		"  Username VARCHAR(32) COLLATE %s NOT NULL,"
		"  `Key` VARCHAR(64) COLLATE %s NOT NULL,"
		"  Value TEXT COLLATE %s NOT NULL,"
		"  Type VARCHAR(8) COLLATE %s NOT NULL DEFAULT 'str'," // 'str','int','float','bool','json'
		"  UpdatedAt %s NOT NULL DEFAULT 0,"
		"  PRIMARY KEY (Username, `Key`)"
		")",
		BinaryCollate(), BinaryCollate(), BinaryCollate(), BinaryCollate(), Int64Type());
}

void IDbConnection::FormatCreateMoneyLog(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_money_log ("
		"  Id %s NOT NULL,"
		"  Payer VARCHAR(32) COLLATE %s NOT NULL,"
		"  Receiver VARCHAR(32) COLLATE %s NOT NULL,"
		"  Amount %s NOT NULL,"
		"  Timestamp %s NOT NULL,"
		"  PRIMARY KEY (Id)"
		")",
		Int64Type(), BinaryCollate(), BinaryCollate(), Int64Type(), Int64Type());
}

void IDbConnection::FormatCreateAccountTimers(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_account_timers ("
		"  Username VARCHAR(32) COLLATE %s NOT NULL,"
		"  `Key` VARCHAR(64) COLLATE %s NOT NULL,"
		"  ExpiresAt %s NOT NULL DEFAULT 0," // cooldowns: usable again at
		"  Period %s NOT NULL DEFAULT -1," // periodic resets: period last claimed
		"  Count INTEGER NOT NULL DEFAULT 0," // streak or progress within Period
		"  UpdatedAt %s NOT NULL DEFAULT 0,"
		"  PRIMARY KEY (Username, `Key`)"
		")",
		BinaryCollate(), BinaryCollate(), Int64Type(), Int64Type(), Int64Type());
}

void IDbConnection::FormatCreateAccountQuests(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_account_quests ("
		"  Username VARCHAR(32) COLLATE %s NOT NULL,"
		"  Slot INTEGER NOT NULL,"
		"  Period %s NOT NULL DEFAULT -1,"
		"  QuestKey %s NOT NULL DEFAULT 0,"
		"  Progress %s NOT NULL DEFAULT 0,"
		"  Claimed INTEGER NOT NULL DEFAULT 0,"
		"  UpdatedAt %s NOT NULL DEFAULT 0,"
		"  PRIMARY KEY (Username, Slot)"
		")",
		BinaryCollate(), Int64Type(), Int64Type(), Int64Type(), Int64Type());
}

void IDbConnection::FormatCreateAccountQuestStats(char *aBuf, unsigned int BufferSize) const
{
	str_format(aBuf, BufferSize,
		"CREATE TABLE IF NOT EXISTS foxnet_account_quest_stats ("
		"  Username VARCHAR(32) COLLATE %s NOT NULL,"
		"  QuestType VARCHAR(32) COLLATE %s NOT NULL,"
		"  Completed %s NOT NULL DEFAULT 0,"
		"  PRIMARY KEY (Username, QuestType)"
		")",
		BinaryCollate(), BinaryCollate(), Int64Type());
}
// FoxNet>
