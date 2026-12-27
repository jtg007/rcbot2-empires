#ifndef _BOT_EMPIRES_H_
#define _BOT_EMPIRES_H_

#include "bot.h"
#include "bot_empires_look_logic.h"
#include "bot_empires_combat_aim.h"
#include "bot_empires_skirmish_logic.h"
#include "bot_empires_team_intel.h"
#include "bot_empires_vehicle_aim.h"
#include "bot_empires_threat_map.h"
#include "bot_empires_capture_retry.h"
#include "bot_empires_anti_vehicle.h"
#include "bot_empires_build_request.h"
#include "bot_empires_commander_economy.h"
#include "bot_empires_engineer_surface.h"
#include "bot_empires_map_brush.h"
#include "bot_empires_placement_fallback.h"
#include "bot_empires_vehicle_loadout.h"
#include "bot_empires_vehicle_context_steer.h"
#include "bot_empires_vehicle_push_contract.h"
#include "bot_empires_vehicle_flag_capture.h"
#include "bot_empires_vehicle_clearance.h"
#include "bot_empires_vehicle_retreat.h"
#include "bot_empires_vehicle_corridor.h"
#include "bot_empires_vehicle_highway.h"
#include "bot_empires_vehicle_kturn.h"
#include "bot_empires_vehicle_escape.h"
#include "bot_empires_vehicle_quarantine.h"
#include "bot_empires_vehicle_control.h"
#include "bot_empires_human_feel.h"
#include "bot_empires_squad_doctrine.h"
#include "bot_empires_combat_relevance.h"
#include "bot_empires_combat_telemetry.h"
#include "bot_empires_start_anchor_recovery.h"
#include "bot_empires_commander_order_adapter.h"
#include "bot_empires_leader_actuation.h"
#include "bot_empires_vacancy_revive.h"
#include "bot_empires_priority.h"
#include "bot_empires_action_owner.h"
#include "bot_empires_perf_cache.h"
#include "bot_navigator.h"
#include "bot_navmesh_api.h"
#include "bot_squad_order_recipient.h"

#include <string>
#include <utility>
#include <vector>

constexpr int EMP_TEAM_NF = 2;
constexpr int EMP_TEAM_BE = 3;

constexpr int EMP_CLASS_SCOUT = 0;
constexpr int EMP_CLASS_RIFLEMAN = 1;
constexpr int EMP_CLASS_GRENADIER = 2;
constexpr int EMP_CLASS_ENGINEER = 3;

// Normal Empires bots use the same public spawn-selection path as a real
// client. The final confirmation is kept as a separate, bounded state so the
// generic bot AI cannot send movement or combat input before the game reports
// LIFE_RESPAWNABLE.
enum class EmpiresNormalSpawnState
{
	IDLE,
	SPAWNPOINT_REQUESTED,
	WAITING_FOR_RESPAWNABLE,
	ATTACK_FRAME_1,
	ATTACK_FRAME_2,
	RELEASE_FRAME,
	OBSERVING_RESULT,
	COMPLETE,
	FAILED
};

// A narrowly requested normal-path mortar action.  This is not tactical
// selection: it only exposes the already verified first-shot protocol after
// an explicit development command requests it.
enum class EmpiresMortarActionState
{
	IDLE,
	WAITING_FOR_ACTIVE,
	WAITING_FOR_READY,
	ATTACK_SUBMITTED,
	OBSERVING_TRAJECTORY,
	OBSERVING_RESULT,
	COMPLETE,
	FAILED
};

// Development-only proof that the current Empires engineer kit can repair a
// friendly building through the normal weapon/input path.  This is an
// explicit one-shot action, not Engineer role AI or generic weapon policy.
enum class EmpiresEngineerRepairActionState
{
	IDLE,
	WAITING_FOR_ACTIVE,
	REPAIRING,
	COMPLETE,
	FAILED
};

// Development-only proof of the current Engineer-kit construction path. This
// owns one bounded selection/aim/primary-input window and never participates
// in normal Engineer role selection or build policy.
enum class EmpiresEngineerBuildActionState
{
	IDLE,
	WAITING_FOR_ACTIVE,
	WAITING_FOR_SELECTION,
	ATTACK_SUBMITTED,
	OBSERVING_RESULT,
	COMPLETE,
	FAILED
};

// Development-only proof of the current Empires EngineerCrate interaction.
// The action uses normal weapon selection and IN_USE input; it does not write
// ammo, player state or crate state and is not an autonomous resupply policy.
enum class EmpiresEngineerResupplyActionState
{
	IDLE,
	WAITING_FOR_ACTIVE,
	USING_SOURCE,
	OBSERVING_RESULT,
	COMPLETE,
	FAILED
};

// Development-only proof for one normal Empires infantry-mine throw.  Mine
// recognition remains outside generic weapon scoring; this state is entered
// only by an explicit bounded test command.
enum class EmpiresMineActionState
{
	IDLE,
	WAITING_FOR_ACTIVE,
	WAITING_FOR_READY,
	ATTACK_SUBMITTED,
	OBSERVING_RESULT,
	OBSERVING_DEPLOY,
	OBSERVING_TRIGGER,
	COMPLETE,
	FAILED
};

// Development-only proof of the current Empires binocular primary-attack
// protocol.  This owns one bounded select/aim/attack window only; Scout role
// policy and the already verified quick-spot bridge remain separate.
enum class EmpiresScoutBinocularActionState
{
	IDLE,
	WAITING_FOR_ACTIVE,
	AIMING,
	ATTACK_SUBMITTED,
	OBSERVING_RESULT,
	COMPLETE,
	FAILED
};

struct EmpiresVehicleTickContext;

// Production vehicle use (bot_empires_vehicle.cpp): buy at the team's vehicle
// factory, enter, drive with edge avoidance, fight, run over infantry.
// reverse-engineering/notes/vehicle-driving.md has the game facts.
enum class EmpiresVehicleStage
{
	NONE, GOTO_FACTORY, BUYING, WAIT_SPAWN, APPROACH, ENTERING, DRIVING,
	STUN_EXIT, STUN_THROW, GIVE_UP_EXIT, REPAIR_ASSIST
};

int EmpiresVehicleDebugScaleHealth(float factor, const float* sideFactors);

// Called on map change: expiry times count in curtime and entries are keyed by entity index.
void EmpiresTurretBuildLevelReset();
void EmpiresDeployablesLevelReset();
int EmpiresPlayerTurretRestrict(edict_t* player);
void EmpiresReviveLevelReset();
void EmpiresVehicleLevelReset();
void EmpiresCommanderEconomyLevelReset();
void EmpiresBuildRequestLevelReset(); // bot_empires_build_request.cpp
void EmpiresObjectiveLevelReset();
void EmpiresSquadTimersLevelReset(); // bot_empires.cpp
void EmpiresReleaseDoorButtonClaim(int userId);
void EmpiresEngibotLevelReset(); // bot_empires_engibot.cpp
bool EmpiresIsEngibot(const edict_t* player);
bool EmpiresEngibotHasPendingBuildingWork(const class CBotEmpires* bot, int team); // bot_empires_engibot.cpp
bool EmpiresTeamDirectorBaseAlertActive(int team); // bot_empires_team_director.cpp
float EmpiresTeamDirectorVehicleBuyWait(int team, bool ready, bool reset); // bot_empires_team_director.cpp
// TODO 8.2: player_death of any player (bot_events.cpp); remembers teammates killed by the enemy.
void EmpiresNoteFriendlyDeath(edict_t* victim, edict_t* attacker);
// TODO 8.3: a connected human player (not a bot) with this userid / edict (bot_empires_heal.cpp).
bool EmpiresIsHumanUserId(int userId);
bool EmpiresIsHuman(edict_t* player);
// Test only (rcbotd empires_test_near_death): a death of `team` at `at`, killed from `threat`.
void EmpiresInjectNearDeath(int team, const Vector& at, const Vector& threat);
void EmpiresCommanderOrdersLevelReset(); // bot_empires_commander_orders.cpp
bool EmpiresCommanderOrderIsOurs(int team, int client); // bot_empires_commander_orders.cpp
bool EmpiresOrderIsFromSquadLeader(edict_t* e);         // bot_empires_commander_orders.cpp (+0x152d)
// Wave 6: unified human chat commands (!sl, revive, ammo, vehicle handover) & comm kick vote.
void EmpiresHandleHumanChatCommand(edict_t* speaker, const char* text, bool teamOnly);
bool EmpiresDispatchServerClientCommand(edict_t* player, const char* cmdLine);
void EmpiresRecordHumanCommKickVote(edict_t* voter);
void EmpiresRecordHumanHorn(edict_t* driver); // TODO 11: bot_empires_vehicle.cpp
bool EmpiresIsCommVoteOutHoldoff(int team, float now);
void EmpiresRequestVehicleHandover(int vehicleEntIndex, int humanUserId, float now);
bool EmpiresConsumeVehicleHandoverRequest(int vehicleEntIndex, float now);
bool EmpiresVehicleHandoverIgnored(int vehicleEntIndex, float now);
void EmpiresMarkVehicleHandoverIgnored(int vehicleEntIndex, float now);
bool EmpiresBotIsClearingWreck(const class CBot* bot, const edict_t* vehicle);

// 3.10b step 3: a vehicle's or infantry player's "I need ammo" call (emp_menu_command 29 / 14),
// or a proactive pass-by engineer ammo drop, one slot per target (up to kEmpiresAmmoRequestSlots
// per team); an engineer walks over and places a supply crate (bot_empires_ammo_crate.cpp).
void EmpiresRecordInfantryAmmoCall(edict_t* player, int targetEntIdx = -1);
void EmpiresAmmoResupplyLevelReset();
void EmpiresRecordHumanMedicCall(edict_t* player);
void EmpiresRecordHumanRepairCall(edict_t* player);
void EmpiresRecordHumanVehicleSpot(edict_t* spotter, int targetEntIdx, int menuId = 19);
bool EmpiresIsVehicleHumanSpotted(int friendlyTeam, edict_t* vehicle);
bool EmpiresTryTacticalCallout(int team, EmpiresHumanFeel::CalloutKind kind, float now);
struct EmpiresAmmoRequest
{
	bool infantry = false;
	bool proactive = false;
	int ammoType = -1;
	int reserveBefore = -1;
	int vehicle = -1;
	int driverUserId = -1;
	float createdAt = 0.0f;
	float until = 0.0f;
	int engineerUserId = -1;
	float claimUntil = 0.0f;
	float claimDist = 1.0e9f;
	int claimStage = 0;
	int preferredEngineerUserId = -1;
	float preferredUntil = 0.0f;
};
constexpr int kEmpiresAmmoRequestSlots = 6;
// The team's call slots (kEmpiresAmmoRequestSlots); a slot is live while vehicle > 0 and curtime <= until.
EmpiresAmmoRequest* EmpiresAmmoRequests(int team);
// The live slot of this vehicle; with create, a free (or the oldest) slot, reset, when it has none.
EmpiresAmmoRequest* EmpiresAmmoRequestForVehicle(int team, int vehicle, bool create);
void EmpiresAmmoRequestClear(int team, int vehicle);

constexpr int kManeuverPassableSlots = 4;

struct EmpiresVehicleBrain
{
	EmpiresVehicleStage stage = EmpiresVehicleStage::NONE;
	MyEHandle vehicle;
	MyEHandle factory;
	MyEHandle target;
	int vehicleIndex = -1;
	int factoryIndex = -1;
	bool buyInPlace = false;
	bool preserveCustomLoadout = false; // Wave 6: human Guard-assigned empty tank keeps custom weapons/armor/engine
	int guardDriveAckVeh = -1;          // Wave 6: last vehicle entity index acknowledged with vocal Roger
	float humanPassengerSince = 0.0f;   // Wave 6: when a human first entered passenger seat 1..7
	bool hornRideAlong = false;         // TODO 11: riding/boarding human-driven vehicle after horn
	bool squadRideAlong = false;        // TODO 3.11 / TODO 75: riding/boarding friendly multi-seat vehicle
	bool laneCarpool = false;           // TODO 75: team-wide lane carpooling (3 s pickup brake, near-goal/diverged exit)
	int hornDriverUserId = -1;          // TODO 11 / 3.11 / 75: userid of the driver we boarded for
	float hornStationarySince = 0.0f;   // TODO 11 / 3.11 / 75: time vehicle has been stationary (< 45 HU/s) while riding
	float squadRideCooldownUntil = 0.0f;// TODO 3.11 / 75: cooldown after disembarking/aborting a ride
	float nextRideScan = 0.0f;          // TODO 75: 0.5 s scan cadence for passing friendly lane vehicles
	Vector hornRouteGoal = Vector(0, 0, 0); // TODO 11 / 3.11 / 75: last navmesh destination while chasing moving vehicle
	Vector carpoolGoal = Vector(0, 0, 0);   // TODO 75: saved bot objective when boarding a lane-carpool vehicle
	bool carpoolGoalValid = false;
	float carpoolBestGoalDist = 1.0e9f;
	int activeCannonWeaponId = 12;      // Wave 7: active cannon weapon ID for exact ballistics
	int activeMissileWeaponId = 27;     // Wave 7: active missile weapon ID for exact ballistics
	int purchaseStep = 0;
	EmpiresVehicleLoadout::Loadout purchaseLoadout;
	EmpiresVehicleLoadout::Loadout refitLoadout;
	float factoryProbeAt = 0.0f; // diagnostic: log the factory state once in WAIT_SPAWN
	std::vector<Vector> factoryRoute; // corners around the factory to its ramp
	std::size_t factoryRouteIndex = 0;
	float nextAction = 0.0f;
	float stageUntil = 0.0f;
	float cooldownUntil = 0.0f;
	float buyRollCooldownUntil = 0.0f; // Wave 4b: 45-60 s skip_infantry cooldown after negative buy-roll
	float nextEmptyLog = 0.0f;
	float deferredSince = 0.0f; // richer-buyer wait start (5.5a), bounded to 30 s
	Vector walkFrom = Vector(0, 0, 0); // GOTO_FACTORY: position at the last progress check
	int walkRequests = 0;       // GOTO_FACTORY: navigation requests (diagnostic)
	int cornerWalkRequests = 0; // Wave 3: retries for the current VF corner waypoint
	float walkCheckAt = 0.0f;   // next progress check (a walk that still closes in gets more time)
	float walkBestFactory = 0.0f; // GOTO_FACTORY: nearest 2D distance to the factory so far
	float walkBestAt = 0.0f;      // ... and when it was reached (moving-away check over 60 s)
	int walkAwayReplans = 0;      // moving-away escalations in this walk
	float nextDecision = 0.0f;
	int failures = 0;
	int useTries = 0;
	std::vector<int> baseline;
	// Driving state.
	Vector lastVehicleOrigin = Vector(0, 0, 0);
	float lastSampleTime = 0.0f;
	Vector velocity = Vector(0, 0, 0);
	float turnTestStart = 0.0f;
	float turnTestNextSample = 0.0f;
	float turnTestHeading = 0.0f;
	int turnTestMode = 0;
	float slowSince = 0.0f;
	float reverseUntil = 0.0f;
	float reverseSide = 0.0f;
	// rcbot_empires_vehicle_push_free: longer throttle and longer reverse out of a stuck
	float reverseAt = 0.0f;      // > 0: this reverse ends early once it gained kReverseFreeDist
	Vector reverseOrigin = Vector(0, 0, 0);
	float pushUntil = 0.0f;      // full throttle forward
	float pushSide = 0.0f;
	Vector pushOrigin = Vector(0, 0, 0);
	EmpiresContextSteer::PivotWatch pivotWatch;
	EmpiresContextSteer::ThrottleCrawlWatch throttleCrawlWatch; // TODO 48: throttle-vs-speed crawl stall watch
	EmpiresContextSteer::BackTurnWatch backTurnWatch;
	EmpiresVehicleHighway::LaneDriveState laneDrive;           // Wave 4 (TODO 77): steering slew damping & lane-pass log debounce
	int stuckReverses = 0;
	bool clearBeforeExit = false; // 3.26 (3b): backed clear once before giving up
	int passengerSeat = -1;       // seated as passenger (APC spawn): sampled vehicle for the speed check
	bool passengerExit = false;   // GIVE_UP_EXIT started as passenger: short cooldown after leaving
	float passengerSince = 0.0f;  // first seen in this passenger seat
	float passengerHullAt = 0.0f; // TODO 30b: 2-s hull window of the seat while riding
	float passengerHull = -1.0f;
	float exitSince = 0.0f;       // GIVE_UP_EXIT start: escalate when the exit stays blocked
	int exitStep = 0;             // 0 = USE only, 1.. = seat change / nudge tried
	float exitNudgeUntil = 0.0f;  // after taking the driver seat: drive a little to free an exit point
	float movingSince = 0.0f;
	int abandonedVehicle = -1;
	float abandonedUntil = 0.0f;
	float nextTargetPick = 0.0f;
	float aimSince = 0.0f;
	float nextLog = 0.0f;
	float nextStandScan = 0.0f;   // failed factory stand-spot scan: next try (25 ms per scan, was every frame)
	Vector goal = Vector(0, 0, 0);
	bool goalValid = false;
	// Navmesh route to the drive goal (vehicle path search).
	std::vector<Vector> route;
	std::vector<Vector> routePrecise; // tight-lane approach/entry points (reach closely, no lookahead past)
	float preciseSince = 0.0f;
	std::size_t preciseIndex = static_cast<std::size_t>(-1);
	std::vector<unsigned int> routeAreas;
	std::size_t routeIndex = 0;
	float wallBrakeUntil = 0.0f;
	float nextWallCheck = 0.0f; // rcbot_empires_vehicle_wall_ahead
	Vector routeGoal = Vector(0, 0, 0);
	float nextReplan = 0.0f;
	float nextAdvanceLog = 0.0f;
	float nextTightLog = 0.0f;          // "vehicle tight" diagnostic beside walls
	// rcbot_empires_vehicle_context_steer
	float ctxNextEval = 0.0f;
	float ctxNextLog = 0.0f;
	float ctxYaw = 0.0f;
	int ctxSlot = -1;                   // -1 route yaw kept, -2 all forward blocked
	float ctxPrevYaw = 0.0f;
	bool ctxHasPrev = false;
	std::size_t ctxNarrowIndex = static_cast<std::size_t>(-1);
	std::size_t ctxNarrowRouteSize = 0;
	Vector ctxNarrowAt = Vector(0, 0, 0);
	float ctxNarrowAtTime = -10.0f;
	Vector ctxNarrowOrigin = Vector(0, 0, 0);
	bool ctxNarrow = false;
	std::size_t ctxGateRouteIndex = static_cast<std::size_t>(-1);
	Vector ctxGatePoint = Vector(0, 0, 0);
	float ctxAxis = 0.0f;
	float ctxGateFree = 0.0f;
	EmpiresPerf::VehicleLookaheadCacheEntry ctxLookCache;
	float nextManeuver = 0.0f;
	float maneuverRecoverUntil = 0.0f;
	float maneuverSteer = 0.0f;
	float maneuverSpeed = 0.0f; // signed, zero means stop
	int maneuverBlocker = -1;
	float nextManeuverBlockLog = 0.0f;
	// Committed detour around an entity on the route: drive beside it, then to an exit point behind it.
	bool detourActive = false;
	int detourStage = 0; // 0 beside the obstacle, 1 exit point
	int detourEntity = -1;
	Vector detourPoint = Vector(0, 0, 0);
	Vector detourExit = Vector(0, 0, 0);
	Vector detourDir = Vector(1, 0, 0);
	float detourUntil = 0.0f;
	// Entities the vehicle overlapped while rolling on: not obstacles for it (expire after 20 s).
	int maneuverPassable[kManeuverPassableSlots] = {-1, -1, -1, -1};
	float maneuverPassableUntil[kManeuverPassableSlots] = {0.0f, 0.0f, 0.0f, 0.0f};
	bool maneuverValid = false;
	// Leaving the factory: straight out of the bay before the first route (human test 15.11.).
	bool exitChecked = false;
	Vector exitPoint = Vector(0, 0, 0);
	float exitUntil = 0.0f;
	// Inside the bay every route search fails on the own factory; such a result says nothing about the goal.
	bool LeftFactoryBay() const { return exitChecked && exitUntil <= 0.0f; }
	bool routeFailed = false;
	bool routePartial = false; // route ends at the reachable area nearest the goal
	int routeResult = -1;
	float width = 0.0f;
	float waterDepth = 0.0f; // deepest water the body centre stays dry in (0 = not measured)
	int chassis = -1;
	float clearanceHeight = 0.0f; // verified hull+turret height + safety pad above ground (EmpiresVehicleClearance)
	EmpiresVehicleClearance::OverhangWatch overhang;
	float bailLogAt = 0.0f; // diagnosis: log the bot's position after a bail-out (0.3 s, 1 s, 3 s)
	int bailLogStep = 0;
	float stageSince = 0.0f; // curtime of the last stage change (bail-out waits 1 s after boarding)
	// Damage: retreat to a repair station or the base and call engineers.
	float maxHealth = 0.0f;
	int armorMaxSeen[4] = {0, 0, 0, 0};
	int armorPlate = 0; // m_iMaxArmorHealth the maxima above belong to
	int worstSide = -1;
	float nextFaceLog = 0.0f;
	// Engineer: side of the vehicle being worked on and when it last improved.
	int assistSide = -1;
	float assistLastTotal = -1.0f;
	float assistLastRise = 0.0f;
	float assistWinAt = 0.0f;        // 1-s progress window: kit mending vs. passive armor regen
	float assistWinHull = 0.0f;
	float assistWinArmor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	Vector assistWalkFrom = Vector(0, 0, 0);
	float assistWalkSince = 0.0f;
	bool assistOverride = false;
	float lastHealth = 0.0f;
	float apcHitWinAt = 0.0f;      // TODO 30 APC flee: 5-s damage window start
	float apcHitWinTotal = -1.0f;
	float apcArmorFleeStart = 0.0f; // Playtest 10.12.: proactive APC flee when alone near enemy tank
	float apcArmorFleeUntil = 0.0f;
	float apcArmorScanNext = 0.0f;
	int apcArmorFleeThreatEnt = -1;
	bool retreating = false;
	bool parkValid = false;
	bool homeParkValid = false;
	// Wave 3: initial reverse disengage from combat (front armor facing threat) and straight
	// drive-off from the repair pad platform so Medium/Heavy tanks never pivot into pad walls.
	float retreatReverseUntil = 0.0f;
	Vector retreatReverseStart = Vector(0, 0, 0);
	Vector retreatThreatPos = Vector(0, 0, 0);
	bool retreatThreatValid = false;
	int padExitStation = -1;
	float padExitUntil = 0.0f;
	Vector padExitCenter = Vector(0, 0, 0);
	Vector padExitDir = Vector(1, 0, 0);
	float padExitClearDist = 350.0f;
	bool padExitReverse = false;
	// Commander drives the CV from the driver seat (still commander): to a goal
	// set by the commander economy; no retreat, no weapons.
	bool commanderCV = false;
	bool testHumanHoldLogged = false; // TODO K9 test hold logged once per vehicle brain
	EmpiresHumanFeel::HumanVehicleRepairHoldState humanRepairHold; // TODO 8.3: pause while a human repairs us
	EmpiresHumanFeel::HumanPickupWaitState humanPickupWait;        // TODO 8.3: pause for an approaching human passenger
	EmpiresHumanFeel::SquadPickupWaitState squadPickupWait;        // TODO 3.11a: brief pause for an approaching squad passenger
	float gateQueueYieldSince = 0.0f;                              // TODO 3.16b: unidirectional moving-leader gate queue yield
	float gateQueueYieldCooldownUntil = 0.0f;                      // TODO 3.16b: cooldown after max gate yield cap
	Vector cvGoal = Vector(0, 0, 0);
	float cvArrive = 300.0f;
	bool cvArrived = false;
	const char* cvEnd = nullptr;
	// Net progress of the drive: best distance to cvGoal and best remaining route length since
	// cvProgressAt; neither improving for a while ends the drive (stall-escalate).
	float cvBestGoal = 1.0e9f;
	float cvBestRoute = 1.0e9f;
	float cvProgressAt = 0.0f;
	// Boomtanking: run over enemy infantry inside the base zone, then back to cvGoal.
	bool cvHunt = false;
	Vector cvHome = Vector(0, 0, 0);
	float cvZone = 0.0f;
	int cvKillsTried = 0;
	int cvLastTarget = -1;
	float cvNoPreySince = 0.0f;
	float cvBackUntil = 0.0f; // three-point turn: reversing with opposite lock until then
	float cvBackNext = 0.0f;  // no new three-point turn before then
	Vector cvBackStart = Vector(0, 0, 0);
	// Armed fight: keep moving at range, circling the target, direction changes now and then.
	float fightDir = 0.0f;     // +1 / -1 around the target, 0 = not chosen yet
	float fightSwitch = 0.0f;  // next change of direction
	float fightSight = 0.0f;   // last time the target was in sight
	bool fightMove = false;    // circling this frame
	// 3.26 step 4: persistent fire-blocked escalation (flank -> skip target).
	int fireBlockedTarget = -1;
	float fireBlockedSince = 0.0f;
	int fireBlockedStage = 0;
	float fireBlockedFlankUntil = 0.0f;
	int fireBlockedSkipTarget = -1;
	float fireBlockedSkipUntil = 0.0f;
	// Wave 3: human-like aim drift & building/turret no-damage guard (e.g. fence/railing block).
	float aimDriftNextAt = 0.0f;
	float aimDriftBellYaw = 0.0f;
	float aimDriftBellPitch = 0.0f;
	int structFireTarget = -1;
	int structFireHp0 = -1;
	int structFireHpLast = -1;
	float structFireTime = 0.0f;
	float structFireLastTick = 0.0f;
	int structFireStage = 0;
	// Target motion for leading shots.
	int aimTarget = -1;
	Vector aimLastPos = Vector(0, 0, 0);
	float aimLastTime = 0.0f;
	Vector aimVel = Vector(0, 0, 0);
	float nextAimLog = 0.0f;
	float nextAimCheck = 0.0f;
	// MG engagement on one infantry target (diagnosis 3.21: does the lead hit moving infantry).
	int mgEngTarget = -1;
	int mgLowAimLogged = -1;
	int runOverTarget = -1;      // soldier being run over (wantEmpiresRunOver)
	float runOverUntil = 0.0f;
	float mgEngLastTick = 0.0f;
	float mgEngFired = 0.0f;
	float mgEngMoving = 0.0f;
	float mgEngDistSum = 0.0f;
	int mgEngTicks = 0;
	int mgEngHp0 = 0;
	int mgEngHpLast = 0;
	int cannonEyeLogged = -1;
	float pitchLimitUntil = 0.0f; // 3.21a: cannon pitch clamped (target out of reach) until
	bool pitchLimitDown = false;  // wanted lower than the limit (too close)
	float pitchLimitLogAt = 0.0f;
	int pitchRangeLogged = -1;
	int cannonCacheVehicle = -1;  // vehicle the cached emp_tank_cannon index belongs to
	int cannonCacheIndex = -1;
	float cannonSearchAt = 0.0f;     // 3.21a: vehicle whose cannon pivot was logged
	float mgEngHullOff = 0.0f;   // 3.21a: summed |hull yaw - target yaw| per tick
	float mgEngTurretOff = 0.0f; // summed |turret yaw - target yaw| per tick
	int goalKind = -1; // strategic goal: 0 defend, 1 hunt, 2 front support, 3 push (building), 4 CV
	int noRouteCount = 0; // consecutive failed vehicle route plans to the current strategic goal
	Vector skippedFront = Vector(0, 0, 0);
	float skipFrontUntil = 0;
	bool skipFrontEpochScoped = false;
	std::uint64_t skipFrontNavEpoch = 0;
	unsigned skipFrontBlockGen = 0;
	// Push hold point before an enemy building (kind=push): ~1000 HU on the own side, fanned out per bot.
	Vector pushHoldFor = Vector(0, 0, 0);
	Vector pushHold = Vector(0, 0, 0);
	float pushHoldUntil = 0;
	bool pushHoldKnown = false;
	// Staged escalation at the hold (no target there): another hold spot, then drop the building for 60 s.
	edict_t* pushHoldBuilding = nullptr;
	EmpiresVehiclePushContract::PushHoldEscalationState pushHoldState;
	int pushHoldFails = 0;
	Vector pushHoldBad[4] = {};
	int pushHoldBadCount = 0;
	Vector pushAvoidFor = Vector(0, 0, 0);
	float pushAvoidUntil = 0.0f;
	bool pushAvoidEpochScoped = false;
	std::uint64_t pushAvoidNavEpoch = 0;
	unsigned pushAvoidBlockGen = 0;
	float escortWaitSince = 0.0f;       // TODO 8.4: holding for the escorting engineer
	float escortWaitBlockedUntil = 0.0f;
	float escortRepairHoldSince = 0.0f;
	float nextParkSearch = 0.0f;
	float parkProgressAt = 0.0f;
	float parkBestDistance = 0.0f;
	Vector rejectedPark = Vector(0, 0, 0);
	float rejectedParkUntil = 0.0f;
	// Spawn APC staging along its own vehicle route when the straight back line from the front misses the mesh
	// (emp_canyon run 20261129-210205: APC held 83 s next to the base).
	Vector routeStage = Vector(0, 0, 0);
	Vector routeStageFor = Vector(0, 0, 0);
	float routeStageAt = -100.0f;
	bool routeStageKnown = false;
	float parkArriveAt = 0.0f;    // TODO 5.14a: spawn APC at its spot since (0 = not there)
	float parkArriveTotal = 0.0f; // hull + armor when it got there (damage window of 15 s)
	Vector supportFlag = Vector(0, 0, 0); // front flag the support spot belongs to
	Vector supportSpot = Vector(0, 0, 0);
	bool supportKnown = false;
	EmpiresVehicleFlagCap::RuntimeState flagCap; // active in-zone flag capture & anti-runaway state
	Vector goalLogged = Vector(0, 0, 0); // diagnosis only (rcbot_empires_vehicle_shell_trace)
	// Turret loadout of the active fire group, read from the turret's send props (see
	// VehicleWeaponButtons in bot_empires_vehicle.cpp). Masks of IN_ATTACK / IN_ATTACK2.
	float weaponReadAt = -1.0f;
	float loadoutCheckAt = 0.0f;   // 3.10d: periodic check for an MG sharing a button
	float loadoutRetryAt = 0.0f;   // no new loadout trip before this (refit refused or no pad)
	bool loadoutRefit = false;     // the current retreat is for the loadout, not for damage
	bool loadoutVerify = false;    // read and log the loadout once after a loadout refit
	bool ammoTrip = false;         // 3.10b: the loadout trip is for empty cannon/missiles
	bool weaponsKnown = false;
	int weaponMgPure = 0;     // buttons firing only machine guns that have rounds loaded
	int weaponAntiInfMgPure = 0; // TODO 43: buttons firing only true anti-infantry Bullet MGs
	int weaponMgMixed = 0;    // buttons with a loaded machine gun that also fire another weapon
	int weaponHeavyInf = 0;   // buttons with a loaded cannon or grenade launcher
	int weaponArmour = 0;     // buttons with a loaded weapon that hurts armour
	bool weaponMgLeft = false; // a machine gun in the active group still has magazine or reserve rounds
	bool weaponAnyMgLeft = false; // TODO 58: any MG across all 6 fire groups still has ammo/clips
	bool weaponAntiInfMgLeft = false; // TODO 43: any true anti-infantry Bullet MG has ammo/clips
	bool weaponHeavyPresent = false; // any group has a cannon or missile launcher (3.10b; 3.10f: all groups)
	bool weaponHeavyLeft = false;    // one of them still has magazine or reserve rounds
	bool weaponCannonLeft = false;   // 3.10f: a cannon (any group) has rounds left
	bool weaponMissileLeft = false;  // 3.10f: a missile launcher (any group) has rounds left
	bool weaponActiveCannonLoaded = false;  // active group: a cannon with a loaded magazine
	bool weaponActiveMissileLoaded = false; // active group: a missile launcher with a loaded magazine
	int weaponHeavyTotal = 0;        // magazine + reserve of those weapons, all groups (3.10b step 2)
	int weaponGroup = -1;            // 3.10f: active fire group 0..5 (turret m_iGroup)
	int weaponGroupCount = 0;        // highest group with a weapon + 1
	float fireGroupSentAt = -10.0f;  // last emp_change_vehicweap
	float turretAlignLogAt = 0.0f;   // 3.21a stall-escalate who=vehicle-aim throttle
	int turretAlignTarget = -1;      // target of the last vehicle-aim escalation
	int fireGroupHeld = 0;           // 3.10f: ticks with fire held for a group switch (diagnostic)
	// 3.10b step 2: an ammo trip may end at a supply crate nearer than the pad.
	int crateIndex = -1;             // crate driven to, -1 = pad
	float crateNearSince = -1.0f;    // inside the crate's reach (1000) since
	int crateAmmoSeen = -1;          // highest weaponHeavyTotal seen there
	float crateAmmoRise = 0.0f;      // last time it rose
	float crateReadAt = 0.0f;
	bool crateDone = false;          // refilled at the crate: end the trip
	// Crates that gave nothing for 30 s or have no vehicle route: use the pad. Four slots, not one: with
	// two unreachable crates a single slot flipped between them (Palmbay 20261129-174947: 963x crate-unreachable).
	// Entries expire after 90 s: engineer crates vanish and their entity index is reused by a new crate.
	int crateSkip[4] = { -1, -1, -1, -1 };
	float crateSkipUntil[4] = {};
	int crateSkipNext = 0;
	bool CrateSkipped(int crate, float now) const { for (int k = 0; k < 4; ++k) if (crateSkip[k] == crate && crateSkipUntil[k] > now) return true; return false; }
	void SkipCrate(int crate, float now) { if (crate < 0) return; for (int k = 0; k < 4; ++k) if (crateSkip[k] == crate) { crateSkipUntil[k] = now + 90.0f; return; } crateSkip[crateSkipNext] = crate; crateSkipUntil[crateSkipNext] = now + 90.0f; crateSkipNext = (crateSkipNext + 1) % 4; }
	void ClearCrateSkips() { for (int k = 0; k < 4; ++k) { crateSkip[k] = -1; crateSkipUntil[k] = 0.0f; } crateSkipNext = 0; }
	float nextAmmoCall = 0.0f;       // 3.10b step 3: next "I need ammo" call
	char weaponSummary[96] = {};
	float nextFightLog = 0.0f;
	bool refitDone = false;
	int refitStep = 0;
	int padStation = -1;
	int parkCount = 0;
	int padEntryAttempt = 0;
	float parkSince = 0.0f;
	bool padInside = false;
	bool padEntryValid = false;
	bool padBayCenterValid = false;
	Vector padEntry = Vector(0, 0, 0);
	Vector padBayCenter = Vector(0, 0, 0);
	Vector padProgressOrigin = Vector(0, 0, 0);
	float padProgressSince = -1.0f;
	// Route drive net progress (rcbot_empires_vehicle_route_stall): best straight distance to the route
	// goal and best remaining route length since routeProgressAt.
	float routeProgressAt = -1.0f;
	float routeBestGoal = 1.0e9f;
	float routeBestRemain = 1.0e9f;
	float routeBestErr = 180.0f;      // smallest |heading error| since routeProgressAt (a pivot closing in is progress)
	Vector routeProgressGoal = Vector(0, 0, 0);
	int padStalls = 0;        // pad-no-progress stalls in this retreat (TODO K6)
	bool padGiveUp = false;   // end the retreat next tick (stage 3)
	EmpiresPerf::VehiclePadCooldownTable padSkip; // P0-b: multi-slot pad skip with move/epoch invalidation
	int padNoPathCount = 0;
	// TODO 57 / TODO 62: Thematic VF-buy & Repair-Pad queue waiting state (no loose flags).
	struct QueueWaitState
	{
		float vfWaitSince = 0.0f;
		int vfBlockedRetries = 0;
		bool padWaiting = false;
		float padWaitSince = 0.0f;
		Vector padWaitSpot = Vector(0, 0, 0);
		bool padWaitSpotValid = false;
		float padParkRetryAt = 0.0f;
	} queueWait;
	float nextHomeParkScan = 0.0f;
	Vector lastReplanOrigin = Vector(0, 0, 0);
	float lastReplanAt = -100.0f;
	std::uint64_t lastReplanEpoch = 0;
	float refitNext = 0.0f;
	Vector homePark = Vector(0, 0, 0);
	Vector homeParkFor = Vector(0, 0, 0);
	Vector park = Vector(0, 0, 0);
	Vector lastClampedAnchor = Vector(0, 0, 0);
	bool hasClampedAnchor = false;
	float lastClampedAnchorLogAt = -100.0f;
	float lastHealthRise = 0.0f;
	EmpiresVehicleAim::ReturnFireState returnFire;
	float lastDamageAt = -1.0f;       // last hull/armor drop (10 s pad repair cooldown, CEmpTank::DoRepairs)
	bool padDamageWaitLogged = false;
	float nextRepairCall = 0.0f;
	float retreatCooldownUntil = 0.0f;
	EmpiresVehicleRetreat::ReverseRetreatState retreatCorridor;
	EmpiresVehicleCorridor::CorridorReverseState corridorReverse;
	EmpiresVehicleKTurn::KTurnState kTurn;
	EmpiresVehicleEscape::EscapeState localEscape; // TODO 48: bounded local curved escape + open trail
	EmpiresVehicleQuarantine::EncounterYieldState encounterYield;
	EmpiresVehicleControl::ControlState control;
	// Engineer repairing a team vehicle (REPAIR_ASSIST).
	MyEHandle assistVehicle;
	float nextAssistNav = 0.0f;
	Vector assistNavGoal = Vector(0, 0, 0);
	int assistSideRotations = 0;
	float assistDeselectAt = 0.0f;
	float assistNoProgressChatAt = 0.0f;
	// Final command for this frame.
	float forward = 0.0f;
	float side = 0.0f;
	int buttons = 0;
	QAngle view = QAngle(0, 0, 0);
	// Bill Nye: push enemy vehicles off the map, stun them when stuck.
	bool billNye = false;
	bool ramming = false;
	int ramTargetIndex = -1; // vehicle Bill Nye was last ramming
	Vector pushDir = Vector(0, 0, 0);
	float contactSince = 0.0f;
	Vector targetStart = Vector(0, 0, 0);
	float stunCooldownUntil = 0.0f;
	float throwPressUntil = 0.0f;
	bool thrown = false;
};

// Minimal Empires bot type used by the controlled native bootstrap test.
// Game-specific behavior is intentionally deferred until the ABI and bot
// lifecycle are tested with a controlled fake client.
class CBotEmpires : public CBot
{
public:
	// Repairing or building at the moment: standing still without a route is fine.
	bool isEmpiresWorkingAtBuilding() const
	{
		return m_useBuild.target != 0 || m_engRepairAction.buildingIndex > 0 || m_deploy.stage > 0 ||
			m_wallDeconstruct.attacking || m_heal.attacking;
	}
	CBotEmpires();
	~CBotEmpires() override;

	bool isEnemy(edict_t* pEdict, bool bCheckWeapons = true) override;
	bool wantToListenToPlayerAttack(edict_t* pPlayer, int iWeaponID = -1) override;
	bool hearsFootsteps(edict_t* pPlayer, float fVelocity) override;
	float getEnemyFactor(edict_t* pEnemy) override;
	void enemyFound(edict_t* pEnemy) override;
	void receiveEmpiresSpottedEnemy(edict_t* pEnemy, int sourceIndex);
	void updateConditions() override;
	void setup() override;
	bool suppressBotThink() override;
	bool startGame() override;
	bool hurt(edict_t* pAttacker, int iHealthNow, bool bDontHide = false) override;
	void died(edict_t* pKiller, const char* pszWeapon) override;
	void killed(edict_t* pVictim, char* weapon) override;
	void modThink() override;
	void beforePlayerCommand() override; // TODO 33 RPG guidance hold
	// The generic stuck hop (jump + duck every check) fired on engineers standing still at work with a
	// move target still set: bots bobbed up and down (user 29.11., Crossroads 10 bots 7 min: 56 of 63
	// duck presses, 58 jumps, mostly at speed 0). The navmesh follower has its own staged unstick.
	bool allowStuckHop() const override;
	void getTasks(unsigned iIgnore = 0) override;
	void handleWeapons() override;
	void getLookAtVector() override;
	void pickEmpiresLookVector();
	void faceEmpiresWalkDirection(); // rcbot_empires_walk_face_route
	bool handleCustomLookAtTask(eLookTask lookTask, float fTime) override;
	bool applyCustomLookAngles(const QAngle& requiredAngles, QAngle& viewAngles) override;
	void freeMapMemory() override;
	// Vehicle use (bot_empires_vehicle.cpp + bot_empires_vehicle_{acquire,drive,combat,repair,exit}.cpp).
	void tickEmpiresVehicle();
	void setEmpiresVehicleStage(EmpiresVehicleStage stage, float timeout);
	void takeEmpiresVehicleMovement(bool directorOrder);
	bool tickEmpiresVehicleAcquire(EmpiresVehicleTickContext& ctx);
	bool tickEmpiresVehicleFactoryExit(EmpiresVehicleTickContext& ctx);
	bool tickEmpiresVehicleExitStages(EmpiresVehicleTickContext& ctx);
	bool tickEmpiresVehicleRepairAssist(EmpiresVehicleTickContext& ctx);
	bool tickEmpiresVehicleDrivingInit(EmpiresVehicleTickContext& ctx);
	void tickEmpiresVehicleCombatTarget(EmpiresVehicleTickContext& ctx);
	bool tickEmpiresVehicleDriveGoal(EmpiresVehicleTickContext& ctx);
	void tickEmpiresVehicleRepairRetreat(EmpiresVehicleTickContext& ctx);
	bool tickEmpiresVehicleRoute(EmpiresVehicleTickContext& ctx);
	bool tickEmpiresVehicleSteering(EmpiresVehicleTickContext& ctx);
	EmpiresVehicleQuarantine::EncounterAction evaluateFriendlyVehicleEncounter(
		const EmpiresVehicleTickContext& ctx, bool stuckFrontPeer,
		int* outPeerIndex = nullptr, float* outNearestAhead = nullptr,
		float* outNearestAheadSpeed = nullptr);
	bool tickEmpiresVehicleUnstickEscalate(EmpiresVehicleTickContext& ctx);
	void tickEmpiresVehicleControls(EmpiresVehicleTickContext& ctx);
	void tickEmpiresVehicleCombatFire(EmpiresVehicleTickContext& ctx);
	void tickEmpiresVehicleDrivingFinalize(EmpiresVehicleTickContext& ctx);
	static void handleHumanHorn(edict_t* driver);
	void tickEmpiresVoidSuicide();
	// Team director (bot_empires_team_director.cpp, TODO 5.4/5.8/5.28): team blackboard and kill-spawn.
	void tickTeamDirector();
	// Engineer quota (rcbot_empires_engineer_quota, bot_empires_team_director.cpp): one bot of the team
	// switches class at its next death when the team has too few field engineers.
	bool tickEmpiresEngineerQuota(int team, float now);
	// Dynamic team-needs class switching (rcbot_empires_dynamic_classes, bot_empires_team_director.cpp).
	void tickEmpiresDynamicClasses(int team, float now, int enemyVehicles, int unfinishedOwn);
	void requestEmpiresClassSwitch(int classId, int field, int quota, int players);
	void sendEmpiresClassSwitch();
	struct EmpiresClassSwitchState
	{
		bool pending = false;
		// True after sendEmpiresClassSwitch() ran at death until the bot respawns: revivers skip it and it does not
		// hold respawn, because a revive restores the old class's weapons (canyon 20261128-211331: #22 had no kit).
		bool respawn = false;
		// Class of a requested switch until it is sent at death; m_iDesiredClass keeps the class the bot has, so the
		// alive class-mismatch guard does not cancel the request (coast 20261128-164103: #3/#5 stayed riflemen).
		int pendingClass = -1;
	} m_classSwitch;
	int empiresPlannedClass() const { return m_classSwitch.pending ? m_classSwitch.pendingClass : m_iDesiredClass; }
	void tickEmpiresMatchFlow(); // bot_empires_match_flow.cpp, MATCH_FLOW.md
	void tickEmpiresKillSpawn();
	bool findNearestEmpiresSpawn(int team, const Vector& to, int& spawnId, Vector& at) const;
	struct EmpiresKillSpawnState
	{
		float nextCheck = 0.0f;
		float last = -1.0e9f;
		float nextBlockLog = 0.0f;
		mutable int id = -1;          // spawn chosen before the kill, used by the next spawn choice
		mutable float idUntil = 0.0f;
		mutable bool missed = false;  // set by the spawn choice when the pre-selected spawn was unusable
	} m_killSpawn;
	struct EmpiresVoidWatchState
	{
		float nextCheck = 0.0f;
		float since = -1.0f;
		bool killed = false;
	} m_voidWatch;
	bool empiresVehicleOwnsBot() const
	{
		return m_vehicle.stage != EmpiresVehicleStage::NONE;
	}
	bool applyEmpiresVehicleCommand(CBotCmd& command);
	void resetEmpiresVehicle(const char* reason, float cooldown);
	bool isEmpiresBillNye() const;
	// Engineer walks to a team vehicle that called for repairs (getTasks).
	bool handleEmpiresVehicleRepairRequest();
	bool handleEmpiresWreckDeconstruct();
	bool handleEmpiresFactoryBayEnemy();
	// True while this engineer holds the team's vehicle repair call (claim not expired).
	bool empiresVehicleRepairClaimed() const;
	EmpiresVehicleBrain m_vehicle;
	// Engineer skills (changeskill <slot> <code>, CEmpPlayer::ChangeSkill).
	void updateEmpiresEngineerSkills();
	struct EmpiresSkillState
	{
		int sent[4] = {0, 0, 0, 0};
		float check = 0.0f;
		int flags = -1;
		int rank = -1;
	} m_skills;
	friend int EmpiresVehicleReadInt(const CBotEmpires*, const edict_t*, const char*, int);
	friend int EmpiresVehicleReadPassenger0(const CBotEmpires*, const edict_t*);
	friend int EmpiresVehiclePlayerVehicle(const CBotEmpires*, const edict_t*);
	friend bool EmpiresVehicleAlive(const CBotEmpires*, const edict_t*);
	friend bool EmpiresBotWantsVfSpawn(const CBotEmpires*, int);
	friend struct EmpiresLawlietImpl;
	void tickEmpiresLawliet();
	bool handleEmpiresLawlietTask();
	bool lawlietBlocksWeapons() const;
	bool applyEmpiresLawlietCommand(CBotCmd& command);
	// Walks to the team's Command Vehicle, enters it and takes the Commander
	// seat. Stage 4 means the bot is seated and stays there.
	bool requestCommanderVehicleEntryOnce();
	// Adopts a bot commander elected via pre-round vote who spawned directly in CV seat 1.
	bool adoptElectedCommanderSeatIfNeeded();
	// The seated commander, moved to the CV driver seat, drives it to goal (vehicle brain).
	bool startEmpiresCommanderDrive(edict_t* cv, const Vector& goal);
	void handleCommanderVehicleEntry();
	bool commanderVehicleEntryActive() const { return m_commanderEntry.stage > 0; }
	struct EmpiresCommanderEntryState
	{
		int stage = 0;
		int userId = -1;
		MyEHandle vehicle;
		float deadline = 0.0f;
		Vector spot = Vector(0.0f, 0.0f, 0.0f);
		float nextReplan = 0.0f;
		float useAt = 0.0f;      // when IN_USE was tapped (stage 2)
		bool farUseTried = false; // one USE from > 200 per approach
	} m_commanderEntry;
	// Commander RTS camera focus: keeps the commander player entity above own base or active build site
	// instead of floating at map origin (0,0,0) / falling into void after entering CommanderInterface(true).
	struct EmpiresCommanderCameraState
	{
		Vector focus = Vector(0.0f, 0.0f, 0.0f);
		float focusUntil = 0.0f;
		bool focusValid = false;
		float lastTick = 0.0f;
		Vector pos = Vector(0.0f, 0.0f, 0.0f);
		QAngle angles = QAngle(65.0f, 0.0f, 0.0f);
		bool posValid = false;
		bool applyPostMove = false;
		bool diagLogged = false;
	} m_commanderCam;
	void setCommanderCameraFocus(const Vector& focus, float holdSeconds = 10.0f);
	void updateCommanderCamera(CBotCmd& command);
	// Commander Engineer out of the CV to finish a building himself: 1 leaving the seat,
	// 2 building (build-assign), then the seat choice puts him back in.
	struct EmpiresCommanderBuildState
	{
		int stage = 0;
		MyEHandle target;
		float deadline = 0.0f;
		Vector driveGoal = Vector(0.0f, 0.0f, 0.0f); // stages 3 driver seat, 4 driving
		bool buildTurret = false; // target is a refinery: stage 5 = refinery-turret job
		bool turretStarted = false;
		bool hunt = false; // stages 3/4 for boomtanking instead of a building
		bool siteDrive = false; // stages 3/4: drive the CV to a remote factory site, then back to the commander view
		float huntZone = 0.0f;
	} m_commanderBuild;
	// Automatic Commander (bot_empires_commander_economy.cpp, cvar rcbot_empires_auto_commander).
	void tickCommanderEconomy();
	void tickCommanderOrders(int team, float now, const Vector& home); // bot_empires_commander_orders.cpp
	void tickPlayerRequests(int team); // "targets", "orders", "rec" (bot_empires_build_request.cpp)
	void releaseCommanderOrders(int team, const char* reason); // bot_empires_commander_orders.cpp
	static CBotEmpires* commanderSeatCandidate(int team);
	// The bot that holds the commander seat or has left it to build (also while driving the CV).
	static CBotEmpires* empiresBotCommander(int team);
	bool empiresCommanderOut() const { return m_commanderEntry.stage != 4 || m_commanderBuild.stage != 0; }
	// Seat candidate, approaching, seated or out building: no refinery turrets.
	bool commanderDutyBlocksSideTasks();
	// Test-only: act as if a human of the team wanted the Commander seat.
	static void requestCommanderYieldTest(int team);
	bool isEmpiresEngineerClass() const;
	bool isEmpiresSupplyCrateOnCooldown(float now) const;
	void onEmpiresWeaponSelect(const char* weaponName) const;
	// Human commander: up to rcbot_empires_engineer_help_human free engineers of the team build or
	// repair unfinished/damaged own buildings near the CV (the bot commander's economy does this
	// otherwise). Called every 10 s from EmpiresEngibotFrame.
	static void empiresHelpHumanCommander();
	struct CommanderEconomyState
	{
		float nextTick = 0.0f;
		float nextEntryTry = 0.0f;
		int entryAttempts = 0;
		int lastSelfBuildSkip = 0;
		int lastUnreachableLog = 0;
		float nextTurretCheck = 0.0f;
		float nextHuntCheck = 0.0f;
		float nextRetreatCheck = 0.0f;
		float lastCvHealth = -1.0f;
		float cvMaxHealth = 0.0f;
		float blockedUntil[EmpiresCommanderEconomy::TypeCount] = {};
		int failures[EmpiresCommanderEconomy::TypeCount] = {};
		bool verifyPending = false;
		int verifyType = 0;
		int verifyResIndex = -1;
		bool verifyHasPos = false;
		Vector verifyPos = Vector(0, 0, 0);
		float verifyAt = 0.0f;
		float verifyResources = 0.0f;
		std::vector<int> verifyBefore;
		EmpiresPlacementFallback::RejectedSpotCache rejectedSpots;
		// Player's building request (bot_empires_build_request.h) behind the running emp_build check.
		EmpiresBuildRequest::Request wish;
		bool wishVerify = false;
		int wishWallsBefore = 0;
		float wishWallVerifyAt = 0.0f; // > 0: a wall was submitted
		struct Wished { int entity = 0; int serial = 0; float until = 0.0f; };
		std::vector<Wished> wished;    // placed on request: the engineers finish these first
		std::vector<std::pair<int, float>> refineryPointBlocked; // res index, until
		struct AssignTry { int entity = 0; int tries = 0; float next = 0.0f; int rounds = 0; int lastUserId = -1; };
		std::vector<AssignTry> assignTries;
		int lastLogKey = -1;
		float escortUntil = 0.0f; // an Engineer walks toward a resource point out of reach
		int escortEngineerUserId = -1;
		int escortResIndex = -1;
		Vector lastRetreatFrom = Vector(0, 0, 0);
		Vector lastRetreatDir = Vector(0, 0, 0);
		float lastRetreatAt = -1000.0f;
		float lastUnderFireLog = -1000.0f;
		float nextResearch = 0.0f;
		float nextResearchLog = 0.0f;
		int lastResearchActive = -1;
		bool lastResearchPaused = false;
		bool hadResearchBuilding = false;
		// Remote factory site (TODO 5.8c): free 1200x1200 spot found by a ground scan when the base has none.
		bool siteValid = false;
		Vector site;
		float siteRetryAt = 0.0f;
		float forwardBarracksRetryAt = 0.0f; // forward barracks beside a far factory spot (user 20.11.)
		// TODO 25 / TODO 73 lane build-out, indexed by EmpiresTeamDirector::FlankSide (1..3).
		float laneEscortUntil[4] = {};
		int laneEscortRes[4] = { -1, -1, -1, -1 };
		int laneEscortUserId[4] = { -1, -1, -1, -1 };
		EmpiresCommanderEconomy::LaneEscortRotation laneEscortRotation;
		float laneWalkUntil[4] = {};
		int laneWalkUserId[4] = { -1, -1, -1, -1 };
		float laneBarracksScanAt = 0.0f;
		float laneBarracksRetryAt[4] = {};
		float forwardPadRetryAt = 0.0f; // forward repair pad beside a far finished barracks/factory (TODO 5.5)
		Vector siteScanOrigin = Vector(0, 0, 0); // CV position at the first factory search: the scan stays anchored at the base
		bool siteScanOriginSet = false;
		bool nearSiteTried = false; // base factory spot reserved before the first base building (user 20.11.)
		std::vector<Vector> siteExcluded;
	} m_commanderEconomy;
	// An Engineer walks to one assigned building and works on it until full.
	// tier: EmpiresPriority tier of the order, -1 = from the building class (bot_empires_priority.h).
	bool requestEmpiresBuildAssignment(edict_t* building, int tier = -1);
	EmpiresPriority::Job empiresEngineerJob() const;
	bool tickEmpiresEngibot(); // bot_empires_engibot.cpp
	bool empiresEngibotHasPendingBuildingWork(int team) const; // bot_empires_engibot.cpp
	bool empiresRepairCallAllowed(edict_t* hurt); // bot_empires_vehicle.cpp
	bool commanderOrderHoldsFrom(edict_t* vehicle); // bot_empires.cpp
	int readEmpiresGuardTargetIndex() const; // bot_empires.cpp
	bool tickEngibotTurretOrder(struct EngibotTurretJob& job, int team, int order); // bot_empires_engibot.cpp
	bool tickEngibotRecycleOrder(int team, int order, int targetEnt); // bot_empires_engibot.cpp
	void applyEmpiresTeamClassName(); // bot_empires_engibot.cpp
	void tickEmpiresBuildAssignment();
	bool handleEmpiresMapBrushObjective();
	void tickEmpiresGuardOrder();
	struct EmpiresGuardOrderState
	{
		float nextCheck = 0.0f;
		int loggedTarget = -1;
		int testTarget = 0; // test-only: entindex acting as Guard target
	} m_guardOrder;
	void queueEmpiresBuildAssignRoute();
	struct EmpiresBuildAssignState
	{
		int stage = 0;
		int tier = EmpiresPriority::TIER_IDLE;
		int attempts = 0;
		MyEHandle building;
		float start = 0.0f;
		float nextTry = 0.0f;
		Vector spot = Vector(0.0f, 0.0f, 0.0f);
		// Progress (TODO 3.26): health gain or movement resets progressAt; 20 s without
		// either picks another stand spot (bad spots excluded), the third stall gives up.
		float progressAt = 0.0f;
		int bestHealth = -1;
		Vector progressPos = Vector(0.0f, 0.0f, 0.0f);
		int escalations = 0;
		bool requireSpot = false;
		std::vector<Vector> badSpots;
		std::uint32_t bannedSectorMask = 0;
		std::uint8_t bannedFaceMask = 0;
		int activeFace = -1;
		int activeSector = -1;
		float nextLog = 0.0f;
		Vector kitAim = Vector(0.0f, 0.0f, 0.0f);
		// Etappe B3: Autonomous emp_eng_map_brush objective scan timer & bounded failure cooldowns.
		float mapBrushScanAt = 0.0f;
		EmpiresMapBrush::MapBrushCooldownTable mapBrushCooldowns;
		// Etappe B1 (3/3): Under-fire building shelter state (Barracks interior or leeward backside).
		struct CoverRelocationState
		{
			EmpiresEngineerSurface::CoverShelterKind mode =
				EmpiresEngineerSurface::CoverShelterKind::None;
			bool sprintingToShelter = false;
			bool doorwayPhase = false;
			Vector doorAnchor = Vector(0.0f, 0.0f, 0.0f);
			Vector interiorWaypoints[EmpiresEngineerSurface::kMaxInteriorWaypoints]{};
			int interiorWaypointCount = 0;
			int interiorWaypointIndex = 0;
			Vector shelterSpot = Vector(0.0f, 0.0f, 0.0f);
			Vector shelterAim = Vector(0.0f, 0.0f, 0.0f);
			Vector threatOrigin = Vector(0.0f, 0.0f, 0.0f);
			float threatValidUntil = 0.0f;
			float shelterHoldUntil = 0.0f;
			float nextEvalAt = 0.0f;
			float sprintStartedAt = 0.0f;
			void reset()
			{
				mode = EmpiresEngineerSurface::CoverShelterKind::None;
				sprintingToShelter = false;
				doorwayPhase = false;
				doorAnchor = Vector(0.0f, 0.0f, 0.0f);
				for (int i = 0; i < EmpiresEngineerSurface::kMaxInteriorWaypoints; ++i)
					interiorWaypoints[i] = Vector(0.0f, 0.0f, 0.0f);
				interiorWaypointCount = 0;
				interiorWaypointIndex = 0;
				shelterSpot = Vector(0.0f, 0.0f, 0.0f);
				shelterAim = Vector(0.0f, 0.0f, 0.0f);
				threatOrigin = Vector(0.0f, 0.0f, 0.0f);
				threatValidUntil = 0.0f;
				shelterHoldUntil = 0.0f;
				nextEvalAt = 0.0f;
				sprintStartedAt = 0.0f;
			}
		} cover;
		void resetSectorState()
		{
			badSpots.clear();
			bannedSectorMask = 0;
			bannedFaceMask = 0;
			activeFace = -1;
			activeSector = -1;
			cover.reset();
		}
	} m_buildAssign;
	bool isPointShieldedFromThreat(const Vector& eyePos, const Vector& threatPos,
		edict_t* ignoreThreat = nullptr) const;
	bool resolveEmpiresBuildingCoverShelter(edict_t* building, const Vector& threatPos,
		edict_t* threat, EmpiresEngineerSurface::ShelterResolutionResult& outResult);
	bool tryStartEmpiresBuildCoverRelocation(edict_t* building, const Vector& threatPos,
		edict_t* threat, bool hurt);
	bool findEmpiresKitAim(edict_t* building, const Vector& eye, Vector& aim, bool keepAim = false,
		bool insideBarracks = false) const;
	bool findEmpiresBuildStandSpot(edict_t* building, Vector& spot,
		const std::vector<Vector>* avoidSpots = nullptr,
		std::uint32_t bannedSectorMask = 0, std::uint8_t bannedFaceMask = 0,
		int* outFace = nullptr, int* outSector = nullptr) const;
	void collectEmpiresBuildingHelperSpots(int buildingEnt, std::vector<Vector>& out);
	bool isEmpiresUseBuildingActive(int buildingEnt, float now) const
	{
		return m_useBuild.target == buildingEnt && m_useBuild.inReach && (now - m_useBuild.progressAt) <= 5.0f;
	}
	void requestEmpiresForwardSprint(float durationSec)
	{
		if (gpGlobals != nullptr && durationSec > 0.0f)
			m_sprint.forceUntil = (std::max)(m_sprint.forceUntil, gpGlobals->curtime + durationSec);
	}
	// Test-only input bridge for the same consumer used by the public
	// Empires Commander MOVE SendProps.  It does not teleport or write game
	// Commander state.
	bool requestEmpiresCommanderMoveTest(const Vector& target);
	void damageEmpiresTestGuardBuilding(int entIndex);
	void setEmpiresTestGuardTarget(int entIndex) { m_guardOrder.testTarget = entIndex; m_guardOrder.nextCheck = 0.0f; }
	// Test-only Phase-10.6 path: issue a SQUAD parent from the authoritative
	// live bot-owned membership snapshot.  It never changes game membership or
	// starts navigation.
	bool requestEmpiresSquadMoveTestFixture(int team, int squadId,
		const Vector& target);
	// Test-only Recovery Episode acceptance fixture.  The capture phases use
	// the normal selector and the real domain-exhaustion/progress hooks; they
	// do not expose or mutate production policy state directly.
	bool requestEmpiresRecoveryCaptureAcceptance(const char* phase);
	// Test-only SQUAD recovery acceptance fixture.  It drives the existing
	// bounded shared-goal recovery branch and leaves the shared goal active.
	bool requestEmpiresRecoverySquadAcceptance();
	bool requestEmpiresSquadSpatialNavigation(
		const RCBotSquadOrder::NavigationIntentRequest& request,
		std::uint64_t* requestToken);
	void cancelEmpiresSquadSpatialNavigation(
		const RCBotSquadOrder::NavigationIntentRequest& request,
		std::uint64_t requestToken);
	bool requestEmpiresMortarFireOnce();
	bool requestEmpiresMortarAtEnemyOnce(edict_t* pTarget);
	bool requestEmpiresMortarAtPointOnce(const Vector& target, bool checkArc = false);
	bool requestEmpiresMortarAimOnce(int targetWaypoint = 149);
	bool prepareEmpiresEngineerRepairFixture(int buildingIndex = -1);
	bool damageEmpiresEngineerRepairFixture(int damage = 100,
		const char* buildingClass = "emp_building_nf_barracks");
	bool scanEmpiresEngineerRepairVisibility(int buildingIndex = -1);
	bool scanEmpiresEngineerRepairVisibilityAllBuildings();
	bool requestEmpiresEngineerRepairOnce(int buildingIndex = -1,
		bool requireFullHealth = false);
	bool requestEmpiresEngineerBuildOnce(int targetWaypoint = 147,
		const Vector* targetOverride = nullptr,
		bool requireFullHealth = false,
		int buildItem = 1);
	bool requestEmpiresEngineerResupplyOnce(bool fixtureMode = true,
		bool depletionOnly = false);
	bool requestEmpiresMineFireOnce();
	bool requestEmpiresMineTriggerOnce(int targetUserId,
		float triggerDelaySeconds = 0.0f);
	static bool requestEmpiresScoutBinocularOnce(int scoutUserId,
		int targetUserId);
	static bool requestEmpiresScoutBinocularBuildingOnce(int scoutUserId,
		int buildingIndex);
	static bool observeEmpiresScoutSkillsOnce(int scoutUserId);
	static bool observeEmpiresSquadProbeOnce(int targetUserId);
	static bool requestEmpiresSquadLeadActuation(int issuerUserId,
		int targetUserId, int contextGeneration = 0);
	static RCBotEmpiresLeadActuation::LeadActuationStatus
		pollEmpiresSquadLeadActuation();
	void alterOutgoingUserCmd(CBotCmd& command) override;

	// Central action ownership, capabilities, preemption, and smoke-detector diagnostics.
	EmpiresActionArbitration::ShadowDiagState m_actionOwnerDiag;
	EmpiresActionArbitration::StateSnapshot captureEmpiresActionOwnerSnapshot();
	EmpiresActionArbitration::EvaluationResult evaluateEmpiresActionOwner();
	void observeEmpiresActionOwnerShadow(const char* phase);
	void observeEmpiresActionOwnerShadow(const char* phase,
		const EmpiresActionArbitration::StateSnapshot& snap,
		const EmpiresActionArbitration::EvaluationResult& eval);
	void haltEmpiresFootLocomotion(const char* reason);
	void releaseCompetingEmpiresEngineerModes(EmpiresActionOwner newOwner, const char* reason,
		bool preserveTurretHandoff = false);
	void abortEmpiresDeployablePlace(const char* reason);
	void abortEmpiresRefineryTurret(const char* reason);
	void completeEmpiresRefineryTurretHandoff(edict_t* building, bool complete, int health, int maxHealth);
	void abortEmpiresAmmoCrate(const char* reason);
	void abortEmpiresRevive(const char* reason);
	void abortEmpiresWreckAndWallDeconstruct(const char* reason);
	void abortEmpiresBuildAssignment(const char* reason);
	void abortEmpiresMedicSeekWait(const char* reason);
	void abortEmpiresSquadSpatialMovement(const char* reason);

	// Wave 2 / Wave 4: strict human commander & squadleader orders, post-Move anchor, target-typed Guard/Follow leash, and wall breach.
	bool hasActiveHumanCommanderOrder(int* outType = nullptr, int* outTargetEnt = nullptr, Vector* outTarget = nullptr,
		bool* outFromSquadLeader = nullptr) const;
	bool hasActiveEmpiresMoveAnchor() const;
	bool isFollowingHumanSquadLeader() const;
	EmpiresPriority::GuardTargetKind classifyEmpiresGuardTarget(int targetEnt) const;
	Vector computeEmpiresGuardFollowSpot(edict_t* targetEdict, EmpiresPriority::GuardTargetKind kind) const;
	bool getEmpiresFollowHumanSquadLeaderAnchor(Vector& outAnchor, EmpiresPriority::GuardTargetKind& outKind) const;
	bool isFollowingBotSquadLeader() const;
	bool handleEmpiresFollowBotSquadLeader(bool regroupOnly = false);
	void tickEmpiresBotSquadLeaderPowers();
	int getWreckClearTarget() const { return m_wreckClear.target; }
	bool isActivelyBuildingWall(const edict_t* wall) const;
	void noteEmpiresBlockedEnemyWall(edict_t* wall);

private:
	int classifyEmpiresPlayer(edict_t* pEdict) const;
	static bool isEmpiresRepairableBuildingClass(const char* className,
		int team);
	void observeEmpiresPlayerConditions();
	void observeEmpiresSquadRuntimeShadow();
	void observeEmpiresSquadGameplay();
	bool handleEmpiresSquadGoal();
	// Goal-Roam replacement for maps without waypoints (navmesh only).
	bool handleEmpiresNavmeshGoal();
	// Hostile MG turret: note it when it hurts us, back out of its range, keep goals out of it.
	void noteEmpiresTurretThreat(edict_t* pAttacker, const Vector* damageOrigin = nullptr);
	bool handleEmpiresTurretThreat();
	// Engineer with the Revive skill revives dead teammates (bot_empires_revive.cpp).
	bool handleEmpiresRevive();
	// Infantry side-steps, keeps its weapon band and backs off in a fight (bot_empires_skirmish.cpp).
	bool handleEmpiresSkirmish();
	void endEmpiresSkirmish(const char* reason);
	bool alertEmpiresNearbyContact();
	bool empiresSkirmishSpotSafe(const Vector& origin, const Vector& want, edict_t* enemy, Vector& out) const;
	struct EmpiresSkirmishState
	{
		bool active = false;
		bool pausedOrder = false;
		float progressAt = 0.0f;
		int lastEnemyHp = -1;
		float lastPolledHurtAt = -100.0f;
		MyEHandle enemy;
		Vector goal = Vector(0.0f, 0.0f, 0.0f);
		float started = 0.0f;
		float lastSeen = 0.0f;
		float farSince = -1.0f; // TODO 26: enemy beyond the leave distance since (continuity grace)
		float phaseStarted = 0.0f;
		float phaseUntil = 0.0f;
		float disabledUntil = 0.0f;
		int phase = 0; // 0 none, 1 step, 2 stand/crouch, 3 step reached
		int side = 1;
		int steps = 0;
		int blocks = 0;
		int pauses = 0;
		int stage = 0;
		int covers = 0;
		float tick = 0.0f;
		float contactCoverCooldownUntil = 0.0f;
		bool noStepLogged = false;
		mutable int rejectMask = 0;
		mutable char rejectHit[48] = {};
		int oddsBack = 0;
		int allies = 0;
		int enemies = 0;
		float oddsAt = 0.0f;
		int classMode = 0; // 0 normal, 1 scout flank, 2 grenadier vs vehicle, 3 engineer rear
		int flanks = 0;
		int rearHolds = 0;
	} m_skirmish;
	bool findEmpiresFrontAlly(edict_t* enemy, const Vector& enemyPos, Vector& allyPos, float& allyDist) const;
	bool empiresHasRocket() const;
	// Diagnosis: an RPG shot at a vehicle and whether its hull+armor dropped 3 s later.
	void trackEmpiresRocketShot(float now);
	struct EmpiresRpgState
	{
		int lastCount = -1;
		int shotVehicle = 0;
		// TODO 33 (user 29.11.): the guided RPG steers only while primary fire stays held: hold fire, the RPG and the view
		// on the target until impact.
		float guideUntil = 0.0f;
		MyEHandle guideTarget;
		float shotCheck = 0.0f;
		float shotBefore = 0.0f;
		float shotDist = 0.0f;
		bool vehicleActive = false;
		float vehicleNext = 0.0f;
		// Human-spotted enemy vehicle pursuit state (Etappe F1).
		int spottedTargetEnt = 0;
		int spottedTargetSerial = 0;
		float spottedAdvanceUntil = 0.0f;
		float spottedMortarNext = 0.0f;
	} m_rpg;
	// Infantry realistic look & combat polish (bot_empires_look.cpp).
	static constexpr int kEmpiresMaxTrackedWeapons = 64;
	void resetEmpiresLookState();
	void trackEmpiresWalkView(const CBotCmd& command);
	bool empiresInfantryLookContext() const;
	bool resolveEmpiresRealisticLookVector();
	void tickEmpiresTacticalReload();
	bool empiresCombatFireReady(edict_t* pEnemy, CBotWeapon* pWeapon);
	bool empiresHasClearFireLine(edict_t* pEnemy, CBotWeapon* pWeapon, int* outVerdict = nullptr);
	bool empiresGrenadeLineClear(const Vector& targetPos, edict_t* pTarget) const;
	void handleEmpiresFootCombat();
	bool holsterEmpiresEngineerKitIfNeeded(const char* reason, bool activeKitWork, bool forceCombat);
	void tickEmpiresSprint();
	// combat_v2 wave 1 (bot_empires_combat_aim.h): corner-trace cache, aim error, steady RPG aim.
	bool bendEmpiresLosToCorner(const Vector& eye, const Vector& target, Vector& out);
	void modAim(edict_t* pEntity, Vector& v_origin, Vector* v_desired_offset, Vector& v_size, float fDist,
		float fDist2D) override;
	struct EmpiresLookState
	{
		// Diagnosis for the calm idle look: picks, picks toward the last enemy, largest level turn.
		int calmPicks = 0;
		int calmEnemy = 0;
		float calmMaxTurn = 0.0f;
		float calmLogAt = 0.0f;
		EmpiresLookLogic::SpringAxis pitchSpring;
		EmpiresLookLogic::SpringAxis yawSpring;
		EmpiresLookLogic::HeadSteadyTracker headSteady;
		float springLastTime = 0.0f;
		EmpiresLookLogic::LookPriority contentPriority = EmpiresLookLogic::LookPriority::BORING;
		float contentExpireAt = 0.0f;
		float verticalHoldUntil = 0.0f;
		float navLogAt = 0.0f;
		float skyLogAt = 0.0f; // diagnosis: infantry looking far above the horizon
		EmpiresLookLogic::WalkFaceState walkFace;
		float smartIdleLogAt = 0.0f;
		int smartIdleWallPicks = 0;
		int smartIdleOpenPicks = 0;
		float combatOffTargetSince = -1.0f;
		float combatBurstStart = -1.0f;
		float combatPolishLogAt = 0.0f;
		float tacticalReloadNextCheck = 0.0f;
		EmpiresLookLogic::TacticalReloadGuard tacticalReloadGuard;
		int maxClipSeen[kEmpiresMaxTrackedWeapons] = {};
		int aimSteadyRocket = 0;
		EmpiresCombatAim::CornerCache cornerCache;
		float cornerCacheLogAt = 0.0f;
		int aimErrTarget = -1;
		float aimErrSince = 0.0f;
		float aimErrNext = 0.0f;
		Vector aimBaseErr = Vector(0.0f, 0.0f, 0.0f);
		float aimLogAt = 0.0f;
	} m_look;
	bool handleEmpiresScoutBinoculars();
	void countEmpiresFightOdds(const Vector& origin, int& allies, int& enemies);
	bool findEmpiresSkirmishCover(const Vector& origin, edict_t* enemy, const Vector& toEnemy, Vector& out) const;
	void calloutEmpiresEnemy(edict_t* enemy);
	void postEmpiresContact(const Vector& enemyPos);
	bool handleEmpiresJoinFight();
	void endEmpiresJoinFight(const char* reason);
	// TODO 8.2: teammates fell next to me -> cover / short fall-back (bot_empires_skirmish.cpp).
	bool empiresShaken(float now);
	bool handleEmpiresShaken();
	bool empiresDeployBusy() const; // wall/radar job at work or < 800 from its stand
	// TODO 8.3: damaged standing own vehicle of a human (or parked empty) near this engineer.
	edict_t* findEmpiresBuddyRepairVehicle(int& worstSide, bool& armorDamaged, int& driverUserId);
	// TODO 8.4: follow an own tank and repair it at the front (bot_empires_vehicle.cpp).
	bool handleEmpiresTankEscort();
	void endEmpiresTankEscort(const char* reason);
	struct EmpiresTankEscortState
	{
		float buddyRepairScan = 0.0f;
		int vehicle = -1;
		float nextScan = 0.0f;
		float nextNav = 0.0f;
		float progressAt = 0.0f;
		float bestDist = 1.0e9f;
		float cooldownUntil = 0.0f;
		int rejected = -1;
		Vector navGoal = Vector(0, 0, 0);
		Vector tankLast = Vector(0, 0, 0);
		Vector behind = Vector(0, 0, 0);
	} m_tankEscort;
	void endEmpiresShaken(const char* reason);
	void takeEmpiresMovement(const char* why);
	struct EmpiresShakenState
	{
		float until = 0.0f;
		float started = 0.0f;
		float next = 0.0f;      // cooldown
		float after = -1.0e9f;  // deaths up to this time are used up
		float goalSet = 0.0f;
		Vector threat = Vector(0.0f, 0.0f, 0.0f);
		Vector goal = Vector(0.0f, 0.0f, 0.0f);
		Vector start = Vector(0.0f, 0.0f, 0.0f);
		int stage = 0;           // 0 moving, 1 second spot, 2 crouch in place
		bool active = false;     // the fall-back movement owns the bot
		bool hasGoal = false;
	} m_shaken;
	bool pickEmpiresShakenSpot(const Vector& origin, bool avoidCurrent, Vector& out) const;
	// Map change / new bot: gpGlobals->curtime restarts at 0, so stored times would block or misfire.
	void resetEmpiresSkirmishState(bool mapChange);
	struct EmpiresJoinFightState
	{
		float nextContactPost = 0.0f;
		int contactId = 0;
		int skipId = 0;
		Vector goal = Vector(0.0f, 0.0f, 0.0f);
		float started = 0.0f;
		float progressAt = 0.0f;
		float bestDist = 0.0f;
		float nextNav = 0.0f;
		float nextSearch = 0.0f;
	} m_joinFight;
	// Engineer heals hurt teammates nearby with the kit (bot_empires_heal.cpp).
	bool handleEmpiresHeal();
	void endEmpiresHeal(const char* reason, float skipFor);
	void tickEmpiresHealPatient();
	bool empiresHealPatientWaiting();
	bool isEmpiresHealPatientWaiting() const;
	EmpiresHumanFeel::HumanHealWaitState m_humanHealWait; // TODO 8.3: pause while a human heals us on foot
	EmpiresHumanFeel::Personality m_empiresPersonality = EmpiresHumanFeel::Personality::FRONTLINER;
	bool m_bEmpiresPersonalityLogged = false;
	EmpiresHumanFeel::Personality getEmpiresPersonality();
	EmpiresHumanFeel::PersonalityWeights getEmpiresPersonalityWeights();
	// Etappe C3: allocation-free, stateless squad doctrine evaluators (no loose fields on CBotEmpires).
	std::uint32_t getEmpiresDoctrineSeed() const;
	EmpiresSquadDoctrine::InfantryDoctrineProfile getEmpiresInfantryDoctrine(int knownClassId = -1);
	void describeEmpiresEngineerForDoctrine(EmpiresSquadDoctrine::EngineerCandidateDesc& out);
	EmpiresSquadDoctrine::EngineerDoctrineProfile getEmpiresEngineerSupportDoctrine();
	EmpiresSquadDoctrine::VehicleDoctrineProfile getEmpiresVehicleDoctrine(int chassis) const;
	// Badly hurt, no fight: walk to the nearest team engineer and wait there (TODO K5).
	void tickEmpiresSeekMedic();
	bool empiresSeekMedicActive() const { return m_seekMedic.userId >= 0; }
	void endEmpiresSeekMedic(const char* reason, float cooldown);
	struct EmpiresSeekMedicState
	{
		int userId = -1;
		float started = 0.0f;
		float nextCheck = 0.0f;
		float progressAt = 0.0f;
		float bestDist = 0.0f;
		float nextNav = 0.0f;
		float nearSince = 0.0f;
		int startHealth = 0;
		Vector navGoal = Vector(0.0f, 0.0f, 0.0f);
	} m_seekMedic;
	void holdEmpiresHealPosition();
	void lookEmpiresHealTarget(const Vector& at);
	struct EmpiresHealState
	{
		bool patientHeld = false;
		float nextLog = 0.0f;
		int target = 0;
		float humanCheck = 0.0f;
		int targetUserId = -1;
		int startHealth = 0;
		int lastHealth = 0;
		int skipUserId = -1;
		float skipUntil = 0.0f;
		float nextSearch = 0.0f;
		float started = 0.0f;
		float progressAt = 0.0f;
		float bestDistance = 0.0f;
		float nextNav = 0.0f;
		bool attacking = false;
		bool inReach = false;
		Vector navGoal = Vector(0.0f, 0.0f, 0.0f);
	} m_heal;
	// Non-engineers build/repair own unfinished buildings with +use (bot_empires_use_build.cpp).
	bool handleEmpiresUseBuild();
	void endEmpiresUseBuild(const char* reason, float skipFor);
	struct EmpiresUseBuildState
	{
		int target = 0;
		int stage = 0;
		int startHealth = 0;
		int lastHealth = 0;
		int skip = 0;
		float skipUntil = 0.0f;
		float nextSearch = 0.0f;
		float started = 0.0f;
		float progressAt = 0.0f;
		float bestDistance = 0.0f;
		float nextNav = 0.0f;
		float nextLog = 0.0f;
		float pressAt = 0.0f;
		float nextBlockLog = 0.0f;
		bool inReach = false;
		bool navIssued = false;
		Vector spot = Vector(0.0f, 0.0f, 0.0f);
		Vector aim = Vector(0.0f, 0.0f, 0.0f);
	} m_useBuild;
	// 5.8a / 3.17: Engineer carcass deconstruction (VF bay & base wrecks) + Grenadier bay enemy clear.
	struct EmpiresWreckClearState
	{
		int target = 0;
		int lastHp = -1;
		bool bay = false;
		bool attacking = false;
		bool progressLogged = false;
		float nextSearch = 0.0f;
		float nextNav = 0.0f;
		float progressAt = 0.0f;
		float bestDist = 1.0e9f;
		float bayEnemyNextNav = 0.0f;
	} m_wreckClear;
	struct ReviveRetry { int targetUserId; float until; };
	void tickEmpiresReviveGetUp();
	struct EmpiresReviveState
	{
		int target = 0;
		int targetUserId = -1;
		std::vector<ReviveRetry> retries;
		float until = 0.0f;
		float bestDistance = 0.0f;
		bool replanned = false;
		float nextNav = 0.0f;
		float sent = 0.0f;
		bool kitWork = false;
		float nextSearch = 0.0f;
		float nextLog = 0.0f;
		float deathTime = 0.0f;
		bool holdLogged = false;
		bool holdActive = false;
		float getUpSince = -1.0f;
		float getUpNextPress = 0.0f;
		float getUpStoodAt = -1.0f;
		float getUpHeight0 = -1.0f;
		int getUpPresses = 0;
	} m_revive;
	bool empiresSniperReady(edict_t* pEnemy, CBotWeapon* pWeapon);
	bool wantEmpiresRunOver(EmpiresVehicleBrain& v, edict_t* target, const Vector& targetAt, const Vector& origin,
		float now, int userId);
	void relaxEmpiresSniperScope();
	bool isEmpiresZoomActive(bool* outWeaponIronSights = nullptr) const;
	void resetEmpiresZoomIfNeeded(const char* reason, bool forceImmediate = false);
	void tickEmpiresZoomSafety();
	struct EmpiresSniperState
	{
		int lastWeaponIndex = -1;
		float zoomResetNextTap = 0.0f;
		int target = -1;
		int shots = 0;
		int toggleFails = 0;
		bool toggleExpect = false;
		float settleUntil = 0.0f;
		float nextShot = 0.0f;
		float toggleAt = 0.0f;
		float lastAim = 0.0f;
		float logAt = 0.0f;
		float toggleFailResetAt = 0.0f;
	} m_sniper;
	bool holdRespawnForRevive();
	// Engineer builds an MG turret on the front side of own refineries (bot_empires_turret_build.cpp).
	bool handleEmpiresRefineryTurret();
	// Engineer answers a vehicle's or teammate's ammo call with a supply crate (bot_empires_ammo_crate.cpp).
	bool handleEmpiresAmmoRequest();
	struct EmpiresAmmoCrateState
	{
		int stage = 0;      // 0 idle, 1 walk, 2 select, 3 aim, 4 observe
		int vehicle = -1;
		int receiverUserId = -1;
		int tries = 0;
		int baseline = 0;   // crates near the engineer before the attempt
		std::vector<int> before; // own crates near him then (index + serial * 4096)
		float stageAt = 0.0f;
		float nextNav = 0.0f;
		float nextSearch = 0.0f;
		float bestDist = 0.0f;   // nearest the walk got (progress check)
		float progressAt = 0.0f;
		Vector target = Vector(0.0f, 0.0f, 0.0f);
		Vector stand = Vector(0.0f, 0.0f, 0.0f); // after a miss: a new spot beside the vehicle
		bool move = false;
	} m_ammoCrate;
	struct EmpiresTurretBuildState
	{
		int refinery = 0;
		int attempt = 0;
		int building = 0;
		int buildItem = 1; // 1 = MG turret, 2 = ML turret
		int assignRejects = 0;
		bool repairRole = false; // skill plan: Repair first (builds turrets); Revive role stays with the team
		bool armed = false;
		Vector spot = Vector(0.0f, 0.0f, 0.0f);
		float yaw = 0.0f;
		float until = 0.0f;
		float nextNav = 0.0f;
		float nextSearch = 0.0f;
		float nextLog = 0.0f;
		// Turret upgrade (5.6, emp_eng_upgrade): own fully built turret, needs skill gate +0x121e.
		int upgrade = 0;
		int restrictSeen = -2;
		int upgradeLevel = 0;
		int upgradeSends = 0;
		float upgradeNextSearch = 0.0f;
		float upgradeUntil = 0.0f;
		float upgradeAimSince = 0.0f;
		float upgradeNextSend = 0.0f;
	} m_turretBuild;
	// Metadata for a placed/upgraded turret handed off to build-assignment so turret_refinery
	// releases its own ownership fields immediately while completion logging stays intact.
	struct EmpiresTurretBuildHandoff
	{
		int turretIndex = 0;
		int refineryIndex = 0;
		int buildItem = 1;
		float yaw = 0.0f;
	} m_turretHandoff;
	bool handleEmpiresTurretUpgrade();
	// Engineer deployables (bot_empires_deployables.cpp): camera/radar (kit items 4/5) at own refineries,
	// a three-part wall (item 6) on a refinery's enemy side.
	bool handleEmpiresEngineerDeployables();
	struct EmpiresDeployJob
	{
		int stage = 0;          // 0 idle, 1 walk, 2 select, 3 aim, 4 observe, 5 build up
		int item = 0;           // 4 camera, 5 radar, 6 walls
		int refinery = 0;
		int segment = 0;        // walls: next point 0..3 of the chained line
		int click = 0;          // walls: new pieces so far
		int tries = 0;
		int built = 0;          // entity being built up
		Vector stand;
		Vector aim[2];
		std::vector<int> before;
		std::vector<int> skip;  // wall pieces whose build-up timed out
		std::vector<std::pair<int, int>> pieceSeg; // wall piece key -> segment (1..3) it was placed with
		float stageAt = 0.0f;
		float until = 0.0f;
		float nextNav = 0.0f;
		float nextSearch = 0.0f;
		float bestDist = 0.0f;
		float radius = 0.0f;    // walls: middle piece distance from the refinery
		float progressAt = 0.0f;
		float radarBlockedUntil = 0.0f;
		float nextLog = 0.0f;
		float lastTick = 0.0f;
		bool resetChain = false; // walls: clear the kit point counter before the first point
		int chainResets = 0;     // resets in this job; 3 without a cleared counter end it (stall-escalate)
		bool sideFlip = false;
		int tangentStep = 0;     // build-up: 0 midpoint, 1 q1 (-28%), 2 q3 (+28%) along wall segment
		bool aimAlt = false;     // build-up: aim at the piece box center instead of the segment middle
		int lastHealth = -1;
		int progressHealth = -1;
		int progressPiece = -1;
		float buildAt = 0.0f;
		float reachAt = 0.0f;
		float healthAt = 0.0f;   // build-up: work from the far side of the piece
		bool firstPoint = false; // walls: the next click starts a chain (creates no piece)
		bool av = false;         // one piece against an enemy vehicle (bot_empires_anti_vehicle.cpp), refinery = the vehicle
	} m_deploy;
	// Enemy vehicle and nothing to hurt it with: cover, wall, ML turret (bot_empires_anti_vehicle.cpp).
	bool handleEmpiresAntiVehicle();
	bool startEmpiresAvTurret(edict_t* vehicle, const Vector& at, float dist);
	bool startEmpiresAvWall(edict_t* vehicle, const Vector& at, float dist);
	bool tickEmpiresAvWalls(float now);
	// Inside the hull of a live enemy vehicle: how long, how far off its centre line, and did it kill?
	void tickEmpiresUnderVehicle();
	void endEmpiresUnderVehicle(const char* result);
	struct EmpiresUnderVehicleState
	{
		int vehicle = 0;
		float since = 0.0f;
		float sampleAt = 0.0f;
		float speed = 0.0f;
		float lateral = 0.0f;
		Vector vehicleAt = Vector(0, 0, 0);
	} m_underVehicle;
	struct EmpiresAntiVehicleState
	{
		bool turret = false;
		bool wall = false;
		bool wallsLeft = false;
		bool avoidCover = false; // hurt() called for a seen vehicle, not for a hit
		std::vector<std::pair<int, int>> walls; // entity, serial
		EmpiresAntiVehicle::CoverBudget cover;
		int vehicle = 0;
		float dist = 0.0f;
		float distAt = 0.0f;
		float next = 0.0f;
		float logNext = 0.0f;
		float wallNext = 0.0f;
		float turretNext = 0.0f;
		float recycleNext = 0.0f;
		float safeSince = 0.0f;
		float wallCommandNext = 0.0f;
	} m_antiVehicle;
	// Grenadier: mortar against soldiers, rockets for vehicles (rcbot_empires_grenadier_mortar).
	CBotWeapon* getBestWeapon(edict_t* pEnemy, bool bAllowMelee = true, bool bAllowMeleeFallback = true,
		bool bMeleeOnly = false, bool bExplosivesOnly = false) const override;
	bool handleEmpiresMortarSoldier();
	bool empiresMortarUnusable() const;
	bool empiresMortarSoldierPoint(edict_t* enemy, Vector& point) const;
	bool handleEmpiresGrenadierTurretAttack();
	bool handleEmpiresBuildingAttack();
	bool handleEmpiresWallDeconstruct();
	bool handleEmpiresMoveAnchorHold();
	bool handleEmpiresGuardOrderHold();
	void clearEmpiresMoveAnchor(const char* reason = nullptr);
	struct EmpiresMoveAnchorState
	{
		bool active = false;
		Vector pos = vec3_origin;
		float until = 0.0f;
		float scanAt = 0.0f;
	} m_moveAnchor;
	struct EmpiresWallDeconstructState
	{
		MyEHandle breachWall;
		float breachWallUntil = 0.0f;
		MyEHandle target;
		float start = 0.0f;
		float progressAt = 0.0f;
		int lastHealth = -1;
		float nextNav = 0.0f;
		float deselectAt = 0.0f;
		bool attacking = false;
		float skipLogAt = 0.0f;
	} m_wallDeconstruct;
	// A grenadier with rockets breaks off any task, commander orders included, for an RPG shot at an
	// enemy vehicle in range and sight (bot_empires_objective.cpp).
	bool handleEmpiresRocketVehicle();
	void armEmpiresRocket(edict_t* target, edict_t* launcher, int ammoType, const QAngle& aim, int health,
		const char* rpgName);
	// Scout stun / rifleman sticky on enemy vehicles, also under bot orders (rcbot_empires_infantry_vehicle_grenades).
	bool handleEmpiresGrenadeVehicle();
	void trackEmpiresGrenadeVehicle(float now);
	struct EmpiresGrenadeVehicleState
	{
		bool active = false;
		float next = 0.0f;
		float logAt = 0.0f;
		float progressAt = 0.0f;
		float progressDist = 0.0f;
		MyEHandle hit;
		float hitAt = 0.0f;
		float hpBefore = 0.0f;
	} m_grenadeVehicle;
	void abortEmpiresBuildingAction(const char* reason);
	void holsterEmpiresGrenadeIfHeld(const char* reason);
	bool armEmpiresSeismicThrow(float now, int userId, int team);
	void tickEmpiresSeismicTrack();
	bool handleEmpiresDoorButton();
	bool handleEmpiresTurretRocketFallback(edict_t* turret, float range, int health, bool logFailure);
	void tickEmpiresTurretRocket();
	bool isInsideEmpiresTurretThreat(const Vector& point);
	bool isEmpiresTurretThreatOnLine(const Vector& a, const Vector& b);
	bool pickEmpiresNavmeshGoal();
	void handleEmpiresDefendMines(float now);
	void handleEmpiresRoadMines(float now);
	EmpiresHumanFeel::GroupPushWaitState m_groupPushWait;
	int countOwnEmpiresMines(std::vector<Vector>* positions = nullptr);
	void endEmpiresNavmeshGoal(const char* event, const char* reason,
		float avoidSeconds);
	int findEmpiresSquadLeader(int team, int squad) const;
	void tickEmpiresSquadLeadershipPolicy();
	void tickEmpiresDeadSquadLeadership();
	bool handleEmpiresFollowHumanSquadLeader(bool regroupOnly);
	void updateEmpiresVacancyReviveIntervention();
	static bool readLeadActuationParty(CBotEmpires* reader,
		RCBotEmpiresLeadActuation::LeadActuationParty& party);
	int countEmpiresSquadBots(int team, int squad) const;
	void resetEmpiresSquadGoalState();
	void ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain domain,
		const char* subjectId, std::uint64_t domainGeneration,
		const char* reason);
	void reuseEmpiresRecoveryEpisode(const char* reason);
	void endEmpiresRecoveryEpisode(const char* reason);
	void observeEmpiresRecoveryEpisode();
	void observeEmpiresRecoveryDomainExhausted(const char* reason);
	void observeEmpiresRecoveryProgress(const char* reason);
	bool isEmpiresCaptureCandidateSuppressed(int pointIndex);
	bool hasActiveEmpiresSquadRecoveryGoal() const;
	int recoveryEpisodeBotId() const;
	void maybeSpotEmpiresEnemy();
	void observeNormalSpawn();
	void logNormalSpawnInventory() const;
	bool submitNormalSpawnUserCmd(int buttons, const char* phase);
	bool readEmpiresCommanderMove(Vector& target, bool& synthetic,
		bool& expired, int& commandType) const;
	void onNavigationIntentStarted(
		const RCBotNavigation::NavigationIntent& intent) override;
	void onNavigationAttemptStarted(
		const RCBotNavigation::NavigationIntent& intent) override;
	void onNavigationIntentTerminal(
		const RCBotNavigation::NavigationIntent& intent,
		RCBotNavigation::Result result, const char* reason) override;
	bool isEmpiresCommanderMoveActive() const;
	bool handleEmpiresCommanderMoveProviderNeutral();
	bool isNearUncapturedEmpiresFlag(float maxDist2D) const;
	bool ownsEmpiresSquadSpatialMovement() const;
	void logEmpiresCommanderMoveDiagnostic(const char* phase,
		const CBotCmd* outgoing = nullptr, bool force = false);
	void clearEmpiresCommanderMoveState(const char* reason);
	bool requestEmpiresCaptureApproach();
	bool isEmpiresCaptureApproachPointStillValid();
	// Diagnostic-only stable identity for combat/objective event correlation.
	// The returned string contains values, never entity pointers.
	std::string getEmpiresCombatCorrelation(const edict_t* target = nullptr);
	// Diagnostic-only route-attempt identity. This updates no gameplay policy;
	// it is advanced only when an existing capture route is issued.
	void beginEmpiresCaptureRouteAttempt();
	// Diagnostic-only: emits CAPTURE_ROUTE_TERMINAL when a capture route
	// drains before arrival. Read-only; never changes retry/latch/nav state.
	void emitEmpiresCaptureRouteTerminal(const bool combatResume,
		const bool consumeRetry, const char* decision,
		const bool combatLatchBefore = false,
		const bool objectiveValidBefore = false,
		const int retryBefore = -1,
		const std::uint64_t nextAttemptGeneration = 0);
	// Clears start-anchor recovery state with the capture context it is
	// bound to. Called at every site that tears down capture state.
	void clearEmpiresStartAnchorRecovery();
	// Read-only anchor probe for the live capture route: reports the current
	// RouteAnchorStatus without starting movement. Never changes nav state.
	RouteAnchorStatus probeEmpiresCaptureRouteAnchors();
	// Starts one bounded re-anchor leg when a capture drain meets the
	// NO_START_ANCHOR zero-progress contract. Issues the schedule and
	// telemetry; consumes no retry budget. Returns true when issued.
	bool tryStartEmpiresStartAnchorRecovery(const bool combatResume);
	// Finishes a drained recovery leg: re-issues the normal capture route
	// when anchors are resolvable again, else records failure and returns
	// false so existing retry/reject accounting takes over.
	bool tryFinishEmpiresStartAnchorRecovery(const bool combatResume);
	// Telemetry-only: logs and records a START_ANCHOR_RECOVERY_* event with
	// userid, point, start/end position, displacement, duration, attempt,
	// and resulting anchor status. Never changes behavior state.
	void recordEmpiresStartAnchorRecoveryEvent(const char* eventName,
		const char* reason, const Vector& startOrigin, float startTime,
		int reentryWaypoint);
	void prepareEmpiresEnemyLosFixture();
	bool beginNormalRespawn();
	void tickEmpiresDeadSpawnValidation();
	bool isEmpiresSpawnCandidateStillValid(int team, int spawnId, const edict_t* spawnEdict, const char** outReason = nullptr) const;
	bool readEmpiresClass(const edict_t* pEdict, int& classId, bool& classDesired,
		bool& classDesiredKnown, const char*& propertyName) const;
	bool resolveEmpiresLiveSpawnId(int team, int& spawnId, edict_t*& spawnEdict) const;
	bool readEmpiresIntProperty(const edict_t* pEdict, const char* propertyName, int& value) const;
	bool readEmpiresBoolProperty(const edict_t* pEdict, const char* propertyName, bool& value) const;
	bool readEmpiresFloatProperty(const edict_t* pEdict, const char* propertyName, float& value) const;
	bool readEmpiresWeaponFloatProperty(const edict_t* pEdict,
		const char* propertyName, float& value) const;
	bool readEmpiresWeaponHandleProperty(const edict_t* pEdict,
		const char* propertyName, int& entityIndex) const;
	bool readEmpiresEntityHandleProperty(const edict_t* pEdict,
		const char* propertyName, int element, int& entityIndex) const;
	bool findEmpiresVehicleFactory(int team, edict_t*& factory,
		Vector& origin, int& factoryTeam) const;
	void handleEmpiresMortarAction();
	bool findEmpiresMortarAim(const Vector& eye, const Vector& target, bool checkArc,
		QAngle& angles, Vector& launchOrigin, Vector& hitPoint) const;
	void failEmpiresMortarAction(const char* reason);
	bool isEmpiresMortarActionActive() const;
	bool isEmpiresEngineerRepairActionActive() const;
	bool handleEmpiresBarracksRepair();
	bool isEmpiresEngineerBuildActionActive() const;
	bool isEmpiresEngineerResupplyActionActive() const;
	bool isEmpiresEngineerResupplyNeeded() const;
	bool findEmpiresEngineerNearbySupportTarget(int& buildingIndex) const;
	edict_t* findEmpiresNearbyUnbuiltBuilding(float& outDist2D, int& outHp, int& outMaxHp);
	bool findEmpiresEngineerSupportTarget(int& buildingIndex,
		int& waypointId, Vector& waypointOrigin) const;
	bool findEmpiresEngineerAmmoSource(int team, edict_t*& source,
		Vector& sourceOrigin) const;
	void interruptEmpiresEngineerSupportForCombat(const char* reason);
	void interruptEmpiresEngineerResupplyForCombat(const char* reason);
	void handleEmpiresEngineerRepairAction();
	void completeEmpiresEngineerRepairAction(int healthAfter, int maxHealth,
		const char* reason = "build-assign-complete");
	void failEmpiresEngineerRepairAction(const char* reason);
	void handleEmpiresEngineerBuildAction();
	void failEmpiresEngineerBuildAction(const char* reason);
	// Fails a build action that is well past its deadline because its handler was not ticked; logs the blockers.
	bool watchdogEmpiresEngineerBuildAction(const char* where);
	void handleEmpiresEngineerResupplyAction();
	void failEmpiresEngineerResupplyAction(const char* reason);
	bool isEmpiresMineActionActive() const;
	void handleEmpiresMineAction();
	void failEmpiresMineAction(const char* reason);
	bool isEmpiresScoutBinocularActionActive() const;
	void handleEmpiresScoutBinocularAction();
	void failEmpiresScoutBinocularAction(const char* reason);
	bool requestEmpiresScoutBinocularTarget(edict_t* pTargetEdict,
		bool targetBuilding = false);
	bool readEmpiresEntityIntProperty(const edict_t* pEdict,
		const char* propertyName, int& value) const;
	bool readEmpiresEntityBoolProperty(const edict_t* pEdict,
		const char* propertyName, bool& value) const;
	bool writeEmpiresEntityIntProperty(const edict_t* pEdict,
		const char* propertyName, int value) const;
	void debugBeforeRunPlayerMove(const CBotCmd& command) override;
	void debugAfterRunPlayerMove(const CBotCmd& command) override;
	bool readEmpiresDebugIntProperty(const edict_t* pEdict,
		const char* propertyName, int& value) const;
	bool readEmpiresDebugFloatProperty(const edict_t* pEdict,
		const char* propertyName, float& value) const;
	void resetNormalStartState();

	// Normal Empires bots start unassigned. Keep team selection explicit and
	// wait for the public team readback before generic bot thinking continues.
	struct EmpiresNormalStartState
	{
		float deadSpawnValidateNext = 0.0f;
		bool initialRolloutStaggered = false;
		bool teamStartComplete = false;
		bool teamCommandPending = false;
		bool teamStartFailed = false;
		int team = -1;
		int teamFrames = 0;
		float teamDeadline = 0.0f;
		const edict_t* teamEdict = nullptr;
		bool classStartComplete = false;
		bool classCommandPending = false;
		bool classStartFailed = false;
		bool loadoutRequested = false;
		bool loadoutAccepted = false;
		int cls = -1;
		int classFrames = 0;
		float classDeadline = 0.0f;
		EmpiresNormalSpawnState spawnState = EmpiresNormalSpawnState::IDLE;
		int spawn = -1;
		int spawnExcludeId = -1;
		int spawnRetryCount = 0;
		float spawnRetryAfter = 0.0f;
		int spawnFrames = 0;
		float spawnDeadline = 0.0f;
		float spawnObserveDeadline = 0.0f;
		float spawnConfirmEarliestTime = 0.0f;
		int spawnExpectedIndex = -1;
		int spawnExpectedUserId = -1;
		const edict_t* spawnExpectedEdict = nullptr;
		// Diagnostic identity of the map spawn selected for the current normal
		// lifecycle.  This is observed only; it never changes spawn behavior.
		const edict_t* spawnSelectionEdict = nullptr;
		bool spawnEligibilityLogged = false;
		bool spawnLastLifeStateKnown = false;
		int spawnLastLifeState = -1;
		bool spawnLastTimerKnown = false;
		float spawnLastTimer = 0.0f;
		bool startGameEntryLogged = false;
		bool thinkObserverEntryLogged = false;
		// Engine reuses the same edict address after a bot is kicked. Track the
		// user id as the client-generation identity so a fresh bot cannot inherit
		// the previous normal lifecycle/path state.
		int lifecycleUserId = -1;
		// player_death is the earliest reliable normal-bot lifecycle signal. It is
		// consumed by suppressBotThink(); live-state polling remains the fallback.
		bool deathEventPending = false;
	} m_normalStart;
	struct EmpiresFootCombatState
	{
		// One current visible Empires enemy may own one normal CFindPathTask. This
		// is deliberately a small bridge to existing RCBot2 scheduling, not a new
		// combat or navigation system.
		MyEHandle approachTarget;
		bool approachTaskIssued = false;
		// Diagnostic-only throttle for the combat-relevance IGNORE log (engine
		// time of the next permitted log). Never consulted by any decision: the
		// relevance predicates are pure functions of live inputs, so a reset
		// can only restore identical decisions (see REL-X1).
		float relevanceIgnoreLogTime = 0.0f;
		MyEHandle lastSpotTarget;
		float nextSpotTime = 0.0f;
		bool lastEnemyObscured = false;
		bool lastEnemySearchActive = false;
		bool lastEnemySearchTaskLogged = false;
		bool engaged = false;
		float reactionUntil = 0.0f;
		// Last enemy memory came from a teammate report, not from this bot's own sight.
		bool lastEnemyReported = false;
		float intelReportAt = 0.0f; // 3.20 throttle for EmpiresTeamIntelReportSight
		float nextCallout = 0.0f;
		float nextBinocularSpot = 0.0f;
		float scoutHideUntil = 0.0f;
		float scoutHideCooldownUntil = 0.0f;
		// Cached real weapon fire-line verdict (separated from optical sight so grates
		// never blind perception yet block wasted fire / grenade throws into barriers).
		MyEHandle fireLineTarget;
		float fireLineCheckedAt = -1.0f;
		unsigned fireLineMask = 0u;
		int fireLineVerdict = 0;
		float fireLineBlockedSince = -1.0f;
		float fireLineLogAt = 0.0f;
	} m_footCombat;
	struct EmpiresHurtCoverState
	{
		float meshCoverUntil = 0.0f;
		bool coverScheduleActive = false;
		float coverHoldLogAt = 0.0f; // throttle for the cover holding-fire diagnostic
		EmpiresSkirmishLogic::HurtWindow hurtWindow; // 3.25b hurt-cover trigger (35 % HP in 2 s, cooldown)
		float hurtSkipLogAt = 0.0f;
		float hurtLookLogAt = 0.0f;
		int lastHealth = 0; // modThink: notice damage without a player_hurt event
		// 3.25b health polling (no player_hurt in Empires): set while modThink feeds a drop into hurt().
		bool polledHurt = false;
		bool polledHurtInterruptEngineer = false;
		int polledHurtDamage = 0;
		bool polledHurtOriginValid = false;
		Vector polledHurtOrigin = Vector(0.0f, 0.0f, 0.0f);
		int polledHurtHits = 0;      // diagnostic since the last hurt-poll line
		int polledHurtDamageSum = 0;
		float polledHurtLogAt = 0.0f;
	} m_hurtCover;
	void logEmpiresHurtCoverSkip(const char* reason, int healthNow);
	void pollEmpiresHurt(int health, bool worldDamage, const Vector* damageOrigin);
	struct EmpiresCaptureState
	{
		bool approachIssued = false;
		bool holdIssued = false;
		int approachPoint = -1;
		int routeWaypoint = -1;
		int approachRetries = 0;
		// One-shot cause marker: tactical combat removed the live capture
		// schedule. The next capture accounting decision consumes it and resumes
		// a still-valid objective without spending retry budget.
		RCBotEmpiresCaptureRetry::CaptureInterruptionLatch interruptionLatch;
		// Bounded start-anchor recovery for capture drains that fail anchoring
		// before any useful route exists (NO_START_ANCHOR, zero progress). One
		// re-anchor leg per capture point; cleared with all other capture state
		// on teardown, death, setup, fixture release, recovery, or map-memory
		// free so stale recovery can never affect a later objective.
		RCBotEmpiresStartAnchorRecovery::StartAnchorRecoveryState
			startAnchorRecovery;
		int startAnchorRecoveryWaypoint = -1;
		Vector startAnchorRecoveryStartOrigin = Vector(0.0f, 0.0f, 0.0f);
		float startAnchorRecoveryStartTime = 0.0f;
		// Per-bot bounded memory for a capture route that exhausted its retries
		// before arrival; it prevents immediate same-point arbitration churn.
		int rejectedPoint = -1;
		Vector approachOrigin = Vector(0.0f, 0.0f, 0.0f);
		Vector approachStartOrigin = Vector(0.0f, 0.0f, 0.0f);
		float nextApproachTime = 0.0f;
		float nextApproachProgressLogTime = 0.0f;
		float holdDeadline = 0.0f;
		float rejectedUntil = 0.0f;
		// Diagnostic-only: engine time when the current capture route attempt was
		// issued (fresh selection or retry). Gates the per-bot task-terminal slot
		// so the CAPTURE_ROUTE_TERMINAL event only reports terminals recorded
		// since this attempt. Never branches behavior. -1 when no route active.
		float routeIssuedTime = -1.0f;
		std::uint64_t objectiveGeneration = 0;
		// Diagnostic-only identity for each issued capture route. It is distinct
		// from objective generation: a same-objective combat resume gets a new
		// route attempt while retaining the objective episode.
		std::uint64_t routeAttemptGeneration = 0;
	} m_capture;
	struct EmpiresRecoveryState
	{
		RCBotRecovery::EpisodeTracker tracker;
		RCBotRecovery::RecoveryEpisodePolicy policy;
		int capturePoint = -1;
		int captureProgress = -1;
		int lastTeam = -1;
		int squadTeam = -1;
		int squad = -1;
		int squadGeneration = -1;
		int squadWaypoint = -1;
	} m_recovery;
	struct EmpiresEngineerSupportState
	{
		bool taskIssued = false;
		bool nearby = false;
		bool resupplyTaskIssued = false;
		int buildingIndex = -1;
		int waypoint = -1;
		// A routed support waypoint that failed to reach is temporarily excluded
		// for this bot so the next normal arbitration can try another valid anchor
		// for the same building instead of repeating the identical dead route.
		int rejectedBuildingIndex = -1;
		int rejectedWaypoint = -1;
		int resupplyWaypoint = -1;
		Vector waypointOrigin = Vector(0.0f, 0.0f, 0.0f);
		Vector resupplyWaypointOrigin = Vector(0.0f, 0.0f, 0.0f);
		float nextTime = 0.0f;
		float unbuiltAssistNext = 0.0f;
		float rejectedUntil = 0.0f;
		float nextResupplyTime = 0.0f;
	} m_engSupport;
	struct EmpiresMortarState
	{
		MyEHandle soldier;
		int soldierHp = 0;
		int blocked = 0;
		float soldierCheck = 0.0f;
		float soldierNext = 0.0f;
		float blockedUntil = 0.0f;
		float hiddenLogAt = 0.0f; // 3.20 throttle for building-mortar skip reason=not-known
		// Cooldown for the bounded visible-enemy Grenadier mortar tactic. The
		// existing mortar action owns all input/state after the request is accepted.
		float nextVisibleTime = 0.0f;
		EmpiresMortarActionState state = EmpiresMortarActionState::IDLE;
		int team = -1;
		int expectedIndex = -1;
		int expectedUserId = -1;
		const edict_t* expectedEdict = nullptr;
		const edict_t* weapon = nullptr;
		int shellBaseline = 0;
		int shellIndex = -1;
		int ammoBefore = -1;
		int ammoAfter = -1;
		int frames = 0;
		bool postureLogged = false;
		bool attackLogged = false;
		bool releaseLogged = false;
		float deadline = 0.0f;
		float shellDeadline = 0.0f;
		bool aimRequested = false;
		bool aimCheckArc = false;
		int aimTargetWaypoint = -1;
		Vector aimTarget = Vector(0.0f, 0.0f, 0.0f);
		QAngle aimAngles = QAngle(0.0f, 0.0f, 0.0f);
		Vector aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
		bool aimComputed = false;
		bool aimViewApplied = false;
		bool aimProcessedLogged = false;
		int aimTrajectorySamples = 0;
		float aimLastSampleTime = 0.0f;
		Vector aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
		Vector aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	} m_mortar;
	struct EmpiresEngineerRepairAction
	{
		EmpiresEngineerRepairActionState state = EmpiresEngineerRepairActionState::IDLE;
		MyEHandle barracks;
		float barracksScanAt = 0.0f;
		float barracksHoldUntil = 0.0f;
		int team = -1;
		int expectedIndex = -1;
		int expectedUserId = -1;
		const edict_t* expectedEdict = nullptr;
		const edict_t* building = nullptr;
		int buildingIndex = -1;
		int healthBefore = -1;
		int healthLast = -1;
		int maxHealth = -1;
		int frames = 0;
		float deadline = 0.0f;
		float deselectNext = 0.0f;  // rate limit for engSelect 0 before repairing
		float approachLast = 0.0f;  // view-ray distance last frame while walking in
		bool requireFullHealth = false;
		bool progressLogged = false;
		// Etappe B1 (2/3): Fire-proof repair contact & clip consumption tracking.
		float noGainSince = 0.0f;
		int lastKitClip = -1;
		int clipDropCount = 0;
		int directHitFrames = 0;
		int lowClipHitFrames = 0;
		int firingFrames = 0;
		bool buildingTookDamage = false;
		bool verifiedContact = false;
		bool lastFailIneffectiveBeam = false;
		void resetContactTracking(float nowTime = 0.0f)
		{
			noGainSince = nowTime;
			lastKitClip = -1;
			clipDropCount = 0;
			directHitFrames = 0;
			lowClipHitFrames = 0;
			firingFrames = 0;
			buildingTookDamage = false;
			verifiedContact = false;
			lastFailIneffectiveBeam = false;
		}
	} m_engRepairAction;
	struct EmpiresEngineerBuildAction
	{
		EmpiresEngineerBuildActionState state = EmpiresEngineerBuildActionState::IDLE;
		int team = -1;
		int item = 1; // 1 = MG turret, 2 = ML turret
		int expectedIndex = -1;
		int expectedUserId = -1;
		const edict_t* expectedEdict = nullptr;
		int targetWaypoint = -1;
		int baselineTurrets = 0;
		int baselineMaxIndex = -1;
		int resultIndex = -1;
		int frames = 0;
		bool commandRequested = false;
		bool completionCommandRequested = false;
		bool attackSubmitted = false;
		bool baselineLogged = false;
		bool selectionLogged = false;
		bool resultObservedLogged = false;
		bool requireFullHealth = false;
		int lastTraceIndex = -2;
		int lastTraceOwner = -2;
		int lastTraceMoveParent = -2;
		int lastTraceParent = -2;
		int lastTraceInfoOwner = -2;
		int lastTraceInfoParent = -2;
		int lastTraceInfoMoveParent = -2;
		int lastTraceInfoRootMoveParent = -2;
		int lastTraceHealth = -2;
		int lastTraceMaxHealth = -2;
		int lastTraceFullyBuilt = -2;
		Vector target = vec3_origin;
		float deadline = 0.0f;
	} m_engBuildAction;
	struct EmpiresCommanderMoveState
	{
		bool testActive = false;
		Vector testTarget = vec3_origin;
		bool routeIssued = false;
		// Commander order type that started the route (1 move, 2 attack location, 3 attack target,
		// 4 guard; reverse-engineering/notes/commander-order-types.md) and its target entity (3/4).
		int orderType = 0;
		mutable int orderTargetEnt = 0; // written by the const reader
		float orderRearmAt = 0.0f;
		int orderSeenType = -1;
		bool finished = false;
		bool failed = false;
		bool synthetic = false;
		bool retrying = false;
		bool stuck = false;
		bool temporarilyPaused = false; // TODO 72: brief hurt-cover pause without failing/dropping order
		int retries = 0;
		float retryAt = 0.0f;
		Vector target = vec3_origin;
		int generation = 0;
		std::uint64_t navigationIntentId = 0;
		Vector previousTarget = vec3_origin;
		float nextDiagnosticLog = 0.0f;
		float nextCommandDiagnosticLog = 0.0f;
		bool diagnosticCommandPending = false;
		int diagnosticCommandNumber = -1;
		RCBotCommanderOrder::CommanderMoveOrderAdapter shadow;
	} m_commanderMove;
	struct EmpiresSquadSpatialState
	{
		bool childActive = false;
		RCBotOrder::OrderKey parentOrder;
		RCBotOrder::OrderKey childExecution;
		RCBotOrder::RecipientId memberId = 0;
		std::uint64_t requestToken = 0;
		std::uint64_t navigationIntentId = 0;
		std::uint64_t slotId = 0;
		RCBotOrder::Generation generation = 0;
		std::uint64_t decisionRevision = 0;
		RCBotOrder::Generation formationGeneration = 0;
		std::uint8_t claimKind = 0;
		std::uint64_t claimId = 0;
		RCBotOrder::Generation claimGeneration = 0;
		Vector target = vec3_origin;
	} m_squadSpatial;
	struct EmpiresEngineerResupplyAction
	{
		EmpiresEngineerResupplyActionState state = EmpiresEngineerResupplyActionState::IDLE;
		int team = -1;
		int expectedIndex = -1;
		int expectedUserId = -1;
		const edict_t* expectedEdict = nullptr;
		const edict_t* source = nullptr;
		int sourceIndex = -1;
		Vector sourceOrigin = vec3_origin;
		Vector fixtureOrigin = vec3_origin;
		bool fixturePositionCorrected = false;
		bool fixturePositionDriftLogged = false;
		bool fixtureMode = true;
		// Development-only precondition probe. It consumes the current primary
		// through normal input and then hands control back to normal getTasks().
		bool depletionOnly = false;
		// One-shot diagnostic for the handoff from the bounded depletion probe to
		// the normal Engineer resupply selector.
		bool handoffCheckLogged = false;
		int ammoType = -1;
		int ammoBefore = -1;
		int ammoLast = -1;
		int clipBefore = -1;
		int clipLast = -1;
		int frames = 0;
		bool useSubmitted = false;
		bool useInputLogged = false;
		bool usePreRunLogged = false;
		bool useProcessedLogged = false;
		bool useTraceBlockedLogged = false;
		bool baselineLogged = false;
		bool depletionAttackSubmitted = false;
		bool depletionReadinessLogged = false;
		bool depletionReloadSubmitted = false;
		bool depletionComplete = false;
		float deadline = 0.0f;
	} m_engResupplyAction;
	struct EmpiresMineState
	{
		float roadMineNext = 0.0f;
		// Cooldown for the bounded Grenadier action that can follow a completed
		// last-known-enemy search. The existing mine action owns all input/state.
		float nextLastKnownTime = 0.0f;
		EmpiresMineActionState state = EmpiresMineActionState::IDLE;
		int team = -1;
		int expectedIndex = -1;
		int expectedUserId = -1;
		const edict_t* expectedEdict = nullptr;
		const edict_t* weapon = nullptr;
		int projectileBaseline = 0;
		int projectileIndex = -1;
		int ammoBefore = -1;
		int ammoAfter = -1;
		int frames = 0;
		int deployObservations = 0;
		int settledFrames = 0;
		int triggerTargetUserId = -1;
		int triggerTargetIndex = -1;
		int triggerTargetHealthBefore = -1;
		int triggerTargetHealthAfter = -1;
		const edict_t* triggerTargetEdict = nullptr;
		bool triggerMode = false;
		float triggerDelaySeconds = 0.0f;
		bool triggerPositionLogged = false;
		bool triggerHoldLogged = false;
		bool triggerImpactLogged = false;
		bool triggerNaturalDeathLogged = false;
		bool attackLogged = false;
		bool releaseLogged = false;
		bool deployLogged = false;
		int activationLast = -1;
		bool activationUnavailableLogged = false;
		bool activationLogged = false;
		float deployedTime = 0.0f;
		float deadline = 0.0f;
		float projectileDeadline = 0.0f;
	} m_mine;
	struct EmpiresScoutBinoState
	{
		EmpiresScoutBinocularActionState state = EmpiresScoutBinocularActionState::IDLE;
		int expectedIndex = -1;
		int expectedUserId = -1;
		const edict_t* expectedEdict = nullptr;
		const edict_t* targetEdict = nullptr;
		int targetIndex = -1;
		int targetUserId = -1;
		int targetTeam = -1;
		bool targetBuilding = false;
		const edict_t* weapon = nullptr;
		int frames = 0;
		float deadline = 0.0f;
		float aimUntil = 0.0f;
		bool attackLogged = false;
		bool releaseLogged = false;
		bool propertyBaselineLogged = false;
		bool spotTransitionLogged = false;
		int baselineSpotter = -1;
		bool baselineSpotterKnown = false;
		bool baselineSpotted = false;
		bool baselineSpottedKnown = false;
		int baselineVisibilityState = -1;
		bool baselineVisibilityKnown = false;
	} m_scoutBino;
	struct EmpiresPlayerObservationCache
	{
		int state[RCBOT_MAXPLAYERS] = {};
		const edict_t* edict[RCBOT_MAXPLAYERS] = {};
		int userId[RCBOT_MAXPLAYERS] = {};
	} m_playerObs;
	struct EmpiresSquadState
	{
		float leadPolicyNext = 0.0f;
		bool leadPolicyPending = false;
		float humanFollowNextNav = 0.0f;
		Vector humanFollowGoal = vec3_origin;
		int observed = -1;
		int positionObserved = -1;
		bool leaderObserved = false;
		bool leaderKnownObserved = false;
		float nextActionTime = 0.0f;
		int joinAttempts = 0;
		bool goalTaskIssued = false;
		bool goalReached = false;
		int goalGeneration = -1;
		int goalWaypoint = -1;
		int goalLeaderUserId = -1;
		int goalRecoveryAttempts = 0;
		Vector goalOrigin = vec3_origin;
		Vector goalTarget = vec3_origin;
	} m_squad;
	// Sprint (IN_SPEED, CGameMovement::Sprint 0x3f1940; stamina float CEmpPlayer+0x1148, 0..100).
	struct EmpiresSprintState
	{
		bool active = false;
		float forceUntil = 0.0f; // a task wants a sprint now (scout stun closing)
		float logAt = 0.0f;
		float checkLogAt = 0.0f; // separate 2s diagnostic log timer so active sprints are visible
		float checkAt = 0.0f;  // stamina must fall while the key is held
		float checkStamina = -1.0f;
		float releaseUntil = 0.0f; // short release for a fresh press
	} m_sprint;
	struct EmpiresNavGoalAvoid
	{
		int entity = -1;
		float until = 0.0f;
		int noPathStreak = 0;
		unsigned blockGen = 0u;
		bool resetOnBlockGen = false;
	};
	struct EmpiresNavGoalState
	{
		bool active = false;
		int type = -1;
		int entity = -1;
		char cls[48] = {};
		Vector origin = Vector(0, 0, 0);
		float start = 0.0f;
		float deadline = 0.0f;
		float holdUntil = 0.0f;
		bool arrivedAtCapture = false;
		float captureHoldProgressAt = 0.0f;
		int captureHoldProgress = -1;
		bool captureHoldNudged = false;
		// Grenadier mines around a defended point (max 8 live per player: a 9th
		// blows up the oldest).
		int defendHoldEntity = -1;
		Vector defendHoldOrigin = Vector(0.0f, 0.0f, 0.0f);
		float defendMineNext = 0.0f;
		float defendMineAimUntil = 0.0f;
		bool defendMineFullLogged = false;
		float nextPick = 0.0f;
		int quickDrops = 0; // consecutive goals dropped right after the pick (bot_empires_goal_roam.h)
		int retries = 0;
		int attempts = 0;          // all retries, learned ones included
		unsigned blockMark = 0;    // RCBotNavMesh::BlockGeneration at the last request
		unsigned picks = 0;
		std::vector<EmpiresNavGoalAvoid> avoid;
		int avoidNext = 0;
		int alertSkipEntity = 0; // base alert skipped while avoided (logged once)
		int resumeEntity = -1;   // TODO 72: interrupted objective resumed after hurt-cover/revive/heal
		int resumeType = -1;
		float resumeUntil = 0.0f;
	} m_navGoal;
	struct EmpiresTurretThreatState
	{
		int entity = 0;             // entity index of the turret that shot or threatens us
		Vector origin = Vector(0.0f, 0.0f, 0.0f);
		float range = 0.0f;
		int level = 1;              // TODO 74: 1 / 2 / 3 (MG turret level)
		float until = 0.0f;
		bool retreatPending = false;
		bool retreating = false;
		bool retreatIsLosCover = false; // TODO 74: true when ducking behind local LOS cover inside killzone
		Vector retreatPoint = Vector(0.0f, 0.0f, 0.0f);
		float retreatDeadline = 0.0f;
		// Re-asks of a drained retreat route; a point without a path is skipped for 30 s (coast 20261128-164103:
		// #16/#8 re-planned an unreachable retreat point 480/307 times under turret fire).
		int retreatReasks = 0;
		float retreatNextAsk = 0.0f;
		Vector retreatFailed = Vector(0.0f, 0.0f, 0.0f);
		float retreatFailedUntil = 0.0f;
		float proactiveCheckAt = 0.0f;       // TODO 74: throttle proactive Lv2/3 sight check
		float proactiveCooldownUntil = 0.0f; // TODO 74: brief cooldown after finishing proactive cover
		MyEHandle hitBy;
		MyEHandle fireTarget;
	} m_turretThreat;
	struct EmpiresTurretAttackState
	{
		MyEHandle rocketTarget;
		MyEHandle rocketWeapon;
		QAngle rocketAim = QAngle(0.0f, 0.0f, 0.0f);
		float rocketUntil = 0.0f;
		int rocketAmmoType = -1;
		int rocketAmmo = 0;
		int rocketHealth = 0;
		bool rocketFired = false;
		bool rocketApproach = false;
		bool rocketIsThreat = false;
		// Grenadier shelling a known turret from outside its range.
		float mortarNext = 0.0f;
		float fireMoveUntil = 0.0f;
		float fireMoveNext = 0.0f;
		int mortarFails = 0;
		int mortarShots = 0;
		Vector lastFireSpot = vec3_origin;
		Vector failedMortarSpot = vec3_origin;
		Vector settleOrigin = Vector(0.0f, 0.0f, 0.0f);
		float settledSince = 0.0f;
		bool mortarWasActive = false;
		bool outOfReachLogged = false;
	} m_turretAttack;
	struct EmpiresBuildingAttackState
	{
		float next = 0.0f;
		MyEHandle target;
		int mode = 0; // 0 none, 1 sticky/stun throw, 2 scout sabotage, 3 scout stun approach
		float until = 0.0f;
		float readyAt = 0.0f;
		float pressUntil = 0.0f;
		bool thrown = false;
		int sabotageSkipEntity = 0;
		float sabotageSkipUntil = 0.0f;
	} m_buildingAttack;
	// Engineer seismic throw (5.31.2): mode 1 with a ballistic pitch, plus a flight/damage trace.
	struct EmpiresSeismicState
	{
		bool active = false;
		bool running = false;
		float pitch = 0.0f;
		float holdUntil = 0.0f;
		int burstTarget = 0;
		int burstHealth = 0;
		int burstThrows = 0;
		int skipTarget = 0;
		float skipUntil = 0.0f;
		int trackProjectile = 0;
		int trackTarget = 0;
		int trackHealth = 0;
		float trackStart = 0.0f;
		float trackLastSeen = 0.0f;
		float trackResultAt = 0.0f;
		float noneLog = 0.0f;
		Vector trackLast = Vector(0, 0, 0);
		Vector trackFirst = Vector(0, 0, 0);
		Vector trackTargetAt = Vector(0, 0, 0);
	} m_seismic;
	// Pressing a map button that opens a closed door (as_escort base gate control1).
	struct EmpiresDoorButtonState
	{
		int button = -1;
		int door = -1;
		Vector stand = Vector(0, 0, 0);
		Vector origin = Vector(0, 0, 0);
		float until = 0.0f;
		float next = 0.0f;
		float lastUse = 0.0f;
		bool moving = false;
	} m_doorButton;
	struct EmpiresInfantryGrenadeState
	{
		float nextThrowAt = 0.0f;
		float throwUntil = 0.0f;
		float releaseAt = 0.0f;
		Vector target = vec3_origin;
		const char* weaponName = nullptr;
	};
	EmpiresInfantryGrenadeState m_infantryGrenade;
};

edict_t* EmpiresCarriedWeapon(const CBaseHandle& handle);
bool EmpiresPlayerLifeStateDead(const edict_t* pEdict);
// A resource point without a refinery closer than radius: kept clear for the building (rcbot_empires_ref_standoff).
bool EmpiresNearFreeResourcePoint(const Vector& at, float radius); // bot_empires_team_director.cpp
bool EmpiresVehicleExceedsSpeed(edict_t* vehicle, float limit);
float EmpiresVehicleStunLeft(edict_t* vehicle); // seconds of a scout stun left, 0 = none
bool EmpiresReadTeamResearch(int team, bool done[EmpiresCommanderEconomy::kResearchItemCount]);

// 3.20 fair team intel (bot_empires_team_director.cpp). With rcbot_empires_fair_intel off for the
// team: Enabled false, Knows true, Board nullptr (consumers keep the old full-entity view).
bool EmpiresFairIntelEnabled(int team);
const EmpiresTeamIntel::Board* EmpiresTeamIntelBoard(int team);
float EmpiresTeamDirectorVehicleGraceLeft(int team); // rcbot_empires_vehicle_vf_grace, bot_empires_team_director.cpp
void EmpiresTeamDirectorNotifyFactoryReady(int team);
bool EmpiresTeamIntelKnows(int team, edict_t* enemy);
bool EmpiresTeamIntelKnownPos(int team, edict_t* enemy, Vector& at);
class CBotEmpires;
void EmpiresTeamIntelReportSight(const CBotEmpires* reporter, edict_t* enemy);
bool EmpiresTeamIntelEnemyBase(int team, Vector& at, bool& live);
// rcbot_empires_threat_map (bot_empires_team_director.cpp, bot_empires_threat_map.h). Threat < 0 = map off
// or not built for the team (consumers keep their old behaviour).
float EmpiresThreatAt(int team, const Vector& at, bool vehicleOnly = false);
// Engineer stalled at `at` against a known enemy vehicle on the way to / at `building` (TODO 9.8).
void EmpiresThreatMarkVehicleBlock(int team, int building, const Vector& at);
// True while no engineer should be sent to `building` (own or nearby vehicle-block mark active).
bool EmpiresThreatBuildingBlocked(int team, edict_t* building);
// TODO 74 (Wave 3A): Fair-intel multi-slot enemy MG turret threat registry (bot_empires_objective.cpp).
void EmpiresNoteFairIntelMgTurret(int team, int entityIndex, const Vector& origin, int level, float range, float now);
int EmpiresGetTeamTurretThreats(int team, EmpiresThreatMap::TurretThreatEntry* outEntries, int maxEntries);
bool EmpiresIsTeamTurretThreat(int team, int entityIndex);

// Central match-live / pre-game countdown gate (bot_empires_match_flow.cpp).
bool EmpiresIsMatchLive(int* outPhase = nullptr, float* outVoteRemaining = nullptr);
bool EmpiresIsPreGameCountdown();
void EmpiresReadCommanderVotePhase(bool& phaseKnown, int& gamePhase,
	bool& commanderExistsKnown, bool& commanderExists, float& voteRemaining);
// Pre-round bot commander voting with strict human priority (bot_empires_commander_economy.cpp).
void EmpiresTickCommanderVote();
void EmpiresCommanderVoteLevelReset();

#endif // _BOT_EMPIRES_H_
