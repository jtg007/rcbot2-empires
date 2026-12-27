#ifndef BOT_EMPIRES_VEHICLE_INTERNAL_H
#define BOT_EMPIRES_VEHICLE_INTERNAL_H

// Internal shared context and helpers for Empires vehicle tick phases:
//   - bot_empires_vehicle.cpp         (shared helpers, public API, orchestrator)
//   - bot_empires_vehicle_acquire.cpp (decide, factory approach, buy, spawn, enter, factory/pad exit)
//   - bot_empires_vehicle_drive.cpp   (kinematics, drive goal, navmesh route, context steering, gates, controls)
//   - bot_empires_vehicle_combat.cpp  (cannon pivot, target selection, turret aim & fire)
//   - bot_empires_vehicle_repair.cpp  (REPAIR_ASSIST, repair-pad retreat & refit, buddy repair & tank escort)
//   - bot_empires_vehicle_exit.cpp    (GIVE_UP_EXIT, STUN_EXIT/THROW, unstick/stall-escalate, drive finalize)

#include "bot_empires.h"
#include "bot_empires_internal.h"
#include "bot_profile.h"
#include "bot_empires_binary.h"
#include "bot_empires_team_economy.h"
#include "bot_empires_lawliet.h"
#include "bot_empires_wreck_clear.h"
#include "bot_empires_vehicle_aim.h"
#include "bot_empires_vehicle_clearance.h"
#include "bot_empires_vehicle_context_steer.h"
#include "bot_empires_vehicle_gate_wall.h"
#include "bot_buttons.h"
#include "bot_cvars.h"
#include "bot_empires_team_director.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_world_snapshot.h"
#include "bot_globals.h"
#include "bot_mods.h"
#include "bot_getprop.h"
#include "server_class.h"
#include "bot_navmesh_api.h"
#include "navmesh/util/UtilTrace.h"
#include "bot_mtrand.h"
#include "bot_schedule.h"
#include "in_buttons.h"
#include "engine/IEngineTrace.h"
#include "engine/IStaticPropMgr.h"
#include "iplayerinfo.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

bool EmpiresTeamResources(int team, float& resources);  // bot_empires_commander_economy.cpp
bool CGameRulesShouldCollide(int collisionGroup0, int collisionGroup1); // navmesh/util/UtilTrace.cpp
bool EmpiresEngibotWithinLeash(const edict_t* player, const Vector& at); // bot_empires_engibot.cpp

extern IPlayerInfoManager* playerinfomanager;
extern IServerGameEnts* servergameents;
extern IServerTools* servertools;
extern IStaticPropMgrServer* staticpropmgr;

extern int g_exitBlockUserId;
extern int g_exitBlockSpawnUserId;
extern bool g_exitBlockPassenger;

void EmpiresRequestVehicleHandover(int vehicleEntIndex, int humanUserId, float now);
bool EmpiresConsumeVehicleHandoverRequest(int vehicleEntIndex, float now);
bool EmpiresVehicleHandoverIgnored(int vehicleEntIndex, float now);
void EmpiresMarkVehicleHandoverIgnored(int vehicleEntIndex, float now);
int EmpiresVehicleArmorSide(const edict_t* e, int side);
bool EmpiresVehicleDamageTotal(const edict_t* e, float& out);
int EmpiresVehicleReadInt(const CBotEmpires* bot, const edict_t* e, const char* prop, int fallback);
int EmpiresVehicleReadPassenger0(const CBotEmpires* bot, const edict_t* vehicle);
int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player);
bool EmpiresVehicleExceedsSpeed(edict_t* vehicle, float limit);
float EmpiresVehicleStunLeft(edict_t* vehicle);
bool EmpiresVehicleAlive(const CBotEmpires* bot, const edict_t* vehicle);
bool EmpiresVehicleIsWreck(const edict_t* vehicle);

// Explicit per-tick state shared across all phases of CBotEmpires::tickEmpiresVehicle().
struct EmpiresVehicleTickContext
{
	EmpiresVehicleBrain& v;
	float now = 0.0f;
	bool directorOrder = false;
	int userId = -1;
	int client = -1;
	int team = -1;
	int enemyTeam = -1;
	int inVehicle = -1;
	edict_t* vehicle = nullptr;

	// Driving kinematics & vehicle properties (DrivingInit)
	Vector origin = Vector(0, 0, 0);
	QAngle bodyAngles = QAngle(0, 0, 0);
	float heading = 0.0f;
	int turnTestMode = 0;
	bool turnTest = false;
	float dt = 0.0f;
	float speed = 0.0f;
	float forwardSpeed = 0.0f;
	int chassis = -1;
	float waterDepthScopeValue = 0.0f;
	bool armed = false;

	// Combat target state (CombatTarget)
	Vector cannonEye = Vector(0, 0, 0);
	edict_t* cannonEdict = nullptr;
	edict_t* target = nullptr;
	bool targetIsVehicle = false;
	Vector targetAt = Vector(0, 0, 0);
	Vector targetAimPoint = Vector(0, 0, 0);
	bool targetAimPointValid = false;

	// Tactical drive goal & Lawliet override (DriveGoal)
	Vector driveTo = Vector(0, 0, 0);
	float throttle = 1.0f;
	bool ram = false;
	float arrive = 600.0f;
	bool spawnApcHold = false;
	Vector lawlietDriveTo = Vector(0, 0, 0);
	float lawlietArrive = 0.0f;
	float lawlietThrottle = 1.0f;
	bool lawlietHold = false;
	bool lawlietDrive = false;

	// Damage, armor & repair retreat (RepairRetreat)
	float health = -1.0f;
	int armor[4] = {-1, -1, -1, -1};
	int armorMax = 0;
	float worstArmor = 1.0f;
	int worstSide = -1;
	float bestArmor = -1.0f;
	int bestSide = -1;
	float total = 0.0f;
	bool drivingToPad = false;

	// Navigation route & curve speed (Route)
	bool closeManeuver = false;
	bool onRoute = false;
	bool clipBlockedRoute = false;
	Vector maneuverFrom = Vector(0, 0, 0);
	Vector maneuverNext = Vector(0, 0, 0);
	float curveSpeed = 0.0f;
	float previewCurvature = 0.0f;
	bool routeTight = false;
	bool regulateCurveSpeed = false;
	bool precisionBraking = false;
	Vector holdGoal = Vector(0, 0, 0);
	float holdArrive = 0.0f;

	// Steering, gates, maneuvers & throttle (Steering)
	float goalDistance = 0.0f;
	float desired = 0.0f;
	bool localManeuvers = false;
	bool shortLook = false;
	float lookAhead = 0.0f;
	float rearLook = 0.0f;
	bool rearSafe = false;
	float chosen = 0.0f;
	bool found = false;
	bool atPassageNow = false;
	bool headingSafe = false;
	bool facing = false;
	float err = 0.0f;
	float forward = 0.0f;
	float side = 0.0f;
	bool applyManeuver = false;
	bool pivots = false;
	bool approachingHold = false;
	bool holdBrake = false;
	bool backTurnStalled = false;
	bool haltedByEdge = false;
	bool friendlyAheadClose = false;
	bool gateQueueYielding = false;
	bool retreatReversing = false;
	bool kTurnActive = false;
	bool kTurnStalled = false;
	bool localEscapeActive = false;
	bool ammoWaiting = false;
	bool inTightCorridorNow = false;
	float sideClearLeft = 360.0f;
	float sideClearRight = 360.0f;
	float frontClearHU = 420.0f;
	float rearClearHU = 420.0f;

	// Controls & turret output (Controls, CombatFire, DrivingFinalize)
	int buttons = 0;
	QAngle view = QAngle(0, 0, 0);

	EmpiresVehicleTickContext(EmpiresVehicleBrain& brain, float curTime, bool dirOrder,
		int uid, int cli, int tm, int enemyTm, int inVeh)
		: v(brain), now(curTime), directorOrder(dirOrder),
		  userId(uid), client(cli), team(tm), enemyTeam(enemyTm), inVehicle(inVeh)
	{}
};

namespace EmpiresVehicleInternal
{

extern ConVar rcbot_empires_vehicle_turn_test;
extern ConVar rcbot_empires_apc_cover_park;
extern ConVar rcbot_empires_apc_route_stage;
extern ConVar rcbot_empires_vehicle_spread_wait;
extern ConVar rcbot_empires_apc_retreat_hull;
extern ConVar rcbot_empires_vehicle_missiles;
extern ConVar rcbot_empires_vehicle_cannon_eye;
extern ConVar rcbot_empires_vehicle_turret_align;
extern ConVar rcbot_empires_vehicle_pitch_limit;
extern ConVar rcbot_empires_vehicle_keep_route;
extern ConVar rcbot_empires_vehicle_ctx_ground_slopes;
extern ConVar rcbot_empires_vehicle_steep_ground;
extern ConVar rcbot_empires_vehicle_slope_ground;
extern ConVar rcbot_empires_vehicle_push_free;
extern ConVar rcbot_empires_vehicle_route_stall;
extern ConVar rcbot_empires_vehicle_crate_reach;
extern ConVar rcbot_empires_vehicle_hold_brake;
extern ConVar rcbot_empires_vehicle_edge_handbrake;
extern ConVar rcbot_empires_cv_no_path_stop;
extern ConVar rcbot_empires_vehicle_deep_water;
extern ConVar rcbot_empires_vehicle_hold;
extern ConVar rcbot_empires_vehicle_shell_trace;
extern ConVar rcbot_empires_vehicle_curve_speed;
extern ConVar rcbot_empires_vehicle_cruise_boost;
extern ConVar rcbot_empires_vehicle_path_precision;
extern ConVar rcbot_empires_vehicle_maneuvers;
extern ConVar rcbot_empires_vehicle_context_steer;
extern ConVar rcbot_empires_vehicle_maneuver_budget;
extern ConVar rcbot_empires_vehicle_arena_mode;
extern ConVar rcbot_empires_vehicle_control_v2;
extern ConVar rcbot_empires_vehicle_flag_capture;

constexpr float kPi = 3.14159265f;
constexpr float kMaxMove = 368.0f;          // forwardmove/sidemove full scale (UpdateDriverControls)
constexpr float kEnterDistance = 170.0f;
constexpr float kRoadProbeUp = 80.0f;
constexpr float kRoadProbeDown = 360.0f;    // deeper than this below the vehicle = a fall
constexpr float kVehicleMgInfantryRange = 1200.0f; // MG round 1000 u/s (vehicle_weapons.txt)
constexpr float kWaitSpotSpacing = EmpiresVehiclePushContract::kPushHoldClaimSpacing;
constexpr float kWaitSpotHold = EmpiresVehiclePushContract::kWaitSpotHoldSeconds;

// SendPropArray3 arrays are datatables whose numbered children have relative offsets.
template <typename T, std::size_t N>
bool ReadTurretArray(edict_t* turret, const char* name, T (&values)[N], bool write = false)
{
	if (turret == nullptr || turret->IsFree() || turret->GetUnknown() == nullptr)
		return false;
	IServerUnknown* unknown = turret->GetUnknown();
	IServerNetworkable* networkable = unknown->GetNetworkable();
	ServerClass* cls = networkable != nullptr ? networkable->GetServerClass() : nullptr;
	CBaseEntity* entity = unknown->GetBaseEntity();
	if (cls == nullptr || cls->m_pTable == nullptr || entity == nullptr)
		return false;
	SendProp* driver = UTIL_FindSendProp(cls->m_pTable, "tankturretdriverdata");
	unsigned driverOffset = 0;
	if (driver == nullptr || driver->GetType() != DPT_DataTable || driver->GetDataTable() == nullptr ||
		!UTIL_FindSendPropInfo(cls, "tankturretdriverdata", &driverOffset))
		return false;
	SendProp* array = nullptr;
	for (int i = 0; i < driver->GetDataTable()->GetNumProps(); ++i)
	{
		SendProp* candidate = driver->GetDataTable()->GetProp(i);
		if (candidate != nullptr && candidate->GetName() != nullptr && std::strcmp(candidate->GetName(), name) == 0)
		{
			array = candidate;
			break;
		}
	}
	if (array == nullptr || array->GetType() != DPT_DataTable || array->GetDataTable() == nullptr ||
		array->GetDataTable()->GetNumProps() != static_cast<int>(N) || array->GetOffset() < 0)
		return false;
	const unsigned offset = driverOffset + static_cast<unsigned>(array->GetOffset());
	for (std::size_t i = 0; i < N; ++i)
	{
		SendProp* child = array->GetDataTable()->GetProp(i);
		char expected[4];
		snprintf(expected, sizeof(expected), "%03u", static_cast<unsigned>(i));
		if (child == nullptr || child->GetName() == nullptr || std::strcmp(child->GetName(), expected) != 0 ||
			child->GetType() != DPT_Int || child->GetOffset() != static_cast<int>(i * sizeof(T)))
			return false;
	}
	char* base = reinterpret_cast<char*>(entity) + offset;
	for (std::size_t i = 0; i < N; ++i)
	{
		if (write)
		{
			std::memcpy(base + i * sizeof(T), &values[i], sizeof(T)); // test command only
			continue;
		}
		T value;
		std::memcpy(&value, base + i * sizeof(T), sizeof(value));
		if (sizeof(T) == 1 && value > 1)
			return false;
		values[i] = value;
	}
	return true;
}

extern float g_driveWaterDepth;
struct DriveWaterDepthScope
{
	explicit DriveWaterDepthScope(float depth) { g_driveWaterDepth = depth; }
	~DriveWaterDepthScope() { g_driveWaterDepth = 0.0f; }
};

class CVehicleSightFilter : public CTraceFilter
{
public:
	explicit CVehicleSightFilter(const edict_t* ignored = nullptr, bool entitiesOnly = false,
		bool forWeaponSight = false)
		: m_ignored(ignored), m_entitiesOnly(entitiesOnly), m_forWeaponSight(forWeaponSight) {}

	TraceType_t GetTraceType() const override { return m_entitiesOnly ? TRACE_ENTITIES_ONLY : TRACE_EVERYTHING; }

	bool ShouldHitEntity(IHandleEntity* handle, int) override
	{
		if (handle == nullptr)
			return false;
		if (staticpropmgr != nullptr && staticpropmgr->IsStaticProp(handle))
			return !m_entitiesOnly;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* e = networkable != nullptr ? networkable->GetEdict() : nullptr;
		const char* cls = e != nullptr ? e->GetClassName() : nullptr;
		if (cls == nullptr || e == m_ignored)
			return false;
		if (std::strcmp(cls, "prop_dynamic") == 0 ||
			std::strcmp(cls, "func_button") == 0 ||
			std::strcmp(cls, "func_brush") == 0 ||
			std::strcmp(cls, "func_wall") == 0)
		{
			ICollideable* col = e->GetCollideable();
			return col != nullptr && col->GetSolid() != SOLID_NONE &&
				(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) == 0;
		}
		if (std::strcmp(cls, "emp_eng_map_model") == 0)
			return RCBotNavMesh::IsBuiltEmpiresMapObject(e);
		if (m_forWeaponSight)
		{
			if (EmpiresVehicleIsWreck(e))
				return true;
			if (std::strcmp(cls, "emp_eng_walls") == 0)
			{
				ICollideable* col = e->GetCollideable();
				return col != nullptr && col->GetSolid() != SOLID_NONE &&
					(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) == 0;
			}
			if (std::strncmp(cls, "emp_building_", 13) == 0)
			{
				if (std::strstr(cls, "physbox") != nullptr || std::strstr(cls, "panel") != nullptr)
					return false;
				return true;
			}
			return std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0;
		}
		if (m_ignored != nullptr && rcbot_empires_nav_wreck_detour.GetBool() && EmpiresVehicleIsWreck(e))
			return true;
		if (std::strcmp(cls, "emp_eng_walls") == 0)
			return m_ignored != nullptr && rcbot_empires_vehicle_wall_ahead.GetBool() && RCBotNavMesh::IsSolidTallEngineerWall(e, true);
		return std::strncmp(cls, "emp_building_", 13) == 0 ||
			std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0;
	}

private:
	const edict_t* m_ignored;
	bool m_entitiesOnly;
	bool m_forWeaponSight;
};

class CTraceFilterNoPlayers : public CTraceFilter
{
public:
	bool ShouldHitEntity(IHandleEntity* handle, int) override
	{
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* edict = networkable != nullptr ? networkable->GetEdict() : nullptr;
		if (edict == nullptr || gpGlobals == nullptr)
			return true;
		const int index = engine->IndexOfEdict(edict);
		return index <= 0 || index > gpGlobals->maxClients;
	}
};

struct VehicleTurnModel
{
	float lateralAccel;
	float minRadius;
};

struct RepairRequest
{
	int vehicle = -1;
	int driverUserId = -1;
	Vector origin = Vector(0, 0, 0);
	float until = 0.0f;
	int engineerUserId = -1;
	float claimUntil = 0.0f;
	int side = -1;
	bool armorDamaged = false;
	bool baseScan = false;
	bool human = false;
	bool guardOrder = false;
};

struct EscortClaim
{
	int engineerUserId = -1;
	int vehicle = -1;
	float until = 0.0f;
};

struct TeamVehicleSaturation
{
	int totalPlayers = 0;
	int humanDrivers = 0;
	int aliveCombatTanks = 0;
	bool hasAliveApc = false;
	bool hasPendingApcBuyer = false;
	bool humanCommander = false;
	bool needFirstApc = false;
};

struct VehicleManeuver
{
	bool valid = false;
	float steer = 0.0f;
	float speed = 0.0f;
	int blocker = -1;
	float blockDistance = -1.0f;
	float blockNormalZ = 0.0f;
	Vector blockAt = Vector(0, 0, 0);
	int blockerGroup = -1;
	int blockerSolid = -1;
	int blockContents = 0;
	char blockSurface[48] = "-";
	int passableCandidate = -1;
	bool braking = false;
};

struct ManeuverPerf
{
	int calls = 0;
	int deferred = 0;
	int traces = 0;
	double seconds = 0.0;
	double worst = 0.0;
	float logAt = 0.0f;
};

struct VehicleObstacleTest
{
	bool armed = false;
	bool active = false;
	float ahead = 700.0f;
	float lateral = 0.0f;
	float entrySpeed = 450.0f;
	char model[128] = "models/props/concretebarrier.mdl";
	int userId = -1;
	int prop = -1;
	Vector at = Vector(0, 0, 0);
	Vector dir = Vector(1, 0, 0);
	float depth = 0.0f;
	float placedAt = 0.0f;
	float lastSample = 0.0f;
	float minDistance = 1.0e9f;
	float stoppedNear = 0.0f;
	float maneuverSeconds = 0.0f;
	int reversesAtStart = 0;
	float entry = 0.0f;
};

struct BotAbandonRecord
{
	int serial = -1;
	int lastDriverUserId = -1;
	float abandonedAt = 0.0f;
	Vector abandonedPos = Vector(0.0f, 0.0f, 0.0f);
	int abandonCount = 0;
};

extern float s_chassisPrivilegeBlockedUntil[4][16];
extern int s_teamVehiclesBought[4];
extern RepairRequest s_repairRequest[4];
extern EscortClaim s_escortClaim[4];
extern ManeuverPerf g_maneuverPerf;
extern int g_maneuverTick;
extern int g_maneuverTickCalls;
extern VehicleObstacleTest g_obstacleTest;
extern BotAbandonRecord g_botAbandon[MAX_EDICTS];
extern EmpiresVehicleFlagCap::FlagCaptureSlotRegistry g_flagCapRegistry;
extern EmpiresVehicleGateWall::VehicleUnreachableGoalCache g_vehicleUnreachableGoals;

float* EntityFloatProp(const edict_t* e, const char* name);
bool ReadEntityFloat(const edict_t* e, const char* name, float& out);
bool ReadVehicleHealth(const edict_t* e, float& out);
bool ReadVehicleMaxHealth(const edict_t* e, float& out);
int ReadArmorSide(const edict_t* e, int side);
int ReadArmorPlatesSide(const edict_t* e, int side);
int ReadMaxArmorSide(const CBotEmpires* bot, const edict_t* e, int side);

bool IsVehicleFactoryRestrictedForTeam(int team);
unsigned int ActiveBlockedChassisMask(int team, float now);
float EmpiresPlayerWages(edict_t* player);
void LogEmpiresVehicleEcon(const char* phase, int userId, int team, edict_t* player);
void LogEmpiresFactoryProbe(const char* phase, int userId, edict_t* player, int factoryIndex);
const char* StageName(EmpiresVehicleStage stage);
float NormalizeYaw(float yaw);
float YawTo(const Vector& from, const Vector& to);
Vector YawDir(float yaw);
bool SampleVehicleTerrainZ(const Vector& p, float refZ, float maxRise, bool steepIsDrop, float& outGroundZ);
bool GroundAt(const Vector& p, float refZ, float maxRise = 0.0f, bool steepIsDrop = false);
void RefreshPushZones();
bool SafeHeading(const Vector& origin, float yaw, float lookAhead);
float DropDistance(const Vector& p, float yaw, float range);
int EngineerWallOnRoute(const Vector& origin, const std::vector<Vector>& route, std::size_t index, float half,
	float reach, float& ahead);
float CtxWallFraction(const trace_t& hit);
float VehicleTraceLift(const edict_t* vehicle);
float VehicleRoofTraceLift(const edict_t* vehicle, int chassis);
bool DriveLineClear(const Vector& from, const Vector& to, float halfWidth, const edict_t* drivenCV = nullptr,
	trace_t* blockedBy = nullptr, bool buildingsOnly = false, int chassis = -1);
void MeasureVehicleSideClearance(const edict_t* vehicle, const Vector& origin, float headingDeg,
	float maxProbe, float& outLeftClear, float& outRightClear);
void MeasureVehicleLongitudinalClearance(const edict_t* vehicle, const Vector& origin, float headingDeg,
	float vehicleWidth, float maxProbe, float& outFrontClear, float& outRearClear, int chassis = -1);
float MeasureVehicleCurvedArcClearance(const edict_t* vehicle, const Vector& origin, float headingDeg,
	float vehicleWidth, int chassis, float forwardDir, float turnRateSign, float maxArcDist,
	Vector* outEndPos = nullptr, float* outEndHeading = nullptr);
VehicleTurnModel TurnModel(int chassis);
float TurnRadius(int chassis, float speed);
float RouteCurveSpeed(const Vector& origin, const std::vector<Vector>& route, std::size_t first, int chassis,
	bool chassisBrakeDecel = false, float overrideBrakeDecel = 0.0f, float latAccelScale = 1.0f);

bool IsRepairableVehicleClass(const edict_t* e);
edict_t* RepairRequestVehicle(int team);
Vector NearestOnVehicle(edict_t* vehicle, const Vector& p);
void ReadVehicleWeapons(const CBotEmpires* bot, edict_t* turret, EmpiresVehicleBrain& v);
bool VehicleCarriesMissile(edict_t* turret);
bool IsArtilleryChassis(int chassis);
TeamVehicleSaturation ScanTeamVehicleSaturation(const CBotEmpires* bot, int team, int fallbackTeamBots);
void TraceShells(int userId, edict_t* target);
bool VehicleSightLineClear(const edict_t* vehicle, const Vector& from, const Vector& to);
bool ResolveVehicleTargetSightPoint(const edict_t* vehicle, const Vector& eye, edict_t* target,
	Vector& outAim, int* outSector = nullptr);
bool HasClearFireLine(edict_t* self, edict_t* vehicle, const Vector& eye, edict_t* target,
	const char** why = nullptr, float* fraction = nullptr, int* blocker = nullptr, Vector* end = nullptr,
	bool projectileCollision = false, const Vector* aimPointOverride = nullptr);
const char* LogFactoryExitHull(int userId, edict_t* driver, edict_t* vehicle, const Vector& origin, float heading, float look,
	const char* label = "factory-exit", float* outNormalZ = nullptr, bool* outDidHit = nullptr,
	Vector* outHitNormal = nullptr, Vector* outHitPos = nullptr, int chassis = -1);
int ExitBlockSurround(edict_t* vehicle);
void ObstacleTestTick(EmpiresVehicleBrain& v, int userId, edict_t* vehicle, int chassis, const Vector& origin,
	float speed, float forwardSpeed, float now);
bool PlanVehicleDetour(edict_t* driver, edict_t* vehicle, const Vector& origin, const Vector& towards, int entityIndex,
	const int* passable, Vector& point, Vector& exitPoint, Vector& dir, float& offset, int& traces, int chassis = -1);
VehicleManeuver ChooseVehicleManeuver(edict_t* driver, edict_t* vehicle, int chassis, const Vector& origin,
	float heading, float speed, float forwardSpeed, const Vector& goal, const Vector& goalNext, const Vector& routeFrom,
	float routeSteer, float previousSpeed, float previousSteer, bool recover, const int* passable, int& traces);
void FactoryPoints(edict_t* factory, Vector& entrance, Vector& inside);
Vector FactoryBuildSpot(edict_t* factory);
bool IsNearFactoryBay(edict_t* factory, const Vector& pos, float radius = 350.0f);
bool InFactoryBounds(edict_t* factory, const Vector& point, float pad = 0.0f);
bool HasNearbyHumanPlayer(int team, const Vector& pos, float radius);
float UpdateVehicleEmptyTime(edict_t* e, int idx, int driver, float now);
void RecordBotVehicleAbandon(edict_t* e, int idx, int userId, const Vector& pos, float now,
	float halfWidth = 100.0f, bool inOwnFactoryBay = false);
void ClearBotVehicleAbandonIfMoved(edict_t* e, int idx, const Vector& pos);
bool IsVehicleQuarantinedForAdoption(edict_t* e, int idx, int candidateUserId,
	bool clearingOwnFactoryBay, float now);
std::vector<Vector> FactoryRoute(edict_t* factory, const Vector& from);
std::vector<Vector> RepairPadEntrances(edict_t* station, float z, char* why, size_t whySize,
	Vector* outBayCenter = nullptr);
edict_t* GameFactoryTraceHit(const Vector& at, bool* startSolid = nullptr, float* fraction = nullptr);
edict_t* GameFactoryRoofHit(const Vector& at);
bool StandingInFactory(edict_t* player, edict_t* factory);
bool FindFactoryStandSpot(edict_t* factory, const Vector& near, Vector& spot, int& candidates,
	char* why = nullptr, size_t whySize = 0);
void ClaimWaitSpot(int team, int vehicle, const Vector& spot, float now,
	bool holding = false, bool crowdedFallback = false, float* outClaimedAt = nullptr);
void ReleaseWaitSpot(int vehicle);
bool WaitSpotTaken(int team, int vehicle, const Vector& spot, float now);
bool WaitSpotOutranked(int team, int vehicle, const Vector& spot,
	bool holding, bool crowdedFallback, float claimedAt, float now);
bool VehicleSpotFree(const Vector& spot);
bool ApcParkSpotFree(const Vector& spot, float vehicleWidth);
Vector VehicleDriverWorldSeatPos(edict_t* driverEdict, const Vector& vehicleOrigin);
bool IsPointInsideCapPointBrush(edict_t* capEdict, const CEmpiresMod::CapturePointObservation& pt,
	const Vector& worldPt, float xyInset = 0.0f);
// No route from where the vehicle stands: forget overhang blocks around it. True = search again.
bool ReleaseVehicleOverhangTrap(EmpiresVehicleBrain& v, const Vector& origin, float now, int userId, const char* where);
bool VehicleCapSpotFree(const Vector& spot, float vehicleWidth, float clearanceHeight,
	float waterDepth, const edict_t* selfVehicle);
bool EnemyCommanderOrigin(int enemyTeam, Vector& out);
bool DebugBuildVehicles();
Vector EntityCenter(edict_t* e);
bool IsCommandVehicleEntity(const CBotEmpires* bot, const edict_t* e);
float EmpiresVehicleGunYawError(const edict_t* vehicle, const Vector& from, const Vector& spot);
bool EmpiresVehicleHasLivingOccupant(const CBotEmpires* bot, const edict_t* vehicle);
bool IsFactoryBayBlockedByVehicle(const CBotEmpires* bot, edict_t* factory, int* outBlockerIndex = nullptr);
EmpiresTeamEconomy::VehicleMapMode DetectEmpiresVehicleMapMode(const CBotEmpires* bot, int team);
bool FindVehicleKitAimPoint(edict_t* self, edict_t* vehicle, const Vector& eye,
	const Vector& preferredFace, const Vector& hullCenter, Vector& outAim, float* outHitDist = nullptr);
bool FindVehicleRealSurfaceOnSide(edict_t* self, edict_t* vehicle, const Vector& fromOutside,
	const Vector& hullCenter, Vector& outSurface);
bool VehicleNeedsBaseRepair(const CBotEmpires* bot, edict_t* e, float maxSpeed, int& worstSide, bool& armorDamaged,
	bool alreadyRepairing = false, bool explicitGuard = false, bool otherWorkPending = true);
bool HasDamagedCombatVehicleInLeash(const CBotEmpires* bot, int team, const edict_t* exclude = nullptr);
edict_t* FindBaseVehicleForEngibotRepair(CBotEmpires* bot, int team, int& worstSide, bool& armorDamaged);

} // namespace EmpiresVehicleInternal

const EmpiresVehicleQuarantine::QuarantinedVehicleRegistry& EmpiresGetVehicleQuarantineRegistry();
void EmpiresRefreshVehicleQuarantineLive(float now);

#endif // BOT_EMPIRES_VEHICLE_INTERNAL_H
