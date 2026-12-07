#include "bot_empires_binary.h"
#include "bot.h"
#include "bot_cvars.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#ifdef __linux__
#include "miniz.h"
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "dt_send.h"
#include "server_class.h"
#include "toolframework/itoolentity.h"

extern IServerTools* servertools;

namespace
{
#ifdef __linux__
struct KnownBinary
{
	unsigned int size;
	unsigned int crc;
};

// Builds the offsets in the bot_empires*.cpp files were checked against.
constexpr KnownBinary kKnownBinaries[] = {
	{14863947u, 0x6eaa6cc8u},
};

bool ReadFileCrc(const char* path, unsigned int& size, unsigned int& crc)
{
	FILE* f = std::fopen(path, "rb");
	if (f == nullptr)
		return false;
	unsigned char buffer[65536];
	mz_ulong c = MZ_CRC32_INIT;
	size_t total = 0;
	size_t n;
	while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0)
	{
		c = mz_crc32(c, buffer, n);
		total += n;
	}
	std::fclose(f);
	size = static_cast<unsigned int>(total);
	crc = static_cast<unsigned int>(c);
	return total > 0;
}
#endif

struct PropCacheEntry
{
	const ServerClass* cls = nullptr;
	const char* name = nullptr;
	unsigned offset = 0u;
	bool valid = false;
};

constexpr int kPropCacheCapacity = 64;
PropCacheEntry s_propCache[kPropCacheCapacity];
int s_propCacheCount = 0;

unsigned ResolveSendPropRecursive(SendTable* table, const char* propName, unsigned baseOffset)
{
	if (table == nullptr || propName == nullptr)
		return 0u;
	const int n = table->GetNumProps();
	for (int i = 0; i < n; ++i)
	{
		SendProp* prop = table->GetProp(i);
		if (prop == nullptr)
			continue;
		const char* pname = prop->GetName();
		const int rawOff = prop->GetOffset();
		const unsigned propOff = rawOff >= 0 ? static_cast<unsigned>(rawOff) : static_cast<unsigned>(-rawOff);
		if (pname != nullptr && std::strcmp(pname, propName) == 0)
		{
			unsigned total = baseOffset + propOff;
			// SendPropArray3 stores the array base on the outer DPT_DataTable prop,
			// or occasionally 0 with element "000" holding the base offset.
			if (total == 0u && prop->GetDataTable() != nullptr && prop->GetDataTable()->GetNumProps() > 0)
			{
				SendProp* elem0 = prop->GetDataTable()->GetProp(0);
				if (elem0 != nullptr && elem0->GetOffset() > 0)
					total = static_cast<unsigned>(elem0->GetOffset());
			}
			return total;
		}
		if (prop->GetDataTable() != nullptr)
		{
			const unsigned nested = ResolveSendPropRecursive(prop->GetDataTable(), propName, baseOffset + propOff);
			if (nested != 0u)
				return nested;
		}
	}
	return 0u;
}
} // namespace

unsigned EmpiresFindSendPropOffset(const ServerClass* cls, const char* propName)
{
	if (cls == nullptr || cls->m_pTable == nullptr || propName == nullptr || propName[0] == '\0')
		return 0u;
	for (int i = 0; i < s_propCacheCount; ++i)
	{
		const PropCacheEntry& e = s_propCache[i];
		if (e.cls == cls && (e.name == propName || std::strcmp(e.name, propName) == 0))
			return e.offset;
	}
	unsigned offset = ResolveSendPropRecursive(cls->m_pTable, propName, 0u);
	if (offset == 0u)
		UTIL_FindSendPropInfo(cls, propName, &offset);
	if (s_propCacheCount < kPropCacheCapacity)
	{
		PropCacheEntry& slot = s_propCache[s_propCacheCount++];
		slot.cls = cls;
		slot.name = propName;
		slot.offset = offset;
		slot.valid = true;
	}
	return offset;
}

void* EmpiresFindEntityPropPtr(edict_t* edict, const char* propName, unsigned trustedFallbackOffset)
{
	if (edict == nullptr || edict->IsFree() || edict->GetUnknown() == nullptr)
		return nullptr;
	CBaseEntity* base = edict->GetUnknown()->GetBaseEntity();
	if (base == nullptr)
		return nullptr;
	unsigned offset = 0u;
	if (edict->GetNetworkable() != nullptr)
		offset = EmpiresFindSendPropOffset(edict->GetNetworkable()->GetServerClass(), propName);
	if (offset == 0u && trustedFallbackOffset != 0u && EmpiresBinaryOffsetsTrusted())
		offset = trustedFallbackOffset;
	if (offset == 0u)
		return nullptr;
	return reinterpret_cast<char*>(base) + offset;
}

const void* EmpiresFindEntityPropPtr(const edict_t* edict, const char* propName, unsigned trustedFallbackOffset)
{
	return EmpiresFindEntityPropPtr(const_cast<edict_t*>(edict), propName, trustedFallbackOffset);
}

bool EmpiresIsSpawnPointEnabled(CBaseEntity* entity)
{
	if (entity == nullptr)
		return false;
	if (servertools != nullptr)
	{
		char raw[16] = {};
		if (servertools->GetKeyValue(entity, "spawnEnabled", raw, sizeof(raw)) && raw[0] != '\0')
			return std::atoi(raw) != 0;
	}
	if (EmpiresBinaryOffsetsTrusted())
		return *(reinterpret_cast<const unsigned char*>(entity) + 0x354) != 0;
	return true;
}

bool EmpiresBinaryOffsetsTrusted()
{
#ifdef __linux__
	static int s_state = -1; // -1 unchecked, 0 untrusted, 1 trusted
	static bool s_warned = false;
	if (s_state < 0)
	{
		unsigned int size = 0, crc = 0;
		bool known = false;
		if (engine != nullptr)
		{
			char gameDir[512];
			engine->GetGameDir(gameDir, sizeof(gameDir));
			char path[600];
			snprintf(path, sizeof(path), "%s/bin/server_srv.so", gameDir);
			if (ReadFileCrc(path, size, crc))
			{
				for (const KnownBinary& k : kKnownBinaries)
					known = known || (k.size == size && k.crc == crc);
			}
			Msg("[RCBOT2] empires binary size=%u crc=%08x trusted=%d\n", size, crc, known ? 1 : 0);
			s_state = known ? 1 : 0;
		}
		else
			return false; // engine not up yet; check again later
	}
	if (s_state == 1)
		return true;
	if (rcbot_empires_force_offsets.GetInt() != 0)
	{
		if (!s_warned)
		{
			s_warned = true;
			Msg("[RCBOT2] WARNING: unknown game binary, rcbot_empires_force_offsets 1 uses the fixed offsets anyway\n");
		}
		return true;
	}
	if (!s_warned)
	{
		s_warned = true;
		Msg("[RCBOT2] WARNING: unknown game binary, Linux-only offset features are OFF: revive skill/ragdoll origin, "
			"EngiBot ledger spending, direct wages transfer, engineer rank-skill readout, native placement (geometric fallback active). "
			"Portable SendProp features (team resources, research, refinery points, vehicle armor, spawn enabled, turret restrict) stay ON. "
			"Set rcbot_empires_force_offsets 1 only on a matching Linux server.\n");
	}
	return false;
#else
	static bool s_logged = false;
	static bool s_warned = false;
	static bool s_ignoredForceWarned = false;
	if (!s_logged)
	{
		if (engine == nullptr)
			return false; // engine not up yet; check again later
		s_logged = true;
		Msg("[RCBOT2] empires binary size=0 crc=00000000 trusted=0\n");
	}
	if (rcbot_empires_force_offsets.GetInt() != 0)
	{
		if (!s_ignoredForceWarned)
		{
			s_ignoredForceWarned = true;
			Msg("[RCBOT2] WARNING: rcbot_empires_force_offsets 1 is ignored on non-Linux servers; "
				"Linux-only offset features stay OFF while portable SendProp features stay ON.\n");
		}
		return false;
	}
	if (!s_warned)
	{
		s_warned = true;
		Msg("[RCBOT2] WARNING: non-Linux game binary, Linux-only offset features are OFF: revive skill/ragdoll origin, "
			"EngiBot ledger spending, direct wages transfer, engineer rank-skill readout, native placement (geometric fallback active). "
			"Portable SendProp features (team resources, research, refinery points, vehicle armor, spawn enabled, turret restrict) stay ON.\n");
	}
	return false;
#endif
}

int EmpiresForgetBotRoundStats()
{
	if (!EmpiresBinaryOffsetsTrusted() || servertools == nullptr)
		return -1;

	char* params = nullptr;
	for (CBaseEntity* pEntity = servertools->FirstEntity(); pEntity != nullptr && params == nullptr;
		pEntity = servertools->NextEntity(pEntity))
	{
		IServerUnknown* unknown = reinterpret_cast<IServerUnknown*>(pEntity);
		IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* edict = net != nullptr ? net->GetEdict() : nullptr;
		if (edict != nullptr && !edict->IsFree() && edict->GetClassName() != nullptr &&
			std::strcmp(edict->GetClassName(), "emp_info_params") == 0)
			params = reinterpret_cast<char*>(pEntity);
	}
	if (params == nullptr)
		return -1;

	// CEmpParams +0x33bc: round stats; +0x0 record pointer array, +0xc count (0x645682..0x6456cc).
	// Record: +0x3c team, +0x40 network ID string.
	char* stats = *reinterpret_cast<char**>(params + 0x33bc);
	if (stats == nullptr)
		return 0;
	char** records = *reinterpret_cast<char***>(stats);
	const int count = *reinterpret_cast<int*>(stats + 0xc);
	if (records == nullptr || count <= 0 || count > 4096)
		return 0;
	int renamed = 0;
	for (int i = 0; i < count; ++i)
	{
		char* id = records[i] != nullptr ? records[i] + 0x40 : nullptr;
		if (id != nullptr && std::strcmp(id, "BOT") == 0)
		{
			id[0] = '#'; // "#OT" never matches a network ID
			++renamed;
		}
	}
	return renamed;
}
