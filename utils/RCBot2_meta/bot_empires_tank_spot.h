#pragma once

// SDK-free Human Tank/Vehicle Spotting table & Grenadier priority contract (Etappe F1, Commit 3).
//
// Verified against Empires server_srv.so:
//   - Human spotting sends `emp_menu_command 19 <loc> <ent_index>` (and squad attack
//     target `emp_menu_command 16|18 <loc> <ent_index>`) handled in
//     CEmpPlayer::ClientCommand (0x66d200).
//   - If arg(3) == 0 or omitted, server traces from eye along view angles up to
//     10000 HU with mask 0x4600400b (MASK_SHOT | CONTENTS_GRATE).
//   - CEmpTank::SpottedByPlayer(CEmpPlayer*, false) (0x696de0) sets
//     DT_EmpTank::m_VisibilityState = 3 (6.0 s; Scout binoculars 60.0 s).
//   - Carcass quirk in server_srv.so (0x66d343): menuId 19 still dispatches on
//     !IsAlive() vehicles, so runtime MUST verify EmpiresVehicleAlive()
//     (DT_EmpTank::m_flTotalHealth > 0) before recording or retaining a spot.
//   - Vehicle classnames: emp_vehicle, prop_vehicle_jeep, emp_nf_commander,
//     emp_imp_commander.
//
// Fire-line & ActionOwner contract:
//   - RPG fire-line MUST be verified with projectile mask 0x42c0608b (blocks
//     CONTENTS_GRATE & walls, matching bot_empires_fire_line.h).
//   - Mortar engagement MUST verify usable timescale, valid ballistic arc, and
//     friendly splash clearance >= 300 HU.
//   - Immediate lethal close infantry threat (< 400 HU with clear LOS) or critical
//     survival cover retains self-defense priority.
//   - Execution uses existing EmpiresActionOwner paths (MORTAR_OR_GUIDED_RPG /
//     SKIRMISH_COMBAT) with zero new loose flags on CBotEmpires.

#include <cmath>

namespace EmpiresTankSpot
{
constexpr int kMaxTeamSpots = 8;
constexpr float kSpotTtlSec = 20.0f;
constexpr float kGrenadierEngageRange = 3400.0f;
constexpr float kRpgMinRange = 240.0f;
constexpr float kRpgDirectMaxRange = 2600.0f;
constexpr float kRpgAdvanceMaxRange = 3400.0f;
constexpr float kMortarMinRange = 450.0f;
constexpr float kMortarMaxRange = 3400.0f;
constexpr float kMortarFriendlySafeDist = 300.0f;
constexpr float kCloseThreatSelfDefenseDist = 400.0f;
constexpr float kSpottedVehicleEnemyFactorBonus = 3200.0f;

struct SpottedVehicleEntry
{
	bool active = false;
	int entIndex = 0;          // vehicle edict index (> maxClients)
	int serial = 0;            // edict->m_NetworkSerialNumber (recycled-index guard)
	int enemyTeam = 0;         // 2=NF, 3=BE
	int spotterUserId = 0;
	float spottedAt = 0.0f;
	float expiresAt = 0.0f;
	float lastX = 0.0f;
	float lastY = 0.0f;
	float lastZ = 0.0f;
	bool isCommandVehicle = false;
};

struct HumanSpottedVehicleTable
{
	SpottedVehicleEntry slots[kMaxTeamSpots];

	void Clear()
	{
		for (int i = 0; i < kMaxTeamSpots; ++i)
			slots[i] = SpottedVehicleEntry();
	}

	void PruneExpired(float now)
	{
		for (int i = 0; i < kMaxTeamSpots; ++i)
		{
			SpottedVehicleEntry& s = slots[i];
			if (!s.active)
				continue;
			if (now > s.expiresAt || now < s.spottedAt)
				s = SpottedVehicleEntry();
		}
	}

	bool RecordSpot(
		int entIndex,
		int serial,
		int enemyTeam,
		int spotterUserId,
		float x,
		float y,
		float z,
		bool isCV,
		float now,
		float ttlSec = kSpotTtlSec)
	{
		if (entIndex <= 0 || (enemyTeam != 2 && enemyTeam != 3) || ttlSec <= 0.0f)
			return false;

		PruneExpired(now);

		int targetSlot = -1;
		int emptySlot = -1;
		int oldestSlot = 0;
		float oldestAt = 1.0e30f;

		for (int i = 0; i < kMaxTeamSpots; ++i)
		{
			const SpottedVehicleEntry& s = slots[i];
			if (s.active && s.entIndex == entIndex)
			{
				targetSlot = i;
				break;
			}
			if (!s.active && emptySlot < 0)
				emptySlot = i;
			if (s.active && s.spottedAt < oldestAt)
			{
				oldestAt = s.spottedAt;
				oldestSlot = i;
			}
		}

		if (targetSlot < 0)
			targetSlot = (emptySlot >= 0) ? emptySlot : oldestSlot;

		SpottedVehicleEntry& out = slots[targetSlot];
		out.active = true;
		out.entIndex = entIndex;
		out.serial = serial;
		out.enemyTeam = enemyTeam;
		out.spotterUserId = spotterUserId;
		out.spottedAt = now;
		out.expiresAt = now + ttlSec;
		out.lastX = x;
		out.lastY = y;
		out.lastZ = z;
		out.isCommandVehicle = isCV;
		return true;
	}

	void InvalidateVehicle(int entIndex, int serial = -1)
	{
		if (entIndex <= 0)
			return;
		for (int i = 0; i < kMaxTeamSpots; ++i)
		{
			SpottedVehicleEntry& s = slots[i];
			if (!s.active || s.entIndex != entIndex)
				continue;
			if (serial >= 0 && s.serial != serial)
				continue;
			s = SpottedVehicleEntry();
		}
	}

	// Synchronizes live entity state for a tracked vehicle; immediately clears the
	// slot if the vehicle was destroyed, recycled to a new serial, or changed team.
	void SyncLiveState(
		int entIndex,
		int liveSerial,
		bool alive,
		int liveTeam,
		float x,
		float y,
		float z,
		float now)
	{
		if (entIndex <= 0)
			return;
		for (int i = 0; i < kMaxTeamSpots; ++i)
		{
			SpottedVehicleEntry& s = slots[i];
			if (!s.active || s.entIndex != entIndex)
				continue;
			if (!alive || s.serial != liveSerial || liveTeam != s.enemyTeam ||
				now > s.expiresAt || now < s.spottedAt)
			{
				s = SpottedVehicleEntry();
				continue;
			}
			s.lastX = x;
			s.lastY = y;
			s.lastZ = z;
		}
	}

	const SpottedVehicleEntry* Find(int entIndex, int serial, float now) const
	{
		if (entIndex <= 0)
			return nullptr;
		for (int i = 0; i < kMaxTeamSpots; ++i)
		{
			const SpottedVehicleEntry& s = slots[i];
			if (!s.active || s.entIndex != entIndex)
				continue;
			if (serial >= 0 && s.serial != serial)
				continue;
			if (now > s.expiresAt || now < s.spottedAt)
				continue;
			return &s;
		}
		return nullptr;
	}

	bool IsSpotted(int entIndex, int serial, float now) const
	{
		return Find(entIndex, serial, now) != nullptr;
	}

	int ActiveCount(float now) const
	{
		int n = 0;
		for (int i = 0; i < kMaxTeamSpots; ++i)
		{
			const SpottedVehicleEntry& s = slots[i];
			if (s.active && now <= s.expiresAt && now >= s.spottedAt)
				++n;
		}
		return n;
	}
};

enum class SpottedAction : int
{
	None = 0,
	SelfDefense,   // Close lethal infantry threat (< 400 HU with LOS) or critical cover
	FireRpg,       // Clear projectile fire-line (CONTENTS_GRATE/wall checked) + RPG ammo
	FireMortar,    // RPG empty or blocked/long-range + safe mortar arc & ammo
	AdvanceForRpg  // RPG has ammo, vehicle in engage radius without direct line or safe mortar
};

struct GrenadierDecisionInput
{
	bool isGrenadier = false;
	bool aliveOnFoot = false;
	bool featureEnabled = true;
	bool higherOwnerBlocks = false;      // CV entry, vehicle, Lawliet, barracks repair, etc.
	bool strictHumanOrderBlocks = false; // Human Move/Guard order (not Attack-Target on this vehicle)
	bool inCriticalSurvivalCover = false;
	bool hasCloseInfantryThreat = false; // Visible enemy infantry on foot with clear LOS
	float closeThreatDist = 1.0e9f;

	bool hasSpottedVehicle = false;
	float vehicleDist = 1.0e9f;
	int rpgAmmo = 0;
	bool rpgFireLineClear = false;       // Must use kMaskEmpiresProjectile (0x42c0608b, blocks grate/walls)
	int mortarAmmo = 0;
	bool mortarUsable = false;           // !empiresMortarUnusable()
	bool mortarArcClear = false;         // Verified ballistic arc
	float nearestFriendlyToImpact = 1.0e9f;
	bool canAdvanceForLine = false;
};

struct GrenadierDecisionResult
{
	SpottedAction action = SpottedAction::None;
	const char* reason = "none";
};

inline GrenadierDecisionResult DecideGrenadierSpottedVehicleAction(const GrenadierDecisionInput& in)
{
	GrenadierDecisionResult res;
	if (!in.featureEnabled || !in.isGrenadier || !in.aliveOnFoot || !in.hasSpottedVehicle)
	{
		res.reason = "ineligible";
		return res;
	}
	if (in.higherOwnerBlocks)
	{
		res.reason = "higher-owner";
		return res;
	}
	if (in.strictHumanOrderBlocks)
	{
		res.reason = "human-order";
		return res;
	}
	if (in.vehicleDist > kGrenadierEngageRange)
	{
		res.reason = "out-of-range";
		return res;
	}

	// Survival protection: never ignore an immediate lethal close infantry threat
	// (< 400 HU with clear LOS) or critical survival cover retreat.
	if (in.hasCloseInfantryThreat && in.closeThreatDist < kCloseThreatSelfDefenseDist)
	{
		res.action = SpottedAction::SelfDefense;
		res.reason = "close-threat";
		return res;
	}
	if (in.inCriticalSurvivalCover)
	{
		res.action = SpottedAction::SelfDefense;
		res.reason = "survival-cover";
		return res;
	}

	const bool rpgReady = in.rpgAmmo > 0 &&
		in.rpgFireLineClear &&
		in.vehicleDist >= kRpgMinRange &&
		in.vehicleDist <= kRpgDirectMaxRange;

	const bool mortarReady = in.mortarAmmo > 0 &&
		in.mortarUsable &&
		in.mortarArcClear &&
		in.vehicleDist >= kMortarMinRange &&
		in.vehicleDist <= kMortarMaxRange &&
		in.nearestFriendlyToImpact >= kMortarFriendlySafeDist;

	// 1. Prefer RPG when clear projectile fire-line exists (never into grates/walls).
	if (rpgReady)
	{
		res.action = SpottedAction::FireRpg;
		res.reason = "rpg-clear-line";
		return res;
	}

	// 2. Use Mortar when RPG is empty OR when RPG line is occluded/long-range and
	//    a safe mortar firing arc exists.
	if (mortarReady)
	{
		res.action = SpottedAction::FireMortar;
		res.reason = (in.rpgAmmo <= 0) ? "mortar-rpg-empty" : "mortar-safe-arc";
		return res;
	}

	// 3. Otherwise, if RPG still has ammo and advancing is permitted, advance toward
	//    the spotted vehicle to open a clear RPG fire-line.
	if (in.rpgAmmo > 0 && in.canAdvanceForLine &&
		in.vehicleDist > kRpgMinRange && in.vehicleDist <= kRpgAdvanceMaxRange)
	{
		res.action = SpottedAction::AdvanceForRpg;
		res.reason = "advance-for-rpg-line";
		return res;
	}

	res.reason = "no-weapon-or-line";
	return res;
}

// Priority boost for CBotEmpires::getEnemyFactor() when a Grenadier scores a visible
// enemy player seated inside an active human-spotted vehicle.
inline float SpottedVehicleEnemyFactorBonus(
	bool isGrenadier,
	bool vehicleHumanSpotted,
	bool hasCloseInfantryThreat,
	float closeThreatDist)
{
	if (!isGrenadier || !vehicleHumanSpotted)
		return 0.0f;
	if (hasCloseInfantryThreat && closeThreatDist < kCloseThreatSelfDefenseDist)
		return 0.0f;
	return -kSpottedVehicleEnemyFactorBonus;
}

// Ranking helper for choosing among multiple actionable human-spotted vehicles:
// FireRpg (3) > FireMortar (2) > AdvanceForRpg (1) > None/SelfDefense (0).
inline int SpottedActionPriorityRank(SpottedAction action)
{
	switch (action)
	{
	case SpottedAction::FireRpg:       return 3;
	case SpottedAction::FireMortar:    return 2;
	case SpottedAction::AdvanceForRpg: return 1;
	default:                           return 0;
	}
}

} // namespace EmpiresTankSpot
