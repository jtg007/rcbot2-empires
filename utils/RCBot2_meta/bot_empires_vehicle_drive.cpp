// Empires vehicles — Phase 2: driving init, goal selection, navmesh route, context steering, gates & controls.
#include "bot_empires_vehicle_internal.h"

using namespace EmpiresVehicleInternal;

bool CBotEmpires::tickEmpiresVehicleDrivingInit(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int client = ctx.client;
	const int team = ctx.team;
	const int inVehicle = ctx.inVehicle;
	edict_t* const vehicle = ctx.vehicle;
	Vector& origin = ctx.origin;
	QAngle& bodyAngles = ctx.bodyAngles;
	float& heading = ctx.heading;
	int& turnTestMode = ctx.turnTestMode;
	bool& turnTest = ctx.turnTest;
	float& dt = ctx.dt;
	float& speed = ctx.speed;
	float& forwardSpeed = ctx.forwardSpeed;
	int& chassis = ctx.chassis;
	bool& armed = ctx.armed;

	// ------------------------------------------------------------- driving
	if (v.stage != EmpiresVehicleStage::DRIVING)
		return false;
	if (vehicle == nullptr || vehicle->IsFree() || inVehicle != v.vehicleIndex)
	{
		if (!v.commanderCV && v.vehicleIndex > 0 && vehicle != nullptr && !vehicle->IsFree() &&
			!EmpiresVehicleAlive(this, vehicle))
		{
			const Vector lossAt = v.lastSampleTime > 0.0f ? v.lastVehicleOrigin : CBotGlobals::entityOrigin(vehicle);
			EmpiresTeamDirectorRecordVehicleLoss(team, lossAt.x, lossAt.y, lossAt.z, v.vehicleIndex, "destroyed");
		}
		resetEmpiresVehicle(inVehicle < 0 ? "left-vehicle" : "vehicle-changed", 5.0f);
		return false;
	}
	if (client > 0 && EmpiresLawlietShouldDisembark(team, client, v.vehicleIndex))
	{
		RCBOT_DIAG("[RCBOT2] lawliet driver-disembark userid=%d veh=%d\n", userId, v.vehicleIndex);
		v.passengerExit = true;
		v.nextAction = now;
		setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 3.0f);
		return false;
	}
	// Test only (TODO K9): the bot marked as human sits still like a parked player; no throttle,
	// no retreat, no ammo or repair call of its own (a human's vehicle is found by the buddy scan).
	if (rcbot_empires_test_human_hold.GetBool() && EmpiresIsHuman(m_pEdict) && !v.commanderCV)
	{
		if (!v.testHumanHoldLogged)
		{
			v.testHumanHoldLogged = true;
			RCBOT_DIAG("[RCBOT2] vehicle test-human-hold userid=%d veh=%d\n", userId, v.vehicleIndex);
		}
		return false;
	}

	// A foot schedule that is still queued would plan from the seat-local origin
	// (run 215735: CFindPathTask, start (0 -117 86), start-area-not-found).
	if (!v.commanderCV && m_pSchedules != nullptr && !m_pSchedules->isEmpty())
	{
		RCBOT_DIAG("[RCBOT2] vehicle drop-foot-schedule userid=%d veh=%d\n", userId, v.vehicleIndex);
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "vehicle-driving", 0.0f);
		cancelNavigationAttempt("vehicle-driving");
		m_pSchedules->freeMemory();
	}

	RefreshPushZones();
	origin = CBotGlobals::entityOrigin(vehicle);
	bodyAngles = QAngle(0, 0, 0);
	if (vehicle->GetCollideable() != nullptr)
		bodyAngles = vehicle->GetCollideable()->GetCollisionAngles();
	heading = NormalizeYaw(bodyAngles.y + 90.0f); // models face local +Y
	chassis = EmpiresVehicleReadInt(this, vehicle, "m_iChassis", -1);
	turnTestMode = rcbot_empires_vehicle_turn_test.GetInt();
	turnTest = v.buyInPlace && turnTestMode >= 1 && turnTestMode <= 4 &&
		v.turnTestStart >= 0.0f;
	EmpiresVehicleControl::UpdateKinematics(
		v.control, now, chassis, origin.x, origin.y, origin.z, bodyAngles.x, bodyAngles.y, bodyAngles.z);
	dt = now - v.lastSampleTime;
	if (dt >= (turnTest ? 0.03f : 0.1f))
	{
		v.velocity = (origin - v.lastVehicleOrigin) / dt;
		v.lastVehicleOrigin = origin;
		v.lastSampleTime = now;
	}
	if (rcbot_empires_vehicle_control_v2.GetBool() && !turnTest && v.control.initialized)
	{
		v.velocity.x = v.control.vx;
		v.velocity.y = v.control.vy;
		speed = v.control.speed2D;
		forwardSpeed = v.control.forwardSpeed;
	}
	else
	{
		speed = std::sqrt(v.velocity.x * v.velocity.x + v.velocity.y * v.velocity.y);
		// Signed: negative while rolling backwards (speed alone hid that, and
		// "brake" reverse throttle then drove off the rear edge, run 201712).
		forwardSpeed = DotProduct(v.velocity, YawDir(heading));
	}
	if (v.width <= 0.0f)
	{
		v.width = (chassis == 0 || chassis == 8) ? 110.0f : 150.0f;
		if (vehicle->GetCollideable() != nullptr)
		{
			const Vector size = vehicle->GetCollideable()->OBBMaxs() - vehicle->GetCollideable()->OBBMins();
			if (size.x > 40.0f && size.x < 400.0f)
				v.width = size.x;
		}
		// Water: the game damages a vehicle (20 HP/s) and stops its engine only when its body centre
		// (WorldSpaceCenter) is in water; wet wheels do nothing (CEmpTank::CheckWater 0x692040,
		// reverse-engineering/notes/vehicles.md). Fords up to centre height over ground - 16.
		// Trace against buildings too (CVehicleSightFilter, not WorldOnly): inside a VF bay
		// WorldOnly traced through the factory floor to terrain 176+ HU below, clamping BE AFVs
		// to water_depth=160 so they drove straight into Palmbay sea (9.6, run 20261125-150814).
		v.waterDepth = 32.0f;
		if (vehicle->GetCollideable() != nullptr && enginetrace != nullptr)
		{
			ICollideable* box = vehicle->GetCollideable();
			const Vector centre = box->GetCollisionOrigin() +
				Vector(0, 0, 0.5f * (box->OBBMins().z + box->OBBMaxs().z));
			const float obbHeight = box->OBBMaxs().z - box->OBBMins().z;
			const float maxHeight = obbHeight > 10.0f ? 0.5f * obbHeight + 20.0f : 160.0f;
			Ray_t down;
			down.Init(centre, centre - Vector(0, 0, 400.0f));
			CVehicleSightFilter groundFilter(vehicle);
			trace_t ground;
			enginetrace->TraceRay(down, MASK_SOLID, &groundFilter, &ground);
			if (ground.fraction < 1.0f && !ground.startsolid)
			{
				const float height = (std::min)(maxHeight, centre.z - ground.endpos.z);
				v.waterDepth = (std::max)(0.0f, (std::min)(160.0f, height - 16.0f));
			}
		}
		v.chassis = chassis;
		v.clearanceHeight = EmpiresVehicleClearance::RequiredClearanceForChassis(chassis);
		RCBOT_DIAG("[RCBOT2] vehicle width userid=%d veh=%d chassis=%d width=%.0f clear_h=%.0f water_depth=%.0f\n", userId,
			v.vehicleIndex, chassis, v.width, v.clearanceHeight, v.waterDepth);
	}
	else if (v.chassis != chassis || v.clearanceHeight <= 0.0f)
	{
		v.chassis = chassis;
		v.clearanceHeight = EmpiresVehicleClearance::RequiredClearanceForChassis(chassis);
	}
	ctx.waterDepthScopeValue = rcbot_empires_vehicle_deep_water.GetBool() ? (std::max)(1.0f, v.waterDepth) : 0.0f;
	const DriveWaterDepthScope waterScope(ctx.waterDepthScopeValue);
	armed = chassis != 0 && chassis != 8 && !v.commanderCV;
	// Wave 6: Smart vehicle handover to human passengers (5 s in unarmed 2nd seat on combat tanks,
	// or instant in any non-CV vehicle on chat drive/mine/out/get out).
	if (!v.commanderCV && rcbot_empires_vehicle_human_handover.GetBool())
	{
		bool humanPassenger = false;
		for (int seatIdx = 1; seatIdx < 8; ++seatIdx)
		{
			int passEnt = -1;
			if (readEmpiresEntityHandleProperty(vehicle, "m_hPassengers", seatIdx, passEnt) &&
				passEnt > 0 && passEnt <= gpGlobals->maxClients)
			{
				edict_t* pe = engine->PEntityOfEntIndex(passEnt);
				if (pe != nullptr && !pe->IsFree() && CBotGlobals::entityIsAlive(pe) && EmpiresIsHuman(pe))
				{
					humanPassenger = true;
					break;
				}
			}
		}
		if (humanPassenger)
		{
			if (v.humanPassengerSince <= 0.0f)
				v.humanPassengerSince = now;
		}
		else
		{
			v.humanPassengerSince = 0.0f;
		}
		const bool explicitHandover = EmpiresConsumeVehicleHandoverRequest(v.vehicleIndex, now);
		const float seatedFor = v.humanPassengerSince > 0.0f ? (now - v.humanPassengerSince) : 0.0f;
		if (EmpiresHumanFeel::ShouldHandoverVehicleToHuman(true, v.commanderCV, chassis, seatedFor, explicitHandover))
		{
			if (helpers != nullptr)
				helpers->ClientCommand(m_pEdict, "emp_menu_command 36 base\n");
			EmpiresMarkVehicleHandoverIgnored(v.vehicleIndex, now);
			RCBOT_DIAG("[RCBOT2] vehicle human-handover userid=%d veh=%d chassis=%d reason=%s seated=%.1f\n",
				userId, v.vehicleIndex, chassis, explicitHandover ? "chat" : "seat2-5s", seatedFor);
			v.passengerExit = false;
			v.nextAction = now;
			setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 5.0f);
			return false;
		}
	}
	if (g_obstacleTest.armed || g_obstacleTest.active)
		ObstacleTestTick(v, userId, vehicle, chassis, origin, speed, forwardSpeed, now);


	return true;
}

bool CBotEmpires::tickEmpiresVehicleDriveGoal(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int client = ctx.client;
	const int team = ctx.team;
	edict_t* const vehicle = ctx.vehicle;
	const Vector& origin = ctx.origin;
	const float heading = ctx.heading;
	const float speed = ctx.speed;
	const int chassis = ctx.chassis;
	const bool armed = ctx.armed;
	const Vector& cannonEye = ctx.cannonEye;
	edict_t* const target = ctx.target;
	const bool targetIsVehicle = ctx.targetIsVehicle;
	const Vector& targetAt = ctx.targetAt;
	Vector& driveTo = ctx.driveTo;
	float& throttle = ctx.throttle;
	bool& ram = ctx.ram;
	float& arrive = ctx.arrive;
	bool& spawnApcHold = ctx.spawnApcHold;
	Vector& lawlietDriveTo = ctx.lawlietDriveTo;
	float& lawlietArrive = ctx.lawlietArrive;
	float& lawlietThrottle = ctx.lawlietThrottle;
	bool& lawlietHold = ctx.lawlietHold;
	bool& lawlietDrive = ctx.lawlietDrive;

	// Live in-zone flag capture latch (runs every driving tick, not just every 0.5 s target pick):
	// 1) If an overwatch vehicle is pushed onto an uncaptured/contested flag by a human, immediately
	//    hold inside the capture brush instead of driving back out to the 1200 HU ring.
	// 2) If an approaching capturer rolls solidly inside the brush, engage holdBrake inside the zone.
	if (!v.commanderCV && !v.billNye && !v.retreating && rcbot_empires_vehicle_flag_capture.GetBool() &&
		(!v.goalValid || v.goalKind == 2))
	{
		const CBotMod* pCapMod = CBotGlobals::getCurrentMod();
		if (pCapMod != nullptr && pCapMod->getBotType() == BOTTYPE_EMPIRES)
		{
			const Vector seatWorld = VehicleDriverWorldSeatPos(m_pEdict, origin);
			bool stillInsideTarget = false;
			for (const CEmpiresMod::CapturePointObservation& pt :
				static_cast<const CEmpiresMod*>(pCapMod)->getCapturePoints())
			{
				if (!pt.originKnown || pt.entityIndex <= 0)
					continue;
				if (v.flagCap.flagEnt > 0 && pt.entityIndex != v.flagCap.flagEnt && Dist2D(origin, pt.origin) > 700.0f)
					continue;
				const bool ownPoint = pt.teamOwnerKnown && pt.teamOwner == team;
				const bool attacked = ownPoint && (team == 2 ?
					(!pt.beOccupantUserIds.empty() || (pt.beStatusKnown && pt.beStatus == 3)) :
					(!pt.nfOccupantUserIds.empty() || (pt.nfStatusKnown && pt.nfStatus == 3)));
				const bool cappable = !ownPoint && (team == 2 ?
					(!pt.nfCappableKnown || pt.nfCappable != 0) :
					(!pt.beCappableKnown || pt.beCappable != 0));
				if (!cappable && !attacked)
					continue;
				if (Dist2D(origin, pt.origin) > 1400.0f)
					continue;
				edict_t* capEdict = engine->PEntityOfEntIndex(pt.entityIndex);
				const bool insideNow = IsPointInsideCapPointBrush(capEdict, pt, seatWorld, 0.0f);
				if (!insideNow)
					continue;
				const bool solidlyInside = !v.flagCap.activeInZoneGoal ||
					Dist2D(origin, Vector(v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ)) < 180.0f ||
					IsPointInsideCapPointBrush(capEdict, pt, seatWorld, 28.0f);
				if (solidlyInside)
				{
					stillInsideTarget = true;
					if (!v.flagCap.holdingInsideBrush || v.flagCap.flagEnt != pt.entityIndex)
					{
						const bool pushedIn = !v.flagCap.activeInZoneGoal || v.flagCap.flagEnt != pt.entityIndex;
						v.flagCap.flagEnt = pt.entityIndex;
						v.flagCap.activeInZoneGoal = true;
						v.flagCap.holdingInsideBrush = true;
						v.flagCap.spotX = origin.x;
						v.flagCap.spotY = origin.y;
						v.flagCap.spotZ = origin.z;
						v.flagCap.bestDist = 0.0f;
						v.flagCap.progressAt = now;
						v.goal = origin;
						v.goalValid = true;
						v.goalKind = 2;
						ReleaseWaitSpot(v.vehicleIndex);
						g_flagCapRegistry.Claim(team, pt.entityIndex, v.vehicleIndex,
							origin.x, origin.y, origin.z, 0.0f, true,
							IsApcChassis(chassis) && !EmpiresLawlietIsCrew(team, client), now);
						if (pushedIn)
							RCBOT_DIAG("[RCBOT2] vehicle flag-cap userid=%d veh=%d flag=%d role=pushed-hold-inside spot=(%.0f %.0f %.0f)\n",
								userId, v.vehicleIndex, pt.entityIndex, origin.x, origin.y, origin.z);
					}
					break;
				}
			}
			if (v.flagCap.holdingInsideBrush && !stillInsideTarget)
				v.flagCap.holdingInsideBrush = false;
		}
	}

	// -------- where to drive
	driveTo = v.goalValid ? v.goal : origin + YawDir(heading) * 1000.0f;
	v.fightMove = false;
	throttle = 1.0f;
	ram = false;
	// Unified arrival radius contract (bot_empires_vehicle_push_contract.h):
	// goalKind == 2 (front) and goalKind == 3 with verified pushHold both arrive tightly (~250 HU)
	// so tanks never pull the handbrake 400-600 HU behind cover before reaching their firing slot.
	// Active in-zone flag capture tightens approach arrival to 55 HU until inside the trigger brush.
	arrive = EmpiresVehiclePushContract::StrategicGoalArriveRadius(v.goalKind, v.pushHoldKnown);
	if (v.goalValid && v.goalKind == 2 && v.flagCap.activeInZoneGoal)
	{
		arrive = v.flagCap.holdingInsideBrush
			? EmpiresVehicleFlagCap::kInZoneHoldArriveRadius
			: EmpiresVehicleFlagCap::kInZoneApproachArriveRadius;
		if (v.flagCap.holdingInsideBrush && target == nullptr)
		{
			driveTo = v.goal;
			throttle = 0.0f;
		}
	}
	spawnApcHold = IsApcChassis(chassis) && !EmpiresLawlietIsCrew(team, client) && !v.billNye &&
		rcbot_empires_apc_cover_park.GetBool();
	if (IsApcChassis(chassis) && v.goalValid && v.goalKind == 2 && !EmpiresLawlietIsCrew(team, client))
	{
		driveTo = v.goal; // Hold the spawn route even while the gun tracks a target.
	}
	else if (spawnApcHold && target != nullptr)
	{
		// 5.14a: no spot yet: the spawn APC keeps its goal (staging) or holds, it never closes in to fight.
		driveTo = v.goalValid ? v.goal : origin;
		arrive = 250.0f;
	}
	else if (v.billNye && targetIsVehicle)
	{
		// Push toward the nearest drop from the target.
		float bestDrop = 1.0e9f;
		for (int k = 0; k < 8; ++k)
		{
			const float yaw = k * 45.0f;
			const float drop = DropDistance(targetAt, yaw, 3000.0f);
			if (drop < bestDrop)
			{
				bestDrop = drop;
				v.pushDir = YawDir(yaw);
			}
		}
		Vector fromTarget = origin - targetAt;
		fromTarget.z = 0.0f;
		const float distance = fromTarget.Length();
		const float behind = distance > 1.0f ? -DotProduct(fromTarget / distance, v.pushDir) : 0.0f;
		if (!v.ramming && (behind > 0.8f && distance < 900.0f))
			v.ramming = true;
		else if (v.ramming && (behind < 0.35f || distance > 1400.0f))
			v.ramming = false;
		if (v.ramming)
		{
			driveTo = targetAt + v.pushDir * 400.0f;
			ram = true;
			v.ramTargetIndex = engine->IndexOfEdict(target);
			arrive = 0.0f;
			if (v.contactSince == 0.0f && distance < 420.0f && speed < 60.0f)
			{
				v.contactSince = now;
				v.targetStart = targetAt;
			}
			else if (distance >= 420.0f || speed >= 60.0f)
				v.contactSince = 0.0f;
			if (v.contactSince > 0.0f && now - v.contactSince > 3.5f &&
				Dist2D(targetAt, v.targetStart) < 150.0f && now >= v.stunCooldownUntil)
			{
				RCBOT_DIAG("[RCBOT2] billnye stuck-push userid=%d target=%d -> stun\n", userId,
					engine->IndexOfEdict(target));
				v.nextAction = now;
				setEmpiresVehicleStage(EmpiresVehicleStage::STUN_EXIT, 8.0f);
				return true;
			}
		}
		else
		{
			driveTo = targetAt - v.pushDir * 650.0f;
			arrive = 0.0f;
		}
	}
	else if (target != nullptr && !armed)
	{
		driveTo = targetAt + (targetAt - origin).Normalized() * 200.0f; // run over
		ram = true;
		arrive = 0.0f;
	}
	else if (target != nullptr && armed && v.returnFire.longShot)
	{
		// Far target: the turret duels, the driver keeps his way. Without a way to go he drives at the
		// one who shoots at him; within 3500 HU the normal fight below takes over.
		const bool hasWay = v.goalValid && Dist2D(origin, v.goal) > arrive + 150.0f;
		const bool holdingFlag = v.goalValid && v.flagCap.holdingInsideBrush;
		if (EmpiresVehicleAim::ShouldCloseInOnShooter(
			v.returnFire.Active(engine->IndexOfEdict(target), now), hasWay, holdingFlag))
			v.returnFire.closeUntil = now + EmpiresVehicleAim::kReturnFireCloseInSeconds;
		if (holdingFlag)
		{
			driveTo = v.goal;
			throttle = 0.0f;
		}
		else if (!v.goalValid || now < v.returnFire.closeUntil)
		{
			driveTo = targetAt;
			arrive = 3000.0f;
		}
	}
	else if (target != nullptr && armed && wantEmpiresRunOver(v, target, targetAt, origin, now, userId))
	{
		// Human test 26.11.: tanks never ran soldiers over. After MG fire without effect (or a soldier
		// below the gun) drive through him, like a player would, while the way there is safe.
		driveTo = targetAt + (targetAt - origin).Normalized() * 200.0f;
		ram = true;
		arrive = 0.0f;
	}
	else if (target != nullptr && armed)
	{
		// 3.21: Fight like a human tank player instead of blind high-speed circling.
		// Against stationary buildings: stop in clear sight at 550..1500 HU and shell them.
		// Against vehicles/infantry: keep moderate tactical angling (front/strong side
		// toward enemy, slower weave so cannon aim stays steady).
		// Etappe C3: combat tanks stagger standoff band (~+-15%) and initial flank side.
		const EmpiresSquadDoctrine::VehicleDoctrineProfile vehDoc = getEmpiresVehicleDoctrine(chassis);
		const float rangeScale = vehDoc.standoffRangeScale;
		const bool targetIsBuilding = target->GetClassName() != nullptr &&
			(std::strncmp(target->GetClassName(), "emp_building_", 13) == 0 ||
				std::strcmp(target->GetClassName(), "emp_eng_walls") == 0);
		const float distance = Dist2D(origin, targetAt);
		if (HasClearFireLine(m_pEdict, vehicle, cannonEye, target, nullptr, nullptr, nullptr, nullptr,
			targetIsBuilding || IsClass(target, "emp_vehicle"),
			ctx.targetAimPointValid ? &ctx.targetAimPoint : nullptr))
			v.fightSight = now;
		const bool sight = now - v.fightSight < 3.0f;
		if (now < v.pitchLimitUntil && v.pitchLimitDown &&
			SafeHeading(origin, NormalizeYaw(YawTo(targetAt, origin)), 400.0f))
		{
			// Below the minimum range of the cannon (pitch clamped): open the range straight away.
			driveTo = origin + YawDir(YawTo(targetAt, origin)) * 500.0f;
			arrive = 0.0f;
			throttle = 0.55f;
			v.fightMove = true;
		}
		else if (now < v.fireBlockedFlankUntil)
		{
			// 3.26 step 4: persistent fire-blocked -> flank sideways to clear the line of fire.
			const float bearing = YawTo(origin, targetAt);
			if (v.fightDir == 0.0f)
				v.fightDir = vehDoc.preferredFlankSign != 0 ? static_cast<float>(vehDoc.preferredFlankSign)
					: (randomFloat(0.0f, 1.0f) < 0.5f ? 1.0f : -1.0f);
			float yaw = NormalizeYaw(bearing + v.fightDir * 80.0f);
			if (!SafeHeading(origin, yaw, 700.0f))
			{
				const float other = NormalizeYaw(bearing - v.fightDir * 80.0f);
				if (SafeHeading(origin, other, 700.0f))
				{
					v.fightDir = -v.fightDir;
					yaw = other;
				}
				else
					yaw = NormalizeYaw(bearing + 180.0f);
			}
			driveTo = origin + YawDir(yaw) * 600.0f;
			arrive = 0.0f;
			throttle = 0.55f;
			v.fightMove = true;
		}
		else if (EmpiresVehicleFlagCap::ShouldSuppressCombatWeaveWhileCapturingFlag(
			v.flagCap.holdingInsideBrush, chassis, now < v.pitchLimitUntil && v.pitchLimitDown, false, v.retreating))
		{
			// Hold position inside the capture trigger while the 360-degree turret engages enemies.
			driveTo = v.goalValid ? v.goal : origin;
			arrive = EmpiresVehicleFlagCap::kInZoneHoldArriveRadius;
			throttle = 0.0f;
			v.fightMove = false;
		}
		else if (targetIsBuilding)
		{
			const float bldMaxDist = 1500.0f * rangeScale;
			const float bldArrive = 1200.0f * rangeScale;
			const float bldMinDist = 550.0f * rangeScale;
			if (distance > bldMaxDist || !sight)
			{
				driveTo = targetAt;
				arrive = sight ? bldArrive : 300.0f;
			}
			else if (distance < bldMinDist &&
				SafeHeading(origin, NormalizeYaw(YawTo(targetAt, origin)), 400.0f))
			{
				driveTo = origin + YawDir(YawTo(targetAt, origin)) * 450.0f;
				arrive = 0.0f;
				throttle = 0.45f;
				v.fightMove = true;
			}
			else
			{
				// Clean firing stand against a stationary building: stop and shell it.
				driveTo = origin;
				arrive = 200.0f;
				throttle = 0.0f;
			}
		}
		else if (distance > 1900.0f * rangeScale || !sight)
		{
			driveTo = targetAt;
			arrive = sight ? (1400.0f * rangeScale) : 300.0f;
		}
		else
		{
			if (v.fightDir == 0.0f || now >= v.fightSwitch)
			{
				v.fightDir = v.fightDir == 0.0f
					? (vehDoc.preferredFlankSign != 0 ? static_cast<float>(vehDoc.preferredFlankSign)
						: (randomFloat(0.0f, 1.0f) < 0.5f ? 1.0f : -1.0f))
					: -v.fightDir;
				v.fightSwitch = now + randomFloat(3.0f, 6.0f);
			}
			// Far: angle in. Sweet spot (750..1400 * rangeScale): moderate weave keeping front armor angled.
			// Against infantry, keep the front angled toward the target (avoid turning 120 deg away,
			// which blends cannon depression down to the low rear limit: +2..+3 deg).
			const int tIdx = engine->IndexOfEdict(target);
			const bool targetIsInfantry = tIdx >= 1 && tIdx <= gpGlobals->maxClients;
			const float weaveFar = 1400.0f * rangeScale;
			const float weaveNear = 750.0f * rangeScale;
			const float offset = distance > weaveFar ? 30.0f :
				(targetIsInfantry ? (distance < 550.0f ? 90.0f : 35.0f) : (distance < weaveNear ? 120.0f : 50.0f));
			const float bearing = YawTo(origin, targetAt);
			float yaw = NormalizeYaw(bearing + v.fightDir * offset);
			// Narrow road (rainbowroad +-1650): weave the way that has ground ahead.
			if (!SafeHeading(origin, yaw, 900.0f))
			{
				const float other = NormalizeYaw(bearing - v.fightDir * offset);
				if (SafeHeading(origin, other, 900.0f))
				{
					v.fightDir = -v.fightDir;
					yaw = other;
				}
				else
					yaw = bearing; // both sides drop off: straight at the target
			}
			driveTo = origin + YawDir(yaw) * 600.0f;
			arrive = 0.0f;
			throttle = distance > weaveFar ? 0.6f : 0.45f;
			v.fightMove = true;
			if (now >= v.nextFightLog)
			{
				v.nextFightLog = now + 6.0f;
				RCBOT_DIAG("[RCBOT2] vehicle fight-move userid=%d target=%d dist=%.0f dir=%.0f offset=%.0f vrole=%s\n", userId,
					engine->IndexOfEdict(target), distance, v.fightDir, offset,
					EmpiresSquadDoctrine::VehicleRoleName(vehDoc.role));
			}
		}
	}

	// Fair test start (rcbot_empires_vehicle_hold): wait where bought until both teams are ready.
	// Mode 2 also holds stationary while firing (controlled range tests).
	if ((rcbot_empires_vehicle_hold.GetInt() >= 2 || (rcbot_empires_vehicle_hold.GetBool() && target == nullptr)) &&
		!v.commanderCV)
	{
		driveTo = origin;
		arrive = 200.0f;
		throttle = 0.0f;
		v.fightMove = false;
	}

	// TODO 8.4: advance together. On the way to the front a tank with an escorting engineer waits while
	// it is more than 1500 HU ahead (until < 800), at most 15 s, then drives on for at least 30 s.
	if (rcbot_empires_tank_escort.GetBool() && target == nullptr && !v.commanderCV && !v.retreating &&
		(v.goalKind == 2 || v.goalKind == 3 || v.goalKind == 4) && team >= 0 && team < 4)
	{
		const EscortClaim& claim = s_escortClaim[team];
		edict_t* escort = nullptr;
		if (claim.vehicle == v.vehicleIndex && now < claim.until)
			for (int i = 1; i <= gpGlobals->maxClients && escort == nullptr; ++i)
			{
				edict_t* p = engine->PEntityOfEntIndex(i);
				if (p != nullptr && !p->IsFree() && engine->GetPlayerUserId(p) == claim.engineerUserId &&
					CBotGlobals::entityIsAlive(p))
					escort = p;
			}
		const float gap = escort != nullptr ? Dist2D(origin, CBotGlobals::entityOrigin(escort)) : 0.0f;
		const RepairRequest& rr = s_repairRequest[team];
		const bool repairCalled = escort != nullptr && rr.vehicle == v.vehicleIndex && now <= rr.until &&
			rr.engineerUserId == claim.engineerUserId;
		if (escort == nullptr || (v.escortWaitSince > 0.0f && gap < (repairCalled ? 600.0f : 800.0f)))
		{
			if (v.escortWaitSince > 0.0f)
				RCBOT_DIAG("[RCBOT2] tank-escort wait-end userid=%d veh=%d gap=%.0f waited=%.1f\n", userId,
					v.vehicleIndex, gap, now - v.escortWaitSince);
			v.escortWaitSince = 0.0f;
		}
		else if (v.escortWaitSince > 0.0f && now - v.escortWaitSince > 15.0f)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=tank-escort-wait stage=1 reason=escort-slow veh=%d gap=%.0f\n",
				v.vehicleIndex, gap);
			v.escortWaitSince = 0.0f;
			v.escortWaitBlockedUntil = now + 30.0f;
		}
		// A human driver does not park in the lane for a walking engineer (user 29.11., Canyon 120448: #22 stood
		// 40x 5-10 s mid-road); the escort follows and the tank holds only while being repaired.
		else if (rcbot_empires_tank_escort_wait.GetBool() && v.escortWaitSince == 0.0f && gap > 1500.0f &&
			now >= v.escortWaitBlockedUntil)
		{
			v.escortWaitSince = now;
			RCBOT_DIAG("[RCBOT2] tank-escort wait userid=%d veh=%d gap=%.0f\n", userId, v.vehicleIndex, gap);
		}
		// The escort is repairing this tank (its call stands): hold still, at most 30 s.
		const bool beingRepaired = repairCalled && gap < (v.escortRepairHoldSince > 0.0f ? 900.0f : 600.0f);
		if (beingRepaired && v.escortRepairHoldSince == 0.0f)
		{
			v.escortRepairHoldSince = now;
			RCBOT_DIAG("[RCBOT2] tank-escort repair-hold userid=%d veh=%d gap=%.0f\n", userId, v.vehicleIndex, gap);
		}
		else if (!beingRepaired && v.escortRepairHoldSince > 0.0f)
		{
			RCBOT_DIAG("[RCBOT2] tank-escort repair-hold-end userid=%d veh=%d held=%.1f req_veh=%d req_left=%.1f req_eng=%d escort=%d gap=%.0f\n",
				userId, v.vehicleIndex, now - v.escortRepairHoldSince, rr.vehicle, rr.until - now, rr.engineerUserId,
				claim.engineerUserId, gap);
			v.escortRepairHoldSince = 0.0f;
		}
		if (v.escortWaitSince > 0.0f || (v.escortRepairHoldSince > 0.0f && now - v.escortRepairHoldSince < 30.0f))
		{
			driveTo = origin;
			arrive = 200.0f;
			throttle = 0.0f;
		}
	}
	else
	{
		v.escortWaitSince = 0.0f;
		v.escortRepairHoldSince = 0.0f;
	}

	lawlietDriveTo = driveTo;
	lawlietArrive = arrive;
	lawlietThrottle = throttle;
	lawlietHold = false;
	lawlietDrive = client > 0 && EmpiresLawlietOverrideDriving(
		team, client, v.vehicleIndex, lawlietDriveTo, lawlietArrive, lawlietThrottle, lawlietHold);
	if (lawlietDrive)
		v.retreating = false;


	return false;
}

bool CBotEmpires::tickEmpiresVehicleRoute(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int team = ctx.team;
	edict_t* const vehicle = ctx.vehicle;
	const Vector& origin = ctx.origin;
	const float heading = ctx.heading;
	const int turnTestMode = ctx.turnTestMode;
	const bool turnTest = ctx.turnTest;
	const float speed = ctx.speed;
	const float forwardSpeed = ctx.forwardSpeed;
	const int chassis = ctx.chassis;
	edict_t* const target = ctx.target;
	const bool targetIsVehicle = ctx.targetIsVehicle;
	Vector& driveTo = ctx.driveTo;
	float& throttle = ctx.throttle;
	float& arrive = ctx.arrive;
	const bool drivingToPad = ctx.drivingToPad;
	bool& closeManeuver = ctx.closeManeuver;
	bool& onRoute = ctx.onRoute;
	bool& clipBlockedRoute = ctx.clipBlockedRoute;
	Vector& maneuverFrom = ctx.maneuverFrom;
	Vector& maneuverNext = ctx.maneuverNext;
	float& curveSpeed = ctx.curveSpeed;
	bool& routeTight = ctx.routeTight;
	bool& regulateCurveSpeed = ctx.regulateCurveSpeed;
	bool& precisionBraking = ctx.precisionBraking;
	Vector& holdGoal = ctx.holdGoal;
	float& holdArrive = ctx.holdArrive;

	if (turnTest)
	{
		v.view = QAngle(0, heading, 0);
		// A debug vehicle drops from above the buyer. Let the suspension settle
		// before accelerating so mid-air input cannot enter either sample.
		if (now - v.stageSince < 1.0f || (v.turnTestStart == 0.0f &&
			now - v.stageSince <= 5.0f && std::fabs(v.velocity.z) > 40.0f))
			return true;
		const Vector ahead = origin + YawDir(heading) * 420.0f;
		const bool slow = v.turnTestStart == 0.0f && now - v.stageSince > 5.0f;
		if (slow || !SafeHeading(origin, heading, 420.0f) ||
			!DriveLineClear(origin, ahead, v.width * 0.5f, vehicle, nullptr, false, v.padInside ? -1 : chassis) || target != nullptr)
		{
			v.turnTestStart = -1.0f;
			RCBOT_DIAG("[RCBOT2] vehicle turn-test abort userid=%d chassis=%d reason=%s\n",
				userId, chassis, slow ? "entry-speed-timeout" : "obstruction-or-contact");
			return true;
		}
		if (v.turnTestStart == 0.0f && forwardSpeed >= (turnTestMode >= 3 ? 500.0f : 350.0f))
		{
			v.turnTestStart = now;
			v.turnTestHeading = heading;
			v.turnTestMode = turnTestMode;
		}
		const float elapsed = v.turnTestStart > 0.0f ? now - v.turnTestStart : -1.0f;
		const bool straight = elapsed >= 0.0f && v.turnTestMode >= 3;
		const bool stopped = straight && forwardSpeed <= 80.0f;
		const bool finished = elapsed >= 2.0f || stopped;
		v.forward = kMaxMove;
		if (straight)
			v.forward = v.turnTestMode == 4 && !finished ? -kMaxMove * 0.6f : 0.0f;
		v.side = !straight && elapsed >= 0.0f && elapsed < 0.5f ? kMaxMove : 0.0f;
		v.buttons = elapsed >= 0.0f && elapsed < 0.2f && v.turnTestMode == 2 ? 0x08000000 : 0;
		if (elapsed >= 0.0f && (now >= v.turnTestNextSample || finished))
		{
			v.turnTestNextSample = now + 0.1f;
			RCBOT_DIAG("[RCBOT2] vehicle turn-test %s userid=%d chassis=%d mode=%d t=%.3f "
				"pos=(%.1f %.1f %.1f) heading=%.1f yaw=%.1f speed=%.1f fwd=%.1f lateral=%.1f\n",
				finished ? "end" : "sample", userId, chassis, v.turnTestMode, elapsed,
				origin.x, origin.y, origin.z, heading, NormalizeYaw(heading - v.turnTestHeading),
				speed, forwardSpeed, DotProduct(v.velocity, YawDir(heading + 90.0f)));
		}
		if (finished)
			v.turnTestStart = -1.0f;
		return true;
	}
	closeManeuver = (v.billNye && targetIsVehicle) ||
		(v.retreating && v.padInside && v.padEntryValid) ||
		(target != nullptr && !v.returnFire.longShot && Dist2D(origin, driveTo) < 900.0f &&
			DriveLineClear(origin, driveTo, v.width * 0.5f, vehicle, nullptr, false, v.padInside ? -1 : chassis));
	onRoute = false;
	clipBlockedRoute = false;
	maneuverFrom = origin; // start of the route line the local planner scores against
	maneuverNext = origin; // route point after the lookahead point
	curveSpeed = 0.0f;
	routeTight = false;
	regulateCurveSpeed = target == nullptr && !v.padInside &&
		!v.billNye && rcbot_empires_vehicle_curve_speed.GetBool();
	precisionBraking = rcbot_empires_vehicle_path_precision.GetBool();
	// The stand itself, before a route point replaces it (arrive is 0 while a route is followed).
	holdGoal = driveTo;
	holdArrive = arrive;
	if (!closeManeuver && Dist2D(origin, driveTo) > 300.0f)
	{
		const Vector routeTarget = driveTo;
		const edict_t* drivenCV = v.commanderCV ? vehicle : nullptr;
		const edict_t* sightVehicle = v.padInside ? nullptr : vehicle;
		bool wallOrQuarantineInvalidated = false;
		if (rcbot_empires_vehicle_wall_ahead.GetBool() && now >= v.nextWallCheck && v.route.size() >= 2 &&
			v.routeIndex < v.route.size())
		{
			v.nextWallCheck = now + 0.2f;
			float wallAhead = 0.0f;
			// Slightly narrower than the planned corridor, so a route that just clears the wall stays.
			const int wall = EngineerWallOnRoute(origin, v.route, v.routeIndex, (std::max)(40.0f, v.width * 0.5f - 24.0f),
				(std::max)(700.0f, speed * 2.2f), wallAhead);
			if (wall != 0)
			{
				RCBOT_DIAG("[RCBOT2] vehicle wall-ahead userid=%d wall=%d ahead=%.0f speed=%.0f pos=(%.0f %.0f %.0f) tick=%d\n",
					userId, wall, wallAhead, speed, origin.x, origin.y, origin.z, gpGlobals->tickcount);
				v.nextReplan = now;
				wallOrQuarantineInvalidated = true;
				// Too close to turn away at this speed: brake first (a tank on top of a wall piece does not get off).
				if (wallAhead < speed * 0.9f + 100.0f && forwardSpeed > 150.0f)
					v.wallBrakeUntil = now + 1.5f;
				v.nextWallCheck = now + 1.5f; // the new route may still touch it: no plan every frame
			}
			else
			{
				// Etappe B2 (V3): If a newly quarantined wedged vehicle now blocks our active route
				// ahead (e.g. West Gate), break corridor hysteresis and replan immediately onto a free gate.
				EmpiresRefreshVehicleQuarantineLive(now);
				const auto& qReg = EmpiresGetVehicleQuarantineRegistry();
				if (qReg.ActiveCount(now) > 0 && v.routeIndex < v.route.size())
				{
					constexpr std::size_t kMaxCheckPts = 64;
					float ptsX[kMaxCheckPts];
					float ptsY[kMaxCheckPts];
					std::size_t nPts = 0;
					ptsX[nPts] = origin.x;
					ptsY[nPts++] = origin.y;
					for (std::size_t ri = v.routeIndex; ri < v.route.size() && nPts < kMaxCheckPts; ++ri)
					{
						ptsX[nPts] = v.route[ri].x;
						ptsY[nPts++] = v.route[ri].y;
					}
					if (qReg.RouteTouchesQuarantine(ptsX, ptsY, nPts, v.vehicleIndex, now))
					{
						v.nextReplan = now;
						v.nextWallCheck = now + 1.5f;
						wallOrQuarantineInvalidated = true;
					}
				}
			}
		}
		const float originToGoalDist = Dist2D(origin, driveTo);
		const float routeGoalShift = Dist2D(v.routeGoal, driveTo);
		const bool rawGoalShifted = EmpiresVehicleCorridor::ShouldTriggerGoalMoveReplan(
			v.goalKind, originToGoalDist, routeGoalShift);
		// Prevent corridor-hold A* storm: when corridor-hold kept the committed route and restored
		// prevRouteGoal, routeGoalShift remains large (>1600 HU). Never let goalShifted preempt
		// v.nextReplan back-to-back on an active non-empty route (explicit goal switches like
		// retreat/crate/stuck already set v.nextReplan = 0.0f and replan immediately).
		const bool goalShifted = rawGoalShifted && !v.kTurn.active && !v.localEscape.active &&
			(v.route.empty() || now >= v.lastReplanAt + 6.0f);
		bool deferPeriodicReplan = false;
		const std::uint64_t navEpochNow = RCBotNavMesh::VehicleNavWorldEpoch();
		if (!v.retreating && v.lastReplanEpoch != 0 && navEpochNow != v.lastReplanEpoch)
		{
			// A map gate/door opened, a clip disabled/removed, or a wall was destroyed:
			// re-evaluate unlocked flags and shorter open-door corridors promptly.
			if (v.nextReplan > now + 0.5f)
				v.nextReplan = now + 0.5f;
			if (v.nextTargetPick > now + 0.5f)
				v.nextTargetPick = now + 0.5f;
		}
		if (now >= v.nextReplan && !goalShifted && !wallOrQuarantineInvalidated)
		{
			EmpiresPerf::VehicleReplanThrottleInput rtIn;
			rtIn.hasRoute = !v.route.empty();
			rtIn.routeFailed = v.routeFailed;
			rtIn.goalShifted = goalShifted;
			rtIn.wallOrQuarantineInvalidated = wallOrQuarantineInvalidated;
			rtIn.inLocalTurnOrRecovery = (v.pivotWatch.since >= 0.0f) || (now < v.reverseUntil) ||
				(v.cvBackUntil > 0.0f) || v.retreatCorridor.active || (v.retreatReverseUntil > 0.0f) ||
				(now < v.pushUntil) || v.detourActive || v.kTurn.active || v.localEscape.active;
			rtIn.speed = speed;
			rtIn.movedSinceLastReplan = Dist2D(origin, v.lastReplanOrigin);
			rtIn.elapsedSinceLastReplan = now >= v.lastReplanAt ? (now - v.lastReplanAt) : 100.0f;
			rtIn.epochChangedSinceLastReplan = (v.lastReplanEpoch != 0 && navEpochNow != v.lastReplanEpoch);
			if (EmpiresPerf::ShouldDeferVehiclePeriodicReplan(rtIn))
			{
				deferPeriodicReplan = true;
				v.nextReplan = now + 1.0f;
			}
		}
		if (!deferPeriodicReplan && (now >= v.nextReplan || goalShifted) &&
			EmpiresHeavyBudgetCanStart(v.route.empty() && originToGoalDist <= 600.0f, originToGoalDist))
		{
			const bool sameGoal = !goalShifted;
			const Vector prevRouteGoal = v.routeGoal;
			v.nextManeuver = 0.0f;
			v.nextReplan = now + 4.0f;
			v.routeGoal = driveTo;
			v.lastReplanOrigin = origin;
			v.lastReplanAt = now;
			v.lastReplanEpoch = navEpochNow;
			RCBotNavMesh::Path path;
			const auto planRoute = [&]() {
				return RCBotNavMesh::BuildVehiclePath(origin, driveTo, path, v.width, true, v.waterDepth, vehicle,
					v.commanderCV ? rcbot_empires_cv_max_climb.GetFloat() : 0.0f, v.clearanceHeight);
			};
			RCBotNavMesh::PathResult result = planRoute();
			if (result != RCBotNavMesh::PathResult::SUCCESS && ReleaseVehicleOverhangTrap(v, origin, now, userId, "route"))
				result = planRoute();
			const bool ok = result == RCBotNavMesh::PathResult::SUCCESS && path.points.size() >= 2;
			// A crate the vehicle cannot reach (DMZ run 20261128-114103: NF crate on a ledge at z 1498, partial
			// route ended 3469 short, then no-path; the tank pushed into a cliff for 3 minutes).
			if (v.crateIndex >= 0 && rcbot_empires_vehicle_crate_reach.GetBool() &&
				(!ok || (path.points.back() - driveTo).Length() > 850.0f))
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=2 reason=crate-unreachable userid=%d veh=%d crate=%d "
					"result=%s end_gap=%.0f\n", userId, v.vehicleIndex, v.crateIndex, RCBotNavMesh::PathResultName(result),
					path.points.empty() ? -1.0f : (path.points.back() - driveTo).Length());
				v.SkipCrate(v.crateIndex, now);
				v.crateIndex = -1;
			}
			// User feedback 04.12.: if the route to a repair pad entrance returns no-path (e.g. a
			// turret or obstacle blocks that side), switch immediately to the other entrance instead
			// of pushing into the obstacle; after both entrances fail, skip this pad for 60 s.
			if (!ok && drivingToPad && !v.padInside && v.padStation > 0)
			{
				++v.padNoPathCount;
				++v.padEntryAttempt;
				const int failedStation = v.padStation;
				v.padStation = -1;
				v.padEntryValid = false;
				v.padBayCenterValid = false;
				v.nextReplan = now + 1.0f;
				if (v.padNoPathCount >= 2)
				{
					v.padSkip.MarkSkipped(failedStation, now,
						EmpiresPerf::VehiclePadCooldownTable::kDefaultSkipSeconds,
						origin.x, origin.y, RCBotNavMesh::VehicleNavWorldEpoch());
					v.padNoPathCount = 0;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=2 reason=pad-entry-no-path userid=%d veh=%d station=%d skip=60s\n",
						userId, v.vehicleIndex, failedStation);
				}
				else
				{
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=pad-entry-no-path userid=%d veh=%d station=%d try=%d\n",
						userId, v.vehicleIndex, failedStation, v.padEntryAttempt);
				}
			}
			else if (ok && drivingToPad)
			{
				v.padNoPathCount = 0;
			}
			if (static_cast<int>(result) != v.routeResult || (ok && v.route.empty()) || path.partial != v.routePartial)
				RCBOT_DIAG("[RCBOT2] vehicle route userid=%d result=%s%s points=%zu length=%.0f from=(%.0f %.0f %.0f) "
					"to=(%.0f %.0f %.0f) width=%.0f end_gap=%.0f\n", userId, RCBotNavMesh::PathResultName(result),
					path.partial ? "-partial" : "", path.points.size(), path.length, origin.x, origin.y, origin.z,
					driveTo.x, driveTo.y, driveTo.z, v.width,
					path.points.empty() ? -1.0f : Dist2D(path.points.back(), driveTo));
			if (ok)
			{
				v.noRouteCount = 0;
			}
			else if (!v.retreating && !drivingToPad && now >= v.padExitUntil && !v.commanderCV && v.exitUntil <= 0.0f)
			{
				++v.noRouteCount;
			}
			float prevWallTmp = 0.0f;
			const bool prevRouteBlocked = !v.route.empty() &&
				(RCBotNavMesh::HasBlockedVehicleEdgeOnAreas(v.routeAreas, v.clearanceHeight) ||
				 (EngineerWallOnRoute(origin, v.route, v.routeIndex, v.width * 0.5f, 1600.0f, prevWallTmp) != 0));
			// No path from here (slid off the route on a slope): without a route the driver steered
			// straight at the goal, over the shore into the sea, and the NF CV drowned (Palmbay
			// 20261125-135810, game over at 7:14). Keep driving the last route to the same goal
			// until a new plan succeeds; it leads back onto mesh the planner knows.
			if (!ok && EmpiresVehicleGateWall::ShouldKeepPreviousRouteOnFailedReplan(
				rcbot_empires_vehicle_keep_route.GetBool(), sameGoal,
				target != nullptr && !v.returnFire.longShot,
				v.route.size(), wallOrQuarantineInvalidated, prevRouteBlocked, false))
			{
				if (static_cast<int>(result) != v.routeResult)
					RCBOT_DIAG("[RCBOT2] vehicle route-keep userid=%d result=%s idx=%zu/%zu pos=(%.0f %.0f %.0f)\n",
						userId, RCBotNavMesh::PathResultName(result), v.routeIndex, v.route.size(),
						origin.x, origin.y, origin.z);
				v.routeResult = static_cast<int>(result);
				v.nextReplan = now + 2.0f;
			}
			else
			{
				// Etappe B2 (V2): Macro gate / corridor hysteresis for moving far goals (e.g. kind=cv).
				// A 500-750 HU lateral jiggle of a distant enemy CV must not flip an unblocked active
				// exit corridor (East Gate <-> West Gate) unless the new path brings a large genuine savings.
				bool keepCommittedCorridor = false;
				if (ok && !drivingToPad && !v.route.empty() && v.routeIndex < v.route.size() &&
					!v.routeFailed && !v.routePartial && originToGoalDist > 2200.0f)
				{
					auto sampleCorridorAnchor = [](const Vector& from, const std::vector<Vector>& pts,
						std::size_t startIdx, float targetArc, float& outRemainingLen) -> Vector {
						Vector anchor = pts.back();
						bool picked = false;
						float acc = 0.0f;
						Vector prev = from;
						for (std::size_t k = startIdx; k < pts.size(); ++k)
						{
							const float seg = Dist2D(prev, pts[k]);
							acc += seg;
							if (!picked && acc >= targetArc)
							{
								anchor = pts[k];
								picked = true;
							}
							prev = pts[k];
						}
						outRemainingLen = acc;
						return anchor;
					};
					float oldRemLen = 0.0f;
					Vector oldAnchor = sampleCorridorAnchor(origin, v.route, v.routeIndex, 2000.0f, oldRemLen);
					if (v.ctxNarrow && Dist2D(origin, v.ctxGatePoint) < 3500.0f &&
						Dist2D(origin, v.ctxGatePoint) > 120.0f)
					{
						oldAnchor = v.ctxGatePoint;
					}
					float newPathLen = 0.0f;
					const Vector newAnchor = sampleCorridorAnchor(origin, path.points, 1, 2000.0f, newPathLen);
					float wallAheadTmp = 0.0f;
					bool routeQuarantined = false;
					{
						const auto& qReg = EmpiresGetVehicleQuarantineRegistry();
						if (qReg.ActiveCount(now) > 0)
						{
							constexpr std::size_t kMaxCheckPts = 64;
							float ptsX[kMaxCheckPts];
							float ptsY[kMaxCheckPts];
							std::size_t nPts = 0;
							ptsX[nPts] = origin.x;
							ptsY[nPts++] = origin.y;
							for (std::size_t ri = v.routeIndex; ri < v.route.size() && nPts < kMaxCheckPts; ++ri)
							{
								ptsX[nPts] = v.route[ri].x;
								ptsY[nPts++] = v.route[ri].y;
							}
							routeQuarantined = qReg.RouteTouchesQuarantine(ptsX, ptsY, nPts, v.vehicleIndex, now);
						}
					}
					const bool currentBlocked = (v.stuckReverses > 0) || routeQuarantined ||
						(v.routeResult == static_cast<int>(RCBotNavMesh::PathResult::VEHICLE_CLIP_BLOCKED)) ||
						RCBotNavMesh::HasBlockedVehicleEdgeOnAreas(v.routeAreas, v.clearanceHeight) ||
						(EngineerWallOnRoute(origin, v.route, v.routeIndex, v.width * 0.5f, 1400.0f, wallAheadTmp) != 0);
					EmpiresVehicleCorridor::CorridorHysteresisInput hIn;
					hIn.originX = origin.x;
					hIn.originY = origin.y;
					hIn.oldAnchorX = oldAnchor.x;
					hIn.oldAnchorY = oldAnchor.y;
					hIn.newAnchorX = newAnchor.x;
					hIn.newAnchorY = newAnchor.y;
					hIn.oldRemainingLen = oldRemLen;
					hIn.newPathLen = path.length > 1.0f ? path.length : newPathLen;
					hIn.goalShiftDist = Dist2D(prevRouteGoal, driveTo);
					hIn.currentCorridorBlocked = currentBlocked;
					hIn.hasCommittedCorridor = oldRemLen > 800.0f;
					const EmpiresVehicleCorridor::CorridorHysteresisDecision hDec =
						EmpiresVehicleCorridor::EvaluateCorridorHysteresis(hIn);
					if (hDec.keepCurrentCorridor)
					{
						keepCommittedCorridor = true;
						v.routeGoal = prevRouteGoal;
						RCBOT_DIAG("[RCBOT2] vehicle corridor-hold userid=%d veh=%d goal_kind=%d angle=%.0f sep=%.0f "
							"savings=%.0f old_rem=%.0f new_len=%.0f\n",
							userId, v.vehicleIndex, v.goalKind, hDec.anchorAngleDiffDeg,
							hDec.anchorSeparation, hDec.expectedSavings, oldRemLen, hIn.newPathLen);
					}
				}
				if (keepCommittedCorridor || (ok && path.length > 2500.0f && v.stuckReverses == 0 && !drivingToPad))
				{
					// Healthy long cross-map route: local wall/quarantine/edge checks still run at
					// 0.35-1.5 s and goalShifted / stuck / epoch changes preempt immediately, so
					// periodic full-map replans only need to refresh every 12 s instead of 4 s.
					v.nextReplan = now + 12.0f;
				}
				if (!keepCommittedCorridor)
				{
					v.routePartial = ok && path.partial;
					v.routeResult = static_cast<int>(result);
					v.routeFailed = !ok;
					v.route = ok ? path.points : std::vector<Vector>();
					v.routePrecise = ok ? path.precisePoints : std::vector<Vector>();
					v.preciseIndex = static_cast<std::size_t>(-1);
					v.routeAreas = ok ? path.areaIds : std::vector<unsigned int>();
					v.routeIndex = 1;
					if (ok && rcbot_empires_vehicle_lane_pass.GetBool() && speed >= 120.0f && v.route.size() >= 3)
					{
						constexpr std::size_t kMaxHandoffPts = 6u;
						EmpiresVehicleHighway::Vec2 hPts[kMaxHandoffPts];
						bool hPrecise[kMaxHandoffPts] = {};
						const std::size_t hCount = (std::min)(v.route.size(), kMaxHandoffPts);
						for (std::size_t hi = 0; hi < hCount; ++hi)
						{
							hPts[hi] = {v.route[hi].x, v.route[hi].y};
							for (const Vector& pr : v.routePrecise)
							{
								if (Dist2D(pr, v.route[hi]) < 2.0f)
								{
									hPrecise[hi] = true;
									break;
								}
							}
						}
						const std::size_t candIdx = EmpiresVehicleHighway::PickSmoothReplanStartIndex(
							{origin.x, origin.y}, heading, speed, v.width, hPts, hPrecise, hCount);
						if (candIdx > 1u && candIdx < v.route.size() &&
							!RCBotNavMesh::VehicleClipBlocks(origin, v.route[candIdx], v.width) &&
							(drivenCV != nullptr
								? DriveLineClear(origin, v.route[candIdx], v.width * 0.5f, drivenCV, nullptr, true)
								: DriveLineClear(origin, v.route[candIdx], v.width * 0.5f, sightVehicle, nullptr, false,
									v.padInside ? -1 : chassis)))
						{
							v.routeIndex = candIdx;
						}
					}
				}
			}
		}
		clipBlockedRoute = v.route.empty() &&
			v.routeResult == static_cast<int>(RCBotNavMesh::PathResult::VEHICLE_CLIP_BLOCKED);
		// 9.8: without a path the CV drove straight at its goal from the Palmbay shore lowland, up a
		// >40 deg bank, slid back and drowned (run 20261125-171744, game over at 10:53). End the drive;
		// the commander drops the site and picks another one.
		if (v.route.empty() && v.routeFailed && v.commanderCV && !v.cvHunt && !v.cvArrived && target == nullptr &&
			rcbot_empires_cv_no_path_stop.GetBool())
		{
			v.cvArrived = true;
			v.cvEnd = "no-path";
			RCBOT_DIAG("[RCBOT2] stall-escalate who=cv userid=%d stage=3 reason=no-path pos=(%.0f %.0f %.0f) "
				"goal=(%.0f %.0f %.0f)\n", userId, origin.x, origin.y, origin.z, driveTo.x, driveTo.y, driveTo.z);
		}
		if (v.route.empty() && v.routeFailed && !v.commanderCV && !v.retreating &&
			!drivingToPad && !v.padInside && now >= v.padExitUntil &&
			!v.billNye && target == nullptr && v.exitUntil <= 0.0f)
		{
			if (v.noRouteCount >= 2 && v.goalValid)
			{
				const unsigned blockGen = RCBotNavMesh::BlockGeneration();
				RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=2 reason=goal-no-path userid=%d veh=%d kind=%d goal=(%.0f %.0f)\n",
					userId, v.vehicleIndex, v.goalKind, v.goal.x, v.goal.y);
				if (v.stuckReverses == 0 && !v.kTurn.active && !v.localEscape.active)
				{
					g_vehicleUnreachableGoals.MarkPointBlocked(
						team, v.goal.x, v.goal.y, navEpochNow, blockGen, now, v.vehicleIndex);
				}
				if (v.goalKind == 2)
				{
					v.skippedFront = v.supportFlag;
					v.skipFrontUntil = now + 30.0f;
					v.skipFrontEpochScoped = true;
					v.skipFrontNavEpoch = navEpochNow;
					v.skipFrontBlockGen = blockGen;
					v.supportKnown = false;
					g_flagCapRegistry.Release(v.vehicleIndex);
					v.flagCap.ClearActiveGoal();
				}
				else if (v.goalKind == 3)
				{
					v.pushAvoidFor = v.pushHoldFor;
					v.pushAvoidUntil = now + 30.0f;
					v.pushAvoidEpochScoped = true;
					v.pushAvoidNavEpoch = navEpochNow;
					v.pushAvoidBlockGen = blockGen;
					v.pushHoldKnown = false;
				}
				v.goalValid = false;
				v.goalKind = -1;
				v.route.clear();
				v.routeAreas.clear();
				v.nextTargetPick = now;
				v.noRouteCount = 0;
			}
			// Never drive blind straight-line full throttle into a closed door, placed engineer wall, or cliff.
			driveTo = origin;
			throttle = 0.0f;
			arrive = 250.0f;
			holdGoal = origin;
			holdArrive = 250.0f;
		}
		if (!v.route.empty())
		{
			// Tight-lane points (rcbot_empires_vehicle_wall_clearance): reached within 90, no lookahead past them;
			// after 8 s on one of them the normal rules apply again so a missed point cannot trap the driver.
			auto isPrecise = [&](std::size_t index) {
				if (index >= v.route.size())
					return false;
				for (const Vector& point : v.routePrecise)
					if (Dist2D(point, v.route[index]) < 2.0f)
						return true;
				return false;
			};
			// Only the current target ages; a point ahead keeps its full time.
			auto precisePoint = [&](std::size_t index) {
				if (!isPrecise(index))
					return false;
				if (index != v.routeIndex)
					return true;
				if (v.preciseIndex != index)
				{
					v.preciseIndex = index;
					v.preciseSince = now;
				}
				return now - v.preciseSince < 8.0f;
			};
			// Advance past points we reached or passed.
			while (v.routeIndex + 1 < v.route.size())
			{
				const Vector& p = v.route[v.routeIndex];
				const Vector& q = v.route[v.routeIndex + 1];
				Vector seg = q - p;
				seg.z = 0.0f;
				Vector toP = p - origin;
				toP.z = 0.0f;
				const float distToP = Dist2D(origin, p);
				const bool reached = precisePoint(v.routeIndex) ? distToP < 90.0f :
					(distToP < (std::max)(160.0f, v.width) ||
					 (DotProduct(toP, seg) < 0.0f && toP.Length() < 450.0f));
				trace_t blocked;
				// Non-CV vehicles also check line-of-sight before advancing early (distToP >= 120),
				// so they do not skip the gate-entry waypoint and clip Crossroads gate center pillars.
				const bool lineClear = drivenCV != nullptr
					? DriveLineClear(origin, q, v.width * 0.5f, drivenCV, &blocked, true)
					: (distToP < 120.0f || DriveLineClear(origin, q, v.width * 0.5f, sightVehicle, &blocked, false, v.padInside ? -1 : chassis));
				if (reached && lineClear)
					++v.routeIndex;
				else
				{
					if (reached && now >= v.nextAdvanceLog)
					{
						v.nextAdvanceLog = now + 1.0f;
						const edict_t* hitEdict = blocked.m_pEnt != nullptr ? servergameents->BaseEntityToEdict(blocked.m_pEnt) : nullptr;
						RCBOT_DIAG("[RCBOT2] vehicle advance-blocked userid=%d idx=%zu/%zu pos=(%.0f %.0f %.0f) p=(%.0f %.0f) q=(%.0f %.0f) hit=%s frac=%.2f at=(%.0f %.0f %.0f)\n",
							userId, v.routeIndex, v.route.size(), origin.x, origin.y, origin.z, p.x, p.y, q.x, q.y,
							hitEdict != nullptr ? hitEdict->GetClassName() : "world", blocked.fraction, blocked.endpos.x,
							blocked.endpos.y, blocked.endpos.z);
					}
					break;
				}
			}
			// Off the route: plan again soon.
			if (Dist2D(origin, v.route[v.routeIndex]) > 1200.0f)
				v.nextReplan = (std::min)(v.nextReplan, now + 0.5f);
			// Scan ahead along the route (up to ~1100 HU, cached per routeIndex and short time/distance window)
			// for the next tight passage using world + static props + solid buildings/gates, so both lookahead
			// and context steering prepare before entering the bend in front of a gate.
			const bool rayCacheOn = rcbot_empires_ray_lookahead_cache.GetBool();
			const bool narrowWindowFresh = rayCacheOn &&
				v.ctxNarrowRouteSize == v.route.size() &&
				now >= v.ctxNarrowAtTime && (now - v.ctxNarrowAtTime) <= EmpiresPerf::VehicleLookaheadCacheEntry::kMaxAgeSec &&
				Dist2D(origin, v.ctxNarrowOrigin) <= EmpiresPerf::VehicleLookaheadCacheEntry::kMaxMoveHU &&
				(!v.ctxNarrow || v.ctxGateRouteIndex >= v.routeIndex);
			if (rcbot_empires_vehicle_context_steer.GetBool() && enginetrace != nullptr &&
				v.routeIndex < v.route.size() && !narrowWindowFresh &&
				(v.ctxNarrowIndex != v.routeIndex || v.ctxNarrowRouteSize != v.route.size() ||
					Dist2D(v.ctxNarrowAt, v.route[v.routeIndex]) > 1.0f))
			{
				v.ctxNarrowIndex = v.routeIndex;
				v.ctxNarrowRouteSize = v.route.size();
				v.ctxNarrowAt = v.route[v.routeIndex];
				v.ctxNarrowAtTime = now;
				v.ctxNarrowOrigin = origin;
				v.ctxNarrow = false;
				v.ctxGateRouteIndex = static_cast<std::size_t>(-1);
				CVehicleSightFilter gateFilter(vehicle);
				const float halfWidth = v.width * 0.5f;
				float scanArc = 0.0f;
				for (std::size_t k = v.routeIndex; k + 1 < v.route.size() && k < v.routeIndex + 8; ++k)
				{
					if (k > v.routeIndex)
					{
						scanArc += Dist2D(v.route[k - 1], v.route[k]);
						if (scanArc > 1100.0f)
							break;
					}
					const Vector& cand = v.route[k];
					// Measure the passage axis over at least one vehicle width so a short navmesh edge
					// cannot tilt the gate axis.
					std::size_t axisEnd = k + 1;
					while (axisEnd + 1 < v.route.size() && axisEnd < k + 4 &&
						Dist2D(cand, v.route[axisEnd]) < v.width)
						++axisEnd;
					const float candAxis = YawTo(cand, v.route[axisEnd]);
					const Vector dir = YawDir(candAxis);
					const Vector side(-dir.y, dir.x, 0.0f);
					const float sideRayLen = halfWidth + 300.0f;
					float narrowest = 1.0e9f;
					bool foundTight = false;
					for (const float ahead : {0.0f, 200.0f})
					{
						const Vector at = cand + dir * ahead + Vector(0, 0, 40);
						float sideFree[2] = { sideRayLen, sideRayLen };
						const float signs[2] = { -1.0f, 1.0f };
						for (int si = 0; si < 2; ++si)
						{
							trace_t hit;
							Ray_t ray;
							ray.Init(at, at + side * (signs[si] * sideRayLen));
							enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &gateFilter, &hit);
							sideFree[si] = CtxWallFraction(hit) * sideRayLen;
						}
						if (EmpiresContextSteer::IsTightPassage(sideFree[0], sideFree[1], sideRayLen, v.width))
						{
							foundTight = true;
							narrowest = (std::min)(narrowest, sideFree[0] + sideFree[1]);
						}
					}
					if (foundTight)
					{
						v.ctxNarrow = true;
						v.ctxGateRouteIndex = k;
						v.ctxGatePoint = cand;
						v.ctxAxis = candAxis;
						v.ctxGateFree = (std::max)(0.0f, narrowest - v.width);
						break;
					}
				}
			}
			// Look ahead along the route as far as the body has a clear line; do not cut past an
			// upcoming tight passage while still approaching it.
			const float look = (std::max)(350.0f, (std::min)(1400.0f, 300.0f + speed * 0.7f));
			std::size_t pick = v.routeIndex;
			const bool lookCacheHit = rayCacheOn &&
				v.ctxLookCache.Matches(now, origin.x, origin.y, origin.z, heading, v.routeIndex, v.route.size()) &&
				v.ctxLookCache.narrow == v.ctxNarrow &&
				v.ctxLookCache.gateRouteIndex == v.ctxGateRouteIndex &&
				v.ctxLookCache.pickedIndex >= v.routeIndex &&
				v.ctxLookCache.pickedIndex < v.route.size();
			if (lookCacheHit)
			{
				pick = v.ctxLookCache.pickedIndex;
			}
			else
			{
				float along = Dist2D(origin, v.route[v.routeIndex]);
				for (std::size_t k = v.routeIndex + 1; k < v.route.size(); ++k)
				{
					if (!v.routePrecise.empty() && precisePoint(k - 1))
						break;
					if (v.ctxNarrow && k > v.ctxGateRouteIndex)
						break;
					along += Dist2D(v.route[k - 1], v.route[k]);
					if (along > look || std::fabs(v.route[k].z - origin.z) > 200.0f ||
						RCBotNavMesh::VehicleClipBlocks(origin, v.route[k], v.width) ||
						!DriveLineClear(origin, v.route[k], v.width * 0.5f, sightVehicle, nullptr, false, v.padInside ? -1 : chassis))
						break;
					pick = k;
				}
				if (rayCacheOn)
				{
					v.ctxLookCache.valid = true;
					v.ctxLookCache.cachedAt = now;
					v.ctxLookCache.origin[0] = origin.x;
					v.ctxLookCache.origin[1] = origin.y;
					v.ctxLookCache.origin[2] = origin.z;
					v.ctxLookCache.heading = heading;
					v.ctxLookCache.routeIndex = v.routeIndex;
					v.ctxLookCache.routeSize = v.route.size();
					v.ctxLookCache.pickedIndex = pick;
					v.ctxLookCache.narrow = v.ctxNarrow;
					v.ctxLookCache.gateRouteIndex = v.ctxGateRouteIndex;
				}
			}
			driveTo = v.route[pick];
			// TODO 48 (Stage 3): Continuous Pure-Pursuit lookahead along the route polyline eliminates
			// discrete waypoint-to-waypoint heading snaps on winding terrain while respecting tight gates.
			if (!v.padInside && !v.billNye && v.routeIndex < v.route.size() &&
				(v.routePrecise.empty() || !precisePoint(v.routeIndex)))
			{
				std::size_t stopIdx = v.route.size() - 1;
				if (v.ctxNarrow && v.ctxGateRouteIndex >= v.routeIndex && v.ctxGateRouteIndex < stopIdx)
					stopIdx = v.ctxGateRouteIndex;
				if (!v.routePrecise.empty())
				{
					for (std::size_t k = v.routeIndex; k <= stopIdx && k < v.routeIndex + 12u; ++k)
					{
						if (precisePoint(k))
						{
							stopIdx = k;
							break;
						}
					}
				}
				const bool tightNow = v.ctxNarrow && Dist2D(origin, v.ctxGatePoint) < EmpiresContextSteer::kPassagePreview;
				const float pursuitR = EmpiresContextSteer::PurePursuitLookaheadDistance(speed, tightNow);
				constexpr std::size_t kMaxPursuitPts = 14u;
				EmpiresContextSteer::Point2D ppPts[kMaxPursuitPts];
				std::size_t ppCount = 0;
				for (std::size_t k = v.routeIndex; k <= stopIdx && ppCount < kMaxPursuitPts; ++k)
				{
					ppPts[ppCount].x = v.route[k].x;
					ppPts[ppCount].y = v.route[k].y;
					++ppCount;
				}
				EmpiresContextSteer::Point2D ppTarget;
				if (ppCount > 0 && EmpiresContextSteer::ComputePurePursuitTarget(
					{origin.x, origin.y}, ppPts, ppCount, 0u, ppCount - 1u, pursuitR, ppTarget))
				{
					float pursuitZ = v.route[pick].z;
					(void)SampleVehicleTerrainZ(Vector(ppTarget.x, ppTarget.y, pursuitZ), origin.z,
						(std::max)(kRoadProbeUp, pursuitR * 0.75f + 40.0f), false, pursuitZ);
					const Vector pursuitVec(ppTarget.x, ppTarget.y, pursuitZ);
					if (Dist2D(origin, pursuitVec) >= 120.0f &&
						!RCBotNavMesh::VehicleClipBlocks(origin, pursuitVec, v.width) &&
						DriveLineClear(origin, pursuitVec, v.width * 0.48f, sightVehicle, nullptr, false,
							v.padInside ? -1 : chassis))
					{
						driveTo = pursuitVec;
					}
				}
				// Wave 4B-3 (TODO 77): Situational right-hand passing when an oncoming friendly
				// driven vehicle approaches along the same wide non-combat transit corridor.
				const float distToRouteGoal2D = v.route.empty() ? 0.0f : Dist2D(origin, v.route.back());
				if (rcbot_empires_vehicle_lane_pass.GetBool() &&
					rcbot_empires_world_snapshot_cache.GetBool() &&
					EmpiresVehicleHighway::ShouldApplyOncomingLanePass(
						target != nullptr && !v.returnFire.longShot, v.fightMove, v.retreating, v.padInside, v.billNye,
						tightNow, speed, v.route.size(), distToRouteGoal2D))
				{
					const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
					EmpiresVehicleHighway::OncomingFriendlyVehicle allies[16];
					std::size_t allyCount = 0;
					for (const EmpiresSnapshotVehicle& sv : snap.vehicles)
					{
						if (allyCount >= 16u)
							break;
						if (!sv.alive || sv.isWreck || sv.team != team || sv.entIndex == v.vehicleIndex ||
							sv.driverClient <= 0 || sv.edict == nullptr || sv.edict->GetCollideable() == nullptr)
						{
							continue;
						}
						const float allyYaw = sv.edict->GetCollideable()->GetCollisionAngles().y;
						allies[allyCount++] = {sv.origin.x, sv.origin.y, sv.origin.z, allyYaw, 0.0f};
					}
					if (allyCount > 0)
					{
						const Vector tang3D = driveTo - origin;
						const float rightOff = EmpiresVehicleHighway::ComputeOncomingRightLaneOffset(
							{origin.x, origin.y}, origin.z, {tang3D.x, tang3D.y}, v.width, allies, allyCount);
						if (rightOff > 0.0f)
						{
							const float tLen = Dist2D(origin, driveTo);
							if (tLen > 80.0f)
							{
								const float tx = tang3D.x / tLen;
								const float ty = tang3D.y / tLen;
								// In Source world XY (0=+X, +90=+Y CCW), right-hand normal to (tx, ty) is (ty, -tx).
								const Vector rightNormal(ty, -tx, 0.0f);
								const float minSafeClr = (std::max)(85.0f, v.width * 0.52f);
								for (const float scale : {1.0f, 0.6f})
								{
									const float shift = rightOff * scale;
									Vector laneCand = driveTo + rightNormal * shift;
									float laneZ = driveTo.z;
									(void)SampleVehicleTerrainZ(laneCand, origin.z,
										(std::max)(kRoadProbeUp, pursuitR * 0.75f + 40.0f), false, laneZ);
									laneCand.z = laneZ;
									if (Dist2D(origin, laneCand) >= 120.0f &&
										RCBotNavMesh::VehicleClearanceAt(laneCand) >= minSafeClr &&
										!RCBotNavMesh::VehicleClipBlocks(origin, laneCand, v.width) &&
										DriveLineClear(origin, laneCand, v.width * 0.48f, sightVehicle, nullptr, false, chassis))
									{
										driveTo = laneCand;
										if (now >= v.laneDrive.lastPassLogAt + 2.0f)
										{
											v.laneDrive.lastPassLogAt = now;
											RCBOT_DIAG("[RCBOT2] vehicle lane-pass userid=%d veh=%d offset=%.0f pos=(%.0f %.0f)\n",
												userId, v.vehicleIndex, shift, origin.x, origin.y);
										}
										break;
									}
								}
							}
						}
					}
				}
			}
			maneuverFrom = pick > 0 ? v.route[pick - 1] : origin;
			maneuverNext = pick + 1 < v.route.size() ? v.route[pick + 1] : v.route[pick];
			onRoute = true;
			routeTight = (v.ctxNarrow && Dist2D(origin, v.ctxGatePoint) < EmpiresContextSteer::kPassagePreview) ||
				(!v.routePrecise.empty() && precisePoint(v.routeIndex));
			// The pad is not on the navmesh: a route to it ends at the mesh edge in front of the
			// ramp. Braking there (arrive) left a tank 322 from the centre, just outside the
			// direct-drive range (dev_check 20261124-112956). Past that end drive at the pad.
			if (v.padInside && pick + 1 == v.route.size() && Dist2D(origin, driveTo) < 300.0f &&
				Dist2D(driveTo, routeTarget) > arrive)
				driveTo = routeTarget;
			if (pick + 1 < v.route.size() || Dist2D(origin, driveTo) > 300.0f || v.routePartial)
				arrive = 0.0f;
			// Preview curvature along the actual upcoming route (arc-length resampled, all chassis).
			ctx.previewCurvature = 0.0f;
			if (rcbot_empires_vehicle_control_v2.GetBool())
			{
				constexpr std::size_t kMaxPreviewPts = 24u;
				EmpiresContextSteer::Point2D prevPts[kMaxPreviewPts];
				std::size_t prevCount = 0;
				float prevArc = 0.0f;
				Vector lastPt = origin;
				for (std::size_t ri = v.routeIndex; ri < v.route.size() && prevCount < kMaxPreviewPts; ++ri)
				{
					prevPts[prevCount++] = {v.route[ri].x, v.route[ri].y};
					prevArc += Dist2D(lastPt, v.route[ri]);
					lastPt = v.route[ri];
					if (prevArc > 1500.0f)
						break;
				}
				ctx.previewCurvature = EmpiresVehicleControl::PreviewSignedRouteCurvature(
					{origin.x, origin.y}, forwardSpeed, prevPts, prevCount, 0u);
			}
			if (regulateCurveSpeed)
			{
				if (rcbot_empires_vehicle_control_v2.GetBool())
				{
					const float effDecel = EmpiresVehicleControl::EffectiveBrakeDecel(chassis, v.control);
					curveSpeed = RouteCurveSpeed(origin, v.route, v.routeIndex, chassis, precisionBraking,
						effDecel, v.control.yawGainScale);
				}
				else
				{
					curveSpeed = RouteCurveSpeed(origin, v.route, v.routeIndex, chassis, precisionBraking);
				}
			}
			// Slow down before a sharp corner (legacy fallback when curve_speed is off).
			else if (pick + 1 < v.route.size())
			{
				const float turn = std::fabs(NormalizeYaw(YawTo(v.route[pick], v.route[pick + 1]) -
					YawTo(origin, v.route[pick])));
				if (turn > 50.0f && Dist2D(origin, v.route[pick]) < 200.0f + speed * 0.8f)
					throttle = (std::min)(throttle, speed > 450.0f ? 0.0f : 0.6f);
			}
		}
	}
	else
	{
		v.route.clear();
		v.routeAreas.clear();
		v.nextReplan = 0.0f;
	}

	// Committed detour (local maneuvers): beside the obstacle, then past it.
	if (v.detourActive)
	{
		Vector pastExit = origin - v.detourExit;
		pastExit.z = 0.0f;
		const bool keep = rcbot_empires_vehicle_maneuvers.GetBool() && onRoute && target == nullptr &&
			!v.retreating && now < v.detourUntil;
		const bool passed = DotProduct(pastExit, v.detourDir) > 0.0f;
		if (!keep || passed)
		{
			RCBOT_DIAG("[RCBOT2] vehicle detour end userid=%d entity=%d reason=%s pos=(%.0f %.0f %.0f) speed=%.0f\n",
				userId, v.detourEntity, passed ? "passed" : (now >= v.detourUntil ? "timeout" : "off"),
				origin.x, origin.y, origin.z, speed);
			v.detourActive = false;
			v.maneuverValid = false;
			v.nextManeuver = 0.0f;
			v.nextReplan = (std::min)(v.nextReplan, now + 0.2f);
		}
		else
		{
			Vector pastPoint = origin - v.detourPoint;
			pastPoint.z = 0.0f;
			if (v.detourStage == 0 && DotProduct(pastPoint, v.detourDir) > -60.0f)
				v.detourStage = 1;
			driveTo = v.detourStage == 0 ? v.detourPoint : v.detourExit;
			maneuverFrom = origin;
			maneuverNext = v.detourExit;
			// Hold the speed the detour was checked for: full throttle through
			// the turn widened the arc into the barrier corner (NF run
			// 20261119-145653, stuck 110 units from it at err -64).
			if (forwardSpeed > 560.0f)
				throttle = 0.0f;
			else if (forwardSpeed > 520.0f)
				throttle = (std::min)(throttle, 0.3f);
		}
	}


	return false;
}

bool CBotEmpires::tickEmpiresVehicleSteering(EmpiresVehicleTickContext& ctx)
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
	const bool armed = ctx.armed;
	edict_t* const target = ctx.target;
	const bool targetIsVehicle = ctx.targetIsVehicle;
	const Vector& targetAt = ctx.targetAt;
	const Vector& driveTo = ctx.driveTo;
	float& throttle = ctx.throttle;
	const bool ram = ctx.ram;
	const float arrive = ctx.arrive;
	const bool lawlietHold = ctx.lawlietHold;
	const bool lawlietDrive = ctx.lawlietDrive;
	const float worstArmor = ctx.worstArmor;
	const int worstSide = ctx.worstSide;
	const float bestArmor = ctx.bestArmor;
	const int bestSide = ctx.bestSide;
	const bool onRoute = ctx.onRoute;
	const Vector& maneuverFrom = ctx.maneuverFrom;
	const Vector& maneuverNext = ctx.maneuverNext;
	float& curveSpeed = ctx.curveSpeed;
	bool& routeTight = ctx.routeTight;
	const bool regulateCurveSpeed = ctx.regulateCurveSpeed;
	const bool precisionBraking = ctx.precisionBraking;
	const Vector& holdGoal = ctx.holdGoal;
	const float holdArrive = ctx.holdArrive;
	float& goalDistance = ctx.goalDistance;
	float& desired = ctx.desired;
	bool& localManeuvers = ctx.localManeuvers;
	bool& shortLook = ctx.shortLook;
	float& lookAhead = ctx.lookAhead;
	float& rearLook = ctx.rearLook;
	bool& rearSafe = ctx.rearSafe;
	float& chosen = ctx.chosen;
	bool& found = ctx.found;
	bool& atPassageNow = ctx.atPassageNow;
	bool& headingSafe = ctx.headingSafe;
	bool& facing = ctx.facing;
	float& err = ctx.err;
	float& forward = ctx.forward;
	float& side = ctx.side;
	bool& applyManeuver = ctx.applyManeuver;
	bool& pivots = ctx.pivots;
	bool& approachingHold = ctx.approachingHold;
	bool& holdBrake = ctx.holdBrake;
	bool& backTurnStalled = ctx.backTurnStalled;
	bool& haltedByEdge = ctx.haltedByEdge;
	bool& friendlyAheadClose = ctx.friendlyAheadClose;
	bool& retreatReversing = ctx.retreatReversing;

	// -------- steering with edge avoidance
	goalDistance = Dist2D(origin, driveTo);
	// A human driver notices when the CV makes no headway. Rocking on a slope stays above the
	// speed < 40 stuck check (Palmbay run 20261120-205131: CV slid off the plateau 315 from its goal
	// and rocked ~3.5 game minutes before the first stuck-reverse; the economy then built the factory
	// remotely at once). Progress is a shorter way to cvGoal or a shorter remaining route (long detours).
	if (v.commanderCV && !v.cvArrived && !v.cvHunt)
	{
		const float toGoal = Dist2D(origin, v.cvGoal);
		float remaining = -1.0f;
		if (onRoute && v.routeIndex < v.route.size())
		{
			remaining = Dist2D(origin, v.route[v.routeIndex]);
			for (std::size_t k = v.routeIndex + 1; k < v.route.size(); ++k)
				remaining += Dist2D(v.route[k - 1], v.route[k]);
		}
		if (v.cvProgressAt == 0.0f || (remaining >= 0.0f && remaining > v.cvBestRoute + 2000.0f))
		{
			// Drive start or a new, longer route: measure from here.
			v.cvProgressAt = now;
			v.cvBestGoal = toGoal;
			v.cvBestRoute = remaining >= 0.0f ? remaining : 1.0e9f;
		}
		else if (toGoal < v.cvBestGoal - 200.0f || (remaining >= 0.0f && remaining < v.cvBestRoute - 200.0f))
		{
			v.cvProgressAt = now;
			v.cvBestGoal = (std::min)(v.cvBestGoal, toGoal);
			if (remaining >= 0.0f)
				v.cvBestRoute = (std::min)(v.cvBestRoute, remaining);
		}
		else if (now - v.cvProgressAt > 25.0f)
		{
			v.cvArrived = true;
			v.cvEnd = "stalled";
			RCBOT_DIAG("[RCBOT2] stall-escalate who=cv userid=%d stage=1 reason=no-progress pos=(%.0f %.0f %.0f) "
				"to_goal=%.0f best=%.0f route_left=%.0f best_route=%.0f for=%.0f\n", userId, origin.x, origin.y, origin.z,
				toGoal, v.cvBestGoal, remaining, v.cvBestRoute < 1.0e9f ? v.cvBestRoute : -1.0f, now - v.cvProgressAt);
		}
	}
	desired = YawTo(origin, driveTo);
	localManeuvers = rcbot_empires_vehicle_maneuvers.GetBool() && onRoute && arrive == 0.0f &&
		(chassis == 2 || chassis == 10) && target == nullptr && !v.retreating && !v.billNye &&
		enginetrace != nullptr && vehicle->GetCollideable() != nullptr;
	// Bill Nye pushing a vehicle must get close to the edge; running over
	// infantry at speed needs to see the edge in time to stop.
	// Short only in contact: a missed ram at 900 u/s went over the map end
	// (run 202056, four Bill Nye falls).
	shortLook = v.billNye && targetIsVehicle && v.ramming && Dist2D(origin, targetAt) < 450.0f;
	lookAhead = shortLook ? 200.0f :
		ram ? (std::max)(200.0f, (std::min)(1400.0f, speed * 0.9f)) :
		(std::max)(260.0f, (std::min)(1500.0f, speed * 1.1f + 200.0f));
	rearLook = (std::max)(220.0f, (std::min)(600.0f, speed * 0.6f));
	rearSafe = SafeHeading(origin, heading + 180.0f, rearLook);
	static const float kOffsets[] = {0, 15, -15, 30, -30, 50, -50, 75, -75, 100, -100, 135, -135, 180};
	chosen = desired;
	found = false;
	for (const float offset : kOffsets)
	{
		const float yaw = NormalizeYaw(desired + offset);
		if (SafeHeading(origin, yaw, lookAhead))
		{
			chosen = yaw;
			found = true;
			break;
		}
	}
	atPassageNow = false;
	bool headingObstacleClose = false;
	// Context steering (rcbot_empires_vehicle_context_steer): gate run 20261127-104131, a BE Heavy came in
	// at -150 for a -83 gate, chased the gate point and pressed its nose into the wall beside it for 10 s.
	// TODO 48: Suspend context steering during active K-Turn / local escape so cliff repulsion never
	// overrides or flickers against a committed turnaround maneuver (emp_coast u32 fix).
	if (rcbot_empires_vehicle_context_steer.GetBool() && onRoute && found && !v.billNye &&
		!ram && !v.kTurn.active && !v.localEscape.active &&
		enginetrace != nullptr && v.routeIndex < v.route.size())
	{
		namespace CS = EmpiresContextSteer;
		CVehicleSightFilter solids(vehicle);
		const float traceLift = VehicleTraceLift(vehicle);
		const float roofLift = VehicleRoofTraceLift(vehicle, chassis);
		const Vector eye = origin + Vector(0, 0, traceLift);
		const Vector roofEye = origin + Vector(0, 0, roofLift);
		const float halfWidth = v.width * 0.5f;
		auto traceHullFrac = [&](const Vector& to) {
			trace_t hit;
			Ray_t ray;
			ray.Init(eye, to + Vector(0, 0, traceLift));
			enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &solids, &hit);
			return hit.startsolid ? 0.0f : CtxWallFraction(hit);
		};
		auto traceRoofFrac = [&](const Vector& to) {
			trace_t hit;
			Ray_t ray;
			ray.Init(roofEye, to + Vector(0, 0, roofLift));
			enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &solids, &hit);
			return hit.startsolid ? 0.0f : CtxWallFraction(hit);
		};
		auto traceFrac = [&](const Vector& to) {
			return EmpiresVehicleClearance::CombineHullAndRoofFraction(traceHullFrac(to), traceRoofFrac(to));
		};
		const float reach = (std::max)(300.0f, (std::min)(700.0f, 250.0f + speed * 0.6f));
		// Etappe B2 (V2) + TODO 55: Project corner probe points onto real terrain Z so gentle uphill
		// slopes (rising > 42 HU within 150 HU) never bury cornerPts[ci] underground (which caused
		// traceFrom startsolid -> dangerAt == 1.0 -> phantom swerves in wide open hills).
		const Vector hullDir = YawDir(heading);
		const Vector hullLeft(-hullDir.y, hullDir.x, 0.0f);
		float originGroundZ = origin.z + traceLift - 42.0f;
		(void)SampleVehicleTerrainZ(origin, origin.z, kRoadProbeUp, false, originGroundZ);
		Vector cornerPts[2] = {
			origin + hullDir * 150.0f - hullLeft * (halfWidth - 16.0f),
			origin + hullDir * 150.0f + hullLeft * (halfWidth - 16.0f)
		};
		for (int ci = 0; ci < 2; ++ci)
		{
			float cornerGroundZ = originGroundZ;
			if (SampleVehicleTerrainZ(cornerPts[ci], origin.z, 150.0f, false, cornerGroundZ))
			{
				const float liftedZ = cornerGroundZ + (origin.z - originGroundZ);
				cornerPts[ci].z = (std::max)(origin.z - 60.0f, (std::min)(origin.z + 120.0f, liftedZ));
			}
		}
		const float cornerSigns[2] = {-1.0f, 1.0f};
		bool cornerBlocked[2] = {false, false};
		for (int ci = 0; ci < 2; ++ci)
		{
			trace_t cHit;
			Ray_t cRay;
			cRay.Init(eye, cornerPts[ci] + Vector(0, 0, traceLift));
			enginetrace->TraceRay(cRay, MASK_PLAYERSOLID, &solids, &cHit);
			cornerBlocked[ci] = cHit.startsolid || CtxWallFraction(cHit) < 0.99f;
		}
		auto traceFrom = [&](const Vector& from, const Vector& to) {
			trace_t hit;
			Ray_t ray;
			ray.Init(from + Vector(0, 0, traceLift), to + Vector(0, 0, traceLift));
			enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &solids, &hit);
			return hit.startsolid ? 0.0f : CtxWallFraction(hit);
		};
		auto dangerAt = [&](float yaw) {
			const Vector dir = YawDir(yaw);
			float frac = traceFrac(origin + dir * reach);
			for (int ci = 0; ci < 2; ++ci)
			{
				const float intoBlockedSide = (dir.x * hullLeft.x + dir.y * hullLeft.y) * cornerSigns[ci];
				if (cornerBlocked[ci])
				{
					if (intoBlockedSide >= -0.15f)
						frac = 0.0f;
					else
					{
						const Vector inset = origin + hullDir * 60.0f;
						frac = (std::min)(frac, traceFrom(inset, inset + dir * reach));
					}
				}
				else
				{
					frac = (std::min)(frac, traceFrom(cornerPts[ci], cornerPts[ci] + dir * reach));
				}
			}
			return 1.0f - frac;
		};
		const float headingDangerNow = dangerAt(heading);
		headingObstacleClose = headingDangerNow > 0.62f;
		if (headingDangerNow > 0.02f && !v.padInside && !ram)
		{
			// Brake early enough for something solid ahead. Other vehicles move and are left to the traffic rules.
			auto solidAhead = [&](const Vector& from) {
				trace_t hit;
				Ray_t ray;
				ray.Init(from + Vector(0, 0, traceLift), from + hullDir * reach + Vector(0, 0, traceLift));
				enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &solids, &hit);
				const edict_t* hitEdict = hit.m_pEnt != nullptr ? servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
				if (hit.startsolid || IsClass(const_cast<edict_t*>(hitEdict), "emp_vehicle"))
					return reach;
				return CtxWallFraction(hit) * reach;
			};
			const float freeAhead = (std::min)(solidAhead(cornerPts[0]), solidAhead(cornerPts[1]));
			if (freeAhead < reach)
			{
				const float cap = CS::ObstacleApproachSpeed(freeAhead, CS::ProfileForChassis(chassis).brakeDecel);
				curveSpeed = curveSpeed > 0.0f ? (std::min)(curveSpeed, cap) : cap;
			}
		}
		// Chassis-specific overhang protection: if the lower hull sees open road ahead yet
		// the turret/roof probe hits a low overhead structure, block the route edge in front of it for
		// tall vehicles only (so flat Jeeps still pass) and trigger an immediate replan. Only when the
		// route itself runs under it: a branch in front of the nose is a matter for the steering.
		const Vector headingTarget = origin + hullDir * reach;
		const float headingHullFrac = traceHullFrac(headingTarget);
		const float headingRoofFrac = traceRoofFrac(headingTarget);
		const float roofHitDist = headingRoofFrac * reach;
		if (!v.padInside && EmpiresVehicleClearance::IsLowClearanceHit(headingHullFrac, headingRoofFrac) &&
			roofHitDist < 380.0f)
		{
			headingObstacleClose = true;
			auto traceSegment = [&](const Vector& from, const Vector& to, float lift) {
				trace_t hit;
				Ray_t ray;
				ray.Init(from + Vector(0, 0, lift), to + Vector(0, 0, lift));
				enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &solids, &hit);
				return hit.startsolid ? 0.0f : CtxWallFraction(hit);
			};
			// Last point on the route before the overhang.
			auto routeOverhang = [&](Vector& before) {
				const float rideHeight = origin.z - originGroundZ;
				Vector from = origin;
				float walked = 0.0f;
				for (std::size_t k = v.routeIndex; k < v.route.size() && walked < EmpiresVehicleClearance::kOverhangRouteLookHU; ++k)
				{
					const Vector to = v.route[k] + Vector(0, 0, rideHeight);
					const float seg = Dist2D(from, to);
					if (seg < 1.0f)
						continue;
					const float hullFrac = traceSegment(from, to, traceLift);
					const float roofFrac = traceSegment(from, to, roofLift);
					if (EmpiresVehicleClearance::IsLowClearanceHit(hullFrac, roofFrac))
					{
						if (walked + roofFrac * seg >= EmpiresVehicleClearance::kOverhangRouteLookHU)
							return false;
						before = from + (to - from) * ((std::max)(0.0f, roofFrac * seg - 24.0f) / seg);
						return true;
					}
					if (hullFrac < 0.99f)
						return false;
					walked += seg;
					from = to;
				}
				return false;
			};
			Vector overhangAt;
			if (v.overhang.MayBlock(now) && routeOverhang(overhangAt))
			{
				const float minBlockH = EmpiresVehicleClearance::LowClearanceBlockMinHeight(v.clearanceHeight);
				const int edge = RCBotNavMesh::BlockVehicleEdgeAt(overhangAt, v.routeAreas,
					EmpiresVehicleClearance::kOverhangBlockSeconds, minBlockH);
				v.overhang.OnBlocked(now);
				if (edge >= 0)
					v.nextReplan = now;
				if (now >= v.overhang.logAt)
				{
					v.overhang.logAt = now + 3.0f;
					RCBOT_DIAG("[RCBOT2] vehicle low-clearance userid=%d veh=%d chassis=%d need_h=%.0f dist=%.0f edge=%d min_block_h=%.0f at=(%.0f %.0f)\n",
						userId, v.vehicleIndex, chassis, v.clearanceHeight, Dist2D(origin, overhangAt), edge, minBlockH,
						overhangAt.x, overhangAt.y);
				}
			}
		}
		// Tight passage detected ahead by the cached route scan (above): line up early onto its axis
		// and actively brake if arriving off-axis or off-centre.
		float want = chosen;
		const Vector& gate = v.ctxNarrow ? v.ctxGatePoint : v.route[v.routeIndex];
		const float toGate = Dist2D(origin, gate);
		const bool atPassage = v.ctxNarrow && toGate < CS::kPassagePreview;
		atPassageNow = atPassage;
		if (target == nullptr)
		{
			if (atPassage)
			{
				const float entryYaw = CS::EntryAim(origin.x, origin.y, gate.x, gate.y, v.ctxAxis, TurnRadius(chassis, speed));
				// The corner traces still guard the blended heading. Keep following the route on
				// earlier segments if the line onto the passage axis cuts through a blind corner.
				if (v.ctxGateRouteIndex == v.routeIndex || dangerAt(entryYaw) < CS::kDesiredSafe)
					want = CS::BlendPassageAim(chosen, entryYaw, toGate);
				const CS::TurnProfile passProfile = CS::ProfileForChassis(chassis);
				const float passCap = CS::PassageApproachSpeed(origin.x, origin.y, heading, gate.x, gate.y, v.ctxAxis,
					v.ctxGateFree, passProfile, precisionBraking ? passProfile.brakeDecel : CS::kBrakeDecel);
				if (passCap > 0.0f)
					curveSpeed = curveSpeed > 0.0f ? (std::min)(curveSpeed, passCap) : passCap;
				// Fallback throttle moderation if already close and misaligned.
				const float off = std::fabs(NormalizeYaw(want - heading));
				if (off > 25.0f && toGate < 300.0f + speed * 0.8f)
					throttle = (std::min)(throttle, speed > 250.0f ? 0.0f : 0.5f);
			}
			// Only at tight passages (or when heading directly into an imminent prop/pillar obstacle):
			// in open ground the route already bends around buildings.
			if (!atPassage && !headingObstacleClose)
			{
				v.ctxSlot = -2;
				v.ctxHasPrev = false;
			}
			else if (now >= v.ctxNextEval)
			{
				v.ctxNextEval = now + 0.1f;
				const float wantDanger = dangerAt(want);
				const bool headingHazard = std::fabs(NormalizeYaw(want - heading)) > 15.0f &&
					headingDangerNow >= CS::kDesiredSafe;
				CS::Result r;
				if (wantDanger < CS::kDesiredSafe && !headingHazard)
					r.yaw = want;
				else
				{
					float danger[CS::kSlots];
					for (int i = 0; i < CS::kSlots; ++i)
						danger[i] = std::fabs(CS::SlotOffset(i)) <= CS::kForwardLimit ? dangerAt(CS::SlotYaw(heading, i)) : 1.0f;
					// TODO 48 (Stage 2): Blend curved turning-circle forward tentacles into context steering
					// danger slots so rocks/cliffs along the real curved trajectory are avoided on the first pass.
					const float arcReach = (std::min)(reach, 320.0f);
					const float arcTurnRates[5] = { -1.0f, -0.5f, 0.0f, 0.5f, 1.0f };
					float arcDanger[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
					for (int ai = 0; ai < 5; ++ai)
					{
						const float arcClr = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width,
							chassis, 1.0f, arcTurnRates[ai], arcReach);
						arcDanger[ai] = (std::max)(0.0f, (std::min)(1.0f, 1.0f - arcClr / arcReach));
					}
					for (int i = 0; i < CS::kSlots; ++i)
					{
						const float off = CS::SlotOffset(i);
						if (std::fabs(off) > CS::kForwardLimit)
							continue;
						int bucket = 2; // straight
						if (off >= 55.0f) bucket = 4;       // hard left (+1.0)
						else if (off >= 15.0f) bucket = 3;  // gentle left (+0.5)
						else if (off <= -55.0f) bucket = 0; // hard right (-1.0)
						else if (off <= -15.0f) bucket = 1; // gentle right (-0.5)
						danger[i] = (std::max)(danger[i], arcDanger[bucket] * 0.90f);
					}
					r = CS::Choose(heading, want, danger, (std::max)(wantDanger, headingHazard ? headingDangerNow : 0.0f),
						v.ctxHasPrev, v.ctxPrevYaw);
				}
				v.ctxYaw = r.blocked ? chosen : r.yaw;
				v.ctxSlot = r.blocked ? -2 : r.slot;
				if (now >= v.ctxNextLog)
				{
					v.ctxNextLog = now + 0.25f;
					RCBOT_DIAG("[RCBOT2] vehicle ctx-steer userid=%d veh=%d pos=(%.0f %.0f) heading=%.0f route_yaw=%.0f want=%.0f "
						"yaw=%.0f slot=%d danger=%.2f h_danger=%.2f narrow=%d gate_free=%.0f axis=%.0f to_gate=%.0f speed=%.0f\n",
						userId, v.vehicleIndex, origin.x, origin.y, heading, chosen, want, v.ctxYaw, v.ctxSlot, wantDanger,
						headingDangerNow, v.ctxNarrow ? 1 : 0, v.ctxGateFree, v.ctxAxis, toGate, speed);
				}
			}
			if (v.ctxSlot != -2 && SafeHeading(origin, v.ctxYaw, lookAhead))
			{
				chosen = v.ctxYaw;
				v.ctxPrevYaw = chosen;
				v.ctxHasPrev = true;
			}
		}
		else
			v.ctxHasPrev = false;
	}
	else
		v.ctxHasPrev = false;
	headingSafe = SafeHeading(origin, heading, lookAhead);

	// Bail out before an unavoidable fall (user: falling off is fine, but leave the vehicle first;
	// the game allows exit up to 100 mph = 1760 u/s, CEmpTank::CanExitVehicle, not before 1 s after
	// boarding). Not for the commander's CV and not while Bill Nye pushes in contact (!shortLook; falling together is wanted).
	// A: braking distance no longer reaches the edge and turning left/right is no way out either.
	// B: last moment, no ground under the nose and under the vehicle itself.
	// The deceleration (kBailDecel) is a guess until measured, hence the log line.
	if (v.stage == EmpiresVehicleStage::DRIVING && !v.commanderCV && !IsCommanderChassis(chassis) &&
		now - v.stageSince > 1.0f && speed > 60.0f && !shortLook)
	{
		constexpr float kBailDecel = 600.0f;
		const float velYaw = YawTo(Vector(0.0f, 0.0f, 0.0f), v.velocity);
		const Vector velDir = YawDir(velYaw);
		const float drop = DropDistance(origin, velYaw, 1500.0f);
		const float brake = speed * speed / (2.0f * kBailDecel) + speed * 0.15f;
		const char* bailReason = nullptr;
		// DropDistance returns 2*range when no drop was found (runs 125334: 3 false alarms at 1900 u/s).
		// Run 125647: 4 of 8 at 226-257 u/s with 150 to the edge would have stopped in time.
		if (speed > 350.0f && drop <= 1500.0f && drop < brake &&
			!SafeHeading(origin, velYaw + 45.0f, (std::max)(200.0f, drop)) &&
			!SafeHeading(origin, velYaw - 45.0f, (std::max)(200.0f, drop)))
			bailReason = "A";
		else if (!GroundAt(origin + velDir * (v.width * 0.5f + 40.0f), origin.z) && !GroundAt(origin, origin.z))
			bailReason = "B";
		if (bailReason != nullptr)
		{
			RCBOT_DIAG("[RCBOT2] vehicle bail-out userid=%d veh=%d chassis=%d pos=(%.0f %.0f %.0f) speed=%.0f drop=%.0f brake=%.0f reason=%s\n",
				userId, v.vehicleIndex, chassis, origin.x, origin.y, origin.z, speed, drop, brake, bailReason);
			v.nextAction = now;
			setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 3.0f);
			return true;
		}
	}
	// Circling into an edge: turn the other way round the target.
	if (v.fightMove && (!found || std::fabs(NormalizeYaw(chosen - desired)) > 60.0f))
		v.fightSwitch = (std::min)(v.fightSwitch, now);
	// Fighting with a weakened side: present the strongest side to the target.
	// Sides relative to the hull: 0 front, 1 rear, 2 left (+90), 3 right (-90).
	const bool targetArmedThreat = target != nullptr && (
		targetIsVehicle ||
		engine->IndexOfEdict(target) <= gpGlobals->maxClients ||
		(target->GetClassName() != nullptr &&
			(std::strstr(target->GetClassName(), "mgturret") != nullptr ||
			 std::strstr(target->GetClassName(), "mlturret") != nullptr)));
	const bool inDirectFight = !onRoute && (now - v.fightSight < 2.0f);
	facing = false;
	if (armed && !v.retreating && !lawlietDrive && targetArmedThreat && inDirectFight &&
		worstSide >= 0 && bestSide >= 0 && worstArmor < 0.6f && bestSide != worstSide &&
		Dist2D(origin, targetAt) < 2500.0f)
	{
		static const float kSideOffset[4] = {0.0f, 180.0f, 90.0f, -90.0f};
		const float faceYaw = NormalizeYaw(YawTo(origin, targetAt) - kSideOffset[bestSide]);
		if (SafeHeading(origin, faceYaw, 260.0f))
		{
			chosen = faceYaw;
			facing = true;
		}
	}
	err = NormalizeYaw(chosen - heading); // + = turn left

	forward = kMaxMove * throttle;
	const bool tightOrPadRamp = atPassageNow || routeTight || v.padInside;
	const bool controlV2 = rcbot_empires_vehicle_control_v2.GetBool();
	const float rawRouteSteer = EmpiresContextSteer::SmoothSteerInput(err, speed, tightOrPadRamp);
	const bool hazardOverride = !headingSafe || v.ctxSlot >= 0 ||
		std::fabs(NormalizeYaw(chosen - desired)) > 3.5f || facing || v.fightMove;
	const bool drivingToPadNow = v.retreating && v.padStation > 0 && !v.queueWait.padWaiting;
	float routeSteer = rawRouteSteer;
	if (controlV2 && !v.padInside && v.exitUntil <= 0.0f && !v.billNye && !ram)
	{
		const float steerDt = (v.laneDrive.lastSteerAt > 0.0f && now >= v.laneDrive.lastSteerAt)
			? (std::max)(0.01f, (std::min)(0.12f, now - v.laneDrive.lastSteerAt))
			: 0.03f;
		v.laneDrive.lastSteerAt = now;
		EmpiresVehicleControl::LateralControlInput latIn;
		latIn.chassis = chassis;
		latIn.errDeg = err;
		latIn.forwardSpeed = forwardSpeed;
		latIn.yawRateDegPerSec = v.control.yawRateDegPerSec;
		latIn.slipAngleDeg = v.control.slipAngleDeg;
		latIn.rightDownSin = v.control.pose.rightDownSin;
		latIn.previewCurvature = ctx.previewCurvature;
		latIn.dt = steerDt;
		latIn.onRoute = onRoute;
		latIn.tightPassage = tightOrPadRamp;
		latIn.hazardOverride = hazardOverride;
		latIn.boosting = false;
		routeSteer = EmpiresVehicleControl::ComputeLateralSteer(v.control, latIn).steerNorm;
	}
	else if (!controlV2 && rcbot_empires_vehicle_lane_pass.GetBool() &&
		EmpiresVehicleHighway::ShouldDampOpenRoadSteer(
			onRoute, tightOrPadRamp, v.padInside, drivingToPadNow, v.exitUntil > 0.0f))
	{
		routeSteer = EmpiresVehicleHighway::DampRouteSteerInput(
			rawRouteSteer, err, speed, tightOrPadRamp, hazardOverride, now, v.laneDrive);
	}
	else
	{
		v.laneDrive.Reset();
	}
	// Diagnostic for tight passages (gates): with walls close beside the hull log the heading against
	// the route segment and the free space to both sides (4 Hz). Only trace when diagnostic logging is on.
	if (rcbot_empires_debug_log.GetBool() && onRoute && v.routeIndex > 0 && v.routeIndex < v.route.size() &&
		now >= v.nextTightLog && enginetrace != nullptr)
	{
		v.nextTightLog = now + 0.25f;
		const Vector dir = YawDir(heading);
		const Vector left(-dir.y, dir.x, 0.0f);
		CTraceFilterWorldOnly worldOnly;
		auto clearance = [&](const Vector& from, const Vector& way) {
			trace_t hit;
			Ray_t ray;
			ray.Init(from + Vector(0, 0, 48), from + Vector(0, 0, 48) + way * 600.0f);
			enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &worldOnly, &hit);
			return hit.fraction * 600.0f - v.width * 0.5f;
		};
		const Vector nose = origin + dir * 180.0f;
		const float cl = clearance(origin, left), cr = clearance(origin, -left);
		const float nl = clearance(nose, left), nr = clearance(nose, -left);
		if ((std::min)((std::min)(cl, cr), (std::min)(nl, nr)) < 250.0f)
		{
			const float axis = YawTo(v.route[v.routeIndex - 1], v.route[v.routeIndex]);
			RCBOT_DIAG("[RCBOT2] vehicle tight userid=%d veh=%d pos=(%.0f %.0f %.0f) heading=%.0f axis=%.0f dev=%.0f "
				"idx=%zu/%zu to=(%.0f %.0f) clr_l=%.0f clr_r=%.0f nose_l=%.0f nose_r=%.0f ahead=%.0f err=%.0f steer=%.2f fwd=%.2f speed=%.0f\n",
				userId, v.vehicleIndex, origin.x, origin.y, origin.z, heading, axis, NormalizeYaw(heading - axis),
				v.routeIndex, v.route.size(), driveTo.x, driveTo.y, cl, cr, nl, nr, clearance(origin, dir) + v.width * 0.5f,
				err, routeSteer, throttle, speed);
		}
	}
	side = routeSteer * kMaxMove;
	if (!localManeuvers)
	{
		v.nextManeuver = 0.0f;
		v.maneuverRecoverUntil = 0.0f;
		v.maneuverSpeed = 0.0f;
		v.maneuverSteer = 0.0f;
		v.maneuverValid = false;
	}
	else if (now >= v.nextManeuver)
	{
		// Shared budget: at most N evaluations per server tick for all vehicles.
		// The others keep their last choice and try again next tick.
		if (gpGlobals->tickcount != g_maneuverTick)
		{
			g_maneuverTick = gpGlobals->tickcount;
			g_maneuverTickCalls = 0;
		}
		if (g_maneuverTickCalls >= (std::max)(1, rcbot_empires_vehicle_maneuver_budget.GetInt()))
			++g_maneuverPerf.deferred;
		else
		{
			++g_maneuverTickCalls;
			int traces = 0;
			const auto started = std::chrono::steady_clock::now();
			for (int k = 0; k < kManeuverPassableSlots; ++k)
				if (v.maneuverPassable[k] >= 0 && now >= v.maneuverPassableUntil[k])
					v.maneuverPassable[k] = -1;
			const VehicleManeuver maneuver = ChooseVehicleManeuver(m_pEdict, vehicle, chassis, origin, heading,
				speed, forwardSpeed, driveTo, maneuverNext, maneuverFrom, routeSteer, v.maneuverSpeed,
				v.maneuverValid ? v.maneuverSteer : routeSteer, now < v.maneuverRecoverUntil, v.maneuverPassable, traces);
			if (maneuver.passableCandidate > 0)
			{
				int slot = 0;
				for (int k = 1; k < kManeuverPassableSlots; ++k)
					if (v.maneuverPassableUntil[k] < v.maneuverPassableUntil[slot])
						slot = k;
				v.maneuverPassable[slot] = maneuver.passableCandidate;
				v.maneuverPassableUntil[slot] = now + 20.0f;
				const edict_t* passed = engine->PEntityOfEntIndex(maneuver.passableCandidate);
				RCBOT_DIAG("[RCBOT2] vehicle maneuver-passable userid=%d entity=%d class=%s group=%d speed=%.0f pos=(%.0f %.0f %.0f)\n",
					userId, maneuver.passableCandidate,
					passed != nullptr && !passed->IsFree() && passed->GetClassName() != nullptr ? passed->GetClassName() : "unknown",
					maneuver.blockerGroup, forwardSpeed, origin.x, origin.y, origin.z);
			}
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
			++g_maneuverPerf.calls;
			g_maneuverPerf.traces += traces;
			g_maneuverPerf.seconds += seconds;
			g_maneuverPerf.worst = (std::max)(g_maneuverPerf.worst, seconds);
			v.nextManeuver = now + 0.15f;
			v.maneuverSteer = maneuver.steer;
			v.maneuverSpeed = maneuver.speed;
			v.maneuverBlocker = maneuver.blocker;
			v.maneuverValid = maneuver.valid;
			// Only within acting range: a roadside prop 950 units ahead caused a
			// needless 429-unit swerve that timed out (NF VF run 20261119-143854);
			// 500 units started a BE AFV too late (run 20261119-1448, contact).
			if (!v.detourActive && maneuver.blocker > 0 && maneuver.passableCandidate < 0 &&
				maneuver.blockDistance > 40.0f && maneuver.blockDistance <= (std::max)(650.0f, speed * 1.1f))
			{
				Vector point, exitPoint, dir;
				float offset = 0.0f;
				int detourTraces = 0;
				if (PlanVehicleDetour(m_pEdict, vehicle, origin, driveTo, maneuver.blocker, v.maneuverPassable,
					point, exitPoint, dir, offset, detourTraces, chassis))
				{
					v.detourActive = true;
					v.detourStage = 0;
					v.detourEntity = maneuver.blocker;
					v.detourPoint = point;
					v.detourExit = exitPoint;
					v.detourDir = dir;
					v.detourUntil = now + 3.0f + Dist2D(origin, exitPoint) / 250.0f;
					v.nextManeuver = 0.0f; // check the detour path on the next tick
					const edict_t* around = engine->PEntityOfEntIndex(maneuver.blocker);
					RCBOT_DIAG("[RCBOT2] vehicle detour start userid=%d entity=%d class=%s side=%s offset=%.0f "
						"point=(%.0f %.0f) exit=(%.0f %.0f) pos=(%.0f %.0f %.0f) speed=%.0f dist=%.0f traces=%d\n",
						userId, maneuver.blocker,
						around != nullptr && !around->IsFree() && around->GetClassName() != nullptr ? around->GetClassName() : "unknown",
						offset > 0.0f ? "left" : "right", offset, point.x, point.y, exitPoint.x, exitPoint.y,
						origin.x, origin.y, origin.z, speed, maneuver.blockDistance, detourTraces);
				}
				g_maneuverPerf.traces += detourTraces;
			}
			if (maneuver.blocker < 0)
				v.nextManeuverBlockLog = 0.0f; // log the first block after a clear stretch at once
			else if (now >= v.nextManeuverBlockLog)
			{
				v.nextManeuverBlockLog = now + 1.0f;
				const edict_t* blocker = maneuver.blocker > 0 ? engine->PEntityOfEntIndex(maneuver.blocker) : nullptr;
				const char* blockerClass = blocker != nullptr && !blocker->IsFree() && blocker->GetClassName() != nullptr ?
					blocker->GetClassName() : (maneuver.blocker == 0 ? "world-or-static" : "unknown");
				RCBOT_DIAG("[RCBOT2] vehicle maneuver-block userid=%d chassis=%d pos=(%.0f %.0f %.0f) speed=%.0f "
					"blocker=%d class=%s group=%d solid=%d contents=0x%x surface=%s dist=%.0f normal_z=%.2f at=(%.0f %.0f %.0f) chosen=%d brake=%d steer=%.2f "
					"maneuver_speed=%.0f hull_z=%.0f..%.0f tick=%d\n", userId, chassis, origin.x, origin.y, origin.z,
					speed, maneuver.blocker, blockerClass, maneuver.blockerGroup, maneuver.blockerSolid,
					maneuver.blockContents, maneuver.blockSurface, maneuver.blockDistance, maneuver.blockNormalZ,
					maneuver.blockAt.x, maneuver.blockAt.y, maneuver.blockAt.z, maneuver.valid ? 1 : 0, maneuver.braking ? 1 : 0,
					maneuver.steer, maneuver.speed, vehicle->GetCollideable()->OBBMins().z,
					vehicle->GetCollideable()->OBBMaxs().z, gpGlobals->tickcount);
			}
		}
		if (now >= g_maneuverPerf.logAt)
		{
			if (g_maneuverPerf.calls > 0)
				RCBOT_DIAG("[RCBOT2] vehicle maneuver-perf calls=%d deferred=%d traces=%d avg_traces=%.1f "
					"avg_us=%.0f max_us=%.0f total_ms=%.2f window=%.1f\n", g_maneuverPerf.calls,
					g_maneuverPerf.deferred, g_maneuverPerf.traces,
					static_cast<double>(g_maneuverPerf.traces) / g_maneuverPerf.calls,
					g_maneuverPerf.seconds * 1.0e6 / g_maneuverPerf.calls, g_maneuverPerf.worst * 1.0e6,
					g_maneuverPerf.seconds * 1.0e3, g_maneuverPerf.logAt > 0.0f ? now - g_maneuverPerf.logAt + 10.0f : 0.0f);
			g_maneuverPerf = ManeuverPerf();
			g_maneuverPerf.logAt = now + 10.0f;
		}
	}
	applyManeuver = localManeuvers && v.maneuverValid && now >= v.reverseUntil;
	if (!precisionBraking)
	{
		if (std::fabs(err) > 70.0f)
			forward = kMaxMove * 0.4f;
		// Too fast for the turn: brake first (run 213421 swung through ±140° at 800 u/s).
		if (onRoute && std::fabs(err) > 40.0f && forwardSpeed > 380.0f)
			forward = -kMaxMove * 0.6f;
		if (curveSpeed > 0.0f && forward >= 0.0f)
		{
			// Reverse input brakes while rolling forward. Leave a dead band before applying it.
			if (forwardSpeed > curveSpeed + 35.0f)
				forward = -kMaxMove * 0.6f;
			else
				forward = (std::min)(forward, kMaxMove * (std::max)(0.0f, (curveSpeed - forwardSpeed) / 120.0f));
		}
	}
	else
	{
		if (std::fabs(err) > 70.0f && forward > kMaxMove * 0.4f)
			forward = kMaxMove * 0.4f;
		float effectiveCap = curveSpeed;
		if (onRoute)
		{
			const float errCap = EmpiresContextSteer::HeadingErrorSpeedCap(std::fabs(err),
				EmpiresContextSteer::ProfileForChassis(chassis));
			if (errCap > 0.0f)
				effectiveCap = effectiveCap > 0.0f ? (std::min)(effectiveCap, errCap) : errCap;
		}
		if (effectiveCap > 0.0f && forward >= 0.0f)
		{
			if (controlV2)
			{
				forward = kMaxMove * EmpiresVehicleControl::TrackSpeedCapVPhysics(
					forward / kMaxMove, forwardSpeed, effectiveCap, v.control.pose.uphillSin, routeTight);
			}
			else
			{
				forward = kMaxMove * EmpiresContextSteer::RegulateCurveThrottle(forward / kMaxMove, forwardSpeed,
					effectiveCap, routeTight);
			}
		}
	}
	// Measure lateral flank clearance once per tick before turn-mode arbitration & retreat corridor checks.
	MeasureVehicleSideClearance(vehicle, origin, heading, 420.0f, ctx.sideClearLeft, ctx.sideClearRight);
	{
		edict_t* ownVf = nullptr;
		Vector ownVfOrigin;
		int ownVfTeam = -1;
		const bool inOwnBay = v.exitUntil > 0.0f ||
			(findEmpiresVehicleFactory(team, ownVf, ownVfOrigin, ownVfTeam) &&
			 IsNearFactoryBay(ownVf, origin, 400.0f));
		const float distToGateNow = v.ctxNarrow ? Dist2D(origin, v.ctxGatePoint) : 9999.0f;
		ctx.inTightCorridorNow = EmpiresVehicleRetreat::IsInTightGateOrCorridor(
			atPassageNow, v.ctxNarrow, distToGateNow, v.width, ctx.sideClearLeft, ctx.sideClearRight, inOwnBay);
	}
	EmpiresVehiclePushContract::PushHoldStateInput holdIn;
	holdIn.goalKind = v.goalKind;
	holdIn.goalValid = v.goalValid;
	holdIn.pushHoldKnown = v.pushHoldKnown;
	holdIn.holdBrakeEnabled = rcbot_empires_vehicle_hold_brake.GetBool();
	holdIn.escalateEnabled = rcbot_empires_vehicle_push_hold_escalate.GetBool();
	holdIn.hasTarget = (target != nullptr && !v.returnFire.longShot);
	holdIn.commanderCV = v.commanderCV;
	holdIn.retreating = v.retreating;
	holdIn.padInside = v.padInside;
	holdIn.lawlietHold = lawlietHold;
	holdIn.billNye = v.billNye;
	holdIn.applyManeuver = applyManeuver;
	holdIn.crowdedFallback = v.pushHoldState.crowdedFallback;
	holdIn.forceHoldWithTarget = EmpiresVehicleFlagCap::ShouldSuppressCombatWeaveWhileCapturingFlag(
		v.flagCap.holdingInsideBrush, chassis, now < v.pitchLimitUntil && v.pitchLimitDown,
		v.runOverTarget > 0, v.retreating);
	holdIn.speed = speed;
	holdIn.holdArriveOverride = holdArrive;
	holdIn.distToHoldGoal = Dist2D(origin, holdGoal);
	const EmpiresVehiclePushContract::PushHoldStateResult holdRes =
		EmpiresVehiclePushContract::EvaluatePushHoldState(holdIn);
	approachingHold = holdRes.approachingHold;
	const float toHold = approachingHold ? holdIn.distToHoldGoal : 0.0f;
	holdBrake = holdRes.holdBrake;

	// Tanks turn on the spot (user): for a sharp turn stop and pivot ONLY when forward arc
	// space is missing and the swing circle is clear; with open arc room prefer a smooth
	// rolling turn, and in cramped alleys / after pivot-blocked execute a bidirectional K-Turn.
	pivots = chassis == 3 || chassis == 4 || chassis == 5 || chassis == 11 || chassis == 12 ||
		chassis == 13;
	const float basePivotMinErr = (v.retreating && v.padInside) ? 75.0f : 50.0f;
	const float pivotMinErr = EmpiresVehicleCorridor::EffectivePivotMinErrDeg(
		basePivotMinErr, now < v.corridorReverse.postReverseAlignUntil, atPassageNow, headingObstacleClose);
	ctx.kTurnActive = false;
	ctx.kTurnStalled = false;
	ctx.localEscapeActive = false;
	ctx.frontClearHU = 420.0f;
	ctx.rearClearHU = 420.0f;
	// TODO 48 (Stage 4): Record open-road trail breadcrumbs while driving cleanly for waypoint backtracking.
	if (onRoute && !v.kTurn.active && !v.localEscape.active && !v.retreatCorridor.active &&
		now >= v.reverseUntil && now >= v.pushUntil && v.exitUntil <= 0.0f)
	{
		v.localEscape.trail.RecordIfMoved(origin.x, origin.y, heading, speed, headingSafe);
	}
	const bool kTurnAllowed = !v.retreating && !v.commanderCV && !v.padInside && !v.billNye &&
		!lawlietHold && !holdBrake && !facing && !applyManeuver && !v.retreatCorridor.active &&
		now >= v.reverseUntil && now >= v.pushUntil &&
		!(arrive > 0.0f && goalDistance < arrive);
	// TODO 48 (Stage 4): Step an active bounded local curved escape maneuver before K-Turn / normal turning.
	if (v.localEscape.active)
	{
		const float curFwdDir = (v.localEscape.stepIndex == 0) ? v.localEscape.plan.forwardDir : 1.0f;
		const float curTurnSign = (v.localEscape.stepIndex == 0) ? v.localEscape.plan.turnRateSign : v.localEscape.plan.followTurnSign;
		const float activeArcClr = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width,
			chassis, curFwdDir, curTurnSign, 240.0f);
		EmpiresVehicleEscape::EscapeStepInput eIn;
		eIn.now = now;
		eIn.posX = origin.x;
		eIn.posY = origin.y;
		eIn.forwardSpeed = forwardSpeed;
		eIn.maxMove = kMaxMove;
		eIn.allowed = kTurnAllowed;
		eIn.activeDirSafe = (curFwdDir < 0.0f) ? rearSafe : headingSafe;
		eIn.activeArcClearHU = activeArcClr;
		const EmpiresVehicleEscape::EscapeStepResult eRes = EmpiresVehicleEscape::StepEscape(v.localEscape, eIn);
		if (eRes.keepActive)
		{
			ctx.localEscapeActive = true;
			forward = eRes.forwardMove;
			side = eRes.sideMove;
			v.slowSince = 0.0f;
			if (precisionBraking)
				v.ctxHasPrev = false;
			if (eRes.switchedToFollow)
			{
				RCBOT_DIAG("[RCBOT2] vehicle local-escape follow userid=%d veh=%d turn=%.1f clr=%.0f\n",
					userId, v.vehicleIndex, v.localEscape.plan.followTurnSign, activeArcClr);
			}
		}
		else
		{
			RCBOT_DIAG("[RCBOT2] vehicle local-escape end userid=%d veh=%d reason=%s pos=(%.0f %.0f)\n",
				userId, v.vehicleIndex, EmpiresVehicleEscape::EscapeEndReasonName(eRes.endReason),
				origin.x, origin.y);
			if (precisionBraking)
				v.ctxHasPrev = false;
			v.nextReplan = (std::min)(v.nextReplan, now + 0.25f);
		}
	}
	// TODO 48 (Stage 2): K-Turn steers toward the unwarped raw route yaw (desired - heading),
	// never toward a cliff-repelled ctx-steer yaw, and probes real curved turning arcs.
	const float rawRouteErr = NormalizeYaw(desired - heading);
	const bool wheeledSharpTurnV2 = controlV2 && !pivots && !v.commanderCV && !v.retreatCorridor.active &&
		(!headingSafe || std::fabs(err) > 68.0f);
	const bool needLongitudinalProbe = !ctx.localEscapeActive && (v.kTurn.active ||
		(pivots && !v.retreatCorridor.active && std::fabs(err) > pivotMinErr) ||
		wheeledSharpTurnV2);
	if (needLongitudinalProbe)
	{
		MeasureVehicleLongitudinalClearance(vehicle, origin, heading, v.width, 420.0f,
			ctx.frontClearHU, ctx.rearClearHU, chassis);
	}
	if (!ctx.localEscapeActive && v.kTurn.active)
	{
		const bool curRev = (v.kTurn.leg == EmpiresVehicleKTurn::Leg::REVERSE_ARC);
		const float activeArcClr = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width,
			chassis, curRev ? -1.0f : 1.0f, v.kTurn.turnSign, 300.0f);
		const float oppArcClr = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width,
			chassis, curRev ? 1.0f : -1.0f, v.kTurn.turnSign, 300.0f);
		EmpiresVehicleKTurn::KTurnStepInput kIn;
		kIn.now = now;
		kIn.posX = origin.x;
		kIn.posY = origin.y;
		kIn.errDeg = rawRouteErr;
		kIn.forwardSpeed = forwardSpeed;
		kIn.maxMove = kMaxMove;
		kIn.allowed = kTurnAllowed;
		kIn.frontSafe = headingSafe;
		kIn.rearSafe = rearSafe;
		kIn.frontClearHU = ctx.frontClearHU;
		kIn.rearClearHU = ctx.rearClearHU;
		kIn.activeArcClearHU = activeArcClr;
		kIn.oppArcClearHU = oppArcClr;
		const int legsBefore = v.kTurn.legCount;
		const EmpiresVehicleKTurn::KTurnStepResult kRes = EmpiresVehicleKTurn::StepKTurn(v.kTurn, kIn);
		if (kRes.keepActive)
		{
			ctx.kTurnActive = true;
			forward = kRes.forwardMove;
			side = kRes.sideMove;
			v.slowSince = 0.0f;
			if (precisionBraking)
				v.ctxHasPrev = false;
			if (kRes.switchedLeg)
			{
				RCBOT_DIAG("[RCBOT2] vehicle kturn-switch userid=%d veh=%d leg=%s count=%d err=%.0f front=%.0f rear=%.0f arc=%.0f\n",
					userId, v.vehicleIndex, EmpiresVehicleKTurn::LegName(kRes.activeLeg), v.kTurn.legCount,
					rawRouteErr, ctx.frontClearHU, ctx.rearClearHU, activeArcClr);
			}
		}
		else
		{
			RCBOT_DIAG("[RCBOT2] vehicle kturn-end userid=%d veh=%d reason=%s legs=%d err=%.0f\n",
				userId, v.vehicleIndex, EmpiresVehicleKTurn::EndReasonName(kRes.endReason), legsBefore, rawRouteErr);
			if (kRes.escalateToStuck)
				ctx.kTurnStalled = true;
			if (precisionBraking)
				v.ctxHasPrev = false;
			if (kRes.endReason == EmpiresVehicleKTurn::EndReason::ALIGNED || kRes.escalateToStuck)
				v.nextReplan = (std::min)(v.nextReplan, now + 0.3f);
		}
	}
	if (!ctx.localEscapeActive && !ctx.kTurnActive && pivots && !v.retreatCorridor.active && std::fabs(err) > pivotMinErr)
	{
		EmpiresVehicleKTurn::TurnModeInput tmIn;
		tmIn.pivots = pivots;
		tmIn.retreating = v.retreating;
		tmIn.padInside = v.padInside;
		tmIn.commanderCV = v.commanderCV;
		tmIn.postReverseAlignActive = now < v.corridorReverse.postReverseAlignUntil;
		tmIn.atPassage = atPassageNow;
		tmIn.headingObstacleClose = headingObstacleClose;
		tmIn.headingSafe = headingSafe;
		tmIn.rearSafe = rearSafe;
		tmIn.kTurnCooldownReady = kTurnAllowed && (now >= v.kTurn.cooldownUntil);
		tmIn.absErrDeg = std::fabs(err);
		tmIn.tightPivotMinErrDeg = pivotMinErr;
		tmIn.vehicleWidth = v.width;
		tmIn.frontClearHU = ctx.frontClearHU;
		tmIn.rearClearHU = ctx.rearClearHU;
		tmIn.leftClearHU = ctx.sideClearLeft;
		tmIn.rightClearHU = ctx.sideClearRight;
		const EmpiresVehicleKTurn::TurnMode mode = EmpiresVehicleKTurn::EvaluateTurnMode(tmIn);
		if (mode == EmpiresVehicleKTurn::TurnMode::ROLLING_ARC)
		{
			side = err > 0.0f ? -kMaxMove : kMaxMove;
			forward = EmpiresVehicleKTurn::ComputeRollingArcThrottle(std::fabs(err), forwardSpeed, kMaxMove);
		}
		else if (mode == EmpiresVehicleKTurn::TurnMode::START_KTURN && kTurnAllowed)
		{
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
			sIn.revLeftArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, -1.0f, 1.0f, 300.0f);
			sIn.revRightArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, -1.0f, -1.0f, 300.0f);
			sIn.fwdLeftArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, 1.0f, 1.0f, 300.0f);
			sIn.fwdRightArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, 1.0f, -1.0f, 300.0f);
			const EmpiresVehicleKTurn::KTurnStartResult sRes = EmpiresVehicleKTurn::StartKTurn(v.kTurn, sIn);
			if (sRes.started)
			{
				ctx.kTurnActive = true;
				forward = sRes.forwardMove;
				side = sRes.sideMove;
				v.slowSince = 0.0f;
				if (precisionBraking)
					v.ctxHasPrev = false;
				RCBOT_DIAG("[RCBOT2] vehicle kturn-start userid=%d veh=%d trigger=tight-turn leg=%s err=%.0f front=%.0f rear=%.0f clr=(%.0f %.0f) arc=(%.0f %.0f/%.0f %.0f)\n",
					userId, v.vehicleIndex, EmpiresVehicleKTurn::LegName(sRes.initialLeg), rawRouteErr,
					ctx.frontClearHU, ctx.rearClearHU, ctx.sideClearLeft, ctx.sideClearRight,
					sIn.revLeftArcHU, sIn.revRightArcHU, sIn.fwdLeftArcHU, sIn.fwdRightArcHU);
			}
			else
			{
				side = err > 0.0f ? -kMaxMove : kMaxMove;
				forward = forwardSpeed > 150.0f ? -kMaxMove * 0.6f : forwardSpeed < -150.0f ? kMaxMove * 0.6f : 0.0f;
			}
		}
		else if (mode == EmpiresVehicleKTurn::TurnMode::STAND_PIVOT)
		{
			side = err > 0.0f ? -kMaxMove : kMaxMove;
			forward = forwardSpeed > 150.0f ? -kMaxMove * 0.6f : forwardSpeed < -150.0f ? kMaxMove * 0.6f : 0.0f;
		}
	}
	bool wheeledHandledV2 = false;
	if (controlV2 && !ctx.localEscapeActive && !ctx.kTurnActive && !pivots && !v.commanderCV &&
		!v.retreatCorridor.active && !applyManeuver && !v.billNye && !facing && !v.padInside &&
		!holdBrake && v.cvBackUntil == 0.0f && !(arrive > 0.0f && goalDistance < arrive))
	{
		EmpiresVehicleControl::WheeledTurnInput wIn;
		wIn.pivots = false;
		wIn.commanderCV = false;
		wIn.onRoute = onRoute;
		wIn.headingSafe = headingSafe;
		wIn.rearSafe = rearSafe;
		wIn.headingObstacleClose = headingObstacleClose;
		wIn.atPassage = atPassageNow;
		wIn.kTurnAllowed = kTurnAllowed;
		wIn.kTurnCooldownReady = (now >= v.kTurn.cooldownUntil);
		wIn.errDeg = err;
		wIn.rawRouteErrDeg = rawRouteErr;
		wIn.forwardSpeed = forwardSpeed;
		wIn.minTurnRadiusHU = EmpiresContextSteer::ProfileForChassis(chassis).minRadius;
		wIn.vehicleWidth = v.width;
		wIn.frontClearHU = ctx.frontClearHU;
		wIn.rearClearHU = ctx.rearClearHU;
		wIn.leftClearHU = ctx.sideClearLeft;
		wIn.rightClearHU = ctx.sideClearRight;
		const EmpiresVehicleControl::WheeledTurnAction wAct =
			EmpiresVehicleControl::EvaluateWheeledTurnAction(wIn);
		if (wAct == EmpiresVehicleControl::WheeledTurnAction::ROLLING_UTURN)
		{
			side = err > 0.0f ? -kMaxMove : kMaxMove;
			forward = EmpiresVehicleKTurn::ComputeRollingArcThrottle(std::fabs(err), forwardSpeed, kMaxMove);
			wheeledHandledV2 = true;
		}
		else if (wAct == EmpiresVehicleControl::WheeledTurnAction::START_KTURN && kTurnAllowed)
		{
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
			sIn.revLeftArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, -1.0f, 1.0f, 300.0f);
			sIn.revRightArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, -1.0f, -1.0f, 300.0f);
			sIn.fwdLeftArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, 1.0f, 1.0f, 300.0f);
			sIn.fwdRightArcHU = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, 1.0f, -1.0f, 300.0f);
			const EmpiresVehicleKTurn::KTurnStartResult sRes = EmpiresVehicleKTurn::StartKTurn(v.kTurn, sIn);
			if (sRes.started)
			{
				ctx.kTurnActive = true;
				forward = sRes.forwardMove;
				side = sRes.sideMove;
				v.slowSince = 0.0f;
				if (precisionBraking)
					v.ctxHasPrev = false;
				wheeledHandledV2 = true;
				RCBOT_DIAG("[RCBOT2] vehicle kturn-start userid=%d veh=%d trigger=wheeled-turn leg=%s err=%.0f front=%.0f rear=%.0f clr=(%.0f %.0f) arc=(%.0f %.0f/%.0f %.0f)\n",
					userId, v.vehicleIndex, EmpiresVehicleKTurn::LegName(sRes.initialLeg), rawRouteErr,
					ctx.frontClearHU, ctx.rearClearHU, ctx.sideClearLeft, ctx.sideClearRight,
					sIn.revLeftArcHU, sIn.revRightArcHU, sIn.fwdLeftArcHU, sIn.fwdRightArcHU);
			}
		}
		else if (wAct == EmpiresVehicleControl::WheeledTurnAction::NORMAL_STEER)
		{
			wheeledHandledV2 = headingSafe; // prevent premature open-road reverse back-turns
		}
	}
	if (!wheeledHandledV2 && !ctx.localEscapeActive && !ctx.kTurnActive && !pivots && !v.retreatCorridor.active && headingObstacleClose && std::fabs(err) > 22.0f && forward > 0.0f)
	{
		// Non-pivot chassis (e.g. NF APC approaching east-edge prop_dynamic trees at err=50..69 deg):
		// brake/moderate forward speed instead of slamming full-throttle straight into the trunk.
		forward = forwardSpeed > 140.0f ? -kMaxMove * 0.45f : (std::min)(forward, kMaxMove * 0.35f);
	}

	// Vehicles that cannot pivot: from a slow start facing away they crept forward at 0.4
	// throttle (CV: stuck-reverse every hunt start, run 155839), or toward an edge while
	// turning (rainbowroad run 20261112-170711: 18 of 20 falls were vehicles, e.g. 120 u/s
	// with safe=1/0, err 142). Back up with the opposite lock until the nose points within
	// 60 degrees and ahead is ground, at most 3 s.
	const bool mayBack = !wheeledHandledV2 && !ctx.kTurnActive && !ctx.localEscapeActive &&
		!applyManeuver && !pivots && !v.billNye && !facing && !v.padInside &&
		!(arrive > 0.0f && goalDistance < arrive);
	backTurnStalled = false;
	if (!holdBrake && (mayBack || v.cvBackUntil > 0.0f))
	{
		// A CV route can start with a detour point behind the vehicle. Swinging
		// forward toward it takes more room than backing up while there is room behind.
		// TODO 44: Only trigger edge back-turn when the chosen direction isn't already safely
		// steerable forward (stops sawing at err=22 deg / ahead_safe=0).
		const float backTurnAngle = v.commanderCV && onRoute && target == nullptr && speed < 60.0f ? 90.0f : 110.0f;
		const bool edgeBlockedForward = !headingSafe && forwardSpeed < 40.0f &&
			(std::fabs(err) > 35.0f || !SafeHeading(origin, chosen, lookAhead));
		const bool wantBack = std::fabs(err) > backTurnAngle || edgeBlockedForward;
		// Not while still rolling back from the last one: palmbay 20261122-124651 restarted at
		// -273 u/s, reached ~480 backwards and went over the edge behind (123 such starts in old runs).
		if (mayBack && v.cvBackUntil == 0.0f && now >= v.cvBackNext && wantBack && forwardSpeed < 200.0f &&
			forwardSpeed > -150.0f && rearSafe && found)
		{
			v.cvBackUntil = now + 3.0f;
			v.cvBackStart = origin;
			v.backTurnWatch.start(origin.x, origin.y, now);
			if (precisionBraking)
				v.ctxHasPrev = false;
			RCBOT_DIAG("[RCBOT2] vehicle back-turn start userid=%d err=%.0f speed=%.0f ahead_safe=%d\n", userId, err,
				forwardSpeed, headingSafe ? 1 : 0);
		}
		if (v.cvBackUntil > 0.0f)
		{
			const bool pushFree = rcbot_empires_vehicle_push_free.GetBool() && !v.commanderCV;
			const float backElapsed = (std::max)(0.0f, 3.0f - (v.cvBackUntil - now));
			const float backDist = Dist2D(origin, v.cvBackStart);
			bool aligned = false;
			const bool finishBack = EmpiresContextSteer::BackTurnShouldFinish(
				backElapsed, backDist, std::fabs(err),
				pushFree ? v.backTurnWatch.alignedDegrees() : 45.0f,
				headingSafe, rearSafe, 3.0f, &aligned);
			if (finishBack)
			{
				// A blocked reverse can expire without ever reaching the forward stuck check.
				backTurnStalled = mayBack && onRoute && target == nullptr && !aligned && rearSafe &&
					backDist < 40.0f;
				if (pushFree && mayBack && v.backTurnWatch.stalled())
				{
					backTurnStalled = true;
					v.backTurnWatch.reset();
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=back-turn-loop userid=%d veh=%d pos=(%.0f %.0f) err=%.0f\n",
						userId, v.vehicleIndex, origin.x, origin.y, err);
				}
				RCBOT_DIAG("[RCBOT2] vehicle back-turn end userid=%d err=%.0f reason=%s\n", userId, err,
					aligned ? "aligned" : !rearSafe ? "rear" : backTurnStalled ? "stalled" : "time");
				v.cvBackUntil = 0.0f;
				v.cvBackNext = now + (aligned ? 2.5f : 3.5f);
				if (precisionBraking)
					v.ctxHasPrev = false;
			}
			else
			{
				// Cap the reverse speed: the rear check looks only 220-360 behind the tail.
				forward = forwardSpeed < -250.0f ? 0.0f : -kMaxMove;
				side = err > 0.0f ? kMaxMove : -kMaxMove;
				if (precisionBraking)
					v.ctxHasPrev = false;
			}
		}
	}
	if (arrive > 0.0f && goalDistance < arrive)
	{
		forward = 0.0f;
		// Stopping to shell a stationary building: brake cleanly instead of coasting past.
		if (armed && target != nullptr && !v.retreating && !v.commanderCV)
		{
			side = 0.0f;
			if (forwardSpeed > 60.0f)
				forward = -kMaxMove * 0.6f;
			else if (forwardSpeed < -60.0f)
				forward = kMaxMove * 0.6f;
		}
	}
	// Parking for repairs / approaching pad entry: slow down early (even while still following a
	// multi-point route where arrive==0, preventing 600 HU/s perpendicular overshoots past padEntry),
	// then stop dead inside arrive (which for padEntry is kPadEntryArriveRadiusHU = 65 < 95 HU so
	// PadEntryAligned immediately promotes the slowed tank into padInside=true to pivot & climb).
	const float effStopDecelV2 = controlV2
		? EmpiresVehicleControl::EffectiveBrakeDecel(chassis, v.control)
		: 300.0f;
	if (v.retreating && !v.padInside && v.padStation > 0 && v.padEntryValid && !v.queueWait.padWaiting)
	{
		const float dPadEntry = Dist2D(origin, v.padEntry);
		if (controlV2)
		{
			const float arrCap = EmpiresVehicleControl::ComputeArrivalSpeedCap(
				dPadEntry, EmpiresContextSteer::kPadEntryArriveRadiusHU, 140.0f, effStopDecelV2, 680.0f);
			if (arrCap > 0.0f && forward >= 0.0f)
			{
				forward = kMaxMove * EmpiresVehicleControl::TrackSpeedCapVPhysics(
					forward / kMaxMove, forwardSpeed, arrCap, v.control.pose.uphillSin, true);
			}
		}
		else if (dPadEntry < 620.0f && forwardSpeed > 240.0f)
		{
			forward = -kMaxMove * 0.6f;
		}
	}
	if (v.retreating && !v.padInside && arrive > 0.0f)
	{
		if (controlV2 && goalDistance >= arrive)
		{
			const float arrCap = EmpiresVehicleControl::ComputeArrivalSpeedCap(
				goalDistance, arrive, 95.0f, effStopDecelV2, 560.0f);
			if (arrCap > 0.0f && forward >= 0.0f)
			{
				forward = kMaxMove * EmpiresVehicleControl::TrackSpeedCapVPhysics(
					forward / kMaxMove, forwardSpeed, arrCap, v.control.pose.uphillSin, true);
			}
		}
		else if (goalDistance < arrive + 400.0f && forwardSpeed > 250.0f)
		{
			forward = -kMaxMove * 0.6f;
		}
		if (goalDistance < arrive)
		{
			side = 0.0f;
			forward = forwardSpeed > 60.0f ? -kMaxMove * 0.6f : forwardSpeed < -60.0f ? kMaxMove * 0.6f : 0.0f;
		}
	}
	// Holding at a stand (DMZ runs 20261128-113029/-114629: tanks waiting at the front spot on the crest at
	// (1200 13275) rolled down the north slope with the throttle released, or arrived at 290-390 u/s and
	// overshot, then bailed out over the drop; 0-6 tanks lost per 8-minute run). Like the CV: slow down
	// on the way in, stop dead, handbrake.
	if (approachingHold)
	{
		if (controlV2 && !holdBrake)
		{
			const float arrCap = EmpiresVehicleControl::ComputeArrivalSpeedCap(
				toHold, holdArrive, 95.0f, effStopDecelV2, 650.0f);
			if (arrCap > 0.0f && forward >= 0.0f)
			{
				forward = kMaxMove * EmpiresVehicleControl::TrackSpeedCapVPhysics(
					forward / kMaxMove, forwardSpeed, arrCap, v.control.pose.uphillSin, false);
			}
		}
		else if (toHold < holdArrive + 500.0f && forwardSpeed > 250.0f)
		{
			forward = -kMaxMove * 0.6f;
		}
		if (holdBrake)
		{
			side = 0.0f;
			forward = forwardSpeed > 60.0f ? -kMaxMove * 0.6f : forwardSpeed < -60.0f ? kMaxMove * 0.6f : 0.0f;
		}
	}
	// Commander CV at its goal: slow down on the way in, stop dead, then handbrake.
	// The slow-down measures to cvGoal itself: arrive stays 0 while a route is followed (route
	// dropped only inside 300), so it started at 300 and the CV reached its Palmbay site goal at
	// 520-570 u/s, overshot 250-340 onto the slope behind it and slid to the low ground for good
	// (runs 20261120-182055, -205131; BE stall 20261121-161716 at 443 u/s).
	if (v.commanderCV && target == nullptr)
	{
		const float dCvGoal = Dist2D(origin, v.cvGoal);
		if (controlV2)
		{
			const float arrCap = EmpiresVehicleControl::ComputeArrivalSpeedCap(
				dCvGoal, v.cvArrive, 85.0f, effStopDecelV2, 680.0f);
			if (arrCap > 0.0f && forward >= 0.0f)
			{
				forward = kMaxMove * EmpiresVehicleControl::TrackSpeedCapVPhysics(
					forward / kMaxMove, forwardSpeed, arrCap, v.control.pose.uphillSin, false);
			}
		}
		else if (dCvGoal < v.cvArrive + 500.0f && forwardSpeed > 250.0f)
		{
			forward = -kMaxMove * 0.6f;
		}
	}
	if (v.commanderCV && target == nullptr && arrive > 0.0f)
	{
		if (goalDistance < arrive)
		{
			side = 0.0f;
			forward = forwardSpeed > 60.0f ? -kMaxMove * 0.6f : forwardSpeed < -60.0f ? kMaxMove * 0.6f : 0.0f;
			if (std::fabs(forwardSpeed) < 60.0f && !v.cvArrived &&
				(!v.cvHunt || (v.cvNoPreySince > 0.0f && now - v.cvNoPreySince > 1.5f)))
			{
				v.cvArrived = true;
				v.cvEnd = "arrived";
				RCBOT_DIAG("[RCBOT2] cv-drive arrived userid=%d pos=(%.0f %.0f %.0f) dist=%.0f tick=%d\n", userId, origin.x,
					origin.y, origin.z, goalDistance, gpGlobals->tickcount);
			}
		}
	}
	if (lawlietHold || v.humanRepairHold.active || v.humanPickupWait.active || v.squadPickupWait.active)
	{
		side = 0.0f;
		forward = forwardSpeed > 60.0f ? -kMaxMove * 0.6f : forwardSpeed < -60.0f ? kMaxMove * 0.6f : 0.0f;
	}
	// On the repair pad: give Medium/Heavy tanks full climbing torque up the ramp (old 0.3 cap
	// stalled them halfway up) and brake cleanly onto the platform center (Wave 3 Task 3).
	// Do not override neutral-turn pivoting when facing far off the entry axis (Etappe 4).
	if (v.retreating && v.padInside && !(pivots && std::fabs(err) > pivotMinErr))
	{
		float padDist = goalDistance;
		float absLat = 0.0f;
		if (v.padStation > 0 && v.padStation < gpGlobals->maxEntities)
		{
			edict_t* padEnt = engine->PEntityOfEntIndex(v.padStation);
			if (padEnt != nullptr && !padEnt->IsFree())
			{
				const Vector padC = v.padBayCenterValid ? v.padBayCenter : CBotGlobals::entityOrigin(padEnt);
				padDist = Dist2D(origin, padC);
				if (v.padEntryValid)
				{
					Vector axis = v.padEntry - padC;
					axis.z = 0.0f;
					const float len = axis.Length2D();
					if (len > 1.0f)
					{
						axis /= len;
						absLat = std::fabs(-(origin.x - padC.x) * axis.y + (origin.y - padC.y) * axis.x);
					}
				}
			}
		}
		forward = kMaxMove * EmpiresContextSteer::PadClimbThrottle(padDist, forwardSpeed, forward / kMaxMove, absLat);
		if (padDist < 135.0f)
			side = 0.0f;
	}
	// Bill Nye lining up behind a vehicle: slow down so the turn-around does
	// not carry the jeep off the end of the road.
	if (v.billNye && targetIsVehicle && !v.ramming && goalDistance < 1500.0f && forwardSpeed > 550.0f)
		forward = -kMaxMove;
	// Heading toward an edge: no creeping on (brake from 60 u/s, run 170711), unless backing up, K-turning, or escaping.
	if ((!found || (!headingSafe && forwardSpeed > 60.0f)) && v.cvBackUntil == 0.0f &&
		!v.retreatCorridor.active && !ctx.kTurnActive && !ctx.localEscapeActive)
	{
		forward = -kMaxMove; // brake hard (reverse throttle brakes first)
		if (forwardSpeed < -80.0f)
			forward = kMaxMove; // rolling backwards: brake that instead
		else if (forwardSpeed < 80.0f && !rearSafe)
			forward = 0.0f; // stopped: reversing would go over the rear edge
		if (!found)
		{
			const float leftDrop = DropDistance(origin, heading + 90.0f, 900.0f);
			const float rightDrop = DropDistance(origin, heading - 90.0f, 900.0f);
			side = leftDrop > rightDrop ? -kMaxMove : kMaxMove;
		}
	}

	haltedByEdge = !headingSafe && !v.billNye && !pivots && forward >= 0.0f && v.cvBackUntil == 0.0f &&
		!v.retreatCorridor.active && !ctx.kTurnActive && !ctx.localEscapeActive;
	if (haltedByEdge)
	{
		// Never creep or coast downhill toward a cliff/water edge while waiting for the next back-turn.
		forward = (forwardSpeed > 15.0f && rearSafe) ? -kMaxMove * 0.6f : 0.0f;
	}
	// Tactical combat movement: keep speed moderate (~260 u/s) so cannon aim stays steady
	// and vehicles do not fly over edges or behind cover while fighting.
	if (v.fightMove && !ctx.kTurnActive && !ctx.localEscapeActive && forward > 0.0f)
	{
		if (forwardSpeed > 380.0f)
			forward = -kMaxMove * 0.5f;
		else if (forwardSpeed > 260.0f)
			forward = 0.0f;
	}
	// Etappe B2 (V3): Unified friendly vehicle encounter contract — preserves strict leader
	// right-of-way in same-direction columns (including slow/pivoting leaders in dev_gate) and
	// enforces strict asymmetric total order (1 winner, 1 reverse-lateral yielder) on head-on
	// or crossing encounters (including retreating vehicles).
	friendlyAheadClose = false;
	ctx.gateQueueYielding = false;
	if (rcbot_empires_vehicle_spread_push.GetBool() && !v.commanderCV && !v.billNye &&
		!lawlietHold && !holdBrake && !facing && v.exitUntil <= 0.0f &&
		!v.retreatCorridor.active && !ctx.kTurnActive && !ctx.localEscapeActive && now >= v.reverseUntil)
	{
		int peerIdx = -1;
		float nearestAhead = 1.0e9f;
		float nearestAheadSpeed = 0.0f;
		const EmpiresVehicleQuarantine::EncounterAction encAct =
			evaluateFriendlyVehicleEncounter(ctx, false, &peerIdx, &nearestAhead, &nearestAheadSpeed);
		if (encAct.suppressStuckTimer)
		{
			if (v.gateQueueYieldSince <= 0.0f)
				v.gateQueueYieldSince = now;
			ctx.gateQueueYielding = true;
		}
		else
		{
			v.gateQueueYieldSince = 0.0f;
		}
		if (encAct.overrideControls)
		{
			friendlyAheadClose = true;
			forward = encAct.forwardMove;
			if (encAct.kind == EmpiresVehicleQuarantine::EncounterActionKind::YIELDER_REVERSE_LATERAL ||
				encAct.kind == EmpiresVehicleQuarantine::EncounterActionKind::YIELDER_HOLD_ASIDE)
			{
				side = encAct.sideMove;
			}
		}
		else if (encAct.kind == EmpiresVehicleQuarantine::EncounterActionKind::WINNER_PROCEED)
		{
			friendlyAheadClose = nearestAhead < 500.0f;
			if (encAct.speedCap > 0.0f && forward > 0.0f)
			{
				if (controlV2)
				{
					forward = kMaxMove * EmpiresVehicleControl::TrackSpeedCapVPhysics(
						forward / kMaxMove, forwardSpeed, encAct.speedCap, v.control.pose.uphillSin, routeTight);
				}
				else if (forwardSpeed > encAct.speedCap)
				{
					forward = forwardSpeed > encAct.speedCap + 80.0f ? -kMaxMove * 0.4f : 0.0f;
				}
			}
		}
		else if (forward > 0.0f && forwardSpeed > 60.0f)
		{
			if (nearestAhead < 500.0f)
				friendlyAheadClose = true;
			if (controlV2 && nearestAhead < 520.0f)
			{
				const float leadCap = EmpiresVehicleControl::ComputeLeadFollowSpeedCap(
					nearestAhead, forwardSpeed, nearestAheadSpeed, effStopDecelV2);
				if (leadCap <= 5.0f && nearestAhead <= 225.0f)
				{
					forward = -kMaxMove * 0.45f;
				}
				else if (leadCap > 0.0f)
				{
					forward = kMaxMove * EmpiresVehicleControl::TrackSpeedCapVPhysics(
						forward / kMaxMove, forwardSpeed, leadCap, v.control.pose.uphillSin, routeTight);
				}
			}
			else
			{
				if (nearestAhead < 260.0f)
					forward = -kMaxMove * 0.45f;
				else if (nearestAhead < 380.0f && forwardSpeed > 180.0f)
					forward = 0.0f;
			}
		}
	}
	else
	{
		v.gateQueueYieldSince = 0.0f;
	}

	if (facing)
	{
		// Turn with a little throttle (wheels need it), then hold still.
		forward = std::fabs(err) > 15.0f && !pivots ? kMaxMove * 0.35f : 0.0f;
		if (std::fabs(forwardSpeed) > 250.0f)
			forward = -kMaxMove * 0.5f;
		if (now >= v.nextFaceLog)
		{
			v.nextFaceLog = now + 3.0f;
			RCBOT_DIAG("[RCBOT2] vehicle face-side userid=%d veh=%d side=%d weak=%d armor=%.2f/%.2f err=%.0f\n",
				userId, v.vehicleIndex, bestSide, worstSide, bestArmor, worstArmor, err);
		}
	}

	if (applyManeuver)
	{
		v.cvBackUntil = 0.0f;
		const float requested = v.maneuverSpeed > 0.0f && curveSpeed > 0.0f ?
			(std::min)(v.maneuverSpeed, curveSpeed) : v.maneuverSpeed;
		side = kMaxMove * v.maneuverSteer;
		const float error = requested - forwardSpeed;
		forward = kMaxMove * (std::max)(-1.0f, (std::min)(1.0f, error / 100.0f));
		if (requested == 0.0f && speed < 30.0f)
			forward = 0.0f;
	}

	// Wave 3 (Task 3) & Etappe B2 (V1): Reverse disengage and controlled Reverse-Retreat out
	// of tight gate/corridor throats along the retreat route until turn clearance is restored.
	// (ctx.sideClearLeft/Right and ctx.inTightCorridorNow were already measured above.)
	retreatReversing = false;
	if (v.retreating && !v.commanderCV && !v.padInside && !v.parkValid && !lawlietDrive && !v.billNye)
	{
		const bool rearLineClearNow = rearSafe &&
			DriveLineClear(origin, origin + YawDir(heading + 180.0f) * 180.0f, v.width * 0.45f, vehicle, nullptr, false, v.padInside ? -1 : chassis);
		if (!v.retreatCorridor.active && v.retreatReverseUntil <= 0.0f &&
			EmpiresVehicleRetreat::ShouldStartReverseRetreat(v.retreatCorridor, now, v.retreating,
				v.commanderCV, v.padInside, v.parkValid, false, ctx.inTightCorridorNow,
				NormalizeYaw(chosen - heading), rearSafe, rearLineClearNow))
		{
			EmpiresVehicleRetreat::StartReverseRetreat(v.retreatCorridor, now, origin.x, origin.y, false);
			RCBOT_DIAG("[RCBOT2] vehicle reverse-retreat start userid=%d veh=%d trigger=tight-corridor "
				"pos=(%.0f %.0f) err=%.0f clr=(%.0f %.0f)\n",
				userId, v.vehicleIndex, origin.x, origin.y, NormalizeYaw(chosen - heading),
				ctx.sideClearLeft, ctx.sideClearRight);
		}
		if (v.retreatCorridor.active)
		{
			// Pick a retreat corridor lookahead point 240..420 HU ahead on v.route.
			Vector rearTarget = driveTo;
			if (onRoute && v.routeIndex < v.route.size())
			{
				rearTarget = v.route[v.routeIndex];
				float acc = Dist2D(origin, rearTarget);
				for (std::size_t ri = v.routeIndex + 1; ri < v.route.size() && acc < 260.0f; ++ri)
				{
					acc += Dist2D(v.route[ri - 1], v.route[ri]);
					rearTarget = v.route[ri];
					if (acc >= 420.0f)
						break;
				}
			}
			EmpiresVehicleRetreat::ReverseRetreatStepInput rIn;
			rIn.now = now;
			rIn.posX = origin.x;
			rIn.posY = origin.y;
			rIn.headingDeg = heading;
			rIn.forwardSpeed = forwardSpeed;
			rIn.maxMove = kMaxMove;
			rIn.rearTargetX = rearTarget.x;
			rIn.rearTargetY = rearTarget.y;
			rIn.routeYawErrDeg = NormalizeYaw(chosen - heading);
			rIn.vehicleWidth = v.width;
			rIn.chassisMinTurnRadius = EmpiresContextSteer::ProfileForChassis(chassis).minRadius;
			rIn.leftClear = ctx.sideClearLeft;
			rIn.rightClear = ctx.sideClearRight;
			rIn.inTightGate = ctx.inTightCorridorNow;
			rIn.retreating = v.retreating;
			rIn.arrivedAtGoal = arrive > 0.0f && goalDistance < arrive;
			rIn.rearSafe = rearSafe;
			rIn.rearLineClear = rearLineClearNow;
			const EmpiresVehicleRetreat::ReverseRetreatStepResult rRes =
				EmpiresVehicleRetreat::StepReverseRetreat(v.retreatCorridor, rIn);
			if (rRes.keepActive)
			{
				retreatReversing = true;
				forward = rRes.forwardMove;
				// TODO 48 (Stage 2): Guard reverse-retreat steering against curved rear-quarter boulders
				// that straight rear rays miss (fixes emp_coast u27 reverse-retreat-blocked dist=1).
				float safeSide = rRes.sideMove;
				if (forwardSpeed <= 30.0f)
				{
					const float revLeft = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, -1.0f, 1.0f, 220.0f);
					const float revStraight = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, -1.0f, 0.0f, 220.0f);
					const float revRight = MeasureVehicleCurvedArcClearance(vehicle, origin, heading, v.width, chassis, -1.0f, -1.0f, 220.0f);
					safeSide = EmpiresContextSteer::SelectSafeReverseSteer(
						rRes.sideMove / kMaxMove, revLeft, revStraight, revRight, 95.0f) * kMaxMove;
				}
				side = safeSide;
				v.slowSince = 0.0f;
			}
			else
			{
				RCBOT_DIAG("[RCBOT2] vehicle reverse-retreat end userid=%d veh=%d dist=%.0f reason=%s\n",
					userId, v.vehicleIndex, rRes.backedDist,
					EmpiresVehicleRetreat::ReverseEndReasonName(rRes.endReason));
				if (rRes.escalate)
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=reverse-retreat-blocked "
						"userid=%d veh=%d dist=%.0f end=%s pos=(%.0f %.0f)\n",
						userId, v.vehicleIndex, rRes.backedDist,
						EmpiresVehicleRetreat::ReverseEndReasonName(rRes.endReason), origin.x, origin.y);
				v.nextReplan = 0.0f;
			}
		}
	}
	else if (v.retreatCorridor.active)
	{
		v.retreatCorridor.active = false;
	}
	if (!retreatReversing && v.retreating && v.retreatReverseUntil > 0.0f && !v.padInside && !v.parkValid && !lawlietDrive)
	{
		const float backedDist = Dist2D(origin, v.retreatReverseStart);
		const bool rearClear = rearSafe &&
			DriveLineClear(origin, origin + YawDir(heading + 180.0f) * 160.0f, v.width * 0.45f, vehicle, nullptr, false, v.padInside ? -1 : chassis);
		const bool stalledBack = now > v.retreatReverseUntil - 1.6f && speed < 25.0f;
		if (now >= v.retreatReverseUntil || backedDist >= 320.0f || !rearClear || stalledBack)
		{
			RCBOT_DIAG("[RCBOT2] vehicle retreat-reverse end userid=%d veh=%d dist=%.0f reason=%s\n",
				userId, v.vehicleIndex, backedDist,
				backedDist >= 320.0f ? "distance" : (!rearClear ? "blocked" : (stalledBack ? "stalled" : "time")));
			v.retreatReverseUntil = 0.0f;
			v.nextReplan = 0.0f;
		}
		else
		{
			retreatReversing = true;
			forward = forwardSpeed < -280.0f ? 0.0f : -kMaxMove;
			if (v.retreatThreatValid)
			{
				const float frontErr = NormalizeYaw(YawTo(origin, v.retreatThreatPos) - heading);
				side = (std::max)(-0.8f, (std::min)(0.8f, frontErr / 35.0f)) * kMaxMove;
			}
			else
				side = 0.0f;
			v.slowSince = 0.0f;
		}
	}


	return false;
}

void CBotEmpires::tickEmpiresVehicleControls(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const Vector& origin = ctx.origin;
	const float heading = ctx.heading;
	const float speed = ctx.speed;
	const float forwardSpeed = ctx.forwardSpeed;
	const bool ram = ctx.ram;
	const bool lawlietHold = ctx.lawlietHold;
	const bool onRoute = ctx.onRoute;
	const float curveSpeed = ctx.curveSpeed;
	const bool routeTight = ctx.routeTight;
	const bool rearSafe = ctx.rearSafe;
	const bool found = ctx.found;
	const bool atPassageNow = ctx.atPassageNow;
	const bool headingSafe = ctx.headingSafe;
	const bool facing = ctx.facing;
	const float err = ctx.err;
	float& forward = ctx.forward;
	float& side = ctx.side;
	const bool applyManeuver = ctx.applyManeuver;
	const bool approachingHold = ctx.approachingHold;
	const bool holdBrake = ctx.holdBrake;
	const bool friendlyAheadClose = ctx.friendlyAheadClose;
	int& buttons = ctx.buttons;

	buttons = 0;
	if (now < v.wallBrakeUntil)
	{
		if (forwardSpeed > 120.0f)
			forward = -kMaxMove;
		else
			v.wallBrakeUntil = 0.0f;
	}
	if (lawlietHold)
	{
		forward = forwardSpeed > 60.0f ? -kMaxMove * 0.6f : forwardSpeed < -60.0f ? kMaxMove * 0.6f : 0.0f;
		side = 0.0f;
		if (std::fabs(forwardSpeed) < 120.0f)
			buttons |= 0x08000000;
	}
	if (applyManeuver && v.maneuverSpeed == 0.0f && speed < 30.0f)
		buttons |= 0x08000000;
	const bool activeKTurnReverse = ctx.kTurnActive && v.kTurn.leg == EmpiresVehicleKTurn::Leg::REVERSE_ARC;
	const bool activeEscapeReverse = ctx.localEscapeActive && v.localEscape.stepIndex == 0 && v.localEscape.plan.forwardDir < 0.0f;
	const bool activeReverse = (v.cvBackUntil > 0.0f) || (now < v.reverseUntil) ||
		ctx.retreatReversing || activeKTurnReverse || activeEscapeReverse;
	const bool activeNeutralTurn = ctx.pivots && !ctx.kTurnActive && !ctx.localEscapeActive && forward == 0.0f &&
		std::fabs(side) > 1.0f && !holdBrake && !lawlietHold;
	if (!ctx.kTurnActive && !ctx.localEscapeActive &&
		EmpiresContextSteer::ShouldHoldEdgeHandbrake(rcbot_empires_vehicle_edge_handbrake.GetBool(),
			headingSafe, rearSafe, found, v.billNye, activeReverse, forward, forwardSpeed, activeNeutralTurn))
	{
		buttons |= 0x08000000; // handbrake: hold still at the edge instead of coasting downhill
		if (!headingSafe && forwardSpeed > -10.0f)
			side = 0.0f;
	}
	// Rolling toward a drop while braking or backing (back-turn after the factory exit, palmbay
	// 20261205-133034: full reverse for 3 s, still 14 -> 173 u/s downhill and over the cliff). Reverse
	// throttle only brakes and is locked for a while after the spawn; the handbrake holds. Straight
	// (one-sided at |side| > 100), the back-turn steers once the vehicle has stopped.
	// Looks further than headingSafe at low speed: the slope keeps accelerating the vehicle.
	if (!ctx.kTurnActive && !ctx.localEscapeActive && rcbot_empires_vehicle_edge_handbrake.GetBool() && forward < 0.0f &&
		forwardSpeed > 40.0f && !v.billNye &&
		(!headingSafe || !SafeHeading(origin, heading, (std::max)(500.0f, forwardSpeed * 1.5f + 300.0f))))
	{
		buttons |= 0x08000000;
		side = 0.0f;
	}
	const bool arrivedAtRepairGoal = ctx.arrive > 0.0f && ctx.goalDistance < ctx.arrive &&
		(v.padInside || (v.homeParkValid && v.padStation <= 0 && v.crateIndex < 0));
	if (EmpiresVehicleRetreat::ShouldApplyRetreatHandbrake(v.retreating, v.parkValid, ctx.ammoWaiting,
		arrivedAtRepairGoal, ctx.retreatReversing, forward, side, forwardSpeed))
		buttons |= 0x08000000; // parked for repairs (never during mid-route Neutral-Turn pivots!)
	if (holdBrake && std::fabs(forwardSpeed) < 120.0f)
		buttons |= 0x08000000; // holding at the stand
	if (v.cvArrived)
	{
		forward = 0.0f;
		side = 0.0f;
		buttons |= 0x08000000; // CV holds still; exit needs a slow vehicle
	}
	if (ram && std::fabs(err) < 15.0f && forward > 0.0f)
		buttons |= IN_SPEED; // boost into the target
	else if (rcbot_empires_vehicle_cruise_boost.GetBool() && onRoute && v.routeIndex < v.route.size())
	{
		float remainingRouteDist = Dist2D(origin, v.route[v.routeIndex]);
		for (std::size_t rk = v.routeIndex + 1; rk < v.route.size() && remainingRouteDist < 900.0f; ++rk)
			remainingRouteDist += Dist2D(v.route[rk - 1], v.route[rk]);
		EmpiresContextSteer::CruiseBoostInput boostIn;
		boostIn.enabled = true;
		boostIn.onRoute = onRoute;
		boostIn.headingSafe = headingSafe;
		boostIn.routeTight = routeTight;
		boostIn.atPassage = atPassageNow;
		boostIn.isCommanderCV = v.commanderCV;
		boostIn.inCombatOrHold = v.fightMove || facing || holdBrake || lawlietHold ||
			(v.retreating && v.padInside) || v.detourActive || v.cvBackUntil > 0.0f ||
			now < v.reverseUntil || applyManeuver || approachingHold || ctx.kTurnActive || ctx.localEscapeActive;
		boostIn.friendlyAhead = friendlyAheadClose;
		boostIn.absHeadingErrDeg = std::fabs(err);
		boostIn.throttleFraction = forward / kMaxMove;
		boostIn.forwardSpeed = forwardSpeed;
		boostIn.curveSpeedCap = curveSpeed;
		boostIn.remainingRouteDist = remainingRouteDist;
		const bool allowBoost = rcbot_empires_vehicle_control_v2.GetBool()
			? EmpiresVehicleControl::ShouldCruiseBoostV2(
				boostIn, std::fabs(v.control.yawRateDegPerSec), std::fabs(ctx.previewCurvature))
			: EmpiresContextSteer::ShouldCruiseBoost(boostIn);
		if (allowBoost)
			buttons |= IN_SPEED;
	}
	// Boomtanking: a sharp turn at speed swings the tail round with the handbrake
	// instead of a wide arc past the target.
	if (v.commanderCV && ram && found && std::fabs(err) > 55.0f && forwardSpeed > 300.0f)
	{
		buttons |= 0x08000000;
		forward = kMaxMove;
	}


}
