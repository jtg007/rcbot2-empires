#pragma once

class CBaseEntity;
class ServerClass;
struct edict_t;

// Version check of the game binary (empires/bin/server_srv.so). A few
// remaining features read or write server-internal fields that no SendProp or
// datamap describes. A game update would silently make them wrong, so those
// places only run on Linux when the binary matches a known good build (or
// rcbot_empires_force_offsets 1 on Linux; ignored on Windows/non-Linux).
// The check runs once and is cached.
bool EmpiresBinaryOffsetsTrusted();

// Portable SendProp offset lookup (supports nested DataTables and SendPropArray3).
// Cached by (ServerClass*, propName) — propName must be a string literal.
unsigned EmpiresFindSendPropOffset(const ServerClass* cls, const char* propName);

// Resolves a named SendProp pointer on an edict (works on Linux, Windows, and
// across game updates). Falls back to trustedFallbackOffset only when the
// SendProp is absent and EmpiresBinaryOffsetsTrusted() is true.
void* EmpiresFindEntityPropPtr(edict_t* edict, const char* propName, unsigned trustedFallbackOffset = 0u);
const void* EmpiresFindEntityPropPtr(const edict_t* edict, const char* propName, unsigned trustedFallbackOffset = 0u);

// Portable CEmpSpawn enabled check: reads DataMap keyvalue "spawnEnabled" via
// IServerTools::GetKeyValue (Linux + Windows), falling back to +0x354 only on
// a trusted binary if GetKeyValue is unavailable.
bool EmpiresIsSpawnPointEnabled(CBaseEntity* entity);

// CEmpParams::RetrievePlayerRoundStats (0x645670), called from CEmpPlayer::InitialSpawn, restores the
// stored round record whose network ID matches the joining player and calls ChangeTeam(stored team).
// Every fake client's network ID is "BOT", so each new bot inherited the previous bot's record:
// Team -> Unassigned -> Team on join and two tickets instead of one. Renames the stored "BOT" records
// so a new bot starts clean; humans' records are untouched. Returns the number renamed, -1 if skipped.
int EmpiresForgetBotRoundStats();
