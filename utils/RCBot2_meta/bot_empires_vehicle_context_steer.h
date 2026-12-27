// Context steering for driven vehicles (rcbot_empires_vehicle_context_steer), SDK-free.
// The driver looks at kSlots directions around its hull: interest pulls toward the route (and, in
// front of a tight passage, toward an entry point on the passage axis), danger comes from short
// traces in vehicle width along each direction. The best safe forward direction wins; when the
// route direction itself is safe it is returned unchanged, so open-field driving stays as before.
// All yaws in degrees, world frame (0 = +x, 90 = +y).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace EmpiresContextSteer
{
constexpr int kSlots = 16;
constexpr float kSlotWidth = 360.0f / kSlots;
constexpr float kBlocked = 0.85f;       // danger at or above: slot is not driven into
constexpr float kForwardLimit = 100.0f; // slots further off the hull axis are left to reversing
constexpr float kDesiredSafe = 0.35f;   // route direction kept as is below this danger
constexpr float kSmoothWeight = 0.15f;  // pull toward the last chosen yaw (no steering flutter)
constexpr float kBrakeDecel = 300.0f;   // HU/s^2 conservative braking decel for speed caps
constexpr float kPassagePreview = 1200.0f;

struct Point2D
{
	float x = 0.0f;
	float y = 0.0f;
};

struct TurnProfile
{
	float lateralAccel; // HU/s^2 usable lateral acceleration
	float minRadius;    // HU minimum turning radius at low speed
	float minTurnSpeed; // HU/s floor speed in tight corners
	float brakeDecel;   // HU/s^2 conservative braking decel for speed caps
};

// Per-chassis turning profile. NF Light (2) and BE AFV (10) come from turn-test runs
// (20261119-103539/-103623); heavier chassis turn wider, carry more inertia and brake earlier.
inline TurnProfile ProfileForChassis(int chassis)
{
	switch (chassis)
	{
	case 0:
	case 8:
		return {900.0f, 220.0f, 240.0f, 320.0f}; // Jeep
	case 2:
		return {800.0f, 260.0f, 200.0f, 300.0f}; // NF Light Tank
	case 10:
		return {680.0f, 300.0f, 200.0f, 300.0f}; // BE AFV
	case 1:
	case 9:
		return {620.0f, 300.0f, 180.0f, 290.0f}; // APC
	case 3:
	case 4:
	case 11:
	case 12:
		return {540.0f, 310.0f, 170.0f, 275.0f}; // Medium / Artillery
	case 5:
	case 13:
	case 15:
	case 16:
		return {460.0f, 340.0f, 160.0f, 260.0f}; // Heavy / Commander Vehicle
	default:
		return {650.0f, 280.0f, 190.0f, 300.0f};
	}
}

// Speed from which the vehicle can still slow to a crawl before a solid obstacle `freeAhead` HU in
// front of its nose corners. The steering alone reacted at a fixed distance: a BE Heavy came in at
// 568 HU/s, met a tree and stayed wedged in it for 71 s (run 20261227-203935).
constexpr float kObstacleCrawlSpeed = 140.0f;
constexpr float kObstacleStopMargin = 60.0f;
constexpr float kObstacleBrakeScale = 1.3f; // measured 348 HU/s^2 median against 260 in the Heavy profile

inline float ObstacleApproachSpeed(float freeAhead, float brakeDecel)
{
	const float room = (std::max)(0.0f, freeAhead - kObstacleStopMargin);
	return std::sqrt(kObstacleCrawlSpeed * kObstacleCrawlSpeed + 2.0f * kObstacleBrakeScale * brakeDecel * room);
}

inline float TurnRadiusFor(int chassis, float speed)
{
	const TurnProfile p = ProfileForChassis(chassis);
	const float r = speed * speed / p.lateralAccel;
	return r > p.minRadius ? r : p.minRadius;
}

inline float Normalize(float yaw)
{
	while (yaw > 180.0f)
		yaw -= 360.0f;
	while (yaw <= -180.0f)
		yaw += 360.0f;
	return yaw;
}

inline float Cos(float degrees)
{
	return std::cos(degrees * 3.14159265f / 180.0f);
}

// Slot i points heading + offset(i); offsets run 0, +22.5, ..., 180, ..., -22.5.
inline float SlotOffset(int i)
{
	return Normalize(static_cast<float>(i) * kSlotWidth);
}

inline float SlotYaw(float heading, int i)
{
	return Normalize(heading + SlotOffset(i));
}

// Entry aim at a tight passage: follow the passage axis as a line (pure pursuit). The aim point lies
// `lead` ahead of our projection onto the axis line, so the driver merges onto the axis at a flat angle
// (atan(lateral / lead)) well before the passage and drives straight through it.
// axisYaw = driving direction through the passage; lead >= 200.
inline float EntryAim(float x, float y, float gateX, float gateY, float axisYaw, float lead)
{
	const float ax = std::cos(axisYaw * 3.14159265f / 180.0f);
	const float ay = std::sin(axisYaw * 3.14159265f / 180.0f);
	const float along = (gateX - x) * ax + (gateY - y) * ay; // > 0: passage still ahead along the axis
	if (lead < 200.0f)
		lead = 200.0f;
	const float back = along - lead;                         // aim point = passage - axis * back
	const float tx = gateX - ax * back, ty = gateY - ay * back;
	return std::atan2(ty - y, tx - x) * 180.0f / 3.14159265f;
}

// TODO 3.16b: Unidirectional gate queue yield — only pause behind a friendly vehicle directly ahead
// that is oriented the same way and actively moving through the passage, capped to avoid deadlocks.
constexpr float kGateQueueYieldMaxSeconds = 6.0f;
constexpr float kGateQueueYieldCooldown = 10.0f;

inline bool ShouldYieldAtGateQueue(bool atPassage, float dist, float fwdDot, float headingAlignDot,
	float leaderSpeed, float yieldedSeconds)
{
	if (!atPassage || yieldedSeconds >= kGateQueueYieldMaxSeconds)
		return false;
	return dist > 1.0f && dist < 440.0f && fwdDot > 0.85f && headingAlignDot > 0.35f && leaderSpeed > 35.0f;
}

// Lead the driver onto the passage axis over several steering updates. Fade back to the
// route near the anchor so moving past it does not suddenly reverse the steering command.
inline float BlendPassageAim(float routeYaw, float entryYaw, float distance)
{
	constexpr float kFullAlignmentDistance = 500.0f;
	constexpr float kReleaseDistance = 150.0f;
	const float approach = (kPassagePreview - distance) / (kPassagePreview - kFullAlignmentDistance);
	const float weight = (std::max)(0.0f, (std::min)({1.0f, approach, distance / kReleaseDistance}));
	const float blend = weight * weight * (3.0f - 2.0f * weight);
	return Normalize(routeYaw + blend * Normalize(entryYaw - routeYaw));
}

struct Result
{
	float yaw = 0.0f;   // chosen driving yaw
	int slot = -1;      // chosen slot, -1 = route direction kept unchanged
	bool blocked = false; // every forward slot is blocked: leave it to reversing
	float score = 0.0f;
};

// danger[i] in [0, 1] for slot i (1 = wall right at the hull). desiredDanger = danger straight along
// the desired yaw (its own trace). prevYaw used when hasPrev.
inline Result Choose(float heading, float desiredYaw, const float (&danger)[kSlots], float desiredDanger, bool hasPrev,
	float prevYaw)
{
	Result r;
	r.yaw = desiredYaw;
	const float desiredOffset = Normalize(desiredYaw - heading);
	if (desiredDanger < kDesiredSafe && std::fabs(desiredOffset) <= kForwardLimit)
		return r;
	float best = -1.0e9f;
	float scores[kSlots];
	for (int i = 0; i < kSlots; ++i)
		scores[i] = -1.0f;
	for (int i = 0; i < kSlots; ++i)
	{
		const float offset = SlotOffset(i);
		if (std::fabs(offset) > kForwardLimit || danger[i] >= kBlocked)
			continue;
		const float yaw = SlotYaw(heading, i);
		const float interest = 0.5f + 0.5f * Cos(yaw - desiredYaw);
		const float free = 1.0f - danger[i];
		float score = interest * free * free;
		if (hasPrev)
			score += kSmoothWeight * (0.5f + 0.5f * Cos(yaw - prevYaw));
		scores[i] = score;
		if (score > best)
		{
			best = score;
			r.slot = i;
			r.yaw = yaw;
		}
	}
	if (r.slot < 0)
	{
		r.blocked = true;
		r.yaw = desiredYaw;
		return r;
	}
	// TODO 44: Continuous sub-slot parabolic interpolation between safe adjacent slots so the
	// 16-slot steering smoothly tracks curves/gates instead of jumping in discrete 22.5 deg steps.
	const int leftIdx = (r.slot + 1) & (kSlots - 1);
	const int rightIdx = (r.slot + kSlots - 1) & (kSlots - 1);
	if (scores[leftIdx] > 0.0f && scores[rightIdx] > 0.0f &&
		danger[leftIdx] < 0.65f && danger[rightIdx] < 0.65f)
	{
		const float denom = 2.0f * best - scores[leftIdx] - scores[rightIdx];
		if (denom > 0.01f)
		{
			float deltaSlot = 0.5f * (scores[leftIdx] - scores[rightIdx]) / denom;
			deltaSlot = (std::max)(-0.45f, (std::min)(0.45f, deltaSlot));
			r.yaw = Normalize(r.yaw + deltaSlot * kSlotWidth);
		}
	}
	r.score = best;
	return r;
}

inline float PointToSegmentDistSq(Point2D p, Point2D a, Point2D b)
{
	const float abx = b.x - a.x;
	const float aby = b.y - a.y;
	const float abLenSq = abx * abx + aby * aby;
	if (abLenSq < 1.0f)
	{
		const float dx = p.x - a.x;
		const float dy = p.y - a.y;
		return dx * dx + dy * dy;
	}
	float t = ((p.x - a.x) * abx + (p.y - a.y) * aby) / abLenSq;
	if (t < 0.0f)
		t = 0.0f;
	else if (t > 1.0f)
		t = 1.0f;
	const float dx = p.x - (a.x + abx * t);
	const float dy = p.y - (a.y + aby * t);
	return dx * dx + dy * dy;
}

// Simplify a raw navmesh preview polyline with iterative Douglas-Peucker so small lateral
// portal zigzags within half a lane (~65 HU) collapse into a smooth straight while real corners
// and multi-segment bends stay intact.
inline int SimplifyRoutePolyline(Point2D origin, const Point2D* route, std::size_t count, std::size_t first,
	Point2D* outPts, int maxOut, float lateralTolerance = 65.0f)
{
	if (route == nullptr || first >= count || outPts == nullptr || maxOut < 2)
		return 0;
	constexpr int kMaxRaw = 33;
	Point2D raw[kMaxRaw];
	int rawCount = 0;
	raw[rawCount++] = origin;
	float arc = 0.0f;
	Point2D prev = origin;
	for (std::size_t i = first; i < count && rawCount < kMaxRaw; ++i)
	{
		const float seg = std::hypot(route[i].x - prev.x, route[i].y - prev.y);
		if (seg < 1.0f)
			continue;
		raw[rawCount++] = route[i];
		arc += seg;
		prev = route[i];
		if (arc > 1900.0f)
			break;
	}
	if (rawCount <= 2)
	{
		const int n = rawCount < maxOut ? rawCount : maxOut;
		for (int i = 0; i < n; ++i)
			outPts[i] = raw[i];
		return n;
	}

	bool keep[kMaxRaw] = {};
	keep[0] = true;
	keep[rawCount - 1] = true;
	int stackLo[kMaxRaw];
	int stackHi[kMaxRaw];
	int sp = 0;
	stackLo[sp] = 0;
	stackHi[sp] = rawCount - 1;
	++sp;
	const float tolSq = lateralTolerance * lateralTolerance;
	while (sp > 0)
	{
		--sp;
		const int lo = stackLo[sp];
		const int hi = stackHi[sp];
		if (hi <= lo + 1)
			continue;
		float bestDistSq = 0.0f;
		int bestIdx = -1;
		for (int i = lo + 1; i < hi; ++i)
		{
			const float dSq = PointToSegmentDistSq(raw[i], raw[lo], raw[hi]);
			if (dSq > bestDistSq)
			{
				bestDistSq = dSq;
				bestIdx = i;
			}
		}
		if (bestIdx >= 0 && bestDistSq > tolSq)
		{
			keep[bestIdx] = true;
			if (sp + 2 <= kMaxRaw)
			{
				stackLo[sp] = lo;
				stackHi[sp] = bestIdx;
				++sp;
				stackLo[sp] = bestIdx;
				stackHi[sp] = hi;
				++sp;
			}
		}
	}

	int outCount = 0;
	for (int i = 0; i < rawCount && outCount < maxOut; ++i)
	{
		if (keep[i])
			outPts[outCount++] = raw[i];
	}
	return outCount;
}

// Arc-length curvature speed cap along the upcoming polyline (Regulated Pure Pursuit style).
// Wave 4: pre-simplifies small navmesh portal zigzags (<= 65 HU lateral) and uses a 300 HU
// primary chord so straight roads stay at full cruising speed while real 90-deg turns and
// multi-segment gate bends still brake cleanly.
inline float PolylineCurveSpeed(Point2D origin, const Point2D* route, std::size_t count, std::size_t first,
	TurnProfile profile, float brakeDecel = kBrakeDecel)
{
	if (route == nullptr || first >= count)
		return 0.0f;
	if (brakeDecel < 50.0f)
		brakeDecel = kBrakeDecel;
	constexpr int kMaxSimple = 33;
	Point2D simple[kMaxSimple];
	const int simpleCount = SimplifyRoutePolyline(origin, route, count, first, simple, kMaxSimple, 65.0f);
	if (simpleCount < 3)
		return 0.0f;

	constexpr float kStep = 100.0f;
	constexpr int kMaxSamples = 17; // 0 .. 1600 HU preview
	Point2D samples[kMaxSamples];
	int n = 0;
	samples[n++] = simple[0];

	Point2D cur = simple[0];
	float carry = 0.0f;
	for (int i = 1; i < simpleCount && n < kMaxSamples; ++i)
	{
		const Point2D next = simple[i];
		const float dx = next.x - cur.x;
		const float dy = next.y - cur.y;
		const float segLen = std::hypot(dx, dy);
		if (segLen < 1.0f)
			continue;
		const float ux = dx / segLen;
		const float uy = dy / segLen;
		float pos = kStep - carry;
		while (pos <= segLen && n < kMaxSamples)
		{
			samples[n++] = {cur.x + ux * pos, cur.y + uy * pos};
			pos += kStep;
		}
		carry = segLen - (pos - kStep);
		cur = next;
	}
	if (n < 3)
		return 0.0f;

	float limitSq = 0.0f;
	const float minSpeedSq = profile.minTurnSpeed * profile.minTurnSpeed;
	auto evalAt = [&](int idx, int span, float maxCosine) {
		const float ax = samples[idx].x - samples[idx - span].x;
		const float ay = samples[idx].y - samples[idx - span].y;
		const float bx = samples[idx + span].x - samples[idx].x;
		const float by = samples[idx + span].y - samples[idx].y;
		const float la = std::hypot(ax, ay);
		const float lb = std::hypot(bx, by);
		if (la < 20.0f || lb < 20.0f)
			return;
		float cosine = (ax * bx + ay * by) / (la * lb);
		if (cosine > 1.0f)
			cosine = 1.0f;
		else if (cosine < -0.999f)
			cosine = -0.999f;
		if (cosine >= maxCosine)
			return;
		// Menger curvature radius of the circle through (A, B, C): exact on multi-segment arcs.
		const float cross = std::fabs(ax * by - ay * bx);
		const float cx = samples[idx + span].x - samples[idx - span].x;
		const float cy = samples[idx + span].y - samples[idx - span].y;
		const float lc = std::hypot(cx, cy);
		const float denom = 2.0f * cross;
		if (denom < 1.0f || lc < 20.0f)
			return;
		const float radius = (la * lb * lc) / denom;
		const float atTurnSq = (std::max)(minSpeedSq, profile.lateralAccel * radius);
		const float dist = static_cast<float>(idx) * kStep;
		// Account for ~0.25 s steering latency (~60 HU) on top of the entry chord.
		const float chord = static_cast<float>(span) * kStep;
		const float brakeDist = (std::max)(0.0f, dist - chord - 60.0f);
		const float allowedSq = atTurnSq + 2.0f * brakeDecel * brakeDist;
		limitSq = limitSq == 0.0f ? allowedSq : (std::min)(limitSq, allowedSq);
	};

	// Primary chord >= 300 HU (span 3) ignores gentle wiggles on straight roads while catching
	// real corners and multi-segment bends. Short-range sharp corners (< 300 HU ahead) use
	// span 2 / span 1 only for decisive turns (> ~31 deg / > ~45 deg).
	if (n >= 5)
		evalAt(2, 2, 0.85f);
	else if (n >= 3)
		evalAt(1, 1, 0.70f);
	for (int j = 3; j + 3 < n; ++j)
		evalAt(j, 3, 0.90f);
	return limitSq > 0.0f ? std::sqrt(limitSq) : 0.0f;
}

// Wave 4: Distinguish a genuine tight passage / gate from a lone roadside tree or prop beside an
// open lane. Returns true only when BOTH sides narrow the corridor (< vehicleWidth + 260 HU), OR
// a single obstacle intrudes right beside the driving lane (< halfWidth + 55 HU).
inline bool IsTightPassage(float leftFree, float rightFree, float rayLength, float vehicleWidth)
{
	const float halfWidth = vehicleWidth * 0.5f;
	const bool leftHit = leftFree < rayLength - 1.0f;
	const bool rightHit = rightFree < rayLength - 1.0f;
	if ((std::min)(leftFree, rightFree) < halfWidth + 55.0f)
		return true;
	return leftHit && rightHit && (leftFree + rightFree) < (vehicleWidth + 260.0f);
}

// Wave 4: Straight-line cruise boost gate (IN_SPEED -> VPhysics torqueboost/booster on Jeeps and
// boosted chassis). Only fires on long, obstacle-free, aligned straights away from gates, corners,
// cliffs, combat, and teammates.
struct CruiseBoostInput
{
	bool enabled = false;
	bool onRoute = false;
	bool headingSafe = false;
	bool routeTight = false;
	bool atPassage = false;
	bool isCommanderCV = false;
	bool inCombatOrHold = false;
	bool friendlyAhead = false;
	float absHeadingErrDeg = 0.0f;
	float throttleFraction = 0.0f;
	float forwardSpeed = 0.0f;
	float curveSpeedCap = 0.0f;
	float remainingRouteDist = 0.0f;
};

inline bool ShouldCruiseBoost(const CruiseBoostInput& in)
{
	if (!in.enabled || !in.onRoute || !in.headingSafe || in.routeTight || in.atPassage ||
		in.isCommanderCV || in.inCombatOrHold || in.friendlyAhead)
		return false;
	if (in.curveSpeedCap > 0.0f)
		return false;
	return in.throttleFraction >= 0.95f && in.absHeadingErrDeg <= 10.0f &&
		in.forwardSpeed >= 150.0f && in.remainingRouteDist >= 800.0f;
}

// Speed cap while approaching a tight passage: slows down early enough to swing onto the passage
// axis when arriving off-axis or off-centre, and leaves well-aligned drivers at full speed.
// Returns 0 when no slowdown is needed.
inline float PassageApproachSpeed(float x, float y, float heading, float gateX, float gateY, float axisYaw,
	float gateFree, TurnProfile profile, float brakeDecel = kBrakeDecel)
{
	if (brakeDecel < 50.0f)
		brakeDecel = kBrakeDecel;
	const float ax = std::cos(axisYaw * 3.14159265f / 180.0f);
	const float ay = std::sin(axisYaw * 3.14159265f / 180.0f);
	const float dx = gateX - x;
	const float dy = gateY - y;
	const float toGate = std::hypot(dx, dy);
	if (toGate > kPassagePreview)
		return 0.0f;
	const float along = dx * ax + dy * ay;
	if (along <= -50.0f)
		return 0.0f;
	const float lateral = std::fabs(-dx * ay + dy * ax);
	const float axisErr = std::fabs(Normalize(axisYaw - heading));
	if (axisErr < 15.0f && lateral < 60.0f && gateFree > 120.0f)
		return 0.0f;

	const float errNeed = (std::min)(1.0f, axisErr / 45.0f);
	const float latNeed = (std::min)(1.0f, lateral / 180.0f);
	const float tightNeed = gateFree < 120.0f ? 0.5f * (std::min)(1.0f, (120.0f - gateFree) / 120.0f) : 0.0f;
	const float need = (std::max)((std::max)(errNeed, latNeed), tightNeed);
	if (need <= 0.15f)
		return 0.0f;

	const float entrySpeed = profile.minTurnSpeed + (1.0f - need) * 260.0f;
	const float brakeDist = (std::max)(0.0f, toGate - 220.0f);
	return std::sqrt(entrySpeed * entrySpeed + 2.0f * brakeDecel * brakeDist);
}

// Chassis-graded speed cap for large heading error on a route (replaces rigid 40 deg / 380 u/s slam).
// Returns 0 when heading error is small enough not to require extra speed moderation.
inline float HeadingErrorSpeedCap(float absErrDeg, TurnProfile profile)
{
	if (absErrDeg <= 35.0f)
		return 0.0f;
	const float t = (std::min)(1.0f, (absErrDeg - 35.0f) / 55.0f);
	return profile.minTurnSpeed + (1.0f - t) * (profile.lateralAccel * 0.35f);
}

// Two-stage longitudinal control toward speedCap (normalized forwardmove in [-1, 1]):
// - Below cap: ramps throttle down smoothly; never cuts throttle below 80 HU/s so stuck
//   detection (slowSince) is never delayed by coasting at near-zero speed.
// - Stage 1 (within coastBand above cap): release throttle (0.0 = coast). Tighter coastBand (18 HU/s)
//   at narrow passages / precise gate approaches so heavy chassis brake before gate pillars.
// - Stage 2 (above coastBand): proportional braking from -0.30 up to -0.85.
inline float RegulateCurveThrottle(float desiredThrottle, float forwardSpeed, float speedCap,
	bool tightPassage = false)
{
	if (speedCap <= 0.0f || desiredThrottle < 0.0f)
		return desiredThrottle;
	if (forwardSpeed < 80.0f)
		return desiredThrottle;
	const float coastBand = tightPassage ? 18.0f : 50.0f;
	const float excess = forwardSpeed - speedCap;
	if (excess > coastBand)
	{
		const float over = excess - coastBand;
		const float brake = (std::min)(0.85f, 0.30f + (over / 180.0f) * 0.55f);
		return -brake;
	}
	if (excess >= -15.0f)
		return 0.0f;
	const float ramp = (-excess) / 120.0f;
	return (std::min)(desiredThrottle, (std::min)(1.0f, ramp));
}

// Arrival radius at v.padEntry must sit strictly inside PadEntryAligned's 95 HU close-lateral box
// (Cauchy-Schwarz: dEntry < 65 => lateral <= 65 < 95) so perpendicular approaches never freeze in a
// 95..140 HU deadzone with forward=0, side=0 (Crossroads pad run 20261210-182822).
constexpr float kPadEntryArriveRadiusHU = 65.0f;

// Wave 3 (Task 3) + Etappe 4: Repair-pad approach alignment check for Medium/Heavy tanks.
// Prevents flipping padInside=true while still off the ramp centerline or flying perpendicular
// across the entry point at high speed (driving diagonally into side walls/crane).
inline bool PadEntryAligned(float x, float y, float padX, float padY, float entryX, float entryY,
	float headingDeg = 0.0f, float speed = 0.0f, bool checkHeading = false)
{
	const float dEntry = std::hypot(x - entryX, y - entryY);
	if (dEntry >= 220.0f)
		return false;
	const float ax = entryX - padX;
	const float ay = entryY - padY;
	const float len = std::hypot(ax, ay);
	if (len < 1.0f)
		return true;
	const float ux = ax / len;
	const float uy = ay / len;
	const float lateral = std::fabs(-(x - padX) * uy + (y - padY) * ux);
	if (lateral > (dEntry < 130.0f ? 95.0f : 110.0f))
		return false;
	if (checkHeading && speed > 100.0f)
	{
		const float inwardYaw = std::atan2(-ay, -ax) * 180.0f / 3.14159265f;
		if (std::fabs(Normalize(headingDeg - inwardYaw)) > 45.0f)
			return false;
	}
	return true;
}

// True while a vehicle already in padInside remains within the entry corridor before the ramp lip.
// If it overshoots far sideways before reaching the ramp (along > 450), drop back to padEntry.
inline bool PadInsideStillAligned(float along, float absLateral)
{
	// A long run-up leaves room to steer back onto the axis: with a flat 150 a BE Heavy turned around
	// eight times with 750-1280 HU to go while the next one waited 83 s (run 20261227-203928).
	return !(along > 450.0f && absLateral > 150.0f + 0.15f * (along - 450.0f));
}

// Pure-pursuit lookahead along the repair pad centerline: shrinks when laterally off-axis so
// wide Medium/Heavy tanks pull squarely onto the centerline before touching the ramp lip.
inline float PadCenterlineLookahead(float absLateral)
{
	const float over = (std::max)(0.0f, absLateral - 15.0f);
	return (std::max)(120.0f, (std::min)(260.0f, 260.0f - over * 2.0f));
}

// Wave 3 (Task 3) + Etappe 4: Ramp-climb & platform-stop longitudinal throttle for repair pads ([-1, 1]).
// Medium/Heavy tanks stalled on the inclined pad ramp at the old 0.3 throttle cap; keep full
// climbing torque while slow on the ramp (padDist >= 145) and brake cleanly on the platform.
// When still noticeably off-axis before the ramp lip, keep approach speed moderate to center cleanly.
inline float PadClimbThrottle(float padDist, float forwardSpeed, float currentThrottle, float absLateral = 0.0f)
{
	if (padDist < 135.0f)
	{
		if (forwardSpeed > 55.0f)
			return -0.6f;
		if (forwardSpeed < -55.0f)
			return 0.6f;
		return 0.0f;
	}
	float targetSpeed = padDist < 190.0f ? 115.0f : 185.0f;
	if (absLateral > 40.0f && padDist > 300.0f)
		targetSpeed = (std::min)(targetSpeed, 120.0f);
	if (forwardSpeed > targetSpeed + 25.0f)
		return -0.5f;
	if (forwardSpeed > targetSpeed)
		return 0.0f;
	if (forwardSpeed < 75.0f)
		return (std::max)(currentThrottle, 0.85f); // strong climb torque up the pad ramp
	return (std::min)((std::max)(currentThrottle, 0.55f), 0.75f);
}

// A tank turning on the spot uses no throttle, so the stuck check (throttle but no speed) never saw one that
// was wedged: crossroads 20261204-122148, two BE tanks stood ~200 s in the base at full lock with 0 degrees gained.
constexpr float kPivotStallSeconds = 2.5f;
constexpr float kPivotStallDegrees = 10.0f;
struct PivotWatch
{
	float since = -1.0f;
	float yaw = 0.0f;
	// true once when the hull turned less than kPivotStallDegrees in kPivotStallSeconds
	bool update(bool pivoting, float heading, float now)
	{
		if (!pivoting)
		{
			since = -1.0f;
			return false;
		}
		const float turned = std::fabs(std::remainder(heading - yaw, 360.0f));
		if (since < 0.0f || now < since || turned >= kPivotStallDegrees)
		{
			since = now;
			yaw = heading;
			return false;
		}
		if (now - since < kPivotStallSeconds)
			return false;
		since = now;
		return true;
	}
};

// Back-turns started again and again at one place: "aligned" just under 60 degrees, forward, blocked, back
// (crossroads 20261204-124741: ~4 min). From the third on turn further; the fifth counts as stuck.
struct BackTurnWatch
{
	float x = 0.0f, y = 0.0f, last = -1000.0f;
	int count = 0;
	void start(float px, float py, float now)
	{
		if (now < last || now - last > 12.0f || std::hypot(px - x, py - y) > 200.0f)
		{
			x = px;
			y = py;
			count = 0;
		}
		last = now;
		++count;
	}
	float alignedDegrees() const { return count >= 3 ? 25.0f : 45.0f; }
	bool stalled() const { return count >= 5; }
	void reset() { count = 0; }
};

// TODO 44: Anti-sawing back-turn exit hysteresis. Always stops immediately if rear becomes unsafe
// or maxDuration expires, but requires a brief reverse commitment (>= 0.45 s and >= 45 HU moved
// or < 20 deg error) before `aligned` ends the turn so 1-tick edge flickers stop sawing in place.
inline bool BackTurnShouldFinish(float elapsedSec, float distMoved, float absErrDeg, float alignedDeg,
	bool headingSafe, bool rearSafe, float maxDurationSec = 3.0f, bool* outAligned = nullptr)
{
	const bool committed = elapsedSec >= 0.45f && (distMoved >= 45.0f || absErrDeg < 20.0f);
	const bool aligned = headingSafe && absErrDeg < alignedDeg && committed;
	if (outAligned != nullptr)
		*outAligned = aligned;
	return aligned || !rearSafe || elapsedSec >= maxDurationSec;
}

// TODO 44: Block push-free forward grinding against vertical walls (normal_z < 0.5), solid
// buildings (incl. vehicle physboxes), and other vehicles so stuck tanks reverse immediately.
inline bool IsPushFreeUseful(bool pushFreeEnabled, bool padStalled, bool padInside,
	bool aheadHit, float aheadNormalZ, bool aheadIsVehicle, bool aheadIsSolidBuilding)
{
	if (!pushFreeEnabled || padStalled || padInside || aheadIsVehicle || aheadIsSolidBuilding)
		return false;
	if (aheadHit && aheadNormalZ < 0.5f)
		return false;
	return true;
}

// TODO 44: Speed-adaptive smooth steering curve with a 2 deg deadband to eliminate straight-line
// micro-twitching and high-speed fishtailing while keeping tight-passage steering crisp.
inline float SmoothSteerInput(float errDeg, float speed, bool tightPassage)
{
	const float absErr = std::fabs(errDeg);
	constexpr float kDeadband = 2.0f;
	if (absErr <= kDeadband)
		return 0.0f;
	const float speedBlend = (std::max)(0.0f, (std::min)(1.0f, (speed - 200.0f) / 400.0f));
	const float fullLockDeg = tightPassage ? 28.0f : (32.0f + speedBlend * 18.0f);
	const float t = (std::min)(1.0f, (absErr - kDeadband) / (std::max)(1.0f, fullLockDeg - kDeadband));
	const float mag = std::pow(t, 1.25f);
	return errDeg > 0.0f ? -mag : mag;
}

// How to get free on the n-th stuck (1, 2, ...) at one place. A player first keeps the throttle down, then backs
// up far enough to take another line; before, every stuck was 1.5 s of reverse (122 of 273 ended < 60 HU away).
constexpr float kPushSeconds = 3.0f;
constexpr float kReverseFreeSeconds = 3.5f;
constexpr float kReverseFreeDist = 200.0f;
enum class FreeMove { PUSH, REVERSE, NONE };
inline FreeMove ChooseFreeMove(int n, bool pushUseful, bool frontSafe, bool rearSafe)
{
	const bool push = pushUseful && frontSafe;
	if (push && (n % 2 == 1 || !rearSafe))
		return FreeMove::PUSH;
	return rearSafe ? FreeMove::REVERSE : FreeMove::NONE;
}

// TODO 45: Strict A* pass predicate for BuildVehiclePath(). Hard-blocks narrow infantry cliff
// ramps / prop-choked gaps and > 33 deg uphill walls on Pass 1 so vehicles take real wide gates
// even when the gate detour is several thousand HU longer; BuildVehiclePath() falls back to
// soft costs ONLY if no wide path exists anywhere on the map.
struct VehicleNavStepCheck
{
	bool areaNarrow = false;        // AreaVehicleNarrow(area, width) (incl. static prop choking)
	bool fromAreaNarrow = false;    // already inside a narrow area (allow exiting)
	float distToStart2D = 1000.0f;  // distance from start to candidate area center
	float distToGoal2D = 1000.0f;   // distance from goal to candidate area center
	float climbInclineTan = 0.0f;   // > 0 when climbing (area.z > fromArea.z + 4)
};

inline bool ShouldHardBlockVehicleStep(const VehicleNavStepCheck& in)
{
	// Keep start/goal pockets passable so vehicles can leave a tight factory/pad or reach a goal.
	const bool nearStartOrGoal = in.distToStart2D <= 350.0f || in.distToGoal2D <= 350.0f;
	if (nearStartOrGoal)
		return false;
	// Steep wall climb (> 33 deg) is never drivable on the primary wide pass.
	if (in.climbInclineTan > 0.65f)
		return true;
	// Always allow exiting a narrow area back onto wide open ground.
	if (in.fromAreaNarrow && !in.areaNarrow)
		return false;
	// Allow a short narrow-pocket escape immediately around the start (up to 450 HU).
	if (in.fromAreaNarrow && in.areaNarrow && in.distToStart2D <= 450.0f)
		return false;
	return in.areaNarrow;
}

// Hold handbrake when a vehicle stops or creeps forward downhill toward an unsafe edge/cliff
// (!headingSafe) while not actively reversing (back-turn, stuck-reverse, or retreat-reverse),
// even if rearSafe is true (e.g. during cvBackNext cooldown on a Palmbay cliff slope).
inline bool ShouldHoldEdgeHandbrake(bool edgeHandbrakeEnabled, bool headingSafe, bool rearSafe,
	bool found, bool billNye, bool activeReverse, float forwardCmd, float forwardSpeed,
	bool activeNeutralTurn = false)
{
	// A stationary neutral turn on grounded terrain rotates in place without translating over
	// an edge, letting a tank pivot its nose away from danger instead of freezing at fwd=0, side=0.
	// Any downhill creep (> 12 HU/s) or ungrounded state still engages the handbrake immediately.
	if (activeNeutralTurn && found && forwardCmd == 0.0f &&
		forwardSpeed >= -10.0f && forwardSpeed <= 12.0f)
		return false;
	if (forwardCmd == 0.0f && std::fabs(forwardSpeed) < 80.0f && !rearSafe && (!found || !headingSafe))
		return true;
	if (!edgeHandbrakeEnabled || billNye || (activeReverse && rearSafe))
		return false;
	if (!headingSafe && forwardCmd <= 0.0f && forwardSpeed > -10.0f)
		return true;
	return false;
}

// ---------------------------------------------------------------------------
// TODO 48 (Stage 2): Curved arc tentacle geometry (forward & reverse).
// Unified sign convention (world XY: 0 = +X, +90 = +Y, CCW positive):
//   forwardDir = +1.0f (forward) or -1.0f (reverse)
//   turnRateSign = +1.0f (nose turns LEFT / +dYaw), -1.0f (nose turns RIGHT / -dYaw), 0 (straight)
// Midpoint integration is exact for constant-radius circular arcs in both gears:
//   - forward (+1) + nose left (+1) => curves forward-left
//   - reverse (-1) + nose left (+1) => tail swings right-back, nose rotates left (+dYaw)
// ---------------------------------------------------------------------------
struct CurvedArcPoint
{
	float x = 0.0f;
	float y = 0.0f;
	float headingDeg = 0.0f;
	float arcDist = 0.0f;
};

inline int SampleCurvedArc(const float originX, const float originY, const float headingDeg,
	const float forwardDir, const float turnRateSign, const float turnRadiusHU,
	const float stepDistHU, const int numSteps, CurvedArcPoint* outPts, const int maxOut)
{
	if (outPts == nullptr || maxOut <= 0 || numSteps <= 0 || stepDistHU <= 1.0f)
		return 0;
	constexpr float kDegToRad = 3.14159265f / 180.0f;
	constexpr float kRadToDeg = 180.0f / 3.14159265f;
	const float dir = (forwardDir >= 0.0f) ? 1.0f : -1.0f;
	const float radius = (std::max)(120.0f, turnRadiusHU);
	const float dYawRad = (turnRateSign * stepDistHU) / radius;
	const int count = (std::min)(numSteps, maxOut);

	float x = originX;
	float y = originY;
	float hRad = headingDeg * kDegToRad;
	for (int i = 0; i < count; ++i)
	{
		const float midH = hRad + 0.5f * dYawRad;
		x += dir * std::cos(midH) * stepDistHU;
		y += dir * std::sin(midH) * stepDistHU;
		hRad += dYawRad;
		outPts[i].x = x;
		outPts[i].y = y;
		outPts[i].headingDeg = Normalize(hRad * kRadToDeg);
		outPts[i].arcDist = stepDistHU * static_cast<float>(i + 1);
	}
	return count;
}

// Choose the best reverse steering ratio (-0.85..+0.85) when curved rear-arc probes show the
// desired reverse curve is blocked (< 95 HU) while straight or the opposite arc is open.
inline float SelectSafeReverseSteer(const float desiredSideNorm, const float revLeftClearHU,
	const float revStraightClearHU, const float revRightClearHU, const float minSafeArcHU = 95.0f)
{
	// In Empires reverse: side > 0 turns nose LEFT (+dYaw -> revLeftArc), side < 0 turns nose RIGHT (revRightArc).
	const float desiredArcClear = (desiredSideNorm > 0.2f) ? revLeftClearHU :
		((desiredSideNorm < -0.2f) ? revRightClearHU : revStraightClearHU);
	if (desiredArcClear >= minSafeArcHU)
		return desiredSideNorm;
	// Pick the clearest available reverse arc so we steer around roadside boulders instead of jamming at speed=0.
	float bestClear = revStraightClearHU;
	float bestSide = 0.0f;
	if (revLeftClearHU > bestClear + 20.0f)
	{
		bestClear = revLeftClearHU;
		bestSide = 0.85f;
	}
	if (revRightClearHU > bestClear + 20.0f)
	{
		bestClear = revRightClearHU;
		bestSide = -0.85f;
	}
	return bestClear >= minSafeArcHU ? bestSide : desiredSideNorm;
}

// ---------------------------------------------------------------------------
// TODO 48 (Stage 3): Continuous Pure-Pursuit lookahead point along route polyline
// and Throttle-vs-Actual-Speed slope-crawl stall detector.
// ---------------------------------------------------------------------------
inline float PurePursuitLookaheadDistance(const float speed, const bool tightPassage)
{
	if (tightPassage)
		return (std::max)(200.0f, (std::min)(340.0f, 200.0f + speed * 0.35f));
	return (std::max)(240.0f, (std::min)(620.0f, 240.0f + speed * 0.65f));
}

// Intersect a lookahead circle of radius `lookaheadDist` centered at `origin` with the route
// segments starting from `origin -> route[startIdx] -> ... -> route[stopIdx]`.
// Returns true and writes the continuous aim point when a valid forward intersection exists.
inline bool ComputePurePursuitTarget(const Point2D origin, const Point2D* route,
	const std::size_t count, const std::size_t startIdx, const std::size_t stopIdx,
	const float lookaheadDist, Point2D& outTarget)
{
	if (route == nullptr || count == 0 || startIdx >= count || lookaheadDist <= 10.0f)
		return false;
	const std::size_t lastIdx = (std::min)(stopIdx, count - 1);
	if (lastIdx < startIdx)
		return false;

	const float r2 = lookaheadDist * lookaheadDist;
	bool found = false;
	Point2D best = route[startIdx];

	auto intersectSeg = [&](const Point2D a, const Point2D b) {
		const float dx = b.x - a.x;
		const float dy = b.y - a.y;
		const float segLenSq = dx * dx + dy * dy;
		if (segLenSq < 1.0f)
			return false;
		const float fx = a.x - origin.x;
		const float fy = a.y - origin.y;
		const float B = 2.0f * (fx * dx + fy * dy);
		const float C = fx * fx + fy * fy - r2;
		const float disc = B * B - 4.0f * segLenSq * C;
		if (disc < 0.0f)
			return false;
		const float root = std::sqrt(disc);
		const float inv2A = 1.0f / (2.0f * segLenSq);
		const float t2 = (-B + root) * inv2A;
		const float t1 = (-B - root) * inv2A;
		float t = -1.0f;
		if (t2 >= 0.0f && t2 <= 1.0f)
			t = t2;
		else if (t1 >= 0.0f && t1 <= 1.0f)
			t = t1;
		if (t < 0.0f)
			return false;
		best.x = a.x + dx * t;
		best.y = a.y + dy * t;
		return true;
	};

	// Scan from startIdx forward (bounded to 12 segments for O(1) cost) and take the furthest
	// forward intersection along the polyline up to stopIdx (never skipping a gate anchor).
	Point2D segA = origin;
	const std::size_t maxK = (std::min)(lastIdx, startIdx + 12u);
	for (std::size_t k = startIdx; k <= maxK; ++k)
	{
		const Point2D segB = route[k];
		if (intersectSeg(segA, segB))
			found = true;
		segA = segB;
	}
	if (!found)
		return false;
	outTarget = best;
	return true;
}

// Catches slope/curb crawl traps where a vehicle holds >= 60% throttle yet moves < ~16 HU/s
// for 2.6 s on an aligned heading (TODO 55: raised from 1.8 s / 90 HU/s so normal uphill climbs
// and heavy-chassis acceleration in open terrain never false-trigger local-escape).
constexpr float kThrottleCrawlWindowSec = 2.6f;
constexpr float kThrottleCrawlMinNetHU  = 42.0f;
constexpr float kThrottleCrawlMinDistHU = 58.0f;
constexpr float kThrottleCrawlMinTurnDeg = 18.0f;
constexpr float kThrottleCrawlMaxSpeedHU = 55.0f;
constexpr float kThrottleCrawlMaxYawErrDeg = 45.0f;

inline bool ShouldArmThrottleCrawlWatch(bool onRoute, bool inBay, bool padInside, bool billNye,
	bool holdBrake, bool lawlietHold, bool facing, bool retreatReversing, bool gateQueueYielding,
	bool friendlyAheadClose, bool kTurnActive, bool localEscapeActive, bool recoveringTimerActive,
	bool hasCombatTarget, float forward, float maxMove, float speed, float absYawErrDeg,
	bool nearArrival)
{
	if (!onRoute || inBay || padInside || billNye || holdBrake || lawlietHold || facing ||
		retreatReversing || gateQueueYielding || friendlyAheadClose || kTurnActive ||
		localEscapeActive || recoveringTimerActive || hasCombatTarget || nearArrival)
	{
		return false;
	}
	return forward >= 0.60f * maxMove && speed < kThrottleCrawlMaxSpeedHU &&
		absYawErrDeg < kThrottleCrawlMaxYawErrDeg;
}

struct ThrottleCrawlWatch
{
	float since = -1.0f;
	float startX = 0.0f;
	float startY = 0.0f;
	float startHeading = 0.0f;
	float cmdSign = 0.0f;

	void reset()
	{
		since = -1.0f;
		cmdSign = 0.0f;
	}

	// Returns true once when sustained high throttle produces neither forward progress nor heading progress.
	bool update(const bool activeHighThrottle, const float forwardSign, const float posX, const float posY,
		const float headingDeg, const float now)
	{
		const float sign = (forwardSign >= 0.0f) ? 1.0f : -1.0f;
		if (!activeHighThrottle)
		{
			reset();
			return false;
		}
		if (since < 0.0f || now < since || sign != cmdSign)
		{
			since = now;
			startX = posX;
			startY = posY;
			startHeading = headingDeg;
			cmdSign = sign;
			return false;
		}
		const float dx = posX - startX;
		const float dy = posY - startY;
		const float dist2D = std::sqrt(dx * dx + dy * dy);
		constexpr float kDegToRad = 3.14159265f / 180.0f;
		const float hx = std::cos(startHeading * kDegToRad) * sign;
		const float hy = std::sin(startHeading * kDegToRad) * sign;
		const float netAlong = dx * hx + dy * hy;
		const float turned = std::fabs(Normalize(headingDeg - startHeading));
		if (netAlong >= kThrottleCrawlMinNetHU || dist2D >= kThrottleCrawlMinDistHU ||
			turned >= kThrottleCrawlMinTurnDeg)
		{
			since = now;
			startX = posX;
			startY = posY;
			startHeading = headingDeg;
			return false;
		}
		if ((now - since) < kThrottleCrawlWindowSec)
			return false;
		since = now;
		startX = posX;
		startY = posY;
		startHeading = headingDeg;
		return true;
	}
};
} // namespace EmpiresContextSteer
