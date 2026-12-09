// Engineer builds an MG turret at each own refinery (user rule 2026-11-12:
// refineries first, turned sensibly). Only the Engineer with the Repair
// role builds; the Revive one stays with the team (user rule 2026-11-12). The turret goes on the refinery's front
// side: heading = FrontYaw (vehicle route toward the enemy CV), the bot stands
// there facing the front and places with the existing build action
// (requestEmpiresEngineerBuildOnce, Engineer kit primary input), which aims at
// a ground point just ahead (kit trace 100 from the eye).
#include "bot_empires.h"
#include "bot_empires_internal.h"
#include "bot_empires_world_snapshot.h"
#include "bot_globals.h"
#include "bot_getprop.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "bot_cvars.h"
#include "bot_empires_binary.h"
#include "bot_empires_turret_plan.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

bool EmpiresFrontYaw(const Vector& at, int team, float& yaw);

namespace
{
constexpr float kSearchRange = 8000.0f;
constexpr float kStandOut = 330.0f;   // refinery hull reaches ~250 from its origin
constexpr float kTurretNear = 500.0f; // a turret this close to the spot covers the refinery
constexpr float kArrive = 40.0f;

struct Claim
{
	int engineerUserId = -1;
	float until = 0.0f;
};
Claim s_claim[MAX_EDICTS];
float s_upgradeBlocked[MAX_EDICTS]; // turret index -> curtime until no upgrade try
// Highest level the map allows for a turret: 3 - m_iTurretRestrict of the emp_eng_restrict brush it stands
// in (StartTouch 0x636e70 copies brush +0x358 to the player's +0x1cfc). Keyed by edict serial so a new
// turret in a reused slot starts unknown.
struct UpgradeCap
{
	int serial = -1;
	int maxLevel = 3;
};
UpgradeCap s_upgradeCap[MAX_EDICTS];

int TurretSerial(edict_t* e)
{
	return e != nullptr ? static_cast<int>(e->m_NetworkSerialNumber) : -1;
}

int KnownMaxLevel(edict_t* e, int index)
{
	return index > 0 && index < MAX_EDICTS && s_upgradeCap[index].serial == TurretSerial(e) ?
		s_upgradeCap[index].maxLevel : 3;
}

} // namespace

// Player's current turret restriction from the brush it stands in (portable DT_SDKLocalPlayerExclusive::m_iTurretRestrict).
int EmpiresPlayerTurretRestrict(edict_t* player)
{
	const int* ptr = static_cast<const int*>(EmpiresFindEntityPropPtr(player, "m_iTurretRestrict", 0x1cfcu));
	if (ptr == nullptr)
		return -1;
	const int restrict = *ptr;
	return restrict >= 0 && restrict <= 3 ? restrict : -1;
}

namespace
{
int PlayerTurretRestrict(edict_t* player)
{
	return EmpiresPlayerTurretRestrict(player);
}

// Game traces 115 from the eye (Command_emp_eng_upgrade 0x650830); ML turret hull radius is 64 + 16 player = 80.
constexpr float kUpgradeReach = 96.0f;

bool IsClassPrefix(edict_t* e, const char* prefix, const char* part)
{
	return e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
		std::strncmp(e->GetClassName(), prefix, std::strlen(prefix)) == 0 &&
		std::strstr(e->GetClassName(), part) != nullptr;
}

bool GroundBelow(const Vector& p, Vector& ground)
{
	if (enginetrace == nullptr)
		return false;
	CTraceFilterWorldOnly filter;
	trace_t hit;
	Ray_t ray;
	ray.Init(p + Vector(0, 0, 60), p - Vector(0, 0, 200));
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
	if (hit.fraction >= 1.0f || hit.startsolid)
		return false;
	ground = hit.endpos;
	return true;
}

// TODO 3.6b: Verify 4 cardinal points around a candidate turret stand/placement spot all
// have solid ground without a steep cliff or void dropoff (e.g. Rainbowroad platform edges).
bool HasSafeTurretRimGround(const Vector& center)
{
	static const float kDx[4] = {
		EmpiresTurretPlan::kTurretVoidMargin,
		-EmpiresTurretPlan::kTurretVoidMargin,
		0.0f,
		0.0f
	};
	static const float kDy[4] = {
		0.0f,
		0.0f,
		EmpiresTurretPlan::kTurretVoidMargin,
		-EmpiresTurretPlan::kTurretVoidMargin
	};
	bool hits[4] = {};
	float groundZ[4] = {};
	for (int i = 0; i < 4; ++i)
	{
		Vector g;
		hits[i] = GroundBelow(Vector(center.x + kDx[i], center.y + kDy[i], center.z), g);
		groundZ[i] = hits[i] ? g.z : center.z;
	}
	return EmpiresTurretPlan::IsTurretRimFloorSafe(center.z, hits, groundZ);
}

// User feedback 04.12.: engineer-placed turrets must not sit inside a repair pad's drive-through
// approaches (900 x 180 HU off both ends along local +-Y) or a vehicle factory exit lane.
bool SpotInPadOrFactoryLane(const Vector& p)
{
	if (engine == nullptr || gpGlobals == nullptr)
		return false;
	auto pointInStrip = [&](const Vector& a, const Vector& b, const float halfW) -> bool {
		const float vx = b.x - a.x;
		const float vy = b.y - a.y;
		const float len2 = vx * vx + vy * vy;
		if (len2 < 1.0f)
			return false;
		const float t = ((p.x - a.x) * vx + (p.y - a.y) * vy) / len2;
		if (t < 0.0f || t > 1.0f)
			return false;
		const float cx = a.x + vx * t;
		const float cy = a.y + vy * t;
		const float dx = p.x - cx;
		const float dy = p.y - cy;
		return dx * dx + dy * dy <= halfW * halfW;
	};
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		const bool pad = std::strstr(cls, "repairstation") != nullptr;
		const bool factory = std::strstr(cls, "vehiclefactory") != nullptr &&
			std::strstr(cls, "panel") == nullptr && std::strstr(cls, "physbox") == nullptr;
		if (!pad && !factory)
			continue;
		ICollideable* c = e->GetCollideable();
		if (c == nullptr)
			continue;
		const Vector centre = CBotGlobals::entityOrigin(e);
		const float r = c->GetCollisionAngles().y * 3.14159265f / 180.0f;
		const Vector x(std::cos(r), std::sin(r), 0.0f);
		const Vector y(-std::sin(r), std::cos(r), 0.0f);
		const Vector mins = c->OBBMins(), maxs = c->OBBMaxs();
		if (pad)
		{
			if (pointInStrip(centre + y * maxs.y, centre + y * (maxs.y + 900.0f), 200.0f) ||
				pointInStrip(centre + y * mins.y, centre + y * (mins.y - 900.0f), 200.0f))
				return true;
		}
		else if (pointInStrip(centre + x * maxs.x, centre + x * (maxs.x + 1500.0f), 320.0f))
		{
			return true;
		}
	}
	return false;
}
} // namespace

void CBotEmpires::abortEmpiresRefineryTurret(const char* reason)
{
	const char* why = (reason != nullptr && reason[0] != '\0') ? reason : "preempted";
	const int userId = (engine != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
		? engine->GetPlayerUserId(m_pEdict) : -1;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	if (m_turretBuild.armed && isEmpiresEngineerBuildActionActive())
		failEmpiresEngineerBuildAction(why);
	if (m_turretBuild.refinery != 0 || m_turretBuild.building != 0 || m_turretBuild.armed)
	{
		RCBOT_DIAG("[RCBOT2] refinery-turret end userid=%d refinery=%d turret=%d reason=preempted-%s\n",
			userId, m_turretBuild.refinery, m_turretBuild.building, why);
		if (m_turretBuild.refinery > 0 && m_turretBuild.refinery < MAX_EDICTS &&
			s_claim[m_turretBuild.refinery].engineerUserId == userId)
		{
			s_claim[m_turretBuild.refinery].until = now + 1.0f;
		}
	}
	if (m_turretBuild.upgrade != 0)
	{
		RCBOT_DIAG("[RCBOT2] turret-upgrade end userid=%d turret=%d level=%d reason=preempted-%s\n",
			userId, m_turretBuild.upgrade, m_turretBuild.upgradeLevel, why);
		m_turretBuild.upgrade = 0;
		setLookAtTask(LOOK_NONE);
	}
	m_turretBuild.refinery = 0;
	m_turretBuild.building = 0;
	m_turretBuild.armed = false;
	m_turretBuild.buildItem = EmpiresTurretPlan::kItemMGTurret;
	m_antiVehicle.turret = false;
}

void CBotEmpires::completeEmpiresRefineryTurretHandoff(edict_t* building, const bool complete,
	const int health, const int maxHealth)
{
	if (m_turretHandoff.turretIndex <= 0)
		return;
	const int entIdx = (building != nullptr && !building->IsFree() && engine != nullptr)
		? engine->IndexOfEdict(building) : 0;
	if (entIdx != 0 && entIdx != m_turretHandoff.turretIndex)
		return;
	const int userId = (engine != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
		? engine->GetPlayerUserId(m_pEdict) : -1;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	int restrict = -1;
	const bool alive = building != nullptr && !building->IsFree() && maxHealth > 0;
	if (complete && alive && m_turretHandoff.turretIndex < MAX_EDICTS &&
		Dist2D(getOrigin(), CBotGlobals::entityOrigin(building)) < 200.0f &&
		(restrict = PlayerTurretRestrict(m_pEdict)) >= 0)
	{
		s_upgradeCap[m_turretHandoff.turretIndex] = {TurretSerial(building), 3 - restrict};
	}
	RCBOT_DIAG("[RCBOT2] refinery-turret %s userid=%d type=%s refinery=%d turret=%d health=%d/%d yaw=%.0f restrict=%d\n",
		complete ? "complete" : (alive ? "unfinished reason=build-ended" : "failed reason=turret-gone"),
		userId, EmpiresTurretPlan::TurretLabelForItem(m_turretHandoff.buildItem),
		m_turretHandoff.refineryIndex, m_turretHandoff.turretIndex,
		health, maxHealth, m_turretHandoff.yaw, restrict);
	if (m_turretHandoff.refineryIndex > 0 && m_turretHandoff.refineryIndex < MAX_EDICTS)
		s_claim[m_turretHandoff.refineryIndex] = {userId, now + 5.0f};
	m_turretHandoff = EmpiresTurretBuildHandoff();
	m_turretBuild.nextSearch = now + 3.0f;
}

bool CBotEmpires::handleEmpiresRefineryTurret()
{
	const bool commanderTurret = m_commanderBuild.stage == 5 && m_commanderBuild.buildTurret && m_commanderEntry.stage == 0;
	if (gpGlobals == nullptr || engine == nullptr || !rcbot_empires_engineer_turrets.GetBool() ||
		!isEmpiresEngineerClass() || (!m_turretBuild.repairRole && !m_antiVehicle.turret) || m_revive.target != 0 ||
		(m_turretBuild.refinery == 0 && m_turretBuild.building == 0 && !commanderTurret && commanderDutyBlocksSideTasks()))
	{
		if (m_turretBuild.refinery != 0 || m_turretBuild.building != 0 || m_turretBuild.armed || m_turretBuild.upgrade != 0)
			abortEmpiresRefineryTurret(m_revive.target != 0 ? "revive" : "ineligible");
		return false;
	}
	// Commander turret trip does one attempt and then hands control back to tickCommanderEconomy()
	// so the commander re-enters the CV instead of looping attempts out of the seat (coast 154057).
	if (commanderTurret && m_commanderBuild.turretStarted && m_turretBuild.refinery == 0 && m_turretBuild.building == 0)
		return false;
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);

	// Commander-assigned building work, active deployable placement (stage >= 2), refinery escort
	// move orders and human commander orders come first; never hold stale turret state alongside them.
	if (m_buildAssign.stage > 0 || m_deploy.stage >= 2 ||
		(!commanderTurret && hasActiveHumanCommanderOrder()) ||
		(!commanderTurret && rcbot_empires_commander_refinery_wait_engineer.GetBool() && m_commanderMove.testActive))
	{
		if (m_turretBuild.refinery != 0 || m_turretBuild.building != 0 || m_turretBuild.armed || m_turretBuild.upgrade != 0)
			abortEmpiresRefineryTurret(m_buildAssign.stage > 0 ? "build-assign" :
				(m_deploy.stage >= 2 ? "deploy" : "order"));
		return false;
	}

	// Finishing: hand the placed/upgraded turret cleanly to build-assign as sole owner and immediately
	// release turret_refinery's own fields so build_assignment + turret_refinery never overlap.
	if (m_turretBuild.building > 0)
	{
		edict_t* turret = engine->PEntityOfEntIndex(m_turretBuild.building);
		int health = -1, maxHealth = -1;
		const bool alive = turret != nullptr && !turret->IsFree() &&
			readEmpiresEntityIntProperty(turret, "m_iHealth", health) &&
			readEmpiresEntityIntProperty(turret, "m_iMaxHealth", maxHealth) && maxHealth > 0;
		const bool full = alive && health >= maxHealth;
		if (alive && !full && now >= m_turretBuild.nextNav)
		{
			m_turretBuild.nextNav = now + 2.0f;
			if (requestEmpiresBuildAssignment(turret))
			{
				RCBOT_DIAG("[RCBOT2] refinery-turret finish userid=%d turret=%d health=%d/%d\n", userId,
					m_turretBuild.building, health, maxHealth);
				// Transfer completion metadata to build-assignment and release turret_refinery ownership now.
				m_turretHandoff.turretIndex = m_turretBuild.building;
				m_turretHandoff.refineryIndex = m_turretBuild.refinery;
				m_turretHandoff.buildItem = m_turretBuild.buildItem;
				m_turretHandoff.yaw = m_turretBuild.yaw;
				if (m_turretBuild.refinery > 0 && m_turretBuild.refinery < MAX_EDICTS)
					s_claim[m_turretBuild.refinery] = {userId, now + 5.0f};
				m_turretBuild.building = 0;
				m_turretBuild.refinery = 0;
				m_turretBuild.armed = false;
				m_turretBuild.buildItem = EmpiresTurretPlan::kItemMGTurret;
				m_antiVehicle.turret = false;
				m_turretBuild.nextSearch = now + 3.0f;
				return true;
			}
			if (++m_turretBuild.assignRejects < 5)
				return false;
		}
		else if (alive && !full)
			return false;
		int restrict = -1;
		if (full && m_turretBuild.building < MAX_EDICTS && Dist2D(getOrigin(), CBotGlobals::entityOrigin(turret)) < 200.0f &&
			(restrict = PlayerTurretRestrict(m_pEdict)) >= 0)
			s_upgradeCap[m_turretBuild.building] = {TurretSerial(turret), 3 - restrict};
		RCBOT_DIAG("[RCBOT2] refinery-turret %s userid=%d type=%s refinery=%d turret=%d health=%d/%d yaw=%.0f restrict=%d\n",
			full ? "complete" : (alive ? "unfinished reason=assign-rejected" : "failed reason=turret-gone"),
			userId, EmpiresTurretPlan::TurretLabelForItem(m_turretBuild.buildItem), m_turretBuild.refinery, m_turretBuild.building,
			health, maxHealth, m_turretBuild.yaw, restrict);
		if (m_turretBuild.refinery > 0 && m_turretBuild.refinery < MAX_EDICTS)
			s_claim[m_turretBuild.refinery] = {userId, now + 5.0f};
		m_turretBuild.building = 0;
		m_turretBuild.refinery = 0;
		m_turretBuild.buildItem = EmpiresTurretPlan::kItemMGTurret;
		m_antiVehicle.turret = false;
		m_turretBuild.nextSearch = now + 3.0f;
		return false;
	}

	// Placement running: the build action owns the bot; then hand the new turret to build-assign.
	if (m_turretBuild.armed)
	{
		if (isEmpiresEngineerBuildActionActive() && !watchdogEmpiresEngineerBuildAction("refinery-turret"))
			return true;
		m_turretBuild.armed = false;
		const char* const wantPart = EmpiresTurretPlan::TurretPartForItem(m_turretBuild.buildItem);
		edict_t* turret = nullptr;
		float bestDist = 250.0f;
		bool bestUnfinished = false;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (!IsClassPrefix(e, "emp_building_", wantPart) || CClassInterface::getTeam(e) != team)
				continue;
			const float d = Dist2D(CBotGlobals::entityOrigin(e), m_turretBuild.spot);
			if (d >= 250.0f)
				continue;
			int hp = -1, maxHp = -1;
			const bool unfinished = readEmpiresEntityIntProperty(e, "m_iHealth", hp) &&
				readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHp) && maxHp > 0 && hp < maxHp;
			if (turret == nullptr || (unfinished && !bestUnfinished) || (unfinished == bestUnfinished && d < bestDist))
			{
				turret = e;
				bestDist = d;
				bestUnfinished = unfinished;
			}
		}
		RCBOT_DIAG("[RCBOT2] refinery-turret %s userid=%d type=%s refinery=%d turret=%d spot=(%.0f %.0f %.0f) yaw=%.0f\n",
			turret != nullptr ? "placed" : "failed", userId, EmpiresTurretPlan::TurretLabelForItem(m_turretBuild.buildItem),
			m_turretBuild.refinery, turret != nullptr ? engine->IndexOfEdict(turret) : -1, m_turretBuild.spot.x, m_turretBuild.spot.y,
			m_turretBuild.spot.z, m_turretBuild.yaw);
		if (turret != nullptr)
		{
			m_turretBuild.building = engine->IndexOfEdict(turret);
			m_turretBuild.assignRejects = 0;
			m_turretBuild.nextNav = 0.0f;
			s_claim[m_turretBuild.refinery] = {userId, now + 3.0f};
			return handleEmpiresRefineryTurret();
		}
		s_claim[m_turretBuild.refinery] = {userId, now + (turret != nullptr ? 5.0f : 60.0f)};
		if (turret == nullptr)
			++m_turretBuild.attempt; // next try turns the spot
		m_turretBuild.refinery = 0;
		m_turretBuild.nextSearch = now + 3.0f;
		return false;
	}

	if (m_turretBuild.refinery == 0 && handleEmpiresTurretUpgrade())
		return true;

	if (m_turretBuild.refinery == 0)
	{
		if (now < m_turretBuild.nextSearch)
			return false;
		m_turretBuild.nextSearch = now + 2.0f;
		int built = -1, allotted = -1;
		if (readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsBuilt", built) &&
			readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsAllotted", allotted) &&
			allotted >= 0 && built >= allotted)
		{
			if (now >= m_turretBuild.nextLog)
			{
				m_turretBuild.nextLog = now + 30.0f;
				RCBOT_DIAG("[RCBOT2] refinery-turret limit userid=%d built=%d allotted=%d\n", userId, built, allotted);
			}
			m_turretBuild.nextSearch = now + 10.0f;
			return false;
		}

		const char* cvClass = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
		const char* enemyCvClass = team == 2 ? "emp_imp_commander" : "emp_nf_commander";
		Vector home, enemyHome;
		bool haveHome = false, haveEnemyHome = false;
		struct StandingTurret
		{
			Vector pos;
			int team = 0;
			bool isML = false;
		};
		std::vector<edict_t*> refineries;
		std::vector<StandingTurret> turrets;
		if (rcbot_empires_world_snapshot_cache.GetBool())
		{
			const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
			for (const EmpiresSnapshotBuilding& b : snap.buildings)
			{
				if (b.edict == nullptr || b.edict->IsFree())
					continue;
				if (b.isRefinery && (std::strcmp(b.className, "emp_building_refinery") == 0 ||
					IsClassPrefix(b.edict, team == 2 ? "emp_building_nf_" : "emp_building_imp_", "refinery")))
					refineries.push_back(b.edict);
				else if (b.isTurret)
					turrets.push_back({b.origin, b.team, b.isMlTurret});
			}
			for (const EmpiresSnapshotVehicle& v : snap.vehicles)
			{
				if (!haveHome && std::strcmp(v.className, cvClass) == 0)
				{
					home = v.origin;
					haveHome = true;
				}
				else if (!haveEnemyHome && std::strcmp(v.className, enemyCvClass) == 0)
				{
					enemyHome = v.origin;
					haveEnemyHome = true;
				}
			}
		}
		else for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cls = e->GetClassName();
			if (std::strcmp(cls, "emp_building_refinery") == 0 ||
				IsClassPrefix(e, team == 2 ? "emp_building_nf_" : "emp_building_imp_", "refinery"))
				refineries.push_back(e);
			else if (IsClassPrefix(e, "emp_building_", "turret"))
				turrets.push_back({CBotGlobals::entityOrigin(e), CClassInterface::getTeam(e),
					std::strstr(cls, "mlturret") != nullptr});
			else if (!haveHome && std::strcmp(cls, cvClass) == 0)
			{
				home = CBotGlobals::entityOrigin(e);
				haveHome = true;
			}
			else if (!haveEnemyHome && std::strcmp(cls, enemyCvClass) == 0)
			{
				enemyHome = CBotGlobals::entityOrigin(e);
				haveEnemyHome = true;
			}
		}
		const EmpiresTurretPlan::RefineryTurretTarget mapTarget =
			EmpiresTurretPlan::TargetForMap(gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr);
		float best = kSearchRange * 8.0f; // distance + 20000 per standing turret
		int nOurs = 0, nClaimed = 0, nNoYaw = 0, nCovered = 0, nNoMesh = 0, nNoPath = 0;
		edict_t* const commanderTarget = commanderTurret ? m_commanderBuild.target.get() : nullptr;
		for (edict_t* e : refineries)
		{
			if (commanderTurret && commanderTarget != nullptr && e != commanderTarget)
				continue;
			const int index = engine->IndexOfEdict(e);
			const Vector at = CBotGlobals::entityOrigin(e);
			const int refTeam = CClassInterface::getTeam(e);
			const bool ours = refTeam == team || (refTeam != 2 && refTeam != 3 && haveHome &&
				(!haveEnemyHome || Dist2D(at, home) < Dist2D(at, enemyHome)));
			if (!ours)
				continue;
			++nOurs;
			// Own failed try: the turned spot is tried at once; a full turn (5 tries) waits the claim out.
			const bool ownRetry = s_claim[index].engineerUserId == userId && m_turretBuild.attempt % 5 != 0;
			if (now < s_claim[index].until && !ownRetry)
			{
				++nClaimed;
				continue;
			}
			float frontYaw = 0.0f;
			if (!EmpiresFrontYaw(at, team, frontYaw))
			{
				if (!haveEnemyHome)
				{
					++nNoYaw;
					continue;
				}
				frontYaw = std::atan2(enemyHome.y - at.y, enemyHome.x - at.x) * 180.0f / 3.14159265f;
			}
			int nearMG = 0, nearML = 0;
			for (const StandingTurret& t : turrets)
			{
				if (t.team != team || Dist2D(t.pos, at) >= mapTarget.countRadius)
					continue;
				if (t.isML)
					++nearML;
				else
					++nearMG;
			}
			const float enemyYaw = haveEnemyHome ?
				std::atan2(enemyHome.y - at.y, enemyHome.x - at.x) * 180.0f / 3.14159265f : 0.0f;
			EmpiresTurretPlan::TurretDecision chosenPlan;
			Vector chosenSpot = vec3_origin;
			float chosenYaw = 0.0f;
			bool foundSpot = false;
			bool sawCovered = false;
			bool sawNoMesh = false;
			bool sawNoPath = false;
			for (int offsetTry = 0; offsetTry < 5 && !foundSpot; ++offsetTry)
			{
				const EmpiresTurretPlan::TurretDecision plan = EmpiresTurretPlan::PlanNextRefineryTurret(
					mapTarget, nearMG, nearML, frontYaw, haveEnemyHome, enemyYaw, m_turretBuild.attempt + offsetTry);
				if (!plan.shouldBuild)
				{
					sawCovered = true;
					break;
				}
				const float yaw = frontYaw + plan.yawOffsetDeg;
				const float r = yaw * 3.14159265f / 180.0f;
				const Vector dir(std::cos(r), std::sin(r), 0.0f);
				Vector spot = at + dir * kStandOut;
				if (mapTarget.lineFormation)
				{
					const Vector lat(-dir.y, dir.x, 0.0f);
					spot += lat * plan.lateralOffset;
				}
				bool covered = false;
				for (const StandingTurret& t : turrets)
					covered = covered || Dist2D(t.pos, spot) < 180.0f;
				if (covered || SpotInPadOrFactoryLane(spot) || SpotInPadOrFactoryLane(spot + dir * 60.0f))
				{
					sawCovered = true;
					continue;
				}
				Vector onMesh;
				if (RCBotNavMesh::IsLoaded())
				{
					if (!RCBotNavMesh::ClosestPointOnMesh(spot, 120.0f, onMesh))
					{
						sawNoMesh = true;
						continue;
					}
					spot = onMesh;
					// TODO 3 / 3.6b: Verify the turret target 60 HU ahead lies on the same ground elevation
					// AND neither the stand spot nor turret spot perches on a void/cliff rim.
					Vector previewGround;
					if (!GroundBelow(spot + dir * 60.0f, previewGround) ||
						!EmpiresTurretPlan::IsTurretElevationValid(spot.z, previewGround.z) ||
						!HasSafeTurretRimGround(spot) ||
						!HasSafeTurretRimGround(previewGround))
					{
						sawNoMesh = true;
						continue;
					}
					// A target on a disconnected/island area can be silently snapped to
					// a distant area by BuildPath. Do not claim a stand point unless the
					// actual route reaches it within the same arrival tolerance used below.
					RCBotNavMesh::Path placementPath;
					const RCBotNavMesh::PathResult placementResult =
						RCBotNavMesh::BuildPath(getOrigin(), spot, placementPath, this);
					const bool placementReachable =
						placementResult == RCBotNavMesh::PathResult::SUCCESS &&
						!placementPath.points.empty() &&
						Dist2D(placementPath.points.back(), spot) <= kArrive &&
						std::fabs(placementPath.points.back().z - spot.z) <= EmpiresTurretPlan::kMaxTurretArriveDz;
					if (!placementReachable)
					{
						sawNoPath = true;
						continue;
					}
				}
				chosenPlan = plan;
				chosenSpot = spot;
				chosenYaw = yaw;
				foundSpot = true;
			}
			if (!foundSpot)
			{
				if (sawNoPath)
					++nNoPath;
				else if (sawNoMesh)
					++nNoMesh;
				else if (sawCovered)
					++nCovered;
				continue;
			}
			const int nearCount = nearMG + nearML;
			const float d = Dist2D(at, getOrigin()) + 20000.0f * static_cast<float>(nearCount);
			if (Dist2D(at, getOrigin()) < kSearchRange && d < best)
			{
				best = d;
				m_turretBuild.refinery = index;
				m_turretBuild.buildItem = chosenPlan.buildItem;
				m_turretBuild.spot = chosenSpot;
				m_turretBuild.yaw = chosenYaw;
			}
		}
		if (m_turretBuild.refinery == 0)
		{
			if (now >= m_turretBuild.nextLog)
			{
				m_turretBuild.nextLog = now + 30.0f;
				RCBOT_DIAG("[RCBOT2] refinery-turret none userid=%d refineries=%d ours=%d claimed=%d no_yaw=%d covered=%d no_mesh=%d no_path=%d\n",
					userId, static_cast<int>(refineries.size()), nOurs, nClaimed, nNoYaw, nCovered, nNoMesh, nNoPath);
			}
			return false;
		}
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::TURRET_REFINERY, "turret");
		if (commanderTurret)
			m_commanderBuild.turretStarted = true;
		m_turretBuild.until = now + 60.0f;
		m_turretBuild.nextNav = 0.0f;
		RCBOT_DIAG("[RCBOT2] refinery-turret start userid=%d type=%s refinery=%d spot=(%.0f %.0f %.0f) yaw=%.0f dist=%.0f attempt=%d\n",
			userId, EmpiresTurretPlan::TurretLabelForItem(m_turretBuild.buildItem), m_turretBuild.refinery,
			m_turretBuild.spot.x, m_turretBuild.spot.y, m_turretBuild.spot.z, m_turretBuild.yaw, best, m_turretBuild.attempt);
	}
	// Resumed after an interruption (build-assign, radar): the claim lapsed meanwhile and another
	// Engineer took the same spot (Canyon 20261129-003123: #3 and #11 both placed at refinery 75 and
	// both failed). Only the current holder goes on.
	if (s_claim[m_turretBuild.refinery].engineerUserId != userId && s_claim[m_turretBuild.refinery].engineerUserId >= 0 &&
		now < s_claim[m_turretBuild.refinery].until)
	{
		RCBOT_DIAG("[RCBOT2] refinery-turret end userid=%d refinery=%d reason=claimed holder=%d\n", userId,
			m_turretBuild.refinery, s_claim[m_turretBuild.refinery].engineerUserId);
		m_turretBuild.refinery = 0;
		m_turretBuild.nextSearch = now + 3.0f;
		cancelNavigationAttempt("refinery-turret-claimed");
		return false;
	}
	s_claim[m_turretBuild.refinery] = {userId, now + 3.0f};

	edict_t* refinery = engine->PEntityOfEntIndex(m_turretBuild.refinery);
	if (refinery == nullptr || refinery->IsFree() || now > m_turretBuild.until)
	{
		RCBOT_DIAG("[RCBOT2] refinery-turret end userid=%d refinery=%d reason=%s\n", userId, m_turretBuild.refinery,
			now > m_turretBuild.until ? "timeout" : "gone");
		s_claim[m_turretBuild.refinery] = {userId, now + 60.0f};
		++m_turretBuild.attempt;
		m_turretBuild.refinery = 0;
		cancelNavigationAttempt("refinery-turret-end");
		return false;
	}

	const Vector origin = getOrigin();
	const float dist = Dist2D(origin, m_turretBuild.spot);
	if (dist > kArrive || std::fabs(origin.z - m_turretBuild.spot.z) > EmpiresTurretPlan::kMaxTurretArriveDz)
	{
		const bool idle = m_pSchedules == nullptr || m_pSchedules->isEmpty();
		if (now >= m_turretBuild.nextNav && (idle || now >= m_turretBuild.nextNav + 10.0f))
		{
			m_turretBuild.nextNav = now + 3.0f;
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "refinery-turret", 0.0f);
			cancelNavigationAttempt("refinery-turret");
			if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
				m_pSchedules->freeMemory();
			if (dist < 200.0f || !requestNavigation(m_turretBuild.spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
				setMoveTo(m_turretBuild.spot);
			RCBOT_DIAG("[RCBOT2] refinery-turret walk userid=%d refinery=%d dist=%.0f\n", userId, m_turretBuild.refinery, dist);
		}
		if (dist < 200.0f)
			setMoveTo(m_turretBuild.spot);
		return true;
	}

	// On the spot: face the front and place on flat ground at the engineer's own elevation
	// (TODO 3: never place a turret down off a ledge > 32 HU below our feet where the kit cannot reach).
	cancelNavigationAttempt("refinery-turret-place");
	static const float kAngleTries[] = { 0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f };
	static const float kDistTries[] = { 60.0f, 44.0f };
	Vector target = vec3_origin;
	bool foundLevelGround = false;
	for (float tryDist : kDistTries)
	{
		for (float yawOff : kAngleTries)
		{
			const float r = (m_turretBuild.yaw + yawOff) * 3.14159265f / 180.0f;
			const Vector probe = origin + Vector(std::cos(r), std::sin(r), 0.0f) * tryDist;
			Vector ground;
			if (GroundBelow(probe, ground) &&
				EmpiresTurretPlan::IsTurretElevationValid(origin.z, ground.z) &&
				HasSafeTurretRimGround(ground))
			{
				target = ground;
				foundLevelGround = true;
				break;
			}
		}
		if (foundLevelGround)
			break;
	}
	if (!foundLevelGround)
	{
		RCBOT_DIAG("[RCBOT2] refinery-turret end userid=%d refinery=%d reason=height-mismatch origin_z=%.0f spot_z=%.0f\n",
			userId, m_turretBuild.refinery, origin.z, m_turretBuild.spot.z);
		s_claim[m_turretBuild.refinery] = {userId, now + 30.0f};
		++m_turretBuild.attempt;
		m_turretBuild.refinery = 0;
		return false;
	}
	if (requestEmpiresEngineerBuildOnce(-1, &target, false, m_turretBuild.buildItem))
	{
		m_turretBuild.armed = true;
		RCBOT_DIAG("[RCBOT2] refinery-turret place userid=%d type=%s refinery=%d target=(%.0f %.0f %.0f)\n", userId,
			EmpiresTurretPlan::TurretLabelForItem(m_turretBuild.buildItem), m_turretBuild.refinery, target.x, target.y, target.z);
		return true;
	}
	RCBOT_DIAG("[RCBOT2] refinery-turret end userid=%d refinery=%d reason=build-rejected\n", userId, m_turretBuild.refinery);
	s_claim[m_turretBuild.refinery] = {userId, now + 30.0f};
	m_turretBuild.refinery = 0;
	return false;
}

// 5.6: raise an own fully built turret one level with emp_eng_upgrade (RE engineer.md: only the builder,
// fully built, level < 3 - turretRestrict, skill gate +0x121e; no cost). The turret drops to starting
// health and is built up again by the finish path above (m_iTurretBuilding).
bool CBotEmpires::handleEmpiresTurretUpgrade()
{
	const float now = gpGlobals->curtime;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const int me = engine->IndexOfEdict(m_pEdict);
	auto end = [&](const char* reason, int level, float block)
	{
		RCBOT_DIAG("[RCBOT2] turret-upgrade end userid=%d turret=%d level=%d reason=%s\n", userId, m_turretBuild.upgrade,
			level, reason);
		if (m_turretBuild.upgrade > 0 && m_turretBuild.upgrade < MAX_EDICTS)
			s_upgradeBlocked[m_turretBuild.upgrade] = now + block;
		m_turretBuild.upgrade = 0;
		m_turretBuild.upgradeNextSearch = now + 5.0f;
		setLookAtTask(LOOK_NONE);
		return false;
	};

	if (m_turretBuild.upgrade == 0)
	{
		if (now < m_turretBuild.upgradeNextSearch)
			return false;
		m_turretBuild.upgradeNextSearch = now + 5.0f;
		if (m_skills.flags < 0 || (m_skills.flags & 8) == 0)
			return false; // no turret-upgrade skill (slot 3, rank points > 29)
		float best = 4000.0f;
		int nTurrets = 0, nOwn = 0, lastOwner = -2, lastLevel = -2, lastBuilt = -2;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (!IsClassPrefix(e, "emp_building_", "turret") || now < s_upgradeBlocked[i])
				continue;
			++nTurrets;
			int owner = -1, level = -1, health = -1, maxHealth = -1;
			bool built = false;
			const bool ownerOk = readEmpiresEntityIntProperty(e, "m_iOwner", owner);
			const bool levelOk = readEmpiresEntityIntProperty(e, "m_iUpgradeLevel", level);
			const bool builtOk = readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", built);
			lastOwner = ownerOk ? owner : -1;
			lastLevel = levelOk ? level : -1;
			lastBuilt = builtOk ? (built ? 1 : 0) : -1;
			if (!ownerOk || owner != me)
				continue;
			++nOwn;
			if (levelOk && level >= KnownMaxLevel(e, i))
				continue; // map restriction (emp_eng_restrict) reached
			if (!levelOk || level < 1 || level > 2 || !builtOk || !built ||
				!readEmpiresEntityIntProperty(e, "m_iHealth", health) ||
				!readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHealth) || health < maxHealth)
				continue;
			const float d = Dist2D(CBotGlobals::entityOrigin(e), getOrigin());
			if (d < best)
			{
				best = d;
				m_turretBuild.upgrade = i;
				m_turretBuild.upgradeLevel = level;
			}
		}
		if (m_turretBuild.upgrade == 0)
		{
			if (nTurrets > 0 && now >= m_turretBuild.nextLog)
			{
				m_turretBuild.nextLog = now + 30.0f;
				RCBOT_DIAG("[RCBOT2] turret-upgrade none userid=%d me=%d turrets=%d own=%d last_owner=%d last_level=%d "
					"last_built=%d\n", userId, me, nTurrets, nOwn, lastOwner, lastLevel, lastBuilt);
			}
			return false;
		}
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::TURRET_REFINERY, "turret-upgrade");
		m_turretBuild.upgradeUntil = now + 45.0f;
		m_turretBuild.upgradeAimSince = 0.0f;
		m_turretBuild.upgradeNextSend = 0.0f;
		m_turretBuild.upgradeSends = 0;
		m_turretBuild.nextNav = 0.0f;
		RCBOT_DIAG("[RCBOT2] turret-upgrade start userid=%d turret=%d level=%d dist=%.0f\n", userId, m_turretBuild.upgrade,
			m_turretBuild.upgradeLevel, best);
	}

	edict_t* turret = engine->PEntityOfEntIndex(m_turretBuild.upgrade);
	int level = -1;
	if (turret == nullptr || turret->IsFree() || !readEmpiresEntityIntProperty(turret, "m_iUpgradeLevel", level))
		return end("gone", -1, 5.0f);
	if (level > m_turretBuild.upgradeLevel)
	{
		RCBOT_DIAG("[RCBOT2] turret-upgrade done userid=%d turret=%d level=%d->%d sends=%d\n", userId,
			m_turretBuild.upgrade, m_turretBuild.upgradeLevel, level, m_turretBuild.upgradeSends);
		m_turretBuild.building = m_turretBuild.upgrade; // build it up again (finish path)
		m_turretBuild.assignRejects = 0;
		m_turretBuild.nextNav = 0.0f;
		m_turretBuild.upgrade = 0;
		setLookAtTask(LOOK_NONE);
		return handleEmpiresRefineryTurret();
	}
	if (now > m_turretBuild.upgradeUntil)
		return end("timeout", level, 60.0f);
	if (m_turretBuild.upgradeSends >= 3 && now >= m_turretBuild.upgradeNextSend)
	{
		// Restriction not readable (untrusted offsets) or another cause: do not walk here again this map.
		if (m_turretBuild.upgrade < MAX_EDICTS)
			s_upgradeCap[m_turretBuild.upgrade] = {TurretSerial(turret), level};
		return end("no-level-change", level, 1.0e9f);
	}

	const Vector at = CBotGlobals::entityOrigin(turret);
	const Vector origin = getOrigin();
	const float dist = Dist2D(origin, at);
	if (dist > kUpgradeReach || std::fabs(origin.z - at.z) > 80.0f)
	{
		m_turretBuild.upgradeAimSince = 0.0f;
		if (now >= m_turretBuild.nextNav)
		{
			m_turretBuild.nextNav = now + 3.0f;
			cancelNavigationAttempt("turret-upgrade");
			if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
				m_pSchedules->freeMemory();
			if (dist < 250.0f || !requestNavigation(at, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
				setMoveTo(at);
			RCBOT_DIAG("[RCBOT2] turret-upgrade walk userid=%d turret=%d dist=%.0f\n", userId, m_turretBuild.upgrade, dist);
		}
		if (dist < 250.0f)
			setMoveTo(at);
		return true;
	}

	// In reach: the bot now stands in the turret's emp_eng_restrict brush (if any); respect its cap.
	const int restrict = PlayerTurretRestrict(m_pEdict);
	if (restrict >= 0 && m_turretBuild.upgrade < MAX_EDICTS)
	{
		s_upgradeCap[m_turretBuild.upgrade] = {TurretSerial(turret), 3 - restrict};
		if (level >= 3 - restrict)
		{
			RCBOT_DIAG("[RCBOT2] turret-upgrade map-max userid=%d turret=%d level=%d restrict=%d\n", userId,
				m_turretBuild.upgrade, level, restrict);
			return end("map-max", level, 0.0f);
		}
	}
	// Stand, look at a verified MASK_SHOT point on the turret body (ML turret worldCenter can miss
	// the studio hitbox) and send the command once the view has settled.
	cancelNavigationAttempt("turret-upgrade-aim");
	stopMoving();
	Vector upgradeAim = CBotGlobals::worldCenter(turret);
	findEmpiresKitAim(turret, getEyePosition(), upgradeAim, false);
	setLookVector(upgradeAim);
	setLookAtTask(LOOK_VECTOR);
	if (m_turretBuild.upgradeAimSince <= 0.0f)
		m_turretBuild.upgradeAimSince = now;
	if (now - m_turretBuild.upgradeAimSince >= 0.8f && now >= m_turretBuild.upgradeNextSend)
	{
		helpers->ClientCommand(m_pEdict, "emp_eng_upgrade\n");
		++m_turretBuild.upgradeSends;
		m_turretBuild.upgradeNextSend = now + 1.5f;
		RCBOT_DIAG("[RCBOT2] turret-upgrade send userid=%d turret=%d level=%d dist=%.0f try=%d\n", userId,
			m_turretBuild.upgrade, level, dist, m_turretBuild.upgradeSends);
	}
	return true;
}

void EmpiresTurretBuildLevelReset()
{
	for (Claim& c : s_claim)
		c = Claim();
	for (float& t : s_upgradeBlocked)
		t = 0.0f;
	for (UpgradeCap& c : s_upgradeCap)
		c = UpgradeCap();
}
