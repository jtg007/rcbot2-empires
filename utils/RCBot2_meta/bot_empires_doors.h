// Pure-C++ helpers for Empires map doors, buttons, vehicle clips, and buildable
// engineer map brushes (SDK-free so they can be unit-tested offline).
#ifndef __BOT_EMPIRES_DOORS_H__
#define __BOT_EMPIRES_DOORS_H__

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace EmpiresDoors
{
struct MapOutput
{
	std::string target;
	std::string input;
};

struct MapEntity
{
	std::string classname;
	std::string targetname;
	std::string model;
	std::string filterteam;
	std::string negated;
	std::string startDisabled;
	int spawnFlags = 0;
	bool hasOrigin = false;
	float origin[3] = {0.0f, 0.0f, 0.0f};
	std::vector<std::pair<std::string, MapOutput>> outputs;
};

struct TriggerBrokenBreakable
{
	std::string targetName;
	std::string model;
	bool hasOrigin = false;
	float origin[3] = {0.0f, 0.0f, 0.0f};
};

struct DoorButtonLink
{
	std::string buttonName;
	std::string doorName;
	int team = 0; // 0 = any team, 2 = NF, 3 = BE
	bool hasOrigin = false;
	float origin[3] = {0.0f, 0.0f, 0.0f};
	// True when the button closes the door again on release (OnOut -> Close),
	// e.g. emp_crossroads 15-second timed base gates. Bots must not proactively
	// walk over and press timed gates that shut again right afterwards.
	bool timed = false;
};

// "OnPressed" "door1,Toggle,,0,-1" (older maps separate with ESC 0x1b).
inline MapOutput ParseOutput(const std::string& value)
{
	MapOutput out;
	const char sep = value.find('\x1b') != std::string::npos ? '\x1b' : ',';
	const std::size_t a = value.find(sep);
	out.target = value.substr(0, a);
	if (a != std::string::npos)
	{
		const std::size_t b = value.find(sep, a + 1);
		out.input = value.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
	}
	return out;
}

inline bool ParseOriginString(const std::string& value, float out[3])
{
	const char* p = value.c_str();
	char* end = nullptr;
	for (int i = 0; i < 3; ++i)
	{
		out[i] = static_cast<float>(std::strtod(p, &end));
		if (end == p)
			return false;
		p = end;
	}
	return true;
}

inline bool EqualsIgnoreCaseAscii(const std::string& a, const char* b)
{
	if (b == nullptr)
		return false;
	std::size_t i = 0;
	for (; i < a.size() && b[i] != '\0'; ++i)
	{
		const unsigned char ca = static_cast<unsigned char>(a[i]);
		const unsigned char cb = static_cast<unsigned char>(b[i]);
		const int la = (ca >= 'A' && ca <= 'Z') ? (ca + ('a' - 'A')) : ca;
		const int lb = (cb >= 'A' && cb <= 'Z') ? (cb + ('a' - 'A')) : cb;
		if (la != lb)
			return false;
	}
	return i == a.size() && b[i] == '\0';
}

inline std::vector<MapEntity> ParseMapEntities(const char* text)
{
	std::vector<MapEntity> entities;
	if (text == nullptr)
		return entities;
	MapEntity current;
	bool inside = false;
	std::vector<std::string> tokens;
	for (const char* p = text; *p != '\0'; ++p)
	{
		if (*p == '{')
		{
			current = MapEntity();
			tokens.clear();
			inside = true;
		}
		else if (*p == '}' && inside)
		{
			for (std::size_t i = 0; i + 1 < tokens.size(); i += 2)
			{
				const std::string& key = tokens[i];
				const std::string& value = tokens[i + 1];
				if (EqualsIgnoreCaseAscii(key, "classname"))
					current.classname = value;
				else if (EqualsIgnoreCaseAscii(key, "targetname"))
					current.targetname = value;
				else if (EqualsIgnoreCaseAscii(key, "model"))
					current.model = value;
				else if (EqualsIgnoreCaseAscii(key, "filterteam"))
					current.filterteam = value;
				else if (EqualsIgnoreCaseAscii(key, "Negated"))
					current.negated = value;
				else if (EqualsIgnoreCaseAscii(key, "StartDisabled"))
					current.startDisabled = value;
				else if (EqualsIgnoreCaseAscii(key, "spawnflags"))
					current.spawnFlags = std::atoi(value.c_str());
				else if (EqualsIgnoreCaseAscii(key, "origin"))
					current.hasOrigin = ParseOriginString(value, current.origin);
				else if (key.size() > 2 &&
					(key[0] == 'O' || key[0] == 'o') &&
					(key[1] == 'n' || key[1] == 'N'))
					current.outputs.emplace_back(key, ParseOutput(value));
			}
			entities.push_back(current);
			inside = false;
		}
		else if (*p == '"' && inside)
		{
			const char* end = std::strchr(p + 1, '"');
			if (end == nullptr)
				break;
			tokens.emplace_back(p + 1, end);
			p = end;
		}
	}
	return entities;
}

// Source Engine CBaseDoor spawnflags (hl2sdk doors.h, verified in server_srv.so CBaseDoor::Use @ 0x5f74c0).
constexpr int kDoorSpawnFlagStartOpen = 1;
constexpr int kDoorSpawnFlagUseOpens = 256;      // SF_DOOR_PUSE
constexpr int kDoorSpawnFlagTouchOpens = 1024;   // SF_DOOR_PTOUCH
constexpr int kDoorSpawnFlagIgnoreUse = 32768;   // SF_DOOR_IGNORE_USE

inline bool FuncDoorOpensOnUse(int spawnFlags, bool locked)
{
	return !locked &&
		(spawnFlags & kDoorSpawnFlagUseOpens) != 0 &&
		(spawnFlags & kDoorSpawnFlagIgnoreUse) == 0;
}

inline bool FuncDoorOpensOnTouch(int spawnFlags, bool locked)
{
	return !locked && (spawnFlags & kDoorSpawnFlagTouchOpens) != 0;
}

inline bool IsWalkTriggerBreakOutputKey(const std::string& key)
{
	return EqualsIgnoreCaseAscii(key, "OnTrigger") ||
		EqualsIgnoreCaseAscii(key, "OnStartTouch") ||
		EqualsIgnoreCaseAscii(key, "OnStartTouchAll") ||
		EqualsIgnoreCaseAscii(key, "OnTouching") ||
		EqualsIgnoreCaseAscii(key, "OnEndTouch");
}

inline bool BreaksBrushInput(const std::string& input)
{
	return EqualsIgnoreCaseAscii(input, "Break") ||
		EqualsIgnoreCaseAscii(input, "InputBreak") ||
		EqualsIgnoreCaseAscii(input, "Kill");
}

// Collect func_breakable / func_breakable_surf brushes (including health=0 / SF_BREAK_TRIGGER_ONLY)
// that are shattered automatically when a player walks through an enabled trigger_once / trigger_multiple
// (e.g. emp_boohouse_b1 reveal_eyes_break across the main NF -> house entrance), while excluding
// secret breakables triggered only by func_button or disabled triggers (e.g. secret_fake_painting).
inline std::vector<TriggerBrokenBreakable> ParseTriggerBrokenBreakables(const char* entitiesText)
{
	std::vector<TriggerBrokenBreakable> result;
	const std::vector<MapEntity> entities = ParseMapEntities(entitiesText);
	std::vector<std::string> brokenNames;
	for (const MapEntity& ent : entities)
	{
		if (!EqualsIgnoreCaseAscii(ent.classname, "trigger_once") &&
			!EqualsIgnoreCaseAscii(ent.classname, "trigger_multiple"))
			continue;
		if (!ent.startDisabled.empty() && std::atoi(ent.startDisabled.c_str()) != 0)
			continue;
		for (const auto& out : ent.outputs)
		{
			if (!IsWalkTriggerBreakOutputKey(out.first) || !BreaksBrushInput(out.second.input) ||
				out.second.target.empty())
				continue;
			if (std::find(brokenNames.begin(), brokenNames.end(), out.second.target) == brokenNames.end())
				brokenNames.push_back(out.second.target);
		}
	}
	if (brokenNames.empty())
		return result;

	for (const MapEntity& ent : entities)
	{
		if (!EqualsIgnoreCaseAscii(ent.classname, "func_breakable") &&
			!EqualsIgnoreCaseAscii(ent.classname, "func_breakable_surf"))
			continue;
		if (ent.targetname.empty())
			continue;
		if (std::find(brokenNames.begin(), brokenNames.end(), ent.targetname) == brokenNames.end())
			continue;
		TriggerBrokenBreakable entry;
		entry.targetName = ent.targetname;
		entry.model = ent.model;
		entry.hasOrigin = ent.hasOrigin;
		entry.origin[0] = ent.origin[0];
		entry.origin[1] = ent.origin[1];
		entry.origin[2] = ent.origin[2];
		result.push_back(entry);
	}
	return result;
}

inline bool OpensDoorInput(const std::string& input)
{
	return input == "Toggle" || input == "Open";
}

inline bool ButtonClosesDoorOnOut(const MapEntity& button, const std::string& doorName)
{
	for (const auto& output : button.outputs)
		if (output.first == "OnOut" && output.second.target == doorName && output.second.input == "Close")
			return true;
	return false;
}

inline std::vector<DoorButtonLink> ParseDoorButtonLinks(const char* entitiesText)
{
	std::vector<DoorButtonLink> links;
	const std::vector<MapEntity> entities = ParseMapEntities(entitiesText);
	auto addLink = [&](const MapEntity& button, const std::string& doorName, int team) {
		if (doorName.empty())
			return;
		DoorButtonLink link;
		link.buttonName = button.targetname;
		link.doorName = doorName;
		link.team = team;
		link.hasOrigin = button.hasOrigin;
		link.origin[0] = button.origin[0];
		link.origin[1] = button.origin[1];
		link.origin[2] = button.origin[2];
		link.timed = ButtonClosesDoorOnOut(button, doorName);
		links.push_back(link);
	};
	for (const MapEntity& button : entities)
	{
		if (button.classname != "func_button")
			continue;
		if (button.targetname.empty() && !button.hasOrigin)
			continue;
		for (const auto& output : button.outputs)
		{
			const bool pressOutput = output.first == "OnPressed" || output.first == "OnIn";
			if (!pressOutput)
				continue;
			if (OpensDoorInput(output.second.input))
			{
				addLink(button, output.second.target, 0);
				continue;
			}
			if (output.second.input != "TestActivator")
				continue;
			// Team filter: OnPass runs for the filter team (or every other team if negated).
			for (const MapEntity& filter : entities)
			{
				if (filter.classname != "filter_activator_team" || filter.targetname != output.second.target)
					continue;
				const int filterTeam = std::atoi(filter.filterteam.c_str());
				if (filterTeam < 2 || filterTeam > 3)
					continue;
				const int team = std::atoi(filter.negated.c_str()) != 0 ? 5 - filterTeam : filterTeam;
				for (const auto& pass : filter.outputs)
					if (pass.first == "OnPass" && OpensDoorInput(pass.second.input))
						addLink(button, pass.second.target, team);
			}
		}
	}
	return links;
}

// Directional func_vehicleclip check: a gentle upward ramp face (e.g. built
// Crossroads one-way exit ramps, normal.z ~ 0.97) is drivable in the exit
// direction, while vertical walls (entry face or Mvalley dam clips, normal.z ~ 0)
// block vehicles.
inline bool VehicleClipHitBlocks(bool didHit, bool startSolid, bool allSolid, float normalZ)
{
	if (allSolid)
		return true;
	if (!didHit || startSolid)
		return false;
	return normalZ < 0.8f;
}

// Directional built emp_eng_map_brush check for infantry edges: gentle upward
// ramps and walkable bridges (normal.z >= 0.7) stay open; steep vertical faces
// (such as the 60-HU outer wall of a built Crossroads gate ramp) block entry.
inline bool BrushStepHitBlocks(bool didHit, bool startSolid, bool allSolid, float normalZ)
{
	if (allSolid)
		return true;
	if (!didHit || startSolid)
		return false;
	return normalZ < 0.7f;
}

// True when a navmesh area overlapping an UNBUILT emp_eng_map_brush has no
// real solid floor within maxGap (40 HU = navmesh max climb) underneath it —
// e.g. emp_mvalley unbuilt dam ramps or as_escort/emp_isle unbuilt bridges.
// Flat ground under an unbuilt Crossroads gate ramp stays supported (false).
inline bool UnbuiltBrushAreaUnsupported(float areaZ, bool groundHit, bool startSolid, float groundZ,
	float maxGap = 40.0f)
{
	if (startSolid)
		return false;
	if (!groundHit)
		return true;
	return (areaZ - groundZ) > maxGap;
}

// Outgoing escape links from an unsupported unbuilt-brush area stay open only
// when the destination lies near or below the real ground under that area.
inline bool UnbuiltBrushExitAllowed(bool groundHit, float groundZ, float destZ, float maxClimb = 40.0f)
{
	return groundHit && destZ <= groundZ + maxClimb;
}
} // namespace EmpiresDoors

#endif
