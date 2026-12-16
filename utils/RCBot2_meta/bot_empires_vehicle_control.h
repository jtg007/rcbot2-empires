#pragma once
// Openpilot-inspired low-level lateral & longitudinal vehicle controller for Empires VPhysics
// (rcbot_empires_vehicle_control_v2), header-only and SDK-free for fast offline simulation tests.
//
// Key physical laws verified from empires/bin/server_srv.so (CFourWheelVehiclePhysics):
// 1. Empires vehicle models face local +Y (heading = bodyAngles.y + 90 deg), local +X = RIGHT:
//      - uphillSin    = +Y_world.z = sin(rollZ) * cos(pitchX)
//      - rightDownSin = -X_world.z = +sin(pitchX)
// 2. Analog steering (0x6fb503 / SteeringTurnAnalog 0x6faf50):
//      - sidemove == 0 calls SteeringRest (0x6fb728), returning wheels to center 3x-4x faster
//        (3.0..8.0 /s) than SteeringTurnAnalog (faststeeringrate = 0.75..1.0 /s).
//      - Max wheel angle drops from degreesSlow (~43 deg) to degreesFast (~16 deg) with speed,
//        and to degreesBoost (~5 deg) while IN_SPEED boost is active.
//      - Braking while moving forward multiplies wheel turn rate by brakeSteeringRateFactor (~6x).
// 3. Analog throttle/brake (0x6fb2e3 / 0x6fba50):
//      - forwardmove > 0 clamps throttle to [0.25, 1.0]; values in (0, 0.25) snap to 0.25.
//      - forwardmove < 0 brakes first while moving forward (min 0.25 brake force).
// 4. Zero additional engine RayTraces during cruising: pure float math (< 0.001 ms/tick).

#include "bot_empires_vehicle_context_steer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace EmpiresVehicleControl
{

constexpr float kPi = 3.14159265f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;
constexpr float kVPhysicsMinThrottle = 0.25f; // 0x9f1b40 in UpdateDriverControls

struct Vec2
{
	float x = 0.0f;
	float y = 0.0f;
};

struct HullPose3D
{
	float headingDeg = 0.0f;   // World yaw of vehicle nose (+Y model axis), degrees
	float fwdX = 1.0f;         // Unit 2D forward X
	float fwdY = 0.0f;         // Unit 2D forward Y
	float uphillSin = 0.0f;    // > 0 nose pitched uphill, < 0 nose pitched downhill
	float rightDownSin = 0.0f; // > 0 right flank lower than left (gravity pulls right / -yaw)
	float upCos = 1.0f;        // World Z of hull up vector (< 0 = overturned)
};

// Coordinate-safe 3D hull orientation from Source collision QAngle(pitchX, yawY, rollZ)
// accounting for Empires' +Y model forward axis and +X model right axis.
inline HullPose3D ExtractHullPose3D(const float pitchXDeg, const float yawYDeg, const float rollZDeg)
{
	HullPose3D out;
	out.headingDeg = EmpiresContextSteer::Normalize(yawYDeg + 90.0f);
	const float hRad = out.headingDeg * kDegToRad;
	out.fwdX = std::cos(hRad);
	out.fwdY = std::sin(hRad);

	const float p = pitchXDeg * kDegToRad;
	const float r = rollZDeg * kDegToRad;
	const float sp = std::sin(p);
	const float cp = std::cos(p);
	const float sr = std::sin(r);
	const float cr = std::cos(r);

	// Source AngleMatrix basis columns:
	//   col0 (local +X = vehicle RIGHT): z = -sin(pitchX) => rightDownSin = -col0.z = +sin(pitchX)
	//   col1 (local +Y = vehicle FWD):   z = sin(rollZ) * cos(pitchX) => uphillSin = +col1.z
	//   col2 (local +Z = vehicle UP):    z = cos(rollZ) * cos(pitchX)
	out.rightDownSin = (std::max)(-1.0f, (std::min)(1.0f, sp));
	out.uphillSin = (std::max)(-1.0f, (std::min)(1.0f, sr * cp));
	out.upCos = cr * cp;
	return out;
}

// Per-chassis VPhysics steering parameters matching empires/scripts/*/vehicles/ground/*/*.txt.
struct VPhysicsSteerParams
{
	float slowSpeedHU = 220.0f;     // ~12.5 mph (1 mph = 17.6 HU/s)
	float fastSpeedHU = 750.0f;     // ~42.6 mph
	float degreesSlow = 44.0f;
	float degreesFast = 16.0f;
	float degreesBoost = 6.0f;
	float slowSteerRate = 2.6f;     // fraction/s in SteeringTurnAnalog
	float fastSteerRate = 0.95f;    // fraction/s at fastSpeed
	float restRateSlow = 4.0f;      // fraction/s in SteeringRest (sidemove == 0)
	float restRateFast = 2.0f;
	float throttleRestMult = 1.8f;  // throttleSteeringRestRateFactor
	float brakeSteerMult = 6.0f;    // brakeSteeringRateFactor
	float effWheelbaseHU = 195.0f;  // effective kinematic wheelbase
};

inline VPhysicsSteerParams SteerParamsForChassis(const int chassis)
{
	switch (chassis)
	{
	case 0:
	case 8: // NF / Imperial Jeep
		return {176.0f, 1100.0f, 50.0f, 15.0f, 5.0f, 1.85f, 0.80f, 2.5f, 1.5f, 1.5f, 6.0f, 155.0f};
	case 2: // NF Light Tank
		return {180.0f, 790.0f, 45.0f, 17.0f, 7.0f, 3.2f, 1.05f, 4.0f, 2.0f, 2.0f, 6.0f, 175.0f};
	case 10: // Imperial AFV
		return {176.0f, 792.0f, 45.0f, 15.0f, 7.0f, 3.5f, 1.00f, 4.0f, 2.0f, 2.0f, 6.0f, 190.0f};
	case 1:
	case 9: // NF / Imperial APC
		return {352.0f, 616.0f, 40.0f, 15.0f, 7.0f, 2.0f, 1.00f, 4.0f, 2.0f, 2.0f, 6.0f, 205.0f};
	case 3:
	case 4:
	case 11:
	case 12: // Medium / Artillery
		return {220.0f, 620.0f, 42.0f, 17.0f, 8.0f, 2.2f, 0.95f, 4.0f, 2.0f, 2.0f, 6.0f, 220.0f};
	case 5:
	case 13:
	case 15:
	case 16: // Heavy / Commander Vehicle
		return {120.0f, 480.0f, 44.0f, 19.0f, 8.0f, 2.0f, 0.85f, 4.0f, 2.0f, 2.0f, 6.0f, 245.0f};
	default:
		return VPhysicsSteerParams{};
	}
}

inline float SpeedFraction(const float speed, const VPhysicsSteerParams& p)
{
	const float span = (std::max)(1.0f, p.fastSpeedHU - p.slowSpeedHU);
	return (std::max)(0.0f, (std::min)(1.0f, (std::fabs(speed) - p.slowSpeedHU) / span));
}

inline float MaxWheelDegreesAtSpeed(const float speed, const bool boosting, const VPhysicsSteerParams& p)
{
	if (boosting)
		return p.degreesBoost;
	const float t = SpeedFraction(speed, p);
	return p.degreesSlow + (p.degreesFast - p.degreesSlow) * t;
}

inline float ApproachValue(const float target, const float current, const float maxStep)
{
	const float delta = target - current;
	if (std::fabs(delta) <= maxStep)
		return target;
	return current + (delta > 0.0f ? maxStep : -maxStep);
}

// Mirrors CFourWheelVehiclePhysics::SteeringTurnAnalog (0x6faf50) vs SteeringRest (0x6fab60)
// so we track VPhysics's internal wheel fraction m_flSteering in [-1, 1] (+ = right, - = left).
inline float StepEstimatedWheelSteer(const float currentWheelSteer, const float cmdSteerNorm,
	const float forwardCmdNorm, const float forwardSpeed, const float dt, const VPhysicsSteerParams& p)
{
	const float clampedDt = (std::max)(0.001f, (std::min)(0.25f, dt));
	const float t = SpeedFraction(forwardSpeed, p);
	const bool brakingForward = (forwardSpeed > 40.0f && forwardCmdNorm < -0.05f);
	if (std::fabs(cmdSteerNorm) < 1.0e-4f)
	{
		float restRate = p.restRateSlow + (p.restRateFast - p.restRateSlow) * t;
		if (forwardCmdNorm > 0.05f)
			restRate *= p.throttleRestMult;
		else if (brakingForward)
			restRate *= (std::min)(3.5f, p.brakeSteerMult * 0.5f);
		return ApproachValue(0.0f, currentWheelSteer, restRate * clampedDt);
	}
	float turnRate = p.slowSteerRate + (p.fastSteerRate - p.slowSteerRate) * t;
	if (brakingForward)
		turnRate *= p.brakeSteerMult;
	const float target = (std::max)(-1.0f, (std::min)(1.0f, cmdSteerNorm));
	return ApproachValue(target, currentWheelSteer, turnRate * clampedDt);
}

// Persistent per-vehicle controller, online parameter learner & 33-Hz quality telemetry.
// Lives inside EmpiresVehicleBrain (reset automatically on resetEmpiresVehicle).
struct ControlState
{
	bool initialized = false;
	float lastTime = -1.0f;
	float prevX = 0.0f;
	float prevY = 0.0f;
	float prevZ = 0.0f;
	float prevHeadingDeg = 0.0f;

	// Synchronized 33-Hz filtered kinematics
	float vx = 0.0f;
	float vy = 0.0f;
	float speed2D = 0.0f;
	float forwardSpeed = 0.0f;
	float lateralSpeed = 0.0f;      // > 0 sliding left (+Y_left), < 0 sliding right
	float slipAngleDeg = 0.0f;      // [-35, +35], instantaneous courseYaw - headingDeg
	float slipFilteredDeg = 0.0f;   // Low-pass crab/drift slip [-14, +14] for phase-clean course tracking
	float rollSinFiltered = 0.0f;   // Low-pass sidehill roll sin (rejects 0.1 s displacement bump chatter)
	float yawRateDegPerSec = 0.0f;  // > 0 turning left (CCW), < 0 turning right (CW)
	float forwardAccel = 0.0f;
	HullPose3D pose{};

	// Internal VPhysics actuator state & integral roll/drift trim
	float estWheelSteer = 0.0f;     // Estimated VPhysics m_flSteering in [-1, 1] (+ = right)
	float lastSteerNorm = 0.0f;
	float lastFwdNorm = 0.0f;
	float steadySteerTime = 0.0f;
	float lateralTrim = 0.0f;       // Bounded integral trim [-0.18, +0.18] for sustained camber/slip

	// Lightweight online learner (paramsd-style adaptation to engine upgrades & armor mass)
	float yawGainScale = 1.0f;      // [0.60, 1.50] actual yaw rate vs baseline bicycle model
	float brakeDecelScale = 1.0f;   // [0.65, 1.45] actual braking decel vs baseline profile

	// True 33-Hz driving quality telemetry (logged periodically without tick spam)
	int telemTicks = 0;
	int telemSteerFlips = 0;
	int telemOvershootTicks = 0;
	float telemLastNonZeroSteer = 0.0f;
	float telemPrevErrDeg = 0.0f;
	float telemCrossedAt = -10.0f;
	float telemSpeedSum = 0.0f;
	float telemAbsErrSum = 0.0f;
	float nextTelemLogAt = 0.0f;

	void Reset()
	{
		*this = ControlState{};
	}
};

// Update synchronized 33-Hz velocity, slip angle, yaw rate, 3D hull pose, estimated wheel state,
// and lightweight online yaw/brake scale factors. Safe at both 1x (~0.03 s) and 4x (~0.12 s).
inline void UpdateKinematics(ControlState& st, const float now, const int chassis,
	const float posX, const float posY, const float posZ,
	const float pitchXDeg, const float yawYDeg, const float rollZDeg)
{
	st.pose = ExtractHullPose3D(pitchXDeg, yawYDeg, rollZDeg);
	const float heading = st.pose.headingDeg;

	if (!st.initialized || st.lastTime < 0.0f || now < st.lastTime || (now - st.lastTime) > 0.60f)
	{
		st.initialized = true;
		st.lastTime = now;
		st.prevX = posX;
		st.prevY = posY;
		st.prevZ = posZ;
		st.prevHeadingDeg = heading;
		st.yawRateDegPerSec = 0.0f;
		st.forwardAccel = 0.0f;
		st.slipAngleDeg = 0.0f;
		st.rollSinFiltered = st.pose.rightDownSin;
		return;
	}

	const float dt = now - st.lastTime;
	if (dt < 0.004f)
		return;

	const float rawVx = (posX - st.prevX) / dt;
	const float rawVy = (posY - st.prevY) / dt;
	const float rawSpeed = std::hypot(rawVx, rawVy);

	// Guard against teleport / setpos jumps (> 3200 HU/s).
	if (rawSpeed > 3200.0f)
	{
		st.lastTime = now;
		st.prevX = posX;
		st.prevY = posY;
		st.prevZ = posZ;
		st.prevHeadingDeg = heading;
		st.vx = st.vy = st.speed2D = st.forwardSpeed = st.lateralSpeed = 0.0f;
		st.yawRateDegPerSec = 0.0f;
		st.forwardAccel = 0.0f;
		st.estWheelSteer = 0.0f;
		return;
	}

	const float rawYawRate = EmpiresContextSteer::Normalize(heading - st.prevHeadingDeg) / dt;
	// Fast EMA (~22 ms time constant): smooths 1-tick quantization without 100 ms staleness.
	const float alpha = (std::max)(0.42f, (std::min)(0.92f, dt / (dt + 0.022f)));
	st.vx += alpha * (rawVx - st.vx);
	st.vy += alpha * (rawVy - st.vy);
	st.speed2D = std::hypot(st.vx, st.vy);

	const float prevFwd = st.forwardSpeed;
	st.forwardSpeed = st.vx * st.pose.fwdX + st.vy * st.pose.fwdY;
	// Left unit normal to (fwdX, fwdY) in CCW world XY is (-fwdY, +fwdX).
	st.lateralSpeed = -st.vx * st.pose.fwdY + st.vy * st.pose.fwdX;
	st.yawRateDegPerSec += alpha * (rawYawRate - st.yawRateDegPerSec);

	const float rawAccel = (st.forwardSpeed - prevFwd) / dt;
	const float accelAlpha = (std::max)(0.25f, (std::min)(0.75f, dt / (dt + 0.06f)));
	st.forwardAccel += accelAlpha * (rawAccel - st.forwardAccel);
	const float rollAlpha = (std::max)(0.06f, (std::min)(0.40f, dt / (dt + 0.28f)));
	st.rollSinFiltered += rollAlpha * (st.pose.rightDownSin - st.rollSinFiltered);

	if (st.forwardSpeed > 90.0f)
	{
		const float slip = std::atan2(st.lateralSpeed, st.forwardSpeed) * kRadToDeg;
		st.slipAngleDeg = (std::max)(-35.0f, (std::min)(35.0f, slip));
		const float slipAlpha = (std::max)(0.08f, (std::min)(0.45f, dt / (dt + 0.18f)));
		const float clampedCrab = (std::max)(-14.0f, (std::min)(14.0f, st.slipAngleDeg));
		st.slipFilteredDeg += slipAlpha * (clampedCrab - st.slipFilteredDeg);
	}
	else
	{
		st.slipAngleDeg = 0.0f;
		st.slipFilteredDeg *= (std::max)(0.0f, 1.0f - 4.0f * dt);
	}

	const VPhysicsSteerParams sp = SteerParamsForChassis(chassis);
	st.estWheelSteer = StepEstimatedWheelSteer(
		st.estWheelSteer, st.lastSteerNorm, st.lastFwdNorm, st.forwardSpeed, dt, sp);

	// Online learner 1: Effective steering / yaw-gain scale during quasi-steady forward turns
	// (wait >= 0.45 s of steady wheel deflection so transient hull inertia never looks like understeer).
	if (st.forwardSpeed > 200.0f && std::fabs(st.estWheelSteer) > 0.30f &&
		st.lastSteerNorm * st.estWheelSteer > 0.0f)
	{
		st.steadySteerTime += dt;
		if (st.steadySteerTime >= 0.45f && std::fabs(st.yawRateDegPerSec) > 4.0f)
		{
			const float maxDeg = MaxWheelDegreesAtSpeed(st.forwardSpeed, false, sp);
			const float wheelRad = -st.estWheelSteer * maxDeg * kDegToRad; // +wheelRad = left (+yaw)
			const float expectedYawRate = (st.forwardSpeed * std::tan(wheelRad) / sp.effWheelbaseHU) * kRadToDeg;
			if (std::fabs(expectedYawRate) > 10.0f && expectedYawRate * st.yawRateDegPerSec > 0.0f)
			{
				const float ratio = (std::max)(0.60f, (std::min)(1.45f, st.yawRateDegPerSec / expectedYawRate));
				const float learnRate = (std::min)(0.10f, 0.45f * dt);
				st.yawGainScale = (std::max)(0.65f, (std::min)(1.45f,
					st.yawGainScale + learnRate * (ratio - st.yawGainScale)));
			}
		}
	}
	else
	{
		st.steadySteerTime = 0.0f;
	}

	// Online learner 2: Effective braking deceleration scale on near-flat ground.
	if (st.forwardSpeed > 150.0f && st.lastFwdNorm < -0.35f &&
		std::fabs(st.pose.uphillSin) < 0.10f && st.forwardAccel < -80.0f)
	{
		const EmpiresContextSteer::TurnProfile prof = EmpiresContextSteer::ProfileForChassis(chassis);
		const float gravityHelp = 380.0f * st.pose.uphillSin;
		const float measuredFlatDecel = -st.forwardAccel - gravityHelp;
		if (measuredFlatDecel > 90.0f && measuredFlatDecel < 950.0f && prof.brakeDecel > 50.0f)
		{
			const float ratio = (std::max)(0.65f, (std::min)(1.45f, measuredFlatDecel / prof.brakeDecel));
			const float learnRate = (std::min)(0.10f, 0.45f * dt);
			st.brakeDecelScale = (std::max)(0.65f, (std::min)(1.45f,
				st.brakeDecelScale + learnRate * (ratio - st.brakeDecelScale)));
		}
	}

	st.lastTime = now;
	st.prevX = posX;
	st.prevY = posY;
	st.prevZ = posZ;
	st.prevHeadingDeg = heading;
}

// Signed upcoming path curvature kappa (rad/HU, > 0 = left bend, < 0 = right bend) sampled ahead
// strictly along the route polyline (from origin's orthogonal projection onto the active route
// segment, NEVER using off-track origin itself as a path vertex — avoids position-feedback loops!).
inline float PreviewSignedRouteCurvature(const Vec2 origin, const float forwardSpeed,
	const EmpiresContextSteer::Point2D* route, const std::size_t count, const std::size_t first)
{
	if (route == nullptr || first + 1 >= count)
		return 0.0f;

	// Orthogonal projection of origin onto segment (route[first-1] -> route[first]) or (route[first] -> route[first+1]).
	const std::size_t segAIdx = first > 0 ? (first - 1) : first;
	const std::size_t segBIdx = first > 0 ? first : (first + 1);
	const EmpiresContextSteer::Point2D segA = route[segAIdx];
	const EmpiresContextSteer::Point2D segB = route[segBIdx];
	const float sdx = segB.x - segA.x;
	const float sdy = segB.y - segA.y;
	const float sLenSq = sdx * sdx + sdy * sdy;
	EmpiresContextSteer::Point2D startOnPath = route[first];
	std::size_t walkFrom = first + 1;
	if (sLenSq > 1.0f)
	{
		const float t = (std::max)(0.0f, (std::min)(1.0f,
			((origin.x - segA.x) * sdx + (origin.y - segA.y) * sdy) / sLenSq));
		startOnPath = {segA.x + sdx * t, segA.y + sdy * t};
		walkFrom = segBIdx;
	}

	constexpr int kMaxSimple = 24;
	EmpiresContextSteer::Point2D simple[kMaxSimple];
	const int simpleCount = EmpiresContextSteer::SimplifyRoutePolyline(
		startOnPath, route, count, walkFrom, simple, kMaxSimple, 55.0f);
	if (simpleCount < 3)
		return 0.0f;

	auto sampleAtArc = [&](const float targetArc) -> Vec2 {
		float acc = 0.0f;
		for (int i = 1; i < simpleCount; ++i)
		{
			const float dx = simple[i].x - simple[i - 1].x;
			const float dy = simple[i].y - simple[i - 1].y;
			const float seg = std::hypot(dx, dy);
			if (seg < 1.0f)
				continue;
			if (acc + seg >= targetArc)
			{
				const float u = (targetArc - acc) / seg;
				return {simple[i - 1].x + dx * u, simple[i - 1].y + dy * u};
			}
			acc += seg;
		}
		return {simple[simpleCount - 1].x, simple[simpleCount - 1].y};
	};

	const float v = (std::max)(160.0f, forwardSpeed);
	const float centerArc = (std::max)(160.0f, (std::min)(440.0f, v * 0.30f));
	const float halfChord = (std::max)(140.0f, (std::min)(280.0f, v * 0.26f));
	const Vec2 p0 = sampleAtArc((std::max)(0.0f, centerArc - halfChord));
	const Vec2 p1 = sampleAtArc(centerArc);
	const Vec2 p2 = sampleAtArc(centerArc + halfChord);

	const float ax = p1.x - p0.x;
	const float ay = p1.y - p0.y;
	const float bx = p2.x - p1.x;
	const float by = p2.y - p1.y;
	const float cx = p2.x - p0.x;
	const float cy = p2.y - p0.y;
	const float la = std::hypot(ax, ay);
	const float lb = std::hypot(bx, by);
	const float lc = std::hypot(cx, cy);
	if (la < 25.0f || lb < 25.0f || lc < 35.0f)
		return 0.0f;

	// Signed 2D cross product (A x B): > 0 left turn (CCW), < 0 right turn (CW).
	const float signedCross = ax * by - ay * bx;
	const float kappa = (2.0f * signedCross) / (la * lb * lc);
	return (std::max)(-0.0045f, (std::min)(0.0045f, kappa));
}

struct LateralControlInput
{
	int chassis = -1;
	float errDeg = 0.0f;             // Normalize(chosenYaw - headingDeg), + = left
	float forwardSpeed = 0.0f;       // Signed forward speed (HU/s)
	float yawRateDegPerSec = 0.0f;   // Measured hull yaw rate (+ = left / CCW)
	float slipAngleDeg = 0.0f;       // Measured course slip (+ = sliding left)
	float rightDownSin = 0.0f;       // Sidehill tilt (+ = right side lower, gravity pulls right)
	float previewCurvature = 0.0f;   // Signed path curvature (rad/HU, + = left)
	float dt = 0.03f;
	bool onRoute = true;
	bool tightPassage = false;
	bool hazardOverride = false;     // True when ctx-steer or cliff avoidance warped chosenYaw
	bool boosting = false;
};

struct LateralControlOutput
{
	float steerNorm = 0.0f;          // Normalized sidemove in [-1, 1] (- = turn left, + = turn right)
	float ffLeft = 0.0f;
	float pLeft = 0.0f;
	float dLeft = 0.0f;
	float rollLeft = 0.0f;
	bool restSnapped = false;        // True when snapped to 0.0f to trigger 4x faster VPhysics SteeringRest
};

// Openpilot-style lateral controller:
//   turnLeft = FF(previewCurvature) + P(errDeg) + D(pathYawRate - actualYawRate) + RollComp + Trim
//   + VPhysics SteeringRest zero-snap when unwinding wheels back toward/across neutral.
inline LateralControlOutput ComputeLateralSteer(ControlState& st, const LateralControlInput& in)
{
	LateralControlOutput out;
	const VPhysicsSteerParams sp = SteerParamsForChassis(in.chassis);
	const float vFwd = in.forwardSpeed;
	const float absSpeed = std::fabs(vFwd);
	const float clampedDt = (std::max)(0.0f, (std::min)(0.15f, in.dt));

	// Crab-angle course error (openpilot latcontrol_angle principle: because VPhysics sidemove commands
	// WHEEL ANGLE rather than rack torque, steady-state sidehill tracking requires wheelAngle == 0 at
	// the uphill crab heading heading == chosenYaw - slipFilteredDeg, NOT a permanent wheel-angle bias!).
	// Use low-pass rollSinFiltered so 0.1 s displacement bumps at 700 HU/s never cause command chatter.
	const float effRollSin = st.initialized ? st.rollSinFiltered : in.rightDownSin;
	const float camberBlend = (std::max)(0.0f, (std::min)(1.0f, (std::fabs(effRollSin) - 0.04f) / 0.10f));
	const float crabWeight = (vFwd > 120.0f && !in.tightPassage) ? (0.12f + 0.88f * camberBlend) : 0.0f;
	const float tiltCrabPreviewDeg = camberBlend * (effRollSin * 9.0f) *
		(std::max)(0.0f, 1.0f - std::fabs(st.slipFilteredDeg) / 2.2f);
	const float ctrlErrDeg = in.errDeg - crabWeight * st.slipFilteredDeg + tiltCrabPreviewDeg;
	const float absErr = std::fabs(ctrlErrDeg);
	const float deadband = in.tightPassage ? 1.1f : (1.6f - 1.15f * camberBlend);

	// 1. Lag-previewed path-intrinsic curvature feedforward.
	//    Pure-Pursuit lookahead already supplies ~55% of corner anticipation; blending ~45%
	//    path-curvature FF cancels VPhysics wheel-rate lag without cutting inside 90-deg corners.
	float ffScale = (in.onRoute && !in.hazardOverride && vFwd > 120.0f) ? 0.45f : 0.0f;
	if (absErr > 24.0f)
		ffScale *= (std::max)(0.0f, 1.0f - (absErr - 24.0f) / 24.0f);

	const float maxWheelRad = (std::max)(4.0f, MaxWheelDegreesAtSpeed(absSpeed, in.boosting, sp)) * kDegToRad;
	const float maxTan = (std::max)(0.07f, std::tan(maxWheelRad) * st.yawGainScale);
	if (ffScale > 0.01f && std::fabs(in.previewCurvature) > 1.0e-5f)
	{
		const float reqTan = in.previewCurvature * sp.effWheelbaseHU;
		out.ffLeft = (std::max)(-0.48f, (std::min)(0.48f, ffScale * (reqTan / maxTan)));
	}

	// 2. Proportional course-error feedback (crisp turn-in, speed-adapted).
	if (absErr > deadband)
	{
		const float speedBlend = (std::max)(0.0f, (std::min)(1.0f, (absSpeed - 200.0f) / 400.0f));
		const float fullLockDeg = in.tightPassage ? 27.0f : (30.0f + speedBlend * 16.0f);
		const float normErr = (std::min)(1.0f, (absErr - deadband) / (std::max)(1.0f, fullLockDeg - deadband));
		const float pMag = std::pow(normErr, 1.20f);
		out.pLeft = ctrlErrDeg > 0.0f ? pMag : -pMag;
	}

	// 3. Asymmetric convergence-envelope yaw-rate damper:
	//    Never fights active turn-in while |yawRate| is still below the non-overshooting convergence
	//    envelope (ctrlErrDeg / settleTau), so 90-deg corners stay razor-sharp; actively counter-steers
	//    ONLY when hull yaw rate exceeds the safe settling envelope (or swings the wrong way), killing
	//    high-speed overshoot and fishtailing before crossing err=0!
	if (vFwd > 140.0f)
	{
		const float pathYawRate = (in.onRoute && !in.hazardOverride)
			? (in.previewCurvature * vFwd * kRadToDeg)
			: 0.0f;
		const float relYawRate = in.yawRateDegPerSec - pathYawRate;
		const float settleTau = in.tightPassage ? 0.28f : 0.34f;
		const float allowedRate = ctrlErrDeg / settleTau;
		float overshootRate = 0.0f;
		if (ctrlErrDeg >= 0.0f)
		{
			if (relYawRate > allowedRate)
				overshootRate = relYawRate - allowedRate;
			else if (relYawRate < 0.0f)
				overshootRate = 0.55f * relYawRate;
		}
		else
		{
			if (relYawRate < allowedRate)
				overshootRate = relYawRate - allowedRate;
			else if (relYawRate > 0.0f)
				overshootRate = 0.55f * relYawRate;
		}
		const float speedDBlend = (std::max)(0.0f, (std::min)(1.0f, (vFwd - 140.0f) / 500.0f));
		const float kD = (in.tightPassage ? 0.0045f : 0.0055f) + 0.0085f * speedDBlend;
		out.dLeft = (std::max)(-0.55f, (std::min)(0.55f, -kD * overshootRate));
	}

	// 4. In angle-control mode, roll compensation acts through the crab-heading target above rather
	//    than a permanent wheel-angle bias (which would force yawRate != 0 off the centerline).
	out.rollLeft = 0.0f;
	st.lateralTrim = 0.0f;

	const float totalTurnLeft = (std::max)(-1.0f, (std::min)(1.0f,
		out.ffLeft + out.pLeft + out.dLeft + out.rollLeft + st.lateralTrim));

	// Convert +turnLeft to Empires normalized sidemove (- = left, + = right).
	float targetSteer = -totalTurnLeft;

	// 5. VPhysics SteeringRest fast-unwind optimization (0x6fb503):
	//    Snap to exact 0.0f ONLY when targetSteer is inside deadzone OR wheels are deflected far past
	//    targetSteer in the same direction (unwinding out of a bend without over-zeroing across 2 ticks).
	const float curWheel = st.estWheelSteer;
	const float t = SpeedFraction(absSpeed, sp);
	const float restStep = (sp.restRateSlow + (sp.restRateFast - sp.restRateSlow) * t) *
		sp.throttleRestMult * (std::max)(0.03f, clampedDt);
	const bool deadzoneSnap = std::fabs(targetSteer) < 0.045f && absErr <= deadband + 0.8f;
	const bool sameSignUnwind = !in.tightPassage && std::fabs(curWheel) > 0.24f &&
		(curWheel * targetSteer >= 0.0f) &&
		(std::fabs(curWheel) > std::fabs(targetSteer) + (std::max)(0.16f, restStep * 1.25f));
	if (deadzoneSnap || sameSignUnwind)
	{
		targetSteer = 0.0f;
		out.restSnapped = true;
	}
	else if (!in.tightPassage && !in.hazardOverride && absErr < 24.0f && vFwd > 220.0f)
	{
		// Fast anti-chatter clamp (~7.2 /s windup, instant unwind toward 0): 2.5x faster than legacy
		// DampRouteSteerInput so corners have zero phase lag, while filtering 1-tick terrain-bump spikes.
		const bool unwinding = (std::fabs(targetSteer) < std::fabs(st.lastSteerNorm)) &&
			(targetSteer * st.lastSteerNorm >= 0.0f);
		if (!unwinding)
		{
			const float maxStep = 7.2f * (std::max)(0.02f, clampedDt);
			targetSteer = ApproachValue(targetSteer, st.lastSteerNorm, maxStep);
		}
	}

	out.steerNorm = targetSteer;
	return out;
}

// ---------------------------------------------------------------------------
// Longitudinal Control: Slope-Compensated Braking, Arrival Profile & Lead Gap
// ---------------------------------------------------------------------------

// Effective braking deceleration (HU/s^2) factoring in hull pitch (uphillSin) and learned brake scale.
// Downhill (uphillSin < 0) reduces usable decel so curves, crests, and pads brake earlier;
// uphill (uphillSin > 0) increases decel so climbs do not brake prematurely.
inline float EffectiveBrakeDecel(const int chassis, const ControlState& st)
{
	const EmpiresContextSteer::TurnProfile prof = EmpiresContextSteer::ProfileForChassis(chassis);
	const float flatDecel = prof.brakeDecel * st.brakeDecelScale;
	const float slopeTerm = 380.0f * st.pose.uphillSin;
	return (std::max)(115.0f, (std::min)(flatDecel * 1.40f, flatDecel + slopeTerm));
}

// Smooth kinematic arrival speed cap v_cap(d) = sqrt(v_end^2 + 2 * a_eff * max(0, d - stopRadius))
// replacing abrupt bang-bang braking thresholds near padEntry, cvGoal, and hold stands.
inline float ComputeArrivalSpeedCap(const float distToStopGoal, const float stopRadius,
	const float endSpeed, const float effectiveBrakeDecel, const float previewWindowHU = 780.0f)
{
	if (distToStopGoal > stopRadius + previewWindowHU)
		return 0.0f;
	if (distToStopGoal <= stopRadius)
		return (std::max)(0.0f, endSpeed);
	const float decel = (std::max)(110.0f, effectiveBrakeDecel * 0.88f);
	const float brakeDist = (std::max)(0.0f, distToStopGoal - stopRadius);
	return std::sqrt(endSpeed * endSpeed + 2.0f * decel * brakeDist);
}

// Time-gap + relative-velocity speed cap when following a friendly vehicle in the same lane
// (openpilot longitudinal lead-follow style; avoids 260/380 HU stop-and-go accordion braking).
inline float ComputeLeadFollowSpeedCap(const float gapDistHU, const float selfSpeed,
	const float leaderSpeed, const float effectiveBrakeDecel)
{
	if (gapDistHU >= 680.0f || gapDistHU <= 0.0f)
		return 0.0f;
	constexpr float kStandstillGapHU = 225.0f;
	constexpr float kTimeGapSec = 0.50f;
	const float desiredGap = kStandstillGapHU + kTimeGapSec * (std::max)(0.0f, leaderSpeed);
	if (gapDistHU <= kStandstillGapHU)
		return 0.0f;
	const float freeDist = (std::max)(0.0f, gapDistHU - desiredGap);
	const float leadFloor = (std::max)(0.0f, leaderSpeed);
	const float decel = (std::max)(120.0f, effectiveBrakeDecel * 0.85f);
	const float cap = std::sqrt(leadFloor * leadFloor + 2.0f * decel * freeDist);
	// Mild proportional damping when closing faster than the leader inside desiredGap + 140 HU.
	if (gapDistHU < desiredGap + 140.0f && selfSpeed > leadFloor)
	{
		const float blend = (std::max)(0.0f, (gapDistHU - kStandstillGapHU) /
			(std::max)(40.0f, desiredGap + 140.0f - kStandstillGapHU));
		return (std::min)(cap, leadFloor * blend + cap * (1.0f - blend));
	}
	return cap;
}

// VPhysics-aware longitudinal speed tracker mapping (desiredThrottle, forwardSpeed, speedCap, uphillSin)
// into normalized forwardmove [-1, 1] while honoring the 0.25 VPhysics throttle/brake floor and
// uphill gravity feedforward (never dropping to 0 coast on a climb where the tank would stall).
inline float TrackSpeedCapVPhysics(const float desiredThrottle, const float forwardSpeed,
	const float speedCap, const float uphillSin, const bool tightPassage)
{
	if (speedCap <= 0.0f || desiredThrottle < 0.0f)
		return desiredThrottle;

	// Never cut throttle at near-stall speed unless speedCap itself demands a full stop (< 35 HU/s).
	if (speedCap >= 35.0f && forwardSpeed < 80.0f)
		return desiredThrottle;

	// Downhill shrinks the coast band to ~4 HU/s (gravity accelerates during coast); uphill widens it.
	const float baseCoast = tightPassage ? 16.0f : 34.0f;
	const float slopeCoastAdj = uphillSin < 0.0f
		? (std::max)(-30.0f, uphillSin * 150.0f)
		: (std::min)(28.0f, uphillSin * 95.0f);
	const float coastBand = (std::max)(4.0f, baseCoast + slopeCoastAdj);
	const float excess = forwardSpeed - speedCap;

	if (excess > coastBand)
	{
		const float over = excess - coastBand;
		const float downhillBoost = uphillSin < -0.05f ? (-uphillSin * 0.55f) : 0.0f;
		const float brake = (std::min)(0.92f,
			kVPhysicsMinThrottle + 0.06f + (over / 150.0f) * 0.56f + downhillBoost);
		return -brake;
	}

	// Uphill climbing (> ~4.5 deg): keep positive climbing throttle instead of coasting to a stall.
	const float climbFeedforward = uphillSin > 0.08f
		? (std::min)(0.75f, kVPhysicsMinThrottle + uphillSin * 1.35f)
		: 0.0f;

	if (excess >= -12.0f)
	{
		if (speedCap < 25.0f && forwardSpeed > 35.0f)
			return -0.45f;
		return (std::min)(desiredThrottle, climbFeedforward);
	}

	// Smooth acceleration ramp mapped onto VPhysics's real [0.25, 1.0] active throttle range.
	const float deficit = -excess;
	const float frac = (std::min)(1.0f, deficit / 135.0f);
	const float vphysThrottle = kVPhysicsMinThrottle + frac * (1.0f - kVPhysicsMinThrottle);
	const float targetCmd = (std::max)(climbFeedforward, vphysThrottle);
	return (std::min)(desiredThrottle, targetCmd);
}

// Stricter boost eligibility accounting for VPhysics's 5-deg degreesBoost steering limit.
inline bool ShouldCruiseBoostV2(const EmpiresContextSteer::CruiseBoostInput& in,
	const float absYawRateDegPerSec, const float absPreviewCurvature)
{
	if (!EmpiresContextSteer::ShouldCruiseBoost(in))
		return false;
	return in.absHeadingErrDeg <= 5.0f && absYawRateDegPerSec <= 14.0f && absPreviewCurvature <= 0.00055f;
}

// ---------------------------------------------------------------------------
// Wheeled / Non-Pivot Vehicle Turnaround Arbitration (!pivots: Jeep, APC, Light, AFV)
// Replaces 57/89 needless open-ground reverse back-turns on emp_coast with smooth
// forward ROLLING_ARC U-turns when turn-side room exists, and curved-arc K-Turns when cramped.
// ---------------------------------------------------------------------------
enum class WheeledTurnAction : std::uint8_t
{
	NORMAL_STEER = 0,
	ROLLING_UTURN = 1,
	START_KTURN = 2,
	LEGACY_BACK_TURN = 3
};

struct WheeledTurnInput
{
	bool pivots = false;
	bool commanderCV = false;
	bool onRoute = true;
	bool headingSafe = true;
	bool rearSafe = true;
	bool headingObstacleClose = false;
	bool atPassage = false;
	bool kTurnAllowed = true;
	bool kTurnCooldownReady = true;
	float errDeg = 0.0f;          // chosenYaw - heading (+ = turn left)
	float rawRouteErrDeg = 0.0f;  // desiredYaw - heading
	float forwardSpeed = 0.0f;
	float minTurnRadiusHU = 280.0f;
	float vehicleWidth = 160.0f;
	float frontClearHU = 420.0f;
	float rearClearHU = 420.0f;
	float leftClearHU = 360.0f;
	float rightClearHU = 360.0f;
};

inline WheeledTurnAction EvaluateWheeledTurnAction(const WheeledTurnInput& in)
{
	if (in.pivots)
		return WheeledTurnAction::NORMAL_STEER;

	const float absErr = std::fabs(in.errDeg);
	if (in.commanderCV)
	{
		const float cvAngle = (in.onRoute && in.forwardSpeed < 60.0f) ? 90.0f : 110.0f;
		const bool edgeBlocked = !in.headingSafe && in.forwardSpeed < 40.0f && absErr > 35.0f;
		return (absErr > cvAngle || edgeBlocked)
			? WheeledTurnAction::LEGACY_BACK_TURN
			: WheeledTurnAction::NORMAL_STEER;
	}

	if (absErr <= 68.0f && in.headingSafe)
		return WheeledTurnAction::NORMAL_STEER;

	// Turn-side clearance (errDeg > 0 turns LEFT, errDeg < 0 turns RIGHT).
	const float turnSideClear = in.errDeg >= 0.0f ? in.leftClearHU : in.rightClearHU;
	const float oppSideClear = in.errDeg >= 0.0f ? in.rightClearHU : in.leftClearHU;
	const float reqFront = (std::max)(250.0f, (std::min)(370.0f, in.minTurnRadiusHU * 1.12f));
	const float reqSide = (std::max)(230.0f, (std::min)(350.0f, in.minTurnRadiusHU * 1.08f));

	// 1. Open terrain / wide road: carve a continuous forward rolling arc instead of stopping & reversing
	//    (including from a standstill when 300+ HU open room exists ahead and on the turn side!).
	if (in.headingSafe && !in.headingObstacleClose && !in.atPassage &&
		in.forwardSpeed >= -15.0f &&
		in.frontClearHU >= reqFront &&
		turnSideClear >= reqSide &&
		oppSideClear >= in.vehicleWidth * 0.42f)
	{
		return WheeledTurnAction::ROLLING_UTURN;
	}

	// 2. Cramped road / obstacle ahead / unsafe edge ahead: launch curved-arc 3-point K-Turn!
	const bool edgeBlocked = !in.headingSafe && in.forwardSpeed < 60.0f && absErr > 35.0f;
	const bool sharpBlocked = (absErr >= 95.0f) ||
		(in.headingObstacleClose && absErr >= 55.0f && in.forwardSpeed < 180.0f) ||
		edgeBlocked;
	if (!sharpBlocked)
		return WheeledTurnAction::NORMAL_STEER;

	const bool hasKTurnRoom = (in.rearSafe && in.rearClearHU >= 145.0f) ||
		(in.headingSafe && in.frontClearHU >= 145.0f);
	if (in.kTurnAllowed && in.kTurnCooldownReady && hasKTurnRoom && in.forwardSpeed < 240.0f)
		return WheeledTurnAction::START_KTURN;

	if (absErr > 110.0f || edgeBlocked)
		return WheeledTurnAction::LEGACY_BACK_TURN;

	return WheeledTurnAction::NORMAL_STEER;
}

// Record one active forward-cruising tick into 33-Hz telemetry accumulators.
inline void RecordDrivingTelemetryTick(ControlState& st, const float now, const float forwardSpeed,
	const float errDeg, const float steerNorm, const float forwardCmdNorm)
{
	st.lastSteerNorm = steerNorm;
	st.lastFwdNorm = forwardCmdNorm;
	if (forwardSpeed < 100.0f || forwardCmdNorm <= 0.0f)
		return;

	++st.telemTicks;
	st.telemSpeedSum += forwardSpeed;
	st.telemAbsErrSum += std::fabs(errDeg);

	if (std::fabs(steerNorm) > 0.18f)
	{
		if (std::fabs(st.telemLastNonZeroSteer) > 0.18f && (steerNorm * st.telemLastNonZeroSteer) < 0.0f)
			++st.telemSteerFlips;
		st.telemLastNonZeroSteer = steerNorm;
	}

	if (st.telemTicks > 1 && (errDeg * st.telemPrevErrDeg) < 0.0f &&
		(std::fabs(errDeg) + std::fabs(st.telemPrevErrDeg)) > 6.0f)
	{
		st.telemCrossedAt = now;
	}
	if (st.telemCrossedAt > 0.0f && (now - st.telemCrossedAt) <= 1.2f && std::fabs(errDeg) > 12.0f)
		++st.telemOvershootTicks;

	st.telemPrevErrDeg = errDeg;
}

} // namespace EmpiresVehicleControl
