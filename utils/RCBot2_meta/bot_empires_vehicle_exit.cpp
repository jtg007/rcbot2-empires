// Empires vehicles — Phase 5: GIVE_UP_EXIT, STUN_EXIT/THROW, unstick/stall-escalate, drive finalize.
#include "bot_empires_vehicle_internal.h"

using namespace EmpiresVehicleInternal;

bool CBotEmpires::tickEmpiresVehicleExitStages(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int team = ctx.team;
	const int inVehicle = ctx.inVehicle;
	edict_t* const vehicle = ctx.vehicle;

	// ------------------------------------------- give up a stuck vehicle
	if (v.stage == EmpiresVehicleStage::GIVE_UP_EXIT)
	{
		if (inVehicle < 0)
		{
			const Vector at = getOrigin();
			RCBOT_DIAG("[RCBOT2] vehicle bail-exit userid=%d t=0 pos=(%.0f %.0f %.0f) ground=%d\n", userId, at.x, at.y, at.z,
				GroundAt(at, at.z) ? 1 : 0);
			const bool passenger = v.passengerExit;
			resetEmpiresVehicle(passenger ? "passenger-exit" : "gave-up-stuck", passenger ? 2.0f : 30.0f);
			v.bailLogAt = now + 0.3f; // after the reset, which clears the whole brain
			v.bailLogStep = 1;
			return true;
		}
		if (inVehicle != v.vehicleIndex)
		{
			resetEmpiresVehicle("vehicle-changed", 5.0f);
			return true;
		}
		// The game only lets a player out where an exit point of the seat is free
		// (CEmpTank::GetExitPoint 0x69c620); a vehicle wedged against a wall or another
		// vehicle refuses USE forever. Like a human: switch to another seat (other side,
		// emp_change_seat -> CEmpPlayer::ChangeSeats 0x65ee90), take the free driver seat
		// and move a little, and finally give up and stay seated for now.
		if (v.exitSince <= 0.0f)
			v.exitSince = now;
		edict_t* exitVehicle = engine->PEntityOfEntIndex(inVehicle);
		if (now < v.exitNudgeUntil)
		{
			// Back up first (front usually hit something), then forward.
			v.forward = now < v.exitNudgeUntil - 0.8f ? -kMaxMove * 0.6f : kMaxMove * 0.6f;
			v.buttons = 0;
			return true;
		}
		v.forward = 0.0f;
		constexpr float kExitStepFor = 3.0f;
		if (exitVehicle != nullptr && now - v.exitSince > kExitStepFor * (v.exitStep + 1))
		{
			const int self = engine->IndexOfEdict(m_pEdict);
			int mySeat = -1;
			int freeSeat = -1;
			bool driverFree = false;
			// m_hPassengers always has 8 entries; only the chassis' seats exist
			// (vehicle_chassis.txt, reverse-engineering/notes/vehicle-driving.md).
			static const int kChassisSeats[14] = {4, 8, 2, 2, 1, 2, 0, 0, 2, 8, 4, 2, 1, 2};
			const int chassis = EmpiresVehicleReadInt(this, exitVehicle, "m_iChassis", -1);
			const int seats = chassis >= 0 && chassis < 14 && kChassisSeats[chassis] > 0 ? kChassisSeats[chassis] : 8;
			for (int seatIndex = 0; seatIndex < seats; ++seatIndex)
			{
				int occupant = -1;
				if (!readEmpiresEntityHandleProperty(exitVehicle, "m_hPassengers", seatIndex, occupant))
					break;
				if (occupant == self)
					mySeat = seatIndex;
				else if (occupant < 0)
				{
					if (seatIndex == 0)
						driverFree = true;
					else if (freeSeat < 0 || (v.exitStep >= 2 && seatIndex > freeSeat))
						freeSeat = seatIndex;
				}
			}
			++v.exitStep;
			const char* tried = "none";
			// Driver: nudge, then the other seat (other exit points, exit_pos_<seat>_<n>), then
			// back to the driver seat; a passenger takes the free driver seat first.
			const bool driverTriesSeat = mySeat == 0 && v.exitStep == 2 && freeSeat > 0;
			if (v.exitStep <= 3 && mySeat == 0 && !driverTriesSeat)
			{
				// Driver: move the vehicle a little so an exit point becomes free.
				v.exitNudgeUntil = now + 1.6f;
				tried = "nudge";
			}
			else if (v.exitStep <= 3 && driverFree)
			{
				helpers->ClientCommand(m_pEdict, "emp_change_seat 0\n");
				tried = "driver-seat";
			}
			else if (v.exitStep <= 3 && freeSeat > 0 && freeSeat != mySeat)
			{
				char cmd[32];
				snprintf(cmd, sizeof(cmd), "emp_change_seat %d\n", freeSeat);
				helpers->ClientCommand(m_pEdict, cmd);
				tried = "other-seat";
			}
			const Vector at = CBotGlobals::entityOrigin(exitVehicle);
			RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-exit userid=%d stage=%d reason=exit-blocked vehicle=%d seat=%d free_seat=%d driver_free=%d tried=%s at=(%.0f %.0f %.0f)\n",
				userId, v.exitStep, inVehicle, mySeat, freeSeat, driverFree ? 1 : 0, tried, at.x, at.y, at.z);
			if (v.exitStep > 3 || std::strcmp(tried, "none") == 0)
			{
				// Keep quarantine active on driver give-up exit-blocked so acquire never loops
				// back into DRIVING every 15 s while wedged.
				if (!v.passengerExit && exitVehicle != nullptr && inVehicle > 0)
					RecordBotVehicleAbandon(exitVehicle, inVehicle, userId, at, now, v.width * 0.5f, false);
				// Give up for now: stay seated; the quarantine-exit-retry path retries after cooldown.
				resetEmpiresVehicle("exit-blocked", 15.0f);
				return true;
			}
		}
		v.buttons = 0x08000000; // handbrake (exit itself works up to 100 mph)
		if (now >= v.nextAction)
		{
			v.buttons |= IN_USE;
			v.nextAction = now + 0.6f;
		}
		return true;
	}


	// ------------------------------------------------- Bill Nye stun attack
	if (v.stage == EmpiresVehicleStage::STUN_EXIT)
	{
		edict_t* target = v.target.get();
		if (inVehicle < 0)
		{
			selectWeaponName(team == 2 ? "weapon_emp_nf_sticky_stun_grenade" :
				"weapon_emp_imp_sticky_stun_grenade");
			v.nextAction = now + 0.9f; // weapon switch
			v.thrown = false;
			v.throwPressUntil = 0.0f;
			setEmpiresVehicleStage(EmpiresVehicleStage::STUN_THROW, 6.0f);
			return true;
		}
		if (target != nullptr)
		{
			VectorAngles(EntityCenter(target) - getEyePosition(), v.view);
			v.view.z = 0.0f;
		}
		v.buttons = IN_BACK; // brake; exit needs a slow vehicle
		if (now >= v.nextAction)
		{
			v.buttons |= IN_USE;
			v.nextAction = now + 0.6f;
		}
		return true;
	}

	if (v.stage == EmpiresVehicleStage::STUN_THROW)
	{
		edict_t* target = v.target.get();
		if (target == nullptr || target->IsFree())
		{
			v.stunCooldownUntil = now + 20.0f;
			setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, 30.0f);
			return true;
		}
		const Vector aim = EntityCenter(target);
		VectorAngles(aim - getEyePosition(), v.view);
		v.view.x = EmpiresActionArbitration::NormalizePitchDeg(v.view.x) - (std::min)(25.0f, distanceFrom(aim) / 40.0f); // small lob
		v.view.x = EmpiresActionArbitration::NormalizePitchDeg(v.view.x);
		v.view.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(v.view.y);
		v.view.z = 0.0f;
		m_vViewAngles = v.view;
		if (now < v.nextAction)
			return true;
		if (!v.thrown)
		{
			if (v.throwPressUntil == 0.0f)
				v.throwPressUntil = now + 0.5f;
			if (now < v.throwPressUntil)
			{
				v.buttons = IN_ATTACK;
				return true;
			}
			v.thrown = true;
			v.nextAction = now + 1.0f;
			RCBOT_DIAG("[RCBOT2] billnye stun-thrown userid=%d target=%d dist=%.0f\n", userId,
				engine->IndexOfEdict(target), distanceFrom(aim));
			return true;
		}
		v.stunCooldownUntil = now + 25.0f;
		v.contactSince = 0.0f;
		v.ramming = false;
		setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, 30.0f);
		return true;
	}

	return false;
}

bool CBotEmpires::tickEmpiresVehicleUnstickEscalate(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int team = ctx.team;
	edict_t* const vehicle = ctx.vehicle;
	const Vector& origin = ctx.origin;
	const float heading = ctx.heading;
	const float speed = ctx.speed;
	const float forwardSpeed = ctx.forwardSpeed;
	const int chassis = ctx.chassis;
	edict_t* const target = ctx.target;
	const Vector& driveTo = ctx.driveTo;
	const bool lawlietHold = ctx.lawlietHold;
	const bool drivingToPad = ctx.drivingToPad;
	const bool onRoute = ctx.onRoute;
	const bool precisionBraking = ctx.precisionBraking;
	const float goalDistance = ctx.goalDistance;
	const bool rearSafe = ctx.rearSafe;
	const float chosen = ctx.chosen;
	const bool found = ctx.found;
	const bool headingSafe = ctx.headingSafe;
	const bool facing = ctx.facing;
	const float err = ctx.err;
	float& forward = ctx.forward;
	float& side = ctx.side;
	const bool applyManeuver = ctx.applyManeuver;
	const bool pivots = ctx.pivots;
	const bool holdBrake = ctx.holdBrake;
	const bool backTurnStalled = ctx.backTurnStalled;
	const bool haltedByEdge = ctx.haltedByEdge;
	const bool retreatReversing = ctx.retreatReversing;

	// A rocking tank can repeatedly cross the speed threshold without moving a hull length.
	bool padStalled = false;
	if (!drivingToPad || lawlietHold)
		v.padProgressSince = -1.0f;
	else if (v.padProgressSince < 0.0f || Dist2D(origin, v.padProgressOrigin) >= 96.0f)
	{
		v.padProgressSince = now;
		v.padProgressOrigin = origin;
	}
	else if (now - v.padProgressSince >= (v.padInside ? 4.0f : 8.0f) && now >= v.reverseUntil)
	{
		padStalled = true;
		v.padProgressSince = now;
		RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=pad-no-progress userid=%d veh=%d pos=(%.0f %.0f) moved=%.0f\n",
			userId, v.vehicleIndex, origin.x, origin.y, Dist2D(origin, v.padProgressOrigin));
		// TODO K6 (human test 26.11., crossroads 20261126-203307: NF heavy ~2 min at its own gate pillar on
		// the way to the pad, only stage 1 five times): next entrance after 2 stalls, give up after 4.
		if (rcbot_empires_pad_stall_escalate.GetBool())
		{
			++v.padStalls;
			if (v.padStalls >= 4)
			{
				v.padGiveUp = true;
				RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=3 reason=pad-no-progress-give-up userid=%d veh=%d stalls=%d\n",
					userId, v.vehicleIndex, v.padStalls);
			}
			else if (v.padStalls == 2)
			{
				v.padStation = -1;
				++v.padEntryAttempt;
				v.nextReplan = 0.0f;
				RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=2 reason=pad-no-progress-next-entry userid=%d veh=%d try=%d\n",
					userId, v.vehicleIndex, v.padEntryAttempt);
			}
		}
	}

	// Route drive without net progress (DMZ runs 20261128-113439/-113454: a tank beside a small building at its
	// own base turned between three replanned first points, or rocked against the building at 50-80 u/s, for
	// 8 minutes; the speed < 40 check never fired). Progress = shorter remaining route or straight distance.
	bool routeStalled = false;
	const bool routeWatch = rcbot_empires_vehicle_route_stall.GetBool() && onRoute && target == nullptr && !holdBrake &&
		!v.commanderCV && !drivingToPad && !lawlietHold && !v.billNye && v.routeIndex < v.route.size();
	if (!routeWatch)
		v.routeProgressAt = -1.0f;
	else
	{
		const float toGoal = Dist2D(origin, v.routeGoal);
		float remaining = Dist2D(origin, v.route[v.routeIndex]);
		for (std::size_t k = v.routeIndex + 1; k < v.route.size(); ++k)
			remaining += Dist2D(v.route[k - 1], v.route[k]);
		if (v.routeProgressAt < 0.0f || Dist2D(v.routeProgressGoal, v.routeGoal) > 500.0f ||
			toGoal < v.routeBestGoal - 150.0f || remaining < v.routeBestRemain - 150.0f ||
			std::fabs(err) < v.routeBestErr - 20.0f)
		{
			v.routeProgressAt = now;
			v.routeProgressGoal = v.routeGoal;
			v.routeBestGoal = toGoal;
			v.routeBestRemain = remaining;
			v.routeBestErr = std::fabs(err);
		}
		else if (now - v.routeProgressAt >= 10.0f && now >= v.reverseUntil && v.cvBackUntil == 0.0f)
		{
			// Not in the own factory bay: a slow pivot there is normal and a reverse sent the tank on a
			// 3000 HU detour round the bay (DMZ 20261128-115142); the bay keeps its own stuck rules.
			edict_t* bayVf = nullptr;
			Vector bayVfOrigin;
			int bayVfTeam = -1;
			const bool inBay = v.exitUntil > 0.0f || (findEmpiresVehicleFactory(team, bayVf, bayVfOrigin, bayVfTeam) &&
				IsNearFactoryBay(bayVf, origin, 400.0f));
			if (inBay)
				v.routeProgressAt = now;
			else
				routeStalled = true;
		}
		if (routeStalled)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=route-no-progress userid=%d veh=%d pos=(%.0f %.0f %.0f) "
				"to_goal=%.0f best=%.0f remain=%.0f best_remain=%.0f idx=%zu/%zu speed=%.0f reverses=%d\n", userId, v.vehicleIndex,
				origin.x, origin.y, origin.z, toGoal, v.routeBestGoal, remaining, v.routeBestRemain, v.routeIndex,
				v.route.size(), speed, v.stuckReverses);
			v.routeProgressAt = now;
			v.routeBestGoal = toGoal;
			v.routeBestRemain = remaining;
			v.routeBestErr = std::fabs(err);
		}
	}

	const bool pushFree = rcbot_empires_vehicle_push_free.GetBool() && !v.commanderCV && !applyManeuver;
	bool pivotStalled = false;
	bool crawlStalled = false;
	const float rawRouteErr = NormalizeYaw(ctx.desired - heading);
	if (pushFree)
	{
		// TODO 48 (Stage 3): Allow up to speed < 95 HU/s while forward == 0 and full side lock so
		// gravity slope-sliding neutral turns (emp_coast u34 speed=20..66) escalate promptly to K-Turn.
		pivotStalled = v.pivotWatch.update(pivots && !ctx.kTurnActive && !ctx.localEscapeActive &&
			forward == 0.0f && std::fabs(side) > 0.9f * kMaxMove && speed < 95.0f &&
			!holdBrake && !lawlietHold && !retreatReversing && now >= v.reverseUntil && now >= v.pushUntil, heading, now);
		if (pivotStalled)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=pivot-blocked userid=%d veh=%d pos=(%.0f %.0f %.0f) err=%.0f raw_err=%.0f\n",
				userId, v.vehicleIndex, origin.x, origin.y, origin.z, err, rawRouteErr);
			// Etappe B2 (V1): When pivoting in a tight corridor while retreating fails, immediately
			// break out via controlled Reverse-Retreat along the retreat corridor instead of parking
			// inside the gate throat or looping pivot-blocked <-> retreat-park.
			if (v.retreating && !v.commanderCV && !v.padInside && !v.parkValid && !v.retreatCorridor.active)
			{
				const bool rearLineClearNow = rearSafe &&
					DriveLineClear(origin, origin + YawDir(heading + 180.0f) * 180.0f, v.width * 0.45f, vehicle);
				if (EmpiresVehicleRetreat::ShouldStartReverseRetreat(v.retreatCorridor, now, v.retreating,
					v.commanderCV, v.padInside, v.parkValid, true, ctx.inTightCorridorNow,
					err, rearSafe, rearLineClearNow))
				{
					EmpiresVehicleRetreat::StartReverseRetreat(v.retreatCorridor, now, origin.x, origin.y, true);
					ctx.retreatReversing = true;
					v.slowSince = 0.0f;
					v.reverseUntil = 0.0f;
					v.pushUntil = 0.0f;
					forward = forwardSpeed < -EmpiresVehicleRetreat::kReverseRetreatMaxSpeed ? 0.0f : -kMaxMove;
					side = 0.0f;
					RCBOT_DIAG("[RCBOT2] vehicle reverse-retreat start userid=%d veh=%d trigger=pivot-blocked "
						"pos=(%.0f %.0f) err=%.0f blocks=%d\n",
						userId, v.vehicleIndex, origin.x, origin.y, err, v.retreatCorridor.corridorPivotBlocks);
					return false;
				}
			}
			// P0-b (#80) + TODO 48: Non-retreating pivot-blocked breaks out via curved-arc bidirectional
			// 3-point K-Turn steering toward rawRouteErr (never cliff-warped ctx-steer yaw).
			if (!v.retreating && !v.commanderCV && !v.padInside && !v.billNye &&
				!holdBrake && !lawlietHold && !facing && !applyManeuver && !v.retreatCorridor.active &&
				!(ctx.arrive > 0.0f && ctx.goalDistance < ctx.arrive) &&
				!v.kTurn.active && !v.localEscape.active && now >= v.kTurn.cooldownUntil)
			{
				MeasureVehicleLongitudinalClearance(vehicle, origin, heading, v.width, 420.0f,
					ctx.frontClearHU, ctx.rearClearHU, ctx.chassis);
				EmpiresVehicleKTurn::KTurnStartInput sIn;
				sIn.now = now;
				sIn.posX = origin.x;
				sIn.posY = origin.y;
				sIn.errDeg = rawRouteErr;
				sIn.forwardSpeed = forwardSpeed;
				sIn.maxMove = kMaxMove;
				sIn.frontSafe = headingSafe;
				sIn.rearSafe = rearSafe;
				sIn.frontClearHU = ctx.frontClearHU;
				sIn.rearClearHU = ctx.rearClearHU;
				sIn.revLeftArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, ctx.chassis, -1.0f, 1.0f, 300.0f);
				sIn.revRightArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, ctx.chassis, -1.0f, -1.0f, 300.0f);
				sIn.fwdLeftArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, ctx.chassis, 1.0f, 1.0f, 300.0f);
				sIn.fwdRightArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, ctx.chassis, 1.0f, -1.0f, 300.0f);
				const EmpiresVehicleKTurn::KTurnStartResult sRes =
					EmpiresVehicleKTurn::StartKTurn(v.kTurn, sIn);
				if (sRes.started)
				{
					ctx.kTurnActive = true;
					forward = sRes.forwardMove;
					side = sRes.sideMove;
					v.slowSince = 0.0f;
					v.reverseUntil = 0.0f;
					v.pushUntil = 0.0f;
					v.corridorReverse.postReverseAlignUntil = 0.0f;
					if (precisionBraking)
						v.ctxHasPrev = false;
					RCBOT_DIAG("[RCBOT2] vehicle kturn-start userid=%d veh=%d trigger=pivot-blocked leg=%s "
						"err=%.0f front=%.0f rear=%.0f clr=(%.0f %.0f) arc=(%.0f %.0f/%.0f %.0f)\n",
						userId, v.vehicleIndex, EmpiresVehicleKTurn::LegName(sRes.initialLeg), rawRouteErr,
						ctx.frontClearHU, ctx.rearClearHU, ctx.sideClearLeft, ctx.sideClearRight,
						sIn.revLeftArcHU, sIn.revRightArcHU, sIn.fwdLeftArcHU, sIn.fwdRightArcHU);
					return false;
				}
			}
		}
		// TODO 48 / TODO 55: Hardened throttle-vs-actual-speed slope-crawl watch: only arms on an
		// aligned route heading at genuine crawl speed (< 55 HU/s) outside combat so normal uphill
		// climbs and turns in open terrain never false-trigger local-escape.
		edict_t* crawlVf = nullptr;
		Vector crawlVfOrigin;
		int crawlVfTeam = -1;
		const bool crawlInBay = v.exitUntil > 0.0f ||
			(findEmpiresVehicleFactory(team, crawlVf, crawlVfOrigin, crawlVfTeam) &&
			 IsNearFactoryBay(crawlVf, origin, 400.0f));
		const bool recoveringTimer = now < v.reverseUntil || now < v.pushUntil || v.cvBackUntil != 0.0f;
		const bool nearArrival = ctx.arrive > 0.0f && ctx.goalDistance < ctx.arrive;
		const bool highForwardThrottle = EmpiresContextSteer::ShouldArmThrottleCrawlWatch(
			onRoute, crawlInBay, v.padInside, v.billNye, holdBrake, lawlietHold, facing,
			retreatReversing, ctx.gateQueueYielding, ctx.friendlyAheadClose, ctx.kTurnActive,
			ctx.localEscapeActive, recoveringTimer, ctx.target != nullptr, forward, kMaxMove,
			speed, std::fabs(err), nearArrival);
		crawlStalled = v.throttleCrawlWatch.update(highForwardThrottle, 1.0f, origin.x, origin.y, heading, now);
		if (crawlStalled)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=throttle-crawl-stall userid=%d veh=%d pos=(%.0f %.0f %.0f) speed=%.0f fwd=%.0f err=%.0f\n",
				userId, v.vehicleIndex, origin.x, origin.y, origin.z, speed, forward, err);
		}
	}
	else
	{
		v.throttleCrawlWatch.reset();
	}

	// Stuck while throttling: back off with the wheels turned the other way.
	if (holdBrake)
	{
		// The stand may be reached while a route is still active. Cancel any pending recovery.
		v.reverseUntil = 0.0f;
		v.pushUntil = 0.0f;
		v.cvBackUntil = 0.0f;
		v.kTurn.Cancel();
		v.localEscape.Cancel();
		v.throttleCrawlWatch.reset();
		v.slowSince = 0.0f;
	}
	else if (ctx.kTurnActive || ctx.localEscapeActive)
	{
		v.slowSince = 0.0f;
		v.throttleCrawlWatch.reset();
	}
	else if (pushFree && now < v.pushUntil)
	{
		const float gained = Dist2D(origin, v.pushOrigin);
		if (!headingSafe || !found || gained >= 150.0f)
		{
			RCBOT_DIAG("[RCBOT2] vehicle push-free end userid=%d veh=%d reason=%s gained=%.0f\n", userId, v.vehicleIndex,
				gained >= 150.0f ? "free" : "edge", gained);
			v.pushUntil = 0.0f;
		}
		else
		{
			forward = kMaxMove;
			side = v.pushSide;
		}
		v.slowSince = 0.0f;
	}
	else if (!applyManeuver && now < v.reverseUntil)
	{
		if (precisionBraking)
			v.ctxHasPrev = false;
		if (rearSafe)
		{
			forward = -kMaxMove;
			if (v.corridorReverse.active)
			{
				EmpiresVehicleCorridor::CorridorReverseStepInput cIn;
				cIn.posX = origin.x;
				cIn.posY = origin.y;
				cIn.headingDeg = heading;
				cIn.forwardSpeed = forwardSpeed;
				cIn.maxMove = kMaxMove;
				cIn.leftClear = ctx.sideClearLeft;
				cIn.rightClear = ctx.sideClearRight;
				cIn.halfWidth = v.width * 0.5f;
				const EmpiresVehicleCorridor::CorridorReverseStepResult cRes =
					EmpiresVehicleCorridor::StepCorridorReverse(v.corridorReverse, cIn);
				side = cRes.sideMove;
				if (pushFree && v.reverseAt > 0.0f && cRes.readyToAdvance)
				{
					v.reverseUntil = now;
					v.reverseAt = 0.0f;
					v.corridorReverse.active = false;
					v.corridorReverse.postReverseAlignUntil = now + EmpiresVehicleCorridor::kPostReverseAlignSeconds;
				}
			}
			else
			{
				if (pushFree && v.reverseAt > 0.0f && Dist2D(origin, v.reverseOrigin) >= EmpiresContextSteer::kReverseFreeDist)
				{
					v.reverseUntil = now; // enough room for another line
					v.reverseAt = 0.0f;
				}
				side = v.reverseSide;
			}
		}
		else
		{
			v.reverseUntil = 0.0f; // no ground behind: stop instead
			v.corridorReverse.active = false;
			forward = 0.0f;
		}
	}
	else if (ctx.gateQueueYielding)
	{
		v.slowSince = 0.0f;
	}
	else if (!lawlietHold && !retreatReversing && (padStalled || backTurnStalled || routeStalled || pivotStalled || crawlStalled || ctx.kTurnStalled || (speed < 40.0f &&
		(applyManeuver || ((forward > 0.0f || haltedByEdge) && !facing && !(v.billNye && v.ramming))))))
	{
		if (!padStalled && !backTurnStalled && !routeStalled && !pivotStalled && !crawlStalled && !ctx.kTurnStalled && v.slowSince == 0.0f)
			v.slowSince = now;
		else if (padStalled || backTurnStalled || routeStalled || pivotStalled || crawlStalled || ctx.kTurnStalled || now - v.slowSince > 2.5f)
		{
			v.slowSince = 0.0f;
			++v.stuckReverses;
			if (v.retreating && !v.parkValid && v.stuckReverses >= 4)
			{
				const bool rearLineClearNow = rearSafe &&
					DriveLineClear(origin, origin + YawDir(heading + 180.0f) * 180.0f, v.width * 0.45f, vehicle);
				EmpiresVehicleRetreat::RetreatParkEntryInput peIn;
				peIn.now = now;
				peIn.posX = origin.x;
				peIn.posY = origin.y;
				peIn.parkCount = v.parkCount;
				peIn.inTightCorridor = ctx.inTightCorridorNow;
				peIn.rearSafe = rearSafe;
				peIn.rearLineClear = rearLineClearNow;
				peIn.pivotStalled = pivotStalled;
				const EmpiresVehicleRetreat::RetreatParkEntryAction peAction =
					EmpiresVehicleRetreat::EvaluateRetreatParkEntry(v.retreatCorridor, peIn);
				if (peAction == EmpiresVehicleRetreat::RetreatParkEntryAction::ALLOW_PARK)
				{
					v.parkValid = true;
					v.park = origin;
					v.parkSince = now;
					++v.parkCount;
					v.stuckReverses = 0;
					v.reverseUntil = 0.0f;
					v.pushUntil = 0.0f;
					RCBOT_DIAG("[RCBOT2] vehicle retreat-park userid=%d veh=%d pos=(%.0f %.0f %.0f) parks=%d\n",
						userId, v.vehicleIndex, origin.x, origin.y, origin.z, v.parkCount);
					return false;
				}
				if (peAction == EmpiresVehicleRetreat::RetreatParkEntryAction::START_REVERSE_RETREAT)
				{
					EmpiresVehicleRetreat::StartReverseRetreat(v.retreatCorridor, now, origin.x, origin.y, pivotStalled);
					ctx.retreatReversing = true;
					v.stuckReverses = 0;
					v.reverseUntil = 0.0f;
					v.pushUntil = 0.0f;
					forward = forwardSpeed < -EmpiresVehicleRetreat::kReverseRetreatMaxSpeed ? 0.0f : -kMaxMove;
					side = 0.0f;
					RCBOT_DIAG("[RCBOT2] vehicle reverse-retreat start userid=%d veh=%d trigger=corridor-stall "
						"pos=(%.0f %.0f) tight=%d\n",
						userId, v.vehicleIndex, origin.x, origin.y, ctx.inTightCorridorNow ? 1 : 0);
					return false;
				}
				// Deterministic anti-pingpong / tight-throat abort: never cork a gate throat.
				v.retreating = false;
				v.parkValid = false;
				v.homeParkValid = false;
				v.retreatReverseUntil = 0.0f;
				v.apcArmorFleeStart = 0.0f;
				v.apcArmorFleeUntil = 0.0f;
				v.apcArmorFleeThreatEnt = -1;
				v.retreatCorridor.active = false;
				v.retreatCooldownUntil = now + 60.0f;
				v.stuckReverses = 0;
				v.nextReplan = 0.0f;
				RCBOT_DIAG("[RCBOT2] vehicle retreat-abort userid=%d veh=%d reason=corridor-no-park "
					"pos=(%.0f %.0f %.0f) tight=%d\n",
					userId, v.vehicleIndex, origin.x, origin.y, origin.z, ctx.inTightCorridorNow ? 1 : 0);
				RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=2 reason=retreat-corridor-blocked "
					"userid=%d veh=%d pos=(%.0f %.0f %.0f) tight=%d blocks=%d\n",
					userId, v.vehicleIndex, origin.x, origin.y, origin.z,
					ctx.inTightCorridorNow ? 1 : 0, v.retreatCorridor.corridorPivotBlocks);
				return false;
			}
			bool clearedForExit = false;
			if (v.stuckReverses > 4 && v.commanderCV)
			{
				// The commander keeps his CV: stop here, the economy decides (walk or give up).
				v.cvArrived = true;
				v.cvEnd = "stuck";
				RCBOT_DIAG("[RCBOT2] cv-drive stuck userid=%d pos=(%.0f %.0f %.0f)\n", userId, origin.x, origin.y, origin.z);
			}
			else if (v.stuckReverses > 4 && !(v.billNye && v.ramming))
			{
				edict_t* ownVf = nullptr;
				Vector ownVfOrigin;
				int ownVfTeam = -1;
				const bool inBay = v.exitUntil > 0.0f ||
					(findEmpiresVehicleFactory(team, ownVf, ownVfOrigin, ownVfTeam) &&
					 IsNearFactoryBay(ownVf, origin, 400.0f));
				// 3.26 (3b): before abandoning a tank in a narrow gap or factory bay, pull back
				// longer and replan fresh so it either frees itself or clears the passage.
				if (!v.clearBeforeExit && (inBay || rearSafe))
				{
					clearedForExit = true;
					v.clearBeforeExit = true;
					v.route.clear();
					v.routeAreas.clear();
					v.nextReplan = now + 3.0f;
					if (rearSafe)
					{
						v.reverseUntil = now + 3.0f;
						v.reverseAt = 0.0f;
						v.reverseSide = side >= 0.0f ? -kMaxMove : kMaxMove;
						forward = -kMaxMove;
						side = v.reverseSide;
						if (precisionBraking)
							v.ctxHasPrev = false;
					}
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle userid=%d stage=1 reason=clear-before-exit veh=%d pos=(%.0f %.0f %.0f) in_bay=%d rear_safe=%d\n",
						userId, v.vehicleIndex, origin.x, origin.y, origin.z, inBay ? 1 : 0, rearSafe ? 1 : 0);
				}
				else if (!inBay || v.stuckReverses > 8)
				{
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle userid=%d stage=2 reason=give-up-stuck veh=%d pos=(%.0f %.0f %.0f) reverses=%d in_bay=%d\n",
						userId, v.vehicleIndex, origin.x, origin.y, origin.z, v.stuckReverses - 1, inBay ? 1 : 0);
					RCBOT_DIAG("[RCBOT2] vehicle give-up userid=%d veh=%d pos=(%.0f %.0f %.0f) reverses=%d\n", userId,
						v.vehicleIndex, origin.x, origin.y, origin.z, v.stuckReverses - 1);
					RecordBotVehicleAbandon(vehicle, v.vehicleIndex, userId, origin, now, v.width * 0.5f, inBay);
					v.abandonedVehicle = v.vehicleIndex;
					v.abandonedUntil = now + 120.0f;
					v.nextAction = now;
					setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 10.0f);
					return true;
				}
			}
			if (!clearedForExit && applyManeuver)
			{
				// A failed approach says nothing about the next navmesh portal.
				v.maneuverRecoverUntil = now + 1.5f;
				v.nextManeuver = 0.0f;
				v.nextReplan = now;
				const edict_t* blocker = v.maneuverBlocker > 0 ? engine->PEntityOfEntIndex(v.maneuverBlocker) : nullptr;
				const char* blockerClass = blocker != nullptr && !blocker->IsFree() && blocker->GetClassName() != nullptr ?
					blocker->GetClassName() : (v.maneuverBlocker == 0 ? "world" : "unknown");
				RCBOT_DIAG("[RCBOT2] vehicle maneuver-retry userid=%d pos=(%.0f %.0f %.0f) blocker=%d class=%s n=%d\n",
					userId, origin.x, origin.y, origin.z, v.maneuverBlocker, blockerClass, v.stuckReverses);
				if (v.detourActive)
				{
					RCBOT_DIAG("[RCBOT2] vehicle detour end userid=%d entity=%d reason=retry pos=(%.0f %.0f %.0f) speed=%.0f\n",
						userId, v.detourEntity, origin.x, origin.y, origin.z, speed);
					v.detourActive = false;
					v.maneuverValid = false;
				}

				// The navmesh does not know entities. A built engineer barricade
				// (BE VF run 20261119-141352: three retries at emp_eng_map_brush, the
				// replanned route went through it again), or a second stall, closes
				// the edge like the regular stuck path does.
				const bool barricade = blocker != nullptr && blocker->GetClassName() != nullptr &&
					std::strncmp(blocker->GetClassName(), "emp_eng_map_", 12) == 0;
				edict_t* barricadeEdict = barricade ? engine->PEntityOfEntIndex(v.maneuverBlocker) : nullptr;
				if (barricadeEdict != nullptr && barricadeEdict->GetCollideable() != nullptr)
				{
					// It spans the road across several areas: one closed link
					// only moved the route to the next link through it (BE VF run
					// 20261119-142253). Close every link through its box for 60 s;
					// it can be destroyed and rebuilt.
					Vector boxMins, boxMaxs;
					barricadeEdict->GetCollideable()->WorldSpaceSurroundingBounds(&boxMins, &boxMaxs);
					const Vector pad(v.width * 0.5f, v.width * 0.5f, 0.0f);
					const int links = RCBotNavMesh::BlockEdgesThroughBox(boxMins - pad, boxMaxs + pad, 60.0f);
					RCBOT_DIAG("[RCBOT2] vehicle route-block userid=%d pos=(%.0f %.0f %.0f) links=%d box=(%.0f %.0f)-(%.0f %.0f) reason=maneuver-barricade\n",
						userId, origin.x, origin.y, origin.z, links, boxMins.x, boxMins.y, boxMaxs.x, boxMaxs.y);
				}
				else if (onRoute && v.stuckReverses >= 2)
				{
					const int edge = RCBotNavMesh::BlockVehicleEdgeAt(origin, v.routeAreas, 90.0f);
					RCBOT_DIAG("[RCBOT2] vehicle route-block userid=%d pos=(%.0f %.0f %.0f) edge=%d areas=%zu reason=maneuver-repeat\n",
						userId, origin.x, origin.y, origin.z, edge, v.routeAreas.size());
				}
			}
			else if (!clearedForExit)
			{
				// The first try with more throttle says nothing about the route yet.
				float aheadNormalZ = 1.0f;
				bool aheadHit = false;
				Vector aheadHitNormal(0, 0, 0);
				Vector aheadHitPos(0, 0, 0);
				const char* ahead = pushFree ? LogFactoryExitHull(userId, m_pEdict, vehicle, origin, heading, 80.0f,
					"stuck-front", &aheadNormalZ, &aheadHit, &aheadHitNormal, &aheadHitPos, ctx.chassis) : "";
				// TODO 44: Never push forward into vertical walls (normal_z < 0.5), buildings/physboxes,
				// prop_dynamic pillars, or other vehicles — immediately reverse free instead of grinding.
				const bool aheadIsVehicle = std::strcmp(ahead, "emp_vehicle") == 0;
				// Etappe B2 (V3): When stuck-front hits a friendly occupied emp_vehicle, apply the
				// strict asymmetric total order (1 winner proceeds/waits without burning stuckReverses
				// or poisoning edges, 1 yielder reverses laterally aside) instead of mutual stuck-reverse.
				if (aheadIsVehicle && !v.commanderCV && !v.billNye)
				{
					int peerIdx = -1;
					const EmpiresVehicleQuarantine::EncounterAction encAct =
						evaluateFriendlyVehicleEncounter(ctx, true, &peerIdx, nullptr);
					if (peerIdx > 0 && encAct.suppressEdgeBlock)
					{
						if (v.stuckReverses > 0)
							--v.stuckReverses;
						ctx.gateQueueYielding = true;
						if (encAct.overrideControls)
						{
							forward = encAct.forwardMove;
							side = encAct.sideMove;
						}
						else if (encAct.speedCap > 0.0f && forward > 0.0f && forwardSpeed > encAct.speedCap)
						{
							forward = 0.0f;
						}
						RCBOT_DIAG("[RCBOT2] vehicle encounter-yield userid=%d veh=%d peer=%d kind=%d fwd=%.0f side=%.0f\n",
							userId, v.vehicleIndex, peerIdx, static_cast<int>(encAct.kind), forward, side);
						return false;
					}
				}
				const bool aheadIsSolidBuilding = std::strncmp(ahead, "emp_building_", 13) == 0 ||
					std::strcmp(ahead, "prop_dynamic") == 0;
				const bool aheadIsWorldOrPillar = aheadHit &&
					(std::strcmp(ahead, "worldspawn") == 0 || std::strcmp(ahead, "geometry") == 0 ||
					 std::strcmp(ahead, "prop_dynamic") == 0);
				// TODO 48 (Stage 4): On repeated stuck escalation (>= 2 or K-Turn stall), run a bounded
				// 2-depth curved local escape search with open-trail waypoint backtracking (< 0.35 ms,
				// zero normal-driving cost) before burning reverses into give-up.
				if (!v.commanderCV && !v.retreating && !v.padInside && !v.billNye &&
					!v.localEscape.active && now >= v.localEscape.cooldownUntil &&
					(v.stuckReverses >= 2 || ctx.kTurnStalled))
				{
					constexpr int kCandCount = 6;
					const float candDirs[kCandCount] = { -1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f };
					const float candTurns[kCandCount] = { 1.0f, 0.0f, -1.0f, 1.0f, 0.0f, -1.0f };
					EmpiresVehicleEscape::EscapeLegSpec cands[kCandCount];
					for (int ci = 0; ci < kCandCount; ++ci)
					{
						Vector endPos = origin;
						float endHeading = heading;
						const float clr = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width,
							ctx.chassis, candDirs[ci], candTurns[ci], 240.0f, &endPos, &endHeading);
						cands[ci].forwardDir = candDirs[ci];
						cands[ci].turnRateSign = candTurns[ci];
						cands[ci].clearHU = clr;
						cands[ci].endX = endPos.x;
						cands[ci].endY = endPos.y;
						cands[ci].endHeadingDeg = endHeading;
						if (candDirs[ci] < 0.0f && clr >= EmpiresVehicleEscape::kEscapeMinClearanceHU)
						{
							const float followTurn = (candTurns[ci] != 0.0f) ? candTurns[ci] : (rawRouteErr >= 0.0f ? 1.0f : -1.0f);
							const float fClr = MeasureVehicleCurvedArcClearance(vehicle, endPos, endHeading, v.width,
								ctx.chassis, 1.0f, followTurn, 220.0f);
							cands[ci].followForwardClearHU = fClr;
							cands[ci].followTurnSign = followTurn;
							cands[ci].hasFollowLeg = (fClr >= EmpiresVehicleEscape::kEscapeMinClearanceHU);
						}
					}
					float btX = 0.0f, btY = 0.0f;
					bool hasBacktrack = v.localEscape.trail.PickBacktrackPoint(origin.x, origin.y, btX, btY);
					if (!hasBacktrack && onRoute && v.routeIndex > 0 && v.routeIndex <= v.route.size())
					{
						const Vector& prevWp = v.route[v.routeIndex - 1];
						const float dPrev = Dist2D(origin, prevWp);
						if (dPrev >= 160.0f && dPrev <= 950.0f)
						{
							btX = prevWp.x;
							btY = prevWp.y;
							hasBacktrack = true;
						}
					}
					const EmpiresVehicleEscape::EscapePlanChoice escPlan =
						EmpiresVehicleEscape::SelectBestEscapePlan(origin.x, origin.y, ctx.desired,
							hasBacktrack, btX, btY, cands, kCandCount);
					if (escPlan.valid)
					{
						// TODO 55: Only poison the navmesh edge on local-escape when a real physical
						// obstacle/steep-wall was hit ahead (or after >= 3 stuck escalations), so an
						// open road/hill never gets falsely blocked.
						const bool confirmedObstacleAhead = (aheadHit && (aheadNormalZ < 0.7f ||
							aheadIsSolidBuilding || aheadIsWorldOrPillar)) || v.stuckReverses >= 3;
						if (onRoute && confirmedObstacleAhead)
						{
							const int edge = RCBotNavMesh::BlockVehicleEdgeAt(origin, v.routeAreas, 90.0f);
							RCBOT_DIAG("[RCBOT2] vehicle route-block userid=%d pos=(%.0f %.0f %.0f) edge=%d areas=%zu reason=local-escape\n",
								userId, origin.x, origin.y, origin.z, edge, v.routeAreas.size());
						}
						EmpiresVehicleEscape::StartEscape(v.localEscape, escPlan.chosen, now, origin.x, origin.y);
						ctx.localEscapeActive = true;
						EmpiresVehicleEscape::ComputeEscapeCmd(escPlan.chosen.forwardDir, escPlan.chosen.turnRateSign,
							forwardSpeed, kMaxMove, forward, side);
						v.reverseUntil = 0.0f;
						v.pushUntil = 0.0f;
						v.cvBackUntil = 0.0f;
						v.slowSince = 0.0f;
						v.nextReplan = (std::max)(v.nextReplan, now + 2.0f);
						if (precisionBraking)
							v.ctxHasPrev = false;
						RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=local-escape-start userid=%d veh=%d pos=(%.0f %.0f %.0f) n=%d dir=%.0f turn=%.0f clr=%.0f follow=%.0f backtrack=%d\n",
							userId, v.vehicleIndex, origin.x, origin.y, origin.z, v.stuckReverses,
							escPlan.chosen.forwardDir, escPlan.chosen.turnRateSign, escPlan.chosen.clearHU,
							escPlan.chosen.hasFollowLeg ? escPlan.chosen.followForwardClearHU : 0.0f,
							hasBacktrack ? 1 : 0);
						return false;
					}
				}
				const bool pushUseful = EmpiresContextSteer::IsPushFreeUseful(
					pushFree, padStalled, v.padInside, aheadHit, aheadNormalZ, aheadIsVehicle, aheadIsSolidBuilding);
				const EmpiresContextSteer::FreeMove freeMove = !pushFree ? EmpiresContextSteer::FreeMove::NONE :
					EmpiresContextSteer::ChooseFreeMove(v.stuckReverses, pushUseful, headingSafe && found, rearSafe);
				// Determine forward corridor tangent & centerline for S-curve alignment and edge-block deferral.
				float corridorAxisDeg = ctx.chosen;
				Vector laneCenter = origin;
				if (v.ctxNarrow && Dist2D(origin, v.ctxGatePoint) < 900.0f)
				{
					corridorAxisDeg = v.ctxAxis;
					laneCenter = v.ctxGatePoint;
				}
				else if (onRoute && v.routeIndex < v.route.size())
				{
					const Vector segFrom = v.routeIndex > 0 ? v.route[v.routeIndex - 1] : origin;
					const Vector segTo = v.route[v.routeIndex];
					if (Dist2D(segFrom, segTo) > 20.0f)
						corridorAxisDeg = YawTo(segFrom, segTo);
					laneCenter = segTo;
				}
				const bool willReverse = (freeMove == EmpiresContextSteer::FreeMove::REVERSE) ||
					(freeMove == EmpiresContextSteer::FreeMove::NONE && !backTurnStalled && rearSafe);
				if (willReverse)
				{
					EmpiresVehicleCorridor::BeginCorridorReverseInput cBegin;
					cBegin.now = now;
					cBegin.posX = origin.x;
					cBegin.posY = origin.y;
					cBegin.corridorAxisDeg = corridorAxisDeg;
					cBegin.laneCenterX = laneCenter.x;
					cBegin.laneCenterY = laneCenter.y;
					cBegin.hasWallNormal = aheadHit && (aheadHitNormal.x * aheadHitNormal.x + aheadHitNormal.y * aheadHitNormal.y) > 0.04f;
					cBegin.wallNormalX = aheadHitNormal.x;
					cBegin.wallNormalY = aheadHitNormal.y;
					cBegin.leftClear = ctx.sideClearLeft;
					cBegin.rightClear = ctx.sideClearRight;
					cBegin.halfWidth = v.width * 0.5f;
					EmpiresVehicleCorridor::BeginCorridorReverse(v.corridorReverse, cBegin);
				}
				else
				{
					v.corridorReverse.active = false;
				}
				const bool deferEdgeBlock = willReverse &&
					EmpiresVehicleCorridor::ShouldDeferEdgeBlockOnPillarHit(
						v.corridorReverse.attempt, ctx.inTightCorridorNow || v.ctxNarrow,
						std::fabs(NormalizeYaw(corridorAxisDeg - heading)), aheadIsWorldOrPillar);
				if (onRoute && !(freeMove == EmpiresContextSteer::FreeMove::PUSH && v.stuckReverses == 1) && !deferEdgeBlock)
				{
					const int edge = RCBotNavMesh::BlockVehicleEdgeAt(origin, v.routeAreas, 90.0f);
					RCBOT_DIAG("[RCBOT2] vehicle route-block userid=%d pos=(%.0f %.0f %.0f) edge=%d areas=%zu\n", userId,
						origin.x, origin.y, origin.z, edge, v.routeAreas.size());
					v.nextReplan = backTurnStalled ? now : now + 1.5f;
				}
				if (freeMove == EmpiresContextSteer::FreeMove::PUSH)
				{
					v.pushUntil = now + EmpiresContextSteer::kPushSeconds;
					v.pushOrigin = origin;
					v.pushSide = pivotStalled ? 0.0f : 0.5f * side; // full lock costs grip
					v.cvBackUntil = 0.0f;
					RCBOT_DIAG("[RCBOT2] vehicle push-free start userid=%d veh=%d pos=(%.0f %.0f %.0f) n=%d pivot=%d ahead=%s\n", userId,
						v.vehicleIndex, origin.x, origin.y, origin.z, v.stuckReverses, pivotStalled ? 1 : 0, ahead[0] != 0 ? ahead : "none");
				}
				else if (freeMove == EmpiresContextSteer::FreeMove::REVERSE)
				{
					v.reverseUntil = now + EmpiresContextSteer::kReverseFreeSeconds;
					v.reverseAt = now;
					v.reverseOrigin = origin;
					v.reverseSide = pivotStalled ? 0.0f : side >= 0.0f ? -kMaxMove : kMaxMove;
					v.cvBackUntil = 0.0f;
					v.nextReplan = (std::max)(v.nextReplan, v.reverseUntil);
					if (precisionBraking)
						v.ctxHasPrev = false;
					if (v.fightMove)
						v.fightSwitch = now;
					RCBOT_DIAG("[RCBOT2] vehicle stuck-reverse userid=%d pos=(%.0f %.0f %.0f) n=%d tick=%d "
						"axis=%.0f lat=%.0f attempt=%d defer_block=%d\n", userId,
						origin.x, origin.y, origin.z, v.stuckReverses, gpGlobals->tickcount,
						v.corridorReverse.corridorAxisDeg, v.corridorReverse.lateralOffset,
						v.corridorReverse.attempt, deferEdgeBlock ? 1 : 0);
				}
				else if (backTurnStalled)
					RCBOT_DIAG("[RCBOT2] vehicle stuck-back-turn userid=%d pos=(%.0f %.0f %.0f) n=%d\n", userId,
						origin.x, origin.y, origin.z, v.stuckReverses);
				else if (rearSafe)
				{
					v.reverseUntil = now + 1.5f;
					v.reverseSide = side >= 0.0f ? -kMaxMove : kMaxMove;
					if (precisionBraking)
						v.ctxHasPrev = false;
					if (v.fightMove)
						v.fightSwitch = now; // blocked while circling: other way round
					RCBOT_DIAG("[RCBOT2] vehicle stuck-reverse userid=%d pos=(%.0f %.0f %.0f) n=%d tick=%d\n", userId,
						origin.x, origin.y, origin.z, v.stuckReverses, gpGlobals->tickcount);
					// What holds the vehicle (TODO 3.26: Palmbay tanks gave up on open mesh between palms).
					LogFactoryExitHull(userId, m_pEdict, vehicle, origin, heading, 80.0f, "stuck-front",
						nullptr, nullptr, nullptr, nullptr, ctx.chassis);
				}
				else
					RCBOT_DIAG("[RCBOT2] vehicle stuck-no-rear userid=%d pos=(%.0f %.0f %.0f) n=%d\n", userId,
						origin.x, origin.y, origin.z, v.stuckReverses);
			}
		}
	}
	else
		v.slowSince = 0.0f;
	// When a corridor reverse times out cleanly, arm the post-reverse alignment window so
	// neutral-turn tanks align parallel to the corridor axis before accelerating forward.
	if (v.corridorReverse.active && now >= v.reverseUntil)
	{
		v.corridorReverse.active = false;
		v.corridorReverse.postReverseAlignUntil = now + EmpiresVehicleCorridor::kPostReverseAlignSeconds;
	}
	// Free driving for 5 s (or clearing > 550 HU away from the last pillar even at throttled gate speed)
	// resets the stuck count.
	if (v.stuckReverses > 0 && v.corridorReverse.lastPillarAt > 0.0f &&
		EmpiresVehicleCorridor::Dist2DXY(origin.x, origin.y, v.corridorReverse.lastPillarX, v.corridorReverse.lastPillarY) > 550.0f)
	{
		v.stuckReverses = 0;
		v.clearBeforeExit = false;
		v.corridorReverse.attempt = 0;
		v.corridorReverse.lastPillarAt = -100.0f;
		ClearBotVehicleAbandonIfMoved(vehicle, v.vehicleIndex, origin);
	}
	if (speed > 200.0f)
	{
		if (v.movingSince == 0.0f)
			v.movingSince = now;
		else if (now - v.movingSince > 5.0f)
		{
			v.stuckReverses = 0;
			v.clearBeforeExit = false;
			v.corridorReverse.attempt = 0;
			v.corridorReverse.lastPillarAt = -100.0f;
			ClearBotVehicleAbandonIfMoved(vehicle, v.vehicleIndex, origin);
		}
	}
	else
		v.movingSince = 0.0f;


	return false;
}

void CBotEmpires::tickEmpiresVehicleDrivingFinalize(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const Vector& origin = ctx.origin;
	const float heading = ctx.heading;
	const float speed = ctx.speed;
	const int chassis = ctx.chassis;
	edict_t* const target = ctx.target;
	const bool targetIsVehicle = ctx.targetIsVehicle;
	const Vector& targetAt = ctx.targetAt;
	const Vector& driveTo = ctx.driveTo;
	const bool ram = ctx.ram;
	const bool onRoute = ctx.onRoute;
	const bool clipBlockedRoute = ctx.clipBlockedRoute;
	const float curveSpeed = ctx.curveSpeed;
	const float goalDistance = ctx.goalDistance;
	const float desired = ctx.desired;
	const bool localManeuvers = ctx.localManeuvers;
	const float lookAhead = ctx.lookAhead;
	const float chosen = ctx.chosen;
	const bool found = ctx.found;
	const bool headingSafe = ctx.headingSafe;
	const float err = ctx.err;
	float& forward = ctx.forward;
	float& side = ctx.side;
	const bool applyManeuver = ctx.applyManeuver;
	int& buttons = ctx.buttons;
	const QAngle& view = ctx.view;

	const float clipLook = (std::min)(goalDistance, lookAhead);
	const bool activeEscapeReverse = ctx.localEscapeActive && v.localEscape.stepIndex == 0 && v.localEscape.plan.forwardDir < 0.0f;
	const bool activeReverse = (v.cvBackUntil > 0.0f) || (now < v.reverseUntil) || ctx.retreatReversing ||
		(ctx.kTurnActive && v.kTurn.leg == EmpiresVehicleKTurn::Leg::REVERSE_ARC) || activeEscapeReverse;
	const bool activeNeutralTurn = ctx.pivots && !ctx.kTurnActive && !ctx.localEscapeActive && forward == 0.0f &&
		std::fabs(side) > 1.0f && !ctx.holdBrake && !ctx.lawlietHold;
	// Use a center-line probe at short imminent distance so parallel sidewalk func_vehicleclip
	// brushes beside a valid city street (emp_streetsoffire) never freeze forward or reverse driving.
	const float clipProbeWidth = (std::max)(64.0f, v.width * 0.48f);
	const float clipProbeFwd = (std::min)(150.0f, (std::max)(80.0f, clipLook));
	const bool clipAheadHeading = forward > 0.0f && RCBotNavMesh::VehicleClipBlocks(origin,
		origin + YawDir(heading) * clipProbeFwd, clipProbeWidth);
	const bool clipBehindHeading = forward < 0.0f && RCBotNavMesh::VehicleClipBlocks(origin,
		origin + YawDir(heading + 180.0f) * 105.0f, (std::max)(56.0f, v.width * 0.40f));
	if (EmpiresVehicleKTurn::ShouldClampVehicleClip(clipBlockedRoute, !v.route.empty(),
		clipAheadHeading, clipBehindHeading, ctx.kTurnActive || ctx.localEscapeActive, activeReverse, activeNeutralTurn, forward))
	{
		forward = 0.0f;
		if (std::fabs(err) <= 25.0f || ctx.forwardSpeed > 30.0f)
		{
			side = 0.0f;
			buttons |= 0x08000000;
		}
	}
	v.forward = forward;
	v.side = side;
	v.buttons = buttons;
	v.view = view;
	const bool pureRouteCruise = onRoute && target == nullptr && !v.fightMove &&
		!ctx.kTurnActive && !ctx.localEscapeActive && !activeReverse && !activeNeutralTurn;
	if (pureRouteCruise)
	{
		EmpiresVehicleControl::RecordDrivingTelemetryTick(
			v.control, now, ctx.forwardSpeed, err, side / kMaxMove, forward / kMaxMove);
	}
	else
	{
		v.control.lastSteerNorm = side / kMaxMove;
		v.control.lastFwdNorm = forward / kMaxMove;
	}
	if (v.control.telemTicks > 0 && now >= v.control.nextTelemLogAt)
	{
		v.control.nextTelemLogAt = now + 4.0f;
		const float invTicks = 1.0f / static_cast<float>(v.control.telemTicks);
		RCBOT_DIAG("[RCBOT2] vehicle ctrl-stats userid=%d veh=%d ch=%d v2=%d ticks=%d avg_spd=%.0f "
			"flips=%d over=%d avg_err=%.1f yaw_k=%.2f brk_k=%.2f\n",
			userId, v.vehicleIndex, chassis, rcbot_empires_vehicle_control_v2.GetBool() ? 1 : 0,
			v.control.telemTicks, v.control.telemSpeedSum * invTicks,
			v.control.telemSteerFlips, v.control.telemOvershootTicks,
			v.control.telemAbsErrSum * invTicks,
			v.control.yawGainScale, v.control.brakeDecelScale);
	}

	if (now >= v.nextLog)
	{
		v.nextLog = now + 2.0f;
		float targetHealth = -1.0f;
		if (target != nullptr)
		{
			int hp = -1;
			if (!ReadEntityFloat(target, "m_flTotalHealth", targetHealth))
				targetHealth = readEmpiresEntityIntProperty(target, "m_iHealth", hp) ? float(hp) : -1.0f;
		}
		RCBOT_DIAG("[RCBOT2] vehicle drive userid=%d veh=%d chassis=%d pos=(%.0f %.0f %.0f) heading=%.0f speed=%.0f "
			"goal=(%.0f %.0f) dist=%.0f desired=%.0f chosen=%.0f err=%.0f fwd=%.0f side=%.0f safe=%d/%d "
			"target=%d thp=%.0f btn=0x%x ram=%d billnye=%d route=%zu/%zu curve_cap=%.0f tick=%d local=%d maneuver_apply=%d maneuver_speed=%.0f blocker=%d\n",
			userId, v.vehicleIndex, chassis, origin.x, origin.y, origin.z, heading, speed,
			driveTo.x, driveTo.y, goalDistance, desired, chosen, err, forward, side,
			found ? 1 : 0, headingSafe ? 1 : 0,
			target != nullptr ? engine->IndexOfEdict(target) : -1, targetHealth, buttons,
			ram ? 1 : 0, v.billNye ? 1 : 0, onRoute ? v.routeIndex : 0, v.route.size(),
			curveSpeed, gpGlobals->tickcount, localManeuvers ? 1 : 0,
			applyManeuver ? 1 : 0, applyManeuver ? v.maneuverSpeed : 0.0f, localManeuvers ? v.maneuverBlocker : -1);
	}
	if (v.billNye && targetIsVehicle && targetAt.z < origin.z - 400.0f && now >= v.nextAction)
	{
		v.nextAction = now + 5.0f;
		RCBOT_DIAG("[RCBOT2] billnye pushed-off userid=%d target=%d z=%.0f\n", userId,
			engine->IndexOfEdict(target), targetAt.z);
	}
}
