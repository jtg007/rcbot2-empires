#ifndef RCBOT_EMPIRES_ANTI_VEHICLE_H
#define RCBOT_EMPIRES_ANTI_VEHICLE_H

// What a bot on foot does about an enemy vehicle it cannot hurt (feedback SpikeOP 2026-12-04): engineers set a wall
// between themselves and it or build an ML turret, everybody else goes behind cover instead of walking on in the open.
// Engine-free so it can be unit tested; runtime in bot_empires_anti_vehicle.cpp.

namespace EmpiresAntiVehicle
{
enum class Action { None, Cover, Wall, Turret };

struct Input
{
	bool manned = false;
	bool seesBot = false;      // clear line from the vehicle's gun to the bot
	bool gunOnBot = false;     // turret within 40 degrees of the bot
	float dist = 1.0e9f;
	float closing = 0.0f;      // speed toward the bot, HU/s
	bool canFight = false;     // rockets left, or a sticky grenade the grenade handler is about to use
	bool engineer = false;
	bool wallAllowed = false;  // cvar, pieces left, no wall here, pause over
	bool turretAllowed = false;// cvar, unlocked slot or a replaceable MG turret, own building near, no ML turret near, pause over
};

constexpr float kCoverAlways = 900.0f;   // seen by a manned vehicle this close: never stay in the open
constexpr float kCoverAimed = 1800.0f;   // its gun points here
constexpr float kWallMin = 350.0f;       // closer the click takes longer than the vehicle needs
constexpr float kWallMax = 1200.0f;
constexpr float kTurretMin = 700.0f;
constexpr float kTurretMax = 2800.0f;
constexpr float kTurretOpen = 1500.0f;   // in its sight only from this far

inline Action Decide(const Input& in)
{
	if (!in.manned)
		return Action::None;
	const bool exposed = in.seesBot && (in.dist < kCoverAlways || (in.gunOnBot && in.dist < kCoverAimed));
	if (in.engineer)
	{
		if (in.turretAllowed && in.dist >= kTurretMin && in.dist <= kTurretMax && (!in.seesBot || in.dist >= kTurretOpen))
			return Action::Turret;
		if (in.wallAllowed && in.seesBot && in.dist >= kWallMin && in.dist <= kWallMax && (in.gunOnBot || in.closing > 60.0f))
			return Action::Wall;
	}
	return exposed && !in.canFight ? Action::Cover : Action::None;
}

// Covers in a row: after kMaxCovers without the vehicle leaving, the bot goes on with its job for kCoverPause.
constexpr int kMaxCovers = 4;
constexpr float kCoverPause = 30.0f;
struct CoverBudget
{
	int count = 0;
	float last = -1.0e9f;
	float pausedUntil = -1.0e9f;

	// True when this cover may start; counts it.
	bool Take(const float now)
	{
		if (now < last) // new map
			*this = CoverBudget();
		if (now < pausedUntil)
			return false;
		if (now - last > 45.0f)
			count = 0;
		if (count >= kMaxCovers)
		{
			count = 0;
			pausedUntil = now + kCoverPause;
			return false;
		}
		last = now;
		++count;
		return true;
	}
};

// Grenadiers: rocket for vehicles, mortar for soldiers (both use the same rockets).
constexpr float kMortarSoldierMin = 450.0f; // blast radius 210
constexpr float kMortarSoldierMax = 1800.0f; // 7 of 13 hit below, 2 of 7 beyond (20-bot match 20261204-212432)
constexpr float kMortarFriendly = 300.0f;   // no teammate this close to the impact
constexpr int kRocketReserve = 2;           // kept for vehicles
inline bool MortarSoldierAllowed(const float dist, const int rockets, const float nearestFriendToImpact)
{
	return dist >= kMortarSoldierMin && dist <= kMortarSoldierMax && rockets > kRocketReserve &&
		nearestFriendToImpact > kMortarFriendly;
}

// Grenadiers wanted against `vehicles` known enemy vehicles in a team of `players`.
inline int WantedGrenadiers(const int players, const int vehicles)
{
	if (vehicles <= 0)
		return 1;
	int want = (players + 2) / 4;
	if (vehicles >= 3 && players / 3 > want)
		want = players / 3;
	if (vehicles >= 2 && players >= 4 && want < 2)
		want = 2;
	return want > 1 ? want : 1;
}
} // namespace EmpiresAntiVehicle

#endif
