// Engineer seismic grenade against enemy buildings (TODO 5.31.2 / 5.7).
// Seismics damage every building (user 23.11.); InfantrySeismicResist is a resistance:
// 0 on large buildings = full damage, wall 0.5 = half, turrets -0.7 / camera/radar -1.0 = extra.
// The throw itself runs through the shared mode-1 grenade action in handleEmpiresBuildingAttack;
// this file picks the target, solves the throw pitch and traces flight and damage.

#include "bot.h"
#include "bot_empires.h"
#include "bot_empires_fire_line.h"
#include "bot_empires_internal.h"
#include "bot_empires_seismic_logic.h"
#include "bot_empires_world_snapshot.h"
#include "bot_cvars.h"
#include "bot_globals.h"
#include "bot_getprop.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "bot_weapons.h"
#include <cmath>
#include <cstring>

extern IServerGameEnts* servergameents;

namespace
{
constexpr int kSeismicNoDamageThrows = 5; // ~2 detonations land while the next throws are in the air

const char* SeismicWeaponName(const int team)
{
	return team == EMP_TEAM_BE ? "weapon_emp_imp_seismic_grenade" : "weapon_emp_nf_seismic_grenade";
}

const char* SeismicProjectileName(const int team)
{
	return team == EMP_TEAM_BE ? "emp_imp_seismic_grenade_projectile" : "emp_nf_seismic_grenade_projectile";
}

Vector BuildingCenter(edict_t* e)
{
	Vector at = CBotGlobals::entityOrigin(e);
	if (ICollideable* col = e->GetCollideable())
	{
		const char* cls = e->GetClassName();
		if (EmpiresSeismic::IsMapModelClass(cls))
		{
			Vector mn, mx;
			col->WorldSpaceSurroundingBounds(&mn, &mx);
			return (mn + mx) * 0.5f;
		}
		at = col->GetCollisionOrigin() + (col->OBBMins() + col->OBBMaxs()) * 0.5f;
	}
	return at;
}

class CSeismicLaneTraceFilter : public CTraceFilter
{
public:
	CSeismicLaneTraceFilter(const IHandleEntity* self, const IHandleEntity* target)
		: m_self(self), m_target(target) {}
	bool ShouldHitEntity(IHandleEntity* entity, int) override
	{
		if (entity == m_self || entity == m_target)
			return false;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
		CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
		edict_t* e = base != nullptr && servergameents != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
		const char* name = e != nullptr ? e->GetClassName() : nullptr;
		if (name == nullptr)
			return true;
		// Non-blocking volumes around refineries/buildings (canyon 20261128-222418: 7x
		// seismic none why=not-visible hit=emp_resource_point).
		if (std::strcmp(name, "emp_resource_point") == 0 ||
			std::strcmp(name, "emp_eng_restrict") == 0 ||
			std::strcmp(name, "emp_comm_restrict") == 0 ||
			std::strcmp(name, "emp_building_vehicle_physbox") == 0)
			return false;
		return true;
	}
private:
	const IHandleEntity* m_self;
	const IHandleEntity* m_target;
};

// Clear lob path: line from the eye to the floor point in front of the target (where the
// grenade lands and rolls in). Accepts a hit on the target or on any eligible building/deployable part.
bool SeismicLaneClear(edict_t* self, edict_t* target, const Vector& eye, const Vector& land, const char*& hitClass)
{
	hitClass = "-";
	if (enginetrace == nullptr)
		return false;
	CSeismicLaneTraceFilter filter(self != nullptr ? self->GetIServerEntity() : nullptr,
		target != nullptr ? target->GetIServerEntity() : nullptr);
	Ray_t ray;
	ray.Init(eye, land);
	trace_t tr;
	enginetrace->TraceRay(ray, static_cast<int>(EmpiresFireLine::kMaskEmpiresBullet), &filter, &tr);
	if (tr.fraction >= 0.95f)
		return true;
	if (tr.m_pEnt != nullptr)
	{
		edict_t* hit = servergameents != nullptr ? servergameents->BaseEntityToEdict(tr.m_pEnt) : nullptr;
		if (hit != nullptr && hit->GetClassName() != nullptr)
		{
			hitClass = hit->GetClassName();
			if ((hit == target || EmpiresSeismic::IsSeismicTargetClass(hitClass)) && (tr.endpos - land).Length() < 64.0f)
				return true;
		}
	}
	return false;
}

// Floor point 12 HU in front of the building's vehicle physbox (or its own box) on the side facing
// the thrower. Uses WorldSpaceSurroundingBounds for rotated map models.
Vector SeismicLandPoint(edict_t* building, const Vector& origin, const Vector& eye)
{
	Vector mn(-32, -32, 0), mx(32, 32, 0), centre = origin;
	float floorZ = origin.z;
	const char* cls = building->GetClassName();
	if (ICollideable* col = building->GetCollideable())
	{
		if (EmpiresSeismic::IsMapModelClass(cls))
		{
			Vector wmin, wmax;
			col->WorldSpaceSurroundingBounds(&wmin, &wmax);
			centre = (wmin + wmax) * 0.5f;
			mn = wmin - centre;
			mx = wmax - centre;
			floorZ = wmin.z;
		}
		else
		{
			mn = col->OBBMins();
			mx = col->OBBMaxs();
			centre = col->GetCollisionOrigin();
		}
	}
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotBox& pb : snap.physboxes)
		{
			if (pb.edict == nullptr || Dist2D(pb.origin, origin) > 64.0f)
				continue;
			ICollideable* col = pb.edict->GetCollideable();
			if (col == nullptr)
				continue;
			mn = col->OBBMins();
			mx = col->OBBMaxs();
			centre = col->GetCollisionOrigin();
			break;
		}
	}
	else for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* e = INDEXENT(index);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
			std::strcmp(e->GetClassName(), "emp_building_vehicle_physbox") != 0)
			continue;
		ICollideable* col = e->GetCollideable();
		if (col == nullptr || Dist2D(col->GetCollisionOrigin(), origin) > 64.0f)
			continue;
		mn = col->OBBMins();
		mx = col->OBBMaxs();
		centre = col->GetCollisionOrigin();
		break;
	}
	Vector p(eye.x - centre.x, eye.y - centre.y, 0.0f);
	const float cx = (std::max)(mn.x, (std::min)(mx.x, p.x));
	const float cy = (std::max)(mn.y, (std::min)(mx.y, p.y));
	Vector out(centre.x + cx, centre.y + cy, floorZ + 4.0f);
	Vector toEye(eye.x - out.x, eye.y - out.y, 0.0f);
	if (toEye.NormalizeInPlace() > 1.0f)
		out += toEye * 12.0f;
	return out;
}
}

void CBotEmpires::holsterEmpiresGrenadeIfHeld(const char* reason)
{
	if (engine == nullptr || m_pEdict == nullptr || m_pEdict->IsFree() || !isAlive())
		return;
	const edict_t* active = CClassInterface::getCurrentWeapon(m_pEdict);
	const char* activeCls = (active != nullptr && !active->IsFree()) ? active->GetClassName() : nullptr;
	if (!EmpiresSkirmishLogic::IsIdleGrenadeToHolster(activeCls, false, false, false))
		return;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const char* back = team == EMP_TEAM_BE ? "weapon_emp_imp_pistol1" : "weapon_emp_nf_pistol";
	if (m_pPrimaryWeapon != nullptr && m_pPrimaryWeapon->hasWeapon() &&
		m_pPrimaryWeapon->getWeaponInfo() != nullptr &&
		m_pPrimaryWeapon->getWeaponInfo()->getWeaponName() != nullptr &&
		!m_pPrimaryWeapon->getWeaponInfo()->isGrenade() &&
		!m_pPrimaryWeapon->getWeaponInfo()->isSpecial())
	{
		back = m_pPrimaryWeapon->getWeaponInfo()->getWeaponName();
	}
	else if (m_pWeapons != nullptr)
	{
		// Prefer any carried rifle/SMG/shotgun/pistol over falling back to default pistol name.
		if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
		{
			const char* pistolFallback = nullptr;
			for (int slot = 0; slot < MAX_WEAPONS; ++slot)
			{
				edict_t* wep = EmpiresCarriedWeapon(weapons[slot]);
				const char* wc = wep != nullptr ? wep->GetClassName() : nullptr;
				if (wc == nullptr || std::strstr(wc, "grenade") != nullptr ||
					std::strstr(wc, "engineer_kit") != nullptr || std::strstr(wc, "binoculars") != nullptr ||
					std::strstr(wc, "mortar") != nullptr)
					continue;
				if (std::strstr(wc, "pistol") != nullptr)
				{
					if (pistolFallback == nullptr)
						pistolFallback = wc;
					continue;
				}
				back = wc;
				pistolFallback = nullptr;
				break;
			}
			if (pistolFallback != nullptr)
				back = pistolFallback;
		}
	}
	selectWeaponName(back);
	const bool isSeismic = activeCls != nullptr && std::strstr(activeCls, "seismic") != nullptr;
	if (isSeismic)
	{
		RCBOT_DIAG("[RCBOT2] seismic holster userid=%d to=%s reason=%s\n",
			userId, back, reason != nullptr ? reason : "done");
	}
	else
	{
		RCBOT_DIAG("[RCBOT2] grenade holster userid=%d from=%s to=%s reason=%s\n",
			userId, activeCls != nullptr ? activeCls : "-", back, reason != nullptr ? reason : "done");
	}
}

bool CBotEmpires::armEmpiresSeismicThrow(const float now, const int userId, const int team)
{
	const char* weaponName = SeismicWeaponName(team);
	edict_t* seismic = nullptr;
	int ammoType = -1;
	if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
	{
		for (int slot = 0; slot < MAX_WEAPONS && seismic == nullptr; ++slot)
		{
			edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
			if (weapon != nullptr && std::strcmp(weapon->GetClassName(), weaponName) == 0)
			{
				seismic = weapon;
				int secondary = -1;
				CClassInterface::getAmmoTypes(seismic, &ammoType, &secondary);
			}
		}
	}
	if (seismic == nullptr || ammoType < 0 || getAmmo(ammoType) <= 0)
	{
		holsterEmpiresGrenadeIfHeld("no-ammo");
		m_buildingAttack.next = now + 3.0f;
		return false;
	}
	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const Vector eye = getEyePosition();
	edict_t* best = nullptr;
	const char* bestClass = nullptr;
	float bestScore = 1.0e9f;
	float bestDist = 0.0f;
	float bestPitch = 0.0f, bestElev = 0.0f, bestSpeed = 0.0f;
	bool bestRunning = false;
	int bestHealth = 0;
	Vector bestAt;
	Vector bestLand;
	float bestLandDist = 0.0f;
	edict_t* nearest = nullptr;
	float nearestDist = 1.0e9f;
	const char* nearestWhy = "-";
	int nearestHealth = 0;
	const char* nearestHit = "-";
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* e = INDEXENT(index);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || e->GetUnknown() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		if (!EmpiresSeismic::IsSeismicTargetClass(cls))
			continue;
		if (EmpiresSeismic::IsMapModelClass(cls))
		{
			// Only throw at built solid obstacles that accept non-grenadier blast damage
			// (CEngineerMapObject::GetModifiedDamage 0x6329b0 checks m_bGrenadierOnly).
			if (!RCBotNavMesh::IsBuiltEmpiresMapObject(e))
				continue;
			bool grenadierOnly = false;
			if (readEmpiresEntityBoolProperty(e, "m_bGrenadierOnly", grenadierOnly) && grenadierOnly)
				continue;
		}
		int buildingTeam = -1;
		if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", buildingTeam) ||
			(buildingTeam != EMP_TEAM_NF && buildingTeam != EMP_TEAM_BE))
			buildingTeam = std::strncmp(cls, "emp_building_nf_", 16) == 0 ? EMP_TEAM_NF :
				(std::strncmp(cls, "emp_building_imp_", 17) == 0 ? EMP_TEAM_BE : -1);
		if (buildingTeam != enemyTeam)
			continue;
		int health = 0;
		const bool healthOk = readEmpiresEntityIntProperty(e, "m_iHealth", health) && health > 0;
		const Vector at = BuildingCenter(e);
		const float dist = Dist2D(eye, at);
		const bool isNearest = dist < nearestDist;
		if (isNearest)
		{
			nearestDist = dist;
			nearest = e;
			nearestHealth = health;
			nearestWhy = healthOk ? "range" : "health";
		}
		if (!healthOk || dist > EmpiresSeismic::kRunningMaxRange + 600.0f)
			continue;
		if (index == m_seismic.skipTarget && now < m_seismic.skipUntil)
			continue;
		int hType = 0, hEnt = 0;
		const bool isOrdered = hasActiveHumanCommanderOrder(&hType, &hEnt) &&
			hType == EmpiresPriority::kOrderAttackTarget && hEnt == index;
		const bool isBreach = m_wallDeconstruct.breachWallUntil > now && m_wallDeconstruct.breachWall.get() == e;
		const float score = dist + EmpiresSeismic::TargetPreference(cls) -
			(isOrdered ? 4000.0f : (isBreach ? 3000.0f : 0.0f));
		if (score >= bestScore)
			continue;
		// Aim at the floor just in front of the building's vehicle physbox (it stops grenades,
		// run 20261123: bounce at the box face 353 HU from the barracks centre).
		const Vector origin = CBotGlobals::entityOrigin(e);
		const Vector land = SeismicLandPoint(e, origin, eye);
		const float landDist = Dist2D(eye, land);
		if (landDist < EmpiresSeismic::kMinRange || landDist > EmpiresSeismic::kRunningMaxRange)
		{
			if (isNearest)
				nearestWhy = "range";
			continue;
		}
		const EmpiresSeismic::ThrowSolution sol = EmpiresSeismic::PlanThrow(landDist, land.z - eye.z);
		if (!sol.valid)
		{
			if (isNearest)
				nearestWhy = "arc";
			continue;
		}
		const char* hitClass = "-";
		if (!SeismicLaneClear(m_pEdict, e, eye, land + Vector(0, 0, 16), hitClass))
		{
			if (isNearest)
			{
				nearestWhy = "not-visible";
				nearestHit = hitClass;
			}
			continue;
		}
		best = e;
		bestClass = cls;
		bestScore = score;
		bestDist = dist;
		bestPitch = sol.pitch;
		bestElev = sol.elev;
		bestSpeed = sol.speed;
		bestRunning = sol.running;
		bestHealth = health;
		bestAt = origin;
		bestLand = land;
		bestLandDist = landDist;
	}
	if (best == nullptr)
	{
		// Nothing left to throw at: put the grenade away, back to the gun.
		holsterEmpiresGrenadeIfHeld("no-target");
		if (nearest != nullptr && nearestDist < 2500.0f && now >= m_seismic.noneLog)
		{
			m_seismic.noneLog = now + 5.0f;
			const Vector at = CBotGlobals::entityOrigin(nearest);
			RCBOT_DIAG("[RCBOT2] seismic none userid=%d nearest=%d class=%s dist=%.0f health=%d why=%s hit=%s at=(%.0f %.0f %.0f)\n",
				userId, engine->IndexOfEdict(nearest), nearest->GetClassName(), nearestDist, nearestHealth, nearestWhy, nearestHit,
				at.x, at.y, at.z);
		}
		m_buildingAttack.next = now + 1.0f;
		return false;
	}
	// Progress check: a target that keeps its health over several throws (repaired, or the grenades
	// do not reach it) is dropped for a while, like a human giving up on a bad angle.
	const int bestIndex = engine->IndexOfEdict(best);
	if (bestIndex != m_seismic.burstTarget)
	{
		m_seismic.burstTarget = bestIndex;
		m_seismic.burstHealth = bestHealth;
		m_seismic.burstThrows = 0;
	}
	else if (bestHealth < m_seismic.burstHealth)
	{
		m_seismic.burstHealth = bestHealth;
		m_seismic.burstThrows = 0;
	}
	else if (m_seismic.burstThrows >= kSeismicNoDamageThrows)
	{
		RCBOT_DIAG("[RCBOT2] stall-escalate who=seismic stage=2 reason=no-damage userid=%d target=%d class=%s "
			"health=%d throws=%d land_dist=%.0f\n", userId, bestIndex, bestClass, bestHealth, m_seismic.burstThrows,
			bestLandDist);
		m_seismic.skipTarget = bestIndex;
		m_seismic.skipUntil = now + 30.0f;
		m_seismic.burstTarget = 0;
		m_seismic.burstThrows = 0;
		holsterEmpiresGrenadeIfHeld("no-damage");
		m_buildingAttack.next = now + 1.0f;
		return false;
	}
	++m_seismic.burstThrows;
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::OBJECTIVE_ATTACK, "seismic");
	cancelNavigationAttempt("seismic");
	m_pSchedules->freeMemory();
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "seismic", 0.0f);
	if (!bestRunning)
		stopMoving();
	m_buildingAttack.target = best;
	m_buildingAttack.mode = 1;
	m_seismic.active = true;
	m_seismic.running = bestRunning;
	m_seismic.pitch = bestPitch;
	m_buildingAttack.until = now + (bestRunning ? 5.0f : 4.0f);
	m_buildingAttack.readyAt = now + 0.75f;
	m_buildingAttack.pressUntil = 0.0f;
	m_buildingAttack.thrown = false;
	m_seismic.trackTargetAt = bestLand;
	selectWeaponName(weaponName);
	RCBOT_DIAG("[RCBOT2] seismic armed userid=%d target=%d class=%s dist=%.0f dz=%.0f pitch=%.1f elev=%.1f v=%.0f "
		"run=%d health=%d ammo=%d at=(%.0f %.0f %.0f) land=(%.0f %.0f %.0f) land_dist=%.0f\n",
		userId, engine->IndexOfEdict(best), bestClass, bestDist, bestAt.z - eye.z, bestPitch, bestElev, bestSpeed,
		bestRunning ? 1 : 0, bestHealth, getAmmo(ammoType), bestAt.x, bestAt.y, bestAt.z, bestLand.x, bestLand.y,
		bestLand.z, bestLandDist);
	return true;
}

// Follows the thrown projectile until it detonates (SUB_Remove in Detonate 0x3de010), then reads
// the target health once more. Purely diagnostic: the measurement for range, roll and damage.
void CBotEmpires::tickEmpiresSeismicTrack()
{
	if (m_seismic.trackStart <= 0.0f || gpGlobals == nullptr || engine == nullptr)
		return;
	const float now = gpGlobals->curtime;
	const int userId = m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1;
	const int team = getTeam();
	edict_t* target = m_seismic.trackTarget > 0 ? engine->PEntityOfEntIndex(m_seismic.trackTarget) : nullptr;
	if (m_seismic.trackResultAt > 0.0f)
	{
		if (now < m_seismic.trackResultAt)
			return;
		int health = 0;
		const bool alive = target != nullptr && !target->IsFree() &&
			readEmpiresEntityIntProperty(target, "m_iHealth", health);
		RCBOT_DIAG("[RCBOT2] seismic result userid=%d target=%d health=%d->%d%s\n", userId, m_seismic.trackTarget,
			m_seismic.trackHealth, alive ? health : 0, alive ? "" : " destroyed");
		m_seismic.trackResultAt = 0.0f;
		m_seismic.trackStart = 0.0f;
		m_seismic.trackTarget = 0;
		return;
	}
	if (m_seismic.trackProjectile == 0)
	{
		if (now > m_seismic.trackStart + 1.0f)
		{
			RCBOT_DIAG("[RCBOT2] seismic lost userid=%d reason=no-projectile\n", userId);
			m_seismic.trackStart = 0.0f;
			return;
		}
		const char* projName = SeismicProjectileName(team);
		const Vector eye = getEyePosition();
		for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
		{
			edict_t* e = INDEXENT(index);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
				std::strcmp(e->GetClassName(), projName) != 0)
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			if ((at - eye).Length() > 100.0f) // fresh spawn only, not an earlier grenade on the ground
				continue;
			m_seismic.trackProjectile = index;
			m_seismic.trackFirst = at;
			m_seismic.trackLast = at;
			m_seismic.trackLastSeen = now;
			break;
		}
		return;
	}
	edict_t* proj = engine->PEntityOfEntIndex(m_seismic.trackProjectile);
	const bool present = proj != nullptr && !proj->IsFree() && proj->GetClassName() != nullptr &&
		std::strcmp(proj->GetClassName(), SeismicProjectileName(team)) == 0;
	if (!present || now > m_seismic.trackStart + 12.0f)
	{
		const Vector d = m_seismic.trackLast - m_seismic.trackFirst;
		const Vector t = m_seismic.trackLast - m_seismic.trackTargetAt;
		RCBOT_DIAG("[RCBOT2] seismic detonated userid=%d at=(%.0f %.0f %.0f) travel2d=%.0f flight=%.1f "
			"to_land2d=%.0f dz=%.0f%s\n", userId, m_seismic.trackLast.x, m_seismic.trackLast.y,
			m_seismic.trackLast.z, std::sqrt(d.x * d.x + d.y * d.y), m_seismic.trackLastSeen - m_seismic.trackStart,
			std::sqrt(t.x * t.x + t.y * t.y), t.z, present ? " timeout" : "");
		m_seismic.trackProjectile = 0;
		m_seismic.trackResultAt = now + 0.5f;
		return;
	}
	m_seismic.trackLast = CBotGlobals::entityOrigin(proj);
	m_seismic.trackLastSeen = now;
}
