// Empires vehicles — Phase 3: cannon pivot, target selection, turret aiming & weapon fire.
#include "bot_empires_vehicle_internal.h"

using namespace EmpiresVehicleInternal;

void CBotEmpires::tickEmpiresVehicleCombatTarget(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int client = ctx.client;
	const int team = ctx.team;
	const int enemyTeam = ctx.enemyTeam;
	edict_t* const vehicle = ctx.vehicle;
	const Vector& origin = ctx.origin;
	const float heading = ctx.heading;
	const float speed = ctx.speed;
	const int chassis = ctx.chassis;
	const bool armed = ctx.armed;
	Vector& cannonEye = ctx.cannonEye;
	edict_t*& cannonEdict = ctx.cannonEdict;
	edict_t*& target = ctx.target;
	bool& targetIsVehicle = ctx.targetIsVehicle;
	Vector& targetAt = ctx.targetAt;

	// -------- cannon pivot (3.21a): every turret weapon converges on the cannon axis
	// (CEmpTank::GetWeaponVectors 0x69add0). Resolved once per tick and used for target sight,
	// the fight movement's fire line and the aim/fire line (NF heavy/medium/APC pivots sit
	// 130-151 above the hull origin; hull origin + 90 is the fallback).
	cannonEye = origin + Vector(0, 0, 90);
	cannonEdict = nullptr;
	if (armed && rcbot_empires_vehicle_cannon_eye.GetBool())
	{
		float cannonDz = 0.0f, cannonD2 = 0.0f;
		int turretIndex = -1, cannonIndex = -1;
		edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) &&
			turretIndex > 0 && turretIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(turretIndex) : nullptr;
		edict_t* cannon = turret != nullptr && readEmpiresEntityHandleProperty(turret, "m_hCannon", 0, cannonIndex) &&
			cannonIndex > 0 && cannonIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(cannonIndex) : nullptr;
		if (cannon == nullptr)
		{
			// No readable handle: the emp_tank_cannon nearest to the hull (cached per vehicle).
			edict_t* cached = v.cannonCacheVehicle == v.vehicleIndex && v.cannonCacheIndex > 0 ?
				engine->PEntityOfEntIndex(v.cannonCacheIndex) : nullptr;
			if (cached != nullptr && !cached->IsFree() && IsClass(cached, "emp_tank_cannon") &&
				(CBotGlobals::entityOrigin(cached) - origin).Length() < 250.0f)
				cannon = cached;
			else if (now >= v.cannonSearchAt)
			{
				v.cannonSearchAt = now + 2.0f;
				float best = 250.0f;
				for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (e == nullptr || e->IsFree() || !IsClass(e, "emp_tank_cannon"))
						continue;
					const float d = (CBotGlobals::entityOrigin(e) - origin).Length();
					if (d < best)
					{
						best = d;
						cannon = e;
					}
				}
				v.cannonCacheVehicle = v.vehicleIndex;
				v.cannonCacheIndex = cannon != nullptr ? engine->IndexOfEdict(cannon) : -1;
			}
			cannonIndex = cannon != nullptr ? engine->IndexOfEdict(cannon) : -1;
		}
		if (cannon != nullptr && !cannon->IsFree())
		{
			const Vector pivot = CBotGlobals::entityOrigin(cannon);
			cannonDz = pivot.z - origin.z;
			cannonD2 = Dist2D(pivot, origin);
			if ((pivot - origin).Length() < 250.0f)
			{
				cannonEye = pivot;
				cannonEdict = cannon;
			}
		}
		if (v.cannonEyeLogged != v.vehicleIndex)
		{
			v.cannonEyeLogged = v.vehicleIndex;
			RCBOT_DIAG("[RCBOT2] vehicle cannon-eye userid=%d veh=%d chassis=%d cannon_found=%d cannon=%d used=%d dz=%.1f d2=%.1f\n",
				userId, v.vehicleIndex, chassis, cannon != nullptr ? 1 : 0, cannonIndex, cannonEdict != nullptr ? 1 : 0,
				cannonDz, cannonD2);
		}
	}

	// -------- target choice
	bool pickedTargetThisTick = false;
	edict_t* pickedAimTarget = nullptr;
	Vector pickedAimPoint(0, 0, 0);
	bool pickedAimValid = false;
	if (now >= v.nextTargetPick)
	{
		pickedTargetThisTick = true;
		v.nextTargetPick = now + 0.5f;
		edict_t* best = nullptr;
		float bestScore = 1.0e9f;
		Vector bestAimPoint(0, 0, 0);
		bool bestAimValid = false;
		// Only what a driver could see (rainbowroad 11 vs 11: tanks shot for minutes at an
		// empty jeep and through cover, user: "shoot at enemies that are not there").
		// The current target stays while seen within the last 3 s.
		// Uses the shared CVehicleSightFilter + building OBB multi-point resolver so an occluded
		// EntityCenter behind a rock/prop/wreck still acquires an exposed building sector AND
		// passes that exact visible 3D point to fire-line checks and turret aim.
		const Vector eye = cannonEye;
		auto inSight = [&](edict_t* e, Vector& outAim, bool& outAimValid) -> bool {
			outAimValid = false;
			if (e != nullptr && engine->IndexOfEdict(e) == v.fireBlockedSkipTarget && now < v.fireBlockedSkipUntil)
				return false;
			if (ResolveVehicleTargetSightPoint(vehicle, eye, e, outAim))
			{
				outAimValid = true;
				return true;
			}
			if (e == v.target.get() && now - v.fightSight < 3.0f)
				return true;
			return false;
		};
		edict_t* bestEmpty = nullptr;
		float bestEmptyScore = 1500.0f; // empty enemy vehicles only close by, after everything else
		Vector bestEmptyAimPoint(0, 0, 0);
		bool bestEmptyAimValid = false;
		// Enemy vehicles: Bill Nye pushes them, armed vehicles shoot them.
		// Anti-APC priority #1 (5.27): enemy APCs (NF chassis=1, BE chassis=9) are mobile spawn points
		// and get top priority even when parked/empty, unless own CV is immediately threatened.
		bool bestIsApc = false;
		int bestApcChassis = -1;
		float bestApcDist = 0.0f;
		float bestApcAssetDist = 1.0e9f;
		// TODO 23: keep turret ammo state fresh before target/goal selection so vehicles without
		// armour-damaging ammo (MG-only APCs or empty cannons) never stall on enemy tanks/buildings.
		if (armed && (!v.weaponsKnown || now - v.weaponReadAt >= 0.5f || v.weaponReadAt > now))
		{
			v.weaponReadAt = now;
			int tIdx = -1;
			edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, tIdx) &&
				tIdx > 0 && tIdx < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(tIdx) : nullptr;
			ReadVehicleWeapons(this, turret, v);
		}
		// Long-range duel candidates: who hits us from afar, and who is merely in sight out there.
		const bool longRange = !v.billNye &&
			EmpiresTeamIntel::FairIntelEnabledForTeam(rcbot_empires_vehicle_long_range.GetInt(), team);
		const bool hitRecently = EmpiresVehicleAim::WasHitRecently(now, v.lastDamageAt);
		edict_t* farShooter = nullptr;
		float farShooterScore = 1.0e9f, farShooterDist = 0.0f, farShooterYawErr = 0.0f;
		Vector farShooterAim(0, 0, 0);
		bool farShooterAimValid = false;
		edict_t* farSeen = nullptr;
		float farSeenDist = EmpiresVehicleAim::kLongShotRange;
		Vector farSeenAim(0, 0, 0);
		bool farSeenAimValid = false;
		bool bestIsFar = false;
		int hOrderType = 0, hOrderTarget = 0;
		const bool hasHumanAttack = hasActiveHumanCommanderOrder(&hOrderType, &hOrderTarget) &&
			hOrderType == EmpiresPriority::kOrderAttackTarget && hOrderTarget > 0;
		const bool canDamageArmour = !rcbot_empires_vehicle_weapon_target_filter.GetBool() ||
			EmpiresVehicleAim::CanDamageArmour(v.weaponsKnown, v.weaponArmour, v.weaponHeavyLeft);
		if (v.billNye || (armed && canDamageArmour))
		{
			std::vector<Vector> combatAssets;
			Vector combatOwnCv(0, 0, 0);
			bool combatOwnCvKnown = false;
			const char* ownCvCls = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
			for (int a = gpGlobals->maxClients + 1; a < gpGlobals->maxEntities; ++a)
			{
				edict_t* ae = engine->PEntityOfEntIndex(a);
				if (ae == nullptr || ae->IsFree() || ae->GetClassName() == nullptr)
					continue;
				const char* aname = ae->GetClassName();
				if (!combatOwnCvKnown &&
					(std::strcmp(aname, ownCvCls) == 0 ||
					(IsClass(ae, "emp_vehicle") && EmpiresVehicleReadInt(this, ae, "m_iTeamNum", -1) == team &&
						IsCommanderChassis(EmpiresVehicleReadInt(this, ae, "m_iChassis", -1)))))
				{
					combatOwnCv = CBotGlobals::entityOrigin(ae);
					combatOwnCvKnown = true;
					combatAssets.push_back(combatOwnCv);
				}
				else if (std::strncmp(aname, "emp_building_", 13) == 0 &&
					(std::strstr(aname, "refinery") != nullptr || std::strstr(aname, "barracks") != nullptr ||
					 std::strstr(aname, "vehiclefactory") != nullptr || std::strstr(aname, "repairstation") != nullptr))
				{
					int bTeam = EmpiresVehicleReadInt(this, ae, "m_iTeamNum", -1);
					if (bTeam != 2 && bTeam != 3)
						bTeam = std::strncmp(aname, "emp_building_nf_", 16) == 0 ? 2 :
							(std::strncmp(aname, "emp_building_imp_", 17) == 0 ? 3 : -1);
					if (bTeam == team)
						combatAssets.push_back(CBotGlobals::entityOrigin(ae));
				}
			}
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				const bool enemyCommander = v.billNye &&
					IsClass(e, enemyTeam == 2 ? "emp_nf_commander" : "emp_imp_commander");
				if ((!enemyCommander && (!IsClass(e, "emp_vehicle") ||
					EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) != enemyTeam)) ||
					!EmpiresVehicleAlive(this, e))
					continue;
				const Vector at = CBotGlobals::entityOrigin(e);
				if (!GroundAt(at, at.z)) // already falling
					continue;
				const float dist = Dist2D(origin, at);
				const int eChassis = IsClass(e, "emp_vehicle") ? EmpiresVehicleReadInt(this, e, "m_iChassis", -1) : -1;
				const bool isEnemyCv = enemyCommander || IsCommanderChassis(eChassis);
				const bool isApc = !v.billNye && IsApcChassis(eChassis);
				float score = dist;
				float assetDist = 1.0e9f;
				Vector candAim(0, 0, 0);
				bool candAimValid = false;
				if (!v.billNye && !isEnemyCv)
				{
					// TODO 59: Check ALL passenger seats for any living occupant. Unmanned enemy
					// vehicles (incl. empty APCs) are ignored unless blocking or explicitly ordered.
					const bool hasOccupant = EmpiresVehicleHasLivingOccupant(this, e);
					const bool isOrdered = hasHumanAttack && i == hOrderTarget;
					// Enemy armour first, but only within cannon range (user: tanks first when in
					// range, then infantry).
					const bool farAway = !isOrdered && dist >= EmpiresVehicleAim::kArmourCloseFightRange;
					const bool knownShooter = v.returnFire.Active(i, now);
					if (farAway && (!hasOccupant || dist >= (hitRecently || knownShooter ?
						EmpiresVehicleAim::kReturnFireRange : EmpiresVehicleAim::kLongShotRange)))
						continue;
					if (!inSight(e, candAim, candAimValid))
						continue;
					if (farAway)
					{
						const float gunErr = hitRecently ? EmpiresVehicleGunYawError(e, at, origin) : 180.0f;
						float shooterScore = EmpiresVehicleAim::ShooterScore(dist, gunErr);
						if (shooterScore < 0.0f && knownShooter)
							shooterScore = 1.0e6f; // still him, unless another gun points at us now
						if (shooterScore >= 0.0f && shooterScore < farShooterScore)
						{
							farShooter = e;
							farShooterScore = shooterScore;
							farShooterDist = dist;
							farShooterYawErr = gunErr;
							farShooterAim = candAim;
							farShooterAimValid = candAimValid;
						}
						if (dist < farSeenDist)
						{
							farSeen = e;
							farSeenDist = dist;
							farSeenAim = candAim;
							farSeenAimValid = candAimValid;
						}
						continue;
					}
					if (!hasOccupant)
					{
						const bool blockingOwnProgress = (v.slowSince > 0.0f && dist < 520.0f) ||
							(v.stuckReverses > 0 && dist < 680.0f);
						bool blockingOwnEntrance = false;
						for (const Vector& asset : combatAssets)
						{
							if (Dist2D(asset, at) < 420.0f)
							{
								blockingOwnEntrance = true;
								break;
							}
						}
						bool blockingActiveRoute = false;
						if (dist < 600.0f && !v.route.empty() && v.routeIndex < v.route.size())
						{
							const std::size_t maxCheck = (std::min)(v.route.size(), v.routeIndex + 3u);
							for (std::size_t rk = v.routeIndex; rk < maxCheck; ++rk)
							{
								if (Dist2D(v.route[rk], at) < 220.0f)
								{
									blockingActiveRoute = true;
									break;
								}
							}
						}
						if (EmpiresVehicleAim::ShouldTargetUnmannedEnemyVehicle(
							false, false, isOrdered, blockingOwnProgress, blockingOwnEntrance, blockingActiveRoute) &&
							dist < bestEmptyScore)
						{
							bestEmptyScore = dist;
							bestEmpty = e;
							bestEmptyAimPoint = candAim;
							bestEmptyAimValid = candAimValid;
						}
						continue;
					}
					if (isApc)
					{
						for (const Vector& asset : combatAssets)
							assetDist = (std::min)(assetDist, Dist2D(asset, at));
						score -= 2500.0f;
						if (assetDist < 3000.0f)
							score -= 1000.0f;
					}
					else if (combatOwnCvKnown && Dist2D(combatOwnCv, at) < 1500.0f)
					{
						score -= 6000.0f; // immediate CV threat overrides APC priority (TODO 3.24)
					}
				}
				if (dist < (v.billNye ? 20000.0f : 4000.0f) && score < bestScore)
				{
					bestScore = score;
					best = e;
					bestAimPoint = candAim;
					bestAimValid = candAimValid;
					bestIsApc = isApc;
					bestApcChassis = eChassis;
					bestApcDist = dist;
					bestApcAssetDist = assetDist;
				}
			}
		}
		// Enemy infantry on the ground: shoot with anti-infantry MG (checking across ALL fire groups
		// so missile tanks in Group 1 still acquire infantry and switch to Group 2 MG, TODO 58),
		// cannon splash when no anti-infantry MG is carried (TODO 43), or run-over fallback.
		const bool allowCannonInf = armed && v.weaponsKnown && !v.weaponAntiInfMgLeft && v.weaponHeavyLeft;
		const bool hasAnyMg = !v.weaponsKnown || v.weaponMgLeft || v.weaponAnyMgLeft || v.weaponAntiInfMgLeft;
		const bool runOverAllowed = rcbot_empires_vehicle_runover.GetBool() && !v.commanderCV;
		if (best == nullptr && EmpiresVehicleAim::CanTargetInfantryFromVehicle(
			v.weaponsKnown, v.weaponMgLeft, v.weaponAnyMgLeft, v.weaponAntiInfMgLeft,
			v.weaponHeavyLeft, armed, v.billNye, runOverAllowed, v.commanderCV))
		{
			float maxInfRange = kVehicleMgInfantryRange;
			float maxInfDz = EmpiresVehicleAim::kVehicleInfantryMaxDeltaZRunOver;
			EmpiresVehicleAim::VehicleInfantryScanLimits(hasAnyMg, allowCannonInf, maxInfRange, maxInfDz);
			for (int i = 1; i <= gpGlobals->maxClients; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				IPlayerInfo* info = e != nullptr && !e->IsFree() && playerinfomanager != nullptr ?
					playerinfomanager->GetPlayerInfo(e) : nullptr;
				if (info == nullptr || info->IsDead() || info->IsObserver() || info->GetHealth() <= 0 ||
					EmpiresPlayerLifeStateDead(e) ||
					info->GetTeamIndex() != enemyTeam || EmpiresVehiclePlayerVehicle(this, e) >= 0)
					continue;
				bool seatedCommander = false; // a seated commander's position is the camera above the map
				if (CEmpiresMod::readCommanderFlag(e, seatedCommander) && seatedCommander)
					continue;
				const Vector at = CBotGlobals::entityOrigin(e);
				if (std::fabs(at.z - origin.z) > maxInfDz)
					continue;
				const float dist = Dist2D(origin, at);
				Vector candAim(0, 0, 0);
				bool candAimValid = false;
				if (dist >= maxInfRange || !inSight(e, candAim, candAimValid))
					continue;
				const float score = EmpiresVehicleAim::ScoreInfantryTargetForVehicle(
					dist, e == v.target.get(), info->GetHealth(), info->GetMaxHealth());
				if (score < bestScore)
				{
					bestScore = score;
					best = e;
					bestAimPoint = candAim;
					bestAimValid = candAimValid;
				}
			}
		}
		if (farShooter != nullptr && farShooterYawErr <= EmpiresVehicleAim::kShooterAimToleranceDeg)
		{
			if (now >= v.returnFire.hitLogAt)
			{
				v.returnFire.hitLogAt = now + 3.0f;
				RCBOT_DIAG("[RCBOT2] vehicle far-hit userid=%d shooter=%d dist=%.0f gun_err=%.1f near_target=%d reacts=%d\n",
					userId, engine->IndexOfEdict(farShooter), farShooterDist, farShooterYawErr,
					best != nullptr ? engine->IndexOfEdict(best) : -1, longRange && best == nullptr ? 1 : 0);
			}
			if (longRange)
				v.returnFire.NoteShooter(engine->IndexOfEdict(farShooter), now);
		}
		if (best == nullptr && longRange && farShooter != nullptr)
		{
			best = farShooter;
			bestScore = farShooterDist;
			bestAimPoint = farShooterAim;
			bestAimValid = farShooterAimValid;
			bestIsFar = true;
		}
		if (best == nullptr && bestEmpty != nullptr)
		{
			best = bestEmpty;
			bestScore = bestEmptyScore;
			bestAimPoint = bestEmptyAimPoint;
			bestAimValid = bestEmptyAimValid;
		}
		// Armed vehicles shell the enemy command vehicle, base buildings, and blocking/ordered enemy walls.
		if (best == nullptr && armed && canDamageArmour)
		{
			const char* cv = enemyTeam == 2 ? "emp_nf_commander" : "emp_imp_commander";
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
					continue;
				const char* name = e->GetClassName();
				const bool isCv = std::strcmp(name, cv) == 0;
				const bool isOrdered = hasHumanAttack && i == hOrderTarget;
				const bool isWall = std::strncmp(name, "emp_eng_wall", 12) == 0;
				// Commander-placed buildings use team-neutral classnames (emp_building_barracks, ...);
				// match all emp_building_* via m_iTeamNum with prefix fallback for map-placed ones.
				bool isBuilding = std::strncmp(name, "emp_building_", 13) == 0 &&
					std::strstr(name, "physbox") == nullptr && std::strstr(name, "panel") == nullptr;
				if (isBuilding || isWall)
				{
					int buildingTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
					if (buildingTeam != 2 && buildingTeam != 3)
						buildingTeam = std::strncmp(name, "emp_building_nf_", 16) == 0 ? 2 :
							(std::strncmp(name, "emp_building_imp_", 17) == 0 ? 3 : -1);
					const bool enemyStruct = buildingTeam == enemyTeam;
					if (isWall)
					{
						// Breach enemy walls if explicitly ordered OR blocking nearby (< 650 HU while slowed).
						const float wallDist = Dist2D(origin, CBotGlobals::entityOrigin(e));
						isBuilding = enemyStruct && (isOrdered || (v.slowSince > 0.0f && wallDist < 650.0f));
					}
					else
					{
						isBuilding = enemyStruct;
					}
				}
				if (!isCv && !isBuilding)
					continue;
				if (isBuilding && EmpiresVehicleReadInt(this, e, "m_iHealth", 1) <= 0)
					continue;
				int turretLvl = 1;
				if (isBuilding && (EmpiresThreatMap::IsEmpiresMgTurretClass(name) || EmpiresThreatMap::IsEmpiresMlTurretClass(name)))
				{
					IServerEntity* se = e->GetIServerEntity();
					const char* mdl = se != nullptr ? STRING(se->GetModelName()) : nullptr;
					turretLvl = EmpiresThreatMap::TurretLevelFromModel(mdl);
				}
				const bool isTeamThreatTurret = isBuilding && EmpiresThreatMap::IsEmpiresMgTurretClass(name) &&
					EmpiresIsTeamTurretThreat(team, i);
				const float score = Dist2D(origin, CBotGlobals::entityOrigin(e)) +
					EmpiresVehicleAim::BuildingTargetScoreOffset(name, turretLvl, isOrdered, isCv, isTeamThreatTurret);
				// Last resort only (vehicles and infantry come first, user 20.11.), and only what the
				// driver can see: no shelling through hills and other buildings.
				Vector candAim(0, 0, 0);
				bool candAimValid = false;
				if ((isOrdered || score < 4000.0f) && score < bestScore && inSight(e, candAim, candAimValid))
				{
					bestScore = score;
					best = e;
					bestAimPoint = candAim;
					bestAimValid = candAimValid;
				}
			}
		}
		// Nothing else to shoot at: the turret engages what is in sight farther out.
		if (best == nullptr && longRange && farSeen != nullptr && v.weaponsKnown &&
			v.weaponHeavyTotal >= EmpiresVehicleAim::kLongShotMinHeavyRounds)
		{
			best = farSeen;
			bestScore = farSeenDist;
			bestAimPoint = farSeenAim;
			bestAimValid = farSeenAimValid;
			bestIsFar = true;
		}
		v.returnFire.longShot = bestIsFar;
		if (best != v.target.get())
		{
			if (best != nullptr && bestIsApc)
				RCBOT_DIAG("[RCBOT2] anti-apc-priority who=vehicle userid=%d apc=%d chassis=%d dist=%.0f asset_dist=%.0f\n",
					userId, engine->IndexOfEdict(best), bestApcChassis, bestApcDist, bestApcAssetDist);
			v.aimSince = now;
			v.contactSince = 0.0f;
			v.ramming = false;
		}
		v.target = best;
		pickedAimTarget = best;
		pickedAimPoint = bestAimPoint;
		pickedAimValid = bestAimValid;

		// Strategic goal when no target is in sight (TODO 3.24):
		// 1) Defend own base/CV from enemy vehicles within 3000 HU
		// 2) Support contested/enemy front flags on flag maps
		// 3) Hit closer enemy forward buildings (refineries/barracks/VF/radar)
		// 4) Fall back to the enemy command vehicle.
		v.goalValid = false;
		int goalKind = -1;
		Vector ownCvOrigin(0, 0, 0), enemyCvOrigin(0, 0, 0);
		bool ownCvKnown = false, enemyCvKnown = false;
		const char* ownCvClass = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
		const char* enemyCvClass = enemyTeam == 2 ? "emp_nf_commander" : "emp_imp_commander";
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			if (!enemyCvKnown &&
				((IsClass(e, "emp_vehicle") && EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) == enemyTeam &&
					IsCommanderChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1))) ||
				IsClass(e, enemyCvClass)))
			{
				enemyCvOrigin = CBotGlobals::entityOrigin(e);
				enemyCvKnown = true;
			}
			else if (!ownCvKnown &&
				((IsClass(e, "emp_vehicle") && EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) == team &&
					IsCommanderChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1))) ||
				IsClass(e, ownCvClass)))
			{
				ownCvOrigin = CBotGlobals::entityOrigin(e);
				ownCvKnown = true;
			}
		}
		// 3.20 part B: with fair intel the tank drives to where the team knows the enemy CV
		// (live sight, last sighting, else the initial enemy base), not to its live position.
		const bool fairIntel = EmpiresFairIntelEnabled(team);
		if (fairIntel && enemyCvKnown)
		{
			Vector known;
			bool live = false;
			if (EmpiresTeamIntelEnemyBase(team, known, live))
				enemyCvOrigin = known;
		}
		const float enemyCvDist = enemyCvKnown ? Dist2D(origin, enemyCvOrigin) : 1.0e9f;
		if (!v.commanderCV && !v.billNye)
		{
			// Tank role in the game flow (user 20.11.): defend, hunt spotted armour, capture/support
			// the front, push forward economy only when the front holds, CV last.
			auto worldClear = [&](const Vector& from, const Vector& to) {
				trace_t hit;
				Ray_t ray;
				ray.Init(from, to);
				CTraceFilterWorldOnly worldOnly;
				enginetrace->TraceRay(ray, MASK_SHOT | CONTENTS_GRATE, &worldOnly, &hit);
				return hit.fraction > 0.97f;
			};
			std::vector<Vector> ownAssets;
			Vector ownSideOrigin = ownCvOrigin;
			bool ownSideKnown = ownCvKnown;
			if (ownCvKnown)
				ownAssets.push_back(ownCvOrigin);
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
					std::strncmp(e->GetClassName(), "emp_building_", 13) != 0 ||
					(std::strstr(e->GetClassName(), "refinery") == nullptr &&
					 std::strstr(e->GetClassName(), "barracks") == nullptr &&
					 std::strstr(e->GetClassName(), "vehiclefactory") == nullptr))
					continue;
				int buildingTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
				if (buildingTeam != 2 && buildingTeam != 3)
					buildingTeam = std::strncmp(e->GetClassName(), "emp_building_nf_", 16) == 0 ? 2 :
						(std::strncmp(e->GetClassName(), "emp_building_imp_", 17) == 0 ? 3 : -1);
				if (buildingTeam == team)
				{
					const Vector bOrigin = CBotGlobals::entityOrigin(e);
					ownAssets.push_back(bOrigin);
					if (!ownSideKnown &&
						(std::strstr(e->GetClassName(), "vehiclefactory") != nullptr ||
						 std::strstr(e->GetClassName(), "barracks") != nullptr))
					{
						ownSideOrigin = bOrigin;
						ownSideKnown = true;
					}
				}
			}
			// 1. Defend: enemy armour within 3000 of the own CV or an own refinery/barracks/VF.
			// 2. Hunt: enemy armour within 6000 that this tank or a living teammate sees.
			// Enemy APCs (5.27) receive top priority even when parked/unmanned.
			float bestDefend = 1.0e9f, bestHunt = 1.0e9f;
			Vector defendAt(0, 0, 0), huntAt(0, 0, 0);
			int defendApcEnt = -1, huntApcEnt = -1;
			int defendApcChassis = -1, huntApcChassis = -1;
			float defendApcDist = 0.0f, huntApcDist = 0.0f;
			float defendApcAssetDist = 1.0e9f, huntApcAssetDist = 1.0e9f;
			for (int i = gpGlobals->maxClients + 1; armed && canDamageArmour && i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				const int eChassis = IsClass(e, "emp_vehicle") ? EmpiresVehicleReadInt(this, e, "m_iChassis", -1) : -1;
				if (!IsClass(e, "emp_vehicle") || EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) != enemyTeam ||
					!EmpiresVehicleAlive(this, e) || IsCommanderChassis(eChassis))
					continue;
				const bool isApc = IsApcChassis(eChassis);
				if (!EmpiresVehicleHasLivingOccupant(this, e))
					continue; // TODO 59: unmanned enemy vehicles (incl. empty APCs) are not active threats
				Vector at = CBotGlobals::entityOrigin(e);
				if (fairIntel && !EmpiresTeamIntelKnownPos(team, e, at))
					continue; // 3.20 part B: armour nobody on the team has seen (20 s memory)
				const float d = Dist2D(origin, at);
				float minAssetDist = 1.0e9f;
				for (const Vector& asset : ownAssets)
					minAssetDist = (std::min)(minAssetDist, Dist2D(asset, at));
				const bool nearAsset = minAssetDist < (isApc ? 3500.0f : 3000.0f);
				const bool immediateCvThreat = !isApc && ownCvKnown && Dist2D(ownCvOrigin, at) < 1500.0f;
				const float defendScore = d - (immediateCvThreat ? 6000.0f : (isApc ? 3000.0f : 0.0f));
				const float huntScore = d - (isApc ? 3000.0f : 0.0f);
				const bool canDefend = nearAsset && defendScore < bestDefend;
				const bool canHunt = d < (isApc ? 7000.0f : 6000.0f) && huntScore < bestHunt;
				if (!canDefend && !canHunt)
					continue;
				bool spotted = fairIntel; // on the team board = spotted by a teammate, radar, camera or game spotting
				if (!fairIntel && (canHunt || isApc))
				{
					const Vector centre = EntityCenter(e);
					spotted = d < 4000.0f && worldClear(origin + Vector(0, 0, 90), centre);
					for (int p = 1; p <= gpGlobals->maxClients && !spotted; ++p)
					{
						edict_t* mate = engine->PEntityOfEntIndex(p);
						if (mate == nullptr || mate->IsFree() || mate == m_pEdict || CClassInterface::getTeam(mate) != team ||
							!CBotGlobals::entityIsAlive(mate))
							continue;
						const Vector eye = CBotGlobals::entityOrigin(mate) + Vector(0, 0, 64);
						spotted = (eye - centre).Length() < 3500.0f && worldClear(eye, centre);
					}
				}
				if (canDefend && (!isApc || spotted))
				{
					bestDefend = defendScore;
					defendAt = at;
					defendApcEnt = isApc ? i : -1;
					defendApcChassis = eChassis;
					defendApcDist = d;
					defendApcAssetDist = minAssetDist;
				}
				if (canHunt && spotted)
				{
					bestHunt = huntScore;
					huntAt = at;
					huntApcEnt = isApc ? i : -1;
					huntApcChassis = eChassis;
					huntApcDist = d;
					huntApcAssetDist = minAssetDist;
				}
			}
			const bool spawnApc = IsApcChassis(chassis) && !EmpiresLawlietIsCrew(team, client);
			// Spawn APC park/staging spot: >= 800 from own buildings and >= 400 from other own
			// vehicles. Crossroads A/B 20261126-102206 / 220248: the staging point (2149 -375) sat on
			// the middle crossing 600 from the own forward refinery; stuck APCs were abandoned there
			// and own defenders wedged themselves in them (two APCs side by side formed a pocket).
			std::vector<Vector> ownParkBlockers;
			std::vector<Vector> ownParkVehicles;
			bool ownParkScanned = false;
			auto ensureOwnParkScan = [&]() {
				if (ownParkScanned)
					return;
				ownParkScanned = true;
				for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
						continue;
					const char* name = e->GetClassName();
					if (std::strcmp(name, "emp_vehicle") == 0)
					{
						if (i != v.vehicleIndex && EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) == team &&
							EmpiresVehicleAlive(this, e))
							ownParkVehicles.push_back(CBotGlobals::entityOrigin(e));
						continue;
					}
					if (std::strncmp(name, "emp_building_", 13) != 0 || std::strstr(name, "physbox") != nullptr ||
						std::strstr(name, "panel") != nullptr)
						continue;
					int buildingTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
					if (buildingTeam != 2 && buildingTeam != 3)
						buildingTeam = std::strncmp(name, "emp_building_nf_", 16) == 0 ? 2 :
							(std::strncmp(name, "emp_building_imp_", 17) == 0 ? 3 : -1);
					if (buildingTeam == team)
						ownParkBlockers.push_back(CBotGlobals::entityOrigin(e));
				}
			};
			auto hasFriendlySiegeNearEnemyCv = [&]() -> bool {
				if (!ownCvKnown || !enemyCvKnown)
					return false;
				ensureOwnParkScan();
				for (const Vector& at : ownParkBlockers)
					if (Dist2D(at, enemyCvOrigin) < 4500.0f)
						return true;
				for (const Vector& at : ownParkVehicles)
					if (Dist2D(at, enemyCvOrigin) < 4500.0f)
						return true;
				return false;
			};
			auto projectToMeshTerrain = [&](const Vector& probe, float meshRadius, Vector& outMesh, float verticalSpan = 900.0f) -> bool {
				if (RCBotNavMesh::ClosestPointOnMesh(probe, meshRadius, outMesh))
					return true;
				if (enginetrace == nullptr)
					return false;
				CTraceFilterWorldOnly worldOnly;
				trace_t tr;
				Ray_t ray;
				ray.Init(Vector(probe.x, probe.y, probe.z + verticalSpan),
					Vector(probe.x, probe.y, probe.z - verticalSpan));
				enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &worldOnly, &tr);
				if (tr.startsolid || tr.fraction >= 1.0f)
					return false;
				return RCBotNavMesh::ClosestPointOnMesh(tr.endpos, meshRadius, outMesh);
			};
			auto apcSpotClearOfOwn = [&](const Vector& spot) {
				ensureOwnParkScan();
				for (const Vector& at : ownParkBlockers)
					if (Dist2D(at, spot) < 800.0f)
						return false;
				for (const Vector& at : ownParkVehicles)
					if (Dist2D(at, spot) < 400.0f)
						return false;
				if (ownCvKnown && enemyCvKnown &&
					EmpiresVehicleAim::ApcSpotTooCloseToEnemyBase2D(
						ownCvOrigin.x, ownCvOrigin.y, enemyCvOrigin.x, enemyCvOrigin.y,
						spot.x, spot.y, hasFriendlySiegeNearEnemyCv()))
					return false;
				return !WaitSpotTaken(team, v.vehicleIndex, spot, now);
			};
			int rejOwnPark = 0;
			if (!spawnApc && armed && canDamageArmour && bestDefend < 1.0e9f)
			{
				v.goal = defendAt;
				v.goalValid = true;
				goalKind = 0;
				if (defendApcEnt > 0)
					RCBOT_DIAG("[RCBOT2] anti-apc-priority who=vehicle-goal userid=%d apc=%d chassis=%d dist=%.0f asset_dist=%.0f\n",
						userId, defendApcEnt, defendApcChassis, defendApcDist, defendApcAssetDist);
			}
			else if (!spawnApc && armed && canDamageArmour && bestHunt < 1.0e9f)
			{
				v.goal = huntAt;
				v.goalValid = true;
				goalKind = 1;
				if (huntApcEnt > 0)
					RCBOT_DIAG("[RCBOT2] anti-apc-priority who=vehicle-goal userid=%d apc=%d chassis=%d dist=%.0f asset_dist=%.0f\n",
						userId, huntApcEnt, huntApcChassis, huntApcDist, huntApcAssetDist);
			}
			// 3. Front: a contested flag (own one under attack, or one we can take).
			// On vehicle-reachable flags where foot infantry cannot satisfy playersRequired
			// (e.g. emp_vehicletraining_2013), up to a bounded capturer quota drive inside the
			// capture brush while extra tanks hold the outer overwatch arc; unreachable flags
			// (emp_coast bunker, emp_palmbay boats, emp_slaughtered towers) fall back to 1200 HU.
			const CBotMod* pMod = CBotGlobals::getCurrentMod();
			if (!v.goalValid && pMod != nullptr && pMod->getBotType() == BOTTYPE_EMPIRES)
			{
				const std::uint64_t frontNavEpoch = RCBotNavMesh::VehicleNavWorldEpoch();
				const unsigned frontBlockGen = RCBotNavMesh::BlockGeneration();
				for (int frontTry = 0; frontTry < 3 && !v.goalValid; ++frontTry)
				{
				bool found = false;
				bool supportBudgetDenied = false;
				float bestFront = 1.0e9f;
				Vector front(0, 0, 0);
				const CEmpiresMod::CapturePointObservation* chosenCapPt = nullptr;
				bool chosenCappable = false;
				bool chosenAttacked = false;
				bool chosenInside = false;
				const Vector seatWorldScan = VehicleDriverWorldSeatPos(m_pEdict, origin);
				for (const CEmpiresMod::CapturePointObservation& pt :
					static_cast<const CEmpiresMod*>(pMod)->getCapturePoints())
				{
					if (!pt.originKnown)
						continue;
					const bool ownPoint = pt.teamOwnerKnown && pt.teamOwner == team;
					const bool attacked = ownPoint && (team == 2 ?
						(!pt.beOccupantUserIds.empty() || (pt.beStatusKnown && pt.beStatus == 3)) :
						(!pt.nfOccupantUserIds.empty() || (pt.nfStatusKnown && pt.nfStatus == 3)));
					const bool cappable = !ownPoint && (team == 2 ?
						(!pt.nfCappableKnown || pt.nfCappable != 0) :
						(!pt.beCappableKnown || pt.beCappable != 0));
					if (!attacked && !cappable)
						continue;
					// If our driver is already inside this uncaptured/contested flag's brush,
					// always stick to it so CombatTarget and DriveGoal stay in lockstep.
					const bool insideThis = rcbot_empires_vehicle_flag_capture.GetBool() &&
						pt.entityIndex > 0 && Dist2D(origin, pt.origin) <= 1400.0f &&
						IsPointInsideCapPointBrush(engine->PEntityOfEntIndex(pt.entityIndex), pt, seatWorldScan, 0.0f);
					if (!insideThis)
					{
						if (EmpiresVehicleGateWall::IsEpochScopedSkipActive(
								now, v.skipFrontUntil, v.skipFrontEpochScoped,
								v.skipFrontNavEpoch, v.skipFrontBlockGen, frontNavEpoch, frontBlockGen) &&
							Dist2D(pt.origin, v.skippedFront) < 50.0f)
							continue;
						if (pt.entityIndex > 0 &&
							(EmpiresTeamDirectorIsFlagNoPath(team, pt.entityIndex, frontBlockGen) ||
							 g_vehicleUnreachableGoals.IsFlagBlocked(
								team, pt.entityIndex, frontNavEpoch, frontBlockGen, now, v.vehicleIndex)))
							continue;
					}
					// The front nearest to the own side first (own CV, else own VF/barracks, else this tank).
					// An own flag under attack comes first only while this tank can still get there in time
					// and is needed (run 20261227-203928: all tanks turned around for a flag 27,000 HU away).
					const float selfDist = Dist2D(origin, pt.origin);
					const bool worthDefending = attacked && EmpiresVehicleFlagCap::IsFlagDefenceWorthwhile(selfDist,
						g_flagCapRegistry.CountCloserClaims(team, pt.entityIndex, v.vehicleIndex, selfDist, now),
						v.goalKind == 2 && v.flagCap.flagEnt == pt.entityIndex);
					const float d = EmpiresVehicleFlagCap::FrontScore(
						Dist2D(ownSideKnown ? ownSideOrigin : origin, pt.origin), attacked, worthDefending);
					if ((insideThis && !chosenInside) || (insideThis == chosenInside && d < bestFront))
					{
						bestFront = d;
						front = pt.origin;
						chosenCapPt = &pt;
						chosenCappable = cappable;
						chosenAttacked = attacked;
						chosenInside = insideThis;
						found = true;
					}
				}
				// 8.4: no contested flag (emp_crossroads has none): the spawn APC takes the enemy
				// building nearest to the own side (else the enemy CV) as its front and parks out of
				// its sight instead of pushing into it (runs 20261124-2244*: 0x front, APCs on push/cv).
				bool enemyAnchor = false;
				if (!found && spawnApc && rcbot_empires_apc_cover_park.GetBool())
				{
					const Vector side = ownCvKnown ? ownCvOrigin : origin;
					float bestAnchor = 1.0e9f;
					for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
					{
						edict_t* e = engine->PEntityOfEntIndex(i);
						if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
							continue;
						const char* name = e->GetClassName();
						if (std::strncmp(name, "emp_building_", 13) != 0 || std::strstr(name, "physbox") != nullptr ||
							std::strstr(name, "panel") != nullptr)
							continue;
						if (std::strstr(name, "refinery") == nullptr && std::strstr(name, "barracks") == nullptr &&
							std::strstr(name, "vehiclefactory") == nullptr && std::strstr(name, "radar") == nullptr &&
							std::strstr(name, "turret") == nullptr)
							continue;
						int buildingTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
						if (buildingTeam != 2 && buildingTeam != 3)
							buildingTeam = std::strncmp(name, "emp_building_nf_", 16) == 0 ? 2 :
								(std::strncmp(name, "emp_building_imp_", 17) == 0 ? 3 : -1);
						if (buildingTeam != enemyTeam || EmpiresVehicleReadInt(this, e, "m_iHealth", 1) <= 0)
							continue;
						Vector at = CBotGlobals::entityOrigin(e);
						if (fairIntel && !EmpiresTeamIntelKnownPos(team, e, at))
							continue;
						if (now < v.skipFrontUntil && Dist2D(at, v.skippedFront) < 50)
							continue;
						const float d = Dist2D(side, at);
						if (d < bestAnchor)
						{
							bestAnchor = d;
							front = at;
						}
					}
					if (bestAnchor < 1.0e9f)
						found = true;
					else if (enemyCvKnown && !(now < v.skipFrontUntil && Dist2D(enemyCvOrigin, v.skippedFront) < 50))
					{
						front = enemyCvOrigin;
						found = true;
					}
					enemyAnchor = found;
					// Playtest 06.12. (162152): never let a lone Spawn APC anchor inside the enemy main
					// base when no forward enemy building has been spotted yet.
					if (enemyAnchor && ownCvKnown && enemyCvKnown)
					{
						float cx = front.x, cy = front.y;
						if (EmpiresVehicleAim::ClampApcEnemyAnchor2D(
								ownCvOrigin.x, ownCvOrigin.y, enemyCvOrigin.x, enemyCvOrigin.y,
								front.x, front.y, hasFriendlySiegeNearEnemyCv(), cx, cy))
						{
							if (EmpiresVehicleAim::ShouldLogApcAnchorClamp(
									v.hasClampedAnchor, v.lastClampedAnchor.x, v.lastClampedAnchor.y,
									cx, cy, now, v.lastClampedAnchorLogAt))
							{
								RCBOT_DIAG("[RCBOT2] apc-cover-park clamp-enemy-base userid=%d raw=(%.0f %.0f) clamped=(%.0f %.0f)\n",
									userId, front.x, front.y, cx, cy);
								v.lastClampedAnchor = Vector(cx, cy, front.z);
								v.hasClampedAnchor = true;
								v.lastClampedAnchorLogAt = now;
							}
							front.x = cx;
							front.y = cy;
							// Re-project clamped 2D midfield anchor onto actual terrain/navmesh Z so
							// hilly maps (emp_coast, emp_canyon) do not keep the shore CV Z 500 HU underground.
							const float midZ = (ownCvOrigin.z + enemyCvOrigin.z) * 0.5f;
							const float spanZ = (std::max)(1500.0f, std::fabs(ownCvOrigin.z - enemyCvOrigin.z) + 900.0f);
							Vector snappedFront;
							if (projectToMeshTerrain(Vector(cx, cy, midZ), 800.0f, snappedFront, spanZ))
								front.z = snappedFront.z;
							else if (enginetrace != nullptr)
							{
								CTraceFilterWorldOnly worldOnly;
								trace_t tr;
								Ray_t ray;
								ray.Init(Vector(cx, cy, (std::max)(ownCvOrigin.z, enemyCvOrigin.z) + 1500.0f),
									Vector(cx, cy, (std::min)(ownCvOrigin.z, enemyCvOrigin.z) - 1500.0f));
								enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &worldOnly, &tr);
								if (!tr.startsolid && tr.fraction < 1.0f)
									front.z = tr.endpos.z;
							}
						}
					}
				}
				if (found)
				{
					bool handledByFlagCap = false;
					if (!enemyAnchor && chosenCapPt != nullptr && chosenCapPt->entityIndex > 0)
					{
						const bool flagCapCvar = rcbot_empires_vehicle_flag_capture.GetBool();
						edict_t* capEdict = engine->PEntityOfEntIndex(chosenCapPt->entityIndex);
						const Vector seatWorld = VehicleDriverWorldSeatPos(m_pEdict, origin);
						const bool driverInside = IsPointInsideCapPointBrush(capEdict, *chosenCapPt, seatWorld, 0.0f);
						if (v.flagCap.flagEnt != chosenCapPt->entityIndex)
							v.flagCap.ResetForFlag(chosenCapPt->entityIndex, now);

						// Case A: Already inside the capture trigger (drove in or pushed onto the flag by a human).
						// Hold position inside the brush until the flag is captured/cleared instead of running back
						// to the 1200 HU outer circle.
						if (EmpiresVehicleFlagCap::ShouldHoldCurrentPositionInsideFlag(
							flagCapCvar, driverInside, chosenCappable, chosenAttacked,
							v.commanderCV, v.billNye, v.retreating))
						{
							const Vector latched(v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ);
							if (!v.flagCap.holdingInsideBrush || Dist2D(origin, latched) >= 160.0f)
							{
								v.flagCap.spotX = origin.x;
								v.flagCap.spotY = origin.y;
								v.flagCap.spotZ = origin.z;
							}
							v.flagCap.activeInZoneGoal = true;
							v.flagCap.holdingInsideBrush = true;
							v.flagCap.bestDist = 0.0f;
							v.flagCap.progressAt = now;
							g_flagCapRegistry.Claim(team, chosenCapPt->entityIndex, v.vehicleIndex,
								v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ, 0.0f, true, spawnApc, now);
							ReleaseWaitSpot(v.vehicleIndex);
							v.goal = Vector(v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ);
							v.goalValid = true;
							goalKind = 2;
							handledByFlagCap = true;
							if (v.flagCap.loggedFlagEnt != chosenCapPt->entityIndex || !v.flagCap.loggedHolding)
							{
								v.flagCap.loggedFlagEnt = chosenCapPt->entityIndex;
								v.flagCap.loggedHolding = true;
								RCBOT_DIAG("[RCBOT2] vehicle flag-cap userid=%d veh=%d flag=%d role=hold-inside spot=(%.0f %.0f %.0f) cappable=%d attacked=%d\n",
									userId, v.vehicleIndex, chosenCapPt->entityIndex,
									v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ,
									chosenCappable ? 1 : 0, chosenAttacked ? 1 : 0);
							}
						}
						else if (flagCapCvar)
						{
							v.flagCap.holdingInsideBrush = false;
							int teamPlayers = 0;
							int friendlyFootNear = 0;
							for (int pi = 1; pi <= gpGlobals->maxClients; ++pi)
							{
								edict_t* pe = engine->PEntityOfEntIndex(pi);
								IPlayerInfo* pinfo = pe != nullptr && !pe->IsFree() && playerinfomanager != nullptr ?
									playerinfomanager->GetPlayerInfo(pe) : nullptr;
								if (pinfo == nullptr || !pinfo->IsConnected() || pinfo->GetTeamIndex() != team)
									continue;
								++teamPlayers;
								if (pinfo->IsDead() || pinfo->IsObserver() || pinfo->GetHealth() <= 0 ||
									EmpiresPlayerLifeStateDead(pe) || EmpiresVehiclePlayerVehicle(this, pe) >= 0)
									continue;
								bool seatedCmd = false;
								if (CEmpiresMod::readCommanderFlag(pe, seatedCmd) && seatedCmd)
									continue;
								const Vector ppos = pinfo->GetAbsOrigin();
								if (Dist2D(ppos, front) <= EmpiresVehicleFlagCap::kFootCapturerNearRadiusHU &&
									std::fabs(ppos.z - front.z) <= EmpiresVehicleFlagCap::kFootCapturerMaxDzHU)
									++friendlyFootNear;
							}
							const bool arenaMode = DetectEmpiresVehicleMapMode(this, team) ==
								EmpiresTeamEconomy::VehicleMapMode::COMMANDERLESS_VEHICLE_ARENA;
							const int rawReq = team == EMP_TEAM_NF ? chosenCapPt->nfPlayersRequired : chosenCapPt->bePlayersRequired;
							const bool reqKnown = team == EMP_TEAM_NF ? chosenCapPt->nfPlayersRequiredKnown : chosenCapPt->bePlayersRequiredKnown;
							const int effReq = EmpiresVehicleFlagCap::EffectivePlayersRequired(rawReq, reqKnown, teamPlayers);
							const float sizeX = chosenCapPt->captureBoundsKnown ?
								(chosenCapPt->captureMaxs.x - chosenCapPt->captureMins.x) : 500.0f;
							const float sizeY = chosenCapPt->captureBoundsKnown ?
								(chosenCapPt->captureMaxs.y - chosenCapPt->captureMins.y) : 500.0f;
							const int desiredVeh = EmpiresVehicleFlagCap::ComputeDesiredVehicleCapturers(
								flagCapCvar, chosenCappable, chosenAttacked, arenaMode,
								effReq, friendlyFootNear, sizeX, sizeY);

							// Local progress watch while approaching an in-zone capture spot.
							if (v.flagCap.activeInZoneGoal)
							{
								const Vector curSpot(v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ);
								const int stallStage = v.flagCap.TickProgress(now, Dist2D(origin, curSpot), false);
								if (stallStage > 0)
								{
									g_flagCapRegistry.Release(v.vehicleIndex);
									RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-flag-cap stage=%d reason=%s userid=%d veh=%d flag=%d\n",
										stallStage, stallStage == 1 ? "no-progress" : "fallback-overwatch",
										userId, v.vehicleIndex, chosenCapPt->entityIndex);
								}
							}

							const std::uint64_t navEpoch = RCBotNavMesh::VehicleNavWorldEpoch();
							const float distToFlag = Dist2D(origin, front);
							EmpiresVehicleFlagCap::CapSpotRejects capRej;
							if (desiredVeh > 0 &&
								EmpiresVehicleFlagCap::IsVehicleEligibleToInitiateCapture(
									flagCapCvar, v.commanderCV, v.billNye, spawnApc, arenaMode, v.retreating) &&
								now >= v.flagCap.overwatchFallbackUntil &&
								!g_flagCapRegistry.IsFlagCachedUnreachable(team, chosenCapPt->entityIndex, now, navEpoch, v.vehicleIndex) &&
								g_flagCapRegistry.CanClaimOrKeepSlot(
									team, chosenCapPt->entityIndex, v.vehicleIndex, distToFlag,
									false, spawnApc, desiredVeh, now))
							{
								const float minSpacing = EmpiresVehicleFlagCap::MinCapSpotSpacing(v.width);
								const float inset = EmpiresVehicleFlagCap::ComputeBrushSeatInset(sizeX, sizeY);
								bool haveCapSpot = false;
								Vector capSpot(v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ);
								if (v.flagCap.activeInZoneGoal &&
									!v.flagCap.IsSpotMarkedBad(capSpot.x, capSpot.y) &&
									IsPointInsideCapPointBrush(capEdict, *chosenCapPt, capSpot + Vector(0.0f, 0.0f, 44.0f), inset * 0.45f) &&
									g_flagCapRegistry.IsSpotSpacingClear(team, chosenCapPt->entityIndex, v.vehicleIndex, capSpot.x, capSpot.y, now, minSpacing))
								{
									haveCapSpot = true;
								}
								if (!haveCapSpot)
								{
									const float bMinX = chosenCapPt->captureBoundsKnown ? chosenCapPt->captureMins.x : (front.x - 240.0f);
									const float bMaxX = chosenCapPt->captureBoundsKnown ? chosenCapPt->captureMaxs.x : (front.x + 240.0f);
									const float bMinY = chosenCapPt->captureBoundsKnown ? chosenCapPt->captureMins.y : (front.y - 240.0f);
									const float bMaxY = chosenCapPt->captureBoundsKnown ? chosenCapPt->captureMaxs.y : (front.y + 240.0f);
									const Vector fromBase = (ownSideKnown ? ownSideOrigin : origin) - front;
									const float approachYaw = (fromBase.x * fromBase.x + fromBase.y * fromBase.y) > 1.0f ?
										RAD2DEG(std::atan2(fromBase.y, fromBase.x)) : 0.0f;
									float candXY[EmpiresVehicleFlagCap::kMaxCapSpotCandidates][2];
									const int candCount = EmpiresVehicleFlagCap::BuildInZoneCandidatePoints2D(
										bMinX, bMinY, bMaxX, bMaxY, approachYaw, desiredVeh, candXY,
										EmpiresVehicleFlagCap::kMaxCapSpotCandidates);
									const float baseZ = chosenCapPt->groundApproachKnown ? chosenCapPt->groundApproachOrigin.z :
										(chosenCapPt->captureBoundsKnown ? chosenCapPt->captureMins.z : front.z);
									bool ranRouteProbe = false;
									bool budgetDenied = false;
									int geomCandidates = 0;
									for (int ci = 0; ci < candCount && !haveCapSpot; ++ci)
									{
										if (v.flagCap.IsSpotMarkedBad(candXY[ci][0], candXY[ci][1]))
										{
											++capRej.bad;
											continue;
										}
										if (!g_flagCapRegistry.IsSpotSpacingClear(
											team, chosenCapPt->entityIndex, v.vehicleIndex, candXY[ci][0], candXY[ci][1], now, minSpacing))
										{
											++capRej.spacing;
											continue;
										}
										Vector mesh;
										if (!projectToMeshTerrain(Vector(candXY[ci][0], candXY[ci][1], baseZ), 180.0f, mesh))
										{
											++capRej.mesh;
											continue;
										}
										if (!IsPointInsideCapPointBrush(capEdict, *chosenCapPt, mesh + Vector(0.0f, 0.0f, 44.0f), inset * 0.50f))
										{
											++capRej.brush;
											continue;
										}
										if (!VehicleCapSpotFree(mesh, v.width, v.clearanceHeight, v.waterDepth, vehicle))
										{
											++capRej.occupied;
											continue;
										}
										++geomCandidates;
										if (!EmpiresHeavyBudgetCanStart(distToFlag <= 1200.0f, distToFlag))
										{
											budgetDenied = true;
											capRej.budget = 1;
											break;
										}
										ranRouteProbe = true;
										RCBotNavMesh::Path drive;
										const RCBotNavMesh::PathResult pr = RCBotNavMesh::BuildVehiclePath(
											origin, mesh, drive, v.width, false, v.waterDepth, vehicle, 0.0f, v.clearanceHeight);
										if (pr == RCBotNavMesh::PathResult::SUCCESS && !drive.partial &&
											!drive.points.empty() && Dist2D(drive.points.back(), mesh) <= 140.0f)
										{
											capSpot = mesh;
											haveCapSpot = true;
										}
										else
											++capRej.path;
									}
									// Cache unreachable infantry-only flags (emp_coast bunker, emp_palmbay boats,
									// emp_slaughtered towers, emp_dmz rock) for 30 s so 12 tanks don't re-run A*.
									// Never cache unreachable while still exiting the VF bay (origin is inside the VF box).
									if (!haveCapSpot && !budgetDenied && v.LeftFactoryBay() &&
										(geomCandidates == 0 || ranRouteProbe) &&
										!g_flagCapRegistry.HasAnyLiveClaimForFlag(team, chosenCapPt->entityIndex, now) &&
										!(capRej.path > 0 && ReleaseVehicleOverhangTrap(v, origin, now, userId, "flag-cap")))
									{
										// Own bad spots and spacing are no property of the flag: only this vehicle waits then.
										const bool noSpotFits = geomCandidates == 0 && capRej.bad == 0 && capRej.spacing == 0;
										g_flagCapRegistry.MarkFlagUnreachable(team, chosenCapPt->entityIndex, now, navEpoch,
											v.vehicleIndex, noSpotFits);
										RCBOT_DIAG("[RCBOT2] vehicle flag-cap-unreachable userid=%d veh=%d flag=%d geom=%d probed=%d -> overwatch 30s\n",
											userId, v.vehicleIndex, chosenCapPt->entityIndex, geomCandidates, ranRouteProbe ? 1 : 0);
									}
								}
								if (haveCapSpot)
								{
									const bool spotChanged = !v.flagCap.activeInZoneGoal ||
										Dist2D(Vector(v.flagCap.spotX, v.flagCap.spotY, v.flagCap.spotZ), capSpot) > 50.0f;
									v.flagCap.spotX = capSpot.x;
									v.flagCap.spotY = capSpot.y;
									v.flagCap.spotZ = capSpot.z;
									v.flagCap.activeInZoneGoal = true;
									v.flagCap.holdingInsideBrush = false;
									if (spotChanged)
									{
										v.flagCap.bestDist = Dist2D(origin, capSpot);
										v.flagCap.progressAt = now;
									}
									g_flagCapRegistry.Claim(team, chosenCapPt->entityIndex, v.vehicleIndex,
										capSpot.x, capSpot.y, capSpot.z, distToFlag, false, spawnApc, now);
									ReleaseWaitSpot(v.vehicleIndex);
									v.goal = capSpot;
									v.goalValid = true;
									goalKind = 2;
									handledByFlagCap = true;
									if (spotChanged || v.flagCap.loggedFlagEnt != chosenCapPt->entityIndex)
									{
										v.flagCap.loggedFlagEnt = chosenCapPt->entityIndex;
										v.flagCap.loggedHolding = false;
										RCBOT_DIAG("[RCBOT2] vehicle flag-cap userid=%d veh=%d flag=%d role=capture spot=(%.0f %.0f %.0f) req=%d foot=%d quota=%d arena=%d\n",
											userId, v.vehicleIndex, chosenCapPt->entityIndex,
											capSpot.x, capSpot.y, capSpot.z,
											effReq, friendlyFootNear, desiredVeh, arenaMode ? 1 : 0);
									}
								}
							}
							// Why a tank next to an open flag does not drive onto it (runs 20261223-131742/132310:
							// overwatch tanks parked while a lone capturer waited for the second player).
							if (!handledByFlagCap && now >= v.flagCap.nextWaitLogAt)
							{
								v.flagCap.nextWaitLogAt = now + 5.0f;
								RCBOT_DIAG("[RCBOT2] vehicle flag-cap-wait userid=%d veh=%d flag=%d dist=%.0f req=%d quota=%d claims=%d inside=%d fallback=%.0f cached=%d rej=bad:%d,spacing:%d,mesh:%d,brush:%d,occupied:%d,path:%d,budget:%d\n",
									userId, v.vehicleIndex, chosenCapPt->entityIndex, distToFlag, effReq, desiredVeh,
									g_flagCapRegistry.CountLiveClaims(team, chosenCapPt->entityIndex, now, false),
									g_flagCapRegistry.CountLiveClaims(team, chosenCapPt->entityIndex, now, true),
									(std::max)(0.0f, v.flagCap.overwatchFallbackUntil - now),
									g_flagCapRegistry.IsFlagCachedUnreachable(team, chosenCapPt->entityIndex, now, navEpoch, v.vehicleIndex) ? 1 : 0,
									capRej.bad, capRej.spacing, capRej.mesh, capRej.brush, capRej.occupied, capRej.path, capRej.budget);
							}
						}
					}
					if (!handledByFlagCap)
					{
						g_flagCapRegistry.Release(v.vehicleIndex);
						v.flagCap.ClearActiveGoal();
					}
					const bool changed = !handledByFlagCap && Dist2D(front, v.supportFlag) > 50.0f;
					// Another vehicle of the team holds this spot (it claimed it while this one hunted or
					// both picked before a claim existed): search a free one.
					if (!handledByFlagCap && v.supportKnown && !changed && WaitSpotTaken(team, v.vehicleIndex, v.supportSpot, now))
					{
						RCBOT_DIAG("[RCBOT2] vehicle wait-spread userid=%d reason=taken spot=(%.0f %.0f %.0f)\n", userId,
							v.supportSpot.x, v.supportSpot.y, v.supportSpot.z);
						v.supportKnown = false;
						if (spawnApc)
							v.nextParkSearch = now;
					}
					if (!handledByFlagCap && spawnApc && v.supportKnown && !changed)
					{
						const float left = Dist2D(origin, v.supportSpot);
						if (left < 250.0f || left + 100.0f < v.parkBestDistance || v.retreating)
						{
							v.parkBestDistance = left;
							v.parkProgressAt = now;
						}
						const bool exposed = best != nullptr && !v.retreating && worldClear(EntityCenter(best), v.supportSpot + Vector(0, 0, 64));
						if (exposed || now - v.parkProgressAt > 20.0f)
						{
							v.rejectedPark = v.supportSpot;
							v.rejectedParkUntil = now + 45.0f;
							v.supportKnown = false;
							v.nextParkSearch = now;
							RCBOT_DIAG("[RCBOT2] stall-escalate who=apc-park stage=1 reason=%s\n", exposed ? "exposed" : "no-progress");
						}
					}
					int supportRejDrive = 0;
					if (!handledByFlagCap && ((!spawnApc && (changed || !v.supportKnown)) ||
						(spawnApc && EmpiresVehicleAim::ShouldRefreshApcCoverPark(v.supportKnown, changed, now, v.nextParkSearch))))
					{
						// A periodic re-search that finds nothing keeps the current spot (run 20261125-105533:
						// spot <-> staging every 5 s while an enemy saw the candidates); exposed/no-progress drop it above.
						const bool hadSpot = spawnApc && v.supportKnown && !changed;
						const Vector prevSpot = v.supportSpot;
						v.supportFlag = front;
						v.supportKnown = false;
						Vector home = (ownSideKnown ? ownSideOrigin : origin) - front;
						home.z = 0.0f;
						const float homeYaw = home.Length() > 1.0f ? RAD2DEG(std::atan2(home.y, home.x)) : 0.0f;
						static const float kOffsets[] = {0.0f, 30.0f, -30.0f, 60.0f, -60.0f, 90.0f, -90.0f};
						static const float kFlanks[] = {60.0f, -60.0f, 90.0f, -90.0f, 30.0f, -30.0f, 110.0f, -110.0f, 0.0f};
						v.nextParkSearch = now + 5.0f;
						Vector fallback(0, 0, 0);
						bool fallbackKnown = false;
						int rejMesh = 0, rejWalk = 0, rejSeen = 0, rejFoot = 0, rejDrive = 0;
						// Every free spot claimed by other vehicles: still take the first one rather than none.
						Vector takenFallback(0, 0, 0);
						bool takenFallbackKnown = false;
						// 5.14a: the spawn APC tries the middle ring first (1200 sat in the fight at flags).
						// Etappe C3: combat tanks stagger standoff radius (~+-15%) and flank side preference.
						const EmpiresSquadDoctrine::VehicleDoctrineProfile frontDoc =
							spawnApc ? EmpiresSquadDoctrine::VehicleDoctrineProfile() : getEmpiresVehicleDoctrine(chassis);
						const float combatRadii[3] = {
							EmpiresSquadDoctrine::ClampFloat(1200.0f * frontDoc.standoffRangeScale, 1020.0f, 2200.0f),
							EmpiresSquadDoctrine::ClampFloat(1600.0f * frontDoc.standoffRangeScale, 1020.0f, 2200.0f),
							EmpiresSquadDoctrine::ClampFloat(2000.0f * frontDoc.standoffRangeScale, 1020.0f, 2200.0f)
						};
						const float s = frontDoc.preferredFlankSign != 0 ? static_cast<float>(frontDoc.preferredFlankSign) : 1.0f;
						const float combatOffsets[7] = {
							frontDoc.preferFlankAngles ? 30.0f * s : 0.0f,
							frontDoc.preferFlankAngles ? 60.0f * s : 30.0f * s,
							frontDoc.preferFlankAngles ? -30.0f * s : -30.0f * s,
							frontDoc.preferFlankAngles ? 0.0f : 60.0f * s,
							-60.0f * s,
							90.0f * s,
							-90.0f * s
						};
						const float* radii = spawnApc ? EmpiresVehicleAim::kApcCoverRadii : combatRadii;
						const int radiiCount = spawnApc ? 4 : 3;
						for (int rIdx = 0; rIdx < radiiCount; ++rIdx)
						{
							const float radius = radii[rIdx];
							if (radius > 1900.0f && !enemyAnchor && spawnApc)
								break; // outer rings only around an enemy building / clamped front anchor
							if (rIdx >= 2 && !enemyAnchor && !spawnApc)
								break;
							const float* offsets = spawnApc ? kFlanks : (frontDoc.role != EmpiresSquadDoctrine::VehicleRole::NEUTRAL ? combatOffsets : kOffsets);
							const std::size_t offsetCount = spawnApc
								? (sizeof(kFlanks) / sizeof(kFlanks[0]))
								: (sizeof(kOffsets) / sizeof(kOffsets[0]));
							for (std::size_t oi = 0; oi < offsetCount; ++oi)
							{
								const float offset = offsets[oi];
								Vector mesh;
								const Vector probe = front + YawDir(homeYaw + offset) * radius;
								// Room for a vehicle, not only infantry mesh (emp_coast: BE tank stuck at the bunker
								// support spot (1650 1275), run 143630). Project vertically onto terrain on sloped maps.
								if (!projectToMeshTerrain(probe, 400.0f, mesh) || Dist2D(mesh, front) < 900.0f ||
									!(spawnApc ? ApcParkSpotFree(mesh, v.width) : VehicleSpotFree(mesh)))
								{
									++rejMesh;
									continue;
								}
								// Boat flags on Palmbay can project the support spot onto the seabed.
								// Check the actual parking point before accepting either candidate.
								const Vector waterProbe = mesh + Vector(0, 0, (std::max)(1.0f, v.waterDepth));
								if (enginetrace != nullptr && (enginetrace->GetPointContents(waterProbe) & MASK_WATER) != 0)
									continue;
								if (spawnApc)
								{
									const float walk = Dist2D(mesh, front);
									if (walk < 1000 || walk > (enemyAnchor ? 2600.0f : 1800.0f) ||
										(now < v.rejectedParkUntil && Dist2D(mesh, v.rejectedPark) < 400) ||
										(best != nullptr && worldClear(EntityCenter(best), mesh + Vector(0, 0, 64))))
									{
										++rejWalk;
										continue;
									}
									if (!apcSpotClearOfOwn(mesh))
									{
										++rejOwnPark;
										continue;
									}
									// Behind a crest/building: the enemy building (and its turrets) must not see the hull.
									if (enemyAnchor &&
										(worldClear(front + Vector(0, 0, EmpiresVehicleAim::kApcCoverLowSightZ),
											mesh + Vector(0, 0, EmpiresVehicleAim::kApcCoverLowSightZ)) ||
										 worldClear(front + Vector(0, 0, EmpiresVehicleAim::kApcCoverHighSightZ),
											mesh + Vector(0, 0, EmpiresVehicleAim::kApcCoverHullTopZ))))
									{
										++rejSeen;
										continue;
									}
									RCBotNavMesh::Path foot, drive;
									Vector footGoal = front;
									if (enemyAnchor)
										projectToMeshTerrain(front, 600.0f, footGoal);
									if (RCBotNavMesh::BuildPath(mesh, footGoal, foot) != RCBotNavMesh::PathResult::SUCCESS ||
										foot.length > (enemyAnchor ? 2800.0f : 2400.0f) || foot.points.empty() || (foot.points.back() - footGoal).Length() > 250)
									{
										++rejFoot;
										continue;
									}
									if (RCBotNavMesh::BuildVehiclePath(origin, mesh, drive, v.width, false, v.waterDepth, vehicle, 0.0f, v.clearanceHeight) != RCBotNavMesh::PathResult::SUCCESS)
									{
										++rejDrive;
										continue;
									}
									v.supportSpot = mesh;
									v.supportKnown = true;
									v.parkBestDistance = Dist2D(origin, mesh);
									v.parkProgressAt = now;
									break;
								}
								// Verify full vehicle reachability (no partial dead-ends behind closed DMZ doors
								// or placed engineer walls) before accepting any overwatch/support spot.
								if (!EmpiresHeavyBudgetCanStart(false, Dist2D(origin, mesh)))
								{
									supportBudgetDenied = true;
									break;
								}
								{
									RCBotNavMesh::Path drive;
									if (RCBotNavMesh::BuildVehiclePath(origin, mesh, drive, v.width, false, v.waterDepth,
											vehicle, 0.0f, v.clearanceHeight) != RCBotNavMesh::PathResult::SUCCESS)
									{
										++rejDrive;
										continue;
									}
								}
								if (WaitSpotTaken(team, v.vehicleIndex, mesh, now))
								{
									if (!takenFallbackKnown)
									{
										takenFallback = mesh;
										takenFallbackKnown = true;
									}
									++rejOwnPark;
									continue;
								}
								if (!fallbackKnown)
								{
									fallback = mesh;
									fallbackKnown = true;
								}
								if (worldClear(mesh + Vector(0, 0, 90), front + Vector(0, 0, 64)))
								{
									v.supportSpot = mesh;
									v.supportKnown = true;
									break;
								}
							}
							if (v.supportKnown || supportBudgetDenied)
								break;
						}
						supportRejDrive = rejDrive;
						if (!v.supportKnown && fallbackKnown)
						{
							v.supportSpot = fallback;
							v.supportKnown = true;
						}
						if (!v.supportKnown && takenFallbackKnown)
						{
							v.supportSpot = takenFallback;
							v.supportKnown = true;
						}
						if (!v.supportKnown && hadSpot)
						{
							v.supportSpot = prevSpot;
							v.supportKnown = true;
						}
						RCBOT_DIAG("[RCBOT2] vehicle front userid=%d flag=(%.0f %.0f %.0f) support=(%.0f %.0f %.0f) known=%d anchor=%s rej=mesh:%d,walk:%d,seen:%d,foot:%d,drive:%d,own:%d\n", userId,
							front.x, front.y, front.z, v.supportSpot.x, v.supportSpot.y, v.supportSpot.z, v.supportKnown ? 1 : 0,
							enemyAnchor ? "enemy-building" : "flag", rejMesh, rejWalk, rejSeen, rejFoot, rejDrive, rejOwnPark);
						if (enemyAnchor && v.supportKnown)
							RCBOT_DIAG("[RCBOT2] apc-cover-park userid=%d anchor=(%.0f %.0f) spot=(%.0f %.0f %.0f) walk=%.0f\n", userId,
								front.x, front.y, v.supportSpot.x, v.supportSpot.y, v.supportSpot.z, Dist2D(v.supportSpot, front));
					}
					if (!handledByFlagCap && spawnApc && !v.supportKnown && enemyAnchor)
					{
						// No hidden spot (yet): stage off the main road (flank angles first, hidden preferred,
						// verified free for an APC footprint) instead of parking on the Crossroads middle crossing.
						Vector home = (ownCvKnown ? ownCvOrigin : origin) - front;
						home.z = 0.0f;
						const float stageHomeYaw = home.Length() > 1.0f ? RAD2DEG(std::atan2(home.y, home.x)) : 0.0f;
						Vector stage = origin; // nothing on the mesh: hold here rather than push in
						Vector exposedFallback = origin;
						bool staged = false;
						bool exposedFallbackKnown = false;
						for (float back : {2500.0f, 3000.0f, 2000.0f, 3500.0f, 4500.0f})
						{
							if (staged || home.Length() <= 1.0f || rcbot_empires_apc_route_stage.GetInt() == 2)
								break;
							for (float angle : EmpiresVehicleAim::kApcStagingAngles)
							{
								Vector cand;
								const Vector probe = front + YawDir(stageHomeYaw + angle) * back;
								if (!projectToMeshTerrain(probe, 600.0f, cand) || Dist2D(cand, front) <= 1500.0f)
									continue;
								if (!ApcParkSpotFree(cand, v.width))
									continue;
								const Vector waterProbe = cand + Vector(0, 0, (std::max)(1.0f, v.waterDepth));
								if (enginetrace != nullptr && (enginetrace->GetPointContents(waterProbe) & MASK_WATER) != 0)
									continue;
								if (!apcSpotClearOfOwn(cand))
								{
									++rejOwnPark;
									continue;
								}
								if (!exposedFallbackKnown)
								{
									exposedFallback = cand;
									exposedFallbackKnown = true;
								}
								const bool seen =
									worldClear(front + Vector(0, 0, EmpiresVehicleAim::kApcCoverLowSightZ),
										cand + Vector(0, 0, EmpiresVehicleAim::kApcCoverLowSightZ)) ||
									worldClear(front + Vector(0, 0, EmpiresVehicleAim::kApcCoverHighSightZ),
										cand + Vector(0, 0, EmpiresVehicleAim::kApcCoverHullTopZ));
								if (!seen)
								{
									stage = cand;
									staged = true;
									break;
								}
							}
						}
						if (!staged && exposedFallbackKnown)
						{
							stage = exposedFallback;
							staged = true;
						}
						if (!staged && rcbot_empires_apc_route_stage.GetBool())
						{
							// Canyon/cliff maps: the straight line misses the mesh. Walk back along the own vehicle
							// route to the front instead (one route search costs ~35 ms on Canyon: again after 60 s, 20 s without a spot, or when the front moved).
							if ((Dist2D(v.routeStageFor, front) > 500.0f || now - v.routeStageAt > (v.routeStageKnown ? 60.0f : 20.0f) || now < v.routeStageAt) &&
								EmpiresHeavyBudgetCanStart(false))
							{
								v.routeStageFor = front;
								v.routeStageAt = now;
								v.routeStageKnown = false;
								Vector routeGoal = front;
								RCBotNavMesh::ClosestPointOnMesh(front, 1500.0f, routeGoal);
								RCBotNavMesh::Path route;
								const RCBotNavMesh::PathResult result =
									RCBotNavMesh::BuildVehiclePath(origin, routeGoal, route, v.width, true, v.waterDepth, vehicle, 0.0f, v.clearanceHeight);
								const float frontDist = Dist2D(origin, front);
								if (result == RCBotNavMesh::PathResult::SUCCESS && route.points.size() >= 2)
								{
									int rejRouteSeen = 0, rejRouteOwn = 0;
									Vector firstOk(0, 0, 0);
									bool firstOkKnown = false;
									for (float back : {2500.0f, 3000.0f, 3500.0f, 4500.0f})
									{
										// Point `back` HU of route before its end, and not closer than 1500 to the front.
										float remain = 0.0f;
										Vector at = route.points.back();
										for (size_t i = route.points.size() - 1; i > 0; --i)
										{
											const Vector& a = route.points[i - 1];
											const Vector& b = route.points[i];
											const float seg = Dist2D(a, b);
											if (remain + seg >= back)
											{
												const float t = seg > 1.0f ? (back - remain) / seg : 0.0f;
												at = b + (a - b) * t;
												remain = back;
												break;
											}
											remain += seg;
											at = a;
										}
										if (remain < back - 1.0f || Dist2D(at, front) < 1500.0f || Dist2D(at, origin) < 300.0f)
											continue;
										Vector mesh = at;
										if (!RCBotNavMesh::ClosestPointOnMesh(at, 300.0f, mesh))
											continue;
										if (RCBotNavMesh::IsVehicleParkSpotClutteredByTrees(mesh, v.width))
											continue;
										if (!apcSpotClearOfOwn(mesh))
										{
											++rejRouteOwn;
											continue;
										}
										if (!firstOkKnown)
										{
											firstOk = mesh;
											firstOkKnown = true;
										}
										if (worldClear(front + Vector(0, 0, 64), mesh + Vector(0, 0, 64)) ||
											worldClear(front + Vector(0, 0, 160), mesh + Vector(0, 0, 90)))
										{
											++rejRouteSeen;
											continue;
										}
										v.routeStage = mesh;
										v.routeStageKnown = true;
										break;
									}
									if (!v.routeStageKnown && firstOkKnown)
									{
										v.routeStage = firstOk; // seen, but still better than holding at the base
										v.routeStageKnown = true;
									}
									RCBOT_DIAG("[RCBOT2] apc-route-stage userid=%d found=%d spot=(%.0f %.0f %.0f) route=%.0f front_dist=%.0f partial=%d rej_seen=%d rej_own=%d\n",
										userId, v.routeStageKnown ? 1 : 0, v.routeStage.x, v.routeStage.y, v.routeStage.z,
										route.length, frontDist, route.partial ? 1 : 0, rejRouteSeen, rejRouteOwn);
								}
								else
									RCBOT_DIAG("[RCBOT2] apc-route-stage userid=%d found=0 reason=no-route front_dist=%.0f\n", userId, frontDist);
								if (!v.routeStageKnown && frontDist > 2000.0f)
									RCBOT_DIAG("[RCBOT2] stall-escalate who=apc-stage stage=2 reason=no-route-stage\n");
							}
							if (v.routeStageKnown && Dist2D(v.routeStage, front) > 1500.0f)
							{
								stage = v.routeStage;
								staged = true;
							}
						}
						if (!staged)
							stage = Dist2D(origin, front) > 2000.0f ? origin : (ownCvKnown ? ownCvOrigin : origin);
						{
							const bool newStage = Dist2D(v.goal, stage) > 50.0f;
							v.goal = stage;
							if (staged)
								ClaimWaitSpot(team, v.vehicleIndex, stage, now);
							v.goalValid = true;
							goalKind = 2;
							if (newStage)
								RCBOT_DIAG("[RCBOT2] apc-cover-park userid=%d stage=%s anchor=(%.0f %.0f) spot=(%.0f %.0f %.0f) rej_own=%d\n",
									userId, staged ? "staging" : "hold", front.x, front.y, stage.x, stage.y, stage.z, rejOwnPark);
						}
					}
					else if (!handledByFlagCap && !v.supportKnown)
					{
						// Still in the bay, or just freed from its own overhang blocks: ask again, blame no flag.
						if (!v.LeftFactoryBay() || (supportRejDrive > 0 && !supportBudgetDenied &&
							ReleaseVehicleOverhangTrap(v, origin, now, userId, "front")))
							break;
						if (!enemyAnchor && chosenCapPt != nullptr && chosenCapPt->entityIndex > 0 &&
							!supportBudgetDenied)
						{
							if (!v.retreating && v.stuckReverses == 0 && !v.kTurn.active && !v.localEscape.active)
							{
								g_vehicleUnreachableGoals.MarkFlagBlocked(
									team, chosenCapPt->entityIndex, frontNavEpoch, frontBlockGen, now, v.vehicleIndex);
							}
							v.skippedFront = front;
							v.skipFrontUntil = now + 30.0f;
							v.skipFrontEpochScoped = true;
							v.skipFrontNavEpoch = frontNavEpoch;
							v.skipFrontBlockGen = frontBlockGen;
							RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-front stage=2 reason=front-no-path userid=%d veh=%d flag=%d rej_drive=%d\n",
								userId, v.vehicleIndex, chosenCapPt->entityIndex, supportRejDrive);
							continue;
						}
						if (spawnApc)
						{
							v.skippedFront = front;
							v.skipFrontUntil = now + 20.0f;
							v.skipFrontEpochScoped = true;
							v.skipFrontNavEpoch = frontNavEpoch;
							v.skipFrontBlockGen = frontBlockGen;
						}
					}
					if (!handledByFlagCap && v.supportKnown)
					{
						v.goal = v.supportSpot;
						v.goalValid = true;
						goalKind = 2;
						ClaimWaitSpot(team, v.vehicleIndex, v.supportSpot, now);
					}
				}
				if (!found || supportBudgetDenied)
					break;
				}
			}
			// 4. Push: when the front holds, closer enemy economy/spawn buildings (refinery/barracks/VF/radar).
			// Not for a spawn APC (5.14a) or vehicles without armour-damaging ammo (TODO 23).
			if (!v.goalValid && armed && canDamageArmour && !(spawnApc && rcbot_empires_apc_cover_park.GetBool()))
			{
				const std::uint64_t pushNavEpoch = RCBotNavMesh::VehicleNavWorldEpoch();
				const unsigned pushBlockGen = RCBotNavMesh::BlockGeneration();
				float bestBldgDist = enemyCvDist - 1500.0f;
				for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
						continue;
					const char* name = e->GetClassName();
					if (std::strncmp(name, "emp_building_", 13) != 0 ||
						std::strstr(name, "physbox") != nullptr ||
						std::strstr(name, "panel") != nullptr)
						continue;
					const bool isEnemyMgTurret = EmpiresThreatMap::IsEmpiresMgTurretClass(name);
					if (!isEnemyMgTurret &&
						std::strstr(name, "refinery") == nullptr &&
						std::strstr(name, "barracks") == nullptr &&
						std::strstr(name, "vehiclefactory") == nullptr &&
						std::strstr(name, "radar") == nullptr)
						continue;
					int buildingTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
					if (buildingTeam != 2 && buildingTeam != 3)
						buildingTeam = std::strncmp(name, "emp_building_nf_", 16) == 0 ? 2 :
							(std::strncmp(name, "emp_building_imp_", 17) == 0 ? 3 : -1);
					if (buildingTeam != enemyTeam || EmpiresVehicleReadInt(this, e, "m_iHealth", 1) <= 0)
						continue;
					Vector at = CBotGlobals::entityOrigin(e);
					const bool isTeamThreatTurret = isEnemyMgTurret && EmpiresIsTeamTurretThreat(team, i);
					if (fairIntel && !isTeamThreatTurret && !EmpiresTeamIntelKnownPos(team, e, at))
						continue;
					if (EmpiresVehicleGateWall::IsEpochScopedSkipActive(
							now, v.pushAvoidUntil, v.pushAvoidEpochScoped,
							v.pushAvoidNavEpoch, v.pushAvoidBlockGen, pushNavEpoch, pushBlockGen) &&
						Dist2D(at, v.pushAvoidFor) < 50.0f)
						continue;
					if (g_vehicleUnreachableGoals.IsPointBlocked(
							team, at.x, at.y, pushNavEpoch, pushBlockGen, now, v.vehicleIndex))
						continue;
					const float d = Dist2D(origin, at);
					float score = d;
					if (isEnemyMgTurret)
					{
						IServerEntity* se = e->GetIServerEntity();
						const char* mdl = se != nullptr ? STRING(se->GetModelName()) : nullptr;
						const int turretLvl = EmpiresThreatMap::TurretLevelFromModel(mdl);
						float turretBonus = 0.0f;
						if (!EmpiresVehicleAim::ShouldTankPushEnemyMgTurret(
							turretLvl, d, isTeamThreatTurret, spawnApc, canDamageArmour, turretBonus))
							continue;
						score = d - turretBonus;
					}
					if (score < bestBldgDist)
					{
						bestBldgDist = score;
						v.goal = at;
						v.goalValid = true;
						goalKind = 3;
						v.pushHoldBuilding = e;
					}
				}
				// Hold before the building on the own side instead of driving into its box.
				// Etappe A3 (2/2): deterministic slot priority + minimum hold hysteresis prevent
				// 0.5 s fallback=crowded ping-pong, and escalated retries rotate closer & to new sectors.
				if (goalKind == 3)
				{
					const Vector building = v.goal;
					const bool spreadPush = rcbot_empires_vehicle_spread_push.GetBool();
					const float holdEyeDz = (std::max)(90.0f, cannonEye.z - origin.z);
					auto holdCanSeeBuilding = [&](const Vector& mesh) -> bool {
						const Vector holdEye = mesh + Vector(0, 0, holdEyeDz);
						if (v.pushHoldBuilding != nullptr && !v.pushHoldBuilding->IsFree())
						{
							Vector holdAim;
							return ResolveVehicleTargetSightPoint(vehicle, holdEye, v.pushHoldBuilding, holdAim);
						}
						return VehicleSightLineClear(vehicle, holdEye, building + Vector(0, 0, 64));
					};

					const bool sameBuilding = Dist2D(v.pushHoldFor, building) <= 50.0f;
					if (!sameBuilding)
					{
						v.pushHoldFails = 0;
						v.pushHoldBadCount = 0;
						v.pushHoldState.ResetForNewBuilding();
						v.pushHoldKnown = false;
						ReleaseWaitSpot(v.vehicleIndex);
					}

					bool needSearch = !v.pushHoldKnown;
					bool spreadYielded = false;
					const bool hadPrevHold = v.pushHoldKnown;
					const Vector prevHold = v.pushHold;

					if (v.pushHoldKnown && sameBuilding)
					{
						const bool holdingCurrent = Dist2D(origin, v.pushHold) <
							EmpiresVehiclePushContract::kStandArriveRadius;
						if (spreadPush && !v.pushHoldState.crowdedFallback)
						{
							const bool outranked = WaitSpotOutranked(team, v.vehicleIndex, v.pushHold,
								holdingCurrent, v.pushHoldState.crowdedFallback, v.pushHoldState.claimedAt, now);
							if (EmpiresVehiclePushContract::ShouldYieldForPushSpread(
									outranked, now, v.pushHoldState.spreadCooldownUntil))
							{
								RCBOT_DIAG("[RCBOT2] vehicle push-spread userid=%d reason=taken spot=(%.0f %.0f %.0f)\n",
									userId, v.pushHold.x, v.pushHold.y, v.pushHold.z);
								needSearch = true;
								spreadYielded = true;
								ReleaseWaitSpot(v.vehicleIndex);
							}
						}
						else if (spreadPush && v.pushHoldState.crowdedFallback &&
							EmpiresVehiclePushContract::ShouldRetryCrowdedFallback(
								v.pushHoldState.crowdedFallback, now, v.pushHoldState.spreadCooldownUntil))
						{
							needSearch = true;
							spreadYielded = true;
						}

						if (!needSearch && now >= v.pushHoldUntil)
						{
							v.pushHoldUntil = now + 10.0f;
							if (!holdCanSeeBuilding(v.pushHold))
								needSearch = true;
						}
					}

					bool pushBudgetDenied = false;
					int pushRejDrive = 0;
					if (needSearch)
					{
						v.pushHoldFor = building;
						v.pushHoldUntil = now + 10.0f;
						v.pushHoldKnown = false;
						bool pickedCrowdedFallback = false;
						Vector home = (ownCvKnown ? ownCvOrigin : origin) - building;
						home.z = 0.0f;
						if (home.Length2D() < 1.0f)
							home = origin - building;
						home.z = 0.0f;
						if (home.Length2D() > 1.0f)
						{
							home.NormalizeInPlace();
							const Vector side(-home.y, home.x, 0.0f);
							const float homeYaw = RAD2DEG(std::atan2(home.y, home.x));
							std::vector<Vector> otherOwnVehicles;
							if (spreadPush)
							{
								for (int oi = gpGlobals->maxClients + 1; oi < gpGlobals->maxEntities; ++oi)
								{
									if (oi == v.vehicleIndex)
										continue;
									edict_t* oe = engine->PEntityOfEntIndex(oi);
									if (!IsClass(oe, "emp_vehicle") ||
										EmpiresVehicleReadInt(this, oe, "m_iTeamNum", -1) != team ||
										!EmpiresVehicleAlive(this, oe))
										continue;
									otherOwnVehicles.push_back(CBotGlobals::entityOrigin(oe));
								}
							}
							const EmpiresVehiclePushContract::PushHoldSearchPlan searchPlan =
								EmpiresVehiclePushContract::BuildPushHoldSearchPlan(userId, v.pushHoldFails);
							const EmpiresSquadDoctrine::VehicleDoctrineProfile pushDoc = getEmpiresVehicleDoctrine(chassis);
							Vector takenFallback(0, 0, 0);
							bool takenFallbackKnown = false;
							int tried = 0;
							if (spreadPush)
							{
								float spreadAngles[7];
								EmpiresSquadDoctrine::FillPushSpreadAngles(pushDoc, searchPlan.startAngleIndex, spreadAngles);
								for (int ri = 0; ri < searchPlan.rangeCount && !v.pushHoldKnown && !pushBudgetDenied; ++ri)
								{
									const float range = EmpiresSquadDoctrine::ScalePushHoldRange(
										searchPlan.ranges[ri], searchPlan.minBuildingDist, pushDoc);
									for (int k = 0; k < 7 && !v.pushHoldKnown; ++k)
									{
										const float angle = spreadAngles[k];
										Vector mesh;
										++tried;
										if (!RCBotNavMesh::ClosestPointOnMesh(building + YawDir(homeYaw + angle) * range, 300.0f, mesh) ||
											Dist2D(mesh, building) < searchPlan.minBuildingDist || !VehicleSpotFree(mesh))
											continue;
										if (enginetrace != nullptr &&
											(enginetrace->GetPointContents(mesh + Vector(0, 0, (std::max)(1.0f, v.waterDepth))) & MASK_WATER) != 0)
											continue;
										bool bad = false;
										for (int b = 0; b < v.pushHoldBadCount && !bad; ++b)
											bad = Dist2D(mesh, v.pushHoldBad[b]) < EmpiresVehiclePushContract::kPushHoldBadSpotRadius;
										if (bad)
											continue;
										if (!holdCanSeeBuilding(mesh))
											continue;
										if (!EmpiresHeavyBudgetCanStart(false, Dist2D(origin, mesh)))
										{
											pushBudgetDenied = true;
											break;
										}
										{
											RCBotNavMesh::Path drive;
											if (RCBotNavMesh::BuildVehiclePath(origin, mesh, drive, v.width, false, v.waterDepth,
													vehicle, 0.0f, v.clearanceHeight) != RCBotNavMesh::PathResult::SUCCESS)
											{
												++pushRejDrive;
												continue;
											}
										}
										bool crowded = WaitSpotTaken(team, v.vehicleIndex, mesh, now);
										for (const Vector& ov : otherOwnVehicles)
											if (!crowded && Dist2D(mesh, ov) < EmpiresVehiclePushContract::kPushHoldVehicleSpacing)
												crowded = true;
										if (crowded)
										{
											if (!takenFallbackKnown)
											{
												takenFallback = mesh;
												takenFallbackKnown = true;
											}
											continue;
										}
										v.pushHold = mesh;
										v.pushHoldKnown = true;
										RCBOT_DIAG("[RCBOT2] vehicle push-hold userid=%d building=(%.0f %.0f) hold=(%.0f %.0f %.0f) range=%.0f angle=%.0f tried=%d vrole=%s\n",
											userId, building.x, building.y, mesh.x, mesh.y, mesh.z, range, angle, tried,
											EmpiresSquadDoctrine::VehicleRoleName(pushDoc.role));
									}
								}
								if (!v.pushHoldKnown && takenFallbackKnown)
								{
									v.pushHold = takenFallback;
									v.pushHoldKnown = true;
									pickedCrowdedFallback = true;
									RCBOT_DIAG("[RCBOT2] vehicle push-hold userid=%d building=(%.0f %.0f) hold=(%.0f %.0f %.0f) fallback=crowded tried=%d vrole=%s\n",
										userId, building.x, building.y, takenFallback.x, takenFallback.y, takenFallback.z, tried,
										EmpiresSquadDoctrine::VehicleRoleName(pushDoc.role));
								}
							}
							else
							{
								static const float kLaterals[] = {0.0f, 300.0f, -300.0f};
								for (int ri = 0; ri < searchPlan.rangeCount && !v.pushHoldKnown && !pushBudgetDenied; ++ri)
								{
									const float range = EmpiresSquadDoctrine::ScalePushHoldRange(
										searchPlan.ranges[ri], searchPlan.minBuildingDist, pushDoc);
									for (int k = 0; k < 3 && !v.pushHoldKnown; ++k)
									{
										const float lateral = kLaterals[(searchPlan.startLateralIndex + k) % 3];
										Vector mesh;
										++tried;
										if (!RCBotNavMesh::ClosestPointOnMesh(building + home * range + side * lateral, 300.0f, mesh) ||
											Dist2D(mesh, building) < searchPlan.minBuildingDist || !VehicleSpotFree(mesh))
											continue;
										if (enginetrace != nullptr &&
											(enginetrace->GetPointContents(mesh + Vector(0, 0, (std::max)(1.0f, v.waterDepth))) & MASK_WATER) != 0)
											continue;
										bool bad = false;
										for (int b = 0; b < v.pushHoldBadCount && !bad; ++b)
											bad = Dist2D(mesh, v.pushHoldBad[b]) < EmpiresVehiclePushContract::kPushHoldBadSpotRadius;
										if (bad)
											continue;
										if (!holdCanSeeBuilding(mesh))
											continue;
										if (!EmpiresHeavyBudgetCanStart(false, Dist2D(origin, mesh)))
										{
											pushBudgetDenied = true;
											break;
										}
										{
											RCBotNavMesh::Path drive;
											if (RCBotNavMesh::BuildVehiclePath(origin, mesh, drive, v.width, false, v.waterDepth,
													vehicle, 0.0f, v.clearanceHeight) != RCBotNavMesh::PathResult::SUCCESS)
											{
												++pushRejDrive;
												continue;
											}
										}
										v.pushHold = mesh;
										v.pushHoldKnown = true;
										RCBOT_DIAG("[RCBOT2] vehicle push-hold userid=%d building=(%.0f %.0f) hold=(%.0f %.0f %.0f) range=%.0f lateral=%.0f tried=%d vrole=%s\n",
											userId, building.x, building.y, mesh.x, mesh.y, mesh.z, range, lateral, tried,
											EmpiresSquadDoctrine::VehicleRoleName(pushDoc.role));
									}
								}
							}
							if (!v.pushHoldKnown)
								RCBOT_DIAG("[RCBOT2] vehicle push-hold userid=%d building=(%.0f %.0f) none tried=%d rej_drive=%d\n",
									userId, building.x, building.y, tried, pushRejDrive);
						}
						if (v.pushHoldKnown)
						{
							const bool spotChanged = !hadPrevHold || Dist2D(v.pushHold, prevHold) > 50.0f;
							// Preserves noLoSSeconds across crowded/taken re-spreads for the same building.
							v.pushHoldState.RecordSpreadOrFallback(now, pickedCrowdedFallback, spotChanged, spreadYielded);
						}
						else
						{
							v.pushHoldState.crowdedFallback = false;
							ReleaseWaitSpot(v.vehicleIndex);
						}
					}
					if (v.pushHoldKnown)
					{
						v.goal = v.pushHold;
						if (spreadPush)
						{
							const bool nowHolding = Dist2D(origin, v.pushHold) <
								EmpiresVehiclePushContract::kStandArriveRadius;
							ClaimWaitSpot(team, v.vehicleIndex, v.pushHold, now, nowHolding,
								v.pushHoldState.crowdedFallback, &v.pushHoldState.claimedAt);
						}
					}
					else if (pushRejDrive > 0)
					{
						v.goalValid = false;
						goalKind = -1;
						if (!pushBudgetDenied && v.LeftFactoryBay())
						{
							v.pushAvoidFor = building;
							v.pushAvoidUntil = now + 30.0f;
							v.pushAvoidEpochScoped = true;
							v.pushAvoidNavEpoch = pushNavEpoch;
							v.pushAvoidBlockGen = pushBlockGen;
							if (!v.retreating && v.stuckReverses == 0 && !v.kTurn.active && !v.localEscape.active)
							{
								g_vehicleUnreachableGoals.MarkPointBlocked(
									team, building.x, building.y, pushNavEpoch, pushBlockGen, now, v.vehicleIndex);
							}
							RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-push stage=2 reason=building-no-path userid=%d veh=%d building=(%.0f %.0f) rej_drive=%d\n",
								userId, v.vehicleIndex, building.x, building.y, pushRejDrive);
						}
					}
				}
			}
		}
		if (!v.goalValid && armed && canDamageArmour && enemyCvKnown &&
			!(IsApcChassis(chassis) && !EmpiresLawlietIsCrew(team, client) && rcbot_empires_apc_cover_park.GetBool()) &&
			!g_vehicleUnreachableGoals.IsPointBlocked(team, enemyCvOrigin.x, enemyCvOrigin.y,
				RCBotNavMesh::VehicleNavWorldEpoch(), RCBotNavMesh::BlockGeneration(), now, v.vehicleIndex))
		{
			v.goal = enemyCvOrigin;
			v.goalValid = true;
			goalKind = 4;
		}
		// TODO 32 / TODO 70 (BASE_SIEGE): combat vehicles within <= 5000 HU of the besieged main base
		// (or anywhere when the CV itself is critically losing hull) drive home to defend the base;
		// Spawn-APCs and Lawliet rush crew are excluded.
		if (rcbot_empires_base_defense_all.GetBool())
		{
			const EmpiresTeamDirector::Board* defendBoard = EmpiresTeamDirectorBoard(team);
			if (defendBoard != nullptr && (defendBoard->baseSiege || defendBoard->allDefend) &&
				defendBoard->alert.valid())
			{
				const Vector home(defendBoard->alert.pos[0], defendBoard->alert.pos[1], defendBoard->alert.pos[2]);
				const float distToHome = Dist2D(origin, home);
				if (EmpiresTeamDirector::ShouldRecallVehicleForBaseSiege(
					defendBoard->baseSiege, defendBoard->cvCriticalAllDefend,
					v.commanderCV, EmpiresLawlietIsCrew(team, client),
					IsApcChassis(chassis), canDamageArmour, distToHome))
				{
					if (!v.goalValid || goalKind != 0 || Dist2D(v.goal, home) > 500.0f)
						RCBOT_DIAG("[RCBOT2] vehicle all-defend userid=%d veh=%d home=(%.0f %.0f %.0f) dist=%.0f siege=%d\n", userId,
							v.vehicleIndex, home.x, home.y, home.z, distToHome, defendBoard->baseSiege ? 1 : 0);
					v.goal = home;
					v.goalValid = true;
					goalKind = 0;
				}
			}
		}
		if (!v.goalValid || goalKind != 2)
		{
			g_flagCapRegistry.Release(v.vehicleIndex);
			v.flagCap.ClearActiveGoal();
		}
		if (v.goalValid && (goalKind != v.goalKind || Dist2D(v.goal, v.goalLogged) > 500.0f))
		{
			static const char* const kKinds[] = {"defend", "hunt", "front", "push", "cv"};
			RCBOT_DIAG("[RCBOT2] vehicle goal userid=%d kind=%s at=(%.0f %.0f %.0f) dist=%.0f fair=%d\n", userId,
				goalKind >= 0 ? kKinds[goalKind] : "-", v.goal.x, v.goal.y, v.goal.z, Dist2D(origin, v.goal), fairIntel ? 1 : 0);
			v.goalKind = goalKind;
			v.goalLogged = v.goal;
		}
	}

	if (v.commanderCV)
	{
		// Boomtanking: only enemy infantry inside the base zone (user: do not chase across the map).
		// Own pick (same rule as the trigger in the commander economy): the general
		// pick above left the target empty in run 154412.
		// New prey only inside the zone; the current one is followed to zone + 1000 (run 154939:
		// dropped at 3034 against 3023 right after the ram started).
		edict_t* prey = nullptr;
		float preyDistance = 3000.0f;
		edict_t* current = v.target.get();
		if (current != nullptr && !current->IsFree() && !CBotGlobals::entityIsAlive(current) &&
			engine->IndexOfEdict(current) == v.cvLastTarget)
			RCBOT_DIAG("[RCBOT2] cv-hunt prey-dead userid=%d prey=%d dist=%.0f speed=%.0f\n", userId,
				engine->IndexOfEdict(current), Dist2D(origin, CBotGlobals::entityOrigin(current)), speed);
		for (int i = 1; v.cvHunt && i <= gpGlobals->maxClients; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || CClassInterface::getTeam(e) != enemyTeam ||
				!CBotGlobals::entityIsAlive(e) || EmpiresVehiclePlayerVehicle(this, e) >= 0)
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			const float d = Dist2D(origin, at) - (e == current ? 500.0f : 0.0f); // stay on the current prey
			const float zone = v.cvZone + (e == current ? 1000.0f : 0.0f);
			if (Dist2D(at, v.cvHome) < zone && std::fabs(at.z - origin.z) < 160.0f && d < preyDistance)
			{
				prey = e;
				preyDistance = d;
			}
		}
		const bool keep = prey != nullptr;
		if (prey != v.target.get())
		{
			v.aimSince = now;
			v.contactSince = 0.0f;
			v.ramming = false;
		}
		v.target = prey;
		if (keep)
			v.cvNoPreySince = 0.0f;
		else if (v.cvNoPreySince == 0.0f)
			v.cvNoPreySince = now;
		const int preyIndex = keep ? engine->IndexOfEdict(prey) : -1;
		if (preyIndex != v.cvLastTarget)
		{
			v.cvLastTarget = preyIndex;
			if (keep)
				++v.cvKillsTried;
			RCBOT_DIAG("[RCBOT2] cv-hunt target userid=%d prey=%d pos=(%.0f %.0f %.0f) dist=%.0f\n", userId, preyIndex,
				origin.x, origin.y, origin.z, keep ? Dist2D(origin, CBotGlobals::entityOrigin(prey)) : -1.0f);
		}
		v.goal = v.cvGoal;
		v.goalValid = true;
	}
	target = v.target.get();
	bool targetGone = false;
	if (target != nullptr)
	{
		const int targetIndex = engine->IndexOfEdict(target);
		if (target->IsFree())
			targetGone = true;
		else if (targetIndex <= gpGlobals->maxClients)
		{
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(target);
			// A killed soldier is not IsDead() at once (revive window): health <= 0 or m_lifeState != 0 ends the target too
			// (human test 26.11.: MG kept firing at bodies; playtest 160813: player killed inside a vehicle).
			targetGone = info == nullptr || info->IsDead() || info->GetHealth() <= 0 ||
				EmpiresPlayerLifeStateDead(target) ||
				EmpiresVehiclePlayerVehicle(this, target) >= 0;
		}
		else if (target->GetClassName() != nullptr &&
			std::strncmp(target->GetClassName(), "emp_building_", 13) == 0)
			targetGone = EmpiresVehicleReadInt(this, target, "m_iHealth", 1) <= 0;
		else
			targetGone = !EmpiresVehicleAlive(this, target);
		if (!targetGone && targetIndex > gpGlobals->maxClients && !v.billNye && !v.commanderCV &&
			rcbot_empires_vehicle_weapon_target_filter.GetBool() &&
			!EmpiresVehicleAim::CanDamageArmour(v.weaponsKnown, v.weaponArmour, v.weaponHeavyLeft))
			targetGone = true;
	}
	if (targetGone)
	{
		target = nullptr;
		v.target = nullptr;
	}
	if (v.billNye && v.ramTargetIndex >= 0 && target == nullptr)
	{
		// Pushed off the map: the vehicle is removed or wrecked at once
		// (run 202417: BE CV fell with the jeep, round ended).
		RCBOT_DIAG("[RCBOT2] billnye target-gone userid=%d target=%d pos=(%.0f %.0f %.0f)\n", userId,
			v.ramTargetIndex, origin.x, origin.y, origin.z);
		v.ramTargetIndex = -1;
	}
	// Push-hold no-LoS escalation runs in Phase 3b (tickEmpiresVehicleCombatFire) after
	// DriveGoal, RepairRetreat, Route, and Steering have finalized ctx.holdGoal / ctx.holdBrake
	// so arrival, handbrake, and escalation share the exact same contract state.

	targetIsVehicle = target != nullptr && (IsClass(target, "emp_vehicle") ||
		IsClass(target, "emp_nf_commander") || IsClass(target, "emp_imp_commander"));
	targetAt = target != nullptr ? CBotGlobals::entityOrigin(target) : Vector(0, 0, 0);
	ctx.targetAimPoint = Vector(0, 0, 0);
	ctx.targetAimPointValid = false;
	if (target != nullptr)
	{
		if (pickedTargetThisTick && target == pickedAimTarget && pickedAimValid)
		{
			ctx.targetAimPoint = pickedAimPoint;
			ctx.targetAimPointValid = true;
		}
		else if (ResolveVehicleTargetSightPoint(vehicle, cannonEye, target, ctx.targetAimPoint))
		{
			ctx.targetAimPointValid = true;
		}
		else
		{
			ctx.targetAimPoint = EntityCenter(target);
			ctx.targetAimPointValid = false;
		}
	}


}

void CBotEmpires::tickEmpiresVehicleCombatFire(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int client = ctx.client;
	const int team = ctx.team;
	const int enemyTeam = ctx.enemyTeam;
	edict_t* const vehicle = ctx.vehicle;
	const Vector& origin = ctx.origin;
	const float heading = ctx.heading;
	const float speed = ctx.speed;
	const int chassis = ctx.chassis;
	const bool armed = ctx.armed;
	const Vector& cannonEye = ctx.cannonEye;
	edict_t* const cannonEdict = ctx.cannonEdict;
	edict_t* const target = ctx.target;
	const bool targetIsVehicle = ctx.targetIsVehicle;
	const Vector& targetAt = ctx.targetAt;
	const float chosen = ctx.chosen;
	float& forward = ctx.forward;
	float& side = ctx.side;
	int& buttons = ctx.buttons;
	QAngle& view = ctx.view;

	// -------- aim and fire
	// The tank turret reads the command's view angles relative to the hull, not as world angles
	// (run 130949: aim 199.5 world, hull model yaw 170.6, shells flew 10 = 170.6 + 199.5; every
	// cannon and MG shot missed). Turn a world direction into the hull frame before sending it.
	const QAngle hullAngles = vehicle->GetCollideable() != nullptr ? vehicle->GetCollideable()->GetCollisionAngles() :
		QAngle(0, 0, 0);
	auto hullView = [&](const Vector& worldDir) {
		matrix3x4_t hull;
		AngleMatrix(hullAngles, hull);
		Vector local;
		VectorIRotate(worldDir, hull, local);
		QAngle out;
		VectorAngles(local, out);
		out.z = 0.0f;
		return out;
	};
	// No target: turret along driving direction, except while reversing in retreat where the
	// turret keeps covering the forward threat/front arc instead of spinning 180 deg backward.
	const float idleTurretYaw = ctx.retreatReversing
		? (v.retreatThreatValid ? YawTo(origin, v.retreatThreatPos) : heading)
		: chosen;
	view = hullView(YawDir(idleTurretYaw));
	if (rcbot_empires_vehicle_shell_trace.GetBool())
		TraceShells(userId, target);
	bool targetLineClearThisTick = false;
	if (target != nullptr)
	{
		// 3.21a: every turret weapon converges on the point the cannon axis hits
		// (CEmpTank::GetWeaponVectors 0x69add0), and the axis runs through the cannon pivot
		// parallel to the view direction. Aim from the pivot, not from hull origin + 90: the NF
		// heavy/medium/APC pivots sit 130-151 above the hull origin, so the MG went over every
		// head (NF heavy 1.6 HP/s vs BE heavy 28.3, RE vehicle-driving.md).
		// 3.21a: the pivot resolved once above (cannonEye/aimCannon), same for sight, movement and fire.
		const Vector eye = cannonEye;
		edict_t* const aimCannon = cannonEdict;
		const int targetIndex = engine->IndexOfEdict(target);
		const bool infantry = targetIndex >= 1 && targetIndex <= gpGlobals->maxClients;
		// Shared visible 3D aim point resolved in Phase 3a (EntityCenter when open, otherwise best
		// visible inward-inset OBB sector — never aim through an occluder at a hidden EntityCenter).
		Vector centre = ctx.targetAimPointValid ? ctx.targetAimPoint : EntityCenter(target);
		const Vector normalCentre = centre;
		bool mgLowAimActive = false;
		// Human test 26.11.: a soldier revived lying keeps a standing-height box, the MG aimed at its
		// centre and fired over him for seconds. Like a gunner who sees no hits: after 1.2 s of MG fire
		// without damage aim at the body on the ground, after 3 s take another target for 10 s.
		// Never lower aim while pitch-limited (already at max depression -> lowering only deadlocks).
		if (infantry && rcbot_empires_vehicle_mg_no_damage.GetBool() && v.mgEngTarget == targetIndex &&
			v.mgEngHp0 > 0 && v.mgEngHpLast >= v.mgEngHp0)
		{
			if (v.mgEngFired >= 3.0f && v.runOverTarget != targetIndex)
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-mg userid=%d stage=2 reason=no-damage-skip target=%d "
					"fired=%.1f hp=%d\n", userId, targetIndex, v.mgEngFired, v.mgEngHpLast);
				v.fireBlockedSkipTarget = targetIndex;
				v.fireBlockedSkipUntil = now + 10.0f;
				v.target = nullptr;           // this frame still finishes with the old target
				v.nextTargetPick = now;       // pick again next frame; inSight() skips this one
				v.mgEngTarget = -1;
			}
			else if (v.mgEngFired >= 1.2f && now >= v.pitchLimitUntil)
			{
				centre.z = CBotGlobals::entityOrigin(target).z + 12.0f;
				mgLowAimActive = true;
				if (v.mgLowAimLogged != targetIndex)
				{
					v.mgLowAimLogged = targetIndex;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-mg userid=%d stage=1 reason=no-damage-aim-low target=%d "
						"fired=%.1f hp=%d\n", userId, targetIndex, v.mgEngFired, v.mgEngHpLast);
				}
			}
		}
		if (targetIndex != v.aimTarget)
		{
			v.aimTarget = targetIndex;
			v.aimVel = Vector(0, 0, 0);
			v.aimLastPos = normalCentre;
			v.aimLastTime = now;
			v.aimDriftNextAt = 0.0f;
		}
		else if (!infantry && !targetIsVehicle)
		{
			// Stationary buildings never move: prevent OBB sector shifts from inducing phantom lead.
			v.aimVel = Vector(0, 0, 0);
			v.aimLastPos = normalCentre;
			v.aimLastTime = now;
		}
		else if (now - v.aimLastTime >= 0.2f)
		{
			const Vector measured = (normalCentre - v.aimLastPos) / (now - v.aimLastTime);
			v.aimVel = measured.Length() < 2500.0f ? v.aimVel * 0.5f + measured * 0.5f : Vector(0, 0, 0);
			v.aimLastPos = normalCentre;
			v.aimLastTime = now;
		}
		// vehicle_weapons.txt: "Speed"/"Gravity" apply only to projectile types 1-4; machine guns
		// (type 0) fire hitscan bullets with a tracer, so no lead on infantry (3.21: with the old
		// range/1000 lead, moving infantry at 500-900 took 1.5 HP/s vs 18.9 standing, run 211230).
		// Standard Cannon 3300 u/s, gravity 0.5, splash 250.
		// 3.10f: with only missiles loaded in the active group (no cannon), lead at 2300 u/s without drop.
		// TODO 43: when firing cannon splash at infantry (tank carries no anti-infantry MG),
		// use cannon ballistics and aim lower near their feet for reliable splash hits.
		const bool cannonInfFallback = infantry && v.weaponsKnown && !v.weaponAntiInfMgLeft && v.weaponHeavyInf != 0;
		if (cannonInfFallback && !mgLowAimActive)
			centre.z = CBotGlobals::entityOrigin(target).z + 16.0f;
		const float range = (centre - eye).Length();
		const EmpiresVehicleAim::BallisticsResult ballistics = EmpiresVehicleAim::ChooseBallistics(
			range, infantry && !cannonInfFallback,
			!v.weaponsKnown || v.weaponActiveCannonLoaded, v.weaponsKnown && v.weaponActiveMissileLoaded,
			v.activeCannonWeaponId, v.activeMissileWeaponId);
		const float flight = ballistics.flightTime;
		Vector aim = centre + v.aimVel * flight;
		aim.z += ballistics.gravityDropZ; // drop at sv_gravity 600 (assumed), 0 for MG and missiles
		QAngle worldView;
		VectorAngles(aim - eye, worldView);
		// Offset-MG parallax compensation: CEmpTank::GetWeaponVectors (0x69af23) ignores players
		// (CEmpGameRules::ShouldCollide(8, 14) == 0), so tanks with offset MGs (NF Heavy -31.2 HU
		// left, BE Med +30 HU right, NF Med +20 HU up) converge on the ground behind a soldier and
		// miss him laterally/vertically. Trace past the soldier to find that convergence point and
		// shift the cannon aim so the MG ray passes through his chest.
		if (infantry && !cannonInfFallback && !mgLowAimActive && range > 1.0f && enginetrace != nullptr &&
			EmpiresVehicleAim::HasMgParallaxOffset(chassis, false))
		{
			const Vector rayDir = (aim - eye) / range;
			Ray_t behindRay;
			behindRay.Init(aim, aim + rayDir * 4000.0f);
			CTraceFilterNoPlayers behindFilter;
			trace_t behindHit;
			enginetrace->TraceRay(behindRay, MASK_SOLID, &behindFilter, &behindHit);
			const float behindDist = (!behindHit.startsolid && behindHit.fraction < 1.0f)
				? (behindHit.fraction * 4000.0f) : -1.0f;
			float rightShift = 0.0f, upShift = 0.0f;
			EmpiresVehicleAim::MgParallaxAimShift(chassis, false, range, behindDist, rightShift, upShift);
			if (rightShift != 0.0f || upShift != 0.0f)
			{
				Vector fwdVec, rightVec, upVec;
				AngleVectors(worldView, &fwdVec, &rightVec, &upVec);
				aim += rightVec * rightShift + upVec * upShift;
				const float minAimZ = CBotGlobals::entityOrigin(target).z + 18.0f;
				if (aim.z < minAimZ)
					aim.z = minAimZ;
				VectorAngles(aim - eye, worldView);
			}
		}
		// Wave 3 (Task 5): Human-like vehicle aim error (bell-curve drift + movement error from
		// bot_empires_combat_aim.h). Exempts stationary buildings so K4 structure destruction stays exact.
		const bool stationaryBuilding = !infantry && !targetIsVehicle;
		const float aimErrScale = rcbot_empires_vehicle_aim_error.GetFloat();
		if (aimErrScale > 0.0f && !stationaryBuilding && range > 1.0f)
		{
			if (now >= v.aimDriftNextAt || now < v.aimSince)
			{
				v.aimDriftBellYaw = EmpiresCombatAim::BellNoise(
					randomFloat(-1.0f, 1.0f), randomFloat(-1.0f, 1.0f), randomFloat(-1.0f, 1.0f));
				v.aimDriftBellPitch = EmpiresCombatAim::BellNoise(
					randomFloat(-1.0f, 1.0f), randomFloat(-1.0f, 1.0f), randomFloat(-1.0f, 1.0f));
				v.aimDriftNextAt = now + EmpiresCombatAim::kBaseErrorResampleSeconds;
			}
			EmpiresVehicleAim::VehicleAimErrorInput errIn;
			errIn.errorScale = aimErrScale;
			errIn.stationaryBuilding = false;
			errIn.infantryTarget = infantry;
			errIn.range = range;
			errIn.timeOnTarget = now - v.aimSince;
			errIn.ownSpeed = speed;
			errIn.targetSpeed = Vector(v.aimVel.x, v.aimVel.y, 0.0f).Length();
			errIn.aimSkill = m_pProfile != nullptr ? m_pProfile->m_fAimSkill : 0.75f;
			errIn.bellYaw = v.aimDriftBellYaw;
			errIn.bellPitch = v.aimDriftBellPitch;
			const EmpiresVehicleAim::VehicleAimErrorOffset errOff =
				EmpiresVehicleAim::ComputeVehicleAimError(errIn);
			if (errOff.rightOffset != 0.0f || errOff.upOffset != 0.0f)
			{
				Vector fwdVec, rightVec, upVec;
				AngleVectors(worldView, &fwdVec, &rightVec, &upVec);
				aim += rightVec * errOff.rightOffset + upVec * errOff.upOffset;
				VectorAngles(aim - eye, worldView);
			}
		}
		view = hullView(aim - eye);
		// Minimum range (user 25.11.: every vehicle has its own distance below which it cannot aim
		// at the ground or at players): the game clamps the requested cannon pitch to the
		// chassis limits (CEmpTankCannon::SetTargetRotation 0x3e6d50, front/rear blended), and
		// every turret weapon follows the cannon axis. A clamped pitch means the target is out of
		// reach: hold fire and open the range instead of wasting rounds into the ground.
		// Check pitch limits against normalCentre so no-damage-aim-low cannot self-lock into pitch-limit.
		if (aimCannon != nullptr && rcbot_empires_vehicle_pitch_limit.GetBool() && now - v.aimSince > 0.8f)
		{
			// m_fDesiredLocalPitch reads 0 on the server (runs 130931/130951); the cannon's limits are
			// readable, so clamp the request ourselves (Source pitch: positive = down).
			float minFront = 0.0f, maxFront = 0.0f;
			if (ReadEntityFloat(aimCannon, "m_fMinPitch", minFront) && ReadEntityFloat(aimCannon, "m_fMaxPitch", maxFront) &&
				maxFront > minFront)
			{
				float minRear = minFront, maxRear = maxFront;
				ReadEntityFloat(aimCannon, "m_fMinPitchRear", minRear);
				ReadEntityFloat(aimCannon, "m_fMaxPitchRear", maxRear);
				const QAngle pitchCheckView = mgLowAimActive ? hullView(normalCentre - eye) : view;
				float minPitch = minFront, maxPitch = maxFront;
				EmpiresVehicleAim::BlendedPitchLimits(pitchCheckView.y, minFront, maxFront, minRear, maxRear, minPitch, maxPitch);
				if (v.pitchRangeLogged != v.vehicleIndex)
				{
					v.pitchRangeLogged = v.vehicleIndex;
					RCBOT_DIAG("[RCBOT2] vehicle pitch-range userid=%d veh=%d chassis=%d min=%.1f max=%.1f rear=(%.1f %.1f) pivot_dz=%.0f\n",
						userId, v.vehicleIndex, chassis, minFront, maxFront, minRear, maxRear, eye.z - origin.z);
				}
				const float wantPitch = NormalizeYaw(pitchCheckView.x);
				const float gotPitch = (std::min)((std::max)(wantPitch, minPitch), maxPitch);
				const float miss = wantPitch - gotPitch; // > 0: wanted further down
				const float pitchThreshold = infantry ? 2.0f : 3.0f;
				if (std::fabs(miss) > pitchThreshold)
				{
					v.pitchLimitUntil = now + 1.5f;
					v.pitchLimitDown = miss > 0.0f;
					if (now >= v.pitchLimitLogAt)
					{
						v.pitchLimitLogAt = now + 5.0f;
						RCBOT_DIAG("[RCBOT2] vehicle pitch-limit userid=%d chassis=%d target=%d dist=%.0f dz=%.0f want=%.1f got=%.1f %s\n",
							userId, chassis, targetIndex, Dist2D(origin, normalCentre), eye.z - normalCentre.z, wantPitch,
							gotPitch, v.pitchLimitDown ? "too-close" : "too-high");
					}
				}
			}
		}
		if (armed)
		{
			float heat = 0.0f;
			ReadEntityFloat(vehicle, "m_flVehicleHeat", heat);
			const float distance = Dist2D(origin, targetAt);
			const char* blockWhy = "";
			float blockFrac = 1.0f;
			int blockIndex = -1;
			Vector blockEnd(0, 0, 0);
			const bool lineClear = HasClearFireLine(m_pEdict, vehicle, eye, target, &blockWhy, &blockFrac,
				&blockIndex, &blockEnd, !infantry,
				ctx.targetAimPointValid ? &ctx.targetAimPoint : nullptr);
			targetLineClearThisTick = lineClear;
			if (lineClear)
			{
				v.fightSight = now;
				v.fireBlockedSince = 0.0f;
				v.fireBlockedStage = 0;
				v.fireBlockedFlankUntil = 0.0f;
			}
			else if (!infantry && distance < 1500.0f)
			{
				if (v.fireBlockedTarget != targetIndex || v.fireBlockedSince <= 0.0f)
				{
					v.fireBlockedTarget = targetIndex;
					v.fireBlockedSince = now;
					v.fireBlockedStage = 0;
				}
				const float blockedFor = now - v.fireBlockedSince;
				edict_t* blockEdict = blockIndex > 0 ? engine->PEntityOfEntIndex(blockIndex) : nullptr;
				const char* blockCls = blockEdict != nullptr && blockEdict->GetClassName() != nullptr ?
					blockEdict->GetClassName() : "-";
				if (v.fireBlockedStage == 0 && blockedFor >= 6.0f)
				{
					v.fireBlockedStage = 1;
					v.fightDir = v.fightDir == 0.0f ? (randomFloat(0.0f, 1.0f) < 0.5f ? 1.0f : -1.0f) : -v.fightDir;
					v.fireBlockedFlankUntil = now + 6.0f;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle userid=%d stage=1 reason=fire-blocked target=%d dist=%.0f "
						"by=%s blocker=%d(%s)\n", userId, targetIndex, distance, blockWhy, blockIndex, blockCls);
				}
				else if (v.fireBlockedStage == 1 && blockedFor >= 14.0f)
				{
					v.fireBlockedStage = 2;
					v.fireBlockedSkipTarget = targetIndex;
					v.fireBlockedSkipUntil = now + 15.0f;
					v.fireBlockedSince = 0.0f;
					v.fireBlockedFlankUntil = 0.0f;
					v.target = nullptr;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle userid=%d stage=2 reason=fire-blocked-skip target=%d dist=%.0f "
						"by=%s blocker=%d(%s)\n", userId, targetIndex, distance, blockWhy, blockIndex, blockCls);
				}
				if (now >= v.nextAimLog)
				{
					v.nextAimLog = now + 5.0f;
					RCBOT_DIAG("[RCBOT2] vehicle fire-blocked userid=%d target=%d dist=%.0f by=%s frac=%.2f blocker=%d(%s) "
						"eye=(%.0f %.0f %.0f) end=(%.0f %.0f %.0f)\n", userId, targetIndex, distance, blockWhy, blockFrac,
						blockIndex, blockCls, eye.x, eye.y, eye.z, blockEnd.x, blockEnd.y, blockEnd.z);
				}
			}
			// 3.21a: fire once the turret really points at the target instead of a blind 1.2 s.
			// Chassis without a rotatable turret (no turret, or m_fMinYaw == m_fMaxYaw) keep the delay.
			bool aimReady = false;
			{
				int alignTurretIndex = -1;
				edict_t* alignTurret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, alignTurretIndex) &&
					alignTurretIndex > 0 && alignTurretIndex < gpGlobals->maxEntities ?
					engine->PEntityOfEntIndex(alignTurretIndex) : nullptr;
				float minYaw = 0.0f, maxYaw = 0.0f;
				const bool yawRangeKnown = alignTurret != nullptr && !alignTurret->IsFree() &&
					ReadEntityFloat(alignTurret, "m_fMinYaw", minYaw) && ReadEntityFloat(alignTurret, "m_fMaxYaw", maxYaw);
				EmpiresVehicleAim::TurretAlignInput alignIn;
				alignIn.alignCheckEnabled = rcbot_empires_vehicle_turret_align.GetBool();
				alignIn.hasRotatableTurret = EmpiresVehicleAim::HasRotatableTurret(yawRangeKnown, minYaw, maxYaw);
				// turret models face local +X: collision yaw = barrel world yaw (runs 121856/121916)
				alignIn.turretYawDeg = alignIn.hasRotatableTurret && alignTurret->GetCollideable() != nullptr ?
					alignTurret->GetCollideable()->GetCollisionAngles().y : 0.0f;
				alignIn.wantYawDeg = worldView.y;
				alignIn.aimedForSeconds = now - v.aimSince;
				alignIn.infantryTarget = infantry;
				alignIn.targetRange = range;
				alignIn.longShot = v.returnFire.longShot && targetIsVehicle;
				const EmpiresVehicleAim::TurretAlignResult align = EmpiresVehicleAim::TurretAlignedToFire(alignIn);
				aimReady = align.canFire;
				if (lineClear && align.fallbackEscalated &&
					(v.turretAlignTarget != targetIndex || now >= v.turretAlignLogAt))
				{
					v.turretAlignTarget = targetIndex;
					v.turretAlignLogAt = now + 10.0f;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-aim userid=%d stage=1 reason=turret-not-aligned "
						"target=%d chassis=%d yaw_err=%.0f aimed_for=%.1f yaw_range=(%.0f %.0f)\n", userId, targetIndex,
						chassis, align.yawErrorDeg, alignIn.aimedForSeconds, minYaw, maxYaw);
				}
			}
			// TODO 58: Refresh turret weapons and switch fire groups as soon as we have a clear target
			// (overlapping turret rotation instead of waiting for aimReady first).
			bool fireGroupHold = false;
			if (lineClear && heat < 80.0f && now >= v.pitchLimitUntil)
			{
				if (now - v.weaponReadAt >= 0.25f || v.weaponReadAt > now)
				{
					v.weaponReadAt = now;
					int turretIndex = -1;
					edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) &&
						turretIndex > 0 && turretIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(turretIndex) : nullptr;
					ReadVehicleWeapons(this, turret, v);
				}
				if (helpers != nullptr)
				{
					const EmpiresVehicleAim::FireGroupDecision groupDecision = EmpiresVehicleAim::DecideFireGroupSwitch(
						v.weaponsKnown, v.weaponGroup, v.weaponGroupCount, rcbot_empires_vehicle_missiles.GetBool(),
						infantry, now, v.fireGroupSentAt);
					fireGroupHold = groupDecision.suppressFireThisTick;
					if (fireGroupHold)
						++v.fireGroupHeld;
					const int wantGroup = groupDecision.wantGroup;
					if (groupDecision.sendSwitch)
					{
						v.fireGroupSentAt = now;
						char cmd[48];
						snprintf(cmd, sizeof(cmd), "emp_change_vehicweap %d\n", wantGroup + 1);
						helpers->ClientCommand(m_pEdict, cmd);
						RCBOT_DIAG("[RCBOT2] vehicle fire-group userid=%d from=%d to=%d target=%d infantry=%d dist=%.0f "
							"held_before=%d\n", userId, v.weaponGroup + 1, wantGroup + 1, targetIndex, infantry ? 1 : 0, distance,
							v.fireGroupHeld);
						v.fireGroupHeld = 1; // this tick
						v.weaponReadAt = -1.0f; // read the new group on the next tick
					}
				}
			}
			if (lineClear && aimReady && heat < 80.0f && now >= v.pitchLimitUntil)
			{
				// Fallback when the turret arrays cannot be read: the bot's 2+2 loadout has the
				// cannon on IN_ATTACK (Primary) and the MG on IN_ATTACK2 (Secondary; APC has MG on IN_ATTACK).
				const int kCannon = IN_ATTACK;
				const int kMachineGun = IsApcChassis(chassis) ? IN_ATTACK : IN_ATTACK2;
				const char* why = "fallback";
				if (infantry)
				{
					buttons |= EmpiresVehicleAim::SelectInfantryWeaponButton(
						v.weaponsKnown, v.weaponAntiInfMgPure, v.weaponMgPure, v.weaponMgMixed,
						v.weaponMgLeft, v.weaponAntiInfMgLeft, v.weaponHeavyInf, distance,
						EmpiresVehicleAim::kVehicleMgInfantryAcquireRange, kMachineGun, why);
				}
				else if (v.weaponsKnown)
				{
					const bool longShot = v.returnFire.longShot && targetIsVehicle;
					const bool returnFire = longShot && v.returnFire.Active(targetIndex, now);
					const float targetSpeed = Vector(v.aimVel.x, v.aimVel.y, 0.0f).Length();
					if (longShot && !EmpiresVehicleAim::LongShotWorthwhile(flight, targetSpeed, returnFire))
						why = "long-shot-wait";
					else
						buttons |= EmpiresVehicleAim::SelectArmourWeaponButton(
							v.weaponArmour, v.weaponHeavyLeft, distance, why,
							EmpiresVehicleAim::ArmourFireLimit(longShot, returnFire));
					if (longShot && (buttons & (IN_ATTACK | IN_ATTACK2)) != 0 && now >= v.returnFire.shotLogAt)
					{
						v.returnFire.shotLogAt = now + 2.0f;
						RCBOT_DIAG("[RCBOT2] vehicle far-fire userid=%d target=%d dist=%.0f flight=%.1f target_speed=%.0f "
							"reason=%s rounds=%d\n", userId, targetIndex, distance, flight, targetSpeed,
							returnFire ? "return-fire" : "in-sight", v.weaponHeavyTotal);
					}
				}
				else if (distance < 4000.0f)
					buttons |= kCannon;
				if (fireGroupHold)
				{
					buttons &= ~(IN_ATTACK | IN_ATTACK2);
					why = "fire-group-switch";
				}
				// Wave 3 (Task 5): Building/turret no-damage guard (e.g. shells blocked by a fence,
				// railing, or unseen lip). After 4 s without real HP loss (unless an enemy engineer is
				// actively repairing), reposition/flank; after 8 s temporarily skip the target.
				if (!infantry && !targetIsVehicle && ((buttons & (IN_ATTACK | IN_ATTACK2)) != 0))
				{
					const int bldHp = EmpiresVehicleReadInt(this, target, "m_iHealth", -1);
					if (bldHp > 0)
					{
						const bool gap = now - v.structFireLastTick > 2.5f;
						if (v.structFireTarget != targetIndex || gap)
						{
							v.structFireTarget = targetIndex;
							v.structFireHp0 = bldHp;
							v.structFireHpLast = bldHp;
							v.structFireTime = 0.0f;
							v.structFireStage = 0;
						}
						else
						{
							const float dt = (std::min)(now - v.structFireLastTick, 0.25f);
							v.structFireTime += dt;
						}
						bool enemyRepairing = bldHp > v.structFireHpLast;
						if (!enemyRepairing && playerinfomanager != nullptr)
						{
							const Vector bldPos = CBotGlobals::entityOrigin(target);
							const char* enemyKit = enemyTeam == 2 ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
							for (int ei = 1; ei <= gpGlobals->maxClients && !enemyRepairing; ++ei)
							{
								edict_t* ep = engine->PEntityOfEntIndex(ei);
								if (ep == nullptr || ep->IsFree() || CClassInterface::getTeam(ep) != enemyTeam ||
									!CBotGlobals::entityIsAlive(ep))
									continue;
								if (Dist2D(CBotGlobals::entityOrigin(ep), bldPos) > 280.0f)
									continue;
								const edict_t* ewep = CClassInterface::getCurrentWeapon(ep);
								if (ewep != nullptr && !ewep->IsFree() && ewep->GetClassName() != nullptr &&
									std::strcmp(ewep->GetClassName(), enemyKit) == 0)
									enemyRepairing = true;
							}
						}
						if (bldHp < v.structFireHp0)
						{
							v.structFireHp0 = bldHp;
							v.structFireTime = 0.0f;
							v.structFireStage = 0;
						}
						else if (enemyRepairing)
						{
							v.structFireTime = 0.0f;
						}
						v.structFireHpLast = bldHp;
						v.structFireLastTick = now;

						const int noDmgStage = EmpiresVehicleAim::EvaluateStructureNoDamage(
							v.structFireTime, v.structFireHp0, bldHp, enemyRepairing, v.structFireStage);
						const char* tgtCls = target->GetClassName() != nullptr ? target->GetClassName() : "?";
						if (noDmgStage == 1)
						{
							v.structFireStage = 1;
							v.fightDir = v.fightDir == 0.0f ? (randomFloat(0.0f, 1.0f) < 0.5f ? 1.0f : -1.0f) : -v.fightDir;
							v.fireBlockedFlankUntil = now + 5.0f;
							RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-fire userid=%d stage=1 reason=building-no-damage-reposition "
								"target=%d class=%s fired=%.1f hp=%d\n", userId, targetIndex, tgtCls, v.structFireTime, bldHp);
						}
						else if (noDmgStage == 2)
						{
							v.structFireStage = 2;
							v.fireBlockedSkipTarget = targetIndex;
							v.fireBlockedSkipUntil = now + 15.0f;
							v.target = nullptr;
							v.nextTargetPick = now;
							v.structFireTarget = -1;
							RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-fire userid=%d stage=2 reason=building-no-damage-skip "
								"target=%d class=%s fired=%.1f hp=%d\n", userId, targetIndex, tgtCls, v.structFireTime, bldHp);
						}
					}
				}
				// 3.21 diagnosis: one line per MG engagement on infantry (fire time, time the target
				// moved > 80 u/s, health at start and end).
				{
					const bool mgFire = infantry && (std::strcmp(why, "mg") == 0 ||
						std::strcmp(why, "cannon-inf") == 0 || std::strcmp(why, "mg-ap-fallback") == 0);
					const bool gap = now - v.mgEngLastTick > 2.0f;
					if (v.mgEngTarget >= 0 && (gap || (mgFire && targetIndex != v.mgEngTarget)))
					{
						RCBOT_DIAG("[RCBOT2] vehicle mg-engage userid=%d target=%d fired=%.1f moving=%.1f dist=%.0f hp=%d->%d "
							"chassis=%d hull_off=%.0f turret_off=%.0f\n",
							userId, v.mgEngTarget, v.mgEngFired, v.mgEngMoving,
							v.mgEngTicks > 0 ? v.mgEngDistSum / v.mgEngTicks : 0.0f, v.mgEngHp0, v.mgEngHpLast, chassis,
							v.mgEngTicks > 0 ? v.mgEngHullOff / v.mgEngTicks : -1.0f,
							v.mgEngTicks > 0 ? v.mgEngTurretOff / v.mgEngTicks : -1.0f);
						v.mgEngTarget = -1;
					}
					if (mgFire)
					{
						IPlayerInfo* tinfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(target) : nullptr;
						const int hp = tinfo != nullptr && !tinfo->IsDead() ? tinfo->GetHealth() : 0;
						if (v.mgEngTarget != targetIndex)
						{
							v.mgEngTarget = targetIndex;
							v.mgEngFired = v.mgEngMoving = v.mgEngDistSum = 0.0f;
							v.mgEngTicks = 0;
							v.mgEngHp0 = hp;
							v.mgEngHullOff = v.mgEngTurretOff = 0.0f;
						}
						else
						{
							const float dt = (std::min)(now - v.mgEngLastTick, 0.2f);
							v.mgEngFired += dt;
							if (Vector(v.aimVel.x, v.aimVel.y, 0.0f).Length() > 80.0f)
								v.mgEngMoving += dt;
						}
						v.mgEngHpLast = hp;
						v.mgEngDistSum += distance;
						float signedYawErr = 0.0f;
						int mgClipAmmo = -1;
						{
							const float want = YawTo(origin, centre);
							const QAngle hullAng = vehicle->GetCollideable() != nullptr ?
								vehicle->GetCollideable()->GetCollisionAngles() : QAngle(0, 0, 0);
							v.mgEngHullOff += std::fabs(NormalizeYaw(hullAng.y + 90.0f - want));
							int turretIndex = -1;
							edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) &&
								turretIndex > 0 && turretIndex < gpGlobals->maxEntities ?
								engine->PEntityOfEntIndex(turretIndex) : nullptr;
							const QAngle turretAng = turret != nullptr && turret->GetCollideable() != nullptr ?
								turret->GetCollideable()->GetCollisionAngles() : QAngle(0, 0, 0);
							// turret models face local +X (measured: +90 read 88-92 while aligned, runs 121856/121916)
							v.mgEngTurretOff += std::fabs(NormalizeYaw(turretAng.y - want));
							signedYawErr = NormalizeYaw(turretAng.y - worldView.y);
							if (rcbot_empires_vehicle_shell_trace.GetBool() && turret != nullptr)
							{
								std::int32_t wIds[8], wAmmo[8];
								if (ReadTurretArray(turret, "m_iWeapon", wIds) && ReadTurretArray(turret, "m_iWeaponAmmo", wAmmo))
								{
									for (int wi = 0; wi < 8; ++wi)
									{
										if (EmpiresVehicleAim::IsMgWeaponId(wIds[wi]))
										{
											mgClipAmmo = wAmmo[wi];
											break;
										}
									}
								}
							}
						}
						++v.mgEngTicks;
						v.mgEngLastTick = now;
						if (rcbot_empires_vehicle_shell_trace.GetBool())
						{
							static int s_mgSecUser = -1, s_mgSecTarget = -1, s_mgSecHp0 = 0, s_mgSecAmmo0 = -1, s_mgSecTicks = 0;
							static float s_mgSecStart = 0.0f, s_mgSecYawSum = 0.0f, s_mgSecYawMax = 0.0f;
							if (s_mgSecUser != userId || s_mgSecTarget != targetIndex || now - s_mgSecStart > 2.0f)
							{
								s_mgSecUser = userId;
								s_mgSecTarget = targetIndex;
								s_mgSecStart = now;
								s_mgSecHp0 = hp;
								s_mgSecAmmo0 = mgClipAmmo;
								s_mgSecTicks = 0;
								s_mgSecYawSum = 0.0f;
								s_mgSecYawMax = 0.0f;
							}
							const float absYaw = std::fabs(signedYawErr);
							s_mgSecYawSum += absYaw;
							if (absYaw > s_mgSecYawMax) s_mgSecYawMax = absYaw;
							++s_mgSecTicks;
							const float win = now - s_mgSecStart;
							if (win >= 1.0f || hp <= 0)
							{
								Vector tmins(0, 0, 0), tmaxs(0, 0, 0);
								if (target->GetCollideable() != nullptr)
									target->GetCollideable()->WorldSpaceSurroundingBounds(&tmins, &tmaxs);
								const Vector tOrig = CBotGlobals::entityOrigin(target);
								const int shots = (s_mgSecAmmo0 >= 0 && mgClipAmmo >= 0 && s_mgSecAmmo0 >= mgClipAmmo) ?
									(s_mgSecAmmo0 - mgClipAmmo) : -1;
								const int dmg = s_mgSecHp0 - hp;
								RCBOT_DIAG("[RCBOT2] vehicle mg-sec userid=%d ch=%d dist=%.0f dt=%.2f shots=%d hp=%d->%d dmg=%d hp_s=%.1f "
									"yerr_avg=%.1f yerr_max=%.1f yerr_s=%.1f wpitch=%.1f lpitch=%.1f hull_pr=(%.1f %.1f) vspd=%.0f "
									"tspd=%.0f tbox_h=%.0f aim_dz=%.1f eye_dz=%.1f heat=%.0f\n",
									userId, chassis, distance, win, shots, s_mgSecHp0, hp, dmg, win > 0.05f ? dmg / win : 0.0f,
									s_mgSecTicks > 0 ? s_mgSecYawSum / s_mgSecTicks : 0.0f, s_mgSecYawMax, signedYawErr,
									NormalizeYaw(worldView.x), NormalizeYaw(view.x), hullAngles.x, hullAngles.z, speed,
									Vector(v.aimVel.x, v.aimVel.y, 0.0f).Length(), tmaxs.z - tmins.z,
									aim.z - tOrig.z, eye.z - origin.z, heat);
								s_mgSecStart = now;
								s_mgSecHp0 = hp;
								s_mgSecAmmo0 = mgClipAmmo;
								s_mgSecTicks = 0;
								s_mgSecYawSum = 0.0f;
								s_mgSecYawMax = 0.0f;
							}
						}
					}
				}
				if (now >= v.nextAimLog - 3.5f && now >= v.nextAimCheck && rcbot_empires_vehicle_shell_trace.GetBool())
				{
					v.nextAimCheck = now + 1.5f;
					// Diagnosis: where turret and cannon really point (world collision angles; models
					// face local +Y, so the barrel's world yaw is entity yaw + 90).
					int turretIndex = -1;
					edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) &&
						turretIndex > 0 && turretIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(turretIndex) : nullptr;
					edict_t* cannon = nullptr;
					float cannonDist = 400.0f;
					for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
					{
						edict_t* e = engine->PEntityOfEntIndex(i);
						if (!IsClass(e, "emp_tank_cannon"))
							continue;
						const float d = (CBotGlobals::entityOrigin(e) - origin).Length();
						if (d < cannonDist)
						{
							cannonDist = d;
							cannon = e;
						}
					}
					const QAngle hullAng = vehicle->GetCollideable() != nullptr ? vehicle->GetCollideable()->GetCollisionAngles() : QAngle(0, 0, 0);
					const QAngle turretAng = turret != nullptr && turret->GetCollideable() != nullptr ?
						turret->GetCollideable()->GetCollisionAngles() : QAngle(0, 0, 0);
					const QAngle cannonAng = cannon != nullptr && cannon->GetCollideable() != nullptr ?
						cannon->GetCollideable()->GetCollisionAngles() : QAngle(0, 0, 0);
					const Vector cannonAt = cannon != nullptr ? CBotGlobals::entityOrigin(cannon) : Vector(0, 0, 0);
					float minYaw = -999.0f, maxYaw = -999.0f, wantYaw = -999.0f, turnSpeed = -999.0f;
					float wantPitch = -999.0f, minPitch = -999.0f, maxPitch = -999.0f;
					if (turret != nullptr)
					{
						ReadEntityFloat(turret, "m_fMinYaw", minYaw);
						ReadEntityFloat(turret, "m_fMaxYaw", maxYaw);
						ReadEntityFloat(turret, "m_fDesiredLocalYaw", wantYaw);
						ReadEntityFloat(turret, "m_fTurretTurnSpeed", turnSpeed);
					}
					if (cannon != nullptr)
					{
						ReadEntityFloat(cannon, "m_fDesiredLocalPitch", wantPitch);
						ReadEntityFloat(cannon, "m_fMinPitch", minPitch);
						ReadEntityFloat(cannon, "m_fMaxPitch", maxPitch);
					}
					const float* turretRot = turret != nullptr ? EntityFloatProp(turret, "m_angRotation") : nullptr;
					const float* hullRot = EntityFloatProp(vehicle, "m_angRotation");
					const float* cannonRot = cannon != nullptr ? EntityFloatProp(cannon, "m_angRotation") : nullptr;
					float targetTotal = -1.0f;
					ReadEntityFloat(target, "m_flTotalHealth", targetTotal);
					RCBOT_DIAG("[RCBOT2] vehicle target-health userid=%d target=%d m_iHealth=%d m_flTotalHealth=%.1f\n", userId,
						targetIndex, EmpiresVehicleReadInt(this, target, "m_iHealth", -1), targetTotal);
					RCBOT_DIAG("[RCBOT2] vehicle aim-props userid=%d turret=%d yaw_range=(%.1f %.1f) desired_local_yaw=%.1f "
						"turn=%.1f desired_local_pitch=%.1f pitch_range=(%.1f %.1f) rot_hull=(%.1f %.1f) rot_turret=(%.1f %.1f) "
						"rot_cannon=(%.1f %.1f)\n", userId, turretIndex, minYaw, maxYaw,
						wantYaw, turnSpeed, wantPitch, minPitch, maxPitch, hullRot ? hullRot[0] : -999.0f,
						hullRot ? hullRot[1] : -999.0f, turretRot ? turretRot[0] : -999.0f, turretRot ? turretRot[1] : -999.0f,
						cannonRot ? cannonRot[0] : -999.0f, cannonRot ? cannonRot[1] : -999.0f);
					RCBOT_DIAG("[RCBOT2] vehicle aim-check userid=%d want=(%.1f %.1f) hull=(%.1f %.1f %.1f) turret=(%.1f %.1f) "
						"cannon=%d(%.1f %.1f %.1f) cannon_at=(%.0f %.0f %.0f) eye_z=%.0f aim=(%.0f %.0f %.0f) aimed_for=%.1f\n",
						userId, worldView.x, worldView.y, hullAng.x, NormalizeYaw(hullAng.y + 90.0f), hullAng.z, turretAng.x,
						NormalizeYaw(turretAng.y + 90.0f), cannon != nullptr ? engine->IndexOfEdict(cannon) : -1, cannonAng.x,
						NormalizeYaw(cannonAng.y + 90.0f), cannonAng.z, cannonAt.x, cannonAt.y, cannonAt.z, eye.z,
						aim.x, aim.y, aim.z, now - v.aimSince);
				}
				if (now >= v.nextAimLog)
				{
					v.nextAimLog = now + 5.0f;
					RCBOT_DIAG("[RCBOT2] vehicle fire userid=%d target=%d infantry=%d dist=%.0f buttons=%s%s why=%s lead=%.0f ballistics=%d weapons=%s\n",
						userId, targetIndex, infantry ? 1 : 0, distance,
						(buttons & IN_ATTACK) ? "a1" : "", (buttons & IN_ATTACK2) ? "a2" : "", why,
						(aim - centre).Length(), static_cast<int>(ballistics.mode), v.weaponsKnown ? v.weaponSummary : "unknown");
				}
			}
		}
	}

	// Unified push-hold no-LoS escalation contract (Etappe A3 2/2, bot_empires_vehicle_push_contract.h):
	// Coupled directly to the same arrival & holdBrake contract as vehicle_drive so a dead radius
	// corridor between holdBrake and escalation is impossible. Only a real clear shot, leaving
	// goalKind == 3, retreating, or switching buildings resets noLoSSeconds; push-spread/crowded
	// re-evaluations preserve progress.
	if (v.goalKind != 3 || !v.goalValid || v.retreating || v.commanderCV || v.billNye)
	{
		v.pushHoldState.ResetOnGoalLeft();
	}
	else if (target != nullptr && targetLineClearThisTick)
	{
		v.pushHoldState.ResetOnClearShot();
	}
	else
	{
		const Vector pushGoalPos = v.pushHoldKnown ? v.pushHold : v.goal;
		const bool drivingToPushStand = Dist2D(ctx.holdGoal, pushGoalPos) <= 50.0f;
		EmpiresVehiclePushContract::PushHoldStateInput escIn;
		escIn.goalKind = v.goalKind;
		escIn.goalValid = v.goalValid && drivingToPushStand;
		escIn.pushHoldKnown = v.pushHoldKnown;
		escIn.holdBrakeEnabled = rcbot_empires_vehicle_hold_brake.GetBool();
		escIn.escalateEnabled = rcbot_empires_vehicle_push_hold_escalate.GetBool();
		escIn.hasTarget = (target != nullptr);
		escIn.hasPushTargetLoS = targetLineClearThisTick;
		escIn.commanderCV = v.commanderCV;
		escIn.retreating = v.retreating;
		escIn.padInside = v.padInside;
		escIn.lawlietHold = ctx.lawlietHold;
		escIn.billNye = v.billNye;
		escIn.applyManeuver = ctx.applyManeuver;
		escIn.crowdedFallback = v.pushHoldState.crowdedFallback;
		escIn.speed = speed;
		escIn.distToHoldGoal = Dist2D(origin, pushGoalPos);
		const EmpiresVehiclePushContract::PushHoldStateResult escRes =
			EmpiresVehiclePushContract::EvaluatePushHoldState(escIn);
		const bool countEsc = escRes.countNoLoSEscalation ||
			(rcbot_empires_vehicle_push_hold_escalate.GetBool() && drivingToPushStand &&
				ctx.holdBrake && target == nullptr && !targetLineClearThisTick);
		const int escStage = v.pushHoldState.AdvanceNoLoS(now, countEsc, v.pushHoldFails);
		if (escStage > 0)
		{
			const Vector failedHold = v.pushHoldKnown ? v.pushHold : pushGoalPos;
			if (v.pushHoldKnown && v.pushHoldBadCount < 4)
				v.pushHoldBad[v.pushHoldBadCount++] = v.pushHold;
			ReleaseWaitSpot(v.vehicleIndex);
			v.pushHoldKnown = false;
			v.pushHoldUntil = now;
			v.nextTargetPick = now;
			if (escStage >= 2)
			{
				v.pushAvoidFor = v.pushHoldFor;
				v.pushAvoidUntil = now + EmpiresVehiclePushContract::kPushHoldGiveUpSeconds;
				v.pushAvoidEpochScoped = false;
				v.goalValid = false;
			}
			RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-push-hold userid=%d stage=%d reason=%s building=(%.0f %.0f) hold=(%.0f %.0f)\n",
				userId, escStage >= 2 ? 2 : 1, escStage >= 2 ? "give-up-building" : "no-target-at-hold",
				v.pushHoldFor.x, v.pushHoldFor.y, failedHold.x, failedHold.y);
		}
	}

}
