// Pure-C++, SDK-free contract for vehicle flag capture & anti-runaway holding on
// vehicle-reachable emp_cap_point zones (e.g. emp_vehicletraining_2013, emp_arid, emp_dmz_b1).
// Verified against server_srv.so: CEmpPlayer::CanCapturePoints() returns 1 and
// CBasePlayer::GetInVehicle() keeps SOLID_BBOX without FSOLID_NOT_SOLID, so seated drivers
// and passengers trigger CEmpCapPoint::StartTouch and count toward playersRequired.
// Offline unit-tested via scripts/run_vehicle_flag_capture_tests.sh.
#ifndef BOT_EMPIRES_VEHICLE_FLAG_CAPTURE_H
#define BOT_EMPIRES_VEHICLE_FLAG_CAPTURE_H

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace EmpiresVehicleFlagCap
{
constexpr float kPi = 3.14159265f;

// Arrival & hold radii for in-zone flag capture.
// Tight approach radius (55 HU) guarantees the tank drives solidly inside 348..507 HU capture
// triggers instead of braking 250 HU short outside the brush.
constexpr float kInZoneApproachArriveRadius = 55.0f;
constexpr float kInZoneHoldArriveRadius = 180.0f;

// Multi-vehicle slot coordination & anti-ping-pong hysteresis.
constexpr float kClaimHoldSeconds = 3.5f;
constexpr float kClaimDistHysteresisHU = 350.0f;
// A combat tank goes onto the flag before an APC, but only when it is about as near (run 20261227-205229:
// an APC parked 45 s at 1490 HU from an open flag, both places held by tanks still crossing the map).
constexpr float kApcClaimHandicapHU = 3000.0f;
constexpr float kMinCapVehicleSpacingFloor = 210.0f;
constexpr float kMinCapVehicleSpacingPad = 24.0f;

// Unreachable flag cache (e.g. emp_coast bunker, emp_palmbay boats, emp_slaughtered towers).
constexpr float kUnreachableFlagCacheSeconds = 30.0f;

// Local stall escalation when a claimed capturer cannot reach its in-zone spot.
constexpr float kCapStallNoProgressSeconds = 18.0f;
constexpr float kCapProgressMinGainHU = 100.0f;
constexpr float kBadSpotRadiusHU = 180.0f;
constexpr float kFallbackOverwatchSeconds = 45.0f;
// The stall watch only judges the last leg. Straight-line distance says nothing about progress on a
// 20,000 HU route around hills (run 20261227-203928: tanks at full speed were sent to overwatch).
constexpr float kCapStallWatchRadiusHU = 2500.0f;

// Own flag under attack: neutralizing takes about 15 s and capturing 10 s more, so a tank farther
// away than this arrives after the flag is lost and only leaves its own front empty.
constexpr float kDefendFlagMaxDistHU = 12000.0f;
constexpr float kDefendFlagKeepDistHU = 14000.0f; // already on the way back: no flip at the limit
constexpr int kDefendFlagMaxVehicles = 2;
constexpr float kFrontAttackedBonusHU = 1500.0f;
constexpr float kFrontLastResortHU = 1.0e6f;

constexpr int kMaxCapSpotCandidates = 21;

// Nearby friendly on-foot capturer radius.
constexpr float kFootCapturerNearRadiusHU = 900.0f;
constexpr float kFootCapturerMaxDzHU = 260.0f;

constexpr int kMaxClaims = 32;
constexpr int kMaxUnreachable = 24;
constexpr int kMaxBadSpots = 4;

inline float Dist2DXY(float ax, float ay, float bx, float by)
{
	const float dx = ax - bx;
	const float dy = ay - by;
	return std::sqrt(dx * dx + dy * dy);
}

inline float MinCapSpotSpacing(float vehicleWidth)
{
	return (std::max)(kMinCapVehicleSpacingFloor, vehicleWidth + kMinCapVehicleSpacingPad);
}

// Mirrors CEmpCapPoint::BrushThink() (0x623351): clamps playersRequired to team player count.
// Returns 0 when explicitly disabled (playersRequired == 0 on tutorial flags).
inline int EffectivePlayersRequired(int rawRequired, bool requiredKnown, int teamPlayerCount)
{
	if (requiredKnown && rawRequired == 0)
		return 0;
	const int req = (!requiredKnown || rawRequired < 1) ? 1 : rawRequired;
	if (teamPlayerCount > 0)
		return (std::max)(1, (std::min)(req, teamPlayerCount));
	return req;
}

// Physical vehicle capacity inside a capture brush of XY extent (sizeX, sizeY).
// Prevents 10+ Heavy Tanks from piling up into a 500x500 HU flag box at once.
inline int MaxVehiclesFittingInBrush(float sizeX, float sizeY, int deficit)
{
	const float minSpan = (std::min)(sizeX, sizeY);
	const float maxSpan = (std::max)(sizeX, sizeY);
	if (minSpan < 340.0f)
		return (maxSpan >= 620.0f || deficit >= 2) ? 2 : 1;
	if (minSpan < 720.0f)
		return 2;
	return 3;
}

// How many friendly vehicles should drive into the capture brush simultaneously while
// surplus vehicles hold the outer overwatch arc.
inline int ComputeDesiredVehicleCapturers(bool flagCapEnabled, bool cappable, bool attacked,
	bool arenaMode, int effectiveRequired, int friendlyFootNear, float brushSizeX, float brushSizeY)
{
	if (!flagCapEnabled || (!cappable && !attacked))
		return 0;
	if (cappable && effectiveRequired <= 0)
		return 0;
	const int safeFoot = friendlyFootNear > 0 ? friendlyFootNear : 0;
	if (!arenaMode)
	{
		if (cappable && safeFoot >= effectiveRequired)
			return 0;
		if (!cappable && attacked && safeFoot >= 1)
			return 0;
	}
	const int deficit = cappable ? (std::max)(1, effectiveRequired - safeFoot) : 1;
	const int geomCap = MaxVehiclesFittingInBrush(brushSizeX, brushSizeY, deficit);
	const int withMargin = (std::min)(deficit + 1, geomCap);
	return (std::min)(3, (std::max)(deficit, withMargin));
}

// Whether this vehicle should turn back for an own flag under attack.
inline bool IsFlagDefenceWorthwhile(float selfDistToFlag, int closerFriendlyClaims, bool alreadyDefending)
{
	if (closerFriendlyClaims >= kDefendFlagMaxVehicles)
		return false;
	return selfDistToFlag <= (alreadyDefending ? kDefendFlagKeepDistHU : kDefendFlagMaxDistHU);
}

// Lower is better. A pointless defence stays selectable, but only when no other front is open.
inline float FrontScore(float distFromOwnSide, bool attacked, bool defenceWorthwhile)
{
	if (!attacked)
		return distFromOwnSide;
	return defenceWorthwhile ? distFromOwnSide - kFrontAttackedBonusHU : distFromOwnSide + kFrontLastResortHU;
}

// Whether a vehicle may proactively initiate an in-zone capture approach.
// Standard Commander maps keep Spawn APCs in protected apc-cover-park; commanderless
// vehicle arenas (e.g. emp_vehicletraining_2013) allow APCs to capture as well.
inline bool IsVehicleEligibleToInitiateCapture(bool flagCapEnabled, bool isCommanderCv,
	bool isBillNye, bool isSpawnApc, bool arenaMode, bool retreating)
{
	if (!flagCapEnabled || isCommanderCv || isBillNye || retreating)
		return false;
	if (isSpawnApc && !arenaMode)
		return false;
	return true;
}

// Vehicle arena, bot on foot (e.g. spawned at an APC): the open flag next to it comes before the long walk
// to the factory. Run 20261227-205229: two bots got out on flag 119 (2 players needed) and walked off to the
// factory 24,000 HU away while their APC waited there alone for 65 s.
constexpr float kFootFirstFlagDistHU = 2500.0f;
constexpr float kFootFirstMinFactoryDistHU = 6000.0f;
constexpr float kFootFirstMaxSeconds = 75.0f;

struct FootFirstWatch
{
	int flagEnt = -1;
	float since = 0.0f;

	// flagEnt <= 0: no open flag. True while the bot should capture on foot instead of walking to the factory.
	bool Update(const int nearFlagEnt, const float flagDist, const float factoryDist, const float now)
	{
		if (nearFlagEnt <= 0 || flagDist > kFootFirstFlagDistHU || factoryDist < kFootFirstMinFactoryDistHU)
			return false;
		if (nearFlagEnt != flagEnt || now < since || now - since > 4.0f * kFootFirstMaxSeconds)
		{
			flagEnt = nearFlagEnt;
			since = now;
		}
		return now - since <= kFootFirstMaxSeconds;
	}
};

// Anti-runaway / pushed-onto-flag rule: ANY non-retreating friendly vehicle whose driver is
// already inside an uncaptured or contested capture trigger holds inside the zone until
// capture finishes instead of driving back out to the 1200 HU standoff ring.
inline bool ShouldHoldCurrentPositionInsideFlag(bool flagCapEnabled, bool driverInsideBrush,
	bool cappable, bool attacked, bool isCommanderCv, bool isBillNye, bool retreating)
{
	return flagCapEnabled && driverInsideBrush && (cappable || attacked) &&
		!isCommanderCv && !isBillNye && !retreating;
}

// True for armed Empires vehicle chassis with a 360-degree rotatable turret (excludes Jeeps 0/8,
// hull-aimed Artillery 4/12, and Command Vehicles 6/14).
inline bool HasRotatableTurretForFlagHold(int chassis)
{
	return chassis != 0 && chassis != 8 &&
		chassis != 4 && chassis != 12 &&
		chassis != 6 && chassis != 14;
}

// Suppresses the 600 HU combat fight-move weave while parked inside a capture brush so a
// rotatable-turret tank keeps capturing uninterrupted while engaging enemies with its turret.
inline bool ShouldSuppressCombatWeaveWhileCapturingFlag(bool holdingInsideBrush, int chassis,
	bool pitchLimitDown, bool wantRunOver, bool retreating)
{
	return holdingInsideBrush && HasRotatableTurretForFlagHold(chassis) &&
		!pitchLimitDown && !wantRunOver && !retreating;
}

inline float ComputeBrushSeatInset(float sizeX, float sizeY)
{
	const float minSpan = (std::min)(sizeX, sizeY);
	return (std::max)(16.0f, (std::min)(68.0f, 0.20f * minSpan));
}

// Generates up to kMaxCapSpotCandidates deterministic 2D stand spots inside [minX..maxX, minY..maxY],
// inset from the edges so the seated driver reliably stays inside the trigger brush while
// flanking cleanly around a central emp_cap_model flagpole / cover prop.
// With two or more desired vehicles the centre comes last: a tank parked there is closer than
// MinCapSpotSpacing to every other spot of a 500 HU brush and locks the second capturer out
// (run 20261227-203928, flags that need two players).
inline int BuildInZoneCandidatePoints2D(float minX, float minY, float maxX, float maxY,
	float approachYawDeg, int desiredVehicles, float outXY[][2], int maxOut)
{
	if (outXY == nullptr || maxOut <= 0)
		return 0;
	const float sizeX = maxX - minX;
	const float sizeY = maxY - minY;
	if (!(sizeX > 0.0f) || !(sizeY > 0.0f))
		return 0;

	const float cx = 0.5f * (minX + maxX);
	const float cy = 0.5f * (minY + maxY);
	const float inset = ComputeBrushSeatInset(sizeX, sizeY);
	const float loX = minX + inset;
	const float hiX = maxX - inset;
	const float loY = minY + inset;
	const float hiY = maxY - inset;
	const float halfX = 0.5f * sizeX;
	const float halfY = 0.5f * sizeY;
	const float maxHalf = (std::max)(halfX, halfY);

	int count = 0;
	auto push = [&](float x, float y) {
		if (count >= maxOut)
			return;
		const float clampedX = (loX <= hiX) ? (std::max)(loX, (std::min)(hiX, x)) : cx;
		const float clampedY = (loY <= hiY) ? (std::max)(loY, (std::min)(hiY, y)) : cy;
		for (int i = 0; i < count; ++i)
		{
			if (Dist2DXY(outXY[i][0], outXY[i][1], clampedX, clampedY) < 35.0f)
				return;
		}
		outXY[count][0] = clampedX;
		outXY[count][1] = clampedY;
		++count;
	};

	// 1. A lone capturer takes the center (works when no solid central prop blocks the tank hull).
	if (desiredVehicles < 2)
		push(cx, cy);

	// 2. Inner ring (~115..135 HU) ordered left/right of approach so 2 tanks naturally flank
	// opposite sides of a central flagpole without overlapping.
	static const float kAngleOffsets[8] = {
		90.0f, -90.0f, 45.0f, -45.0f, 135.0f, -135.0f, 0.0f, 180.0f
	};
	const float innerR = (std::min)(130.0f, (std::max)(60.0f, (std::min)(halfX, halfY) - inset));
	const float outerR = (std::min)(185.0f, (std::max)(innerR, maxHalf - inset));
	const float rings[2] = { innerR, outerR };
	for (int r = 0; r < 2; ++r)
	{
		if (r == 1 && outerR <= innerR + 20.0f)
			break;
		const float radius = rings[r];
		for (int k = 0; k < 8; ++k)
		{
			const float rad = (approachYawDeg + kAngleOffsets[k]) * (kPi / 180.0f);
			push(cx + std::cos(rad) * radius, cy + std::sin(rad) * radius);
		}
	}
	// 3. Corners: the only spots far enough from a tank that already holds near the center.
	push(loX, loY);
	push(hiX, hiY);
	push(loX, hiY);
	push(hiX, loY);
	push(cx, cy);
	return count;
}

// Reject counters of one in-zone spot search (diagnostics: vehicle flag-cap-wait).
struct CapSpotRejects
{
	int bad = 0;
	int spacing = 0;
	int mesh = 0;
	int brush = 0;
	int occupied = 0;
	int path = 0;
	int budget = 0;
};

struct FlagCapClaim
{
	int team = -1;
	int flagEnt = -1;
	int vehicle = -1;
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float distToFlag = 0.0f;
	float claimedAt = 0.0f;
	float until = 0.0f;
	bool insideBrush = false;
	bool isApc = false;
};

struct UnreachableFlagEntry
{
	int team = -1;
	int flagEnt = -1;
	float until = 0.0f;
	std::uint64_t navEpoch = 0;
	int reporter = -1;     // vehicle whose route search failed
	bool teamWide = false; // no spot fits a tank, or a second vehicle failed as well
};

struct FlagCaptureSlotRegistry
{
	FlagCapClaim claims[kMaxClaims] = {};
	UnreachableFlagEntry unreachable[kMaxUnreachable] = {};

	void Clear()
	{
		for (int i = 0; i < kMaxClaims; ++i)
			claims[i] = FlagCapClaim();
		for (int i = 0; i < kMaxUnreachable; ++i)
			unreachable[i] = UnreachableFlagEntry();
	}

	void Release(int vehicle)
	{
		if (vehicle <= 0)
			return;
		for (int i = 0; i < kMaxClaims; ++i)
		{
			if (claims[i].vehicle == vehicle)
				claims[i] = FlagCapClaim();
		}
	}

	static bool IsLive(const FlagCapClaim& c, float now)
	{
		return c.vehicle > 0 && c.until > now && c.until <= now + 60.0f;
	}

	static bool ClaimOutranks(const FlagCapClaim& other, float otherEffDist,
		bool selfInsideBrush, bool selfIsApc, float selfEffDist, int selfVehicle)
	{
		if (other.insideBrush != selfInsideBrush)
			return other.insideBrush;
		otherEffDist += other.isApc ? kApcClaimHandicapHU : 0.0f;
		selfEffDist += selfIsApc ? kApcClaimHandicapHU : 0.0f;
		if (std::fabs(otherEffDist - selfEffDist) > 1.0f)
			return otherEffDist < selfEffDist;
		return other.vehicle < selfVehicle;
	}

	bool HasActiveClaim(int team, int flagEnt, int vehicle, float now) const
	{
		for (int i = 0; i < kMaxClaims; ++i)
		{
			const FlagCapClaim& c = claims[i];
			if (IsLive(c, now) && c.team == team && c.flagEnt == flagEnt && c.vehicle == vehicle)
				return true;
		}
		return false;
	}

	bool HasAnyLiveClaimForFlag(int team, int flagEnt, float now) const
	{
		for (int i = 0; i < kMaxClaims; ++i)
		{
			const FlagCapClaim& c = claims[i];
			if (IsLive(c, now) && c.team == team && c.flagEnt == flagEnt)
				return true;
		}
		return false;
	}

	int CountLiveClaims(int team, int flagEnt, float now, bool insideOnly) const
	{
		int count = 0;
		for (int i = 0; i < kMaxClaims; ++i)
		{
			const FlagCapClaim& c = claims[i];
			if (IsLive(c, now) && c.team == team && c.flagEnt == flagEnt && (c.insideBrush || !insideOnly))
				++count;
		}
		return count;
	}

	// Friendly vehicles that claimed this flag and are closer to it than selfDist.
	int CountCloserClaims(int team, int flagEnt, int selfVehicle, float selfDist, float now) const
	{
		int count = 0;
		for (int i = 0; i < kMaxClaims; ++i)
		{
			const FlagCapClaim& c = claims[i];
			if (IsLive(c, now) && c.team == team && c.flagEnt == flagEnt && c.vehicle != selfVehicle &&
				(c.insideBrush || c.distToFlag < selfDist))
				++count;
		}
		return count;
	}

	// Deterministic quota & anti-ping-pong arbitration for (team, flagEnt).
	// Vehicles already insideBrush always win/keep a slot; approaching vehicles compete by
	// (!isApc, distToFlag - hysteresis, vehicleId) up to desiredVehicles.
	bool CanClaimOrKeepSlot(int team, int flagEnt, int vehicle, float distToFlag,
		bool insideBrush, bool isApc, int desiredVehicles, float now) const
	{
		if (vehicle <= 0 || flagEnt <= 0)
			return false;
		if (insideBrush)
			return true;
		if (desiredVehicles <= 0)
			return false;

		const bool selfAlreadyClaimed = HasActiveClaim(team, flagEnt, vehicle, now);
		const float selfEffDist = distToFlag - (selfAlreadyClaimed ? kClaimDistHysteresisHU : 0.0f);
		int higherCount = 0;
		for (int i = 0; i < kMaxClaims; ++i)
		{
			const FlagCapClaim& c = claims[i];
			if (!IsLive(c, now) || c.team != team || c.flagEnt != flagEnt || c.vehicle == vehicle)
				continue;
			const float otherEffDist = c.distToFlag - kClaimDistHysteresisHU;
			if (ClaimOutranks(c, otherEffDist, false, isApc, selfEffDist, vehicle))
				++higherCount;
		}
		return higherCount < desiredVehicles;
	}

	void Claim(int team, int flagEnt, int vehicle, float x, float y, float z,
		float distToFlag, bool insideBrush, bool isApc, float now)
	{
		if (vehicle <= 0 || flagEnt <= 0)
			return;
		FlagCapClaim* slot = nullptr;
		for (int i = 0; i < kMaxClaims; ++i)
		{
			if (claims[i].vehicle == vehicle)
			{
				slot = &claims[i];
				break;
			}
			if (slot == nullptr && !IsLive(claims[i], now))
				slot = &claims[i];
		}
		if (slot == nullptr)
		{
			slot = &claims[0];
			for (int i = 1; i < kMaxClaims; ++i)
				if (claims[i].until < slot->until)
					slot = &claims[i];
		}
		const bool keepClaimedAt = (slot->vehicle == vehicle && slot->team == team &&
			slot->flagEnt == flagEnt && slot->claimedAt > 0.0f && slot->claimedAt <= now);
		if (!keepClaimedAt)
			slot->claimedAt = now;
		slot->team = team;
		slot->flagEnt = flagEnt;
		slot->vehicle = vehicle;
		slot->x = x;
		slot->y = y;
		slot->z = z;
		slot->distToFlag = distToFlag;
		slot->insideBrush = insideBrush;
		slot->isApc = isApc;
		slot->until = now + kClaimHoldSeconds;
	}

	bool IsSpotSpacingClear(int team, int flagEnt, int selfVehicle, float x, float y,
		float now, float minSpacing) const
	{
		for (int i = 0; i < kMaxClaims; ++i)
		{
			const FlagCapClaim& c = claims[i];
			if (!IsLive(c, now) || c.team != team || c.flagEnt != flagEnt || c.vehicle == selfVehicle)
				continue;
			if (Dist2DXY(c.x, c.y, x, y) < minSpacing)
				return false;
		}
		return true;
	}

	// A failed route search only speaks for the vehicle that ran it: one wedged tank must not take the
	// flag away from the whole team (run 20261227-203928: veh 301 did so for five minutes).
	bool IsFlagCachedUnreachable(int team, int flagEnt, float now, std::uint64_t navEpoch, int vehicle) const
	{
		for (int i = 0; i < kMaxUnreachable; ++i)
		{
			const UnreachableFlagEntry& e = unreachable[i];
			if (e.team == team && e.flagEnt == flagEnt && e.until > now &&
				e.until <= now + kUnreachableFlagCacheSeconds + 5.0f &&
				e.navEpoch == navEpoch && (e.teamWide || e.reporter == vehicle))
				return true;
		}
		return false;
	}

	void MarkFlagUnreachable(int team, int flagEnt, float now, std::uint64_t navEpoch, int vehicle, bool noSpotFits)
	{
		if (flagEnt <= 0)
			return;
		UnreachableFlagEntry* slot = nullptr;
		for (int i = 0; i < kMaxUnreachable; ++i)
		{
			if (unreachable[i].team == team && unreachable[i].flagEnt == flagEnt)
			{
				slot = &unreachable[i];
				break;
			}
			if (slot == nullptr && (unreachable[i].flagEnt <= 0 || unreachable[i].until <= now ||
				unreachable[i].until > now + kUnreachableFlagCacheSeconds + 5.0f))
				slot = &unreachable[i];
		}
		if (slot == nullptr)
		{
			slot = &unreachable[0];
			for (int i = 1; i < kMaxUnreachable; ++i)
				if (unreachable[i].until < slot->until)
					slot = &unreachable[i];
		}
		const bool confirmed = slot->team == team && slot->flagEnt == flagEnt && slot->until > now &&
			slot->navEpoch == navEpoch && (slot->teamWide || slot->reporter != vehicle);
		slot->team = team;
		slot->flagEnt = flagEnt;
		slot->until = now + kUnreachableFlagCacheSeconds;
		slot->navEpoch = navEpoch;
		slot->reporter = vehicle;
		slot->teamWide = noSpotFits || confirmed;
	}
};

// Thematic per-vehicle runtime state embedded inside EmpiresVehicleBrain (no loose flags on CBotEmpires).
struct RuntimeState
{
	int flagEnt = -1;
	bool activeInZoneGoal = false;
	bool holdingInsideBrush = false;
	float spotX = 0.0f;
	float spotY = 0.0f;
	float spotZ = 0.0f;
	float bestDist = 1.0e9f;
	float progressAt = 0.0f;
	int stallCount = 0;
	float overwatchFallbackUntil = 0.0f;
	float badSpots[kMaxBadSpots][2] = {};
	int badSpotCount = 0;
	int loggedFlagEnt = -1;
	bool loggedHolding = false;
	float nextWaitLogAt = 0.0f;
	FootFirstWatch footFirst;

	void ResetForFlag(int newFlagEnt, float now)
	{
		flagEnt = newFlagEnt;
		activeInZoneGoal = false;
		holdingInsideBrush = false;
		spotX = 0.0f;
		spotY = 0.0f;
		spotZ = 0.0f;
		bestDist = 1.0e9f;
		progressAt = now;
		stallCount = 0;
		overwatchFallbackUntil = 0.0f;
		badSpotCount = 0;
		loggedFlagEnt = -1;
		loggedHolding = false;
	}

	void ClearActiveGoal()
	{
		activeInZoneGoal = false;
		holdingInsideBrush = false;
		bestDist = 1.0e9f;
		progressAt = 0.0f;
	}

	bool IsSpotMarkedBad(float x, float y) const
	{
		for (int i = 0; i < badSpotCount && i < kMaxBadSpots; ++i)
		{
			if (Dist2DXY(badSpots[i][0], badSpots[i][1], x, y) < kBadSpotRadiusHU)
				return true;
		}
		return false;
	}

	void AddBadSpot(float x, float y)
	{
		if (IsSpotMarkedBad(x, y))
			return;
		if (badSpotCount < kMaxBadSpots)
		{
			badSpots[badSpotCount][0] = x;
			badSpots[badSpotCount][1] = y;
			++badSpotCount;
		}
		else
		{
			for (int i = 1; i < kMaxBadSpots; ++i)
			{
				badSpots[i - 1][0] = badSpots[i][0];
				badSpots[i - 1][1] = badSpots[i][1];
			}
			badSpots[kMaxBadSpots - 1][0] = x;
			badSpots[kMaxBadSpots - 1][1] = y;
		}
	}

	// Returns 0 = progressing/inside, 1 = stage 1 (18 s stall -> try another spot),
	// 2 = stage 2 (2nd stall on same flag -> fallback to outer overwatch for 45 s).
	int TickProgress(float now, float distToGoal, bool insideBrush)
	{
		if (!activeInZoneGoal)
			return 0;
		if (insideBrush || distToGoal <= kInZoneApproachArriveRadius + 25.0f || distToGoal > kCapStallWatchRadiusHU)
		{
			bestDist = distToGoal;
			progressAt = now;
			return 0;
		}
		if (progressAt <= 0.0f || now < progressAt || distToGoal + kCapProgressMinGainHU < bestDist)
		{
			bestDist = distToGoal;
			progressAt = now;
			return 0;
		}
		if (now - progressAt >= kCapStallNoProgressSeconds)
		{
			AddBadSpot(spotX, spotY);
			++stallCount;
			ClearActiveGoal();
			if (stallCount >= 2)
			{
				overwatchFallbackUntil = now + kFallbackOverwatchSeconds;
				return 2;
			}
			return 1;
		}
		return 0;
	}
};

} // namespace EmpiresVehicleFlagCap

#endif // BOT_EMPIRES_VEHICLE_FLAG_CAPTURE_H
