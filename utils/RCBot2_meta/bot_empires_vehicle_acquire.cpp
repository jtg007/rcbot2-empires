// Empires vehicles — Phase 1: purchase decision, factory approach, buying, spawn, entry, factory/pad exit.
#include "bot_empires_vehicle_internal.h"

using namespace EmpiresVehicleInternal;

namespace
{
bool TeamHasLivingJeep(const CBotEmpires* bot, int team)
{
	if (bot == nullptr || engine == nullptr || gpGlobals == nullptr)
		return false;
	for (int ji = gpGlobals->maxClients + 1; ji < gpGlobals->maxEntities; ++ji)
	{
		edict_t* je = engine->PEntityOfEntIndex(ji);
		if (!IsClass(je, "emp_vehicle") || EmpiresVehicleReadInt(bot, je, "m_iTeamNum", -1) != team ||
			!EmpiresVehicleAlive(bot, je))
			continue;
		if (EmpiresTeamEconomy::IsJeepChassis(EmpiresVehicleReadInt(bot, je, "m_iChassis", -1)))
			return true;
	}
	return false;
}
} // namespace

bool CBotEmpires::tickEmpiresVehicleAcquire(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int client = ctx.client;
	const int team = ctx.team;
	const int enemyTeam = ctx.enemyTeam;
	const int inVehicle = ctx.inVehicle;
	edict_t*& vehicle = ctx.vehicle;

	// ---------------------------------------------------------------- decide
	if (v.stage == EmpiresVehicleStage::NONE)
	{
		if (inVehicle >= 0 && client > 0 && EmpiresLawlietShouldDisembark(team, client, inVehicle))
		{
			edict_t* seat = engine->PEntityOfEntIndex(inVehicle);
			if (seat != nullptr && IsClass(seat, "emp_vehicle") && EmpiresVehicleAlive(this, seat))
			{
				RCBOT_DIAG("[RCBOT2] lawliet passenger-disembark userid=%d veh=%d\n", userId, inVehicle);
				v.vehicle = seat;
				v.vehicleIndex = inVehicle;
				v.passengerExit = true;
				v.nextAction = now;
				setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 3.0f);
				return true;
			}
		}
		// TODO 11 / 3.11 / 75: Horn, squad & lane-carpool ride-along passenger monitor (runs even if rcbot_empires_vehicles 0).
		if (v.hornRideAlong || v.squadRideAlong)
		{
			const bool isHorn = v.hornRideAlong;
			const bool isCarpool = !isHorn && v.laneCarpool;
			if (inVehicle < 0)
			{
				v.hornRideAlong = false;
				v.squadRideAlong = false;
				v.laneCarpool = false;
				v.carpoolGoalValid = false;
				v.carpoolBestGoalDist = 1.0e9f;
				v.hornDriverUserId = -1;
				v.hornStationarySince = 0.0f;
			}
			else if (now >= v.nextDecision)
			{
				v.nextDecision = now + 0.5f;
				edict_t* seat = engine->PEntityOfEntIndex(inVehicle);
				int driver = -1;
				const bool seatValid = seat != nullptr && !seat->IsFree() && IsClass(seat, "emp_vehicle") &&
					EmpiresVehicleReadInt(this, seat, "m_iTeamNum", -1) == team &&
					EmpiresVehicleAlive(this, seat);
				if (seatValid)
					readEmpiresEntityHandleProperty(seat, "m_hPassengers", 0, driver);
				if (!seatValid || driver == engine->IndexOfEdict(m_pEdict))
				{
					v.hornRideAlong = false;
					v.squadRideAlong = false;
					v.laneCarpool = false;
					v.carpoolGoalValid = false;
					v.carpoolBestGoalDist = 1.0e9f;
					v.hornDriverUserId = -1;
					v.hornStationarySince = 0.0f;
				}
				else
				{
					const Vector at = CBotGlobals::entityOrigin(seat);
					const bool sampled = v.passengerSeat == inVehicle && v.lastSampleTime > 0.0f && now > v.lastSampleTime;
					const Vector prevSeatPos = v.lastVehicleOrigin;
					const float speed = sampled ? Dist2D(at, prevSeatPos) / (now - v.lastSampleTime) : -1.0f;
					if (v.passengerSeat != inVehicle || v.passengerSince <= 0.0f)
						v.passengerSince = now;
					v.passengerSeat = inVehicle;
					v.lastVehicleOrigin = at;
					v.lastSampleTime = now;

					if (speed >= 0.0f && speed < EmpiresHumanFeel::kHornRideParkedMaxSpeed)
					{
						if (v.hornStationarySince <= 0.0f)
							v.hornStationarySince = now;
					}
					else
					{
						v.hornStationarySince = 0.0f;
					}

					bool dying = false;
					float hull = -1.0f, hullMax = -1.0f;
					if (rcbot_empires_passenger_bail.GetBool() && ReadVehicleHealth(seat, hull) &&
						ReadVehicleMaxHealth(seat, hullMax) && hullMax > 0.0f)
					{
						if (v.passengerHull < 0.0f || now - v.passengerHullAt > 2.0f || hull > v.passengerHull)
						{
							v.passengerHull = hull;
							v.passengerHullAt = now;
						}
						dying = hull < hullMax * 0.25f || v.passengerHull - hull >= hullMax * 0.15f;
					}

					bool enemyNear = false;
					bool nearHotspot = false;
					float distFromOwnCv = 0.0f;
					const char* ownCvClass = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
					const int maxEnts = engine->GetEntityCount();
					for (int ei = 1; ei <= gpGlobals->maxClients && !enemyNear; ++ei)
					{
						edict_t* ep = engine->PEntityOfEntIndex(ei);
						if (ep == nullptr || ep->IsFree() || CClassInterface::getTeam(ep) != enemyTeam ||
							!CBotGlobals::entityIsAlive(ep))
							continue;
						if (Dist2D(at, CBotGlobals::entityOrigin(ep)) <= 950.0f)
							enemyNear = true;
					}
					for (int ei = gpGlobals->maxClients + 1; ei < maxEnts; ++ei)
					{
						edict_t* e = engine->PEntityOfEntIndex(ei);
						if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
							continue;
						const char* cls = e->GetClassName();
						if (std::strcmp(cls, ownCvClass) == 0)
						{
							distFromOwnCv = Dist2D(at, CBotGlobals::entityOrigin(e));
						}
						else if (!nearHotspot && std::strcmp(cls, "emp_cap_point") == 0)
						{
							if (CClassInterface::getTeam(e) != team && Dist2D(at, CBotGlobals::entityOrigin(e)) <= 900.0f)
								nearHotspot = true;
						}
						else if (!nearHotspot && std::strncmp(cls, "emp_building_", 13) == 0)
						{
							if (CClassInterface::getTeam(e) == enemyTeam && Dist2D(at, CBotGlobals::entityOrigin(e)) <= 1200.0f)
								nearHotspot = true;
						}
						else if (!enemyNear && std::strcmp(cls, "emp_vehicle") == 0)
						{
							if (EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) == enemyTeam &&
								EmpiresVehicleAlive(this, e) && Dist2D(at, CBotGlobals::entityOrigin(e)) <= 1100.0f)
								enemyNear = true;
						}
					}

					EmpiresHumanFeel::RideAlongDisembarkInput rideIn;
					rideIn.driverPresent = driver > 0;
					rideIn.vehicleDying = dying;
					rideIn.seatedSeconds = now - v.passengerSince;
					rideIn.speed = speed;
					rideIn.stationarySeconds = v.hornStationarySince > 0.0f ? (now - v.hornStationarySince) : 0.0f;
					rideIn.distFromOwnCv = distFromOwnCv;
					rideIn.enemyNear = enemyNear;
					rideIn.nearHotspot = nearHotspot;
					const char* dismountReason = EmpiresHumanFeel::RideAlongDisembarkReason(rideIn);
					if (dismountReason == nullptr && isCarpool && v.carpoolGoalValid)
					{
						const float goalDistNow = Dist2D(at, v.carpoolGoal);
						if (goalDistNow < v.carpoolBestGoalDist)
							v.carpoolBestGoalDist = goalDistNow;
						float vehDot = 1.0f;
						if (sampled && speed >= 60.0f)
						{
							bool dotValid = false;
							const float d = EmpiresHumanFeel::ComputeDirectionDot2D(
								at.x - prevSeatPos.x, at.y - prevSeatPos.y,
								v.carpoolGoal.x - at.x, v.carpoolGoal.y - at.y, dotValid);
							if (dotValid)
								vehDot = d;
						}
						dismountReason = EmpiresHumanFeel::LaneCarpoolDisembarkReason(
							goalDistNow, v.carpoolBestGoalDist, rideIn.seatedSeconds, vehDot, speed);
					}
					if (dismountReason == nullptr && !isHorn)
					{
						if (m_buildAssign.stage > 0 || hasActiveHumanCommanderOrder() || commanderDutyBlocksSideTasks())
							dismountReason = "priority-task";
						else if (rideIn.seatedSeconds >= EmpiresHumanFeel::kSquadRideMaxSeatedSeconds)
							dismountReason = "max-ride";
					}
					if (dismountReason != nullptr)
					{
						RCBOT_DIAG("[RCBOT2] %s dismount userid=%d veh=%d reason=%s speed=%.0f seated=%.1f cv_dist=%.0f\n",
							isCarpool ? "lane-carpool" : (isHorn ? "horn-board" : "squad-ride"),
							userId, inVehicle, dismountReason, speed, rideIn.seatedSeconds, distFromOwnCv);
						v.hornRideAlong = false;
						v.squadRideAlong = false;
						v.laneCarpool = false;
						v.carpoolGoalValid = false;
						v.carpoolBestGoalDist = 1.0e9f;
						v.hornDriverUserId = -1;
						v.hornStationarySince = 0.0f;
						if (!isHorn)
							v.squadRideCooldownUntil = now + (isCarpool ?
								EmpiresHumanFeel::kLaneCarpoolCooldownSeconds :
								EmpiresHumanFeel::kSquadRideCooldownSeconds);
						v.vehicle = seat;
						v.vehicleIndex = inVehicle;
						v.passengerExit = true;
						v.nextAction = now;
						setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 3.0f);
					}
				}
				return true;
			}
			else
				return true;
		}
		// TODO 3.11 / 3.11a / 75: Squad ride-along & team-wide lane carpooling (0.5 s scan cadence,
		// independent of the 2 s buy throttle and active even when rcbot_empires_vehicles 0 so free
		// infantry can board passing human- or bot-driven multi-seat vehicles heading the same way).
		if (inVehicle < 0 && rcbot_empires_squad_ride_along.GetBool() && (team == 2 || team == 3) &&
			now >= v.nextRideScan && now >= v.cooldownUntil && now >= v.squadRideCooldownUntil &&
			!EmpiresIsEngibot(m_pEdict) &&
			!(client > 0 && EmpiresLawlietBlocksSideTasks(team, client)) &&
			!(client > 0 && EmpiresLawlietWantsApcBuy(team, client)))
		{
			v.nextRideScan = now + 0.5f;
			const bool busyForRide = commanderDutyBlocksSideTasks() || commanderVehicleEntryActive() ||
				m_buildAssign.stage > 0 || m_revive.target > 0 || m_heal.target != 0 ||
				m_useBuild.target != 0 || m_engRepairAction.buildingIndex > 0 ||
				empiresVehicleRepairClaimed() || m_deploy.stage > 0 ||
				m_turretBuild.refinery != 0 || m_turretBuild.building != 0 ||
				m_doorButton.button >= 0 || hasActiveHumanCommanderOrder() ||
				m_commanderMove.testActive || m_turretThreat.retreating ||
				m_hurtCover.coverScheduleActive || m_shaken.active ||
				(isEmpiresEngineerClass() && RepairRequestVehicle(team) != nullptr);
			const bool enemyVis = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) || hasEnemy();
			if (!busyForRide && !enemyVis)
			{
				int mySquad = 0;
				(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad);
				const char* mapName = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr;
				const bool isRainbowEarly = mapName != nullptr &&
					std::strstr(mapName, "rainbowroad") != nullptr && now < 150.0f;
				const Vector myPos = getOrigin();
				bool hasBotGoal = false;
				Vector botGoal(0, 0, 0);
				if (isEmpiresCommanderMoveActive() && !m_commanderMove.testActive &&
					EmpiresCommanderOrderIsOurs(team, client))
				{
					hasBotGoal = true;
					botGoal = m_commanderMove.target;
				}
				else if (m_capture.approachIssued)
				{
					hasBotGoal = true;
					botGoal = m_capture.approachOrigin;
				}
				else if (m_navGoal.active)
				{
					hasBotGoal = true;
					botGoal = m_navGoal.origin;
				}
				else if (const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team))
				{
					if (const EmpiresTeamDirector::Goal* dirGoal = EmpiresTeamDirector::GoalForRoam(*board, client))
					{
						hasBotGoal = true;
						botGoal = Vector(dirGoal->pos[0], dirGoal->pos[1], dirGoal->pos[2]);
					}
				}
				const float goalDist = hasBotGoal ? Dist2D(myPos, botGoal) : 1.0e9f;
				edict_t* bestRide = nullptr;
				int bestRideIdx = -1;
				int bestRideDriverUid = -1;
				int bestRideChassis = -1;
				float bestRideScore = 1.0e9f;
				float bestRideDist = 1.0e9f;
				bool bestRideIsCarpool = false;
				float bestRideDot = 0.0f;
				for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (!IsClass(e, "emp_vehicle") || EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) != team ||
						!EmpiresVehicleAlive(this, e))
						continue;
					const int ch = EmpiresVehicleReadInt(this, e, "m_iChassis", -1);
					const int totalSeats = EmpiresHumanFeel::ChassisTotalSeats(ch);
					if (totalSeats < 2)
						continue;
					int driver = -1;
					if (!readEmpiresEntityHandleProperty(e, "m_hPassengers", 0, driver) ||
						driver <= 0 || driver > gpGlobals->maxClients)
						continue;
					edict_t* drvEdict = engine->PEntityOfEntIndex(driver);
					if (drvEdict == nullptr || drvEdict->IsFree() || CClassInterface::getTeam(drvEdict) != team)
						continue;
					int drvSquad = 0;
					(void)readEmpiresEntityIntProperty(drvEdict, "m_iSquad", drvSquad);
					const bool sameSquad = mySquad > 0 && drvSquad == mySquad;
					const bool earlyJeep = isRainbowEarly && (ch == 0 || ch == 8);
					const Vector vehPos = CBotGlobals::entityOrigin(e);
					bool vehRetreating = false;
					bool vehInCombat = false;
					bool vehParkedFront = false;
					bool hasVehDir = false;
					float vehDirX = 0.0f, vehDirY = 0.0f;
					float vehGoalDist = 1.0e9f;
					Vector vel(0, 0, 0);
					CClassInterface::getVelocity(e, &vel);
					const float vSpeed = vel.Length2D();
					CBot* drvBotRaw = CBots::getBotPointer(drvEdict);
					if (drvBotRaw != nullptr)
					{
						CBotEmpires* drvBot = static_cast<CBotEmpires*>(drvBotRaw);
						if (drvBot->m_vehicle.retreating || drvBot->m_vehicle.commanderCV)
							continue;
						if (!drvBot->m_vehicle.exitChecked || now < drvBot->m_vehicle.exitUntil)
							continue;
						vehInCombat = drvBot->m_vehicle.target.get() != nullptr &&
							(now - drvBot->m_vehicle.fightSight) < 2.5f;
						const bool apcParked = IsApcChassis(ch) && drvBot->m_vehicle.supportKnown &&
							Dist2D(vehPos, drvBot->m_vehicle.supportSpot) < 450.0f;
						const bool tankParked = drvBot->m_vehicle.goalValid &&
							Dist2D(vehPos, drvBot->m_vehicle.goal) < 500.0f;
						if (apcParked)
							continue;
						vehParkedFront = tankParked;
						if (drvBot->m_vehicle.goalValid)
						{
							vehDirX = drvBot->m_vehicle.goal.x - vehPos.x;
							vehDirY = drvBot->m_vehicle.goal.y - vehPos.y;
							vehGoalDist = Dist2D(vehPos, drvBot->m_vehicle.goal);
							hasVehDir = vehGoalDist >= 100.0f;
						}
						else if (!drvBot->m_vehicle.route.empty())
						{
							const Vector& rEnd = drvBot->m_vehicle.route.back();
							vehDirX = rEnd.x - vehPos.x;
							vehDirY = rEnd.y - vehPos.y;
							vehGoalDist = Dist2D(vehPos, rEnd);
							hasVehDir = vehGoalDist >= 100.0f;
						}
						else if (vSpeed >= 60.0f)
						{
							vehDirX = vel.x;
							vehDirY = vel.y;
							vehGoalDist = 3000.0f;
							hasVehDir = true;
						}
					}
					else if (vSpeed >= 60.0f)
					{
						vehDirX = vel.x;
						vehDirY = vel.y;
						vehGoalDist = 3000.0f;
						hasVehDir = true;
					}
					int freeSeats = 0;
					for (int s = 1; s < totalSeats; ++s)
					{
						int occ = -1;
						if (readEmpiresEntityHandleProperty(e, "m_hPassengers", s, occ) && occ <= 0)
							++freeSeats;
					}
					for (int slot = 0; slot < RCBOT_MAXPLAYERS && freeSeats > 0; ++slot)
					{
						CBot* ob = CBots::getBot(slot);
						if (ob == nullptr || ob == this || !ob->inUse())
							continue;
						const EmpiresVehicleBrain& ov = static_cast<const CBotEmpires*>(ob)->m_vehicle;
						if ((ov.hornRideAlong || ov.squadRideAlong) && ov.vehicleIndex == i &&
							(ov.stage == EmpiresVehicleStage::APPROACH || ov.stage == EmpiresVehicleStage::ENTERING))
							--freeSeats;
					}
					if (freeSeats <= 0)
						continue;
					const float d = Dist2D(myPos, vehPos);
					EmpiresHumanFeel::SquadRideAlongInput sr;
					sr.enabled = true;
					sr.sameSquad = sameSquad;
					sr.rainbowroadEarlyJeep = earlyJeep;
					sr.chassis = ch;
					sr.driverPresent = true;
					sr.freeSeats = freeSeats;
					sr.dist2d = d;
					sr.vehicleSpeed = vSpeed;
					sr.botBusy = false;
					sr.enemyVisible = false;
					sr.hasGoal = hasBotGoal;
					sr.goalDist = goalDist;
					const bool squadOk = EmpiresHumanFeel::ShouldBoardSquadVehicle(sr);

					bool carpoolOk = false;
					float dirDot = -1.0f;
					if (!squadOk && hasBotGoal && hasVehDir)
					{
						bool dotValid = false;
						dirDot = EmpiresHumanFeel::ComputeDirectionDot2D(
							botGoal.x - myPos.x, botGoal.y - myPos.y, vehDirX, vehDirY, dotValid);
						EmpiresHumanFeel::LaneCarpoolInput lc;
						lc.enabled = true;
						lc.sameTeam = true;
						lc.chassis = ch;
						lc.driverPresent = true;
						lc.vehicleRetreating = vehRetreating;
						lc.vehicleInCombat = vehInCombat;
						lc.vehicleParkedFront = vehParkedFront;
						lc.freeSeats = freeSeats;
						lc.dist2d = d;
						lc.vehicleSpeed = vSpeed;
						lc.botBusy = false;
						lc.enemyVisible = false;
						lc.hasGoal = hasBotGoal;
						lc.goalDist = goalDist;
						lc.hasVehicleDir = dotValid;
						lc.directionDot = dirDot;
						lc.vehicleGoalDist = vehGoalDist;
						carpoolOk = EmpiresHumanFeel::ShouldBoardFriendlyLaneVehicle(lc);
					}
					if (!squadOk && !carpoolOk)
						continue;
					const float candScore = d - (squadOk ? 150.0f : 0.0f);
					if (candScore < bestRideScore)
					{
						bestRide = e;
						bestRideIdx = i;
						bestRideDriverUid = engine->GetPlayerUserId(drvEdict);
						bestRideChassis = ch;
						bestRideScore = candScore;
						bestRideDist = d;
						bestRideIsCarpool = !squadOk;
						bestRideDot = dirDot;
					}
				}
				if (bestRide != nullptr)
				{
					if (ctx.directorOrder)
						m_commanderMove.temporarilyPaused = true;
					takeEmpiresVehicleMovement(ctx.directorOrder);
					m_commanderMove.temporarilyPaused = false;
					v.vehicle = bestRide;
					v.vehicleIndex = bestRideIdx;
					v.squadRideAlong = true;
					v.laneCarpool = bestRideIsCarpool;
					v.carpoolGoal = botGoal;
					v.carpoolGoalValid = hasBotGoal;
					v.carpoolBestGoalDist = goalDist;
					v.hornRideAlong = false;
					v.hornDriverUserId = bestRideDriverUid;
					v.hornStationarySince = 0.0f;
					v.hornRouteGoal = Vector(0, 0, 0);
					v.billNye = false;
					v.passengerExit = false;
					setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, bestRideIsCarpool ? 8.0f : 14.0f);
					v.nextAction = now;
					requestEmpiresForwardSprint(bestRideIsCarpool ? 3.5f : 5.0f);
					if (bestRideIsCarpool)
						RCBOT_DIAG("[RCBOT2] lane-carpool assign userid=%d driver=%d veh=%d chassis=%d dist=%.0f goal_dist=%.0f dot=%.2f\n",
							userId, bestRideDriverUid, bestRideIdx, bestRideChassis, bestRideDist, goalDist, bestRideDot);
					else
						RCBOT_DIAG("[RCBOT2] squad-ride assign userid=%d driver=%d veh=%d chassis=%d squad=%d dist=%.0f\n",
							userId, bestRideDriverUid, bestRideIdx, bestRideChassis, mySquad, bestRideDist);
					return true;
				}
			}
		}
		if (now < v.nextDecision || now < v.cooldownUntil ||
			(!rcbot_empires_vehicles.GetBool() && !EmpiresIsEngibot(m_pEdict) && !isEmpiresEngineerClass()))
			return true;
		v.nextDecision = now + (isEmpiresEngineerClass() ? 0.5f : 2.0f * getEmpiresPersonalityWeights().vehicleBuyDelayScale);
		EmpiresRefreshVehicleQuarantineLive(now);
		const char* skip = nullptr;
		if (team != 2 && team != 3)
			skip = "team";
		else if (inVehicle >= 0)
		{
			// Driver of an own fighting vehicle without a running stage (run 20261112-182815:
			// spawned into another vehicle than expected, reset "vehicle-changed", then sat
			// idle with "skip in-vehicle"): take it over and drive, unless quarantined after
			// exit-blocked give-up (in which case retry exiting instead of looping DRIVING).
			edict_t* seat = engine->PEntityOfEntIndex(inVehicle);
			int driver = -1;
			if (m_buildAssign.stage == 0 && (client <= 0 || !EmpiresLawlietBlocksVehicleEntry(team, client)) &&
				seat != nullptr && IsClass(seat, "emp_vehicle") &&
				EmpiresVehicleReadInt(this, seat, "m_iTeamNum", -1) == team &&
				!IsCommanderChassis(EmpiresVehicleReadInt(this, seat, "m_iChassis", -1)) &&
				!IsArtilleryChassis(EmpiresVehicleReadInt(this, seat, "m_iChassis", -1)) &&
				EmpiresVehicleAlive(this, seat) &&
				readEmpiresEntityHandleProperty(seat, "m_hPassengers", 0, driver) &&
				driver == engine->IndexOfEdict(m_pEdict))
			{
				if (IsVehicleQuarantinedForAdoption(seat, inVehicle, userId, false, now))
				{
					v.vehicle = seat;
					v.vehicleIndex = inVehicle;
					v.nextAction = now;
					RCBOT_DIAG("[RCBOT2] vehicle quarantine-exit-retry userid=%d vehicle=%d\n", userId, inVehicle);
					setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 3.0f);
					return true;
				}
				v.vehicle = seat;
				v.vehicleIndex = inVehicle;
				v.billNye = isEmpiresBillNye();
				RCBOT_DIAG("[RCBOT2] vehicle adopt userid=%d vehicle=%d\n", userId, inVehicle);
				setEmpiresVehicleStage(EmpiresVehicleStage::DRIVING, 0.0f);
				return true;
			}
			// Passenger seat of an own vehicle, e.g. after spawning at an APC (TODO 5.23, run
			// 20261121-133146: engineer userid=8 sat in APC 574 for minutes with its build order,
			// origin vehicle-local (90 -60 -17)). A human gets out once the vehicle is slow or
			// has no driver; the commander in its CV is the driver and never reaches this.
			if (seat != nullptr && IsClass(seat, "emp_vehicle") &&
				EmpiresVehicleReadInt(this, seat, "m_iTeamNum", -1) == team &&
				EmpiresVehicleAlive(this, seat) &&
				readEmpiresEntityHandleProperty(seat, "m_hPassengers", 0, driver) &&
				driver != engine->IndexOfEdict(m_pEdict))
			{
				const Vector at = CBotGlobals::entityOrigin(seat);
				const bool sampled = v.passengerSeat == inVehicle && v.lastSampleTime > 0.0f && now > v.lastSampleTime;
				const float speed = sampled ? Dist2D(at, v.lastVehicleOrigin) / (now - v.lastSampleTime) : -1.0f;
				if (v.passengerSeat != inVehicle || v.passengerSince <= 0.0f)
					v.passengerSince = now;
				v.passengerSeat = inVehicle;
				v.lastVehicleOrigin = at;
				v.lastSampleTime = now;
				// A driver that never slows down would carry the passenger for minutes; the exit
				// works while moving, so get out after 10 s anyway.
				const bool seatedLong = now - v.passengerSince > 10.0f;
				const bool lawlietStay = client > 0 && EmpiresLawlietStayInVehicle(team, client, inVehicle);
				// TODO 30b (user 29.11.): passengers always get out when the vehicle is about to die - hull below 25 %
				// or 15 % of it lost within 2 s - also a Lawliet crew and at any speed (exit works up to 1760 u/s).
				bool dying = false;
				float hull = -1.0f, hullMax = -1.0f;
				if (rcbot_empires_passenger_bail.GetBool() && ReadVehicleHealth(seat, hull) && ReadVehicleMaxHealth(seat, hullMax) &&
					hullMax > 0.0f)
				{
					if (v.passengerHull < 0.0f || now - v.passengerHullAt > 2.0f || hull > v.passengerHull)
					{
						v.passengerHull = hull;
						v.passengerHullAt = now;
					}
					dying = hull < hullMax * 0.25f || v.passengerHull - hull >= hullMax * 0.15f;
				}
				if (dying)
					RCBOT_DIAG("[RCBOT2] vehicle passenger-bail userid=%d vehicle=%d hull=%.0f/%.0f lost2s=%.0f speed=%.0f\n",
						userId, inVehicle, hull, hullMax, v.passengerHull - hull, speed);
				if (dying || (!lawlietStay && (driver < 0 || (sampled && speed < 150.0f) || seatedLong)))
				{
					RCBOT_DIAG("[RCBOT2] vehicle passenger-exit userid=%d vehicle=%d driver=%d speed=%.0f seated=%.0f at=(%.0f %.0f %.0f)\n",
						userId, inVehicle, driver, speed, now - v.passengerSince, at.x, at.y, at.z);
					v.vehicle = seat;
					v.vehicleIndex = inVehicle;
					v.passengerExit = true;
					v.nextAction = now;
					setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 3.0f);
					return true;
				}
			}
			skip = "in-vehicle";
		}
		// Wave 6: Human Commander / SL Guard order on an empty friendly combat vehicle ->
		// accept vocally ("Roger that!"), enter as driver, and preserve its custom loadout.
		if (skip == nullptr && rcbot_empires_guard_drive_empty_tank.GetBool() && !EmpiresIsEngibot(m_pEdict) &&
			!commanderDutyBlocksSideTasks() && m_buildAssign.stage == 0)
		{
			int hOrderType = 0, hOrderEnt = 0;
			if (hasActiveHumanCommanderOrder(&hOrderType, &hOrderEnt) &&
				hOrderType == EmpiresPriority::kOrderGuard &&
				hOrderEnt > 0 && hOrderEnt < gpGlobals->maxEntities)
			{
				edict_t* guardVeh = engine->PEntityOfEntIndex(hOrderEnt);
				const int gChassis = guardVeh != nullptr ? EmpiresVehicleReadInt(this, guardVeh, "m_iChassis", -1) : -1;
				int gDriver = -1;
				if (guardVeh != nullptr && !guardVeh->IsFree() && IsClass(guardVeh, "emp_vehicle") &&
					EmpiresVehicleReadInt(this, guardVeh, "m_iTeamNum", -1) == team &&
					!IsCommanderChassis(gChassis) && !IsArtilleryChassis(gChassis) &&
					EmpiresVehicleAlive(this, guardVeh) &&
					!EmpiresVehicleHandoverIgnored(hOrderEnt, now) &&
					!IsVehicleQuarantinedForAdoption(guardVeh, hOrderEnt, userId, false, now) &&
					readEmpiresEntityHandleProperty(guardVeh, "m_hPassengers", 0, gDriver) && gDriver < 0)
				{
					float gHull = 1.0f, gMaxHull = 1.0f;
					const bool engNeedsHeavyRepair = isEmpiresEngineerClass() &&
						ReadVehicleHealth(guardVeh, gHull) && ReadVehicleMaxHealth(guardVeh, gMaxHull) &&
						gMaxHull > 0.0f && gHull < gMaxHull * 0.85f;
					if (!engNeedsHeavyRepair)
					{
						bool claimed = false;
						for (int slot = 0; slot < RCBOT_MAXPLAYERS && !claimed; ++slot)
						{
							CBot* ob = CBots::getBot(slot);
							if (ob != nullptr && ob != this && ob->inUse())
								claimed = static_cast<const CBotEmpires*>(ob)->m_vehicle.vehicleIndex == hOrderEnt;
						}
						if (!claimed)
						{
							v.vehicle = guardVeh;
							v.vehicleIndex = hOrderEnt;
							v.preserveCustomLoadout = true;
							v.billNye = false;
							if (helpers != nullptr && v.guardDriveAckVeh != hOrderEnt)
							{
								v.guardDriveAckVeh = hOrderEnt;
								helpers->ClientCommand(m_pEdict, "emp_menu_command 36 base\n");
							}
							RCBOT_DIAG("[RCBOT2] guard-vehicle-drive userid=%d veh=%d chassis=%d\n",
								userId, hOrderEnt, gChassis);
							setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, 45.0f);
							return true;
						}
					}
				}
			}
		}
		const EmpiresTeamEconomy::VehicleMapMode mapMode = DetectEmpiresVehicleMapMode(this, team);
		const bool arenaAllVehicles = (mapMode == EmpiresTeamEconomy::VehicleMapMode::COMMANDERLESS_VEHICLE_ARENA);
		if (skip == nullptr && isEmpiresEngineerClass() && !(client > 0 && EmpiresLawlietWantsApcBuy(team, client)))
		{
			if (!arenaAllVehicles)
				skip = "engineer";
			if (!(client > 0 && EmpiresLawlietBlocksSideTasks(team, client)) && !commanderDutyBlocksSideTasks())
			{
				edict_t* hurt = empiresRepairCallAllowed(RepairRequestVehicle(team)) ? RepairRequestVehicle(team) : nullptr;
				RepairRequest& r = s_repairRequest[team];
				// Commander Guard order on a friendly vehicle or Command Vehicle: repair it whenever
				// hull or armor is damaged (normal engineers and EngiBots alike).
				const int guardTarget = readEmpiresGuardTargetIndex();
				if (guardTarget > 0 && guardTarget < gpGlobals->maxEntities)
				{
					edict_t* guardVeh = engine->PEntityOfEntIndex(guardTarget);
					if (guardVeh != nullptr && !guardVeh->IsFree() && IsRepairableVehicleClass(guardVeh) &&
						EmpiresVehicleReadInt(this, guardVeh, "m_iTeamNum", -1) == team)
					{
						int side = -1;
						bool armorDamaged = false;
						if (VehicleNeedsBaseRepair(this, guardVeh, 120.0f, side, armorDamaged, false, true, false))
						{
							const bool canClaim = r.vehicle <= 0 || now > r.until || r.vehicle == guardTarget ||
								(r.engineerUserId != userId && now > r.claimUntil) || !r.human;
							if (canClaim)
							{
								const bool fresh = r.vehicle != guardTarget;
								if (fresh)
								{
									r = RepairRequest();
									r.vehicle = guardTarget;
									r.driverUserId = -1;
								}
								r.origin = CBotGlobals::entityOrigin(guardVeh);
								r.until = (std::max)(r.until, now + 20.0f);
								r.side = side;
								r.armorDamaged = armorDamaged;
								r.baseScan = true;
								r.human = true;
								r.guardOrder = true;
								hurt = guardVeh;
								if (fresh)
									RCBOT_DIAG("[RCBOT2] guard-vehicle-repair userid=%d veh=%d class=%s dist=%.0f side=%d armor=%d\n",
										userId, guardTarget, guardVeh->GetClassName(), Dist2D(getOrigin(), r.origin), side,
										armorDamaged ? 1 : 0);
							}
						}
					}
				}
				// EngiBots also repair damaged own vehicles in the base / on a repair pad without a
				// bot repair call (e.g. human-driven or parked vehicles, TODO 7.1).
				// Wave 3 (Task 6): never override an explicit human commander order or Move anchor.
				if (hurt == nullptr && RepairRequestVehicle(team) == nullptr && EmpiresIsEngibot(m_pEdict) &&
					!hasActiveHumanCommanderOrder() && !hasActiveEmpiresMoveAnchor())
				{
					int side = -1;
					bool armorDamaged = false;
					if (edict_t* baseVeh = FindBaseVehicleForEngibotRepair(this, team, side, armorDamaged); baseVeh != nullptr)
					{
						r = RepairRequest();
						r.vehicle = engine->IndexOfEdict(baseVeh);
						r.driverUserId = -1;
						r.origin = CBotGlobals::entityOrigin(baseVeh);
						r.until = now + 20.0f;
						r.side = side;
						r.armorDamaged = armorDamaged;
						r.baseScan = true;
						hurt = baseVeh;
						RCBOT_DIAG("[RCBOT2] engibot vehicle-repair-scan userid=%d veh=%d dist=%.0f side=%d armor=%d\n",
							userId, r.vehicle, Dist2D(getOrigin(), r.origin), side, armorDamaged ? 1 : 0);
					}
				}
				if (hurt != nullptr && (m_buildAssign.stage == 0 || r.human) &&
					(r.engineerUserId == userId || now > r.claimUntil) &&
					(NearestOnVehicle(hurt, getEyePosition()) - getEyePosition()).Length2D() < 220.0f)
				{
					r.engineerUserId = userId;
					r.claimUntil = now + 10.0f;
					v.assistVehicle = hurt;
					v.vehicleIndex = engine->IndexOfEdict(hurt);
					setEmpiresVehicleStage(EmpiresVehicleStage::REPAIR_ASSIST, 60.0f);
					return true;
				}
				// Further away: interrupt whatever schedule runs (goal-roam does
				// not return to getTasks for minutes, run 214021) and walk there.
				if (hurt != nullptr && (m_buildAssign.stage == 0 || r.human) && handleEmpiresVehicleRepairRequest())
					return true;
			}
		}
		if (skip != nullptr)
		{
			if (now >= v.nextLog)
			{
				v.nextLog = now + 20.0f;
				RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=%s vehicle=%d\n", userId, skip, inVehicle);
			}
			return true;
		}
		if (client > 0 && EmpiresLawlietBlocksVehicleEntry(team, client))
			return true;

		const bool billNye = isEmpiresBillNye();
		// Do not hijack a bot currently walking to open a map door/gate button
		// (as_escort: vehicle goto-factory fought over navigation for 90 s).
		if (m_doorButton.button >= 0)
			return true;
		const bool lawlietBuyer = client > 0 && EmpiresLawlietWantsApcBuy(team, client);
		const bool debugBuy = rcbot_empires_vehicle_debug_buy.GetBool() && DebugBuildVehicles();
		TeamVehicleSaturation sat;
		if (!billNye && !lawlietBuyer)
		{
			int botDrivers = 0;
			int teamBots = 1;
			for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
			{
				CBot* bot = CBots::getBot(slot);
				if (bot == nullptr || bot == this || !bot->inUse() || bot->getEdict() == nullptr ||
					CClassInterface::getTeam(bot->getEdict()) != team)
					continue;
				const CBotEmpires* other = static_cast<const CBotEmpires*>(bot);
				++teamBots;
				if (other->m_vehicle.stage != EmpiresVehicleStage::NONE && !other->m_vehicle.billNye)
					++botDrivers;
			}
			// Wave 4b: Real team saturation including living human-driven combat vehicles (excl. CV),
			// ~30% default cap with >= 50% infantry floor, +1/+2 wealth bonus at 1800/2800 res, and
			// 1 Spawn-APC priority allowance.
			float teamPool = -1.0f;
			EmpiresTeamResources(team, teamPool);
			sat = ScanTeamVehicleSaturation(this, team, teamBots);
			const int configuredLimit = rcbot_empires_vehicle_drivers.GetInt();
			if (debugBuy && configuredLimit < 0)
			{
				const int debugLimit = (std::max)(2, EmpiresTeamEconomy::VehicleDriverLimit(sat.totalPlayers, configuredLimit, teamPool, arenaAllVehicles));
				if (botDrivers + sat.humanDrivers >= debugLimit)
					return true;
			}
			else if (!EmpiresTeamEconomy::CanAddVehicleDriver(
					sat.totalPlayers, botDrivers, sat.humanDrivers, configuredLimit, teamPool, sat.needFirstApc, arenaAllVehicles))
				return true;
		}
		if (rcbot_empires_vehicle_debug_team.GetInt() > 0 && team != rcbot_empires_vehicle_debug_team.GetInt())
			return true;

		// An empty own vehicle close by is used before buying a new one:
		// (A) blocking our own VF bay (3.17): adopt after 5 s if no human is right there;
		// (B) parked at the own base (3.10e): adopt after 30 s;
		// (C) abandoned by another bot in the field (3.26 3b): another bot tries once after 10 s.
		constexpr float kBaseRadius = 1500.0f;
		constexpr float kEmptyFor = 30.0f;
		constexpr float kBayEmptyFor = 5.0f;
		constexpr float kAbandonedEmptyFor = 10.0f;
		edict_t* ownFactory = nullptr;
		Vector ownFactoryOrigin;
		int ownFactoryTeam = -1;
		if (!billNye)
			findEmpiresVehicleFactory(team, ownFactory, ownFactoryOrigin, ownFactoryTeam);
		std::vector<Vector> basePoints;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !billNye; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const bool building = std::strncmp(e->GetClassName(), "emp_building_", 13) == 0;
			if ((building || (IsClass(e, "emp_vehicle") && IsCommanderChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1)))) &&
				EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) == team)
				basePoints.push_back(CBotGlobals::entityOrigin(e));
		}
		edict_t* best = nullptr;
		const char* bestAdoptReason = nullptr;
		float bestEmptyFor = 0.0f;
		float bestDistance = billNye ? 0.0f : 2500.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !billNye; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (!IsClass(e, "emp_vehicle") || EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) != team ||
				IsCommanderChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1)) ||
				IsArtilleryChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1)) ||
				EmpiresVehicleHandoverIgnored(i, now) || !EmpiresVehicleAlive(this, e))
				continue;
			const int ch = EmpiresVehicleReadInt(this, e, "m_iChassis", -1);
			if (lawlietBuyer && ch != 1 && ch != 9)
				continue;
			int driver = -1;
			if (!readEmpiresEntityHandleProperty(e, "m_hPassengers", 0, driver))
				continue;
			const float emptyFor = UpdateVehicleEmptyTime(e, i, driver, now);
			const Vector at = CBotGlobals::entityOrigin(e);
			float baseDistance = 1.0e9f;
			for (const Vector& p : basePoints)
				baseDistance = (std::min)(baseDistance, (p - at).Length2D());
			const bool inOwnBay = ownFactory != nullptr && IsNearFactoryBay(ownFactory, at);
			// Etappe B2 (V3): Team-wide quarantine after give-up blocks adopt-abandoned AND
			// baseEligible (< 1500 HU near buildings) so bots never walk across the map into
			// a wedged tank (only own VF bay allows a single clearing attempt by another bot).
			if (IsVehicleQuarantinedForAdoption(e, i, userId, inOwnBay, now))
				continue;
			const BotAbandonRecord& rec = g_botAbandon[i];
			const bool botAbandoned = rec.serial == e->m_NetworkSerialNumber && rec.abandonedAt > 0.0f &&
				(now - rec.abandonedAt) < 180.0f && rec.abandonCount == 1;
			const bool wedged = rec.serial == e->m_NetworkSerialNumber && rec.abandonCount >= 2;
			const bool bayEligible = inOwnBay && emptyFor >= kBayEmptyFor &&
				!HasNearbyHumanPlayer(team, at, 250.0f);
			// The factory is itself a base point. A bay vehicle must still pass the nearby-human check.
			const bool baseEligible = !inOwnBay && !wedged && baseDistance < kBaseRadius && emptyFor >= kEmptyFor;
			const bool abandonedEligible = botAbandoned && rec.lastDriverUserId != userId &&
				emptyFor >= kAbandonedEmptyFor && !HasNearbyHumanPlayer(team, at, 400.0f);
			if (driver >= 0 || (!bayEligible && !baseEligible && !abandonedEligible))
			{
				if (now >= v.nextEmptyLog)
				{
					v.nextEmptyLog = now + 10.0f;
					RCBOT_DIAG("[RCBOT2] vehicle empty-skip userid=%d vehicle=%d driver=%d empty_for=%.0f base_dist=%.0f dist=%.0f\n", userId,
						i, driver, emptyFor, baseDistance, distanceFrom(at));
				}
				continue;
			}
			// Another bot may already be walking to it; this bot's own abandon cooldown still applies
			// except when clearing a blocked factory bay.
			bool claimed = !bayEligible && (v.abandonedVehicle == i && now < v.abandonedUntil);
			for (int slot = 0; slot < RCBOT_MAXPLAYERS && !claimed; ++slot)
			{
				CBot* bot = CBots::getBot(slot);
				if (bot == nullptr || bot == this || !bot->inUse())
					continue;
				const EmpiresVehicleBrain& other = static_cast<const CBotEmpires*>(bot)->m_vehicle;
				claimed = (other.vehicleIndex == i);
			}
			const float distance = distanceFrom(at);
			if (!claimed && distance < bestDistance)
			{
				bestDistance = distance;
				best = e;
				bestEmptyFor = emptyFor;
				bestAdoptReason = bayEligible ? "adopt-bay-blocker" :
					(abandonedEligible && !baseEligible ? "adopt-abandoned" : nullptr);
			}
		}

		if (now >= v.nextEmptyLog)
			v.nextEmptyLog = now + 10.0f;
		v.billNye = billNye;
		if (best != nullptr)
		{
			v.vehicle = best;
			v.vehicleIndex = engine->IndexOfEdict(best);
			if (bestAdoptReason != nullptr)
				RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle userid=%d stage=1 reason=%s veh=%d empty_for=%.0f dist=%.0f\n",
					userId, bestAdoptReason, v.vehicleIndex, bestEmptyFor, bestDistance);
			setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, 40.0f);
			return true;
		}

		edict_t* factory = nullptr;
		Vector factoryOrigin;
		int factoryTeam = -1;
		const bool hasFactory = !debugBuy && findEmpiresVehicleFactory(team, factory, factoryOrigin, factoryTeam);
		if (hasFactory)
			EmpiresTeamDirectorNotifyFactoryReady(team);
		// Infantry opening: no purchase in the first rcbot_empires_vehicle_vf_grace seconds after the
		// team's first finished factory, unless an enemy vehicle is known (team director) or on a
		// commanderless VF vehicle arena (TODO 56).
		if (!arenaAllVehicles)
		{
			if (const float graceLeft = EmpiresTeamDirectorVehicleGraceLeft(team); graceLeft > 0.0f)
			{
				if (now >= v.nextLog)
				{
					v.nextLog = now + 20.0f;
					RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=vf-grace left=%.0f\n", userId, graceLeft);
				}
				return true;
			}
		}
		if (hasFactory)
		{
			// TODO 3.11a / Etappe A1 (3/4): Early opening squad jeep is coordinated through a
			// central per-team reservation (max 1 active claimant with short TTL, invalidated as
			// soon as any jeep exists or is bought) rather than a sticky per-bot flag.
			const char* mapName = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr;
			const bool openingJeepWindow = !lawlietBuyer && !billNye && rcbot_empires_squad_ride_along.GetBool() &&
				mapName != nullptr && std::strstr(mapName, "rainbowroad") != nullptr &&
				now < 120.0f && team >= 0 && team < 4 && s_teamVehiclesBought[team] < 2;
			const bool teamHasJeep = openingJeepWindow ? TeamHasLivingJeep(this, team) : false;
			EmpiresTeamEconomy::TeamState& money = EmpiresTeamEconomy::Team(team);
			if (teamHasJeep)
				EmpiresTeamEconomy::InvalidateOpeningJeepIfFulfilled(money, true);
			const bool openingJeepCandidate = openingJeepWindow &&
				EmpiresTeamEconomy::CanClaimOpeningJeep(money, userId, now, openingJeepWindow, teamHasJeep);
			// TODO 5.5a: a purchase the buyer's wages do not cover comes from the team pool;
			// leave the Commander's reserve for its next building/research in it.
			float pool = -1.0f;
			EmpiresTeamResources(team, pool);
			const float wages = EmpiresPlayerWages(m_pEdict);
			const float reserve = arenaAllVehicles ? 0.0f : EmpiresTeamEconomy::ActiveReserve(money, gpGlobals->curtime);
			if (!lawlietBuyer && !arenaAllVehicles && !EmpiresTeamEconomy::PurchaseAllowed(wages, pool, money.vehicleCost, reserve))
			{
				EmpiresTeamDirectorVehicleBuyWait(team, false, true);
				if (now >= v.nextLog)
				{
					v.nextLog = now + 20.0f;
					RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=team-reserve wages=%.0f pool=%.0f cost=%.0f reserve=%.0f\n",
						userId, wages, pool, money.vehicleCost, reserve);
				}
				return true;
			}
			const bool baseAlert = EmpiresTeamDirectorBaseAlertActive(team);
			const EmpiresVehicleLoadout::VehicleResourceTierDecision tierEval =
				EmpiresVehicleLoadout::EvaluateVehicleResourceTiers(
					pool, wages, money.vehicleCost, reserve,
					arenaAllVehicles ? 0.0f : rcbot_empires_vehicle_min_res.GetFloat(),
					arenaAllVehicles ? 0.0f : rcbot_empires_vehicle_heavy_min_res.GetFloat(),
					sat.humanCommander, baseAlert, sat.needFirstApc,
					team >= 0 && team < 4 && s_teamVehiclesBought[team] <= 0);
			if (!lawlietBuyer && !v.billNye && !openingJeepCandidate && !arenaAllVehicles &&
				!tierEval.allowCombatTank && !tierEval.apcOnlyException)
			{
				EmpiresTeamDirectorVehicleBuyWait(team, false, true);
				if (now >= v.nextLog)
				{
					v.nextLog = now + 20.0f;
					RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=min-res pool=%.0f min=%.0f human_cmd=%d\n",
						userId, pool, tierEval.effectiveMinRes, sat.humanCommander ? 1 : 0);
				}
				return true;
			}
			// Wave 3 (Task 4) + Wave 4b deadlock guard: When Medium or Heavy tank is researched and
			// funds are moderately close, save briefly instead of immediately buying a Light/AFV
			// (disabled during base alert OR when Medium/Heavy are locked by heavy_min_res).
			if (!lawlietBuyer && !v.billNye && !openingJeepCandidate && !arenaAllVehicles && rcbot_empires_vehicle_save_tier.GetBool() && pool >= 0.0f)
			{
				static float s_tierSaveSince[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
				bool researchDone[EmpiresCommanderEconomy::kResearchItemCount] = {};
				const bool haveResearch = EmpiresReadTeamResearch(team, researchDone);
				const float budgetNow = (std::max)(0.0f, wages) + (std::max)(0.0f, pool - reserve);
				const EmpiresVehicleLoadout::TierSaveDecision saveDec =
					EmpiresVehicleLoadout::EvaluateTierSave(team == 2, haveResearch ? researchDone : nullptr,
						budgetNow, baseAlert, true, false, sat.needFirstApc, tierEval.allowHeavyOrMedium);
				if (saveDec.defer)
				{
					if (s_tierSaveSince[team] < 0.0f || now < s_tierSaveSince[team] || now - s_tierSaveSince[team] > 120.0f)
						s_tierSaveSince[team] = now;
					if (now - s_tierSaveSince[team] < 45.0f)
					{
						EmpiresTeamDirectorVehicleBuyWait(team, false, true);
						if (now >= v.nextLog)
						{
							v.nextLog = now + 15.0f;
							RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=save-tier target=%s budget=%.0f need=%d shortfall=%d waited=%.0f\n",
								userId, EmpiresVehicleLoadout::ChassisTypeName(saveDec.targetChassis),
								budgetNow, saveDec.targetCost, saveDec.shortfall, now - s_tierSaveSince[team]);
						}
						return true;
					}
				}
				else
					s_tierSaveSince[team] = -1.0f;
			}
			const float lawlietApcMinCost = team == 2 ? 324.0f : 364.0f;
			if (lawlietBuyer && pool >= 0.0f && wages + pool < lawlietApcMinCost)
			{
				if (now >= v.nextLog)
				{
					v.nextLog = now + 20.0f;
					RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=lawliet-funds wages=%.0f pool=%.0f need=%.0f\n",
						userId, wages, pool, lawlietApcMinCost);
				}
				return true;
			}
			// Etappe A1 (2/4): Single-source-of-truth live buyer eligibility contract used BOTH for
			// own purchase admission AND for teammate filtering in DeferToRicherBuyer, so a richer
			// frontline bot far from the VF or in combat never blocks an eligible buyer at the VF.
			const float realNow = engine->Time();
			const int enemyTeamCheck = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
			const bool explicitTestForcing = debugBuy ||
				rcbot_empires_vehicle_debug_team.GetInt() > 0 ||
				rcbot_empires_commander_first.GetInt() == 5;
			const int boughtCount = (team >= 0 && team < 4) ? s_teamVehiclesBought[team] : 0;
			const bool bypassBuyRollCooldown = sat.needFirstApc || explicitTestForcing || boughtCount <= 0;

			struct TeamBuyerSnap
			{
				CBotEmpires* bot = nullptr;
				bool freeForBuy = false;
				float vfDist = -1.0f;
				bool quickEnemyCombat = false;
			};
			TeamBuyerSnap teamSnaps[RCBOT_MAXPLAYERS];
			int teamSnapCount = 0;
			int selfSnapIndex = -1;
			bool anotherBuyerActive = false;

			auto evalFreeForBuy = [&](CBotEmpires* b) -> bool {
				if (b == nullptr || b->getEdict() == nullptr || !b->isAlive())
					return false;
				const int bClient = engine->IndexOfEdict(b->getEdict());
				const bool onBuyRollCd = !bypassBuyRollCooldown && !b->m_vehicle.billNye &&
					!(b == this && openingJeepCandidate) &&
					now < b->m_vehicle.buyRollCooldownUntil;
				if (b->m_vehicle.stage != EmpiresVehicleStage::NONE ||
					now < b->m_vehicle.cooldownUntil ||
					onBuyRollCd ||
					b->m_vehicle.nextDecision < now - 1.0f ||
					b->commanderDutyBlocksSideTasks() ||
					b->isEmpiresEngineerClass() ||
					b->hasActiveHumanCommanderOrder() ||
					b->m_doorButton.button >= 0 ||
					(bClient > 0 && EmpiresLawlietBlocksVehicleEntry(team, bClient)) ||
					EmpiresVehiclePlayerVehicle(b, b->getEdict()) >= 0)
					return false;
				return true;
			};
			auto evalQuickEnemyCombat = [&](const CBotEmpires* b) -> bool {
				const float lastCombat = (std::max)(b->m_fLastHurtTime, b->m_fLastSeeEnemy);
				return b->hasSomeConditions(CONDITION_SEE_CUR_ENEMY) ||
					(lastCombat > 0.0f && realNow - lastCombat < EmpiresTeamDirector::kKillSpawnNoCombat);
			};
			auto evalEnemyWorldLos = [&](CBotEmpires* b) -> bool {
				if (enginetrace == nullptr)
					return false;
				const Vector eye = b->getEyePosition();
				for (int ei = 1; ei <= gpGlobals->maxClients; ++ei)
				{
					edict_t* ep = engine->PEntityOfEntIndex(ei);
					if (ep == nullptr || ep->IsFree() || CClassInterface::getTeam(ep) != enemyTeamCheck ||
						!CBotGlobals::entityIsAlive(ep))
						continue;
					const Vector enemyEye = CBotGlobals::entityOrigin(ep) + Vector(0.0f, 0.0f, 56.0f);
					if ((enemyEye - eye).Length2D() > 2600.0f)
						continue;
					CTraceFilterWorldOnly filter;
					trace_t hit;
					Ray_t ray;
					ray.Init(eye, enemyEye);
					enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &filter, &hit);
					if (!hit.startsolid && hit.fraction >= 0.98f)
						return true;
				}
				return false;
			};

			for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
			{
				CBot* bot = CBots::getBot(slot);
				if (bot == nullptr || !bot->inUse() || bot->getEdict() == nullptr ||
					!bot->isAlive() || CClassInterface::getTeam(bot->getEdict()) != team)
					continue;
				CBotEmpires* member = static_cast<CBotEmpires*>(bot);
				if (member != this &&
					(member->m_vehicle.stage == EmpiresVehicleStage::GOTO_FACTORY ||
					 member->m_vehicle.stage == EmpiresVehicleStage::BUYING ||
					 member->m_vehicle.stage == EmpiresVehicleStage::WAIT_SPAWN))
				{
					anotherBuyerActive = true;
				}
				if (teamSnapCount < RCBOT_MAXPLAYERS)
				{
					if (member == this)
						selfSnapIndex = teamSnapCount;
					TeamBuyerSnap& s = teamSnaps[teamSnapCount++];
					s.bot = member;
					s.freeForBuy = evalFreeForBuy(member);
					s.vfDist = Dist2D(member->getOrigin(), factoryOrigin);
					s.quickEnemyCombat = evalQuickEnemyCombat(member);
				}
			}

			const float buyWait = anotherBuyerActive
				? EmpiresTeamDirectorVehicleBuyWait(team, false, true)
				: EmpiresTeamDirectorVehicleBuyWait(team, true, false);

			auto buildBuyerCandidate = [&](const TeamBuyerSnap& s) -> EmpiresTeamEconomy::LiveVehicleBuyerCandidate {
				EmpiresTeamEconomy::LiveVehicleBuyerCandidate c;
				c.alive = s.bot != nullptr && s.bot->isAlive();
				c.freeForBuy = s.freeForBuy;
				c.vfDist = s.vfDist;
				c.buyReadyWaitSeconds = buyWait;
				c.wages = s.bot != nullptr ? EmpiresPlayerWages(s.bot->getEdict()) : -1.0f;

				bool closerFree = false;
				if (s.vfDist >= EmpiresTeamDirector::kLiveVehicleBuyMaxBaseDist)
				{
					for (int i = 0; i < teamSnapCount; ++i)
					{
						if (teamSnaps[i].bot == s.bot || !teamSnaps[i].freeForBuy || teamSnaps[i].quickEnemyCombat)
							continue;
						if (teamSnaps[i].vfDist + 250.0f < s.vfDist)
						{
							closerFree = true;
							break;
						}
					}
				}
				c.anotherBuyerOrCloserFree = anotherBuyerActive || closerFree;
				c.enemyInSightOrCombat = s.quickEnemyCombat;
				if (!c.enemyInSightOrCombat && EmpiresTeamEconomy::IsLiveVehicleBuyerEligible(c))
					c.enemyInSightOrCombat = evalEnemyWorldLos(s.bot);
				return c;
			};

			if (!lawlietBuyer && !arenaAllVehicles)
			{
				TeamBuyerSnap selfSnap;
				if (selfSnapIndex >= 0)
				{
					selfSnap = teamSnaps[selfSnapIndex];
				}
				else
				{
					selfSnap.bot = this;
					selfSnap.freeForBuy = evalFreeForBuy(this);
					selfSnap.vfDist = Dist2D(getOrigin(), factoryOrigin);
					selfSnap.quickEnemyCombat = evalQuickEnemyCombat(this);
				}
				const EmpiresTeamEconomy::LiveVehicleBuyerCandidate selfCand = buildBuyerCandidate(selfSnap);
				if (!EmpiresTeamEconomy::IsLiveVehicleBuyerEligible(selfCand))
				{
					if (selfCand.freeForBuy && now >= v.nextLog)
					{
						v.nextLog = now + 20.0f;
						RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=%s vf_dist=%.0f buy_wait=%.0f\n",
							userId, selfCand.enemyInSightOrCombat ? "enemy-sight" : "far-from-base",
							selfCand.vfDist, buyWait);
					}
					return true;
				}

				EmpiresTeamEconomy::LiveVehicleBuyerCandidate teammateCands[RCBOT_MAXPLAYERS];
				int teammateUserIds[RCBOT_MAXPLAYERS];
				int teammateCount = 0;
				for (int i = 0; i < teamSnapCount; ++i)
				{
					if (teamSnaps[i].bot == this)
						continue;
					teammateCands[teammateCount] = buildBuyerCandidate(teamSnaps[i]);
					teammateUserIds[teammateCount] = engine->GetPlayerUserId(teamSnaps[i].bot->getEdict());
					++teammateCount;
				}
				if (v.deferredSince <= 0.0f || now - v.deferredSince > 60.0f) // stale wait from an earlier try
					v.deferredSince = now;
				int richestIdx = -1;
				float richestWages = -1.0f;
				if (EmpiresTeamEconomy::ShouldDeferToRicherEligibleBuyer(
						selfCand, teammateCands, teammateCount,
						money.vehicleCost, now - v.deferredSince, 30.0f,
						&richestIdx, &richestWages))
				{
					const int richestUser = richestIdx >= 0 ? teammateUserIds[richestIdx] : -1;
					if (now >= v.nextLog)
					{
						v.nextLog = now + 20.0f;
						RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=richer-buyer wages=%.0f other=%d other_wages=%.0f\n",
							userId, wages, richestUser, richestWages);
					}
					return true;
				}
				if (selfCand.vfDist >= EmpiresTeamDirector::kLiveVehicleBuyMaxBaseDist)
					RCBOT_DIAG("[RCBOT2] vehicle far-buyer-fallback userid=%d team=%d vf_dist=%.0f waited=%.1fs\n",
						userId, team, selfCand.vfDist, buyWait);
			}
			// Wave 4b: Weighted per-bot purchase decision by personality & team pool, with 45-60 s
			// skip_infantry cooldown (bypassed for 1st Spawn-APC, explicit test forcing, 0 bought, or VF arena).
			if (!lawlietBuyer && !v.billNye && !openingJeepCandidate && !arenaAllVehicles)
			{
				const EmpiresHumanFeel::Personality personality = getEmpiresPersonality();
				const EmpiresHumanFeel::VehicleBuyRollResult rollRes = EmpiresHumanFeel::EvaluateVehicleBuyRoll(
					now, v.buyRollCooldownUntil, personality,
					rcbot_empires_vehicle_buy_weight.GetFloat(), pool,
					sat.needFirstApc, explicitTestForcing, boughtCount,
					randomFloat(0.0f, 1.0f), randomFloat(0.0f, 1.0f),
					rcbot_empires_personalities.GetBool());
				if (!rollRes.allowed)
				{
					if (rollRes.rolledSkip)
					{
						v.buyRollCooldownUntil = rollRes.nextCooldownUntil;
						RCBOT_DIAG("[RCBOT2] vehicle buy-roll userid=%d personality=%s chance=%.2f pool=%.0f result=skip_infantry cooldown=%.0f\n",
							userId, EmpiresHumanFeel::PersonalityName(personality), rollRes.chance, pool,
							rollRes.nextCooldownUntil - now);
					}
					return true;
				}
			}
			if (arenaAllVehicles && !lawlietBuyer && !v.billNye)
			{
				int flagEnt = -1;
				float flagDist = 1.0e9f;
				const CBotMod* mod = CBotGlobals::getCurrentMod();
				if (mod != nullptr && mod->getBotType() == BOTTYPE_EMPIRES)
				{
					for (const CEmpiresMod::CapturePointObservation& pt : static_cast<const CEmpiresMod*>(mod)->getCapturePoints())
					{
						const bool open = pt.originKnown && !(pt.teamOwnerKnown && pt.teamOwner == team) && (team == EMP_TEAM_NF ?
							(pt.nfCappableKnown && pt.nfCappable != 0) : (pt.beCappableKnown && pt.beCappable != 0));
						const float d = open ? Dist2D(getOrigin(), pt.origin) : 1.0e9f;
						if (d < flagDist)
						{
							flagDist = d;
							flagEnt = pt.entityIndex;
						}
					}
				}
				const float factoryDist = Dist2D(getOrigin(), factoryOrigin);
				if (v.flagCap.footFirst.Update(flagEnt, flagDist, factoryDist, now))
				{
					if (now >= v.nextLog)
					{
						v.nextLog = now + 20.0f;
						RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=flag-on-foot-first flag=%d dist=%.0f vf_dist=%.0f\n",
							userId, flagEnt, flagDist, factoryDist);
					}
					return true;
				}
			}
			if (!EmpiresHeavyBudgetCanStart(false))
			{
				v.nextDecision = now; // retry next server tick (+15 ms) without burning buy decision
				return true;
			}
			if (openingJeepCandidate &&
				EmpiresTeamEconomy::TryClaimOpeningJeep(money, userId, now, openingJeepWindow, teamHasJeep))
			{
				RCBOT_DIAG("[RCBOT2] squad-ride rainbowroad-early-jeep userid=%d team=%d\n", userId, team);
			}
			EmpiresTeamDirectorVehicleBuyWait(team, false, true);
			v.deferredSince = 0.0f;
			v.factory = factory;
			v.factoryIndex = engine->IndexOfEdict(factory);
			v.buyInPlace = false;
			v.factoryRoute = FactoryRoute(factory, getOrigin());
			v.factoryRouteIndex = 0;
			v.cornerWalkRequests = 0;
			v.goal = v.factoryRoute.front();
			v.purchaseStep = 0;
			takeEmpiresVehicleMovement(ctx.directorOrder);
			// Walk time grows with the distance (Coast, run 20261120-163321: buyers at the centre flag,
			// ~11000 from the factory, timed out after a fixed 90 s again and again; 1 tank in 10 min).
			const float walkLimit = (std::max)(90.0f, (std::min)(300.0f, Dist2D(getOrigin(),
				CBotGlobals::entityOrigin(factory)) / 100.0f + 30.0f));
			setEmpiresVehicleStage(EmpiresVehicleStage::GOTO_FACTORY, walkLimit);
			v.walkFrom = getOrigin();
			v.walkCheckAt = now + 30.0f;
			v.walkRequests = 0;
			v.walkBestFactory = Dist2D(getOrigin(), CBotGlobals::entityOrigin(factory));
			v.walkBestAt = now;
			v.walkAwayReplans = 0;
			RCBOT_DIAG("[RCBOT2] vehicle factory-route userid=%d points=%zu first=(%.0f %.0f)\n", userId,
				v.factoryRoute.size(), v.goal.x, v.goal.y);
			if (RCBotNavMesh::IsLoaded())
				requestNavigation(v.goal, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0);
			return true;
		}
		if (now >= v.nextLog)
		{
			v.nextLog = now + 20.0f;
			RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=%s\n", userId,
				DebugBuildVehicles() && rcbot_empires_vehicle_debug_buy.GetBool() ? "debug-buy" : "no-factory");
		}
		// In-place debug buying only for tests (rcbot_empires_vehicle_debug_buy 1): the test
		// server runs emp_sv_debug_build_vehicles 1, and bots dropped vehicles on the spot
		// before a factory stood (user: "bots spawn in vehicles without buying at the VF").
		if (DebugBuildVehicles() && rcbot_empires_vehicle_debug_buy.GetBool())
		{
			// The debug build drops the vehicle 200 above the buyer: find open
			// road first, preferring the direction of the enemy.
			const Vector me = getOrigin();
			Vector enemy = me + Vector(1000, 0, 0);
			EnemyCommanderOrigin(enemyTeam, enemy);
			const float toEnemy = YawTo(me, enemy);
			float bestScore = 1.0e9f;
			Vector bestSpot = me;
			const auto claimedByOtherDebugBuyer = [&](const Vector& cand) -> bool
			{
				for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
				{
					CBot* other = CBots::getBot(slot);
					if (other == nullptr || other == this || !other->inUse())
						continue;
					const EmpiresVehicleBrain& ov = static_cast<CBotEmpires*>(other)->m_vehicle;
					if (!ov.buyInPlace)
						continue;
					if (ov.stage != EmpiresVehicleStage::GOTO_FACTORY &&
						ov.stage != EmpiresVehicleStage::BUYING &&
						ov.stage != EmpiresVehicleStage::WAIT_SPAWN)
					{
						continue;
					}
					if (Dist2D(cand, ov.goal) < 440.0f)
						return true;
				}
				return false;
			};
			for (float radius = 0.0f; radius <= 1600.0f; radius += 400.0f)
				for (int k = 0; k < (radius == 0.0f ? 1 : 16); ++k)
				{
					const float yaw = toEnemy + k * 22.5f;
					const Vector spot = me + YawDir(yaw) * radius;
					if (claimedByOtherDebugBuyer(spot) || !VehicleSpotFree(spot))
						continue;
					// Only a spot the buyer can walk to (emp_coast centre bunker: three 40 s timeouts).
					Vector mesh;
					if (radius > 0.0f && RCBotNavMesh::IsLoaded() &&
						(!RCBotNavMesh::ClosestPointOnMesh(spot, 120.0f, mesh) || !RCBotNavMesh::CanReachComponent(me, mesh)))
						continue;
					const float score = radius + std::fabs(NormalizeYaw(yaw - toEnemy)) * 4.0f;
					if (score < bestScore)
					{
						bestScore = score;
						bestSpot = spot;
					}
				}
			if (bestScore >= 1.0e9f)
			{
				if (now >= v.nextLog)
				{
					v.nextLog = now + 20.0f;
					RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=no-free-spot\n", userId);
				}
				return true;
			}
			v.buyInPlace = true;
			v.factoryIndex = -1;
			v.goal = bestSpot;
			v.nextAction = now;
			RCBOT_DIAG("[RCBOT2] vehicle buy-spot userid=%d spot=(%.0f %.0f %.0f) dist=%.0f\n", userId,
				bestSpot.x, bestSpot.y, bestSpot.z, distanceFrom(bestSpot));
			takeEmpiresVehicleMovement(ctx.directorOrder);
			setEmpiresVehicleStage(EmpiresVehicleStage::GOTO_FACTORY, 40.0f);
		}
		return true;
	}

	vehicle = v.vehicle.get();
	// A buyer that keeps walking keeps its deadline (Palmbay run 20261120-182057: routes to the plateau
	// factory wind around a cliff ring, 37-77 areas; buyers timed out on the way, then roamed off).
	// Moved distance, not distance to the factory: the detour first leads away from it.
	if (v.stage == EmpiresVehicleStage::GOTO_FACTORY && !v.buyInPlace && now >= v.walkCheckAt)
	{
		// A buyer that has been walking away from the factory for 60 s (1500 farther than its best) is not
		// on a detour (R3 gap, Palmbay 20261125-161515: one buyer in 4 min with 5000 resources): replan the
		// factory route once, then give the walk up instead of extending its deadline.
		edict_t* walkFactory = v.factory.get();
		const float factoryDist = walkFactory != nullptr && !walkFactory->IsFree() ?
			Dist2D(getOrigin(), CBotGlobals::entityOrigin(walkFactory)) : -1.0f;
		bool movingAway = false;
		if (factoryDist >= 0.0f)
		{
			if (factoryDist < v.walkBestFactory)
			{
				v.walkBestFactory = factoryDist;
				v.walkBestAt = now;
			}
			else if (factoryDist > v.walkBestFactory + 1500.0f && now - v.walkBestAt >= 60.0f)
				movingAway = true;
		}
		if (movingAway)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=buyer stage=%d reason=moving-away userid=%d factory_dist=%.0f best=%.0f for=%.0fs\n",
				v.walkAwayReplans + 1, userId, factoryDist, v.walkBestFactory, now - v.walkBestAt);
			if (v.walkAwayReplans >= 1)
			{
				resetEmpiresVehicle("moving-away", 20.0f);
				return true;
			}
			++v.walkAwayReplans;
			v.walkBestFactory = factoryDist;
			v.walkBestAt = now;
			cancelNavigationAttempt("buyer-moving-away");
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			if (m_pNavigator != nullptr)
				m_pNavigator->clear();
			v.factoryRoute = FactoryRoute(walkFactory, getOrigin());
			v.factoryRouteIndex = 0;
			v.cornerWalkRequests = 0;
			if (!v.factoryRoute.empty())
				v.goal = v.factoryRoute.front();
			if (RCBotNavMesh::IsLoaded())
				requestNavigation(v.goal, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0);
		}
		else if (Dist2D(getOrigin(), v.walkFrom) >= 300.0f && now - v.stageSince < 600.0f)
			v.stageUntil = (std::max)(v.stageUntil, now + 30.0f);
		v.walkFrom = getOrigin();
		v.walkCheckAt = now + 30.0f;
	}
	// Keep trying to leave the same vehicle even after the deadline. Resetting
	// while still seated leaves the bot unable to plan or exit (run 125334).
	if (v.stageUntil > 0.0f && now > v.stageUntil && v.stage != EmpiresVehicleStage::GIVE_UP_EXIT)
	{
		if (v.hornRideAlong || v.squadRideAlong)
		{
			const bool isHorn = v.hornRideAlong;
			const bool isCarpool = !isHorn && v.laneCarpool;
			const char* rideTag = isCarpool ? "lane-carpool" : (isHorn ? "horn-board" : "squad-ride");
			RCBOT_DIAG("[RCBOT2] stall-escalate who=%s userid=%d stage=2 reason=timeout veh=%d\n",
				rideTag, userId, v.vehicleIndex);
			if (!isHorn)
				v.squadRideCooldownUntil = now + (isCarpool ?
					EmpiresHumanFeel::kLaneCarpoolCooldownSeconds :
					EmpiresHumanFeel::kSquadRideCooldownSeconds);
			resetEmpiresVehicle(isCarpool ? "lane-carpool-timeout" :
				(isHorn ? "horn-board-timeout" : "squad-ride-timeout"), 4.0f);
			return true;
		}
		// TODO 57: If WAIT_SPAWN timed out while another vehicle physically occupied the VF bay
		// (e.g. a human drove into the bay mid-purchase), never falsely mark chassis-restricted
		// or abort the buy — return cleanly to GOTO_FACTORY queue wait instead.
		const bool purchaseFailure = v.stage == EmpiresVehicleStage::BUYING || v.stage == EmpiresVehicleStage::WAIT_SPAWN;
		const bool bayBlockedAtTimeout = purchaseFailure && !v.buyInPlace &&
			IsFactoryBayBlockedByVehicle(this, v.factory.get());
		if (bayBlockedAtTimeout && v.queueWait.vfBlockedRetries < 2)
		{
			++v.queueWait.vfBlockedRetries;
			if (team >= 0 && team < EmpiresTeamEconomy::kTeams)
				EmpiresTeamEconomy::ReleaseFactoryBay(EmpiresTeamEconomy::Team(team).factoryBay, userId, now, false);
			v.purchaseStep = 1;
			v.queueWait.vfWaitSince = now;
			setEmpiresVehicleStage(EmpiresVehicleStage::GOTO_FACTORY, 60.0f);
			RCBOT_DIAG("[RCBOT2] stall-escalate who=buyer stage=1 reason=vf-bay-blocked-requeue userid=%d retry=%d\n",
				userId, v.queueWait.vfBlockedRetries);
			return true;
		}
		++v.failures;
		// Wave 3 (Task 4): Never force an emergency jeep (wantJeep) when the failure was only a
		// walk/pathing error (GOTO_FACTORY walk-timeout / corner-unreachable); only fall back to
		// jeep when the actual vehicle purchase/spawn failed repeatedly.
		if (purchaseFailure && !bayBlockedAtTimeout && !v.buyInPlace &&
			!EmpiresTeamEconomy::IsJeepChassis(v.purchaseLoadout.chassis) &&
			v.purchaseLoadout.chassis >= 0 && v.purchaseLoadout.chassis < 16 &&
			team >= 0 && team < 4)
		{
			float poolCheck = -1.0f;
			if (!EmpiresTeamResources(team, poolCheck) ||
				poolCheck + EmpiresPlayerWages(m_pEdict) >= static_cast<float>(v.purchaseLoadout.estimatedCost) + 40.0f)
			{
				// Wave 6: Server chassis privilege plugin likely rejected this chassis; block it
				// for 90 s and fall back to the next lower tier instead of buying an unwanted Jeep.
				s_chassisPrivilegeBlockedUntil[team][v.purchaseLoadout.chassis] = now + 90.0f;
				RCBOT_DIAG("[RCBOT2] stall-escalate who=buyer stage=1 reason=chassis-restricted userid=%d team=%d chassis=%d\n",
					userId, team, v.purchaseLoadout.chassis);
			}
		}
		if (v.stage == EmpiresVehicleStage::GOTO_FACTORY)
			RCBOT_DIAG("[RCBOT2] vehicle walk-timeout userid=%d pos=(%.0f %.0f %.0f) goal=(%.0f %.0f) step=%d route=%zu/%zu "
				"moved30=%.0f elapsed=%.0f sched_empty=%d requests=%d enemy=%d\n", userId, getOrigin().x, getOrigin().y, getOrigin().z, v.goal.x,
				v.goal.y, v.purchaseStep, v.factoryRouteIndex, v.factoryRoute.size(), Dist2D(getOrigin(), v.walkFrom), now - v.stageSince,
				m_pSchedules != nullptr && m_pSchedules->isEmpty() ? 1 : 0, v.walkRequests, hasEnemy() ? 1 : 0);
		resetEmpiresVehicle("stage-timeout", 10.0f * (std::min)(v.failures, 6));
		return true;
	}

	// ------------------------------------------------------- walk to factory
	if (v.stage == EmpiresVehicleStage::GOTO_FACTORY)
	{
		edict_t* factory = v.factory.get();
		if (!v.buyInPlace && (factory == nullptr || factory->IsFree()))
		{
			resetEmpiresVehicle("factory-gone", 10.0f);
			return true;
		}
		Vector origin = v.goal;
		bool ready = false;
		if (v.buyInPlace)
			ready = distanceFrom(origin) < 90.0f;
		else
		{
			// 3.17 / 3.26 (3b): once at the ramp entrance, if an empty own vehicle is blocking
			// the factory bay/ramp, adopt and drive it out instead of hitting #emp_vehicle_blocked.
			if (v.purchaseStep >= 1)
			{
				for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (!IsClass(e, "emp_vehicle") || EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) != team ||
						IsCommanderChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1)) ||
						IsArtilleryChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1)) ||
						EmpiresVehicleHandoverIgnored(i, now) ||
						!EmpiresVehicleAlive(this, e))
						continue;
					const Vector at = CBotGlobals::entityOrigin(e);
					if (!IsNearFactoryBay(factory, at))
						continue;
					int driver = -1;
					if (!readEmpiresEntityHandleProperty(e, "m_hPassengers", 0, driver))
						continue;
					const float emptyFor = UpdateVehicleEmptyTime(e, i, driver, now);
					if (driver >= 0 || emptyFor < 5.0f || HasNearbyHumanPlayer(team, at, 250.0f) ||
						IsVehicleQuarantinedForAdoption(e, i, userId, true, now))
						continue;
					bool claimed = false;
					for (int slot = 0; slot < RCBOT_MAXPLAYERS && !claimed; ++slot)
					{
						CBot* bot = CBots::getBot(slot);
						if (bot != nullptr && bot != this && bot->inUse())
							claimed = static_cast<const CBotEmpires*>(bot)->m_vehicle.vehicleIndex == i;
					}
					if (claimed)
						continue;
					v.vehicle = e;
					v.vehicleIndex = i;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=buyer userid=%d stage=1 reason=bay-occupied veh=%d empty_for=%.0f\n",
						userId, i, emptyFor);
					setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, 40.0f);
					return true;
				}
			}
			// Walk to the ramp, then straight up into the bay; the game only
			// sells to a player standing on the factory floor.
			Vector entrance, inside;
			FactoryPoints(factory, entrance, inside);
			// TODO 57: Sequential VF bay queue. While another buyer holds the factory build slot,
			// the bay is in its brief post-spawn clear window, or any vehicle occupies the bay,
			// wait at a staggered lateral staging point outside the ramp so newly built vehicles
			// exit freely and queued buyers never abort or hit #emp_vehicle_blocked.
			EmpiresTeamEconomy::FactoryBaySlot& baySlot = EmpiresTeamEconomy::Team(team).factoryBay;
			const bool bayHeldByOther = EmpiresTeamEconomy::IsFactoryBayHeldByOther(baySlot, v.factoryIndex, userId, now);
			const bool bayInCooldown = EmpiresTeamEconomy::IsFactoryBayInPostSpawnClear(baySlot, v.factoryIndex, now) &&
				baySlot.ownerUserId != userId;
			int bayBlockerVeh = -1;
			const bool bayHasVehicle = IsFactoryBayBlockedByVehicle(this, factory, &bayBlockerVeh);
			const bool mustQueueWait = bayHeldByOther || bayInCooldown || bayHasVehicle;
			if (mustQueueWait && (v.purchaseStep >= 1 || distanceFrom(entrance) < 480.0f))
			{
				if (v.queueWait.vfWaitSince <= 0.0f)
				{
					v.queueWait.vfWaitSince = now;
					RCBOT_DIAG("[RCBOT2] vehicle vf-queue-wait userid=%d factory=%d held=%d cd=%d veh=%d\n",
						userId, v.factoryIndex, bayHeldByOther ? 1 : 0, bayInCooldown ? 1 : 0, bayBlockerVeh);
				}
				if (now - v.queueWait.vfWaitSince < 120.0f)
				{
					v.stageUntil = (std::max)(v.stageUntil, now + 20.0f);
					v.walkBestAt = now;
				}
				int queueRank = 0;
				for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
				{
					CBot* ob = CBots::getBot(slot);
					if (ob == nullptr || ob == this || !ob->inUse() || ob->getEdict() == nullptr ||
						CClassInterface::getTeam(ob->getEdict()) != team)
						continue;
					const CBotEmpires* other = static_cast<const CBotEmpires*>(ob);
					if (other->m_vehicle.stage != EmpiresVehicleStage::GOTO_FACTORY ||
						other->m_vehicle.factoryIndex != v.factoryIndex)
						continue;
					const int oUid = engine->GetPlayerUserId(ob->getEdict());
					if (other->m_vehicle.stageSince < v.stageSince - 0.1f ||
						(std::fabs(other->m_vehicle.stageSince - v.stageSince) <= 0.1f && oUid < userId))
					{
						++queueRank;
					}
				}
				Vector away = entrance - inside;
				away.z = 0.0f;
				if (away.Length2D() > 1.0f)
					away /= away.Length2D();
				else
					away = Vector(1.0f, 0.0f, 0.0f);
				const Vector sideDir(-away.y, away.x, 0.0f);
				float backHU = 160.0f, sideHU = 150.0f;
				EmpiresTeamEconomy::ComputeFactoryQueueWaitOffset(queueRank, backHU, sideHU);
				Vector waitSpot = entrance + away * backHU + sideDir * sideHU;
				waitSpot.z = entrance.z;
				Vector onMesh;
				if (RCBotNavMesh::IsLoaded() && RCBotNavMesh::ClosestPointOnMesh(waitSpot, 160.0f, onMesh))
					waitSpot = onMesh;
				if (Dist2D(getOrigin(), waitSpot) > 85.0f)
					setMoveTo(waitSpot);
				else
					haltEmpiresFootLocomotion(nullptr);
				return true;
			}
			v.queueWait.vfWaitSince = 0.0f;
			ready = v.purchaseStep >= 1 && StandingInFactory(m_pEdict, factory);
			// A failed scan costs about 25 ms (2000 rays into the factory) and ran every frame while the bay
			// stayed occupied (Palmbay 30 bots 20261205-151730: 94 frames over 15 ms from one buyer).
			if (v.nextStandScan > now + rcbot_empires_factory_stand_retry.GetFloat() + 1.0f)
				v.nextStandScan = 0.0f; // left from a previous map
			if (!ready && v.purchaseStep == 1 && Dist2D(getOrigin(), inside) < 120.0f && now >= v.nextStandScan)
			{
				int candidates = 0;
				Vector stand;
				char why[320] = "";
				if (FindFactoryStandSpot(factory, getOrigin(), stand, candidates, why, sizeof(why)))
				{
					v.purchaseStep = 2;
					v.goal = stand;
					RCBOT_DIAG("[RCBOT2] vehicle factory-stand userid=%d spot=(%.0f %.0f %.0f) candidates=%d\n",
						userId, stand.x, stand.y, stand.z, candidates);
				}
				else
					v.nextStandScan = now + (std::max)(0.0f, rcbot_empires_factory_stand_retry.GetFloat());
				if (v.purchaseStep == 1 && now >= v.nextLog && (now < v.nextStandScan || rcbot_empires_factory_stand_retry.GetFloat() <= 0.0f))
				{
					v.nextLog = now + 5.0f;
					RCBOT_DIAG("[RCBOT2] vehicle factory-stand userid=%d none pos=(%.0f %.0f %.0f) %s\n", userId,
						getOrigin().x, getOrigin().y, getOrigin().z, why);
				}
			}
			if (!ready && v.purchaseStep == 2)
			{
				setMoveTo(v.goal);
				return true;
			}
			// Corner waypoints before the ramp.
			if (v.purchaseStep == 0 && v.factoryRouteIndex + 1 < v.factoryRoute.size() &&
				Dist2D(getOrigin(), v.factoryRoute[v.factoryRouteIndex]) < 200.0f)
			{
				++v.factoryRouteIndex;
				v.cornerWalkRequests = 0;
				v.goal = v.factoryRoute[v.factoryRouteIndex];
				v.nextAction = now;
				RCBOT_DIAG("[RCBOT2] vehicle factory-route userid=%d next=%zu at=(%.0f %.0f)\n", userId,
					v.factoryRouteIndex, v.goal.x, v.goal.y);
				if (RCBotNavMesh::IsLoaded())
					requestNavigation(v.goal, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0);
				return true;
			}
			if (!ready && (v.purchaseStep == 1 || distanceFrom(entrance) < 200.0f))
			{
				if (v.purchaseStep != 1)
					RCBOT_DIAG("[RCBOT2] vehicle factory-enter userid=%d entrance=(%.0f %.0f) inside=(%.0f %.0f)\n",
						userId, entrance.x, entrance.y, inside.x, inside.y);
				v.purchaseStep = 1; // inside the approach: no more navmesh
				setMoveTo(inside);
				return true;
			}
			origin = v.factoryRoute.empty() ? entrance : v.factoryRoute[v.factoryRouteIndex];
		}
		if (ready)
		{
			if (!v.buyInPlace)
			{
				EmpiresTeamEconomy::FactoryBaySlot& baySlot = EmpiresTeamEconomy::Team(team).factoryBay;
				if (IsFactoryBayBlockedByVehicle(this, factory) ||
					!EmpiresTeamEconomy::TryClaimFactoryBay(baySlot, v.factoryIndex, userId, now))
				{
					// Another buyer claimed the slot or a vehicle entered the bay on this tick: hold outside.
					v.queueWait.vfWaitSince = v.queueWait.vfWaitSince > 0.0f ? v.queueWait.vfWaitSince : now;
					v.stageUntil = (std::max)(v.stageUntil, now + 20.0f);
					haltEmpiresFootLocomotion(nullptr);
					return true;
				}
				bool solid = false;
				float fraction = 1.0f;
				edict_t* hitEdict = GameFactoryTraceHit(getOrigin(), &solid, &fraction);
				RCBOT_DIAG("[RCBOT2] vehicle in-factory userid=%d pos=(%.0f %.0f %.0f) game-trace hit=%s\n", userId,
					getOrigin().x, getOrigin().y, getOrigin().z,
					hitEdict != nullptr && hitEdict->GetClassName() != nullptr ? hitEdict->GetClassName() : "none");
			}
			haltEmpiresFootLocomotion("vehicle-buying");
			v.purchaseStep = 0;
			v.nextAction = now;
			setEmpiresVehicleStage(EmpiresVehicleStage::BUYING, 10.0f);
			v.forward = 0.0f;
			v.side = 0.0f;
			v.buttons = 0;
			{
				Vector buyEnemy;
				float buyYaw = m_vViewAngles.y;
				if (EnemyCommanderOrigin(enemyTeam, buyEnemy))
					buyYaw = YawTo(getOrigin(), buyEnemy);
				buyYaw = EmpiresActionArbitration::NormalizeAngleSignedDeg(buyYaw);
				v.view = QAngle(0.0f, buyYaw, 0.0f);
				m_vViewAngles = v.view;
				const float rad = DEG2RAD(buyYaw);
				setLookVector(getEyePosition() + Vector(std::cos(rad), std::sin(rad), 0.0f) * 256.0f);
				setLookAtTask(LOOK_VECTOR, 1.0f);
			}
			return true;
		}
		if (!RCBotNavMesh::IsLoaded() || (m_pSchedules != nullptr && m_pSchedules->isEmpty()))
		{
			// The path ended as close to a corner as the mesh allows (corner on a plateau edge,
			// Palmbay runs 20261120-211159/211224): skip after 1 try within 500 HU, OR Wave 3
			// (Task 4): unconditionally after 2 failed attempts regardless of the 500-HU radius.
			if (v.purchaseStep == 0 && v.factoryRouteIndex + 1 < v.factoryRoute.size() &&
				((Dist2D(getOrigin(), v.factoryRoute[v.factoryRouteIndex]) < 500.0f && v.cornerWalkRequests >= 1) ||
					v.cornerWalkRequests >= 2))
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=buyer userid=%d stage=1 reason=corner-unreachable corner=(%.0f %.0f) dist=%.0f tries=%d\n",
					userId, v.factoryRoute[v.factoryRouteIndex].x, v.factoryRoute[v.factoryRouteIndex].y,
					Dist2D(getOrigin(), v.factoryRoute[v.factoryRouteIndex]), v.cornerWalkRequests);
				++v.factoryRouteIndex;
				v.goal = v.factoryRoute[v.factoryRouteIndex];
				v.nextAction = now;
				v.cornerWalkRequests = 0;
				requestNavigation(v.goal, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0);
				return true;
			}
			if (RCBotNavMesh::IsLoaded() && now >= v.nextAction)
			{
				v.nextAction = now + 4.0f;
				// A hang blocks goal and segment for 15 s, so every re-request failed at once and the
				// buyer stood still (Palmbay runs 20261120-1834xx: 13-22 requests in 90 s, moved 0, no
				// enemy). A fresh route from where the bot stands usually works (as build-assign does).
				clearNavigationAttemptCooldownForStartAnchorRetry();
				requestNavigation(origin, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0);
				++v.walkRequests;
				++v.cornerWalkRequests;
			}
			else if (!RCBotNavMesh::IsLoaded())
				setMoveTo(origin);
		}
		return true;
	}

	// ------------------------------------------------------------ purchase
	if (v.stage == EmpiresVehicleStage::BUYING)
	{
		if (!v.buyInPlace && team >= 0 && team < EmpiresTeamEconomy::kTeams)
			EmpiresTeamEconomy::RefreshFactoryBay(EmpiresTeamEconomy::Team(team).factoryBay, v.factoryIndex, userId, now);
		haltEmpiresFootLocomotion(nullptr);
		Vector enemy;
		float buyYaw = m_vViewAngles.y;
		if (EnemyCommanderOrigin(enemyTeam, enemy))
			buyYaw = YawTo(getOrigin(), enemy);
		buyYaw = EmpiresActionArbitration::NormalizeAngleSignedDeg(buyYaw);
		v.view = QAngle(0.0f, buyYaw, 0.0f);
		m_vViewAngles = v.view;
		{
			const float rad = DEG2RAD(buyYaw);
			setLookVector(getEyePosition() + Vector(std::cos(rad), std::sin(rad), 0.0f) * 256.0f);
			setLookAtTask(LOOK_VECTOR, 1.0f);
		}
		if (now < v.nextAction)
			return true;
		v.nextAction = now + 0.15f;
		const bool lawlietBuyer = client > 0 && EmpiresLawlietWantsApcBuy(team, client);
		EmpiresTeamEconomy::TeamState& buyTeamState = EmpiresTeamEconomy::Team(team);
		const bool teamHasJeepNow = buyTeamState.openingJeep.ownerUserId == userId
			? TeamHasLivingJeep(this, team) : false;
		if (teamHasJeepNow)
			EmpiresTeamEconomy::InvalidateOpeningJeepIfFulfilled(buyTeamState, true);
		const bool holdsOpeningJeep = !lawlietBuyer && !v.billNye &&
			EmpiresTeamEconomy::HoldsOpeningJeepReservation(buyTeamState, userId, now, teamHasJeepNow);
		const bool jeep = !lawlietBuyer && (v.billNye || holdsOpeningJeep);
		const bool nf = team == 2;
		char command[96] = {};
		switch (v.purchaseStep)
		{
		case 0:
		{
			v.goal = getOrigin();
			v.nextLog = 0.0f;
			v.baseline.clear();
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
				if (IsClass(engine->PEntityOfEntIndex(i), "emp_vehicle"))
					v.baseline.push_back(i);
			if (v.buyInPlace)
			{
				// The debug build spawns the vehicle 200 above the player, facing
				// the player's view: look toward the enemy side first.
				m_vViewAngles.x = 0.0f;
			}
			bool researchDone[EmpiresCommanderEconomy::kResearchItemCount] = {};
			const bool haveResearch = EmpiresReadTeamResearch(team, researchDone);
			if (rcbot_empires_vehicle_debug_medium.GetBool())
				researchDone[EmpiresCommanderEconomy::kResearchHeavyTank] = false;
			if (rcbot_empires_vehicle_debug_medium.GetInt() == 2)
				researchDone[EmpiresCommanderEconomy::kResearchMediumTank] = false;
			float budget = -1.0f;
			float poolNow = -1.0f;
			float wagesNow = 0.0f;
			float reserveNow = 0.0f;
			if (EmpiresTeamResources(team, poolNow))
			{
				if (v.buyInPlace)
				{
					budget = poolNow;
				}
				else
				{
					wagesNow = (std::max)(0.0f, EmpiresPlayerWages(m_pEdict));
					reserveNow = lawlietBuyer ? 0.0f :
						EmpiresTeamEconomy::ActiveReserve(
							EmpiresTeamEconomy::Team(team), gpGlobals->curtime);
					budget = wagesNow + (std::max)(0.0f, poolNow - reserveNow);
				}
			}
			const TeamVehicleSaturation buySat = ScanTeamVehicleSaturation(this, team, 1);
			const bool wantApc = lawlietBuyer || (!jeep && !v.buyInPlace && buySat.needFirstApc);
			const bool buyArenaMode = DetectEmpiresVehicleMapMode(this, team) ==
				EmpiresTeamEconomy::VehicleMapMode::COMMANDERLESS_VEHICLE_ARENA;
			bool allowHeavyTier = true;
			if (!v.buyInPlace && !lawlietBuyer && !jeep && !buyArenaMode)
			{
				const EmpiresTeamEconomy::TeamState& moneyNow = EmpiresTeamEconomy::Team(team);
				const EmpiresVehicleLoadout::VehicleResourceTierDecision buyTier =
					EmpiresVehicleLoadout::EvaluateVehicleResourceTiers(
						poolNow, wagesNow, moneyNow.vehicleCost, reserveNow,
						rcbot_empires_vehicle_min_res.GetFloat(),
						rcbot_empires_vehicle_heavy_min_res.GetFloat(),
						buySat.humanCommander, EmpiresTeamDirectorBaseAlertActive(team), buySat.needFirstApc,
						team >= 0 && team < 4 && s_teamVehiclesBought[team] <= 0);
				if (!buyTier.allowCombatTank && !buyTier.apcOnlyException)
				{
					RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=min-res-abort pool=%.0f min=%.0f human_cmd=%d\n",
						userId, poolNow, buyTier.effectiveMinRes, buySat.humanCommander ? 1 : 0);
					resetEmpiresVehicle("min-res-abort", 10.0f);
					return true;
				}
				allowHeavyTier = buyTier.allowHeavyOrMedium;
			}
			if (!v.buyInPlace && IsVehicleFactoryRestrictedForTeam(team))
			{
				RCBOT_DIAG("[RCBOT2] vehicle skip userid=%d reason=vf-restricted team=%d\n", userId, team);
				resetEmpiresVehicle("vf-restricted", 20.0f);
				return true;
			}
			v.purchaseLoadout = EmpiresVehicleLoadout::ChoosePurchaseLoadout(
				nf, jeep, haveResearch ? researchDone : nullptr, budget, wantApc,
				rcbot_empires_vehicle_missiles.GetBool(), allowHeavyTier,
				rcbot_empires_max_chassis_tier.GetInt(), ActiveBlockedChassisMask(team, now));
			// Wave 3 (Task 4) + Wave 4b: Log researched tiers, budget, heavy gate, and chosen chassis at purchase.
			RCBOT_DIAG("[RCBOT2] vehicle purchase-choice userid=%d team=%d tiers=med:%d,heavy:%d,comp:%d,gas:%d,apc:%d "
				"budget=%.0f heavy_ok=%d chosen=%s chassis=%d cost=%d jeep=%d apc=%d missile=%d\n",
				userId, team,
				haveResearch && researchDone[EmpiresCommanderEconomy::kResearchMediumTank] ? 1 : 0,
				haveResearch && researchDone[EmpiresCommanderEconomy::kResearchHeavyTank] ? 1 : 0,
				haveResearch && researchDone[EmpiresCommanderEconomy::kResearchCompositeArmor] ? 1 : 0,
				haveResearch && researchDone[EmpiresCommanderEconomy::kResearchGasTurbineEngine] ? 1 : 0,
				haveResearch && researchDone[EmpiresCommanderEconomy::kResearchApcSpawn] ? 1 : 0,
				budget, allowHeavyTier ? 1 : 0, EmpiresVehicleLoadout::ChassisTypeName(v.purchaseLoadout.chassis),
				v.purchaseLoadout.chassis, v.purchaseLoadout.estimatedCost, jeep ? 1 : 0,
				v.purchaseLoadout.isApc() ? 1 : 0, v.purchaseLoadout.missileSlot >= 0 ? 1 : 0);
			if (v.purchaseLoadout.isApc())
				RCBOT_DIAG("[RCBOT2] vehicle apc-buy userid=%d team=%d chassis=%d cost=%d\n",
					userId, team, v.purchaseLoadout.chassis, v.purchaseLoadout.estimatedCost);
			snprintf(command, sizeof(command), "emp_vehicle_chassis %d\n", v.purchaseLoadout.chassis);
			break;
		}
		case 1:
		case 2:
		{
			const EmpiresVehicleLoadout::WeaponCommandList wcmds =
				EmpiresVehicleLoadout::BuildLoadoutWeaponCommands(
					v.purchaseLoadout, rcbot_empires_vehicle_debug_mixed.GetBool());
			const bool wantCannonStep = (v.purchaseStep == 1);
			for (int wi = 0; wi < wcmds.count; ++wi)
			{
				const EmpiresVehicleLoadout::WeaponCommandSpec& w = wcmds.items[wi];
				if (w.cannonStep != wantCannonStep || helpers == nullptr)
					continue;
				char wcmd[96];
				snprintf(wcmd, sizeof(wcmd), "emp_vehicle_weapon %d 0 %d %d %d 0 0 0 0 %d\n",
					w.slot, w.weapon, w.g0, w.g1, w.mode);
				helpers->ClientCommand(m_pEdict, wcmd);
				RCBOT_DIAG("[RCBOT2] vehicle buy userid=%d step=%d cmd=%s", userId, v.purchaseStep, wcmd);
			}
			break;
		}
		case 3:
			snprintf(command, sizeof(command), "emp_vehicle_armor 0 %d\n", v.purchaseLoadout.armorType);
			break;
		case 4:
			snprintf(command, sizeof(command), "emp_vehicle_armor_levels %d %d %d %d\n",
				v.purchaseLoadout.armorLevels[0], v.purchaseLoadout.armorLevels[1],
				v.purchaseLoadout.armorLevels[2], v.purchaseLoadout.armorLevels[3]);
			break;
		case 5:
			snprintf(command, sizeof(command), "emp_vehicle_engine 0 %d\n", v.purchaseLoadout.engine);
			break;
		case 6:
			if (!v.buyInPlace)
				snprintf(command, sizeof(command), "emp_vehicle_factory %d\n", v.factoryIndex);
			break;
		case 7:
			// TODO 57: Final bay-occupancy guard right before emp_vehicle_build so a vehicle rolling
			// into the bay during the 1.0 s buy menu sequence requeues cleanly instead of failing.
			if (!v.buyInPlace && IsFactoryBayBlockedByVehicle(this, v.factory.get()))
			{
				if (team >= 0 && team < EmpiresTeamEconomy::kTeams)
					EmpiresTeamEconomy::ReleaseFactoryBay(EmpiresTeamEconomy::Team(team).factoryBay, userId, now, false);
				v.purchaseStep = 1;
				v.queueWait.vfWaitSince = now;
				setEmpiresVehicleStage(EmpiresVehicleStage::GOTO_FACTORY, 60.0f);
				RCBOT_DIAG("[RCBOT2] vehicle vf-queue-defer userid=%d reason=bay-occupied-before-build\n", userId);
				return true;
			}
			// Diagnostic: production purchases never spawned a vehicle (run 103144).
			LogEmpiresFactoryProbe("buy", userId, m_pEdict, v.factoryIndex);
			LogEmpiresVehicleEcon("before", userId, getTeam(), m_pEdict);
			v.factoryProbeAt = now + 1.0f;
			snprintf(command, sizeof(command), "emp_vehicle_build\n");
			break;
		default:
			setEmpiresVehicleStage(EmpiresVehicleStage::WAIT_SPAWN, 5.0f);
			return true;
		}
		if (command[0] != '\0' && helpers != nullptr)
		{
			helpers->ClientCommand(m_pEdict, command);
			RCBOT_DIAG("[RCBOT2] vehicle buy userid=%d step=%d cmd=%s", userId, v.purchaseStep, command);
		}
		++v.purchaseStep;
		return true;
	}

	if (v.stage == EmpiresVehicleStage::WAIT_SPAWN)
	{
		if (!v.buyInPlace && team >= 0 && team < EmpiresTeamEconomy::kTeams)
			EmpiresTeamEconomy::RefreshFactoryBay(EmpiresTeamEconomy::Team(team).factoryBay, v.factoryIndex, userId, now);
		if (v.factoryProbeAt > 0.0f && now >= v.factoryProbeAt)
		{
			v.factoryProbeAt = 0.0f;
			LogEmpiresFactoryProbe("wait", userId, m_pEdict, v.factoryIndex);
		}
		// The debug build seats the buyer at once (player origin then reads 0).
		if (inVehicle >= 0)
		{
			edict_t* seated = engine->PEntityOfEntIndex(inVehicle);
			v.vehicle = seated;
			v.vehicleIndex = inVehicle;
			v.failures = 0;
			const int boughtChassis = EmpiresVehicleReadInt(this, seated, "m_iChassis", -1);
			if (team >= 0 && team < EmpiresTeamEconomy::kTeams)
				EmpiresTeamEconomy::CompleteOpeningJeepPurchase(EmpiresTeamEconomy::Team(team), userId, boughtChassis);
			const Vector at = CBotGlobals::entityOrigin(seated);
			LogEmpiresVehicleEcon("after", userId, getTeam(), m_pEdict);
			v.loadoutVerify = true; // log the bought loadout once (3.10f)
			if (team >= 0 && team < 4)
				++s_teamVehiclesBought[team];
			RCBOT_DIAG("[RCBOT2] vehicle bought userid=%d vehicle=%d chassis=%d pos=(%.0f %.0f %.0f) seated=1\n",
				userId, inVehicle, boughtChassis, at.x, at.y, at.z);
			v.lastVehicleOrigin = at;
			v.lastSampleTime = now;
			setEmpiresVehicleStage(EmpiresVehicleStage::DRIVING, 0.0f);
			return true;
		}
		edict_t* found = nullptr;
		float bestDistance = 3000.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (!IsClass(e, "emp_vehicle") ||
				std::find(v.baseline.begin(), v.baseline.end(), i) != v.baseline.end() ||
				EmpiresVehicleReadInt(this, e, "m_iTeamNum", team) != team)
				continue;
			int driver = -1;
			if (!readEmpiresEntityHandleProperty(e, "m_hPassengers", 0, driver) || driver >= 0)
				continue;
			bool claimed = false;
			for (int slot = 0; slot < RCBOT_MAXPLAYERS && !claimed; ++slot)
			{
				CBot* bot = CBots::getBot(slot);
				if (bot != nullptr && bot != this && bot->inUse())
					claimed = static_cast<const CBotEmpires*>(bot)->m_vehicle.vehicleIndex == i;
			}
			if (claimed)
				continue;
			const float distance = (CBotGlobals::entityOrigin(e) - v.goal).Length();
			if (distance < bestDistance)
			{
				bestDistance = distance;
				found = e;
			}
		}
		if (found == nullptr)
		{
			if (now >= v.nextLog)
			{
				v.nextLog = now + 1.0f;
				const Vector me = getOrigin();
				char list[512] = {};
				int n = 0;
				for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && n < 12; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
						(CBotGlobals::entityOrigin(e) - me).Length() > 700.0f)
						continue;
					const size_t used = std::strlen(list);
					snprintf(list + used, sizeof(list) - used, " %d:%s:t%d", i, e->GetClassName(),
						EmpiresVehicleReadInt(this, e, "m_iTeamNum", -9));
					++n;
				}
				RCBOT_DIAG("[RCBOT2] vehicle wait userid=%d me=(%.0f %.0f %.0f) alive=%d invehicle=%d near=%s\n", userId,
					me.x, me.y, me.z, isAlive() ? 1 : 0, inVehicle, list);
			}
			return true; // stage timeout counts the failure
		}
		v.vehicle = found;
		v.vehicleIndex = engine->IndexOfEdict(found);
		v.failures = 0;
		const int boughtChassis = EmpiresVehicleReadInt(this, found, "m_iChassis", -1);
		if (team >= 0 && team < EmpiresTeamEconomy::kTeams)
			EmpiresTeamEconomy::CompleteOpeningJeepPurchase(EmpiresTeamEconomy::Team(team), userId, boughtChassis);
		const Vector at = CBotGlobals::entityOrigin(found);
		LogEmpiresVehicleEcon("after", userId, getTeam(), m_pEdict);
		v.loadoutVerify = true; // log the bought loadout once (3.10f)
		if (team >= 0 && team < 4)
			++s_teamVehiclesBought[team];
		RCBOT_DIAG("[RCBOT2] vehicle bought userid=%d vehicle=%d chassis=%d pos=(%.0f %.0f %.0f) dist=%.0f\n",
			userId, v.vehicleIndex, boughtChassis, at.x, at.y, at.z, bestDistance);
		setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, 40.0f);
		return true;
	}

	// ------------------------------------------------------- enter vehicle
	if (v.stage == EmpiresVehicleStage::APPROACH || v.stage == EmpiresVehicleStage::ENTERING)
	{
		if (!v.buyInPlace && v.factoryIndex > 0 && team >= 0 && team < EmpiresTeamEconomy::kTeams)
			EmpiresTeamEconomy::RefreshFactoryBay(EmpiresTeamEconomy::Team(team).factoryBay, v.factoryIndex, userId, now);
		const bool rideAlong = v.hornRideAlong || v.squadRideAlong;
		const bool isHorn = v.hornRideAlong;
		if (vehicle == nullptr || vehicle->IsFree() || !EmpiresVehicleAlive(this, vehicle))
		{
			if (v.squadRideAlong)
				v.squadRideCooldownUntil = now + EmpiresHumanFeel::kSquadRideCooldownSeconds;
			resetEmpiresVehicle(isHorn ? "horn-vehicle-gone" : (v.squadRideAlong ? "squad-vehicle-gone" : "vehicle-gone"), 5.0f);
			return true;
		}
		if (inVehicle == v.vehicleIndex)
		{
			int driver = -1;
			readEmpiresEntityHandleProperty(vehicle, "m_hPassengers", 0, driver);
			if (driver != engine->IndexOfEdict(m_pEdict))
			{
				bool acceptSquadRide = rideAlong;
				if (!acceptSquadRide && rcbot_empires_squad_ride_along.GetBool() && driver > 0 &&
					driver <= gpGlobals->maxClients && !isEmpiresEngineerClass() &&
					!(client > 0 && EmpiresLawlietIsCrew(team, client)) &&
					!commanderDutyBlocksSideTasks() && m_buildAssign.stage == 0)
				{
					edict_t* drvE = engine->PEntityOfEntIndex(driver);
					const int ch = EmpiresVehicleReadInt(this, vehicle, "m_iChassis", -1);
					int mySq = 0, drvSq = 0;
					if (drvE != nullptr && !drvE->IsFree() && CClassInterface::getTeam(drvE) == team &&
						EmpiresHumanFeel::ChassisTotalSeats(ch) >= 2 &&
						readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySq) &&
						readEmpiresEntityIntProperty(drvE, "m_iSquad", drvSq) &&
						mySq > 0 && mySq == drvSq)
					{
						v.squadRideAlong = true;
						v.hornDriverUserId = engine->GetPlayerUserId(drvE);
						acceptSquadRide = true;
					}
				}
				if (acceptSquadRide)
				{
					// TODO 11 / 3.11 / 75: Boarded friendly multi-seat vehicle as a passenger — stay seated until hotspot/combat/goal.
					const int chassis = EmpiresVehicleReadInt(this, vehicle, "m_iChassis", -1);
					const bool isCarpool = !isHorn && v.laneCarpool;
					RCBOT_DIAG("[RCBOT2] %s boarded userid=%d veh=%d driver=%d chassis=%d\n",
						isCarpool ? "lane-carpool" : (isHorn ? "horn-board" : "squad-ride"),
						userId, v.vehicleIndex, driver, chassis);
					stopMoving();
					v.stage = EmpiresVehicleStage::NONE;
					v.stageUntil = 0.0f;
					v.passengerSeat = inVehicle;
					v.passengerSince = now;
					v.hornStationarySince = 0.0f;
					v.lastVehicleOrigin = CBotGlobals::entityOrigin(vehicle);
					v.lastSampleTime = now;
					v.nextDecision = now + 0.5f;
					return true;
				}
				// Not the driver seat: leave again and give up on this one. The reset used to wipe the
				// IN_USE button, so the bot stayed seated and planned on foot from the seat origin
				// (TODO 3.4b, run 132330); GIVE_UP_EXIT presses USE until the bot is out.
				RCBOT_DIAG("[RCBOT2] vehicle not-driver-seat userid=%d vehicle=%d\n", userId, v.vehicleIndex);
				v.nextAction = now;
				setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 3.0f);
				return true;
			}
			v.hornRideAlong = false;
			v.squadRideAlong = false;
			v.laneCarpool = false;
			v.carpoolGoalValid = false;
			v.carpoolBestGoalDist = 1.0e9f;
			stopMoving();
			v.lastVehicleOrigin = CBotGlobals::entityOrigin(vehicle);
			v.lastSampleTime = now;
			v.slowSince = 0.0f;
			v.ramming = false;
			setEmpiresVehicleStage(EmpiresVehicleStage::DRIVING, 0.0f);
			return true;
		}
		int driver = -1;
		const bool hasDriver = readEmpiresEntityHandleProperty(vehicle, "m_hPassengers", 0, driver) && driver >= 0;
		if (rideAlong)
		{
			const bool isCarpool = !isHorn && v.laneCarpool;
			const float rideCd = isCarpool ?
				EmpiresHumanFeel::kLaneCarpoolCooldownSeconds :
				EmpiresHumanFeel::kSquadRideCooldownSeconds;
			if (!hasDriver)
			{
				if (v.squadRideAlong)
					v.squadRideCooldownUntil = now + rideCd;
				resetEmpiresVehicle(isCarpool ? "lane-carpool-no-driver" :
					(isHorn ? "horn-no-driver" : "squad-no-driver"), 4.0f);
				return true;
			}
			const int totalSeats = EmpiresHumanFeel::ChassisTotalSeats(EmpiresVehicleReadInt(this, vehicle, "m_iChassis", -1));
			int freeSeats = 0;
			for (int s = 1; s < totalSeats; ++s)
			{
				int occ = -1;
				if (readEmpiresEntityHandleProperty(vehicle, "m_hPassengers", s, occ) && occ <= 0)
					++freeSeats;
			}
			if (freeSeats <= 0)
			{
				if (v.squadRideAlong)
					v.squadRideCooldownUntil = now + rideCd;
				resetEmpiresVehicle(isCarpool ? "lane-carpool-full" :
					(isHorn ? "horn-vehicle-full" : "squad-vehicle-full"), 4.0f);
				return true;
			}
		}
		else if (hasDriver)
		{
			resetEmpiresVehicle("driver-seat-taken", 5.0f);
			return true;
		}
		const Vector center = EntityCenter(vehicle);
		const Vector nearest = NearestOnVehicle(vehicle, getEyePosition());
		const float distance = Dist2D(getOrigin(), center);
		const float hullDist = (nearest - getEyePosition()).Length2D();
		const float rideAbortDist = isHorn ? EmpiresHumanFeel::kHornBoardAbortDist :
			(v.laneCarpool ? EmpiresHumanFeel::kLaneCarpoolAbortDist : (EmpiresHumanFeel::kSquadRideRainbowMaxDist + 200.0f));
		if (rideAlong && distance > rideAbortDist)
		{
			const bool isCarpool = !isHorn && v.laneCarpool;
			RCBOT_DIAG("[RCBOT2] stall-escalate who=%s userid=%d stage=2 reason=vehicle-left dist=%.0f\n",
				isCarpool ? "lane-carpool" : (isHorn ? "horn-board" : "squad-ride"), userId, distance);
			if (v.squadRideAlong)
				v.squadRideCooldownUntil = now + (isCarpool ?
					EmpiresHumanFeel::kLaneCarpoolCooldownSeconds :
					EmpiresHumanFeel::kSquadRideCooldownSeconds);
			resetEmpiresVehicle(isCarpool ? "lane-carpool-left" :
				(isHorn ? "horn-vehicle-left" : "squad-vehicle-left"), 4.0f);
			return true;
		}
		if (v.stage == EmpiresVehicleStage::APPROACH)
		{
			if (rideAlong)
				requestEmpiresForwardSprint(0.6f);
			if (distance > kEnterDistance && hullDist > 95.0f)
			{
				if (distance > (rideAlong ? 250.0f : 400.0f) && RCBotNavMesh::IsLoaded())
				{
					const bool movedGoal = rideAlong && Dist2D(nearest, v.hornRouteGoal) > 120.0f;
					if (m_pSchedules == nullptr || m_pSchedules->isEmpty() || movedGoal)
					{
						if (now >= v.nextAction)
						{
							v.nextAction = now + (rideAlong ? 1.2f : 2.0f);
							v.hornRouteGoal = nearest;
							clearNavigationAttemptCooldownForStartAnchorRetry();
							requestNavigation(nearest, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0);
						}
					}
				}
				else
					setMoveTo(nearest);
				return true;
			}
			haltEmpiresFootLocomotion("vehicle-entering");
			v.useTries = 0;
			v.nextAction = now;
			setEmpiresVehicleStage(EmpiresVehicleStage::ENTERING, 8.0f);
		}
		// ENTERING: look at the vehicle body (not the bloated OBB corner) and tap use.
		VectorAngles(center - getEyePosition(), v.view);
		v.view.x = EmpiresActionArbitration::NormalizePitchDeg(v.view.x);
		v.view.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(v.view.y);
		v.view.z = 0.0f;
		m_vViewAngles = v.view;
		setLookVector(center);
		setLookAtTask(LOOK_VECTOR, 0.5f);
		if (distance > kEnterDistance + 120.0f && hullDist > 160.0f)
		{
			setEmpiresVehicleStage(EmpiresVehicleStage::APPROACH, 30.0f);
			return true;
		}
		if (distance > 110.0f || hullDist > 16.0f)
			v.forward = kMaxMove * 0.5f; // creep closer while trying
		if (now >= v.nextAction)
		{
			v.buttons = IN_USE;
			v.nextAction = now + 0.6f;
			++v.useTries;
		}
		return true;
	}


	return false;
}

bool CBotEmpires::tickEmpiresVehicleFactoryExit(EmpiresVehicleTickContext& ctx)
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
	const Vector& driveTo = ctx.driveTo;
	const bool turnTest = ctx.turnTest;

	// -------- follow a navmesh route unless the goal is close and in sight
	// A new vehicle stands in the factory bay, inside the factory's box. Planned from there, the
	// building detour ran along the factory side into a gap between crates and a tower instead of
	// out of the bay (human test 15.11., run 20261115-125702, stuck at (1708 9688)). Drive
	// straight until clear of this factory's rotated bounds. Nearby buildings still block the
	// driving hull, but their margins must not extend the straight leg into the Canyon crater.
	const float factoryExitPad = v.width * 0.5f + 112.0f;
	if (!v.exitChecked && !v.commanderCV)
	{
		v.exitChecked = true;
		edict_t* exitFactory = v.factory.get();
		if (!InFactoryBounds(exitFactory, origin))
		{
			// A bot taking over a vehicle in a bay did not necessarily buy it.
			Vector factoryOrigin;
			int factoryTeam = -1;
			exitFactory = nullptr;
			findEmpiresVehicleFactory(team, exitFactory, factoryOrigin, factoryTeam);
		}
		if (InFactoryBounds(exitFactory, origin))
		{
			v.factory = exitFactory;
			const Vector dir = YawDir(heading);
			for (float d = 200.0f; d <= 2200.0f; d += 50.0f)
			{
				const Vector p = origin + dir * d;
				if (!DriveLineClear(origin, p, v.width * 0.5f))
					break;
				v.exitPoint = p;
				if (!InFactoryBounds(exitFactory, p, factoryExitPad))
					break;
			}
			if (Dist2D(origin, v.exitPoint) >= 200.0f)
			{
				v.exitUntil = now + 6.0f + Dist2D(origin, v.exitPoint) / 150.0f;
				RCBOT_DIAG("[RCBOT2] vehicle factory-exit start userid=%d veh=%d from=(%.0f %.0f) to=(%.0f %.0f) dist=%.0f clear=%d\n",
					userId, v.vehicleIndex, origin.x, origin.y, v.exitPoint.x, v.exitPoint.y, Dist2D(origin, v.exitPoint),
					InFactoryBounds(exitFactory, v.exitPoint, factoryExitPad) ? 0 : 1);
			}
		}
	}
	if (v.exitUntil > 0.0f)
	{
		const bool clear = !InFactoryBounds(v.factory.get(), origin, factoryExitPad);
		// Check beyond the exit before accelerating down the ramp. On Palmbay a vehicle that
		// started braking only once clear of the bay was already too fast to stay on the plateau.
		const bool dropBeyondExit = !SafeHeading(v.exitPoint, heading, 950.0f);
		const bool clearedAtSafeSpeed = clear && (!dropBeyondExit || forwardSpeed <= 120.0f);
		if (clearedAtSafeSpeed || now >= v.exitUntil)
		{
			RCBOT_DIAG("[RCBOT2] vehicle factory-exit end userid=%d reason=%s dist=%.0f pos=(%.0f %.0f)\n", userId,
				clearedAtSafeSpeed ? "reached" : "timeout", Dist2D(origin, v.exitPoint), origin.x, origin.y);
			if (team >= 0 && team < EmpiresTeamEconomy::kTeams)
				EmpiresTeamEconomy::ReleaseFactoryBay(EmpiresTeamEconomy::Team(team).factoryBay, userId, now, true);
			v.exitUntil = 0.0f;
			v.nextReplan = 0.0f;
		}
		else
		{
			if (team >= 0 && team < EmpiresTeamEconomy::kTeams && v.factoryIndex > 0)
				EmpiresTeamEconomy::RefreshFactoryBay(EmpiresTeamEconomy::Team(team).factoryBay, v.factoryIndex, userId, now);
			// Normal route arrival and steering must wait until the vehicle clears the factory.
			const float look = (std::max)(160.0f, speed * 0.6f);
			const bool safe = SafeHeading(origin, heading, look) &&
				DriveLineClear(origin, origin + YawDir(heading) * look, v.width * 0.5f);
			v.forward = safe && speed < 400.0f ? kMaxMove : 0.0f;
			if (dropBeyondExit)
				v.forward = forwardSpeed > 160.0f || clear ? -kMaxMove :
					(safe && forwardSpeed < 120.0f ? kMaxMove * 0.35f : 0.0f);
			v.side = 0.0f;
			v.buttons = safe ? 0 : 0x08000000;
			// Reverse is locked right after the spawn: on a downhill exit toward a drop only the handbrake stops it.
			if (rcbot_empires_vehicle_edge_handbrake.GetBool() && dropBeyondExit && v.forward < 0.0f && forwardSpeed > 60.0f)
				v.buttons |= 0x08000000;
			v.view = QAngle(0, heading, 0);
			if (now >= v.nextLog)
			{
				v.nextLog = now + 2.0f;
				RCBOT_DIAG("[RCBOT2] vehicle factory-exit drive userid=%d pos=(%.0f %.0f %.0f) heading=%.0f speed=%.0f fwd=%.0f safe=%d drop_ahead=%d\n",
					userId, origin.x, origin.y, origin.z, heading, speed, v.forward, safe ? 1 : 0, dropBeyondExit ? 1 : 0);
				if (rcbot_empires_debug_log.GetBool())
					LogFactoryExitHull(userId, m_pEdict, vehicle, origin, heading, look,
						"factory-exit", nullptr, nullptr, nullptr, nullptr, ctx.chassis);
			}
			return true;
		}
	}
	// Wave 3 (Task 3): Straight drive-off from the repair pad platform along an open exit axis
	// so Medium/Heavy tanks clear the pad walls/crane cleanly before turning onto a navmesh route.
	if (v.padExitUntil > 0.0f && !v.retreating && !v.commanderCV)
	{
		const float distFromPad = Dist2D(origin, v.padExitCenter);
		const float exitYaw = RAD2DEG(std::atan2(v.padExitDir.y, v.padExitDir.x));
		const float moveYaw = v.padExitReverse ? NormalizeYaw(heading + 180.0f) : heading;
		const bool safeExit = SafeHeading(origin, moveYaw, 240.0f);
		if (distFromPad >= v.padExitClearDist || now >= v.padExitUntil || !safeExit)
		{
			RCBOT_DIAG("[RCBOT2] vehicle pad-exit end userid=%d veh=%d reason=%s dist=%.0f\n",
				userId, v.vehicleIndex,
				distFromPad >= v.padExitClearDist ? "cleared" : (!safeExit ? "edge" : "timeout"), distFromPad);
			v.padExitUntil = 0.0f;
			v.padExitStation = -1;
			v.nextReplan = 0.0f;
		}
		else
		{
			// Steer gently to track the pad centerline without pivoting into the side walls.
			const Vector alongTarget = v.padExitCenter + v.padExitDir * (distFromPad + 260.0f);
			const float wantYaw = YawTo(origin, alongTarget);
			const float steerErr = v.padExitReverse
				? NormalizeYaw(NormalizeYaw(wantYaw + 180.0f) - heading)
				: NormalizeYaw(wantYaw - heading);
			float padSide = (std::max)(-0.55f, (std::min)(0.55f, -steerErr / 35.0f)) * kMaxMove;
			if (v.padExitReverse)
				padSide = -padSide;
			const float absSpd = std::fabs(forwardSpeed);
			v.forward = v.padExitReverse
				? (forwardSpeed < -240.0f ? 0.0f : -kMaxMove * 0.85f)
				: (absSpd < 260.0f ? kMaxMove * 0.85f : 0.0f);
			v.side = padSide;
			v.buttons = 0;
			v.view = QAngle(0, exitYaw, 0);
			return true;
		}
	}
	// Run the same throttle and steering sequence in both modes. Use the real
	// driver input path and stop sampling before handing control back to the bot.

	return false;
}
