// Empires vehicles — Phase 4: REPAIR_ASSIST, repair-pad retreat & refit, buddy repair & tank escort.
#include "bot_empires_vehicle_internal.h"

using namespace EmpiresVehicleInternal;

bool CBotEmpires::tickEmpiresVehicleRepairAssist(EmpiresVehicleTickContext& ctx)
{
	EmpiresVehicleBrain& v = ctx.v;
	const float now = ctx.now;
	const int userId = ctx.userId;
	const int team = ctx.team;
	edict_t* const vehicle = ctx.vehicle;

	// ----------------------------------------- engineer repairs a vehicle
	if (v.stage == EmpiresVehicleStage::REPAIR_ASSIST)
	{
		edict_t* hurt = v.assistVehicle.get();
		RepairRequest& r = s_repairRequest[team];
		if (hurt != nullptr && !hurt->IsFree() && RepairRequestVehicle(team) == hurt && r.baseScan)
		{
			int side = -1;
			bool armorDamaged = false;
			const bool isCv = IsCommandVehicleEntity(this, hurt);
			const bool otherWork = isCv && !r.guardOrder &&
				(EmpiresEngibotHasPendingBuildingWork(this, team) || HasDamagedCombatVehicleInLeash(this, team, hurt));
			const float maxRepairSpeed = r.human ? 220.0f : 120.0f;
			if (!VehicleNeedsBaseRepair(this, hurt, maxRepairSpeed, side, armorDamaged, true, r.guardOrder, otherWork))
			{
				r = RepairRequest();
				resetEmpiresVehicle("repair-done", 3.0f);
				return true;
			}
			r.until = (std::max)(r.until, now + 5.0f);
			r.armorDamaged = armorDamaged;
			if (side >= 0)
				r.side = side;
		}
		if (hurt == nullptr || hurt->IsFree() || RepairRequestVehicle(team) != hurt ||
			(v.stageUntil > 0.0f && now > v.stageUntil) || !empiresRepairCallAllowed(hurt))
		{
			if (r.engineerUserId == userId)
				r.engineerUserId = -1;
			// "repair-done" only from the base-repair check above; a destroyed vehicle or a withdrawn call is
			// not a finished repair (Canyon 120448: APC 500 destroyed at hp 55 logged repair-done).
			resetEmpiresVehicle(hurt == nullptr || hurt->IsFree() ? "vehicle-gone" :
				RepairRequestVehicle(team) != hurt ? "request-ended" : "repair-timeout", 3.0f);
			return true;
		}
		r.engineerUserId = userId;
		r.claimUntil = now + 10.0f;
		if (s_escortClaim[team].engineerUserId == userId && s_escortClaim[team].vehicle == engine->IndexOfEdict(hurt))
			s_escortClaim[team].until = now + 10.0f; // TODO 8.4: the escorted tank keeps holding
		const Vector eye = getEyePosition();
		ICollideable* box = hurt->GetCollideable();
		if (box == nullptr || Dist2D(getOrigin(), CBotGlobals::entityOrigin(hurt)) > 600.0f)
		{
			resetEmpiresVehicle(r.human ? "repair-reapproach" : "repair-too-far", r.human ? 0.4f : 1.0f);
			return true;
		}
		// Work on one side (hull repairs from anywhere; armor only on the side
		// the kit hits, CEmpTank::GetSide + HealArmorSide). Start at the weakest
		// side, move on when nothing improves for 4 s.
		// Local axes: models face +Y; 0 front +Y, 1 rear -Y, 2 left -X, 3 right +X.
		static const float kDirX[4] = {0.0f, 0.0f, -1.0f, 1.0f};
		static const float kDirY[4] = {1.0f, -1.0f, 0.0f, 0.0f};
		static const int kNextSide[4] = {3, 2, 0, 1}; // front -> right -> rear -> left
		float total = 0.0f;
		ReadVehicleHealth(hurt, total);
		for (int k = 0; k < 4; ++k)
			total += (std::max)(0, ReadArmorSide(hurt, k));
		if (v.assistSide < 0)
		{
			v.assistSide = r.side >= 0 ? r.side : 0;
			v.assistLastRise = now;
			v.assistSideRotations = 0;
			// Wave 8: immediately advance off an already-full side when hull is full instead of
		// spending 4 s welding a healthy plate before rotating.
		float hullNowCheck = 0.0f, maxHullCheck = 0.0f;
		const bool hullFullCheck = ReadVehicleHealth(hurt, hullNowCheck) &&
			ReadVehicleMaxHealth(hurt, maxHullCheck) && maxHullCheck > 0.0f && hullNowCheck >= maxHullCheck - 0.5f;
		if (r.armorDamaged && v.assistSide >= 0 && hullFullCheck)
		{
			const int curSideMax = ReadMaxArmorSide(this, hurt, v.assistSide);
			const int curSideVal = ReadArmorSide(hurt, v.assistSide);
			if (curSideMax <= 0 || curSideVal >= curSideMax)
			{
				int nextWorst = -1;
				float nextFrac = 1.0f;
				for (int k = 0; k < 4; ++k)
				{
					const int sm = ReadMaxArmorSide(this, hurt, k);
					const int sv = ReadArmorSide(hurt, k);
					if (sm > 0 && sv >= 0 && sv < sm)
					{
						const float f = static_cast<float>(sv) / static_cast<float>(sm);
						if (nextWorst < 0 || f < nextFrac)
						{
							nextFrac = f;
							nextWorst = k;
						}
					}
				}
				if (nextWorst >= 0 && nextWorst != v.assistSide)
				{
					RCBOT_DIAG("[RCBOT2] vehicle repair-side userid=%d veh=%d side=%d->%d reason=side-full\n",
						userId, engine->IndexOfEdict(hurt), v.assistSide, nextWorst);
					v.assistSide = nextWorst;
					v.assistLastRise = now;
				}
			}
		}
		v.assistLastTotal = total;
			v.assistWinAt = 0.0f;
		}
		// Progress = the kit mends: hull up, or one side up >= 3 in a second (kit ~4.7/s). All four
		// sides also regenerate by themselves (~1.5/s each); counting that as progress kept the
		// engineer at reach 73 for minutes with the hull stuck at 154 (K9 run 20261127-151142).
		if (now >= v.assistWinAt + 1.0f)
		{
			float hullNow = 0.0f;
			ReadVehicleHealth(hurt, hullNow);
			float maxRise = 0.0f;
			for (int k = 0; k < 4; ++k)
			{
				const float armorNow = static_cast<float>((std::max)(0, ReadArmorSide(hurt, k)));
				if (v.assistWinAt > 0.0f)
					maxRise = (std::max)(maxRise, armorNow - v.assistWinArmor[k]);
				v.assistWinArmor[k] = armorNow;
			}
			if (v.assistWinAt > 0.0f && (hullNow > v.assistWinHull + 0.5f || maxRise >= 3.0f))
			{
				v.assistLastRise = now;
				v.assistSideRotations = 0;
				// A side takes ~27 s (126 armor at ~4.7/s); 60 s cut the job after
				// two sides (run 120808). Keep going while it mends.
				v.stageUntil = (std::max)(v.stageUntil, now + 20.0f);
			}
			v.assistWinHull = hullNow;
			v.assistWinAt = now;
		}
		// Wave 8: immediately advance off an already-full side when hull is full instead of
		// spending 4 s welding a healthy plate before rotating.
		float hullNowCheck = 0.0f, maxHullCheck = 0.0f;
		const bool hullFullCheck = ReadVehicleHealth(hurt, hullNowCheck) &&
			ReadVehicleMaxHealth(hurt, maxHullCheck) && maxHullCheck > 0.0f && hullNowCheck >= maxHullCheck - 0.5f;
		if (r.armorDamaged && v.assistSide >= 0 && hullFullCheck)
		{
			const int curSideMax = ReadMaxArmorSide(this, hurt, v.assistSide);
			const int curSideVal = ReadArmorSide(hurt, v.assistSide);
			if (curSideMax <= 0 || curSideVal >= curSideMax)
			{
				int nextWorst = -1;
				float nextFrac = 1.0f;
				for (int k = 0; k < 4; ++k)
				{
					const int sm = ReadMaxArmorSide(this, hurt, k);
					const int sv = ReadArmorSide(hurt, k);
					if (sm > 0 && sv >= 0 && sv < sm)
					{
						const float f = static_cast<float>(sv) / static_cast<float>(sm);
						if (nextWorst < 0 || f < nextFrac)
						{
							nextFrac = f;
							nextWorst = k;
						}
					}
				}
				if (nextWorst >= 0 && nextWorst != v.assistSide)
				{
					RCBOT_DIAG("[RCBOT2] vehicle repair-side userid=%d veh=%d side=%d->%d reason=side-full\n",
						userId, engine->IndexOfEdict(hurt), v.assistSide, nextWorst);
					v.assistSide = nextWorst;
					v.assistLastRise = now;
				}
			}
		}
		v.assistLastTotal = total;
		matrix3x4_t toWorld;
		AngleMatrix(box->GetCollisionAngles(), box->GetCollisionOrigin(), toWorld);
		const Vector mins = box->OBBMins(), maxs = box->OBBMaxs();
		const Vector mid = (mins + maxs) * 0.5f;
		const float hx = (maxs.x - mins.x) * 0.5f, hy = (maxs.y - mins.y) * 0.5f;
		Vector me;
		VectorITransform(getOrigin(), toWorld, me);
		const float rx = (me.x - mid.x) / (std::max)(1.0f, hx), ry = (me.y - mid.y) / (std::max)(1.0f, hy);
		const int mySide = std::fabs(rx) > std::fabs(ry) ? (rx < 0.0f ? 2 : 3) : (ry > 0.0f ? 0 : 1);
		const int side = v.assistSide;
		auto corner = [&](int a, int b) {
			return Vector(mid.x + (kDirX[a] + kDirX[b]) * (hx + 60.0f), mid.y + (kDirY[a] + kDirY[b]) * (hy + 60.0f),
				mins.z);
		};
		Vector goalLocal;
		bool atSide = false;
		if (mySide == side)
		{
			goalLocal = Vector(mid.x + kDirX[side] * (hx + 45.0f), mid.y + kDirY[side] * (hy + 45.0f), mins.z);
			atSide = true;
		}
		else if (kDirX[mySide] + kDirX[side] == 0.0f && kDirY[mySide] + kDirY[side] == 0.0f)
		{
			// Opposite side: walk round via a corner on our side.
			const int via = kDirY[side] != 0.0f ? (rx < 0.0f ? 2 : 3) : (ry > 0.0f ? 0 : 1);
			goalLocal = corner(mySide, via);
		}
		else
			goalLocal = corner(mySide, side);
		Vector goal;
		VectorTransform(goalLocal, toWorld, goal);
		// At a corner mySide still names the old side (the shorter half-axis
		// wins the normalized test), so the corner stayed the goal and the bot
		// stood there (run diag: arrived within 4 units, my_side unchanged).
		// From the corner go on to the next leg.
		if (!atSide && Dist2D(getOrigin(), goal) < 40.0f)
		{
			if (kDirX[mySide] + kDirX[side] == 0.0f && kDirY[mySide] + kDirY[side] == 0.0f)
			{
				const int via = kDirY[side] != 0.0f ? (rx < 0.0f ? 2 : 3) : (ry > 0.0f ? 0 : 1);
				goalLocal = corner(via, side);
			}
			else
				goalLocal = Vector(mid.x + kDirX[side] * (hx + 45.0f), mid.y + kDirY[side] * (hy + 45.0f), mins.z);
			VectorTransform(goalLocal, toWorld, goal);
		}
		const Vector faceLocal(mid.x + kDirX[side] * hx, mid.y + kDirY[side] * hy, mid.z);
		Vector face;
		VectorTransform(faceLocal, toWorld, face);
		Vector hullCenter;
		VectorTransform(mid, toWorld, hullCenter);
		const float reach = (NearestOnVehicle(hurt, eye) - eye).Length();
		const char* kit = team == 2 ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
		const edict_t* weapon = CClassInterface::getCurrentWeapon(m_pEdict);
		const bool kitActive = weapon != nullptr && !weapon->IsFree() && weapon->GetClassName() != nullptr &&
			std::strcmp(weapon->GetClassName(), kit) == 0;
		if (!kitActive && now >= v.nextAction)
		{
			selectWeaponName(kit);
			v.nextAction = now + 1.0f;
		}
		// User feedback 04.12.: if a build item (turret/wall/camera/crate) was still armed on the
		// engineer kit, IN_ATTACK tries to place a ghost structure instead of welding the tank!
		bool buildItemArmed = false;
		if (kitActive)
		{
			int buildItem = 0;
			if (readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerBuildItem", buildItem) && buildItem != 0)
			{
				buildItemArmed = true;
				if (helpers != nullptr && now >= v.assistDeselectAt)
				{
					v.assistDeselectAt = now + 0.5f;
					helpers->ClientCommand(m_pEdict, "engSelect 0\n");
					RCBOT_DIAG("[RCBOT2] vehicle repair-deselect userid=%d veh=%d item=%d\n",
						userId, engine->IndexOfEdict(hurt), buildItem);
				}
			}
		}
		// Without readable side armor there is nothing to walk round for.
		// Armor only matters when some side is below full.
		const bool armorKnown = r.armorDamaged;
		// Wave 3 (Task 1): Accept standing=1 only when the real 100-HU engineer kit ray actually
		// hits the vehicle hull (not empty air inside an overhanging OBB on tanks/AFVs).
		Vector kitAim = hullCenter;
		float kitHitDist = 999.0f;
		const bool kitHits = FindVehicleKitAimPoint(m_pEdict, hurt, eye, face, hullCenter, kitAim, &kitHitDist);
		const bool centeredOnSide = atSide &&
			((kDirY[side] != 0.0f) ? (std::fabs(me.x - mid.x) <= hx * 0.85f + 24.0f)
				: (std::fabs(me.y - mid.y) <= hy * 0.85f + 24.0f));
		const bool standing = kitHits && (!armorKnown || centeredOnSide);
		const float engibotRate = EmpiresIsEngibot(m_pEdict) ? rcbot_empires_engibot_build_rate.GetFloat() : 1.0f;
		const bool canWeldTick = EmpiresTeamDirector::EngibotBuildDutyActive(now, engibotRate);
		const float rateScale = engibotRate < 0.99f ? (1.0f / (std::max)(0.2f, engibotRate)) : 1.0f;
		if (!standing)
		{
			Vector walkTo = goal;
			if (atSide && !kitHits)
			{
				// OBB overhangs the actual chassis (AFV, tank gun barrel): move straight toward
				// the real hull surface on this side so the 100-HU kit trace connects.
				Vector realSurface;
				if (FindVehicleRealSurfaceOnSide(m_pEdict, hurt, goal, hullCenter, realSurface))
				{
					Vector outFromHull = goal - realSurface;
					outFromHull.z = 0.0f;
					if (outFromHull.Length() > 1.0f)
						walkTo = realSurface + outFromHull.Normalized() * 32.0f;
					else
						walkTo = realSurface;
				}
				else
				{
					const Vector closerLocal(mid.x + kDirX[side] * (std::max)(24.0f, hx - 35.0f),
						mid.y + kDirY[side] * (std::max)(24.0f, hy - 35.0f), mins.z);
					VectorTransform(closerLocal, toWorld, walkTo);
				}
			}
			else if (!atSide && kitHits && kitHitDist < 42.0f)
			{
				// Pressed against the solid chassis while walking round to another side: step out first.
				Vector out = eye - kitAim;
				out.z = 0.0f;
				if (out.Length() < 1.0f)
					out = getOrigin() - CBotGlobals::entityOrigin(hurt);
				out.z = 0.0f;
				if (out.Length() > 1.0f)
					walkTo = getOrigin() + out.Normalized() * 100.0f;
			}
			VectorAngles(walkTo - eye, v.view);
			v.view.x = 0.0f;
			v.view.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(v.view.y);
			v.view.z = 0.0f;
			// The walk-up navigation still owns movement and makes setMoveTo
			// a no-op (m_navigationMovementOwned; runs 224451-225918).
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "vehicle-repair-assist", 0.0f);
			cancelNavigationAttempt("vehicle-repair-assist");
			if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
				m_pSchedules->freeMemory();
			setMoveTo(walkTo);
			v.assistOverride = false;
			// Weld while passing only when hull still needs repair OR we are already on the damaged side
			// (avoid draining kit energy on healthy sides when hull is already 100%).
			// Drive look/fire through the normal foot layer (never clobber setMoveTo() in alterOutgoingUserCmd).
			const bool weldPassing = kitActive && !buildItemArmed && kitHits && (!armorKnown ||
				(rcbot_empires_repair_weld_passing.GetBool() && (!hullFullCheck || mySide == side)));
			if (weldPassing)
			{
				VectorAngles(kitAim - eye, v.view);
				v.view.x = EmpiresActionArbitration::NormalizePitchDeg(v.view.x);
				v.view.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(v.view.y);
				v.view.z = 0.0f;
				v.assistOverride = true;
				setLookVector(kitAim);
				setLookAt(kitAim);
				setLookAtTask(LOOK_VECTOR);
				m_vViewAngles = v.view;
				if (canWeldTick)
					primaryAttack(true, 0.2f);
				else if (m_pButtons != nullptr)
					m_pButtons->letGo(IN_ATTACK);
			}
			else
			{
				setLookVector(walkTo);
				setLookAt(walkTo);
				setLookAtTask(LOOK_VECTOR);
				if (m_pButtons != nullptr)
					m_pButtons->letGo(IN_ATTACK);
			}
			// No headway to the side (blocked corner, run 221432): try the next one.
			if (Dist2D(getOrigin(), v.assistWalkFrom) > 40.0f)
			{
				v.assistWalkFrom = getOrigin();
				v.assistWalkSince = now;
			}
			else if (now - v.assistWalkSince > 5.0f)
			{
				bool sideDmg[4] = {};
				for (int k = 0; k < 4; ++k)
				{
					const int sm = ReadMaxArmorSide(this, hurt, k);
					const int sv = ReadArmorSide(hurt, k);
					sideDmg[k] = sm > 0 && sv >= 0 && sv < sm;
				}
				const int nextSide = EmpiresVehicleLoadout::PickNextRepairSide(side, sideDmg, !hullFullCheck);
				v.assistSide = nextSide;
				v.assistWalkSince = now;
				++v.assistSideRotations;
				RCBOT_DIAG("[RCBOT2] vehicle repair-side userid=%d veh=%d side=%d->%d reason=blocked rot=%d\n", userId,
					engine->IndexOfEdict(hurt), side, v.assistSide, v.assistSideRotations);
				if (v.assistSideRotations >= 4)
				{
					v.assistSideRotations = 0;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-repair stage=2 reason=blocked userid=%d veh=%d side=%d human=%d\n",
						userId, engine->IndexOfEdict(hurt), v.assistSide, r.human ? 1 : 0);
					if (r.human && helpers != nullptr && now >= v.assistNoProgressChatAt)
					{
						v.assistNoProgressChatAt = now + 30.0f;
						helpers->ClientCommand(m_pEdict, "say_team Can't reach tank armor, please move slightly!\n");
					}
				}
			}
			if (total <= v.assistLastTotal + 0.5f)
				v.assistLastRise = (std::max)(v.assistLastRise, now - 2.0f); // walking is not "no progress"
		}
		else
		{
			v.assistOverride = true;
			VectorAngles(kitAim - eye, v.view);
			v.view.x = EmpiresActionArbitration::NormalizePitchDeg(v.view.x);
			v.view.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(v.view.y);
			v.view.z = 0.0f;
			if (now - v.assistLastRise > 1.5f * rateScale && kitHitDist > 30.0f)
			{
				cancelNavigationAttempt("vehicle-repair-nudge");
				if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
					m_pSchedules->freeMemory();
				setMoveTo(kitAim);
			}
			else
			{
				haltEmpiresFootLocomotion("vehicle-repair-stand");
			}
			setLookVector(kitAim);
			setLookAt(kitAim);
			setLookAtTask(LOOK_VECTOR);
			m_vViewAngles = v.view;
			if (kitActive && !buildItemArmed && canWeldTick)
				primaryAttack(true, 0.2f);
			else if (m_pButtons != nullptr)
				m_pButtons->letGo(IN_ATTACK);
			if (now - v.assistLastRise > 4.0f * rateScale)
			{
				bool sideDmg[4] = {};
				for (int k = 0; k < 4; ++k)
				{
					const int sm = ReadMaxArmorSide(this, hurt, k);
					const int sv = ReadArmorSide(hurt, k);
					sideDmg[k] = sm > 0 && sv >= 0 && sv < sm;
				}
				v.assistSide = EmpiresVehicleLoadout::PickNextRepairSide(side, sideDmg, !hullFullCheck);
				v.assistLastRise = now;
				++v.assistSideRotations;
				RCBOT_DIAG("[RCBOT2] vehicle repair-side userid=%d veh=%d side=%d->%d total=%.0f rot=%d\n", userId,
					engine->IndexOfEdict(hurt), side, v.assistSide, total, v.assistSideRotations);
				if (v.assistSideRotations >= 4)
				{
					v.assistSideRotations = 0;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-repair stage=2 reason=no-progress userid=%d veh=%d side=%d total=%.0f human=%d\n",
						userId, engine->IndexOfEdict(hurt), v.assistSide, total, r.human ? 1 : 0);
					if (r.human && helpers != nullptr && now >= v.assistNoProgressChatAt)
					{
						v.assistNoProgressChatAt = now + 30.0f;
						helpers->ClientCommand(m_pEdict, "say_team Can't reach tank armor, please move slightly!\n");
					}
				}
			}
		}
		v.view.z = 0.0f;
		if (now >= v.nextLog)
		{
			v.nextLog = now + 2.0f;
			float hp = -1.0f;
			ReadVehicleHealth(hurt, hp);
			RCBOT_DIAG("[RCBOT2] vehicle repair-assist userid=%d veh=%d hp=%.0f armor=%d/%d/%d/%d side=%d my_side=%d "
				"standing=%d kit_hit=%d hit_dist=%.0f reach=%.0f kit=%d\n", userId, engine->IndexOfEdict(hurt), hp,
				ReadArmorSide(hurt, 0), ReadArmorSide(hurt, 1), ReadArmorSide(hurt, 2), ReadArmorSide(hurt, 3),
				side, mySide, standing ? 1 : 0, kitHits ? 1 : 0, kitHitDist, reach, kitActive ? 1 : 0);
		}
		return true;
	}


	return false;
}

void CBotEmpires::tickEmpiresVehicleRepairRetreat(EmpiresVehicleTickContext& ctx)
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
	const float forwardSpeed = ctx.forwardSpeed;
	const int chassis = ctx.chassis;
	const bool armed = ctx.armed;
	edict_t* const target = ctx.target;
	const bool targetIsVehicle = ctx.targetIsVehicle;
	const Vector& targetAt = ctx.targetAt;
	Vector& driveTo = ctx.driveTo;
	float& throttle = ctx.throttle;
	bool& ram = ctx.ram;
	float& arrive = ctx.arrive;
	const bool spawnApcHold = ctx.spawnApcHold;
	const bool lawlietDrive = ctx.lawlietDrive;
	float& health = ctx.health;
	int (&armor)[4] = ctx.armor;
	int& armorMax = ctx.armorMax;
	float& worstArmor = ctx.worstArmor;
	int& worstSide = ctx.worstSide;
	float& bestArmor = ctx.bestArmor;
	int& bestSide = ctx.bestSide;
	float& total = ctx.total;
	bool& drivingToPad = ctx.drivingToPad;

	// -------- badly damaged: back to a repair station or the base
	// Hull (m_iHealth) and, with armor, each side separately: one side shot
	// through is as bad as a low hull.
	health = -1.0f;
	ReadVehicleHealth(vehicle, health);
	if (health > v.maxHealth)
		v.maxHealth = health;
	armor[0] = armor[1] = armor[2] = armor[3] = -1;
	armorMax = EmpiresVehicleReadInt(this, vehicle, "m_iMaxArmorHealth", 0);
	if (armorMax > 0)
	{
		if (v.armorPlate > 0 && armorMax != v.armorPlate)
			for (int k = 0; k < 4; ++k)
				v.armorMaxSeen[k] = EmpiresVehicleLoadout::ArmorMaxAfterPlateChange(v.armorMaxSeen[k], v.armorPlate,
					armorMax, v.refitDone ? v.refitLoadout.armorLevels[k] : -1);
		v.armorPlate = armorMax;
	}
	worstArmor = 1.0f;
	worstSide = -1;
	bestArmor = -1.0f;
	bestSide = -1;
	total = (std::max)(0.0f, health);
	for (int k = 0; k < 4; ++k)
	{
		armor[k] = ReadArmorSide(vehicle, k);
		if (armor[k] > v.armorMaxSeen[k])
			v.armorMaxSeen[k] = armor[k];
		// m_iMaxArmorHealth is per inch (70; 2 inch sides read 140, run 222443),
		// and armor builds up after buying (read 0/0/0/0, run 231637): judge a
		// side only against what it already had.
		const int sideMax = v.armorMaxSeen[k];
		if (armor[k] < 0 || sideMax <= 0)
			continue;
		total += armor[k];
		const float frac = float(armor[k]) / float(sideMax);
		if (frac < worstArmor)
		{
			worstArmor = frac;
			worstSide = k;
		}
		if (frac > bestArmor)
		{
			bestArmor = frac;
			bestSide = k;
		}
	}
	v.worstSide = worstSide;
	if (health > 0.0f && v.maxHealth > 0.0f)
	{
		const float hullFrac = health / v.maxHealth;
		float totalMax = v.maxHealth;
		for (int k = 0; k < 4; ++k)
			if (v.armorMaxSeen[k] > 0)
				totalMax += static_cast<float>(v.armorMaxSeen[k]);
		const float totalFrac = totalMax > 0.0f ? total / totalMax : hullFrac;
		// 3.10d / 3.10b: an MG sharing its button with the cannon (adopted vehicle, other loadout)
		// cannot be used on infantry (mg-mixed), or heavy weapons are empty; refit/rearm on a pad
		// (or crate/ammo-call). Supports all refittable tank chassis (Light/AFV, Medium, Heavy).
		if (!lawlietDrive && !v.retreating && !v.billNye && !v.commanderCV &&
			EmpiresVehicleLoadout::IsRefittableTankChassis(chassis) &&
			(now >= v.loadoutCheckAt || (rcbot_empires_vehicle_weapon_target_filter.GetBool() &&
				v.weaponsKnown && v.weaponHeavyPresent && !v.weaponHeavyLeft)) &&
			(v.loadoutVerify || (now >= v.loadoutRetryAt && now >= v.retreatCooldownUntil)))
		{
			v.loadoutCheckAt = now + 3.0f;
			int turretIndex = -1;
			edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) &&
				turretIndex > 0 && turretIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(turretIndex) : nullptr;
			ReadVehicleWeapons(this, turret, v);
			v.weaponReadAt = now;
			if (v.loadoutVerify)
			{
				v.loadoutVerify = false;
				RCBOT_DIAG("[RCBOT2] vehicle loadout-check userid=%d veh=%d known=%d mixed=%d mg=%d heavy-left=%d "
					"group=%d groups=%d weapons=%s\n",
					userId, v.vehicleIndex, v.weaponsKnown ? 1 : 0, v.weaponMgMixed, v.weaponMgPure,
					v.weaponHeavyLeft ? 1 : 0, v.weaponGroup + 1, v.weaponGroupCount, v.weaponSummary);
			}
			else if (v.weaponsKnown && (v.weaponMgMixed != 0 || (v.weaponHeavyPresent && !v.weaponHeavyLeft)))
			{
				// 3.10b step 1: cannon/missiles out of magazine and reserve: the refit on the pad
				// refills every weapon (AddWeapon 0x69a090 sets magazine and reserve to max, RE).
				v.ammoTrip = v.weaponMgMixed == 0;
				v.crateIndex = -1;
				v.ClearCrateSkips();
				v.crateDone = false;
				v.retreating = true;
				v.loadoutRefit = true;
				v.lastHealth = total;
				v.lastHealthRise = now;
				v.nextReplan = 0.0f;
				v.parkCount = 0;
				v.padEntryAttempt = 0;
				v.padNoPathCount = 0;
				v.nextHomeParkScan = 0.0f;
				RCBOT_DIAG("[RCBOT2] vehicle retreat userid=%d veh=%d reason=%s weapons=%s pos=(%.0f %.0f %.0f)\n",
					userId, v.vehicleIndex, v.ammoTrip ? "ammo" : "loadout", v.weaponSummary, origin.x, origin.y, origin.z);
			}
		}
		const bool spawnApcHull = IsApcChassis(chassis) && !EmpiresLawlietIsCrew(team, client);
		// Wave 3 (Task 3): Compute distance to nearest finished own repair station for the
		// retreat distance buffer (earlier retreat when far from a safe pad).
		float nearestPadDist = -1.0f;
		if (!lawlietDrive && !v.retreating && !v.billNye && !v.commanderCV)
		{
			for (int pi = gpGlobals->maxClients + 1; pi < gpGlobals->maxEntities; ++pi)
			{
				edict_t* pe = engine->PEntityOfEntIndex(pi);
				if (pe == nullptr || pe->IsFree() || pe->GetClassName() == nullptr)
					continue;
				if (std::strncmp(pe->GetClassName(), "emp_building_", 13) != 0 ||
					std::strstr(pe->GetClassName(), "repairstation") == nullptr)
					continue;
				const int pTeam = EmpiresVehicleReadInt(this, pe, "m_iTeamNum", -1);
				if (pTeam != team && (pTeam == 2 || pTeam == 3))
					continue;
				const int pHp = EmpiresVehicleReadInt(this, pe, "m_iHealth", 0);
				const int pMax = EmpiresVehicleReadInt(this, pe, "m_iMaxHealth", 0);
				if (pHp <= 0 || (pMax > 0 && pHp < pMax))
					continue;
				const float d = Dist2D(origin, CBotGlobals::entityOrigin(pe));
				if (nearestPadDist < 0.0f || d < nearestPadDist)
					nearestPadDist = d;
			}
		}
		const EmpiresSquadDoctrine::VehicleDoctrineProfile retreatDoc =
			spawnApcHull ? EmpiresSquadDoctrine::VehicleDoctrineProfile() : getEmpiresVehicleDoctrine(chassis);
		const EmpiresVehicleLoadout::VehicleRetreatEval retreatEval =
			EmpiresVehicleLoadout::EvaluateVehicleRetreat(hullFrac, totalFrac,
				worstSide >= 0, worstArmor, bestArmor >= 0.0f ? bestArmor : 1.0f,
				nearestPadDist, spawnApcHull, rcbot_empires_apc_retreat_hull.GetFloat(),
				retreatDoc.retreatHullDelta, retreatDoc.retreatArmorDelta);
		// 5.14a: a park spot under fire (hit from out of sight: turrets, mortars, rockets) is given up.
		if (spawnApcHull && !v.retreating && v.goalValid && v.goalKind == 2 && v.supportKnown &&
			Dist2D(origin, v.supportSpot) < 300.0f)
		{
			if (v.parkArriveAt <= 0.0f || now - v.parkArriveAt > 15.0f)
			{
				v.parkArriveAt = now;
				v.parkArriveTotal = total;
			}
			else if (v.parkArriveTotal > 0.0f && total < v.parkArriveTotal * 0.85f)
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=apc-park stage=1 reason=damaged lost=%.0f/%.0f in=%.0fs spot=(%.0f %.0f %.0f)\n",
					v.parkArriveTotal - total, v.parkArriveTotal, now - v.parkArriveAt, v.supportSpot.x, v.supportSpot.y,
					v.supportSpot.z);
				v.rejectedPark = v.supportSpot;
				v.rejectedParkUntil = now + 45.0f;
				v.supportKnown = false;
				v.nextParkSearch = 0.0f;
				v.parkArriveAt = 0.0f;
			}
		}
		else
			v.parkArriveAt = 0.0f;
		// TODO 30 + Playtest 10.12.: a spawn APC without anti-armor support flees both
		// (a) proactively when an enemy combat tank (LT/AFV/MT/HT/Arty) is close and no friendly
		//     combat tank (or AT grenadier pair) is covering it, and
		// (b) reactively when taking >= 10 % total HP+armor damage in 5 s without nearby cover.
		bool apcFlee = false;
		bool apcArmorFlee = false;
		int apcArmorThreatEnt = -1;
		Vector apcArmorThreatPos = vec3_origin;
		auto scanApcArmorContext = [&](int& outEnemyEnt, Vector& outEnemyPos, float& outEnemyDist,
			bool& outEnemyVis, int& outFriendlyTanks, int& outFriendlyAtInf)
		{
			outEnemyEnt = -1;
			outEnemyPos = vec3_origin;
			outEnemyDist = 1.0e9f;
			outEnemyVis = false;
			outFriendlyTanks = 0;
			outFriendlyAtInf = 0;
			const int enemyTeamId = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
			const bool fair = EmpiresFairIntelEnabled(team);
			const Vector myEye = origin + Vector(0.0f, 0.0f, 88.0f);
			for (int vi = gpGlobals->maxClients + 1; vi < gpGlobals->maxEntities; ++vi)
			{
				if (vi == v.vehicleIndex)
					continue;
				edict_t* ve = engine->PEntityOfEntIndex(vi);
				if (ve == nullptr || ve->IsFree() || ve->GetClassName() == nullptr ||
					std::strcmp(ve->GetClassName(), "emp_vehicle") != 0 ||
					!EmpiresVehicleAlive(this, ve))
					continue;
				const int vChassis = EmpiresVehicleReadInt(this, ve, "m_iChassis", -1);
				if (!EmpiresVehicleRetreat::IsCombatArmorChassis(vChassis))
					continue;
				const int vTeam = EmpiresVehicleReadInt(this, ve, "m_iTeamNum", -1);
				if (vTeam == team)
				{
					// Count only occupied/active friendly combat armor (driver seated or engine alive).
					const float d = Dist2D(origin, CBotGlobals::entityOrigin(ve));
					if (d <= EmpiresVehicleRetreat::kApcArmorFleeFriendlyTankCoverDistHU)
						++outFriendlyTanks;
					continue;
				}
				if (vTeam != enemyTeamId)
					continue;
				Vector ePos = CBotGlobals::entityOrigin(ve);
				const float rawDist = Dist2D(origin, ePos);
				if (rawDist > EmpiresVehicleRetreat::kApcArmorFleeSafeDistHU + 400.0f)
					continue;
				const bool vis = CBotGlobals::isVisible(myEye, ePos + Vector(0.0f, 0.0f, 72.0f));
				bool known = vis;
				if (!known)
				{
					if (fair)
						known = EmpiresTeamIntelKnownPos(team, ve, ePos);
					else
						known = rawDist <= EmpiresVehicleRetreat::kApcArmorFleeKnownDistHU;
				}
				if (!known)
					continue;
				const float d = Dist2D(origin, ePos);
				if (d < outEnemyDist)
				{
					outEnemyDist = d;
					outEnemyEnt = vi;
					outEnemyPos = ePos;
					outEnemyVis = vis;
				}
			}
			for (int pi = 1; pi <= gpGlobals->maxClients; ++pi)
			{
				edict_t* p = engine->PEntityOfEntIndex(pi);
				if (p == nullptr || p->IsFree() || p == m_pEdict || !CBotGlobals::entityIsAlive(p) ||
					CClassInterface::getTeam(p) != team)
					continue;
				if (EmpiresVehiclePlayerVehicle(this, p) == v.vehicleIndex)
					continue;
				const float d = Dist2D(CBotGlobals::entityOrigin(p), origin);
				if (d > EmpiresVehicleRetreat::kApcArmorFleeFriendlyAtInfantryDistHU)
					continue;
				int cls = -1;
				bool desired = false, knownCls = false;
				const char* clsProp = nullptr;
				if (readEmpiresClass(p, cls, desired, knownCls, clsProp) && cls == EMP_CLASS_GRENADIER)
					++outFriendlyAtInf;
			}
		};
		if (spawnApcHull && rcbot_empires_apc_flee_alone.GetBool() && !lawlietDrive && !v.retreating && !v.commanderCV &&
			now >= v.retreatCooldownUntil)
		{
			int friendlyTanksNear = 0;
			if (now >= v.apcArmorScanNext)
			{
				v.apcArmorScanNext = now + 0.35f;
				int enemyArmorEnt = -1;
				Vector enemyArmorPos = vec3_origin;
				float enemyArmorDist = 1.0e9f;
				bool enemyArmorVis = false;
				int friendlyAtNear = 0;
				scanApcArmorContext(enemyArmorEnt, enemyArmorPos, enemyArmorDist, enemyArmorVis,
					friendlyTanksNear, friendlyAtNear);
				EmpiresVehicleRetreat::ApcArmorFleeInput fleeIn;
				fleeIn.isSpawnApc = spawnApcHull;
				fleeIn.canDamageArmour = v.weaponsKnown && v.weaponHeavyPresent && v.weaponHeavyLeft;
				fleeIn.nearestEnemyArmorKnown = enemyArmorEnt > 0;
				fleeIn.nearestEnemyArmorVisible = enemyArmorVis;
				fleeIn.nearestEnemyArmorDist = enemyArmorDist;
				fleeIn.friendlyCombatTanksNear = friendlyTanksNear;
				fleeIn.friendlyAtInfantryNear = friendlyAtNear;
				if (EmpiresVehicleRetreat::ShouldApcFleeEnemyArmor(fleeIn))
				{
					apcFlee = true;
					apcArmorFlee = true;
					apcArmorThreatEnt = enemyArmorEnt;
					apcArmorThreatPos = enemyArmorPos;
					RCBOT_DIAG("[RCBOT2] vehicle apc-flee-armor userid=%d veh=%d enemy_veh=%d dist=%.0f vis=%d ftanks=%d fat=%d pos=(%.0f %.0f %.0f)\n",
						userId, v.vehicleIndex, enemyArmorEnt, enemyArmorDist, enemyArmorVis ? 1 : 0,
						friendlyTanksNear, friendlyAtNear, origin.x, origin.y, origin.z);
				}
			}
			if (!apcArmorFlee && (v.apcHitWinTotal < 0.0f || now - v.apcHitWinAt > 5.0f || total > v.apcHitWinTotal))
			{
				v.apcHitWinAt = now;
				v.apcHitWinTotal = total;
			}
			else if (!apcArmorFlee && total < v.apcHitWinTotal * 0.90f)
			{
				int enemyArmorEnt = -1;
				Vector enemyArmorPos = vec3_origin;
				float enemyArmorDist = 1.0e9f;
				bool enemyArmorVis = false;
				int friendlyAtNear = 0;
				scanApcArmorContext(enemyArmorEnt, enemyArmorPos, enemyArmorDist, enemyArmorVis,
					friendlyTanksNear, friendlyAtNear);
				int nearInfantry = 0;
				for (int i = 1; i <= gpGlobals->maxClients; ++i)
				{
					edict_t* p = engine->PEntityOfEntIndex(i);
					if (p == nullptr || p->IsFree() || p == m_pEdict || !CBotGlobals::entityIsAlive(p) ||
						CClassInterface::getTeam(p) != team)
						continue;
					if (Dist2D(CBotGlobals::entityOrigin(p), origin) < 1500.0f &&
						EmpiresVehiclePlayerVehicle(this, p) != v.vehicleIndex)
						++nearInfantry;
				}
				const bool covered = friendlyTanksNear > 0 || nearInfantry >= 2;
				if (!covered)
				{
					apcFlee = true;
					RCBOT_DIAG("[RCBOT2] vehicle apc-flee userid=%d veh=%d lost=%.0f/%.0f in=%.1fs pos=(%.0f %.0f %.0f)\n",
						userId, v.vehicleIndex, v.apcHitWinTotal - total, v.apcHitWinTotal, now - v.apcHitWinAt,
						origin.x, origin.y, origin.z);
				}
				v.apcHitWinAt = now;
				v.apcHitWinTotal = total;
			}
		}
		if (v.lastHealth > 0.0f && total < v.lastHealth - 0.5f)
			v.lastDamageAt = now;
		if (!v.retreating)
			v.lastHealth = total;
		if (!lawlietDrive && !v.retreating && !v.billNye && !v.commanderCV &&
			(retreatEval.shouldRetreat || apcFlee) && now >= v.retreatCooldownUntil)
		{
			v.retreating = true;
			v.lastHealth = total;
			v.lastHealthRise = now;
			v.retreatCorridor.ResetForRetreatStart(now, health, total);
			v.padDamageWaitLogged = false;
			v.padNoPathCount = 0;
			v.nextHomeParkScan = 0.0f;
			v.nextReplan = 0.0f;
			v.parkCount = 0;
			v.padEntryAttempt = 0;
			v.padStalls = 0;
			v.padGiveUp = false;
			v.padExitUntil = 0.0f;
			v.retreatReverseUntil = 0.0f;
			v.retreatThreatValid = false;
			if (apcArmorFlee)
			{
				v.apcArmorFleeStart = now;
				v.apcArmorFleeUntil = now + EmpiresVehicleRetreat::kApcArmorFleeHoldSec;
				v.apcArmorFleeThreatEnt = apcArmorThreatEnt;
				v.rejectedPark = origin;
				v.rejectedParkUntil = now + 35.0f;
				v.supportKnown = false;
				v.nextParkSearch = now + 10.0f;
			}
			else
			{
				v.apcArmorFleeStart = 0.0f;
				v.apcArmorFleeUntil = 0.0f;
				v.apcArmorFleeThreatEnt = -1;
			}
			// Wave 3 (Task 3): Reverse for the first meters when disengaging from a forward threat
			// so the stronger front armor stays pointed toward the enemy.
			const bool haveThreatSpot = apcArmorFlee || (target != nullptr && now - v.fightSight < 4.0f);
			const Vector threatPosForReverse = apcArmorFlee ? apcArmorThreatPos : targetAt;
			if (haveThreatSpot)
			{
				const float threatBearing = std::fabs(NormalizeYaw(YawTo(origin, threatPosForReverse) - heading));
				if (threatBearing < 95.0f && SafeHeading(origin, heading + 180.0f, 240.0f))
				{
					v.retreatReverseUntil = now + 2.6f;
					v.retreatReverseStart = origin;
					v.retreatThreatPos = threatPosForReverse;
					v.retreatThreatValid = true;
					RCBOT_DIAG("[RCBOT2] vehicle retreat-reverse start userid=%d veh=%d threat=(%.0f %.0f) bearing=%.0f\n",
						userId, v.vehicleIndex, threatPosForReverse.x, threatPosForReverse.y, threatBearing);
				}
			}
			RCBOT_DIAG("[RCBOT2] vehicle retreat userid=%d veh=%d hp=%.0f/%.0f total=%.2f armor=%d/%d/%d/%d max=%d worst=%d "
				"pad_dist=%.0f thresh=%.2f/%.2f pos=(%.0f %.0f %.0f) vrole=%s\n", userId, v.vehicleIndex, health, v.maxHealth,
				totalFrac, armor[0], armor[1], armor[2], armor[3], armorMax, worstSide, nearestPadDist,
				retreatEval.effectiveHullThreshold, retreatEval.effectiveArmorThreshold, origin.x, origin.y, origin.z,
				EmpiresSquadDoctrine::VehicleRoleName(retreatDoc.role));
		}
		if (v.retreating)
		{
			// Etappe B2 (V1): Distinguish genuine active healing (hull rise or > 12 HP/s rate)
			// from passive Composite/Regenerative armor trickle (~1.5..6 HP/s) so retreat-park
			// and retreat-timeout never lock up indefinitely (playtest 20261207: 192.3 s East Gate block).
			const bool padCooldownGrace = nearestPadDist < 600.0f &&
				EmpiresVehicleLoadout::PadDamageCooldownActive(now, v.lastDamageAt);
			EmpiresVehicleRetreat::UpdateActiveRepairTimestamp(
				v.retreatCorridor, now, health, total, padCooldownGrace);
			v.lastHealthRise = v.retreatCorridor.lastActiveRepairAt;
			v.lastHealth = total;
			// User feedback 04.12. (CEmpTank::DoRepairs 0x69a760): empires blocks repair-pad healing
			// for 10.0 s after non-biological vehicle damage. While sitting in pad radius (< 600 HU)
			// during this cooldown, hold lastHealthRise/parkSince so we never false-timeout or abort.
			if (padCooldownGrace)
			{
				v.lastHealthRise = (std::max)(v.lastHealthRise, now);
				if (v.parkValid)
					v.parkSince = (std::max)(v.parkSince, now);
				if (!v.padDamageWaitLogged)
				{
					v.padDamageWaitLogged = true;
					RCBOT_DIAG("[RCBOT2] vehicle pad-damage-wait userid=%d veh=%d remain=%.1fs\n",
						userId, v.vehicleIndex,
						EmpiresVehicleLoadout::kRepairPadDamageCooldown - (now - v.lastDamageAt));
				}
			}
			// An engineer claim extends the no-repair park window (20 s -> 30 s) inside
			// EvaluateRetreatParkHold, but never freezes lastHealthRise forever or overrides
			// the hard wall-clock ceiling (45 s) / total retreat timeout (120 s).
			const RepairRequest& req = s_repairRequest[team];
			const bool engineerClaimActive = req.vehicle == v.vehicleIndex &&
				req.engineerUserId >= 0 && now <= req.claimUntil;
			// The hull may stop short of the highest value seen (run 220710:
			// 140/150, healed while waiting): a long plateau high up counts too.
			const bool plateau = now - v.lastHealthRise > 30.0f && hullFrac >= 0.8f && worstArmor >= 0.8f;
			// Damage trips can reach full HP inside the pad's 600-HU healing aura before rolling
			// onto the center (< 165 HU) to send the refit. Hold completion briefly while on final
			// pad approach (or mid-refit) so refit & ammo refill finish reliably; bounded so a
			// blocked pad never stalls forever.
			const bool activeRefit = v.refitStep > 0 && now <= v.refitNext + 2.0f;
			const bool onPadFinal = v.padStation > 0 && (v.padInside || nearestPadDist < 260.0f) &&
				!v.parkValid && !v.padGiveUp;
			const bool refitPending = EmpiresVehicleLoadout::ShouldHoldRepairForPadRefit(
				v.refitDone, v.preserveCustomLoadout, v.loadoutRefit, activeRefit,
				onPadFinal, v.padStalls, now - v.lastHealthRise);
			bool holdApcArmorFlee = false;
			if (spawnApcHull && v.apcArmorFleeUntil > 0.0f)
			{
				const EmpiresTeamDirector::Board* fleeBoard = EmpiresTeamDirectorBoard(team);
				const bool hasHomeBase = fleeBoard != nullptr && fleeBoard->base.valid();
				const Vector homeBasePos = hasHomeBase
					? Vector(fleeBoard->base.pos[0], fleeBoard->base.pos[1], fleeBoard->base.pos[2])
					: vec3_origin;
				bool atSafePadOrBase = v.padInside || (hasHomeBase && Dist2D(origin, homeBasePos) < 2200.0f);
				if (!atSafePadOrBase && v.padStation > 0 && v.padStation < gpGlobals->maxEntities)
				{
					edict_t* ps = engine->PEntityOfEntIndex(v.padStation);
					if (ps != nullptr && !ps->IsFree() && Dist2D(origin, CBotGlobals::entityOrigin(ps)) < 650.0f)
						atSafePadOrBase = true;
				}
				if (now >= v.apcArmorFleeUntil || atSafePadOrBase)
				{
					v.apcArmorFleeUntil = 0.0f;
					v.apcArmorFleeThreatEnt = -1;
				}
				else if (now >= v.apcArmorScanNext)
				{
					v.apcArmorScanNext = now + 0.5f;
					int curEnemyEnt = -1;
					Vector curEnemyPos = vec3_origin;
					float curEnemyDist = 1.0e9f;
					bool curEnemyVis = false;
					int curFriendlyTanks = 0;
					int curFriendlyAt = 0;
					scanApcArmorContext(curEnemyEnt, curEnemyPos, curEnemyDist, curEnemyVis,
						curFriendlyTanks, curFriendlyAt);
					const bool enemyStillClose = curEnemyEnt > 0 &&
						curEnemyDist < EmpiresVehicleRetreat::kApcArmorFleeSafeDistHU;
					holdApcArmorFlee = EmpiresVehicleRetreat::ShouldHoldApcArmorFlee(
						now, v.apcArmorFleeStart, v.apcArmorFleeUntil,
						enemyStillClose, curFriendlyTanks, atSafePadOrBase);
					if (!holdApcArmorFlee)
					{
						v.apcArmorFleeUntil = 0.0f;
						v.apcArmorFleeThreatEnt = -1;
					}
				}
				else
				{
					holdApcArmorFlee = true;
				}
			}
			const char* end = v.crateDone ? "resupplied"
				: holdApcArmorFlee ? nullptr
				: refitPending ? (now - v.lastHealthRise > 180.0f ? "retreat-timeout" : nullptr)
				: (hullFrac >= 0.95f && worstArmor >= 0.9f) || plateau ? "repaired"
				: now - v.lastHealthRise > EmpiresVehicleRetreat::kRetreatTotalNoActiveRepairTimeout ? "retreat-timeout"
				: nullptr;
			// Never park for good: enforce both the no-active-repair window (20 s / 30 s claimed)
			// and the hard wall-clock cap (45 s outside a pad aura) via EvaluateRetreatParkHold.
			if (end == nullptr && v.padGiveUp)
				end = "retreat-abort";
			if (end == nullptr && v.parkValid)
			{
				const EmpiresVehicleRetreat::RetreatParkHoldAction parkAction =
					EmpiresVehicleRetreat::EvaluateRetreatParkHold(now, v.parkSince,
						v.retreatCorridor.lastActiveRepairAt, v.parkCount,
						engineerClaimActive, nearestPadDist < 600.0f, padCooldownGrace);
				if (parkAction == EmpiresVehicleRetreat::RetreatParkHoldAction::ABORT_RETREAT)
				{
					v.retreatCorridor.RecordParkExit(origin.x, origin.y, now);
					end = "retreat-abort";
				}
				else if (parkAction == EmpiresVehicleRetreat::RetreatParkHoldAction::PARK_RETRY)
				{
					v.parkValid = false;
					v.retreatCorridor.RecordParkExit(origin.x, origin.y, now);
					v.stuckReverses = 0;
					v.nextReplan = 0.0f;
					v.padStation = -1;
					++v.padEntryAttempt;
					// A crate the vehicle cannot reach: try the pad next (expert review).
					if (v.crateIndex >= 0)
					{
						v.SkipCrate(v.crateIndex, now);
						v.crateIndex = -1;
					}
					RCBOT_DIAG("[RCBOT2] vehicle park-retry userid=%d veh=%d parks=%d pos=(%.0f %.0f) elapsed=%.1f\n",
						userId, v.vehicleIndex, v.parkCount, origin.x, origin.y, now - v.parkSince);
				}
			}
			if (end != nullptr)
			{
				RCBOT_DIAG("[RCBOT2] vehicle %s userid=%d veh=%d hp=%.0f/%.0f armor=%d/%d/%d/%d max=%d refit_sent=%d\n", end, userId,
					v.vehicleIndex, health, v.maxHealth, armor[0], armor[1], armor[2], armor[3], armorMax, v.refitDone ? 1 : 0);
				// Wave 3 (Task 3): When finishing on a repair pad, drive straight off along an open
				// pad exit axis before handing control back to navmesh routing so Medium/Heavy tanks
				// never pivot 90 degrees into the repair pad side walls/crane.
				if (v.padStation > 0 && v.padStation < gpGlobals->maxEntities)
				{
					edict_t* padEnt = engine->PEntityOfEntIndex(v.padStation);
					if (padEnt != nullptr && !padEnt->IsFree())
					{
						const Vector padC = CBotGlobals::entityOrigin(padEnt);
						if (Dist2D(origin, padC) < 320.0f || (v.padInside && Dist2D(origin, padC) < 520.0f))
						{
							const std::vector<Vector> exits = RepairPadEntrances(padEnt, padC.z, nullptr, 0);
							if (!exits.empty())
							{
								const Vector noseDir = YawDir(heading);
								Vector bestDir(0, 0, 0);
								float bestDot = -2.0f;
								float bestClear = 360.0f;
								bool bestRev = false;
								for (const Vector& ex : exits)
								{
									Vector d = ex - padC;
									d.z = 0.0f;
									const float len = d.Length2D();
									if (len < 1.0f)
										continue;
									const Vector u = d / len;
									const float dot = u.x * noseDir.x + u.y * noseDir.y;
									const bool clearFwd = DriveLineClear(origin, origin + u * (len + 120.0f), v.width * 0.45f, vehicle);
									const float score = dot + (clearFwd ? 1.5f : 0.0f);
									if (score > bestDot)
									{
										bestDot = score;
										bestDir = u;
										bestClear = (std::min)(680.0f, (std::max)(340.0f, len + v.width * 0.5f));
										bestRev = dot < 0.0f;
									}
								}
								if (bestDir.Length2D() > 0.5f)
								{
									v.padExitStation = v.padStation;
									v.padExitUntil = now + 6.0f;
									v.padExitCenter = padC;
									v.padExitDir = bestDir;
									v.padExitClearDist = bestClear;
									v.padExitReverse = bestRev;
									RCBOT_DIAG("[RCBOT2] vehicle pad-exit start userid=%d veh=%d station=%d reverse=%d clear=%.0f dir=(%.2f %.2f)\n",
										userId, v.vehicleIndex, v.padExitStation, bestRev ? 1 : 0, bestClear, bestDir.x, bestDir.y);
								}
							}
						}
					}
				}
				v.retreating = false;
				v.retreatReverseUntil = 0.0f;
				v.retreatThreatValid = false;
				v.apcArmorFleeStart = 0.0f;
				v.apcArmorFleeUntil = 0.0f;
				v.apcArmorFleeThreatEnt = -1;
				v.retreatCorridor.active = false;
				v.retreatCorridor.until = 0.0f;
				v.retreatCorridor.corridorPivotBlocks = 0;
				v.parkValid = false;
				v.homeParkValid = false;
				v.padGiveUp = false;
				v.padStalls = 0;
				if (v.loadoutRefit)
				{
					// Read the loadout again soon; a refused refit (money) is not retried for 2 min.
					v.loadoutCheckAt = now + 2.0f;
					// A crate refill succeeded: a new empty cannon may start the next trip soon (expert review).
					v.loadoutRetryAt = now + (v.crateDone ? 10.0f : 120.0f);
					v.loadoutVerify = true;
				}
				const bool wasLoadout = v.loadoutRefit;
				v.loadoutRefit = false;
				v.ammoTrip = false;
				v.crateIndex = -1;
				v.crateDone = false;
				v.refitDone = false;
				v.refitStep = 0;
				v.padStation = -1;
				v.padInside = false;
				v.padNoPathCount = 0;
				v.queueWait.padWaiting = false;
				v.queueWait.padWaitSpotValid = false;
				v.queueWait.padWaitSince = 0.0f;
				v.nextHomeParkScan = 0.0f;
				v.nextReplan = 0.0f;
				// A failed loadout trip is held off by loadoutRetryAt; damage retreats stay allowed.
				if (std::strcmp(end, "repaired") != 0 && !wasLoadout)
					v.retreatCooldownUntil = now + 60.0f;
				if (s_repairRequest[team].vehicle == v.vehicleIndex)
					s_repairRequest[team] = RepairRequest();
				EmpiresAmmoRequestClear(team, v.vehicleIndex);
			}
		}
	}
	// TODO 8.3: buddy reflexes toward humans while driving (pause for a human repairing us,
	// or slow down briefly for a human on foot approaching a multi-seat vehicle with a free seat).
	{
		const bool canBuddyWait = rcbot_empires_buddy_wait.GetBool() && !v.retreating && !lawlietDrive &&
			!v.commanderCV && !v.billNye && target == nullptr && playerinfomanager != nullptr;
		const char* kitCls = team == EMP_TEAM_NF ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
		EmpiresHumanFeel::HumanVehicleRepairInput rin;
		rin.enabled = rcbot_empires_buddy_wait.GetBool();
		rin.valid = canBuddyWait && health > 0.0f && v.maxHealth > 0.0f;
		rin.hullFrac = v.maxHealth > 0.0f ? health / v.maxHealth : 1.0f;
		rin.worstArmorFrac = worstArmor;
		rin.totalHealth = total;
		if (rin.valid)
		{
			float bestDist = EmpiresHumanFeel::kHumanRepairReleaseDist;
			for (int i = 1; i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
			{
				edict_t* p = engine->PEntityOfEntIndex(i);
				if (p == nullptr || p->IsFree() || p == m_pEdict || !EmpiresIsHuman(p))
					continue;
				IPlayerInfo* info = playerinfomanager->GetPlayerInfo(p);
				if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsInAVehicle() ||
					info->GetTeamIndex() != team || info->GetHealth() <= 0)
					continue;
				const Vector hPos = CBotGlobals::entityOrigin(p);
				const float d = Dist2D(origin, hPos);
				if (d > bestDist)
					continue;
				const edict_t* curWep = CClassInterface::getCurrentWeapon(p);
				const bool holdingKit = curWep != nullptr && !curWep->IsFree() && curWep->GetClassName() != nullptr &&
					std::strcmp(curWep->GetClassName(), kitCls) == 0;
				Vector fwd;
				AngleVectors(info->GetAbsAngles(), &fwd);
				Vector toVeh = (origin + Vector(0, 0, 32.0f)) - (hPos + Vector(0, 0, 40.0f));
				if (toVeh.Length() > 1.0f)
					toVeh.NormalizeInPlace();
				bestDist = d;
				rin.humanPresent = true;
				rin.humanUserId = engine->GetPlayerUserId(p);
				rin.humanDist = d;
				rin.humanHoldingKit = holdingKit;
				rin.humanLookDot = fwd.Dot(toVeh);
			}
		}
		const int prevRepairHuman = v.humanRepairHold.humanUserId;
		const EmpiresHumanFeel::BuddyWaitEvent rev = v.humanRepairHold.update(now, rin);
		if (rev == EmpiresHumanFeel::BuddyWaitEvent::STARTED)
		{
			RCBOT_DIAG("[RCBOT2] vehicle human-repair-hold userid=%d veh=%d human=%d dist=%.0f hull=%.2f armor=%.2f\n",
				userId, v.vehicleIndex, v.humanRepairHold.humanUserId, rin.humanDist, rin.hullFrac, rin.worstArmorFrac);
		}
		else if (rev != EmpiresHumanFeel::BuddyWaitEvent::NONE)
		{
			const char* reason = rev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_DONE ? "repaired" :
				rev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_LEFT ? "human-left" :
				rev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT ? "timeout" : "interrupted";
			RCBOT_DIAG("[RCBOT2] vehicle human-repair-hold-end userid=%d veh=%d human=%d reason=%s\n",
				userId, v.vehicleIndex, prevRepairHuman, reason);
		}

		// Multi-seat pickup wait: check whether this chassis has a free passenger seat.
		static const int kPickupSeats[14] = {4, 8, 2, 2, 1, 2, 0, 0, 2, 8, 4, 2, 1, 2};
		const int totalSeats = chassis >= 0 && chassis < 14 ? kPickupSeats[chassis] : 0;
		bool hasFreeSeat = false;
		if (totalSeats > 1)
		{
			for (int s = 1; s < totalSeats; ++s)
			{
				int occ = -1;
				if (!readEmpiresEntityHandleProperty(vehicle, "m_hPassengers", s, occ) || occ <= 0)
				{
					hasFreeSeat = true;
					break;
				}
			}
		}
		EmpiresHumanFeel::HumanPickupInput pin;
		pin.enabled = rcbot_empires_buddy_wait.GetBool();
		pin.valid = canBuddyWait && !v.humanRepairHold.active && hasFreeSeat;
		if (pin.valid)
		{
			if (v.humanPickupWait.active && v.humanPickupWait.humanUserId > 0)
			{
				edict_t* tracked = CBotGlobals::playerByUserId(v.humanPickupWait.humanUserId);
				IPlayerInfo* tInfo = tracked != nullptr ? playerinfomanager->GetPlayerInfo(tracked) : nullptr;
				if (tInfo != nullptr && tInfo->IsConnected() && !tInfo->IsDead() &&
					(tInfo->IsInAVehicle() || EmpiresVehiclePlayerVehicle(this, tracked) >= 0))
				{
					pin.humanBoarded = true;
				}
			}
			float bestDist = EmpiresHumanFeel::kHumanPickupReleaseDist;
			for (int i = 1; !pin.humanBoarded && i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
			{
				edict_t* p = engine->PEntityOfEntIndex(i);
				if (p == nullptr || p->IsFree() || p == m_pEdict || !EmpiresIsHuman(p))
					continue;
				IPlayerInfo* info = playerinfomanager->GetPlayerInfo(p);
				if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsInAVehicle() ||
					info->GetTeamIndex() != team || info->GetHealth() <= 0 ||
					EmpiresVehiclePlayerVehicle(this, p) >= 0)
					continue;
				const int uid = engine->GetPlayerUserId(p);
				if (v.humanPickupWait.active && uid != v.humanPickupWait.humanUserId)
					continue;
				const Vector hPos = CBotGlobals::entityOrigin(p);
				const float d = Dist2D(origin, hPos);
				if (d > bestDist)
					continue;
				Vector toVeh2D = origin - hPos;
				toVeh2D.z = 0.0f;
				const float len2D = toVeh2D.Length2D();
				if (len2D > 1.0f)
					toVeh2D /= len2D;
				Vector hVel(0, 0, 0);
				CClassInterface::getVelocity(p, &hVel);
				const float approach = hVel.x * toVeh2D.x + hVel.y * toVeh2D.y;
				Vector fwd;
				AngleVectors(info->GetAbsAngles(), &fwd);
				bestDist = d;
				pin.humanPresent = true;
				pin.humanUserId = uid;
				pin.humanDist = d;
				pin.humanApproachSpeed = approach;
				pin.humanLookDot = fwd.x * toVeh2D.x + fwd.y * toVeh2D.y;
			}
		}
		const int prevPickupHuman = v.humanPickupWait.humanUserId;
		const EmpiresHumanFeel::BuddyWaitEvent pev = v.humanPickupWait.update(now, pin);
		if (pev == EmpiresHumanFeel::BuddyWaitEvent::STARTED)
		{
			RCBOT_DIAG("[RCBOT2] vehicle human-pickup-wait userid=%d veh=%d chassis=%d human=%d dist=%.0f approach=%.0f\n",
				userId, v.vehicleIndex, chassis, v.humanPickupWait.humanUserId, pin.humanDist, pin.humanApproachSpeed);
		}
		else if (pev != EmpiresHumanFeel::BuddyWaitEvent::NONE)
		{
			const char* reason = pev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_DONE ? "boarded" :
				pev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_LEFT ? "human-left" :
				pev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT ? "timeout" : "interrupted";
			RCBOT_DIAG("[RCBOT2] vehicle human-pickup-end userid=%d veh=%d human=%d reason=%s\n",
				userId, v.vehicleIndex, prevPickupHuman, reason);
			if (pev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT)
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=human-pickup stage=1 reason=timeout userid=%d veh=%d human=%d\n",
					userId, v.vehicleIndex, prevPickupHuman);
			}
		}

		// TODO 3.11a / 75: Brief pickup pause when a squadmate (max 5 s) or team lane-carpooler
		// (max 3 s) is actively approaching to board a free seat; never brake while exiting the VF bay.
		bool squadBoarderNear = false;
		bool squadBoarderIsCarpool = false;
		int squadBoarderUid = -1;
		float squadBoarderDist = 1.0e9f;
		const bool canSquadPickup = canBuddyWait && hasFreeSeat && !v.humanRepairHold.active && !v.humanPickupWait.active &&
			rcbot_empires_squad_ride_along.GetBool() && !v.retreating && v.exitChecked && now >= v.exitUntil;
		if (canSquadPickup)
		{
			for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
			{
				CBot* ob = CBots::getBot(slot);
				if (ob == nullptr || ob == this || !ob->inUse() || !ob->isAlive() || ob->getEdict() == nullptr)
					continue;
				CBotEmpires* emp = static_cast<CBotEmpires*>(ob);
				if (emp->getTeam() != team || !emp->m_vehicle.squadRideAlong ||
					emp->m_vehicle.vehicleIndex != v.vehicleIndex ||
					(emp->m_vehicle.stage != EmpiresVehicleStage::APPROACH &&
					 emp->m_vehicle.stage != EmpiresVehicleStage::ENTERING))
					continue;
				const float d = Dist2D(origin, emp->getOrigin());
				const float maxPickupDist = emp->m_vehicle.laneCarpool ?
					(EmpiresHumanFeel::kLaneCarpoolMaxDist + 80.0f) : EmpiresHumanFeel::kSquadPickupMaxDist;
				if (d < squadBoarderDist && d <= maxPickupDist)
				{
					squadBoarderDist = d;
					squadBoarderUid = engine->GetPlayerUserId(emp->getEdict());
					squadBoarderIsCarpool = emp->m_vehicle.laneCarpool;
					squadBoarderNear = true;
				}
			}
		}
		const float pickupWaitCap = squadBoarderIsCarpool ?
			EmpiresHumanFeel::kLaneCarpoolPickupMaxWaitSeconds :
			EmpiresHumanFeel::kSquadPickupMaxWaitSeconds;
		const float pickupCooldown = squadBoarderIsCarpool ?
			EmpiresHumanFeel::kLaneCarpoolPickupCooldownSeconds :
			EmpiresHumanFeel::kSquadPickupCooldownSeconds;
		const int prevSquadWaitUid = v.squadPickupWait.passengerUserId;
		const EmpiresHumanFeel::BuddyWaitEvent spev = v.squadPickupWait.update(
			now, rcbot_empires_squad_ride_along.GetBool(), canSquadPickup,
			squadBoarderNear, squadBoarderUid, squadBoarderDist, pickupWaitCap, pickupCooldown);
		if (spev == EmpiresHumanFeel::BuddyWaitEvent::STARTED)
		{
			RCBOT_DIAG("[RCBOT2] vehicle %s userid=%d veh=%d chassis=%d passenger=%d dist=%.0f max_wait=%.1f\n",
				squadBoarderIsCarpool ? "lane-carpool-pickup-wait" : "squad-pickup-wait",
				userId, v.vehicleIndex, chassis, v.squadPickupWait.passengerUserId, squadBoarderDist, pickupWaitCap);
		}
		else if (spev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=%s stage=1 reason=timeout userid=%d veh=%d passenger=%d\n",
				squadBoarderIsCarpool ? "lane-carpool-pickup" : "squad-pickup",
				userId, v.vehicleIndex, prevSquadWaitUid);
		}

		if (v.humanRepairHold.active || v.humanPickupWait.active || v.squadPickupWait.active)
		{
			driveTo = origin;
			arrive = 200.0f;
			throttle = 0.0f;
		}
	}
	drivingToPad = false;
	if (v.retreating)
	{
		// Nearest own, finished repair station, else the own command vehicle.
		// The class is emp_building_repairstation for both teams and its team
		// reads -1 (run 232838): without a team, it belongs to the side whose
		// CV is nearer.
		const char* cvClass = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
		const char* enemyCvClass = team == 2 ? "emp_imp_commander" : "emp_nf_commander";
		edict_t* station = nullptr;
		Vector home(0, 0, 0), enemyHome(0, 0, 0);
		bool haveHome = false, haveEnemyHome = false;
		std::vector<edict_t*> stations;
		std::vector<edict_t*> crates;
		const char* mapCrateClass = team == 2 ? "emp_nf_ammo_crate" : "emp_imp_ammo_crate";
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			// 3.10b step 2: engineer crates and the team's map ammo crates feed vehicles within 1000
			// every second (CEngineerCrate::CrateThink 0x62af30); health crates do not.
			if (v.ammoTrip && !v.CrateSkipped(i, now) &&
				((IsClass(e, "emp_eng_crate") && EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) == team) ||
					IsClass(e, mapCrateClass)))
				crates.push_back(e);
			else if (std::strstr(e->GetClassName(), "repairstation") != nullptr &&
				std::strncmp(e->GetClassName(), "emp_building_", 13) == 0)
				stations.push_back(e);
			else if (!haveHome && IsClass(e, cvClass))
			{
				home = CBotGlobals::entityOrigin(e);
				haveHome = true;
			}
			else if (!haveEnemyHome && IsClass(e, enemyCvClass))
			{
				enemyHome = CBotGlobals::entityOrigin(e);
				haveEnemyHome = true;
			}
		}
		float best = 1.0e9f;
		bool hasAnyOwnFinishedPad = false;
		const std::uint64_t navEpoch = RCBotNavMesh::VehicleNavWorldEpoch();
		for (edict_t* e : stations)
		{
			const Vector at = CBotGlobals::entityOrigin(e);
			const int stationTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
			const bool ours = stationTeam == team ||
				(stationTeam != 2 && stationTeam != 3 && haveHome &&
					(!haveEnemyHome || Dist2D(at, home) < Dist2D(at, enemyHome)));
			const int hp = EmpiresVehicleReadInt(this, e, "m_iHealth", 0);
			const int hpMax = EmpiresVehicleReadInt(this, e, "m_iMaxHealth", 0);
			if (!ours || hp <= 0 || (hpMax > 0 && hp < hpMax))
				continue;
			hasAnyOwnFinishedPad = true;
			const float d = Dist2D(origin, at);
			const int eIdx = engine->IndexOfEdict(e);
			// P0-b: Hard-filter skipped repair pads BEFORE pad selection / A* ranking (never re-select
			// a skipped unreachable pad as fallback; fall through cleanly to crate/homePark/abort).
			if (v.padSkip.IsSkipped(eIdx, now, origin.x, origin.y, navEpoch))
				continue;
			if (d < best)
			{
				best = d;
				station = e;
			}
		}
		// TODO 62: If a damaged tank fell back to homePark/parkValid because a pad was previously
		// skipped, and no engineer has claimed or healed it for >= 12 s, clear the skip and retry.
		if (station == nullptr && hasAnyOwnFinishedPad && (v.parkValid || v.homeParkValid))
		{
			const RepairRequest& rrCheck = s_repairRequest[team];
			const bool engClaimed = rrCheck.vehicle == v.vehicleIndex &&
				rrCheck.engineerUserId >= 0 && now <= rrCheck.claimUntil;
			const float parkRef = v.parkValid ? v.parkSince : v.retreatCorridor.lastActiveRepairAt;
			if (EmpiresVehicleRetreat::ShouldRetrySkippedPadFromPark(
				hasAnyOwnFinishedPad, engClaimed, now, parkRef,
				v.retreatCorridor.lastActiveRepairAt, v.queueWait.padParkRetryAt))
			{
				v.queueWait.padParkRetryAt = now;
				v.padSkip.Clear();
				v.parkValid = false;
				v.homeParkValid = false;
				v.padStation = -1;
				v.padInside = false;
				v.nextReplan = 0.0f;
				RCBOT_DIAG("[RCBOT2] vehicle pad-park-retry userid=%d veh=%d no-engineer-for=%.0fs\n",
					userId, v.vehicleIndex, now - v.retreatCorridor.lastActiveRepairAt);
				for (edict_t* e : stations)
				{
					const Vector at = CBotGlobals::entityOrigin(e);
					const int stationTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
					const bool ours = stationTeam == team ||
						(stationTeam != 2 && stationTeam != 3 && haveHome &&
							(!haveEnemyHome || Dist2D(at, home) < Dist2D(at, enemyHome)));
					const int hp = EmpiresVehicleReadInt(this, e, "m_iHealth", 0);
					const int hpMax = EmpiresVehicleReadInt(this, e, "m_iMaxHealth", 0);
					if (!ours || hp <= 0 || (hpMax > 0 && hp < hpMax))
						continue;
					const float d = Dist2D(origin, at);
					if (d < best)
					{
						best = d;
						station = e;
					}
				}
			}
		}
		// Ammo only: a crate nearer than the pad (or no pad) is enough; not once the refit has begun.
		edict_t* crate = nullptr;
		float crateDist = 1.0e9f;
		// An engineer on the way to our own call: only a near crate beats waiting for him (run
		// 20261115-014937: the second tank drove 13000 to the first tank's crate, its engineer gave up).
		const EmpiresAmmoRequest* heldCall = v.ammoTrip ? EmpiresAmmoRequestForVehicle(team, v.vehicleIndex, false) : nullptr;
		const float crateRange = heldCall != nullptr && heldCall->engineerUserId >= 0 && now <= heldCall->claimUntil ?
			2500.0f : 1.0e9f;
		if (v.ammoTrip && v.refitStep == 0)
			for (edict_t* e : crates)
			{
				const float d = Dist2D(origin, CBotGlobals::entityOrigin(e));
				if (d < crateDist && d <= crateRange && (station == nullptr || d < best))
				{
					crateDist = d;
					crate = e;
				}
			}
		if (crate == nullptr && v.crateIndex >= 0)
		{
			RCBOT_DIAG("[RCBOT2] vehicle crate-lost userid=%d veh=%d crate=%d pad=%d\n", userId, v.vehicleIndex,
				v.crateIndex, station != nullptr ? engine->IndexOfEdict(station) : -1);
			v.crateIndex = -1;
			v.nextReplan = 0.0f;
		}
		// 3.10b step 3: no crate and no pad within 2500: call for ammo; an engineer who took the
		// call (claim refreshed every frame) is waited for where the tank stands.
		bool ammoWait = false;
		if (v.ammoTrip && crate == nullptr && v.refitStep == 0 && (station == nullptr || best > 2500.0f))
		{
			const bool call = now >= v.nextAmmoCall;
			EmpiresAmmoRequest* slot = EmpiresAmmoRequestForVehicle(team, v.vehicleIndex, call);
			if (call && slot != nullptr)
			{
				EmpiresAmmoRequest& ar = *slot;
				v.nextAmmoCall = now + 25.0f;
				ar.driverUserId = userId;
				ar.until = now + 40.0f;
				if (helpers != nullptr)
					helpers->ClientCommand(m_pEdict, "emp_menu_command 29 base\n");
				RCBOT_DIAG("[RCBOT2] vehicle ammo-call userid=%d veh=%d pad=%.0f pos=(%.0f %.0f %.0f)\n", userId,
					v.vehicleIndex, station != nullptr ? best : -1.0f, origin.x, origin.y, origin.z);
			}
			if (slot != nullptr)
			{
				slot->until = (std::max)(slot->until, now + 5.0f);
				ammoWait = slot->engineerUserId >= 0 && now <= slot->claimUntil;
			}
		}
		else
			EmpiresAmmoRequestClear(team, v.vehicleIndex); // a crate or a near pad answers the call
		ctx.ammoWaiting = ammoWait && !v.parkValid;
		if (ammoWait && !v.parkValid)
		{
			driveTo = origin;
			arrive = 400.0f;
			// Waiting counts as progress (trip timeout, no-pad abort after 30 s).
			v.retreatCorridor.lastActiveRepairAt = (std::max)(v.retreatCorridor.lastActiveRepairAt, now - 20.0f);
			v.lastHealthRise = (std::max)(v.lastHealthRise, now - 20.0f);
		}
		else if (v.parkValid)
		{
			// Stuck on the way home (base gates/ramps only open from inside,
			// run 214613): wait where backing off ended, not at the obstacle
			// (engineers could not reach every side there, run 223745).
			driveTo = origin;
			arrive = 400.0f;
		}
		else if (crate != nullptr)
		{
			const Vector at = CBotGlobals::entityOrigin(crate);
			const int crateIndex = engine->IndexOfEdict(crate);
			if (v.crateIndex != crateIndex)
			{
				v.crateIndex = crateIndex;
				v.crateNearSince = -1.0f;
				v.crateAmmoSeen = -1;
				v.nextReplan = 0.0f;
				v.padStation = -1; // a later pad approach picks its entrance again
				v.padInside = false;
				RCBOT_DIAG("[RCBOT2] vehicle crate-target userid=%d veh=%d crate=%d class=%s dist=%.0f pad=%.0f stations=%zu\n", userId,
					v.vehicleIndex, crateIndex, crate->GetClassName(), crateDist, station != nullptr ? best : -1.0f, stations.size());
			}
			driveTo = at;
			arrive = 450.0f;
			// The crate measures from the vehicle's WorldSpaceCenter (1000); 850 leaves a margin.
			if ((origin - at).Length() < 850.0f)
			{
				if (v.crateNearSince < 0.0f)
				{
					v.crateNearSince = now;
					v.crateAmmoRise = now;
					RCBOT_DIAG("[RCBOT2] vehicle crate-reach userid=%d veh=%d crate=%d dist=%.0f weapons=%s\n", userId,
						v.vehicleIndex, crateIndex, (origin - at).Length(), v.weaponSummary);
				}
				if (now >= v.crateReadAt)
				{
					v.crateReadAt = now + 1.0f;
					int turretIndex = -1;
					edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) &&
						turretIndex > 0 && turretIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(turretIndex) : nullptr;
					ReadVehicleWeapons(this, turret, v);
					v.weaponReadAt = now;
					if (v.weaponHeavyTotal > v.crateAmmoSeen)
					{
						v.crateAmmoSeen = v.weaponHeavyTotal;
						v.crateAmmoRise = now;
					}
				}
				// Full when nothing came for 8 s (GiveAmmo steps every reload * 0.5 s, RE).
				if (v.weaponsKnown && v.weaponHeavyLeft && now - v.crateAmmoRise > 8.0f)
				{
					v.crateDone = true;
					RCBOT_DIAG("[RCBOT2] vehicle crate-done userid=%d veh=%d crate=%d waited=%.0f weapons=%s\n", userId,
						v.vehicleIndex, crateIndex, now - v.crateNearSince, v.weaponSummary);
				}
				else if (now - v.crateAmmoRise > 30.0f)
				{
					RCBOT_DIAG("[RCBOT2] vehicle crate-skip userid=%d veh=%d crate=%d weapons=%s\n", userId,
						v.vehicleIndex, crateIndex, v.weaponSummary);
					v.SkipCrate(crateIndex, now);
					v.crateIndex = -1;
					v.nextReplan = 0.0f;
				}
			}
		}
		else if (station != nullptr)
		{
			// Onto the pad: repairs reach 600, but refitting (emp_vehicle_build
			// while driving, Command_emp_vehicle_build 0x654750) traces for the
			// station under the vehicle.
			const Vector pad = CBotGlobals::entityOrigin(station);
			const int stationIndex = engine->IndexOfEdict(station);
			bool stationSkippedNow = false;
			if (v.padStation != stationIndex)
			{
				v.padStation = stationIndex;
				v.padProgressSince = -1.0f;
				v.padInside = false;
				v.padBayCenter = pad;
				v.padBayCenterValid = true;
				char why[512];
				const std::vector<Vector> entries = RepairPadEntrances(station, origin.z, why, sizeof(why), &v.padBayCenter);
				// Shortest reachable vehicle route first (station next to the factory: the
				// nearer entrance by air sat behind the gap between both, run 20261112-120808);
				// P0-b: when the navmesh is loaded and NO open entrance has a vehicle path, skip
				// the pad immediately in v.padSkip instead of handing an unreachable entry to drive.
				const bool meshLoaded = RCBotNavMesh::IsLoaded();
				std::vector<std::pair<float, Vector>> ranked;
				int reachableCount = 0;
				for (const Vector& entry : entries)
				{
					if (meshLoaded)
					{
						RCBotNavMesh::Path route;
						if (RCBotNavMesh::BuildVehiclePath(origin, entry, route, v.width > 0.0f ? v.width : 150.0f, false, v.waterDepth, vehicle, 0.0f, v.clearanceHeight) ==
							RCBotNavMesh::PathResult::SUCCESS)
						{
							++reachableCount;
							ranked.push_back({route.length, entry});
						}
					}
					else
					{
						ranked.push_back({Dist2D(origin, entry) * 3.0f, entry});
					}
				}
				if (meshLoaded && reachableCount == 0 && Dist2D(origin, pad) >= 220.0f)
				{
					v.padSkip.MarkSkipped(stationIndex, now,
						EmpiresPerf::VehiclePadCooldownTable::kDefaultSkipSeconds,
						origin.x, origin.y, RCBotNavMesh::VehicleNavWorldEpoch());
					v.padStation = -1;
					v.padEntryValid = false;
					v.padBayCenterValid = false;
					v.padNoPathCount = 0;
					v.nextReplan = now + 0.5f;
					drivingToPad = false;
					stationSkippedNow = true;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=2 reason=pad-entry-no-path userid=%d veh=%d station=%d skip=60s\n",
						userId, v.vehicleIndex, stationIndex);
				}
				else
				{
					std::sort(ranked.begin(), ranked.end(),
						[](const std::pair<float, Vector>& a, const std::pair<float, Vector>& b) { return a.first < b.first; });
					std::vector<Vector> sorted;
					for (const auto& r : ranked)
						sorted.push_back(r.second);
					v.padEntryValid = !sorted.empty();
					if (v.padEntryValid)
						v.padEntry = sorted[static_cast<size_t>(v.padEntryAttempt) % sorted.size()];
					RCBOT_DIAG("[RCBOT2] vehicle pad-entry userid=%d station=%d open=%zu reachable=%d entry=(%.0f %.0f) route=%.0f/%.0f try=%d %s\n",
						userId, stationIndex, entries.size(), reachableCount, v.padEntry.x, v.padEntry.y,
						ranked.empty() ? -1.0f : ranked[0].first, ranked.size() > 1 ? ranked[1].first : -1.0f,
						v.padEntryAttempt, why);
				}
			}
			if (stationSkippedNow)
			{
				driveTo = origin;
				arrive = 400.0f;
			}
			else
			{
			// TODO 62 / TODO 64: Separate pad-occupancy check from static geometry with enter/release
			// hysteresis (1850/2350 HU self range, 340/520 HU occupant clearance, 3.5 s hold) so a
			// second tank pulls off cleanly beyond the 900 HU pad footprint without wait<->enter ping-pong.
			const float selfPadDist = Dist2D(origin, pad);
			const bool selfOnOrInsidePad = v.padInside || selfPadDist < 220.0f;
			const float selfQueueDistLimit = v.queueWait.padWaiting ?
				EmpiresVehicleRetreat::kPadQueueStaySelfDistHU : EmpiresVehicleRetreat::kPadQueueEnterSelfDistHU;
			const float waitElapsed = (v.queueWait.padWaiting && v.queueWait.padWaitSince > 0.0f) ?
				(now - v.queueWait.padWaitSince) : 0.0f;
			int padOccupantVeh = -1;
			bool yieldToPadOccupant = false;
			if (!selfOnOrInsidePad && selfPadDist < selfQueueDistLimit &&
				waitElapsed < EmpiresVehicleRetreat::kPadQueueMaxWaitSec)
			{
				const float occCheckRadius = v.queueWait.padWaiting ?
					(EmpiresVehicleRetreat::kPadOccupancyReleaseRadiusHU + 180.0f) :
					EmpiresVehicleRetreat::kPadOccupancyRadiusHU;
				for (int oi = gpGlobals->maxClients + 1; oi < gpGlobals->maxEntities && !yieldToPadOccupant; ++oi)
				{
					if (oi == v.vehicleIndex)
						continue;
					edict_t* oe = engine->PEntityOfEntIndex(oi);
					if (!IsClass(oe, "emp_vehicle") || !EmpiresVehicleAlive(this, oe))
						continue;
					const Vector oPos = CBotGlobals::entityOrigin(oe);
					const float oDist = Dist2D(oPos, pad);
					if (oDist < occCheckRadius && std::fabs(oPos.z - pad.z) < 120.0f)
					{
						const bool occOnPad = oDist < EmpiresVehicleRetreat::kPadOccupancyRadiusHU;
						yieldToPadOccupant = v.queueWait.padWaiting ?
							EmpiresVehicleRetreat::ShouldKeepRepairPadQueueWait(true, true, occOnPad, oDist, waitElapsed) :
							EmpiresVehicleRetreat::ShouldYieldRepairPadToOther(
								false, selfPadDist, v.vehicleIndex, true, oDist, oi);
						if (yieldToPadOccupant)
							padOccupantVeh = oi;
					}
				}
				for (int slot = 0; slot < RCBOT_MAXPLAYERS && !yieldToPadOccupant; ++slot)
				{
					CBot* ob = CBots::getBot(slot);
					if (ob == nullptr || ob == this || !ob->inUse() || ob->getEdict() == nullptr ||
						CClassInterface::getTeam(ob->getEdict()) != team)
						continue;
					const EmpiresVehicleBrain& ov = static_cast<const CBotEmpires*>(ob)->m_vehicle;
					if (ov.vehicleIndex <= 0 || ov.vehicleIndex == v.vehicleIndex)
						continue;
					const bool otherExitingThisPad = ov.padExitStation == stationIndex && now < ov.padExitUntil;
					const bool otherUsingThisPad = (ov.retreating && ov.padStation == stationIndex && !ov.queueWait.padWaiting);
					if (!otherExitingThisPad && !otherUsingThisPad)
						continue;
					edict_t* oe = engine->PEntityOfEntIndex(ov.vehicleIndex);
					if (oe == nullptr || oe->IsFree())
						continue;
					const float oDist = Dist2D(CBotGlobals::entityOrigin(oe), pad);
					const bool otherCommitted = otherExitingThisPad || ov.padInside ||
						oDist < (v.queueWait.padWaiting ? EmpiresVehicleRetreat::kPadOccupancyReleaseRadiusHU :
							EmpiresVehicleRetreat::kPadOccupancyRadiusHU);
					const bool shouldWait = v.queueWait.padWaiting ?
						(EmpiresVehicleRetreat::ShouldKeepRepairPadQueueWait(true, true, otherCommitted, oDist, waitElapsed) ||
							EmpiresVehicleRetreat::ShouldYieldRepairPadToOther(
								false, selfPadDist, v.vehicleIndex, otherCommitted, oDist, ov.vehicleIndex)) :
						EmpiresVehicleRetreat::ShouldYieldRepairPadToOther(
							false, selfPadDist, v.vehicleIndex, otherCommitted, oDist, ov.vehicleIndex);
					if (shouldWait)
					{
						yieldToPadOccupant = true;
						padOccupantVeh = ov.vehicleIndex;
					}
				}
			}
			if (yieldToPadOccupant)
			{
				if (!v.queueWait.padWaiting)
				{
					v.queueWait.padWaiting = true;
					v.queueWait.padWaitSince = now;
					v.queueWait.padWaitSpotValid = false;
				}
				if (!v.queueWait.padWaitSpotValid)
				{
					const Vector entryRef = v.padEntryValid ? v.padEntry : (pad + Vector(1150.0f, 0.0f, 0.0f));
					Vector axis = entryRef - pad;
					axis.z = 0.0f;
					const float entryDist = (std::max)(1020.0f, axis.Length2D());
					if (axis.Length2D() > 1.0f)
						axis /= axis.Length2D();
					else
						axis = Vector(1.0f, 0.0f, 0.0f);
					const float relSide = -(origin.x - pad.x) * axis.y + (origin.y - pad.y) * axis.x;
					const float firstSign = relSide >= 0.0f ? 1.0f : -1.0f;
					const float signs[2] = { firstSign, -firstSign };
					// TODO 64: Stage beyond the 850-900 HU pad OBB (along entryDist + 80..260 HU) so
					// PointNearBuilding(180) does not reject every lateral staging candidate.
					const float backOffs[2] = { entryDist + 80.0f, entryDist + 260.0f };
					const float latOffs[2] = { 380.0f, 520.0f };
					for (int di = 0; di < 2 && !v.queueWait.padWaitSpotValid; ++di)
					{
						for (int si = 0; si < 2 && !v.queueWait.padWaitSpotValid; ++si)
						{
							float wx = pad.x, wy = pad.y;
							EmpiresVehicleRetreat::ComputePadLateralWaitPoint(
								pad.x, pad.y, entryRef.x, entryRef.y, signs[si], backOffs[di], latOffs[di], wx, wy);
							Vector cand(wx, wy, pad.z);
							if (RCBotNavMesh::IsLoaded())
							{
								if (!RCBotNavMesh::ClosestPointOnMesh(cand, 260.0f, cand))
									continue;
								if (RCBotNavMesh::PointNearBuilding(cand, 180.0f))
									continue;
								RCBotNavMesh::Path p;
								if (RCBotNavMesh::BuildVehiclePath(origin, cand, p, v.width > 0.0f ? v.width : 150.0f,
									false, v.waterDepth, vehicle, 0.0f, v.clearanceHeight) != RCBotNavMesh::PathResult::SUCCESS)
									continue;
							}
							v.queueWait.padWaitSpot = cand;
							v.queueWait.padWaitSpotValid = true;
						}
					}
					if (!v.queueWait.padWaitSpotValid)
					{
						v.queueWait.padWaitSpot = origin;
						v.queueWait.padWaitSpotValid = true;
					}
					v.nextReplan = 0.0f;
					RCBOT_DIAG("[RCBOT2] vehicle pad-queue-wait userid=%d veh=%d station=%d occupant=%d spot=(%.0f %.0f)\n",
						userId, v.vehicleIndex, stationIndex, padOccupantVeh,
						v.queueWait.padWaitSpot.x, v.queueWait.padWaitSpot.y);
				}
				drivingToPad = false;
				driveTo = v.queueWait.padWaitSpot;
				arrive = 180.0f;
				// Waiting cleanly off-axis counts as progress (capped at kPadQueueMaxWaitSec so a deadlocked pad still escalates).
				if (now - v.queueWait.padWaitSince < EmpiresVehicleRetreat::kPadQueueMaxWaitSec)
				{
					v.retreatCorridor.lastActiveRepairAt = (std::max)(v.retreatCorridor.lastActiveRepairAt, now - 15.0f);
					v.lastHealthRise = (std::max)(v.lastHealthRise, now - 15.0f);
				}
			}
			else
			{
			if (v.queueWait.padWaiting)
			{
				v.queueWait.padWaiting = false;
				v.queueWait.padWaitSpotValid = false;
				v.queueWait.padWaitSince = 0.0f;
				v.nextReplan = 0.0f;
				RCBOT_DIAG("[RCBOT2] vehicle pad-queue-enter userid=%d veh=%d station=%d\n", userId, v.vehicleIndex, stationIndex);
			}
			const Vector& padTarget = v.padBayCenterValid ? v.padBayCenter : pad;
			const float selfBayDist = Dist2D(origin, padTarget);
			drivingToPad = selfBayDist >= 145.0f;
			if (!v.padInside &&
				((selfBayDist < 210.0f && std::fabs(origin.z - pad.z) < 95.0f) ||
				 (v.padEntryValid && EmpiresContextSteer::PadEntryAligned(
					origin.x, origin.y, padTarget.x, padTarget.y, v.padEntry.x, v.padEntry.y,
					heading, speed, true))))
			{
				v.padInside = true;
				v.nextReplan = 0.0f;
				RCBOT_DIAG("[RCBOT2] vehicle pad-enter userid=%d pos=(%.0f %.0f)\n", userId, origin.x, origin.y);
			}
			if (v.padEntryValid && v.padInside)
			{
				Vector axis = v.padEntry - padTarget;
				axis.z = 0.0f;
				const float len = axis.Length2D();
				if (len > 1.0f)
				{
					axis /= len;
					const float along = (origin.x - padTarget.x) * axis.x + (origin.y - padTarget.y) * axis.y;
					const float absLat = std::fabs(-(origin.x - padTarget.x) * axis.y + (origin.y - padTarget.y) * axis.x);
					if (!EmpiresContextSteer::PadInsideStillAligned(along, absLat))
					{
						v.padInside = false;
						v.nextReplan = 0.0f;
						RCBOT_DIAG("[RCBOT2] vehicle pad-realign userid=%d pos=(%.0f %.0f) along=%.0f lat=%.0f\n",
							userId, origin.x, origin.y, along, absLat);
					}
				}
			}
			if (v.padEntryValid && !v.padInside)
			{
				driveTo = v.padEntry;
				arrive = EmpiresContextSteer::kPadEntryArriveRadiusHU;
			}
			else
			{
				driveTo = padTarget;
				arrive = 90.0f;
				// On the pad follow its unobstructed bay axis (entry -> bayCenter) with lateral-adaptive
				// pure-pursuit lookahead so wide Heavy tanks pull squarely onto the ramp centerline.
				if (v.padEntryValid)
				{
					Vector axis = v.padEntry - padTarget;
					axis.z = 0.0f;
					const float len = axis.Length2D();
					if (len > 1.0f)
					{
						axis /= len;
						const float along = (origin.x - padTarget.x) * axis.x + (origin.y - padTarget.y) * axis.y;
						const float absLat = std::fabs(-(origin.x - padTarget.x) * axis.y + (origin.y - padTarget.y) * axis.x);
						if (along > 140.0f)
						{
							const float look = EmpiresContextSteer::PadCenterlineLookahead(absLat);
							driveTo = padTarget + axis * (std::max)(0.0f, along - look);
							driveTo.z = padTarget.z;
						}
					}
				}
			}
			if (v.preserveCustomLoadout)
				v.refitDone = true;
			if (!v.refitDone && (Dist2D(origin, pad) < 175.0f || selfBayDist < 145.0f) &&
				std::fabs(forwardSpeed) < 65.0f &&
				now >= v.refitNext && helpers != nullptr)
			{
				const bool nf = team == 2;
				char command[96] = "";
				// Same loadout as bought: the game charges only the difference to the vehicle's
				// total cost (0x6550a7), so this refit is free and needs no reserve check
				// (run 214852: pool unchanged, armor 14 -> 140; RE vehicle-driving.md).
				switch (v.refitStep)
				{
				case 0:
				{
					bool researchDone[EmpiresCommanderEconomy::kResearchItemCount] = {};
					const bool haveResearch = EmpiresReadTeamResearch(team, researchDone);
					float budget = -1.0f;
					float pool = -1.0f;
					if (EmpiresTeamResources(team, pool))
					{
						const float wages = (std::max)(0.0f, EmpiresPlayerWages(m_pEdict));
						const float reserve = EmpiresTeamEconomy::ActiveReserve(
							EmpiresTeamEconomy::Team(team), gpGlobals->curtime);
						budget = wages + (std::max)(0.0f, pool - reserve);
					}
					// 3.10f: keep a missile launcher the vehicle carries; add one only on an
					// upgrade refit with money for it.
					bool withMissile = false;
					if (rcbot_empires_vehicle_missiles.GetBool())
					{
						int turretIndex = -1;
						edict_t* turret = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) &&
							turretIndex > 0 && turretIndex < gpGlobals->maxEntities ?
							engine->PEntityOfEntIndex(turretIndex) : nullptr;
						withMissile = VehicleCarriesMissile(turret) ||
							(!v.ammoTrip && (budget < 0.0f || budget >= EmpiresVehicleLoadout::kMissileCost));
					}
					v.refitLoadout = EmpiresVehicleLoadout::ChooseRefitLoadout(
						nf, chassis, haveResearch ? researchDone : nullptr,
						EmpiresVehicleLoadout::RefitAllowsUpgrades(v.ammoTrip, armorMax),
						armorMax > EmpiresVehicleLoadout::kPlainPlateHealth ? -1.0f : budget, withMissile); // better plates are paid for
					snprintf(command, sizeof(command), "emp_vehicle_chassis %d\n", v.refitLoadout.chassis);
					break;
				}
				case 1:
				case 2:
				{
					const EmpiresVehicleLoadout::WeaponCommandList wcmds =
						EmpiresVehicleLoadout::BuildLoadoutWeaponCommands(v.refitLoadout, false);
					const bool wantCannonStep = (v.refitStep == 1);
					for (int wi = 0; wi < wcmds.count; ++wi)
					{
						const EmpiresVehicleLoadout::WeaponCommandSpec& w = wcmds.items[wi];
						if (w.cannonStep != wantCannonStep)
							continue;
						char wcmd[96];
						snprintf(wcmd, sizeof(wcmd), "emp_vehicle_weapon %d 0 %d %d %d 0 0 0 0 %d\n",
							w.slot, w.weapon, w.g0, w.g1, w.mode);
						helpers->ClientCommand(m_pEdict, wcmd);
						RCBOT_DIAG("[RCBOT2] vehicle refit userid=%d veh=%d step=%d cmd=%s", userId,
							v.vehicleIndex, v.refitStep, wcmd);
					}
					break;
				}
				case 3:
					snprintf(command, sizeof(command), "emp_vehicle_armor 0 %d\n", v.refitLoadout.armorType);
					break;
				case 4:
					snprintf(command, sizeof(command), "emp_vehicle_armor_levels %d %d %d %d\n",
						v.refitLoadout.armorLevels[0], v.refitLoadout.armorLevels[1],
						v.refitLoadout.armorLevels[2], v.refitLoadout.armorLevels[3]);
					break;
				case 5:
					snprintf(command, sizeof(command), "emp_vehicle_engine 0 %d\n", v.refitLoadout.engine);
					break;
				case 6: snprintf(command, sizeof(command), "emp_vehicle_build\n"); break;
				default: break;
				}
				if (command[0] != '\0')
				{
					helpers->ClientCommand(m_pEdict, command);
					RCBOT_DIAG("[RCBOT2] vehicle refit userid=%d veh=%d step=%d cmd=%s", userId, v.vehicleIndex,
						v.refitStep, command);
				}
				v.refitNext = now + 0.3f;
				if (++v.refitStep > 6)
				{
					v.refitDone = true;
					RCBOT_DIAG("[RCBOT2] vehicle refit-sent userid=%d veh=%d hp=%.0f armor=%d/%d/%d/%d pad=%.0f\n", userId,
						v.vehicleIndex, health, armor[0], armor[1], armor[2], armor[3], Dist2D(origin, pad));
				}
			}
			}
			}
		}
		else if (v.loadoutRefit && (!haveHome || now - v.lastHealthRise > (v.ammoTrip ? 60.0f : 30.0f)))
		{
			EmpiresAmmoRequestClear(team, v.vehicleIndex);
			// No finished own pad for 30 s (a new one may still be building: head home meanwhile,
			// run 20261114-2216): the loadout cannot be changed, fight on and look again later.
			v.retreating = false;
			v.loadoutRefit = false;
			v.ammoTrip = false;
			v.crateIndex = -1;
			v.loadoutRetryAt = now + 60.0f;
			v.nextReplan = 0.0f;
			// Pad lost mid-refit: start the next refit from step 0 (expert review).
			v.refitDone = false;
			v.refitStep = 0;
			v.padStation = -1;
			v.padInside = false;
			v.homeParkValid = false;
			RCBOT_DIAG("[RCBOT2] vehicle retreat-abort userid=%d veh=%d reason=loadout-no-pad\n", userId, v.vehicleIndex);
		}
		else if (haveHome)
		{
			// Park in front of the CV, not on it: an engineer's stand spot
			// inside the CV box has no route (run 215310, nav-detour no-exit).
			if ((!v.homeParkValid || Dist2D(v.homeParkFor, home) > 300.0f) && now >= v.nextHomeParkScan)
			{
				v.nextHomeParkScan = now + 4.0f;
				Vector away = origin - home;
				away.z = 0.0f;
				away = away.Length() > 1.0f ? away.Normalized() : Vector(1, 0, 0);
				v.homeParkValid = false;
				// The side towards the vehicle is chosen far from base; there a building may stand
				// (Coast BE, run 20261120-152144: spot behind the barracks, 2-point route through it,
				// give-up). Turn around the CV in 45° steps to the first free, reachable spot.
				for (int k = 0; k < 8; ++k)
				{
					const float a = static_cast<float>((k + 1) / 2) * (k % 2 ? 0.785398f : -0.785398f);
					const Vector dir(away.x * std::cos(a) - away.y * std::sin(a),
						away.x * std::sin(a) + away.y * std::cos(a), 0.0f);
					Vector candidate = home + dir * 700.0f;
					if (!RCBotNavMesh::ClosestPointOnMesh(candidate, 300.0f, candidate))
						continue;
					RCBotNavMesh::Path path;
					if (RCBotNavMesh::PointNearBuilding(candidate, 200.0f) ||
						RCBotNavMesh::BuildVehiclePath(origin, candidate, path, v.width, false, v.waterDepth, vehicle, 0.0f, v.clearanceHeight) !=
							RCBotNavMesh::PathResult::SUCCESS ||
						path.points.empty() || (path.points.back() - candidate).Length() > 250.0f)
						continue;
					v.homePark = candidate;
					v.homeParkFor = home;
					v.homeParkValid = true;
					RCBOT_DIAG("[RCBOT2] vehicle home-park userid=%d veh=%d spot=(%.0f %.0f %.0f) cv=(%.0f %.0f) turn=%d\n",
						userId, v.vehicleIndex, candidate.x, candidate.y, candidate.z, home.x, home.y, k);
					break;
				}
				if (!v.homeParkValid)
				{
					float leftClr = 360.0f, rightClr = 360.0f;
					MeasureVehicleSideClearance(vehicle, origin, heading, 420.0f, leftClr, rightClr);
					edict_t* ownVf = nullptr;
					Vector ownVfOrigin;
					int ownVfTeam = -1;
					const bool inOwnBay = v.exitUntil > 0.0f ||
						(findEmpiresVehicleFactory(team, ownVf, ownVfOrigin, ownVfTeam) &&
						 IsNearFactoryBay(ownVf, origin, 400.0f));
					const float distToGate = v.ctxNarrow ? Dist2D(origin, v.ctxGatePoint) : 9999.0f;
					const bool tightCorridor = EmpiresVehicleRetreat::IsInTightGateOrCorridor(
						false, v.ctxNarrow, distToGate, v.width, leftClr, rightClr, inOwnBay);
					const bool rearClear = SafeHeading(origin, heading + 180.0f, 220.0f) &&
						DriveLineClear(origin, origin + YawDir(heading + 180.0f) * 180.0f, v.width * 0.45f, vehicle);
					EmpiresVehicleRetreat::RetreatParkEntryInput peIn;
					peIn.now = now;
					peIn.posX = origin.x;
					peIn.posY = origin.y;
					peIn.parkCount = v.parkCount;
					peIn.inTightCorridor = tightCorridor;
					peIn.rearSafe = rearClear;
					peIn.rearLineClear = rearClear;
					const EmpiresVehicleRetreat::RetreatParkEntryAction peAction =
						EmpiresVehicleRetreat::EvaluateRetreatParkEntry(v.retreatCorridor, peIn);
					if (peAction == EmpiresVehicleRetreat::RetreatParkEntryAction::ALLOW_PARK)
					{
						v.parkValid = true;
						v.park = origin;
						v.parkSince = now;
						++v.parkCount;
						RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=no-home-park userid=%d veh=%d parks=%d\n",
							userId, v.vehicleIndex, v.parkCount);
					}
					else if (peAction == EmpiresVehicleRetreat::RetreatParkEntryAction::START_REVERSE_RETREAT)
					{
						EmpiresVehicleRetreat::StartReverseRetreat(v.retreatCorridor, now, origin.x, origin.y, false);
						RCBOT_DIAG("[RCBOT2] vehicle reverse-retreat start userid=%d veh=%d trigger=no-home-park pos=(%.0f %.0f)\n",
							userId, v.vehicleIndex, origin.x, origin.y);
					}
					else
					{
						v.retreating = false;
						v.parkValid = false;
						v.homeParkValid = false;
						v.retreatReverseUntil = 0.0f;
						v.apcArmorFleeStart = 0.0f;
						v.apcArmorFleeUntil = 0.0f;
						v.apcArmorFleeThreatEnt = -1;
						v.retreatCorridor.active = false;
						v.retreatCooldownUntil = now + 60.0f;
						v.nextReplan = 0.0f;
						RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=2 reason=no-home-park-tight userid=%d veh=%d pos=(%.0f %.0f)\n",
							userId, v.vehicleIndex, origin.x, origin.y);
					}
				}
			}
			driveTo = v.homeParkValid ? v.homePark : origin;
			arrive = 250.0f;
		}
		ram = false;
		throttle = 1.0f;
		const bool arrived = (v.parkValid || station != nullptr || haveHome) &&
			Dist2D(origin, driveTo) < arrive + 200.0f;
		// Engineers only without a finished repair pad (user): with a pad the
		// tank repairs and refits there; only if it got stuck on the way.
		if (arrived && (v.parkValid || station == nullptr) && !v.loadoutRefit &&
			now >= v.nextRepairCall)
		{
			v.nextRepairCall = now + 25.0f;
			RepairRequest& r = s_repairRequest[team];
			if (r.vehicle != v.vehicleIndex && r.human && RepairRequestVehicle(team) != nullptr &&
				rcbot_empires_humans_first.GetBool())
			{
				// TODO 8.3: a human vehicle is being repaired; call again a bit later.
				v.nextRepairCall = now + 8.0f;
				RCBOT_DIAG("[RCBOT2] vehicle repair-call-wait userid=%d veh=%d human_veh=%d\n", userId, v.vehicleIndex, r.vehicle);
			}
			else
			{
				if (r.vehicle != v.vehicleIndex)
					r = RepairRequest();
				r.vehicle = v.vehicleIndex;
				r.driverUserId = userId;
				r.origin = origin;
				r.until = now + 30.0f;
				r.side = v.worstSide;
				if (helpers != nullptr)
					helpers->ClientCommand(m_pEdict, "emp_menu_command 30 base\n");
				RCBOT_DIAG("[RCBOT2] vehicle repair-call userid=%d veh=%d hp=%.0f/%.0f station=%d pos=(%.0f %.0f %.0f)\n",
					userId, v.vehicleIndex, health, v.maxHealth,
					station != nullptr ? engine->IndexOfEdict(station) : -1, origin.x, origin.y, origin.z);
			}
		}
		if (arrived && s_repairRequest[team].vehicle == v.vehicleIndex)
		{
			s_repairRequest[team].until = (std::max)(s_repairRequest[team].until, now + 5.0f);
			s_repairRequest[team].armorDamaged = worstSide >= 0 && worstArmor < 0.95f;
			s_repairRequest[team].side = worstSide;
		}
	}


}

// A vehicle's repair call may take this engineer: not while the commander's order stands (the
// assist owned the bot for up to 60 s and orders were ignored, human test 15.11., run
// 20261115-125702), and an EngiBot only inside its base leash.
bool CBotEmpires::empiresRepairCallAllowed(edict_t* hurt)
{
	if (hurt == nullptr || m_pEdict == nullptr)
		return false;
	if (engine != nullptr && readEmpiresGuardTargetIndex() == engine->IndexOfEdict(hurt))
		return true; // explicitly ordered to guard this vehicle/CV
	if (commanderOrderHoldsFrom(hurt))
		return false;
	return !EmpiresIsEngibot(m_pEdict) || EmpiresEngibotWithinLeash(m_pEdict, CBotGlobals::entityOrigin(hurt));
}

bool CBotEmpires::empiresVehicleRepairClaimed() const
{
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr)
		return false;
	const int team = CClassInterface::getTeam(m_pEdict);
	if (team < 0 || team >= 4)
		return false;
	const RepairRequest& r = s_repairRequest[team];
	return r.engineerUserId == engine->GetPlayerUserId(m_pEdict) && gpGlobals->curtime <= r.claimUntil &&
		RepairRequestVehicle(team) != nullptr;
}

edict_t* CBotEmpires::findEmpiresBuddyRepairVehicle(int& worstSide, bool& armorDamaged, int& driverUserId)
{
	worstSide = -1;
	armorDamaged = false;
	driverUserId = -1;
	const int mode = rcbot_empires_buddy_repair.GetInt();
	if (mode <= 0 || gpGlobals == nullptr || engine == nullptr || playerinfomanager == nullptr)
		return nullptr;
	const int team = getTeam();
	const Vector origin = getOrigin();
	edict_t* best = nullptr;
	float bestDist = 1200.0f;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || !IsClass(e, "emp_vehicle") ||
			EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) != team ||
			IsCommanderChassis(EmpiresVehicleReadInt(this, e, "m_iChassis", -1)))
			continue;
		const float d = Dist2D(origin, CBotGlobals::entityOrigin(e));
		if (d >= bestDist)
			continue;
		const int uid = engine->GetPlayerUserId(m_pEdict);
		auto skip = [&](const char* why) {
			RCBOT_DIAG("[RCBOT2] buddy-repair skip userid=%d veh=%d dist=%.0f reason=%s\n", uid, i, d, why);
		};
		if (!empiresRepairCallAllowed(e))
		{
			skip("order");
			continue;
		}
		// Driver seat: a human, or empty (parked); bots call for repair themselves.
		int driver = -1;
		int driverUid = -1;
		if (readEmpiresEntityHandleProperty(e, "m_hPassengers", 0, driver) && driver > 0 && driver <= gpGlobals->maxClients)
		{
			edict_t* p = engine->PEntityOfEntIndex(driver);
			IPlayerInfo* info = p != nullptr ? playerinfomanager->GetPlayerInfo(p) : nullptr;
			if (info == nullptr || (!EmpiresIsHuman(p) && mode < 2))
			{
				continue;
			}
			driverUid = engine->GetPlayerUserId(p);
		}
		int side = -1;
		bool armor = false;
		if (!VehicleNeedsBaseRepair(this, e, 60.0f, side, armor))
		{
			continue;
		}
		// Worth walking over for: hull below 90 % or an armor side below 85 %.
		float hp = 0.0f, maxHp = 0.0f;
		const bool hullLow = ReadVehicleHealth(e, hp) && ReadVehicleMaxHealth(e, maxHp) && hp < maxHp * 0.9f;
		const int sideMax = side >= 0 ? ReadMaxArmorSide(this, e, side) : 0;
		const bool armorLow = armor && side >= 0 && sideMax > 0 && ReadArmorSide(e, side) < static_cast<int>(sideMax * 0.85f);
		if (!hullLow && !armorLow)
		{
			continue;
		}
		best = e;
		bestDist = d;
		worstSide = side;
		armorDamaged = armor;
		driverUserId = driverUid;
	}
	return best;
}

bool CBotEmpires::handleEmpiresVehicleRepairRequest()
{
	if (gpGlobals == nullptr || engine == nullptr || !isEmpiresEngineerClass() ||
		commanderDutyBlocksSideTasks())
		return false;
	const int team = getTeam();
	// TODO 8.3: no call standing -> look for a damaged human or parked vehicle nearby and help unasked
	// (EngiBots have their own base scan). Uses the bot repair call, so the walk and REPAIR_ASSIST stay the same.
	// A standing bot call gives way to a damaged human-driven vehicle nearby (humans first).
	const bool botCallStands = team >= 0 && team < 4 && RepairRequestVehicle(team) != nullptr &&
		!s_repairRequest[team].human && rcbot_empires_humans_first.GetBool();
	if ((RepairRequestVehicle(team) == nullptr || botCallStands) && !EmpiresIsEngibot(m_pEdict) &&
		gpGlobals->curtime >= m_tankEscort.buddyRepairScan && team >= 0 && team < 4)
	{
		m_tankEscort.buddyRepairScan = gpGlobals->curtime + 2.0f;
		int side = -1, driverUid = -1;
		bool armorDamaged = false;
		edict_t* buddy = findEmpiresBuddyRepairVehicle(side, armorDamaged, driverUid);
		const bool humanDriver = buddy != nullptr && EmpiresIsHumanUserId(driverUid);
		if (buddy != nullptr && m_buildAssign.stage > 0 && !humanDriver)
			buddy = nullptr;
		if (buddy != nullptr && botCallStands && (!humanDriver || engine->IndexOfEdict(buddy) == s_repairRequest[team].vehicle))
			buddy = nullptr;
		if (buddy != nullptr)
		{
			RepairRequest& r = s_repairRequest[team];
			if (botCallStands)
				RCBOT_DIAG("[RCBOT2] buddy-repair human-first userid=%d bot_veh=%d human_veh=%d\n",
					engine->GetPlayerUserId(m_pEdict), r.vehicle, engine->IndexOfEdict(buddy));
			r = RepairRequest();
			r.vehicle = engine->IndexOfEdict(buddy);
			r.driverUserId = driverUid;
			r.origin = CBotGlobals::entityOrigin(buddy);
			r.until = gpGlobals->curtime + 20.0f;
			r.side = side;
			r.armorDamaged = armorDamaged;
			r.baseScan = true; // repair until full, like the EngiBot scan
			r.human = humanDriver;
			RCBOT_DIAG("[RCBOT2] buddy-repair start userid=%d veh=%d driver=%d dist=%.0f side=%d armor=%d\n",
				engine->GetPlayerUserId(m_pEdict), r.vehicle, driverUid, Dist2D(getOrigin(), r.origin), side,
				armorDamaged ? 1 : 0);
		}
	}
	edict_t* hurt = RepairRequestVehicle(team);
	if (hurt == nullptr || !empiresRepairCallAllowed(hurt))
		return false;
	if (m_buildAssign.stage > 0 && !s_repairRequest[team].human)
		return false;
	const float now = gpGlobals->curtime;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	RepairRequest& r = s_repairRequest[team];
	if (r.engineerUserId != userId && now <= r.claimUntil)
		return false; // another engineer has it
	const Vector at = CBotGlobals::entityOrigin(hurt);
	if (Dist2D(getOrigin(), at) > 16000.0f)
		return false;
	r.engineerUserId = userId;
	r.claimUntil = now + 10.0f;
	// Re-issue only when idle, the vehicle moved, or after a long while:
	// every new request restarts the route (run 220710: the engineer swung
	// between 7800 and 8700 away with a request every 5 s).
	const bool idle = m_pSchedules == nullptr || m_pSchedules->isEmpty();
	if ((idle && now >= m_vehicle.nextAssistNav) || Dist2D(m_vehicle.assistNavGoal, at) > 400.0f ||
		now >= m_vehicle.nextAssistNav + 25.0f)
	{
		m_vehicle.nextAssistNav = now + 5.0f;
		m_vehicle.assistNavGoal = at;
		// Stand next to the damaged armor side (not blindly the closest healthy side).
		Vector spot = NearestOnVehicle(hurt, getOrigin());
		if (r.armorDamaged && r.side >= 0 && r.side < 4 && hurt->GetCollideable() != nullptr)
		{
			static const float kDirX[4] = {0.0f, 0.0f, -1.0f, 1.0f};
			static const float kDirY[4] = {1.0f, -1.0f, 0.0f, 0.0f};
			ICollideable* hbox = hurt->GetCollideable();
			matrix3x4_t toWorld;
			AngleMatrix(hbox->GetCollisionAngles(), hbox->GetCollisionOrigin(), toWorld);
			const Vector hmins = hbox->OBBMins(), hmaxs = hbox->OBBMaxs();
			const Vector hmid = (hmins + hmaxs) * 0.5f;
			const float hhx = (hmaxs.x - hmins.x) * 0.5f, hhy = (hmaxs.y - hmins.y) * 0.5f;
			const Vector sideLocal(hmid.x + kDirX[r.side] * (hhx + 55.0f),
				hmid.y + kDirY[r.side] * (hhy + 55.0f), hmins.z);
			VectorTransform(sideLocal, toWorld, spot);
		}
		else
		{
			Vector away = getOrigin() - spot;
			away.z = 0.0f;
			if (away.Length() > 1.0f)
				spot += away.Normalized() * 60.0f;
		}
		Vector onMesh;
		if (RCBotNavMesh::ClosestPointOnMesh(spot, 200.0f, onMesh))
			spot = onMesh;
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "vehicle-repair", 0.0f);
		if (!requestNavigation(spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			return false;
		RCBOT_DIAG("[RCBOT2] vehicle repair-walk userid=%d veh=%d to=(%.0f %.0f %.0f) dist=%.0f\n", userId,
			engine->IndexOfEdict(hurt), spot.x, spot.y, spot.z, Dist2D(getOrigin(), at));
	}
	return true;
}

void CBotEmpires::endEmpiresTankEscort(const char* reason)
{
	if (m_tankEscort.vehicle < 0)
		return;
	const int team = getTeam();
	const int userId = engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1;
	if (team >= 0 && team < 4 && s_escortClaim[team].engineerUserId == userId)
		s_escortClaim[team] = EscortClaim();
	RCBOT_DIAG("[RCBOT2] tank-escort end userid=%d veh=%d reason=%s\n", userId, m_tankEscort.vehicle, reason);
	m_tankEscort.vehicle = -1;
}

// TODO 8.4: one free engineer per team walks with an own driven tank (not the CV, not an APC) and stays
// ~350 HU behind it; when the tank stands damaged it gets the normal repair call (REPAIR_ASSIST walk
// and repair stay the same). Sits below turrets/walls in the engineer chain, above capture/squad/roam.
bool CBotEmpires::handleEmpiresTankEscort()
{
	if (!rcbot_empires_tank_escort.GetBool() || gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr ||
		!isEmpiresEngineerClass() || EmpiresIsEngibot(m_pEdict) ||
		commanderDutyBlocksSideTasks() || m_buildAssign.stage > 0)
	{
		endEmpiresTankEscort(commanderDutyBlocksSideTasks() ? "commander" :
			m_buildAssign.stage > 0 ? "build-assign" : "off");
		return false;
	}
	const int team = getTeam();
	if (team >= 2 && team <= 3 && m_tankEscort.vehicle > 0 && m_vehicle.stage == EmpiresVehicleStage::REPAIR_ASSIST &&
		m_vehicle.assistVehicle.get() != nullptr && engine->IndexOfEdict(m_vehicle.assistVehicle.get()) == m_tankEscort.vehicle)
	{
		s_escortClaim[team].until = gpGlobals->curtime + 10.0f; // repairing our tank: still its escort
		return false;
	}
	if (team < 2 || team > 3 || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 || m_vehicle.stage != EmpiresVehicleStage::NONE)
	{
		endEmpiresTankEscort("busy");
		return false;
	}
	const float now = gpGlobals->curtime;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const Vector origin = getOrigin();
	EscortClaim& claim = s_escortClaim[team];
	auto tankOk = [&](int index, float maxDist) -> edict_t* {
		edict_t* e = index > 0 ? engine->PEntityOfEntIndex(index) : nullptr;
		if (e == nullptr || e->IsFree() || !IsClass(e, "emp_vehicle") || !EmpiresVehicleAlive(this, e) ||
			EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1) != team)
			return nullptr;
		const int chassis = EmpiresVehicleReadInt(this, e, "m_iChassis", -1);
		if (IsCommanderChassis(chassis) || IsApcChassis(chassis))
			return nullptr;
		int driver = -1;
		if (!readEmpiresEntityHandleProperty(e, "m_hPassengers", 0, driver) || driver <= 0 || driver > gpGlobals->maxClients)
			return nullptr; // parked/empty: buddy repair (8.3) covers it
		return Dist2D(origin, CBotGlobals::entityOrigin(e)) <= maxDist ? e : nullptr;
	};
	edict_t* tank = m_tankEscort.vehicle > 0 ? tankOk(m_tankEscort.vehicle, 9000.0f) : nullptr;
	if (m_tankEscort.vehicle > 0 && tank == nullptr)
		endEmpiresTankEscort("tank-gone");
	if (tank == nullptr)
	{
		if (now < m_tankEscort.nextScan || now < m_tankEscort.cooldownUntil)
			return false;
		m_tankEscort.nextScan = now + 3.0f;
		if (claim.engineerUserId >= 0 && claim.engineerUserId != userId && now < claim.until)
			return false; // another engineer escorts already
		float bestDist = 3000.0f;
		if (rcbot_empires_world_snapshot_cache.GetBool())
		{
			const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
			for (const EmpiresSnapshotVehicle& sv : snap.vehicles)
			{
				if (!sv.alive || sv.team != team || sv.isCV || IsApcChassis(sv.chassis) ||
					sv.driverClient <= 0 || sv.driverClient > gpGlobals->maxClients)
					continue;
				if (sv.entIndex == m_tankEscort.rejected && now < m_tankEscort.cooldownUntil + 60.0f)
					continue;
				const float d = Dist2D(origin, sv.origin);
				if (d > bestDist)
					continue;
				bestDist = d;
				tank = sv.edict;
			}
		}
		else for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			if (i == m_tankEscort.rejected && now < m_tankEscort.cooldownUntil + 60.0f)
				continue;
			edict_t* e = tankOk(i, bestDist);
			if (e == nullptr)
				continue;
			bestDist = Dist2D(origin, CBotGlobals::entityOrigin(e));
			tank = e;
		}
		if (tank == nullptr)
			return false;
		m_tankEscort.vehicle = engine->IndexOfEdict(tank);
		m_tankEscort.tankLast = CBotGlobals::entityOrigin(tank);
		m_tankEscort.behind = origin - m_tankEscort.tankLast;
		m_tankEscort.behind.z = 0.0f;
		m_tankEscort.nextNav = 0.0f;
		m_tankEscort.progressAt = now;
		m_tankEscort.bestDist = 1.0e9f;
		m_tankEscort.navGoal = Vector(0, 0, 0);
		RCBOT_DIAG("[RCBOT2] tank-escort start userid=%d veh=%d dist=%.0f\n", userId, m_tankEscort.vehicle, bestDist);
	}
	claim.engineerUserId = userId;
	claim.vehicle = m_tankEscort.vehicle;
	claim.until = now + 10.0f;

	const Vector at = CBotGlobals::entityOrigin(tank);
	Vector moved = m_tankEscort.tankLast - at;
	moved.z = 0.0f;
	if (moved.Length() > 150.0f)
	{
		m_tankEscort.behind = moved; // opposite of the tank's travel
		m_tankEscort.tankLast = at;
	}
	Vector behind = m_tankEscort.behind;
	if (behind.Length() < 1.0f)
		behind = Vector(1, 0, 0);
	behind = behind.Normalized();
	const float toTank = Dist2D(origin, at);

	// Standing and damaged: hand it to the normal repair call (this engineer is nearest anyway).
	if (toTank < 900.0f && RepairRequestVehicle(team) == nullptr)
	{
		int side = -1;
		bool armorDamaged = false;
		float hp = 0.0f, maxHp = 0.0f;
		const bool hullLow = ReadVehicleHealth(tank, hp) && ReadVehicleMaxHealth(tank, maxHp) && hp < maxHp * 0.95f;
		const int sideMax = side >= 0 ? ReadMaxArmorSide(this, tank, side) : 0;
		const bool armorLow = armorDamaged && side >= 0 && sideMax > 0 && ReadArmorSide(tank, side) < static_cast<int>(sideMax * 0.9f);
		if (VehicleNeedsBaseRepair(this, tank, 60.0f, side, armorDamaged) && (hullLow || armorLow))
		{
			RepairRequest& r = s_repairRequest[team];
			r = RepairRequest();
			r.vehicle = m_tankEscort.vehicle;
			r.origin = at;
			r.until = now + 40.0f; // the tank first waits for us (up to 15 s), then holds for the repair
			r.side = side;
			r.armorDamaged = armorDamaged;
			r.baseScan = true;
			r.engineerUserId = userId;
			r.claimUntil = now + 10.0f;
			RCBOT_DIAG("[RCBOT2] tank-escort repair userid=%d veh=%d dist=%.0f side=%d armor=%d\n", userId,
				m_tankEscort.vehicle, toTank, side, armorDamaged ? 1 : 0);
			return false; // the repair handler (earlier in the chain) takes it from the next tick
		}
	}

	Vector spot = at + behind * 350.0f;
	Vector onMesh;
	if (RCBotNavMesh::ClosestPointOnMesh(spot, 250.0f, onMesh))
		spot = onMesh;
	const float left = Dist2D(origin, spot);
	if (Dist2D(m_tankEscort.navGoal, spot) > 300.0f)
	{
		m_tankEscort.bestDist = 1.0e9f; // the tank moved on: a new walk, not a stall
		m_tankEscort.progressAt = now;
	}
	if (left < 200.0f || toTank < 500.0f)
	{
		m_tankEscort.progressAt = now;
		m_tankEscort.bestDist = left;
		return true; // in place: hold (combat runs before this chain)
	}
	if (left + 100.0f < m_tankEscort.bestDist)
	{
		m_tankEscort.bestDist = left;
		m_tankEscort.progressAt = now;
	}
	if (now - m_tankEscort.progressAt > 25.0f)
	{
		RCBOT_DIAG("[RCBOT2] stall-escalate who=tank-escort stage=1 reason=no-progress veh=%d left=%.0f\n",
			m_tankEscort.vehicle, left);
		m_tankEscort.rejected = m_tankEscort.vehicle;
		m_tankEscort.cooldownUntil = now + 30.0f;
		endEmpiresTankEscort("no-progress");
		return false;
	}
	const bool idle = m_pSchedules == nullptr || m_pSchedules->isEmpty();
	if ((idle && now >= m_tankEscort.nextNav) || (Dist2D(m_tankEscort.navGoal, spot) > 300.0f && now >= m_tankEscort.nextNav))
	{
		m_tankEscort.nextNav = now + 2.0f;
		m_tankEscort.navGoal = spot;
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "tank-escort", 0.0f);
		if (!requestNavigation(spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
		{
			m_tankEscort.rejected = m_tankEscort.vehicle;
			m_tankEscort.cooldownUntil = now + 30.0f;
			endEmpiresTankEscort("no-path");
			return false;
		}
		RCBOT_DIAG("[RCBOT2] tank-escort follow userid=%d veh=%d to=(%.0f %.0f %.0f) left=%.0f tank_dist=%.0f\n", userId,
			m_tankEscort.vehicle, spot.x, spot.y, spot.z, left, toTank);
	}
	return true;
}

