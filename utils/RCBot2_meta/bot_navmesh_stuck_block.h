// How long a stuck bot may block the mesh link it hit (SDK-free, unit test:
// scripts/run_nav_stuck_block_tests.sh).
//
// A stuck on world geometry blocks the link for every bot until the map changes. Three stucks of a
// wedged BE engineer beside a prop hole on emp_crossroads (run 20261128-134309, area 30083 at
// (4068 12270)) blocked all three exits of the area it stood in, one by one; from then every route
// from there failed (195 no-path in 5 min, goal-roam, build, commander seat) and the bot stood for the
// rest of the match. The last open exit of the bot's own area is therefore blocked only for a while
// (rcbot_empires_nav_keep_last_exit), so the bot can try it again or another way later.
#ifndef BOT_NAVMESH_STUCK_BLOCK_H
#define BOT_NAVMESH_STUCK_BLOCK_H

#include <cstring>

namespace RCBotNavStuckBlock
{

constexpr float kLastExitBlockSeconds = 60.0f;

// requestedSeconds: 0 = until the map changes, > 0 = timed. otherOpenExits: links out of the area
// that are still open besides the one being blocked.
inline float StuckBlockSeconds(float requestedSeconds, int otherOpenExits, bool keepLastExit)
{
	if (!keepLastExit || requestedSeconds > 0.0f || otherOpenExits > 0)
		return requestedSeconds;
	return kLastExitBlockSeconds;
}

// After a last-exit block the bot usually stands on a small area whose only link runs into a wall
// (emp_crossroads (2006 9546), run 20261128-142753: area 22379, its one exit through a diagonal wall,
// re-blocked every 60 s). Escalate like a player: walk straight to another nearby area that still
// has open exits; with no such spot, or after the third last-exit at the same spot, respawn.
enum class LastExitAction
{
	ESCAPE,  // stage 2: walk to the escape point
	RESPAWN, // stage 3: self-respawn (60 s cooldown)
	WAIT     // respawn wanted but on cooldown: keep the timed block only
};
constexpr int kLastExitRespawnCount = 3;     // last-exit triggers at one spot before respawning
constexpr float kLastExitSpotRadius = 48.0f; // same spot
constexpr float kLastExitSpotWindow = 180.0f; // seconds that count as the same episode

inline LastExitAction DecideLastExit(int countAtSpot, bool escapeFound, bool respawnAllowed)
{
	if (escapeFound && countAtSpot < kLastExitRespawnCount)
		return LastExitAction::ESCAPE;
	return respawnAllowed ? LastExitAction::RESPAWN : LastExitAction::WAIT;
}

// A bot on foot whose hull starts inside a vehicle at both trace heights is embedded in it, not
// blocked by it (palmbay 20261128-145417: NF engineer #8 280 s inside its own CV hull,
// navmesh-stuck-trace start_solid=1 hit=emp_nf_commander at lift 2 and 20, on_ground=1). No other
// stuck branch saw it: no block, no stall-escalate, the geometry respawn wants on_ground=0.
inline bool IsEmbeddingVehicleClass(const char* name)
{
	return name != nullptr && (std::strcmp(name, "emp_nf_commander") == 0 ||
		std::strcmp(name, "emp_imp_commander") == 0 || std::strcmp(name, "emp_vehicle") == 0);
}

inline bool IsVehicleEmbedded(bool lowStartSolidInVehicle, bool highStartSolidInVehicle, bool onFoot)
{
	return lowStartSolidInVehicle && highStartSolidInVehicle && onFoot;
}

enum class VehicleEmbeddedAction
{
	ESCAPE,  // stage 2: walk out along the vehicle axis
	RESPAWN, // stage 3: self-respawn (60 s cooldown)
	WAIT,    // respawn wanted but on cooldown
	NONE     // no way out found yet, keep counting
};
constexpr int kVehicleEmbeddedRespawnCount = 3;         // embedded stucks in one vehicle before respawning
constexpr float kVehicleEmbeddedEpisodeWindow = 30.0f;  // max seconds between stucks of one episode (~6 s apart)

inline VehicleEmbeddedAction DecideVehicleEmbedded(int countAtSpot, bool escapeFound, bool respawnAllowed)
{
	if (countAtSpot >= kVehicleEmbeddedRespawnCount)
		return respawnAllowed ? VehicleEmbeddedAction::RESPAWN : VehicleEmbeddedAction::WAIT;
	return escapeFound ? VehicleEmbeddedAction::ESCAPE : VehicleEmbeddedAction::NONE;
}

} // namespace RCBotNavStuckBlock

#endif // BOT_NAVMESH_STUCK_BLOCK_H
