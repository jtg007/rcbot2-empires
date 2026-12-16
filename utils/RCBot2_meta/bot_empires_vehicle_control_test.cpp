// Offline unit & closed-loop VPhysics simulation tests for bot_empires_vehicle_control.h.
// Simulates real Empires server_srv.so CFourWheelVehiclePhysics dynamics:
//   - +Y vehicle model forward axis (pitchX = sidehill roll, rollZ = uphill pitch)
//   - Asymmetric SteeringTurnAnalog (0.85..3.5 /s) vs SteeringRest (sidemove == 0 -> 3..8 /s)
//   - brakeSteeringRateFactor = 6x, degreesSlow -> degreesFast -> degreesBoost (5 deg)
//   - 0.25 minimum throttle/brake step, hull rotational inertia, and lateral tire/slope slip.

#include "bot_empires_vehicle_control.h"
#include "bot_empires_vehicle_highway.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		std::exit(1);
	}
}

struct SimVehicle
{
	int chassis = 2; // NF Light Tank by default
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float yawYDeg = -90.0f;  // heading = yawY + 90 = 0 deg (+X)
	float pitchXDeg = 0.0f;  // +Y-model roll (right side down when > 0)
	float rollZDeg = 0.0f;   // +Y-model pitch (nose uphill when > 0)

	float fwdSpeed = 0.0f;
	float latSpeed = 0.0f;   // + = sliding left
	float yawRateDeg = 0.0f; // + = turning left (CCW)
	float wheelSteer = 0.0f; // VPhysics m_flSteering in [-1, 1] (+ = right, - = left)
	float maxEngineSpeed = 760.0f;
	float engineAccel = 430.0f;
	float trueYawScale = 1.0f;
	float trueBrakeScale = 1.0f;

	float headingDeg() const
	{
		return EmpiresContextSteer::Normalize(yawYDeg + 90.0f);
	}

	void setHeadingDeg(float h)
	{
		yawYDeg = EmpiresContextSteer::Normalize(h - 90.0f);
	}

	// Step 1 physics tick (66 Hz) matching server_srv.so CFourWheelVehiclePhysics.
	void stepPhysics(float dt, float cmdFwdNorm, float cmdSteerNorm, bool boost = false)
	{
		using namespace EmpiresVehicleControl;
		const VPhysicsSteerParams sp = SteerParamsForChassis(chassis);
		const EmpiresContextSteer::TurnProfile prof = EmpiresContextSteer::ProfileForChassis(chassis);
		const HullPose3D pose = ExtractHullPose3D(pitchXDeg, yawYDeg, rollZDeg);

		// 1. Update wheel steering angle via exact SteeringTurnAnalog / SteeringRest split.
		wheelSteer = StepEstimatedWheelSteer(wheelSteer, cmdSteerNorm, cmdFwdNorm, fwdSpeed, dt, sp);

		// 2. Longitudinal VPhysics: 0.25 minimum throttle/brake step + turnThrottleReduce + slope gravity.
		float accel = 0.0f;
		if (cmdFwdNorm > 1.0e-4f)
		{
			float throt = (std::max)(kVPhysicsMinThrottle, (std::min)(1.0f, cmdFwdNorm));
			// turnThrottleReduce (~0.10..0.20 when wheels deflected)
			throt *= (1.0f - 0.14f * std::fabs(wheelSteer));
			const float topSpd = boost ? maxEngineSpeed * 1.25f : maxEngineSpeed;
			const float load = (std::max)(0.0f, 1.0f - fwdSpeed / topSpd);
			accel += throt * engineAccel * (0.35f + 0.65f * load);
		}
		else if (cmdFwdNorm < -1.0e-4f)
		{
			const float brk = (std::max)(kVPhysicsMinThrottle, (std::min)(1.0f, -cmdFwdNorm));
			if (fwdSpeed > 8.0f)
				accel -= brk * (prof.brakeDecel * 1.35f * trueBrakeScale);
			else
				accel -= brk * 220.0f;
		}
		// Rolling resistance & longitudinal slope gravity (g_eff ~ 380 HU/s^2 on wheels)
		accel -= fwdSpeed * 0.18f;
		accel -= 380.0f * pose.uphillSin;

		fwdSpeed += accel * dt;
		if (fwdSpeed > maxEngineSpeed * 1.3f)
			fwdSpeed = maxEngineSpeed * 1.3f;

		// 3. Lateral bicycle dynamics with rotational inertia & tire/camber slip.
		const float maxWheelDeg = MaxWheelDegreesAtSpeed(fwdSpeed, boost, sp);
		const float wheelRad = -wheelSteer * maxWheelDeg * kDegToRad; // + = left
		const float targetYawRate = (fwdSpeed * std::tan(wheelRad) / sp.effWheelbaseHU) *
			kRadToDeg * trueYawScale;
		// Hull angular inertia (~90 ms lag on top of wheel steering rate)
		const float yawAlpha = (std::min)(1.0f, dt / (dt + 0.085f));
		yawRateDeg += yawAlpha * (targetYawRate - yawRateDeg);

		// Sidehill gravity pulls toward lower flank (-rightDownSin = left acceleration) + centrifugal slip.
		const float sideGravityAccel = -360.0f * pose.rightDownSin;
		const float centrifugalSlip = -0.14f * fwdSpeed * (yawRateDeg * kDegToRad);
		const float tireCorneringRestore = -4.2f * latSpeed;
		latSpeed += (sideGravityAccel + centrifugalSlip + tireCorneringRestore) * dt;

		setHeadingDeg(headingDeg() + yawRateDeg * dt);
		const float hRad = headingDeg() * kDegToRad;
		const float ch = std::cos(hRad);
		const float sh = std::sin(hRad);
		const float vx = fwdSpeed * ch - latSpeed * sh;
		const float vy = fwdSpeed * sh + latSpeed * ch;
		x += vx * dt;
		y += vy * dt;
	}
};

struct TrackMetrics
{
	float rmsCrossTrackHU = 0.0f;
	float maxCrossTrackHU = 0.0f;
	int steerFlips = 0;
	float finishTimeSec = 0.0f;
	float meanSpeed = 0.0f;
};

float CrossTrackToPolyline(float px, float py, const std::vector<EmpiresContextSteer::Point2D>& pts)
{
	float bestSq = 1.0e18f;
	for (std::size_t i = 0; i + 1 < pts.size(); ++i)
	{
		const float dSq = EmpiresContextSteer::PointToSegmentDistSq({px, py}, pts[i], pts[i + 1]);
		if (dSq < bestSq)
			bestSq = dSq;
	}
	return std::sqrt(bestSq);
}

TrackMetrics RunPolylineSimulation(const std::vector<EmpiresContextSteer::Point2D>& route,
	bool useV2, int chassis, float startSpeed, float pitchXRollDeg, float rollZPitchDeg,
	float thinkPeriodSec = 0.0303f, float maxSimSec = 14.0f)
{
	SimVehicle sim;
	sim.chassis = chassis;
	sim.x = route.front().x;
	sim.y = route.front().y;
	sim.fwdSpeed = startSpeed;
	sim.pitchXDeg = pitchXRollDeg;
	sim.rollZDeg = rollZPitchDeg;
	const float initYaw = std::atan2(route[1].y - route[0].y, route[1].x - route[0].x) * 180.0f / 3.14159265f;
	sim.setHeadingDeg(initYaw);

	EmpiresVehicleControl::ControlState ctrl;
	EmpiresVehicleHighway::LaneDriveState legacyLane;

	std::size_t routeIdx = 1;
	float lastSampleAt = -1.0f;
	float legacyX = sim.x, legacyY = sim.y, legacyVx = startSpeed, legacyVy = 0.0f;
	float nextThinkAt = 0.0f;
	float cmdFwd = 1.0f;
	float cmdSteer = 0.0f;

	double sqSum = 0.0;
	int samples = 0;
	float maxCte = 0.0f;
	float lastNonZeroSteer = 0.0f;
	int flips = 0;
	double speedSum = 0.0;
	float finishTime = maxSimSec;

	constexpr float kPhysDt = 1.0f / 66.0f;
	for (float now = 0.0f; now <= maxSimSec; now += kPhysDt)
	{
		if (now >= nextThinkAt)
		{
			const float thinkDt = nextThinkAt > 0.0f ? thinkPeriodSec : 0.03f;
			nextThinkAt += thinkPeriodSec;

			EmpiresVehicleControl::UpdateKinematics(
				ctrl, now, chassis, sim.x, sim.y, sim.z, sim.pitchXDeg, sim.yawYDeg, sim.rollZDeg);

			if (lastSampleAt < 0.0f || (now - lastSampleAt) >= 0.10f)
			{
				if (lastSampleAt >= 0.0f)
				{
					const float ldt = now - lastSampleAt;
					legacyVx = (sim.x - legacyX) / ldt;
					legacyVy = (sim.y - legacyY) / ldt;
				}
				legacyX = sim.x;
				legacyY = sim.y;
				lastSampleAt = now;
			}

			const float heading = sim.headingDeg();
			const float hRad = heading * 3.14159265f / 180.0f;
			const float legacySpd = std::hypot(legacyVx, legacyVy);
			const float legacyFwdSpd = legacyVx * std::cos(hRad) + legacyVy * std::sin(hRad);
			const float spd = useV2 ? ctrl.speed2D : legacySpd;
			const float fwdSpd = useV2 ? ctrl.forwardSpeed : legacyFwdSpd;

			while (routeIdx + 1 < route.size())
			{
				const float d = std::hypot(route[routeIdx].x - sim.x, route[routeIdx].y - sim.y);
				const float sx = route[routeIdx + 1].x - route[routeIdx].x;
				const float sy = route[routeIdx + 1].y - route[routeIdx].y;
				const float tx = route[routeIdx].x - sim.x;
				const float ty = route[routeIdx].y - sim.y;
				if (d < 160.0f || (tx * sx + ty * sy < 0.0f && d < 450.0f))
					++routeIdx;
				else
					break;
			}

			const float pursuitR = EmpiresContextSteer::PurePursuitLookaheadDistance(spd, false);
			EmpiresContextSteer::Point2D ppTarget = route[routeIdx];
			(void)EmpiresContextSteer::ComputePurePursuitTarget(
				{sim.x, sim.y}, route.data(), route.size(), routeIdx, route.size() - 1, pursuitR, ppTarget);

			const float chosenYaw = std::atan2(ppTarget.y - sim.y, ppTarget.x - sim.x) * 180.0f / 3.14159265f;
			const float errDeg = EmpiresContextSteer::Normalize(chosenYaw - heading);

			EmpiresContextSteer::TurnProfile prof = EmpiresContextSteer::ProfileForChassis(chassis);
			float brakeDecel = prof.brakeDecel;
			if (useV2)
			{
				brakeDecel = EmpiresVehicleControl::EffectiveBrakeDecel(chassis, ctrl);
				prof.lateralAccel *= (std::max)(0.68f, (std::min)(1.25f, ctrl.yawGainScale));
			}
			const float curveCap = EmpiresContextSteer::PolylineCurveSpeed(
				{sim.x, sim.y}, route.data(), route.size(), routeIdx, prof, brakeDecel);
			const float errCap = EmpiresContextSteer::HeadingErrorSpeedCap(std::fabs(errDeg), prof);
			float effCap = curveCap;
			if (errCap > 0.0f)
				effCap = effCap > 0.0f ? (std::min)(effCap, errCap) : errCap;

			if (useV2)
			{
				const float kappa = EmpiresVehicleControl::PreviewSignedRouteCurvature(
					{sim.x, sim.y}, fwdSpd, route.data(), route.size(), routeIdx);
				EmpiresVehicleControl::LateralControlInput latIn;
				latIn.chassis = chassis;
				latIn.errDeg = errDeg;
				latIn.forwardSpeed = fwdSpd;
				latIn.yawRateDegPerSec = ctrl.yawRateDegPerSec;
				latIn.slipAngleDeg = ctrl.slipAngleDeg;
				latIn.rightDownSin = ctrl.pose.rightDownSin;
				latIn.previewCurvature = kappa;
				latIn.dt = thinkDt;
				latIn.onRoute = true;
				cmdSteer = EmpiresVehicleControl::ComputeLateralSteer(ctrl, latIn).steerNorm;
				cmdFwd = effCap > 0.0f
					? EmpiresVehicleControl::TrackSpeedCapVPhysics(1.0f, fwdSpd, effCap, ctrl.pose.uphillSin, false)
					: 1.0f;
			}
			else
			{
				const float rawSteer = EmpiresContextSteer::SmoothSteerInput(errDeg, spd, false);
				cmdSteer = EmpiresVehicleHighway::DampRouteSteerInput(
					rawSteer, errDeg, spd, false, false, now, legacyLane);
				cmdFwd = effCap > 0.0f
					? EmpiresContextSteer::RegulateCurveThrottle(1.0f, fwdSpd, effCap, false)
					: 1.0f;
			}

			EmpiresVehicleControl::RecordDrivingTelemetryTick(ctrl, now, fwdSpd, errDeg, cmdSteer, cmdFwd);
			if (std::fabs(cmdSteer) > 0.18f)
			{
				if (std::fabs(lastNonZeroSteer) > 0.18f && cmdSteer * lastNonZeroSteer < 0.0f)
					++flips;
				lastNonZeroSteer = cmdSteer;
			}
		}

		sim.stepPhysics(kPhysDt, cmdFwd, cmdSteer, false);
		const float cte = CrossTrackToPolyline(sim.x, sim.y, route);
		sqSum += static_cast<double>(cte) * static_cast<double>(cte);
		if (cte > maxCte)
			maxCte = cte;
		speedSum += sim.fwdSpeed;
		++samples;

		if (std::hypot(sim.x - route.back().x, sim.y - route.back().y) < 180.0f)
		{
			finishTime = now;
			break;
		}
	}

	TrackMetrics m;
	m.rmsCrossTrackHU = samples > 0 ? static_cast<float>(std::sqrt(sqSum / samples)) : 0.0f;
	m.maxCrossTrackHU = maxCte;
	m.steerFlips = flips;
	m.finishTimeSec = finishTime;
	m.meanSpeed = samples > 0 ? static_cast<float>(speedSum / samples) : 0.0f;
	return m;
}

void TestHullPose3DAxisConvention()
{
	using namespace EmpiresVehicleControl;
	// Flat hull facing world +X => yawY = -90 deg (heading = yawY + 90 = 0 deg).
	const HullPose3D flat = ExtractHullPose3D(0.0f, -90.0f, 0.0f);
	Expect(std::fabs(flat.headingDeg - 0.0f) < 0.01f, "CTRL-1a: flat heading = yawY + 90");
	Expect(std::fabs(flat.fwdX - 1.0f) < 0.01f && std::fabs(flat.fwdY) < 0.01f, "CTRL-1b: +Y model faces +X at yaw=-90");
	Expect(std::fabs(flat.uphillSin) < 1.0e-4f && std::fabs(flat.rightDownSin) < 1.0e-4f, "CTRL-1c: flat zero tilt");

	// Positive pitchX (+15 deg) rotates local +X (vehicle RIGHT) downward => rightDownSin > 0, uphillSin == 0!
	const HullPose3D sidehill = ExtractHullPose3D(15.0f, 35.0f, 0.0f);
	Expect(sidehill.rightDownSin > 0.25f && std::fabs(sidehill.uphillSin) < 1.0e-4f,
		"CTRL-1d: pitchX maps strictly to sidehill roll (rightDownSin), NOT uphill pitch");

	// Positive rollZ (+15 deg) pitches local +Y (vehicle NOSE) upward => uphillSin > 0, rightDownSin == 0!
	const HullPose3D uphill = ExtractHullPose3D(0.0f, 35.0f, 15.0f);
	Expect(uphill.uphillSin > 0.25f && std::fabs(uphill.rightDownSin) < 1.0e-4f,
		"CTRL-1e: rollZ maps strictly to longitudinal uphillSin, NOT sidehill roll");
}

void TestSteeringRestFastUnwindAndChicane()
{
	// High-speed S-chicane & lane recovery (NF Light Tank starting off-axis at 680 HU/s):
	// Build a 6500-HU highway with a smooth S-bend in the middle.
	std::vector<EmpiresContextSteer::Point2D> chicane;
	for (int i = 0; i <= 26; ++i)
	{
		const float x = static_cast<float>(i) * 250.0f;
		float y = 0.0f;
		if (x > 1000.0f && x <= 2500.0f)
		{
			const float u = (x - 1000.0f) / 1500.0f;
			y = 420.0f * (u * u * (3.0f - 2.0f * u));
		}
		else if (x > 2500.0f && x <= 4250.0f)
		{
			const float u = (x - 2500.0f) / 1750.0f;
			y = 420.0f * (1.0f - u * u * (3.0f - 2.0f * u));
		}
		chicane.push_back({x, y});
	}

	const TrackMetrics legacy = RunPolylineSimulation(chicane, false, 2, 650.0f, 0.0f, 0.0f, 0.0303f, 13.0f);
	const TrackMetrics v2     = RunPolylineSimulation(chicane, true,  2, 650.0f, 0.0f, 0.0f, 0.0303f, 13.0f);

	Expect(v2.rmsCrossTrackHU < legacy.rmsCrossTrackHU,
		"CTRL-2a: V2 reduces high-speed S-chicane RMS cross-track error vs legacy");
	Expect(v2.maxCrossTrackHU < legacy.maxCrossTrackHU,
		"CTRL-2b: V2 reduces peak chicane overshoot vs legacy");
	Expect(v2.steerFlips <= 2 && v2.finishTimeSec < legacy.finishTimeSec,
		"CTRL-2c: V2 finishes S-chicane faster with at most the 2 physical S-bend direction changes");

	// 90-degree fast corner test: curvature feedforward + envelope yaw-rate damping cuts overshoot >30%.
	std::vector<EmpiresContextSteer::Point2D> corner;
	for (int i = 0; i <= 8; ++i)
		corner.push_back({static_cast<float>(i) * 250.0f, 0.0f});
	corner.push_back({2220.0f, 80.0f});
	corner.push_back({2370.0f, 230.0f});
	for (int i = 2; i <= 10; ++i)
		corner.push_back({2450.0f, static_cast<float>(i) * 250.0f});
	const TrackMetrics cLeg = RunPolylineSimulation(corner, false, 2, 650.0f, 0.0f, 0.0f, 0.0303f, 14.0f);
	const TrackMetrics cV2  = RunPolylineSimulation(corner, true,  2, 650.0f, 0.0f, 0.0f, 0.0303f, 14.0f);
	Expect(cV2.rmsCrossTrackHU < cLeg.rmsCrossTrackHU * 0.72f && cV2.steerFlips == 0,
		"CTRL-2e: V2 cuts 90-deg corner RMS cross-track error by >28% with 0 fishtail flips");

	// Also verify 4x timescale (dt = 0.1212 s, ~8.25 Hz think) remains completely stable!
	const TrackMetrics v2Timescale4 = RunPolylineSimulation(chicane, true, 2, 650.0f, 0.0f, 0.0f, 0.1212f, 13.0f);
	Expect(v2Timescale4.finishTimeSec < 12.5f && v2Timescale4.maxCrossTrackHU < 240.0f,
		"CTRL-2d: V2 stays numerically stable and reaches goal cleanly at DEV_TIMESCALE=4 (~8 Hz)");
}

void TestSidehillRollCompensation()
{
	// Straight 5000-HU road on a 14-deg sidehill bank (pitchX = +14 deg -> gravity pulls right).
	std::vector<EmpiresContextSteer::Point2D> road;
	for (int i = 0; i <= 20; ++i)
		road.push_back({static_cast<float>(i) * 250.0f, 0.0f});

	const TrackMetrics legacy = RunPolylineSimulation(road, false, 1, 480.0f, 14.0f, 0.0f, 0.0303f, 12.0f);
	const TrackMetrics v2     = RunPolylineSimulation(road, true,  1, 480.0f, 14.0f, 0.0f, 0.0303f, 12.0f);

	Expect(v2.rmsCrossTrackHU < legacy.rmsCrossTrackHU * 0.72f,
		"CTRL-3: V2 sidehill roll compensation + drift trim cuts sidehill lateral drift by >28%");
}

void TestDownhillCornerAndUphillClimbLongitudinal()
{
	using namespace EmpiresVehicleControl;
	ControlState flatSt, downhillSt, uphillSt;
	flatSt.pose = ExtractHullPose3D(0.0f, 0.0f, 0.0f);
	downhillSt.pose = ExtractHullPose3D(0.0f, 0.0f, -15.0f); // 15 deg downhill
	uphillSt.pose = ExtractHullPose3D(0.0f, 0.0f, +14.0f);   // 14 deg uphill

	const float flatDecel = EffectiveBrakeDecel(5, flatSt);
	const float downDecel = EffectiveBrakeDecel(5, downhillSt);
	const float upDecel   = EffectiveBrakeDecel(5, uphillSt);
	Expect(downDecel < flatDecel - 60.0f, "CTRL-4a: downhill pitch reduces effective brake decel");
	Expect(upDecel > flatDecel + 40.0f, "CTRL-4b: uphill pitch increases effective brake decel");

	// Uphill climbing near speedCap must retain positive climbing throttle (>= 0.25) instead of 0 coast!
	const float uphillCmd = TrackSpeedCapVPhysics(1.0f, 298.0f, 300.0f, uphillSt.pose.uphillSin, false);
	const float legacyCmd = EmpiresContextSteer::RegulateCurveThrottle(1.0f, 298.0f, 300.0f, false);
	Expect(legacyCmd == 0.0f && uphillCmd >= kVPhysicsMinThrottle,
		"CTRL-4c: uphill speed regulation keeps >= 0.25 climb torque where legacy drops to 0 coast");

	// Any positive non-zero forward command maps >= 0.25 VPhysics minimum throttle floor.
	const float gentleRamp = TrackSpeedCapVPhysics(1.0f, 260.0f, 300.0f, 0.0f, false);
	Expect(gentleRamp >= kVPhysicsMinThrottle, "CTRL-4d: gentle acceleration honors 0.25 VPhysics throttle floor");

	// Smooth arrival cap decelerates monotonically to endSpeed at stopRadius.
	const float farCap = ComputeArrivalSpeedCap(600.0f, 65.0f, 140.0f, flatDecel, 680.0f);
	const float midCap = ComputeArrivalSpeedCap(250.0f, 65.0f, 140.0f, flatDecel, 680.0f);
	const float atCap  = ComputeArrivalSpeedCap(60.0f,  65.0f, 140.0f, flatDecel, 680.0f);
	Expect(farCap > midCap && midCap > atCap && std::fabs(atCap - 140.0f) < 1.0f,
		"CTRL-4e: arrival speed cap ramps smoothly down to target entry speed");
}

void TestColumnLeadFollowAndWheeledTurnaroundAndOnlineLearner()
{
	using namespace EmpiresVehicleControl;
	// 1. Lead vehicle time-gap following: fast tank (550 HU/s) behind a 300 HU/s leader at 340 HU
	//    slows smoothly toward ~300 HU/s instead of slamming -0.45 brake or 0 coast oscillation.
	const float capClose = ComputeLeadFollowSpeedCap(320.0f, 520.0f, 300.0f, 280.0f);
	Expect(capClose >= 240.0f && capClose <= 350.0f,
		"CTRL-5a: lead follow speed cap matches leader velocity smoothly at desired headway");
	const float capStopped = ComputeLeadFollowSpeedCap(210.0f, 180.0f, 0.0f, 280.0f);
	Expect(capStopped == 0.0f, "CTRL-5b: lead follow commands full stop inside standstill gap");

	// 2. Wheeled turnaround arbitration (!pivots):
	WheeledTurnInput wOpen;
	wOpen.pivots = false;
	wOpen.commanderCV = false;
	wOpen.headingSafe = true;
	wOpen.rearSafe = true;
	wOpen.errDeg = 132.0f;
	wOpen.rawRouteErrDeg = 132.0f;
	wOpen.forwardSpeed = 165.0f;
	wOpen.minTurnRadiusHU = 260.0f;
	wOpen.frontClearHU = 420.0f;
	wOpen.leftClearHU = 380.0f;
	wOpen.rightClearHU = 360.0f;
	Expect(EvaluateWheeledTurnAction(wOpen) == WheeledTurnAction::ROLLING_UTURN,
		"CTRL-5c: moving wheeled vehicle on open ground carves a ROLLING_UTURN instead of stopping to reverse");

	WheeledTurnInput wTight = wOpen;
	wTight.frontClearHU = 150.0f;
	wTight.leftClearHU = 140.0f;
	wTight.headingObstacleClose = true;
	wTight.forwardSpeed = 90.0f;
	Expect(EvaluateWheeledTurnAction(wTight) == WheeledTurnAction::START_KTURN,
		"CTRL-5d: cramped wheeled vehicle facing away launches curved-arc START_KTURN");

	WheeledTurnInput wCv = wTight;
	wCv.commanderCV = true;
	Expect(EvaluateWheeledTurnAction(wCv) == WheeledTurnAction::LEGACY_BACK_TURN,
		"CTRL-5e: Commander CV preserves conservative LEGACY_BACK_TURN rule");

	// 3. Online learner adapts yawGainScale when driving an understeering heavy chassis (trueYawScale = 0.72).
	SimVehicle heavy;
	heavy.chassis = 5;
	heavy.fwdSpeed = 380.0f;
	heavy.trueYawScale = 0.72f;
	heavy.trueBrakeScale = 1.25f;
	ControlState learnSt;
	constexpr float dt = 0.03f;
	for (int step = 0; step < 65; ++step)
	{
		const float now = static_cast<float>(step) * dt;
		UpdateKinematics(learnSt, now, heavy.chassis, heavy.x, heavy.y, 0.0f, 0.0f, heavy.yawYDeg, 0.0f);
		RecordDrivingTelemetryTick(learnSt, now, heavy.fwdSpeed, 25.0f, -0.75f, 0.8f);
		heavy.stepPhysics(dt, 0.8f, -0.75f, false);
	}
	Expect(learnSt.yawGainScale < 0.90f && learnSt.yawGainScale >= 0.60f,
		"CTRL-5f: online learner detects understeering loadout and lowers yawGainScale");

	for (int step = 65; step < 105; ++step)
	{
		const float now = static_cast<float>(step) * dt;
		UpdateKinematics(learnSt, now, heavy.chassis, heavy.x, heavy.y, 0.0f, 0.0f, heavy.yawYDeg, 0.0f);
		RecordDrivingTelemetryTick(learnSt, now, heavy.fwdSpeed, 0.0f, 0.0f, -0.8f);
		heavy.stepPhysics(dt, -0.8f, 0.0f, false);
	}
	Expect(learnSt.brakeDecelScale > 1.05f,
		"CTRL-5g: online learner detects stronger braking and raises brakeDecelScale");
}

} // namespace

int main()
{
	TestHullPose3DAxisConvention();
	TestSteeringRestFastUnwindAndChicane();
	TestSidehillRollCompensation();
	TestDownhillCornerAndUphillClimbLongitudinal();
	TestColumnLeadFollowAndWheeledTurnaroundAndOnlineLearner();
	std::printf("bot_empires_vehicle_control_test: ALL PASS\n");
	return 0;
}
